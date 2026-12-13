package mibcp;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.Socket;
import java.util.ArrayList;
import java.util.Dictionary;
import java.util.List;

import org.dsi.ifc.base.DSIListener;
import org.dsi.ifc.generalvehiclestates.DSIGeneralVehicleStatesListener;
import org.dsi.ifc.generalvehiclestates.IlluminationData;
import org.dsi.ifc.keypanel.DSIKeyPanelListener;
import org.dsi.ifc.mirrorlink.Application;
import org.dsi.ifc.mirrorlink.ClientCapabilities;
import org.dsi.ifc.mirrorlink.DSIMirrorLink;
import org.dsi.ifc.mirrorlink.DSIMirrorLinkListener;
import org.dsi.ifc.mirrorlink.Device;
import org.dsi.ifc.mirrorlink.DisplayCapabilities;
import org.dsi.ifc.mirrorlink.Event;
import org.osgi.framework.Bundle;
import org.osgi.framework.BundleContext;
import org.osgi.framework.Filter;
import org.osgi.framework.ServiceEvent;
import org.osgi.framework.ServiceListener;
import org.osgi.framework.ServiceReference;
import org.osgi.framework.ServiceRegistration;

/**
 * PC test of the hook against a mock OSGi framework that behaves like the
 * HMI's: a fake DSIKeyPanel provider (JDSI side) and a fake HMI MirrorLink
 * client (ASL side, as de.vw.mib.asl.internal.mirrorlink does it), plus a
 * bridge client like the native program. Runs on a normal JDK (not J9).
 */
public class HookTest {
    static int failures = 0;

    static void check(boolean ok, String what) {
        System.out.println((ok ? "PASS " : "FAIL ") + what);
        if (!ok) {
            failures++;
        }
    }

    // ---- mock OSGi --------------------------------------------------------

    static class Ref implements ServiceReference, ServiceRegistration {
        final String clazz;
        final Object service;
        final Dictionary props;
        final Ctx ctx;

        Ref(Ctx ctx, String clazz, Object service, Dictionary props) {
            this.ctx = ctx;
            this.clazz = clazz;
            this.service = service;
            this.props = props;
        }

        public Object getProperty(String k) {
            if (k.equals("objectClass")) {
                return new String[] {clazz};
            }
            return props == null ? null : props.get(k);
        }

        public String[] getPropertyKeys() {
            return new String[0];
        }

        public Bundle getBundle() {
            return null;
        }

        public ServiceReference getReference() {
            return this;
        }

        public void setProperties(Dictionary d) {
        }

        public void unregister() {
            ctx.fire(ServiceEvent.UNREGISTERING, this, false);
        }
    }

    static class Ctx implements BundleContext {
        final List<Ref> refs = new ArrayList<>();
        final List<ServiceListener> listeners = new ArrayList<>();
        final List<String> listenerFilters = new ArrayList<>();

        /** OSGi filter subset: (&..) (|..) (!..) (key=value) with '*' wildcards; multi-valued objectClass. */
        static boolean match(Ref r, String filter) {
            if (filter == null) {
                return true;
            }
            int[] pos = {0};
            return parse(r, filter, pos);
        }

        static boolean parse(Ref r, String f, int[] pos) {
            if (f.charAt(pos[0]) != '(') {
                throw new IllegalArgumentException("bad filter " + f);
            }
            pos[0]++;
            char op = f.charAt(pos[0]);
            if (op == '&' || op == '|' || op == '!') {
                pos[0]++;
                boolean all = true, any = false;
                while (f.charAt(pos[0]) == '(') {
                    boolean b = parse(r, f, pos);
                    all &= b;
                    any |= b;
                }
                pos[0]++; // ')'
                return op == '&' ? all : op == '|' ? any : !all;
            }
            int end = f.indexOf(')', pos[0]);
            String item = f.substring(pos[0], end);
            pos[0] = end + 1;
            int eq = item.indexOf('=');
            Object v = r.getProperty(item.substring(0, eq));
            String want = item.substring(eq + 1);
            Object[] vals = v instanceof Object[] ? (Object[]) v : new Object[] {v};
            for (Object o : vals) {
                if (o != null && String.valueOf(o).matches(want.replace(".", "\\.").replace("*", ".*"))) {
                    return true;
                }
            }
            return false;
        }

        public synchronized ServiceReference[] getServiceReferences(String c, String filter) {
            List<Ref> out = new ArrayList<>();
            for (Ref r : refs) {
                if ((c == null || r.clazz.equals(c)) && match(r, filter)) {
                    out.add(r);
                }
            }
            return out.isEmpty() ? null : out.toArray(new ServiceReference[0]);
        }

        public ServiceRegistration registerService(String c, Object s, Dictionary p) {
            Ref r = new Ref(this, c, s, p);
            fire(ServiceEvent.REGISTERED, r, true);
            return r;
        }

        public ServiceRegistration registerService(String[] c, Object s, Dictionary p) {
            return registerService(c[0], s, p);
        }

        public Object getService(ServiceReference r) {
            return ((Ref) r).service;
        }

        public boolean ungetService(ServiceReference r) {
            return true;
        }

        public ServiceReference getServiceReference(String c) {
            ServiceReference[] r = getServiceReferences(c, null);
            return r == null ? null : r[0];
        }

        public synchronized void addServiceListener(ServiceListener l, String f) {
            listeners.add(l);
            listenerFilters.add(f);
        }

        void fire(int type, Ref r, boolean add) {
            List<ServiceListener> ls = new ArrayList<>();
            synchronized (this) {
                if (add) {
                    refs.add(r);
                } else {
                    refs.remove(r);
                }
                for (int i = 0; i < listeners.size(); i++) {
                    if (match(r, listenerFilters.get(i))) {
                        ls.add(listeners.get(i));
                    }
                }
            }
            for (ServiceListener l : ls) {
                l.serviceChanged(new ServiceEvent(type, r));
            }
        }

        public void addServiceListener(ServiceListener l) {
            addServiceListener(l, null);
        }

        public void removeServiceListener(ServiceListener l) {
        }

        public String getProperty(String k) {
            return null;
        }

        public Bundle getBundle() {
            return null;
        }

        public java.io.File getDataFile(String f) {
            return null;
        }

        public Filter createFilter(String f) {
            return null;
        }
    }

    // ---- fake JDSI vehicle states provider (day/night design) ------------

    static class VehicleProvider implements org.dsi.ifc.generalvehiclestates.DSIGeneralVehicleStates {
        final List<DSIListener> ls = new ArrayList<>();
        int[] attrs;

        public void setNotification(int[] a, DSIListener l) {
            attrs = a;
            ls.add(l);
        }

        public void setNotification(int a, DSIListener l) {
            ls.add(l);
        }

        public void setNotification(DSIListener l) {
            ls.add(l);
        }

        public void clearNotification(int[] a, DSIListener l) {
        }

        public void clearNotification(int a, DSIListener l) {
        }

        public void clearNotification(DSIListener l) {
        }
    }

    // ---- fake JDSI KeyPanel provider ------------------------------------

    static class KeyPanelProvider implements org.dsi.ifc.keypanel.DSIKeyPanel {
        final List<DSIListener> ls = new ArrayList<>();
        int[] attrs;

        public void setNotification(int[] a, DSIListener l) {
            attrs = a;
            ls.add(l);
        }

        public void setNotification(int a, DSIListener l) {
            ls.add(l);
        }

        public void setNotification(DSIListener l) {
            ls.add(l);
        }

        public void clearNotification(int[] a, DSIListener l) {
        }

        public void clearNotification(int a, DSIListener l) {
        }

        public void clearNotification(DSIListener l) {
        }

        public void setIllumination(int a, int b, int c) {
        }

        public void setTMDisplayState(boolean z) {
        }

        public void setRecognizerLanguage(int a, String s) {
        }

        public void setRecognizerMode(int a, int b) {
        }

        public void setGenericSetting(int a, int b, int c) {
        }

        public void resetDevice(int a) {
        }

        public void requestGenericSetting(int a, int b) {
        }

        public void requestLastKey(int a) {
        }
    }

    // ---- fake HMI MirrorLink client (records every callback) -----------

    static class HmiListener implements DSIMirrorLinkListener {
        final List<String> got = new ArrayList<>();
        Application[] apps;
        Device[] devices;

        synchronized void rec(String s) {
            got.add(s);
        }

        synchronized boolean has(String prefix) {
            for (String s : got) {
                if (s.startsWith(prefix)) {
                    return true;
                }
            }
            return false;
        }

        public void asyncException(int a, String b, int c) { rec("asyncException"); }
        public void responseClientCapabilities(int a) { rec("responseClientCapabilities " + a); }
        public void responseAccessMode(int a, int b) { rec("responseAccessMode " + a + " " + b); }
        public void responseDayNightMode(int a, int b) { rec("responseDayNightMode " + a + " " + b); }
        public void responseUsableViewPort(int a, int b, int c, int d, int e) { rec("responseUsableViewPort " + a + " " + b + " " + c + " " + d + " " + e); }
        public void responseContextVisible(boolean z, int a) { rec("responseContextVisible " + z + " " + a); }
        public void responseConnectDevice(int a, int b) { rec("responseConnectDevice " + a + " " + b); }
        public void responseDisconnectDevice(int a, int b) { rec("responseDisconnectDevice " + a + " " + b); }
        public void responseRotateScreen(int a, int b) { rec("responseRotateScreen"); }
        public void responseSoftKeyEvent(int a, int b, int c) { rec("responseSoftKeyEvent " + a + " " + b + " " + c); }
        public void responseLaunchApp(int a, int b) { rec("responseLaunchApp " + a + " " + b); }
        public void responseTerminateApp(int a, int b) { rec("responseTerminateApp " + a + " " + b); }
        public void responseSpellerResult(String s, String t, boolean z, int a) { rec("responseSpellerResult"); }
        public void responseSendString(int a) { rec("responseSendString"); }
        public void responseAudioOption(int a, int b) { rec("responseAudioOption"); }
        public void responseAudioConnectionAudible(int a, boolean z, int b) { rec("responseAudioConnectionAudible " + a + " " + z + " " + b); }
        public void responseSendTouchEvents(int a) { rec("responseSendTouchEvents " + a); }
        public synchronized void updateDiscoveredDevices(Device[] d, int a) { devices = d; rec("updateDiscoveredDevices " + d.length + " " + a); }
        public void updateDeviceConnectionStatus(int a, int b, int c) { rec("updateDeviceConnectionStatus " + a + " " + b + " " + c); }
        public void updateDeviceSoftKeys(int[] k, int a) { rec("updateDeviceSoftKeys"); }
        public void updateApplicationStatus(int a, int b, int c, int d) { rec("updateApplicationStatus " + a + " " + b + " " + c + " " + d); }
        public void updateScreenOrientation(int a, int b) { rec("updateScreenOrientation"); }
        public void updateShowKeyboard(int a, String s, int b) { rec("updateShowKeyboard"); }
        public void updateScreenOrientationAvailable(boolean z, int a) { rec("updateScreenOrientationAvailable"); }
        public void updateScreenRotationAvailable(boolean z, int a) { rec("updateScreenRotationAvailable"); }
        public void updateAudioConnectionRequested(int a, boolean z, int b) { rec("updateAudioConnectionRequested " + a + " " + z + " " + b); }
        public void responseKeyboardMode(int a, int b) { rec("responseKeyboardMode"); }
        public void updateAvailableApplicationsList(int a, int b) { rec("updateAvailableApplicationsList " + a + " " + b); }
        public synchronized void responseAvailableApplicationsWindow(int a, Application[] x, int b) { apps = x; rec("responseAvailableApplicationsWindow " + a + " " + x.length + " " + b); }
        public void updateSingleApplicationMode(boolean z, int a) { rec("updateSingleApplicationMode"); }
        public void responseDisplayKeyboard(int a, int b) { rec("responseDisplayKeyboard"); }
        public void responseDismissHMIKeyboard(int a) { rec("responseDismissHMIKeyboard"); }
        public void responseFactorySettings(int a) { rec("responseFactorySettings"); }
        public void updatePhoneViewAvailable(boolean z, int a) { rec("updatePhoneViewAvailable"); }
        public void responsePhoneView(int a) { rec("responsePhoneView"); }
        public void updateUncertifiedContent(boolean z, int a) { rec("updateUncertifiedContent"); }
    }

    // ---- bridge client -------------------------------------------------

    static class Client {
        final Socket s;
        final BufferedReader in;
        final OutputStream out;
        final List<String> events = new ArrayList<>();

        Client(int port) throws Exception {
            s = new Socket("127.0.0.1", port);
            s.setSoTimeout(3000);
            in = new BufferedReader(new InputStreamReader(s.getInputStream()));
            out = s.getOutputStream();
        }

        String cmd(String c) throws Exception {
            out.write((c + "\n").getBytes());
            out.flush();
            while (true) {
                String l = in.readLine();
                if (l == null) {
                    return null;
                }
                if (l.startsWith("EV ")) {
                    events.add(l);
                    continue;
                }
                return l;
            }
        }

        /** First not yet consumed event starting with prefix (removed from the list), or null. */
        String nextEvent(String prefix) throws Exception {
            long end = System.currentTimeMillis() + 3000;
            while (System.currentTimeMillis() < end) {
                for (int i = 0; i < events.size(); i++) {
                    if (events.get(i).startsWith(prefix)) {
                        return events.remove(i);
                    }
                }
                try {
                    String l = in.readLine();
                    if (l != null && l.startsWith("EV ")) {
                        events.add(l);
                    }
                } catch (java.net.SocketTimeoutException e) {
                    break;
                }
            }
            return null;
        }

        boolean waitEvent(String prefix) throws Exception {
            long end = System.currentTimeMillis() + 3000;
            while (System.currentTimeMillis() < end) {
                for (String e : events) {
                    if (e.startsWith(prefix)) {
                        return true;
                    }
                }
                try {
                    String l = in.readLine();
                    if (l != null && l.startsWith("EV ")) {
                        events.add(l);
                    }
                } catch (java.net.SocketTimeoutException e) {
                    break;
                }
            }
            return false;
        }
    }

    static void waitFor(HmiListener l, String prefix) {
        long end = System.currentTimeMillis() + 3000;
        while (!l.has(prefix) && System.currentTimeMillis() < end) {
            Hook.sleep(20);
        }
    }

    /**
     * Starts the bundle activator; returns {registered right after start(),
     * registered once the SD card config was handled}.
     */
    static boolean[] activatorRegisters(String config, String extra) throws Exception {
        return activatorRegisters(config, extra, "1");
    }

    static boolean[] activatorRegisters(String config, String extra, String mirrorlink) throws Exception {
        if (config != null) {
            java.io.FileWriter w = new java.io.FileWriter(config);
            w.write(extra);
            w.close();
        }
        System.setProperty("mibcp.config", config != null ? config : "/nonexistent/mibcp/hook.properties");
        System.setProperty("mibcp.wait", "1");
        System.setProperty("mibcp.log", "-");
        System.setProperty("mibcp.bridge.port", "17659");
        System.setProperty("mibcp.spy.keypanel", "0");
        System.setProperty("mibcp.spy.audio", "0");
        System.setProperty("mibcp.spy.display", "0");
        System.setProperty("mibcp.mirrorlink", mirrorlink);
        Ctx c = new Ctx();
        Activator act = new Activator();
        act.start(c);
        boolean early = c.getServiceReferences("org.dsi.ifc.mirrorlink.DSIMirrorLink", null) != null;
        Hook.sleep(1500); // config thread: card present at once, or gives up after mibcp.wait = 1 s
        boolean later = c.getServiceReferences("org.dsi.ifc.mirrorlink.DSIMirrorLink", null) != null;
        act.stop(c);
        Hook.sleep(200);
        for (String k : new String[] {"log", "bridge.port", "spy.keypanel", "spy.audio", "spy.display", "mirrorlink"}) {
            System.clearProperty("mibcp." + k);
        }
        return new boolean[] {early, later};
    }

    /** Ride mode start: idle without the card's switch (the health mark is
     * still written), started with the card's settings read first with it. */
    static void testRide() throws Exception {
        java.io.File dir = java.io.File.createTempFile("mibcp_ride", "");
        dir.delete();
        dir.mkdirs();
        java.io.File ride = new java.io.File(dir, "ride"), sw = new java.io.File(dir, "on"), up = new java.io.File(dir, "up"),
            cfg = new java.io.File(dir, "hook.properties");
        java.io.FileWriter w = new java.io.FileWriter(ride);
        w.write("ride\n");
        w.close();
        w = new java.io.FileWriter(cfg);
        w.write("spy.keypanel=0\nspy.audio=0\nspy.display=0\nspy.vehicle=0\ntile=0\ncluster.probe=0\nbridge.port=17661\n");
        w.close();
        System.setProperty("mibcp.ridefile", ride.getPath());
        System.setProperty("mibcp.rideswitch", sw.getPath());
        System.setProperty("mibcp.config", cfg.getPath());
        System.setProperty("mibcp.upfile", up.getPath());
        System.setProperty("mibcp.upafter", "1");
        System.setProperty("mibcp.wait", "2");
        Ctx c = new Ctx();
        Activator act = new Activator();
        act.start(c);
        Hook.sleep(3000);
        boolean bridgeUp = canConnect(17661);
        check(!bridgeUp && up.exists(), "ride: no card switch -> the hook stays idle, the HMI-up mark is written");
        act.stop(c);
        up.delete();
        w = new java.io.FileWriter(sw);
        w.write("on\n");
        w.close();
        act = new Activator();
        act.start(c);
        Hook.sleep(1500);
        check(canConnect(17661) && up.exists(), "ride: card switch -> the hook starts with the card's settings (port 17661)");
        act.stop(c);
        Hook.sleep(200);
        for (String k : new String[] {"ridefile", "rideswitch", "config", "upfile", "upafter", "wait"}) {
            System.clearProperty("mibcp." + k);
        }
    }

    static boolean canConnect(int port) {
        try {
            java.net.Socket s = new java.net.Socket("127.0.0.1", port);
            s.close();
            return true;
        } catch (java.io.IOException e) {
            return false;
        }
    }

    /** The HMI's screen event dispatcher: records what reaches it. */
    static class FakeViewDispatcher implements de.vw.mib.event.dispatcher.ViewEventDispatcher {
        final java.util.Vector got = new java.util.Vector();

        public void createAndSubmitHMIEvent(int id) {
            got.addElement("create " + id);
        }

        public void submitEvent(de.vw.mib.event.HMIEvent e) {
            got.addElement(e == null ? "submit null" : "submit " + e.getId());
        }

        public void invoke(Runnable r) {
            got.addElement("invoke");
            r.run();
        }
    }

    static class FakeDatapoolDispatcher implements de.vw.mib.event.dispatcher.DatapoolEventDispatcher {
        final java.util.Vector got = new java.util.Vector();

        public void createAndSubmitDatapoolUpdateEvent(int id, boolean v) {
            got.addElement(id + "=" + v);
        }

        public void invoke(Runnable r) {
            r.run();
        }
    }

    static de.vw.mib.event.HMIEvent hmiEvent(final int id) {
        return new de.vw.mib.event.HMIEvent() {
            public int getId() {
                return id;
            }

            public int getType() {
                return 1;
            }
        };
    }

    /** Cluster.probe: read only, finds the units by the HMI's field names, bounded, cycle-safe. */
    static void testCluster() {
        final java.util.ArrayList got = new java.util.ArrayList();
        Cluster.Out out = new Cluster.Out() {
            public void line(String t) {
                got.add(t);
            }
        };
        de.vw.mib.asl.internal.bap.ServiceManager.serviceManager = null;
        Cluster.probe(out, 100);
        check(got.size() == 1 && ((String) got.get(0)).indexOf("not started") > 0, "cluster: no BAP -> one line, nothing else");
        java.util.ArrayList units = new java.util.ArrayList();
        units.add("MflUnit");
        de.vw.mib.bap.mqbab.audiosd.AudioSDFunctionControlUnit au = new de.vw.mib.bap.mqbab.audiosd.AudioSDFunctionControlUnit(
                new Object[] {new de.vw.mib.bap.mqbab.audiosd.AudioSDFunctionControlUnit(new Object[0])});
        units.add(au);
        de.vw.mib.asl.internal.bap.ServiceManager sm = new de.vw.mib.asl.internal.bap.ServiceManager();
        sm.bapDispatcher = new de.vw.mib.bap.internal.dispatcher.BAPDispatcherTarget(units);
        de.vw.mib.asl.internal.bap.ServiceManager.serviceManager = sm;
        got.clear();
        int n = Cluster.probe(out, 200);
        String all = got.toString();
        check(all.indexOf("CLUSTER unit 1 de.vw.mib.bap.mqbab.audiosd.AudioSDFunctionControlUnit") >= 0
                && all.indexOf("CLUSTER u1.controlUnitName = \"AudioSD\"") >= 0 && all.indexOf("CLUSTER u1.state = 3") >= 0,
                "cluster: units listed, the audio unit's fields read " + n);
        check(all.indexOf("CLUSTER u1.stages [1]") >= 0 && all.indexOf("CLUSTER u1.stages[0].controlUnitName") >= 0,
                "cluster: stages array entered");
        check(n < 60, "cluster: the cycle (self) did not loop (" + n + " lines)");
        got.clear();
        Cluster.probe(out, 5);
        check(got.size() == 6, "cluster: line budget kept (" + got.size() + ")");
        de.vw.mib.asl.internal.bap.ServiceManager.serviceManager = null;

        // the song: found by what it can do, filled as the HMI fills USB/BT music, sent once
        de.vw.mib.bap.mqbab.audiosd.functions.CurrentStationInfo stage = new de.vw.mib.bap.mqbab.audiosd.functions.CurrentStationInfo();
        java.util.ArrayList units2 = new java.util.ArrayList();
        units2.add(new de.vw.mib.bap.mqbab.audiosd.AudioSDFunctionControlUnit(new Object[] {"x", stage}));
        de.vw.mib.asl.internal.bap.ServiceManager sm2 = new de.vw.mib.asl.internal.bap.ServiceManager();
        sm2.bapDispatcher = new de.vw.mib.bap.internal.dispatcher.BAPDispatcherTarget(units2);
        de.vw.mib.asl.internal.bap.ServiceManager.serviceManager = sm2;
        String r = Cluster.song("Mwanga", "LB74", "");
        de.vw.mib.bap.mqbab.generated.audiosd.serializer.CurrentStationInfo_Status st = stage.sent;
        check(r.indexOf("CLUSTER song sent via de.vw.mib.bap.mqbab.audiosd.functions.CurrentStationInfo -> true") >= 0 && st != null
                && "Mwanga".equals(st.primaryInformation.content) && st.pi_Type == 72 && st.pi_Id == 0
                && "LB74".equals(st.secondaryInformation.content) && st.si_Type == 73
                && "".equals(st.tertiaryInformation.content) && st.ti_Type == 0 && st.qi_Type == 0, "cluster: song sent as for USB music " + r);
        Cluster.song("", "", "");
        check(stage.sends == 2 && "".equals(stage.sent.primaryInformation.content) && stage.sent.pi_Type == 0,
                "cluster: cleared = no information (as for AUX)");
        got.clear();
        Cluster.probe(out, 300);
        check(got.toString().indexOf("getCurrentAudioSource() = 3") >= 0, "cluster: stage readers logged " + got.size());
        de.vw.mib.asl.internal.bap.ServiceManager.serviceManager = null;
        // the source: CarPlay as a media player while the song shows, the HMI's own back after
        de.vw.mib.bap.mqbab.audiosd.functions.ActiveSource as = new de.vw.mib.bap.mqbab.audiosd.functions.ActiveSource();
        de.vw.mib.bap.mqbab.audiosd.functions.ActiveSourceName an = new de.vw.mib.bap.mqbab.audiosd.functions.ActiveSourceName();
        units2.clear();
        units2.add(new de.vw.mib.bap.mqbab.audiosd.AudioSDFunctionControlUnit(new Object[] {stage, as, an}));
        de.vw.mib.asl.internal.bap.ServiceManager.serviceManager = sm2;
        Cluster.forgetSong();
        String rs = Cluster.source(16, "CarPlay");
        check(rs.indexOf("CLUSTER source type 16 sent") >= 0 && as.sent.sourceType == 16 && as.sent.sourceList_Reference == 5
                && as.sent.list_State == 3 && "CarPlay".equals(an.sent.sourceName.content), "cluster: source 16 'CarPlay', the HMI's reference kept " + rs);
        Cluster.source(16, "CarPlay");
        rs = Cluster.source(0, "CarPlay");
        check(rs.indexOf("the HMI's own back") >= 0 && as.sent.sourceType == 13 && as.sent.sourceList_Reference == 5
                && "".equals(an.sent.sourceName.content), "cluster: source put back to the HMI's AUX " + rs);
        check(Cluster.source(0, "x").indexOf("nothing to put back") >= 0, "cluster: nothing to put back twice");
        // CL_SONG's 4th field: the phone kind is the source name the cluster shows
        Hook ch = new Hook(new Ctx());
        ch.set("log", "-");
        ch.set("cluster.song", "1");
        ch.set("cluster.source", "16");
        ch.command("CL_SONG Song|Artist|Album|Android Auto");
        check("Android Auto".equals(an.sent.sourceName.content) && "Song".equals(stage.sent.primaryInformation.content),
                "cluster: CL_SONG with source 'Android Auto' -> the cluster's source name " + an.sent.sourceName.content);
        ch.command("CL_SONG Song|Artist|Album|CarPlay");
        check("CarPlay".equals(an.sent.sourceName.content), "cluster: the phone kind changed -> the source name again");
        int names = an.sends;
        ch.command("CL_SONG Song 2|Artist|Album");
        check(an.sends == names && "Song 2".equals(stage.sent.primaryInformation.content),
                "cluster: 3 fields (older carplayd) -> the configured name, not sent again");
        // drives 11-13: the HMI's own stages send their source/song again; the keeper
        // (every 2 s while CarPlay's music plays) puts ours back, sends nothing otherwise
        int songSends = stage.sends, srcSends = as.sends;
        check(Cluster.keep(16, "CarPlay", "Song 2", "Artist", "Album") == null && stage.sends == songSends && as.sends == srcSends,
            "cluster keep: ours still there -> nothing sent");
        de.vw.mib.bap.mqbab.generated.audiosd.serializer.CurrentStationInfo_Status hmiSong =
            new de.vw.mib.bap.mqbab.generated.audiosd.serializer.CurrentStationInfo_Status();
        hmiSong.primaryInformation.content = "loading";
        stage.sent = hmiSong; /* the HMI sent its own */
        de.vw.mib.bap.mqbab.generated.audiosd.serializer.ActiveSource_Status hmiSrc =
            new de.vw.mib.bap.mqbab.generated.audiosd.serializer.ActiveSource_Status();
        hmiSrc.sourceType = 20;
        hmiSrc.sourceList_Reference = 7;
        as.hmiSends(hmiSrc);
        String rk = Cluster.keep(16, "CarPlay", "Song 2", "Artist", "Album");
        check(rk != null && rk.indexOf("the HMI had set source type 20") >= 0 && rk.indexOf("song had been replaced") >= 0
                && as.sent.sourceType == 16 && "Song 2".equals(stage.sent.primaryInformation.content)
                && "CarPlay".equals(an.sent.sourceName.content), "cluster keep: the HMI's source and song replaced -> ours again " + rk);
        ch.command("CL_CLEAR");
        check("".equals(an.sent.sourceName.content), "cluster: CL_CLEAR -> the source name cleared");
        check(as.sent.sourceType == 20 && as.sent.sourceList_Reference == 7,
            "cluster: CL_CLEAR puts back the HMI's NEWEST source (the one the keeper replaced)");
        // carplayd ends without CL_CLEAR: the client's leaving clears it (not another client's)
        ch.command("CL_SONG Song|Artist|Album|CarPlay");
        final Hook chf = ch;
        final String[] gone = new String[1];
        Thread other = new Thread(new Runnable() {
            public void run() {
                gone[0] = chf.command("CLIENT_GONE");
            }
        });
        other.start();
        try {
            other.join();
        } catch (InterruptedException e) {
            // no
        }
        check("OK".equals(gone[0]) && as.sent.sourceType == 16, "cluster: another client leaving -> CarPlay's song stays");
        String g2 = ch.command("CLIENT_GONE");
        check(g2.startsWith("OK") && as.sent.sourceType != 16 && "".equals(stage.sent.primaryInformation.content),
            "cluster: carplayd gone without CL_CLEAR -> the HMI's own back " + g2 + " src " + as.sent.sourceType + " song [" + stage.sent.primaryInformation.content + "]");
        // drive 12: CarPlay's caller on the cluster's phone page (Telephone CallState + CallInfo)
        de.vw.mib.bap.mqbab.telephone.functions.CallState cs = new de.vw.mib.bap.mqbab.telephone.functions.CallState();
        de.vw.mib.bap.mqbab.telephone.functions.CallInfo ci = new de.vw.mib.bap.mqbab.telephone.functions.CallInfo();
        units2.add(new de.vw.mib.bap.mqbab.telephone.TelephoneFunctionControlUnit(new Object[] {cs, ci}));
        String rc = ch.command("CL_CALL 1|Robin|+155501001234");
        check(cs.sent != null && cs.sent.callState0 == 1 && cs.sent.callType0 == 1 && ci.sent != null
                && "Robin".equals(ci.sent.pbName0.content) && "+155501001234".equals(ci.sent.telNumber0.content) && ci.sent.category0 == 0,
            "cluster call: ringing, name and number on the phone page " + rc);
        int csn = cs.sends, cin = ci.sends;
        check(ch.command("CL_CALL 1|Robin|+155501001234").indexOf("unchanged") > 0 && cs.sends == csn && ci.sends == cin,
            "cluster call: the same again -> nothing sent (the HMI's dedupe)");
        cs.context.adapter(cs.functionId()).currentValue = new de.vw.mib.bap.mqbab.generated.telephone.serializer.CallState_Status();
        check(Cluster.call(1, "Robin", "+155501001234") != null && cs.sent.callState0 == 1 && cs.sends == csn + 1,
            "cluster call: the HMI sent its idle state -> the keeper puts ours back");
        ch.command("CL_CALL 2|Robin|+155501001234");
        check(cs.sent.callState0 == 2 && ci.sends == cin, "cluster call: answered -> active, the name not sent again");
        String re = ch.command("CL_CALL_END");
        check(cs.sent.callState0 == 0 && "".equals(ci.sent.pbName0.content) && re.indexOf("phone page back") > 0,
            "cluster call: over -> the HMI's own (idle, no name) back " + re);
        check(ch.command("CL_CALL_END").indexOf("no call out") > 0, "cluster call: over twice -> nothing sent");
        ch.command("CL_CALL 3|Sasha|+155588");
        check(cs.sent.callState0 == 3 && "Sasha".equals(ci.sent.pbName0.content), "cluster call: dialing out");
        ch.command("CLIENT_GONE");
        check(cs.sent.callState0 == 0 && "".equals(ci.sent.pbName0.content), "cluster call: carplayd gone during a call -> the HMI's own back");
        ch.set("cluster.call", "0");
        check(ch.command("CL_CALL 1|x|1").startsWith("ERR"), "cluster call: cluster.call=0 -> off");
        ch.set("cluster.call", "1");
        // KEYS <owned> <context> <phone> (carplayd 2026-11-15) and the old KEYS 1/0
        ch.set("keys.takeover", "0");
        ch.command("KEYS 0 251 1");
        Keys.context(251);
        check(!Keys.active() && Keys.screen(), "keys cmd: no takeover, phone there, our context 251 shown -> the hidden screen is protected");
        Keys.context(0);
        check(!Keys.screen(), "keys cmd: the car's screen shown -> not protected");
        ch.command("KEYS 0 251 0");
        Keys.context(251);
        check(!Keys.screen(), "keys cmd: no phone -> not protected");
        ch.set("keys.takeover", "1");
        ch.command("KEYS 1");
        check(Keys.active() && Keys.screen(), "keys cmd: the old KEYS 1 -> keys taken and phone there");
        ch.command("KEYS 0");
        check(!Keys.active() && !Keys.screen(), "keys cmd: the old KEYS 0 -> all back");
        Keys.ownContext(250);
        Keys.context(-1);
        // the car's own route state, read (only) through the NavSD stage
        de.vw.mib.bap.mqbab.navsd.RGStatus rg = new de.vw.mib.bap.mqbab.navsd.RGStatus();
        units2.add(new de.vw.mib.bap.mqbab.navsd.NavSDFunctionControlUnit(new Object[] {"x", rg}));
        check(Cluster.routeState() == 0, "cluster: route state read, none");
        rg.state = 2;
        check(Cluster.routeState() == 2, "cluster: route state follows the car's navigation");
        de.vw.mib.asl.internal.bap.ServiceManager.serviceManager = null;
        Cluster.forgetSong();
        int before = stage.sends;
        check(Cluster.song("a", "b", "c").indexOf("no AudioSD CurrentStationInfo stage found") >= 0 && stage.sends == before,
                "cluster: no BAP units -> nothing sent, one line");
    }

    /** Keys: the HMI's key listener behind a filter; CarPlay's keys held back only while active. */
    static void testKeys() throws Exception {
        de.esolutions.fw.dsi.base.FakeKeyDispatcher d = new de.esolutions.fw.dsi.base.FakeKeyDispatcher();
        de.vw.mib.asl.internal.system.AslTargetSystemKeyPanelHandling hmi = new de.vw.mib.asl.internal.system.AslTargetSystemKeyPanelHandling();
        final java.util.Vector spyGot = new java.util.Vector();
        Spies.KeyPanel spy = new Spies.KeyPanel(new Spies.Sink() {
            public void event(String e) {
                spyGot.addElement(e);
            }
        });
        d.confirmedListeners.add(1, hmi);
        d.confirmedListeners.add(1, spy);
        Keys.configure(null, "4:50,4:53,1:1", spy, null);
        int n = Keys.wrap(d, 1, "de.vw.mib");
        check(n == 1 && d.confirmedListeners.set(1).contains(spy) && !d.confirmedListeners.set(1).contains(hmi)
                && d.confirmedListeners.set(1).size() == 2, "keys: the HMI's listener wrapped, ours untouched");
        d.updateKey(4, 50, 1, 1);
        d.updateKey(4, 50, 0, 1);
        check(hmi.got.size() == 2, "keys: not active -> the HMI gets everything " + hmi.got);
        Keys.setActive(true);
        hmi.got.removeAllElements();
        spyGot.removeAllElements();
        d.updateKey(4, 50, 1, 1);
        d.updateKey(4, 50, 3, 1);
        d.updateKey(4, 50, 0, 1);
        d.updateKey(1, 1, 1, 1);
        d.updateKey(1, 1, 0, 1);
        d.updateKey(4, 40, 1, 1);
        d.updateKey(4, 40, 0, 1);
        check(hmi.got.toString().equals("[4:40:1, 4:40:0]"), "keys: active -> voice/MEDIA held back, OK passed " + hmi.got);
        check(spyGot.size() == 7, "keys: our spy still sees every key (" + spyGot.size() + ")");
        hmi.got.removeAllElements();
        Keys.setActive(false);
        d.updateKey(4, 53, 1, 1);
        Keys.setActive(true);
        d.updateKey(4, 53, 0, 1);
        check(hmi.got.toString().equals("[4:53:1, 4:53:0]"), "keys: pressed before CarPlay took them -> its release passed " + hmi.got);
        Keys.clientGone(Thread.currentThread());
        hmi.got.removeAllElements();
        d.updateKey(4, 53, 1, 1);
        check(!Keys.active() && hmi.got.size() == 1, "keys: the owner (carplayd) gone -> the car has the keys again");
        /* drive 15: the key panel's service came again and the HMI subscribed its listener again */
        Keys.setActive(true);
        d.confirmedListeners.add(1, hmi);
        int n2 = Keys.wrap(d, 1, "de.vw.mib");
        hmi.got.removeAllElements();
        d.updateKey(4, 50, 1, 1);
        d.updateKey(4, 40, 1, 1);
        check(n2 == 0 && !d.confirmedListeners.set(1).contains(hmi) && d.confirmedListeners.set(1).size() == 2
                && hmi.got.toString().equals("[4:40:1]"),
            "keys: the HMI's listener subscribed again -> its second copy taken out, keys once and still filtered " + hmi.got);
        d.updateKey(4, 50, 0, 1);
        d.updateKey(4, 40, 0, 1);
        Keys.setActive(false);
        Keys.remove();
        check(d.confirmedListeners.set(1).contains(hmi) && d.confirmedListeners.set(1).size() == 2, "keys: removed -> the HMI's listener back");
    }

    /** Drives 20/21/25: while CarPlay's picture is on screen the HMI's hidden screen gets no touch,
     * no right knob and no RADIO; everything else, and everything on the car's own screen, passes. */
    static void testScreenKeys() throws Exception {
        de.esolutions.fw.dsi.base.FakeKeyDispatcher d = new de.esolutions.fw.dsi.base.FakeKeyDispatcher();
        de.vw.mib.asl.internal.system.AslTargetSystemKeyPanelHandling hmi = new de.vw.mib.asl.internal.system.AslTargetSystemKeyPanelHandling();
        final java.util.Vector spyGot = new java.util.Vector();
        Spies.KeyPanel spy = new Spies.KeyPanel(new Spies.Sink() {
            public void event(String e) {
                spyGot.addElement(e);
            }
        });
        int[] at = {1, 2, 13};
        for (int i = 0; i < at.length; i++) {
            d.confirmedListeners.add(at[i], hmi);
            d.confirmedListeners.add(at[i], spy);
        }
        Keys.configure(null, "", null, true, spy, null); /* keys.takeover off: the screen protection still works */
        int n = Keys.wrapAll(d);
        check(n == 3 && !d.confirmedListeners.set(13).contains(hmi) && d.confirmedListeners.set(13).contains(spy),
            "screen: the HMI's listener wrapped for keys, knob and touch (" + n + ")");
        Keys.ownContext(250);
        Keys.context(0);
        Keys.setActive(false, true); /* KEYS 1 without takeover */
        d.updateGesture(13, 4, 100, 100);
        d.updateGesture(13, 1, 100, 100);
        d.updateEncoder(1, 16, 1, 1);
        d.updateKey(1, 15, 1, 1);
        d.updateKey(1, 15, 0, 1);
        check(hmi.got.toString().equals("[touch4, touch1, enc1:16:1, 1:15:1, 1:15:0]"),
            "screen: the car's own screen shown -> the HMI gets touch, knob, RADIO " + hmi.got);
        hmi.got.removeAllElements();
        spyGot.removeAllElements();
        Keys.context(250);
        d.updateGesture(13, 4, 100, 100);
        d.updateGesture(13, 5, 120, 100);
        d.updateGesture(13, 3, 140, 100);
        d.updateEncoder(1, 16, -2, 1);
        d.updateEncoder(1, 17, 1, 1); /* the volume knob */
        d.updateKey(1, 16, 1, 1);
        d.updateKey(1, 16, 0, 1);
        d.updateKey(1, 15, 1, 1);
        d.updateKey(1, 15, 0, 1);
        d.updateKey(1, 78, 1, 1); /* MENU */
        d.updateKey(1, 78, 0, 1);
        check(hmi.got.toString().equals("[enc1:17:1, 1:78:1, 1:78:0]"),
            "screen: CarPlay shown -> touch, right knob, RADIO held back; volume and MENU passed " + hmi.got);
        check(spyGot.size() >= 11, "screen: our spy (carplayd) still gets all of them (" + spyGot.size() + ")");
        hmi.got.removeAllElements();
        d.updateGesture(13, 4, 10, 10); /* a touch on CarPlay ... */
        Keys.context(0); /* ... the car's screen comes meanwhile */
        d.updateGesture(13, 1, 10, 10);
        Keys.context(250);
        d.updateKey(1, 15, 1, 1); /* RADIO pressed on CarPlay ... */
        Keys.context(0);
        d.updateKey(1, 15, 0, 1); /* ... released on the car's screen */
        check(hmi.got.size() == 0, "screen: a touch / key that began on CarPlay stays held back to its end " + hmi.got);
        d.updateGesture(13, 4, 10, 10); /* a touch on the car's screen ... */
        Keys.context(250);
        d.updateGesture(13, 1, 10, 10); /* ... ends after CarPlay came */
        check(hmi.got.toString().equals("[touch4, touch1]"), "screen: a touch that began on the car's screen goes to it whole " + hmi.got);
        hmi.got.removeAllElements();
        Keys.clientGone(Thread.currentThread());
        d.updateGesture(13, 4, 10, 10);
        d.updateGesture(13, 1, 10, 10);
        check(hmi.got.size() == 2, "screen: carplayd gone -> the HMI gets touches again (" + hmi.got + ")");
        hmi.got.removeAllElements();
        Keys.setActive(false, true);
        Keys.ownContext(251);
        d.updateGesture(13, 4, 10, 10);
        check(hmi.got.size() == 1, "screen: another context than carplayd's own -> passed");
        d.updateGesture(13, 1, 10, 10);
        Keys.ownContext(250);
        /* standby (drive 15): the HMI subscribed again; the re-wrap runs on the dispatch thread */
        d.confirmedListeners.add(13, hmi);
        Keys.testDispatcher = d;
        Keys.rewrapSoon();
        hmi.got.removeAllElements();
        d.updateGesture(13, 4, 10, 10); /* our spy's callback does the re-wrap; the HMI's raw copy got this one */
        d.updateGesture(13, 1, 10, 10);
        check(!d.confirmedListeners.set(13).contains(hmi) && hmi.got.size() == 1,
            "screen: after the HMI came again its raw copy is taken out at the next event " + hmi.got);
        Keys.setActive(false, false);
        hmi.got.removeAllElements();
        d.updateGesture(13, 4, 10, 10);
        check(hmi.got.size() == 1, "screen: no phone (KEYS 0) -> passed");
        Keys.remove();
        check(d.confirmedListeners.set(13).contains(hmi) && d.confirmedListeners.set(2).contains(hmi), "screen: removed -> the HMI's listeners back");
        Keys.context(-1);
        Keys.testDispatcher = null;
    }

    /** Spies.Power: only a change from on into standby/off is a switch-off (drives 9/10) */
    static void powerRules() {
        final int[] offs = {0};
        final java.util.Vector ev = new java.util.Vector();
        Spies.Sink sink = new Spies.Sink() {
            public void event(String line) {
                ev.addElement(line);
            }
        };
        Runnable off = new Runnable() {
            public void run() {
                offs[0]++;
            }
        };
        Spies.Power p = new Spies.Power(sink, off);
        p.updatePowerManagementState(2, 0, 1); /* first report: standby (a door wake starts so?) */
        check(offs[0] == 0 && "PM_STATE 2 0 1".equals(ev.elementAt(0)), "power: the first report only sets the state " + ev);
        p.updatePowerManagementState(1, 0, 1); /* on */
        check(offs[0] == 0, "power: standby -> on is no switch-off");
        p.updateClampSignal(new org.dsi.ifc.powermanagement.ClampSignal(true, false, false, false), 1);
        check(offs[0] == 0 && ev.lastElement().toString().startsWith("PM_CLAMP S 1 15 0"), "power: clamp 15 off alone is no switch-off");
        p.updatePowerManagementState(2, 0, 1); /* on -> standby */
        check(offs[0] == 1, "power: on -> standby = the car switches the unit off");
        p.updatePowerManagementState(1, 0, 1);
        p.updatePowerManagementState(0, 0, 1);
        check(offs[0] == 1, "power: told once per start");
        Spies.Power q = new Spies.Power(sink, off);
        q.updatePowerManagementState(1, 0, 1);
        q.updatePowerManagementState(3, 0, 1); /* critical temperature: not a switch-off */
        check(offs[0] == 1, "power: other states (temperature) are no switch-off");
        q.updatePowerManagementState(9, 0, 1); /* power-save standby */
        check(offs[0] == 2, "power: on -> power-save standby counts too");
        /* drive 15: a start from power-save standby, fully on 51 s later */
        final int[] ons = {0};
        Runnable on = new Runnable() {
            public void run() {
                ons[0]++;
            }
        };
        Spies.Power w = new Spies.Power(sink, off, on);
        w.updatePowerManagementState(9, 7, 1);
        w.updatePowerManagementState(0, 7, 1);
        w.updatePowerManagementState(9, 7, 1);
        check(ons[0] == 0, "power: standby / off back and forth is no switch-on");
        w.updatePowerManagementState(1, 7, 1);
        check(ons[0] == 1, "power: standby -> on = switched on (spies subscribe again)");
        w.updatePowerManagementState(3, 7, 1);
        w.updatePowerManagementState(1, 7, 1);
        check(ons[0] == 1, "power: temperature -> on is no switch-on");
        Spies.Power x = new Spies.Power(sink, off, on);
        x.updatePowerManagementState(1, 7, 1);
        check(ons[0] == 1, "power: a start that is on at once is no switch-on");
        /* drives 18/19/22/26/27 (2026-11-15): woken by unlocking (9), no ignition, 9 -> 0, unit off */
        final int[] sb = {0};
        Runnable stb = new Runnable() {
            public void run() {
                sb[0]++;
            }
        };
        int o0 = offs[0];
        Spies.Power y = new Spies.Power(sink, off).standbyStart(stb);
        y.updatePowerManagementState(9, 7, 1);
        check(sb[0] == 1 && offs[0] == o0, "power: a start woken in standby is told (standby start), no switch-off yet");
        y.updatePowerManagementState(0, 7, 1);
        check(offs[0] == o0 + 1, "power: standby -> off = the car switches the unit off (a short wake is no failed start)");
        y.updatePowerManagementState(9, 7, 1);
        check(sb[0] == 1 && offs[0] == o0 + 1, "power: standby start and switch-off told once");
        Spies.Power z = new Spies.Power(sink, off).standbyStart(stb);
        z.updatePowerManagementState(1, 7, 1);
        check(sb[0] == 1, "power: a start that is on at once is no standby start");
        z.updatePowerManagementState(3, 7, 1);
        check(offs[0] == o0 + 1, "power: on -> temperature is still no switch-off");
    }

    public static void main(String[] a) throws Exception {
        Log.toStdout();
        // the provider must exist before the HMI's MirrorLinkTarget starts: registered
        // synchronously in start(), without waiting for the SD card
        boolean[] r = activatorRegisters(null, "");
        check(r[0] && r[1], "activator: provider registered at once, also without SD card config");
        java.io.File cfg = java.io.File.createTempFile("mibcp", ".properties");
        r = activatorRegisters(cfg.getPath(), "");
        check(r[0] && r[1], "activator: SD config present -> stays active");
        r = activatorRegisters(cfg.getPath(), "enabled=0\n");
        // r[0] is not checked: the config thread may read the card before the
        // test looks (registration at once is checked above)
        check(!r[1], "activator: enabled=0 on the card -> hook stops, provider withdrawn");
        cfg.delete();
        r = activatorRegisters(null, "", "0");
        check(!r[0] && !r[1], "activator: MirrorLink provider off (mirrorlink=0)");
        Hook defaults = new Hook(new Ctx());
        check("0".equals(defaults.get("mirrorlink")), "default: no DSIMirrorLink provider (own screen since run 7)");
        check("1".equals(defaults.get("spy.power")), "default: the power state is watched (short power-ons)");
        powerRules();

        Ctx ctx = new Ctx();
        KeyPanelProvider kp = new KeyPanelProvider();
        ServiceRegistration kpReg = ctx.registerService("org.dsi.ifc.keypanel.DSIKeyPanel", kp, Dsi.props("org.dsi.ifc.keypanel.DSIKeyPanel", 0));
        VehicleProvider vp = new VehicleProvider();
        ctx.registerService("org.dsi.ifc.generalvehiclestates.DSIGeneralVehicleStates", vp,
            Dsi.props("org.dsi.ifc.generalvehiclestates.DSIGeneralVehicleStates", 0));

        Hook hook = new Hook(ctx);
        hook.set("mirrorlink", "1"); // the MirrorLink provider is still tested (off by default)
        hook.set("log", "-");
        hook.set("bridge.port", "17655");
        hook.set("spy.audio", "0");
        hook.set("spy.display", "0");
        // the HMI's dispatchers exist before the hook starts (late-load bundle)
        FakeViewDispatcher hmiView = new FakeViewDispatcher();
        FakeDatapoolDispatcher hmiDp = new FakeDatapoolDispatcher();
        de.vw.mib.view.internal.ServiceManager.viewEventDispatcher = hmiView;
        de.vw.mib.datapool.internal.ServiceManager.eventDispatcher = hmiDp;
        hook.start();
        Hook.sleep(300);

        // HMI side discovers the provider like DSISkeletonTarget: objectClass org.dsi.ifc.* with DEVICE_INSTANCE
        ServiceReference[] mlRefs = ctx.getServiceReferences("org.dsi.ifc.mirrorlink.DSIMirrorLink", "(DEVICE_INSTANCE=0)");
        check(mlRefs != null && mlRefs.length == 1, "DSIMirrorLink provider registered with DEVICE_INSTANCE 0");
        check(mlRefs != null && "org.dsi.ifc.mirrorlink.DSIMirrorLink".equals(mlRefs[0].getProperty("DEVICE_NAME")), "provider DEVICE_NAME");
        DSIMirrorLink ml = (DSIMirrorLink) ctx.getService(mlRefs[0]);

        // HMI registers its response listener (OSGi) and its notification listener (setNotification)
        HmiListener hmi = new HmiListener();
        ctx.registerService("org.dsi.ifc.base.DSIListener", hmi, Dsi.props("org.dsi.ifc.mirrorlink.DSIMirrorLinkListener", 0));
        ml.setNotification(new int[] {1, 3, 4, 5, 10, 11}, hmi);
        waitFor(hmi, "updateDiscoveredDevices");
        check(hmi.has("updateDiscoveredDevices 0 1"), "no phone yet: empty device list, valid flag 1");

        // keypanel spy attached
        long end = System.currentTimeMillis() + 5000;
        while (kp.ls.isEmpty() && System.currentTimeMillis() < end) {
            Hook.sleep(50);
        }
        check(!kp.ls.isEmpty() && kp.attrs != null && kp.attrs.length == 4 && kp.attrs[2] == 13, "keypanel spy: setNotification(1,2,13,18)");
        ServiceReference[] kpl = ctx.getServiceReferences("org.dsi.ifc.base.DSIListener", "(DEVICE_NAME=org.dsi.ifc.keypanel.DSIKeyPanelListener)");
        check(kpl != null && kpl.length == 1, "keypanel listener registered as OSGi DSIListener");

        /* drive 15: the key panel's service lost its connection and came again
         * (AbstractProvider: unregister, register) - our spy subscribes again */
        Object spyL = kp.ls.get(0);
        kpReg.unregister();
        KeyPanelProvider kp2 = new KeyPanelProvider();
        ctx.registerService("org.dsi.ifc.keypanel.DSIKeyPanel", kp2, Dsi.props("org.dsi.ifc.keypanel.DSIKeyPanel", 0));
        end = System.currentTimeMillis() + 6000;
        while (kp2.ls.isEmpty() && System.currentTimeMillis() < end) {
            Hook.sleep(50);
        }
        check(kp2.ls.contains(spyL) && kp2.attrs != null && kp2.attrs.length == 4 && hook.again().refreshes >= 1,
            "keypanel service again: our spy subscribed to it again within ~2 s");
        kpl = ctx.getServiceReferences("org.dsi.ifc.base.DSIListener", "(DEVICE_NAME=org.dsi.ifc.keypanel.DSIKeyPanelListener)");
        check(kpl != null && kpl.length == 1, "keypanel service again: our listener not registered twice");
        kp = kp2;

        Client c = new Client(17655);
        check("HELLO mibcp 1".equals(c.in.readLine()), "bridge hello");
        check("OK PONG".equals(c.cmd("PING")), "bridge ping");
        hook.event("DM_ACTIVE_CONTEXT 0 0 0");
        Client second = new Client(17655);
        check("HELLO mibcp 1".equals(second.in.readLine()) && "EV DM_ACTIVE_CONTEXT 0 0 0".equals(second.in.readLine()),
            "late client gets the active display context after HELLO");
        second.s.close();

        // day/night design: attr 16 subscribed, forwarded, replayed to later clients
        end = System.currentTimeMillis() + 5000;
        while (vp.ls.isEmpty() && System.currentTimeMillis() < end) {
            Hook.sleep(50);
        }
        boolean has16 = false;
        for (int i = 0; vp.attrs != null && i < vp.attrs.length; i++) {
            has16 |= vp.attrs[i] == 16;
        }
        check(!vp.ls.isEmpty() && has16, "vehicle spy: setNotification with ATTR_DISPLAYDAYNIGHTDESIGN (16)");
        DSIGeneralVehicleStatesListener vl = (DSIGeneralVehicleStatesListener) vp.ls.get(0);
        vl.updateDisplayDayNightDesign(true, 1);
        check(c.waitEvent("EV VS_NIGHT 1 1"), "night design forwarded to bridge");
        vl.updateIllumination(new IlluminationData(), 1);
        check(c.waitEvent("EV VS_ILLUMINATION 0 0 0 1"), "illumination forwarded to bridge");
        Client third = new Client(17655);
        check("HELLO mibcp 1".equals(third.in.readLine()) && "EV DM_ACTIVE_CONTEXT 0 0 0".equals(third.in.readLine())
            && "EV VS_NIGHT 1 1".equals(third.in.readLine()), "late client gets the night design after HELLO");
        third.s.close();

        // touch through the keypanel spy reaches the bridge
        ((DSIKeyPanelListener) kp.ls.get(0)).updateGesture(1, 4, 400, 240, 0, 0, 0, 1);
        check(c.waitEvent("EV KP_GESTURE 1 4 400 240 0 0 0 1"), "keypanel gesture forwarded to bridge");

        // OSGi watch: reports MirrorLink services/listeners only (shows on the car when the HMI picks us up)
        ctx.registerService("org.dsi.ifc.base.DSIListener", new HmiListener(), Dsi.props("org.dsi.ifc.keypanel.DSIKeyPanelListener", 1));
        ServiceRegistration late = ctx.registerService("org.dsi.ifc.base.DSIListener", new HmiListener(),
            Dsi.props("org.dsi.ifc.mirrorlink.DSIMirrorLinkListener", 1));
        String ev = c.nextEvent("EV OSGI");
        check(("EV OSGI REGISTERED org.dsi.ifc.base.DSIListener org.dsi.ifc.mirrorlink.DSIMirrorLinkListener 1").equals(ev),
            "osgi watch: HMI MirrorLink listener reported, other listeners ignored (" + ev + ")");
        late.unregister();
        check(c.waitEvent("EV OSGI UNREGISTERING org.dsi.ifc.base.DSIListener"), "osgi watch: listener removal reported");

        // native program: phone connected
        check("OK".equals(c.cmd("DEVICE iPhone")), "DEVICE command");
        waitFor(hmi, "updateDiscoveredDevices 1");
        check(hmi.has("updateDiscoveredDevices 1 1") && hmi.devices.length == 1 && "iPhone".equals(hmi.devices[0].deviceName),
            "device list has the phone");
        waitFor(hmi, "updateAvailableApplicationsList 1");
        check(hmi.has("updateAvailableApplicationsList 1 1"), "one app available");

        // HMI flow as MirrorLinkController drives it
        ClientCapabilities cc = new ClientCapabilities();
        cc.displayCapabilities = new DisplayCapabilities();
        cc.displayCapabilities.screenWidthInPx = 800;
        cc.displayCapabilities.screenHeightInPx = 480;
        ml.requestClientCapabilities(cc);
        waitFor(hmi, "responseClientCapabilities");
        check(hmi.has("responseClientCapabilities 0"), "client capabilities OK");

        ml.requestConnectDevice(1);
        waitFor(hmi, "updateDeviceConnectionStatus 1 1");
        check(hmi.has("responseConnectDevice 1 0"), "connect device OK");
        check(hmi.has("updateDeviceConnectionStatus 1 1 1"), "connection status CONNECTED");
        check(c.waitEvent("EV CONNECT"), "bridge told CONNECT");

        ml.requestAvailableApplicationsWindow(0, 10);
        waitFor(hmi, "responseAvailableApplicationsWindow");
        check(hmi.has("responseAvailableApplicationsWindow 0 1 0") && "Apple CarPlay".equals(hmi.apps[0].appName), "app list: Apple CarPlay");

        ml.requestLaunchApp(1);
        waitFor(hmi, "updateApplicationStatus");
        check(hmi.has("responseLaunchApp 1 0"), "launch OK");
        check(hmi.has("updateApplicationStatus 1 1 0 1"), "app in foreground");

        ml.requestUsableViewport(0, 0, 800, 480);
        ml.requestContextVisible(true);
        waitFor(hmi, "responseContextVisible");
        check(hmi.has("responseUsableViewPort 0 0 800 480 0"), "viewport response");
        check(hmi.has("responseContextVisible true 0"), "context visible response");
        check(c.waitEvent("EV VIEWPORT 0 0 800 480"), "bridge VIEWPORT");
        check(c.waitEvent("EV VISIBLE 1"), "bridge VISIBLE 1");

        ml.requestSendTouchEvents(new Event[] {new Event(120, 200, 0, 255)});
        ml.requestSendTouchEvents(new Event[] {new Event(120, 200, 0, 0)});
        waitFor(hmi, "responseSendTouchEvents");
        check(c.waitEvent("EV TOUCH 120 200 0 255") && c.waitEvent("EV TOUCH 120 200 0 0"), "touch press/release forwarded");

        // phone wants audio: HMI asks the sound ASL, then calls requestAudioConnectionAudible
        check("OK".equals(c.cmd("AUDIOREQ 0 1")), "AUDIOREQ command");
        waitFor(hmi, "updateAudioConnectionRequested");
        check(hmi.has("updateAudioConnectionRequested 0 true 1"), "audio request reaches HMI");
        ml.requestAudioConnectionAudible(0, true);
        check(c.waitEvent("EV AUDIBLE 0 1"), "bridge AUDIBLE 0 1");

        check(c.cmd("AM_REQ 117").startsWith("ERR"), "AM_REQ without audio service is refused");
        check(c.cmd("STATE").startsWith("OK device iPhone connected 1 app 1 visible 1"), "STATE");

        // phone gone
        check("OK".equals(c.cmd("NODEVICE")), "NODEVICE");
        waitFor(hmi, "updateDeviceConnectionStatus 1 0");
        check(hmi.has("updateDeviceConnectionStatus 1 0 1"), "disconnect status sent");

        c.cmd("QUIT");
        c = new Client(17655);
        c.in.readLine(); // HELLO
        // the MirrorLink tile: enabled (RAM datapool event), its press reaches the
        // bridge, every event still reaches the HMI unchanged and in order
        end = System.currentTimeMillis() + 5000;
        while (!(de.vw.mib.view.internal.ServiceManager.viewEventDispatcher instanceof Tile) && System.currentTimeMillis() < end) {
            Hook.sleep(50);
        }
        check(de.vw.mib.view.internal.ServiceManager.viewEventDispatcher instanceof Tile, "tile: wrapper is the screens' dispatcher");
        check(hmiDp.got.contains(Tile.DP_TILE_ENABLED + "=true"), "tile: datapool 23875 = true submitted");
        de.vw.mib.event.dispatcher.ViewEventDispatcher vd = de.vw.mib.view.internal.ServiceManager.viewEventDispatcher;
        vd.submitEvent(hmiEvent(1234));
        vd.submitEvent(hmiEvent(Tile.EV_TILE_PRESSED));
        vd.createAndSubmitHMIEvent(77);
        final boolean[] ran = new boolean[1];
        vd.invoke(new Runnable() {
            public void run() {
                ran[0] = true;
            }
        });
        check(c.waitEvent("EV ML_TILE 1"), "tile: press forwarded to the bridge");
        check(hmiView.got.toString().equals("[submit 1234, submit 3435, create 77, invoke]") && ran[0],
            "tile: every event reaches the HMI unchanged, in order (" + hmiView.got + ")");
        vd.submitEvent(null); // the HMI's own behaviour for null, not an exception from us
        check(hmiView.got.size() == 5 && "submit null".equals(hmiView.got.lastElement()), "tile: a null event is handed on as is");
        hook.stop();
        check(de.vw.mib.view.internal.ServiceManager.viewEventDispatcher == hmiView, "tile: stop puts the HMI's dispatcher back");
        testCluster();
        testKeys();
        testScreenKeys();
        testRide();
        System.out.println(failures == 0 ? "ALL TESTS PASSED" : (failures + " FAILURES"));
        System.exit(failures == 0 ? 0 : 1);
    }
}
