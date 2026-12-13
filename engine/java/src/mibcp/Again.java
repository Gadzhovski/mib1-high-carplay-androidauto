package mibcp;

import java.util.Hashtable;
import java.util.Vector;

import org.dsi.ifc.base.DSIBase;
import org.osgi.framework.BundleContext;
import org.osgi.framework.ServiceEvent;
import org.osgi.framework.ServiceListener;
import org.osgi.framework.ServiceReference;

/**
 * Our spies stay attached when the HMI's DSI services come again (drive 15,
 * 2026-11-12: a start from power-save standby - the car unlocked, the unit
 * fully on 51 s later - and from 0.1 s on the hook got no key, knob or tile
 * event for the whole drive, while every other start had dozens).
 *
 * The HMI's DSI provider (de.esolutions.fw.dsi.base.AbstractProvider,
 * decompiled) unregisters its OSGi service when its connection to the native
 * service is lost and registers it again when it is back; the native side then
 * has forgotten every notification. The HMI's own clients subscribe again when
 * the service comes back; we did not (one setNotification at the start).
 *
 * Now: every spy is remembered; when one of its services is registered again,
 * or the car switches the unit from standby to on, each spy subscribes again
 * (setNotification on the current providers, its listener registered for new
 * instances) and the HMI's key listener is wrapped again (Keys.rewrapSoon: on
 * the key panel's own dispatch thread, at its next event) - at
 * 2, 10 and 30 s after the latest reason (the HMI re-subscribes on its own
 * time). Subscribing an already subscribed listener again changes nothing
 * (the dispatcher keeps listeners in sets). Everything is logged ("DSI ...",
 * "REFRESH ...") so the drive log shows what happened.
 */
final class Again implements ServiceListener {
    static final String[] IFACES = {
        "org.dsi.ifc.keypanel.DSIKeyPanel", "org.dsi.ifc.audio.DSIAudioManagement",
        "org.dsi.ifc.displaymanagement.DSIDisplayManagement",
        "org.dsi.ifc.generalvehiclestates.DSIGeneralVehicleStates", "org.dsi.ifc.powermanagement.DSIPowerManagement"};
    static final long[] DELAYS = {2000, 10000, 30000};

    /** One spy: what it listens to and on which instances its listener is registered. */
    static final class Spy {
        final String iface, listenerIface;
        final Object listener;
        final int[] attrs;
        final Hashtable instances = new Hashtable(); /* Integer -> Boolean: listener registered */

        Spy(String iface, String listenerIface, Object listener, int[] attrs) {
            this.iface = iface;
            this.listenerIface = listenerIface;
            this.listener = listener;
            this.attrs = attrs;
        }
    }

    private final BundleContext ctx;
    private final Spies.Sink sink;
    private final Vector spies = new Vector();
    private final Object lock = new Object();
    private long[] due = new long[0]; /* when the next refreshes run */
    private String why = "";
    private Thread thread;
    private volatile boolean running = true;
    int refreshes; /* (tests) */

    Again(BundleContext ctx, Spies.Sink sink) {
        this.ctx = ctx;
        this.sink = sink;
    }

    static String filter() {
        String f = "(|";
        for (int i = 0; i < IFACES.length; i++) {
            f = S.c(new String[] {f, "(objectClass=", IFACES[i], ")"});
        }
        return S.c(f, ")");
    }

    /** Watches the services; never throws. */
    void start() {
        try {
            ctx.addServiceListener(this, filter());
        } catch (Throwable t) {
            Log.error("dsi watch", t);
        }
        thread = new Thread(new Runnable() {
            public void run() {
                loop();
            }
        }, "mibcp-again");
        thread.setDaemon(true);
        thread.start();
    }

    void stop() {
        running = false;
        try {
            ctx.removeServiceListener(this);
        } catch (Throwable t) {
            // the framework is going down
        }
        synchronized (lock) {
            lock.notifyAll();
        }
    }

    Spy find(String iface) {
        synchronized (spies) {
            for (int i = 0; i < spies.size(); i++) {
                Spy s = (Spy) spies.elementAt(i);
                if (s.iface.equals(iface)) {
                    return s;
                }
            }
        }
        return null;
    }

    /**
     * Registers the spy on every current provider of its service (the listener
     * as OSGi DSIListener once per instance, then setNotification) and
     * remembers it; true once a provider was found. "ATTACHED" per provider.
     */
    boolean attach(Spy spy, Hook.Attached note) {
        ServiceReference[] refs = Dsi.providers(ctx, spy.iface);
        if (refs == null || refs.length == 0) {
            return false;
        }
        if (find(spy.iface) == null) {
            synchronized (spies) {
                spies.addElement(spy);
            }
        }
        subscribe(spy, refs, note);
        return true;
    }

    /** How many providers were subscribed. */
    private int subscribe(Spy spy, ServiceReference[] refs, Hook.Attached note) {
        int n = 0;
        for (int i = 0; i < refs.length; i++) {
            int inst = Dsi.instanceOf(refs[i]);
            Object svc = ctx.getService(refs[i]);
            try {
                Integer k = new Integer(inst);
                if (spy.instances.get(k) == null) {
                    Dsi.registerListener(ctx, spy.listenerIface, inst, spy.listener);
                    spy.instances.put(k, Boolean.TRUE);
                }
                if (spy.attrs.length > 0 && svc instanceof DSIBase) {
                    ((DSIBase) svc).setNotification(spy.attrs, (org.dsi.ifc.base.DSIListener) spy.listener);
                }
                n++;
                if (note != null) {
                    note.attached(spy.iface, inst, svc);
                }
            } catch (Throwable t) {
                Log.error(S.c("attach ", spy.iface), t);
            }
        }
        return n;
    }

    // ---- the services come and go ----

    public void serviceChanged(ServiceEvent e) {
        try {
            ServiceReference r = e.getServiceReference();
            String iface = String.valueOf(r.getProperty(Dsi.DEVICE_NAME));
            String inst = String.valueOf(r.getProperty(Dsi.DEVICE_INSTANCE));
            if (e.getType() == ServiceEvent.REGISTERED) {
                boolean ours = find(iface) != null;
                sink.event(S.w(new String[] {"DSI again", iface, "instance", inst, ours ? "- ours subscribe again" : "(not attached yet)"}));
                if (ours) {
                    soon(S.c("service again: ", short_(iface)));
                }
            } else if (e.getType() == ServiceEvent.UNREGISTERING) {
                sink.event(S.w(new String[] {"DSI gone", iface, "instance", inst}));
            }
        } catch (Throwable t) {
            Log.error("dsi event", t);
        }
    }

    static String short_(String iface) {
        int d = iface.lastIndexOf('.');
        String s = d < 0 ? iface : iface.substring(d + 1);
        return s.startsWith("DSI") ? s.substring(3) : s;
    }

    /** A refresh at 2, 10 and 30 s from now (later reasons push them on). */
    void soon(String reason) {
        synchronized (lock) {
            long now = System.currentTimeMillis();
            due = new long[DELAYS.length];
            for (int i = 0; i < DELAYS.length; i++) {
                due[i] = now + DELAYS[i];
            }
            why = reason;
            lock.notifyAll();
        }
    }

    private void loop() {
        while (running) {
            String w = null;
            synchronized (lock) {
                long now = System.currentTimeMillis(), next = Long.MAX_VALUE;
                for (int i = 0; i < due.length; i++) {
                    if (due[i] > 0 && due[i] <= now) {
                        due[i] = 0;
                        w = why;
                    } else if (due[i] > 0 && due[i] < next) {
                        next = due[i];
                    }
                }
                if (w == null) {
                    try {
                        lock.wait(next == Long.MAX_VALUE ? 60000 : next - now > 1 ? next - now : 1);
                    } catch (InterruptedException e) {
                        return;
                    }
                    continue;
                }
            }
            refresh(w);
        }
    }

    /** Every spy subscribes again; the key listener wrapped again. */
    void refresh(String reason) {
        String out = "";
        Vector all;
        synchronized (spies) {
            all = (Vector) spies.clone();
        }
        for (int i = 0; i < all.size(); i++) {
            Spy s = (Spy) all.elementAt(i);
            ServiceReference[] refs = Dsi.providers(ctx, s.iface);
            int n = refs == null ? 0 : subscribe(s, refs, null);
            out = S.c(new String[] {out, " ", short_(s.iface), " ", S.i(n)});
        }
        Keys.rewrapSoon(); /* on the key panel's dispatch thread at its next event ("KEYS again ...") */
        String k = "wrapped again at the next key panel event";
        refreshes++;
        sink.event(S.c(new String[] {"REFRESH (", reason, "):", out, " | keys ", k}));
    }
}
