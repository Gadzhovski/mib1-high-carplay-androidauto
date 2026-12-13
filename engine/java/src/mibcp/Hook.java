package mibcp;

import java.io.FileInputStream;
import java.io.IOException;
import java.util.Properties;

import org.dsi.ifc.audio.DSIAudioManagement;
import org.dsi.ifc.base.DSIBase;
import org.dsi.ifc.displaymanagement.DSIDisplayManagement;
import org.osgi.framework.BundleContext;
import org.osgi.framework.ServiceReference;
import org.osgi.framework.ServiceRegistration;

/**
 * mibcp: our code inside the HMI (J9, same OSGi framework as the HMI).
 *
 *  - attaches spies to DSIKeyPanel (touch/keys), DSIAudioManagement,
 *    DSIDisplayManagement and DSIGeneralVehicleStates (day/night design) and
 *    logs every callback;
 *  - registers the DSIMirrorLink service so the HMI's MirrorLink app becomes
 *    the CarPlay screen (touch, app view, audio arbitration);
 *  - serves the bridge for the native CarPlay program and hookctl.
 *
 * Configuration: hook.properties next to the jar (see Hook.DEFAULTS).
 */
public final class Hook implements Spies.Sink, Bridge.Handler {
    static final String[] DEFAULTS = {
        // RAM disk: the SD card is read-only at boot (the test plan copies it to the card)
        "log", "/tmp/mibcp.log",
        "bridge.port", "7655",
        "spy.keypanel", "1",
        "spy.audio", "1",
        "spy.display", "1",
        "spy.vehicle", "1",
        "spy.power", "1",
        // CarPlay's caller on the cluster's phone page (CL_CALL from carplayd; Cluster.call)
        "cluster.call", "1",
        // DSIMirrorLink provider: off since run 7 (the HMI's MirrorLink app did not
        // subscribe, and announcing a phone was followed by a crash); CarPlay uses
        // its own display context instead
        "mirrorlink", "0",
        // advertise a test phone after this many seconds (0 = only when the native program says so)
        "mirrorlink.testdevice", "0",
        "attach.timeout", "600",
        // the main MENU's MirrorLink tile opens CarPlay (Tile.java; RAM only)
        "tile", "1",
        // the tile shows our picture and caption instead of MirrorLink's (TileLook.java;
        // RAM only; a picture of another size than the skin's is not used)
        "tile.look", "1",
        "tile.text", "CarPlay / Android Auto",
        "tile.picture", "/fs/sda0/mibcarplay/hook/tile_196x200.rgba",
        "tile.name", "/Main_Menu/Mirror_Link_NC/",
        // read-only look at the cluster's BAP units, 90 s after start (Cluster.java)
        "cluster.probe", "1",
        // CarPlay's song on the cluster's audio page (CL_SONG from carplayd; Cluster.song)
        "cluster.song", "1",
        // CarPlay takes these keys while the phone is connected (carplayd: KEYS 1/0;
        // Keys.java): steering-wheel voice 4:50 and PHONE 4:53, MEDIA 1:1. Off by default.
        "keys.takeover", "0",
        // the cluster's source while CarPlay's song is shown: 16 = generic player (0 = leave AUX)
        "cluster.source", "16",
        "cluster.source.name", "CarPlay",
        "keys.list", "4:50,4:53,1:1",
        // while CarPlay's picture is on screen the HMI's hidden screen does not get the
        // right knob (1:16) and RADIO (1:15) - drives 20/21/25: language, AM - nor touches
        "keys.screen", "1:16,1:15",
        "keys.screen.touch", "1",
        // touch/proximity events in the log (0 in ride mode: they are most of it)
        "log.touch", "1",
    };

    private final BundleContext ctx;
    private final Properties cfg = new Properties();
    private Worker worker;
    private Bridge bridge;
    private MirrorLink ml;
    private ServiceRegistration mlReg;
    private DSIAudioManagement audio;
    private DSIDisplayManagement display;
    private volatile boolean running = true;
    private volatile Tile tile;
    private volatile TileLook look;

    public Hook(BundleContext ctx) {
        this.ctx = ctx;
        for (int i = 0; i < DEFAULTS.length; i += 2) {
            String v = System.getProperty(S.c("mibcp.", DEFAULTS[i])); // -Dmibcp.<key> (PC tests)
            cfg.put(DEFAULTS[i], v != null ? v : DEFAULTS[i + 1]);
        }
    }

    public void loadConfig(String path) {
        if (path == null) {
            return;
        }
        FileInputStream in = null;
        try {
            in = new FileInputStream(path);
            cfg.load(in);
        } catch (IOException e) {
            // defaults
        } finally {
            if (in != null) {
                try {
                    in.close();
                } catch (IOException e) {
                    // read already
                }
            }
        }
    }

    public void set(String k, String v) {
        cfg.put(k, v);
    }

    public String get(String k) {
        return cfg.getProperty(k);
    }

    boolean on(String k) {
        return "1".equals(cfg.getProperty(k));
    }

    public MirrorLink mirrorLink() {
        return ml;
    }

    public Worker worker() {
        return worker;
    }

    /** Returns quickly; the slow parts run on our own threads. */
    public void start() {
        if (!"-".equals(get("log"))) {
            Log.open(get("log"));
        }
        Log.line(S.c("mibcp start, config ", cfg.toString()));
        worker = new Worker("mibcp-worker");
        bridge = new Bridge(S.toInt(get("bridge.port"), 7655), this);
        bridge.start();
        Watch.start(ctx, this);
        again = new Again(ctx, this);
        again.start();
        if (on("mirrorlink")) {
            ml = new MirrorLink(ctx, worker, this);
            try {
                mlReg = Dsi.registerProvider(ctx, MirrorLink.NAME, 0, ml);
                event("ML registered as DSIMirrorLink provider (instance 0)");
            } catch (Throwable t) {
                Log.error("register DSIMirrorLink", t);
            }
        }
        Thread t = new Thread(new Runnable() {
            public void run() {
                attachLoop();
            }
        }, "mibcp-attach");
        t.setDaemon(true);
        t.start();
        if (on("cluster.probe")) {
            Thread tc = new Thread(new Runnable() {
                public void run() {
                    sleep(90000);
                    clusterProbe();
                    navWatch();
                }
            }, "mibcp-cluster");
            tc.setDaemon(true);
            tc.start();
        }
        if (on("tile")) {
            Thread tt = new Thread(new Runnable() {
                public void run() {
                    tileLoop();
                }
            }, "mibcp-tile");
            tt.setDaemon(true);
            tt.start();
        }
    }

    /** Puts the tile wrapper in place once the HMI's screens are up, keeps the
     * tile enabled (the datapool starts with it off), and in place (re-installs
     * if the HMI set its dispatcher again). */
    private void tileLoop() {
        long start = System.currentTimeMillis();
        long end = start + 1000L * S.toInt(get("attach.timeout"), 600);
        boolean shown = false;
        int every = 2000;
        if (on("tile.look")) {
            byte[] pic = TileLook.readPicture(get("tile.picture"), 196, 200);
            look = new TileLook(get("tile.text"), get("tile.name"), pic, 196, 200, new TileLook.Out() {
                public void note(String line) {
                    event(line);
                }
            });
            if (pic == null) {
                event(S.c("TILE picture: ", get("tile.picture"), " missing or not 196x200 RGBA - caption only"));
            }
        }
        while (running) {
            try {
                Tile t = tile;
                if (t == null || !t.installed()) {
                    t = Tile.install(this, worker);
                    if (t != null && t != tile) {
                        tile = t;
                        event("TILE installed (MirrorLink tile -> CarPlay)");
                    }
                }
                if (Tile.show() && !shown) {
                    shown = true;
                    event(S.c(new String[] {"TILE shown (datapool ", S.i(Tile.DP_TILE_ENABLED), " = 1; ", Tile.ids, ")"}));
                }
                if (look != null && shown) {
                    look.keep();
                }
                if (tile != null && shown) {
                    /* up: only keep it so (our picture and caption: often for the
                     * first 3 minutes, while the HMI loads its screens) */
                    every = look == null ? 30000 : System.currentTimeMillis() - start < 180000L ? 2000 : 10000;
                }
            } catch (Throwable e) {
                Log.error("tile", e);
                if (tile == null && System.currentTimeMillis() > end) {
                    event("TILE not possible");
                    return;
                }
            }
            sleep(every);
        }
    }

    public void stop() {
        running = false;
        if (again != null) {
            again.stop();
        }
        Keys.setActive(false);
        Keys.remove();
        if (look != null) {
            look.undo();
        }
        if (tile != null) {
            tile.remove();
        }
        if (mlReg != null) {
            try {
                mlReg.unregister();
            } catch (Throwable t) {
                Log.error("unregister", t);
            }
        }
        if (bridge != null) {
            bridge.stop();
        }
        if (worker != null) {
            worker.stop();
        }
        Log.line("mibcp stopped");
    }

    // ---- attaching to the HMI's DSI services ---------------------------

    /** Our spies, subscribed again when their services come back (Again.java). */
    private Again again;

    /** A provider got our spy (Again.attach). */
    interface Attached {
        void attached(String iface, int inst, Object svc);
    }

    private final Attached noteAttached = new Attached() {
        public void attached(String iface, int inst, Object svc) {
            if (svc instanceof DSIAudioManagement && audio == null) {
                audio = (DSIAudioManagement) svc;
            }
            if (svc instanceof DSIDisplayManagement && display == null) {
                display = (DSIDisplayManagement) svc;
            }
            event(S.w(new String[] {"ATTACHED", iface, "instance", S.i(inst), S.q(svc == null ? null : svc.getClass().getName())}));
        }
    };

    Again again() {
        return again;
    }

    private void attachLoop() {
        boolean kp = !on("spy.keypanel");
        boolean am = !on("spy.audio");
        boolean dm = !on("spy.display");
        boolean vs = !on("spy.vehicle");
        boolean pm = !on("spy.power");
        long end = System.currentTimeMillis() + 1000L * S.toInt(get("attach.timeout"), 600);
        int testDelay = S.toInt(get("mirrorlink.testdevice"), 0);
        long testAt = testDelay > 0 ? System.currentTimeMillis() + 1000L * testDelay : 0;
        Spies.KeyPanel kps = new Spies.KeyPanel(this);
        /* keys.takeover (off by default): the listed keys are CarPlay's; keys.screen /
         * keys.screen.touch: the HMI behind CarPlay's picture gets no touch, knob, RADIO */
        Keys.configure(ctx, on("keys.takeover") ? get("keys.list") : "", get("keys.screen"), on("keys.screen.touch"), kps,
            this);
        while (running && (!(kp && am && dm && vs && pm) || testAt != 0) && System.currentTimeMillis() < end) {
            if (!kp) {
                kp = attach("org.dsi.ifc.keypanel.DSIKeyPanel", "org.dsi.ifc.keypanel.DSIKeyPanelListener",
                    kps, Spies.KeyPanel.ATTRS);
            }
            if (!am) {
                am = attach("org.dsi.ifc.audio.DSIAudioManagement", "org.dsi.ifc.audio.DSIAudioManagementListener",
                    new Spies.Audio(this), Spies.Audio.ATTRS);
            }
            if (!dm) {
                dm = attach("org.dsi.ifc.displaymanagement.DSIDisplayManagement",
                    "org.dsi.ifc.displaymanagement.DSIDisplayManagementListener", new Spies.Display(this), Spies.Display.ATTRS);
            }
            if (!vs) {
                vs = attach("org.dsi.ifc.generalvehiclestates.DSIGeneralVehicleStates",
                    "org.dsi.ifc.generalvehiclestates.DSIGeneralVehicleStatesListener", new Spies.Vehicle(this), Spies.Vehicle.ATTRS);
            }
            if (!pm) {
                pm = attach("org.dsi.ifc.powermanagement.DSIPowerManagement",
                    "org.dsi.ifc.powermanagement.DSIPowerManagementListener", new Spies.Power(this, new Runnable() {
                        public void run() {
                            event("PM the car switches the unit to standby/off - this start counts as good");
                            Activator.markUp("switch-off");
                        }
                    }, new Runnable() {
                        public void run() { /* drive 15: from standby to on - the HMI's services may have come again */
                            event("PM the car switches the unit on from standby - spies subscribe again");
                            if (again != null) {
                                again.soon("unit on from standby");
                            }
                        }
                    }).standbyStart(new Runnable() {
                        public void run() { /* woken by the car (unlocking): the HMI runs; counts as good 10 s on */
                            event("PM the unit was woken in standby - this start counts as good in 10 s");
                            Thread t = new Thread(new Runnable() {
                                public void run() {
                                    Hook.sleep(10000);
                                    if (running) {
                                        Activator.markUp("standby start");
                                    }
                                }
                            }, "mibcp-standby");
                            t.setDaemon(true);
                            t.start();
                        }
                    }), Spies.Power.ATTRS);
            }
            if (testAt != 0 && System.currentTimeMillis() >= testAt && ml != null) {
                event("ML test device advertised");
                ml.setDevice("CarPlay test");
                testAt = 0;
            }
            sleep(2000);
        }
        event(S.w(new String[] {"ATTACH done keypanel", S.b(kp), "audio", S.b(am), "display", S.b(dm), "vehicle", S.b(vs), "power", S.b(pm)}));
    }

    /** Registers listener on every instance of a DSI service (remembered for
     * Again: subscribed again when the service comes back); true once one was found. */
    private boolean attach(String iface, String listenerIface, Object listener, int[] attrs) {
        Again a = again != null ? again : new Again(ctx, this);
        return a.attach(new Again.Spy(iface, listenerIface, listener, attrs), noteAttached);
    }

    static void sleep(long ms) {
        try {
            Thread.sleep(ms);
        } catch (InterruptedException e) {
            // stop requested
        }
    }

    // ---- Spies.Sink ------------------------------------------------------

    private volatile String lastContext;
    private volatile String lastNight;

    public void event(String line) {
        if (line.startsWith("DM_ACTIVE_CONTEXT ")) {
            lastContext = line; // for clients that connect later (carplayd: where to go back to)
        }
        if (line.startsWith("VS_NIGHT ")) {
            lastNight = line; // sent once when attached and on changes: later clients get it too
        }
        if (!(line.startsWith("KP_GESTURE ") || line.startsWith("KP_PROXIMITY ")) || on("log.touch")) {
            Log.line(line); /* ride mode: no touch lines in the log (the bulk of it) */
        }
        if (bridge != null) {
            bridge.send(S.c("EV ", line));
        }
    }

    // ---- Bridge.Handler: commands from the native program / hookctl ----

    public String greeting() {
        String c = lastContext, n = lastNight;
        String g = c == null ? "" : S.c(new String[] {"EV ", c, "\n"});
        if (n != null) {
            g = S.c(new String[] {g, "EV ", n, "\n"});
        }
        return g.length() == 0 ? null : g;
    }

    private boolean srcSent; /* our ActiveSource is out (CL_SONG ... CL_CLEAR) */
    private String srcName = ""; /* ... with this name ("CarPlay" / "Android Auto") */
    /* the song on the cluster now (null: none) - kept there by clusterKeepLoop */
    private String[] keepSong;
    private int keepType;
    private Thread keeper;
    private Thread keepOwner; /* the bridge client (carplayd) whose song it is */
    private int keepLines; /* "CLUSTER keep" lines this drive (the log stays small) */

    private String[] keepCall; /* {state, name, number} of the call on the cluster now */
    private Thread keepCallOwner;

    /** the text after the command word */
    static String sp(String line) {
        int i = line.indexOf(' ');
        return i < 0 ? "" : line.substring(i + 1);
    }

    /** (synchronized by the caller) */
    private void startKeeper() {
        if (keeper == null) {
            keeper = new Thread(new Runnable() {
                public void run() {
                    clusterKeepLoop();
                }
            }, "mibcp-clkeep");
            keeper.setDaemon(true);
            keeper.start();
        }
    }

    /** Every 2 s while CarPlay's music plays: the HMI's own stages may have sent
     * their source/song meanwhile - ours again (Cluster.keep; the stages only
     * send what differs, so mostly nothing happens). */
    private void clusterKeepLoop() {
        while (running) {
            sleep(2000);
            String[] f, k;
            int type;
            synchronized (this) {
                f = keepSong;
                type = keepType;
                k = keepCall;
            }
            String r = f == null ? null : Cluster.keep(type, f[3], f[0], f[1], f[2]);
            if (r != null && ++keepLines <= 40) {
                Log.line(keepLines == 40 ? S.c(r, " (no more keep lines this drive)") : r);
            }
            /* the call: the stages send only what differs, so this is the keeper too */
            r = k == null ? null : Cluster.call(S.toInt(k[0], 0), k[1], k[2]);
            if (r != null && ++keepLines <= 40) {
                Log.line(S.c("CLUSTER keep: ", r));
            }
        }
    }

    /** The car's own route guidance (read only, ride mode): when its state
     * changes, and each minute while a route runs, everything the NavSD
     * stages would send is logged - the formats for CarPlay's turns later. */
    void navWatch() {
        int last = -2;
        long next = 0;
        while (running) {
            int st = Cluster.routeState();
            long now = System.currentTimeMillis();
            if (st != last || (st > 0 && now >= next)) {
                Log.line(S.c("CLUSTER nav route state ", S.i(st)));
                if (st != last && st >= 0 || st > 0) {
                    Cluster.probe(new Cluster.Out() {
                        public void line(String text) {
                            Log.line(text);
                        }
                    }, 600, "navsd");
                }
                last = st;
                next = now + 60000;
            }
            if (st < 0 && last < 0) {
                sleep(60000); /* no NavSD yet / at all */
            } else {
                sleep(20000);
            }
        }
    }

    /** Cluster.probe into the hook log (read only). */
    String clusterProbe() {
        int n = Cluster.probe(new Cluster.Out() {
            public void line(String text) {
                Log.line(text);
            }
        }, 3000);
        event(S.c("CLUSTER probe done, lines ", S.i(n)));
        return S.c("OK ", S.i(n));
    }

    public String command(String line) {
        String[] w = S.words(line);
        String c = w.length > 0 ? w[0] : "";
        Log.line(S.c("CMD ", line));
        if (c.equals("PING")) {
            return "OK PONG";
        }
        if (c.equals("QUIT")) {
            return "OK BYE";
        }
        if (c.equals("STATE")) {
            return S.c("OK ", ml == null ? "mirrorlink off" : ml.state());
        }
        if (c.equals("CLIENT_GONE")) { /* from Bridge, in the thread of the client that left */
            boolean mine, call;
            synchronized (this) {
                mine = keepSong != null && keepOwner == Thread.currentThread();
                call = keepCall != null && keepCallOwner == Thread.currentThread();
            }
            /* carplayd ended without CL_CLEAR / CL_CALL_END (crash, killed): the cluster gets the HMI's own back */
            String r = call ? command("CL_CALL_END") : "OK";
            return mine ? command("CL_CLEAR") : r;
        }
        if (c.equals("LOG")) {
            return "OK";
        }
        if (c.equals("CLUSTER_PROBE")) {
            return clusterProbe();
        }
        if (c.equals("KEYS")) { /* KEYS 1: CarPlay owns the listed keys now; KEYS 0: the car again */
            /* "KEYS <owned> [<own context> <phone>]" (carplayd since 2026-11-15; older: KEYS 1/0) */
            boolean want = w.length > 1 && "1".equals(w[1]);
            if (w.length > 2) {
                Keys.ownContext(S.toInt(w[2], -1));
            }
            boolean phone = w.length > 3 ? "1".equals(w[3]) : want;
            Keys.setActive(want && on("keys.takeover"), phone);
            if (!phone) {
                event(S.c("KEYS the HMI behind CarPlay's picture did not get: ", Keys.heldBack()));
            }
            return S.w(new String[] {"OK keys", Keys.active() ? "carplay" : "car", Keys.status()});
        }
        if (c.equals("CL_CALL")) { /* "CL_CALL state|name|number" from carplayd (drive 12: the phone sends them) */
            if (!on("cluster.call")) {
                return "ERR cluster.call off";
            }
            String rest = sp(line);
            String[] f = {"", "", ""};
            for (int i = 0; i < 3; i++) {
                int bar = rest.indexOf('|');
                f[i] = bar < 0 ? rest : rest.substring(0, bar);
                rest = bar < 0 ? "" : rest.substring(bar + 1);
            }
            int state = S.toInt(f[0].trim(), 0);
            synchronized (this) {
                keepCall = state > 0 ? new String[] {f[0].trim(), f[1].trim(), f[2].trim()} : null;
                keepCallOwner = Thread.currentThread();
                startKeeper();
            }
            String r = state > 0 ? Cluster.call(state, f[1].trim(), f[2].trim()) : Cluster.callEnd();
            if (r != null) {
                Log.line(r);
            }
            return S.c("OK ", r == null ? "unchanged" : r);
        }
        if (c.equals("CL_CALL_END")) {
            synchronized (this) {
                keepCall = null;
            }
            String r = Cluster.callEnd();
            if (r != null) {
                Log.line(r);
            }
            return S.c("OK ", r == null ? "no call out" : r);
        }
        if (c.equals("CL_SONG") || c.equals("CL_CLEAR")) {
            /* "CL_SONG title|artist|album[|source]" (Latin, from carplayd; source =
             * "CarPlay" / "Android Auto", the name the cluster shows); CL_CLEAR = no information */
            String[] f = {"", "", "", ""};
            int sp = line.indexOf(' ');
            if (c.equals("CL_SONG") && sp > 0) {
                String rest = line.substring(sp + 1);
                for (int i = 0; i < 4; i++) {
                    int bar = rest.indexOf('|');
                    f[i] = bar < 0 ? rest : rest.substring(0, bar);
                    rest = bar < 0 ? "" : rest.substring(bar + 1);
                }
            }
            if (!on("cluster.song")) {
                return "ERR cluster.song off";
            }
            boolean clear = f[0].trim().length() == 0;
            int type = S.toInt(get("cluster.source"), 0);
            String name = f[3].trim().length() > 0 ? f[3].trim() : get("cluster.source.name");
            String r2 = "";
            /* the cluster draws song lines only for media sources (run 23: AUX
             * showed nothing); again when the phone kind (its name) changed */
            if (type > 0 && (clear || !srcSent || !name.equals(srcName))) {
                r2 = Cluster.source(clear ? 0 : type, name);
                srcSent = !clear;
                srcName = clear ? "" : name;
                Log.line(r2);
            }
            String r = Cluster.song(f[0].trim(), f[1].trim(), f[2].trim());
            Log.line(r);
            synchronized (this) {
                keepSong = clear ? null : new String[] {f[0].trim(), f[1].trim(), f[2].trim(), name};
                keepType = type;
                keepOwner = Thread.currentThread();
                if (!clear) {
                    startKeeper();
                }
            }
            return S.c("OK ", r);
        }
        if (c.equals("DEVICE") || c.equals("NODEVICE")) {
            if (ml == null) {
                return "ERR mirrorlink off";
            }
            ml.setDevice(c.equals("NODEVICE") ? null : (w.length > 1 ? line.substring(7).trim() : "CarPlay"));
            return "OK";
        }
        if (c.equals("AUDIOREQ") && w.length >= 3) {
            if (ml == null) {
                return "ERR mirrorlink off";
            }
            ml.audioRequested(S.toInt(w[1], 0), S.toInt(w[2], 0) != 0);
            return "OK";
        }
        if (c.startsWith("AM_")) {
            return audioCommand(c, w);
        }
        if (c.equals("DM_SWITCH") && w.length >= 4) {
            if (display == null) {
                return "ERR no DSIDisplayManagement";
            }
            display.switchContext(S.toInt(w[1], 0), S.toInt(w[2], 0), S.toInt(w[3], 0));
            return "OK";
        }
        return S.c("ERR unknown command ", c);
    }

    /** Direct DSIAudioManagement calls, as HsmSoundConnectionHandling makes them. */
    private String audioCommand(String c, String[] w) {
        if (audio == null) {
            return "ERR no DSIAudioManagement";
        }
        int label = w.length > 1 ? S.toInt(w[1], -1) : -1;
        if (c.equals("AM_GET")) {
            audio.getActiveConnection(0);
            audio.getActiveEntertainmentConnection(0);
            return "OK";
        }
        if (label < 0) {
            return "ERR label missing";
        }
        if (c.equals("AM_REQ")) {
            audio.requestConnection(label, w.length > 2 ? S.toInt(w[2], 1) : 1, w.length > 3 ? S.toInt(w[3], 0) : 0);
            return "OK";
        }
        if (c.equals("AM_FADE")) {
            audio.setVolumelock(label, 1, true);
            audio.fadeToConnection(label, 1);
            return "OK";
        }
        if (c.equals("AM_REL")) {
            audio.releaseConnection(label, 1);
            return "OK";
        }
        return S.c("ERR unknown command ", c);
    }
}
