package mibcp;

import java.util.Vector;

import org.dsi.ifc.base.DSIListener;
import org.dsi.ifc.mirrorlink.Application;
import org.dsi.ifc.mirrorlink.ClientCapabilities;
import org.dsi.ifc.mirrorlink.DSIMirrorLink;
import org.dsi.ifc.mirrorlink.DSIMirrorLinkListener;
import org.dsi.ifc.mirrorlink.Device;
import org.dsi.ifc.mirrorlink.Event;
import org.osgi.framework.BundleContext;

/**
 * The DSIMirrorLink service the HMI's MirrorLink app looks for (on S1054 no
 * MirrorLink stack exists, so the menu entry does nothing). Registered as an
 * OSGi service, the HMI finds it like a JDSI provider and then drives it:
 * device list, connect, app list, launch, app view (requestContextVisible),
 * touch (requestSendTouchEvents), audio (updateAudioConnectionRequested).
 * Here the "phone" is the CarPlay dongle; the native program is told about
 * everything through the bridge and tells us when a phone is there.
 *
 * Constants: org.dsi.ifc.mirrorlink.Constants in the unit's lsd.jxe.
 */
public final class MirrorLink implements DSIMirrorLink {
    public static final String NAME = "org.dsi.ifc.mirrorlink.DSIMirrorLink";
    public static final String LISTENER_NAME = "org.dsi.ifc.mirrorlink.DSIMirrorLinkListener";

    static final int RESULT_OK = 0;
    static final int VALID = 1;
    static final int MEDIUM_USB = 1;
    static final int CONNECTED = 1;
    static final int DISCONNECTED = 0;
    static final int APPRUN_NOT_RUNNING = 0;
    static final int APPRUN_FOREGROUND = 1;
    static final int APPSTATUS_OK = 0;
    static final int CERT_DRIVING = 1;
    static final int APPCATEGORY_HOME_SCREEN = 65537;
    static final int DEVICE_ID = 1;
    static final int APP_ID = 1;

    private final BundleContext ctx;
    private final Worker worker;
    private final Spies.Sink sink;
    private final Vector notified = new Vector();

    private String deviceName;        // null = no phone
    private boolean connected;
    private boolean appRunning;
    private boolean visible;

    public MirrorLink(BundleContext ctx, Worker worker, Spies.Sink sink) {
        this.ctx = ctx;
        this.worker = worker;
        this.sink = sink;
    }

    // ---- listeners -------------------------------------------------------

    /** update* go to setNotification listeners, response* to OSGi-registered ones. */
    private DSIMirrorLinkListener[] targets(boolean response) {
        Vector v = new Vector();
        Object[] reg = Dsi.listeners(ctx, LISTENER_NAME, 0);
        Vector first = response ? toVector(reg) : notified;
        Vector second = response ? notified : toVector(reg);
        add(v, first);
        if (v.isEmpty()) {
            add(v, second);
        }
        DSIMirrorLinkListener[] out = new DSIMirrorLinkListener[v.size()];
        v.copyInto(out);
        return out;
    }

    private static Vector toVector(Object[] a) {
        Vector v = new Vector();
        for (int i = 0; i < a.length; i++) {
            v.addElement(a[i]);
        }
        return v;
    }

    private static void add(Vector to, Vector from) {
        synchronized (from) {
            for (int i = 0; i < from.size(); i++) {
                Object o = from.elementAt(i);
                if (o instanceof DSIMirrorLinkListener && !to.contains(o)) {
                    to.addElement(o);
                }
            }
        }
    }

    interface Call {
        void to(DSIMirrorLinkListener l);
    }

    private void reply(final String what, final boolean response, final Call c) {
        worker.post(new Runnable() {
            public void run() {
                DSIMirrorLinkListener[] ls = targets(response);
                sink.event(S.w(new String[] {"ML_OUT", what, "->", S.i(ls.length), "listener(s)"}));
                for (int i = 0; i < ls.length; i++) {
                    try {
                        c.to(ls[i]);
                    } catch (Throwable t) {
                        Log.error(S.c("ML callback ", what), t);
                    }
                }
            }
        });
    }

    // ---- driven by the native program (bridge) ------------------------

    /** A phone (dongle session) appeared or went away. */
    public synchronized void setDevice(String name) {
        deviceName = name;
        if (name == null) {
            connected = false;
            appRunning = false;
        }
        publishDevices();
    }

    private void publishDevices() {
        final Device[] devs = deviceName == null ? new Device[0]
            : new Device[] {new Device(DEVICE_ID, deviceName, MEDIUM_USB, "carplay")};
        reply("updateDiscoveredDevices", false, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.updateDiscoveredDevices(devs, VALID);
            }
        });
        final int n = devs.length;
        reply("updateAvailableApplicationsList", false, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.updateAvailableApplicationsList(n, VALID);
            }
        });
        if (deviceName == null) {
            connectionStatus(DISCONNECTED);
        }
    }

    private void connectionStatus(final int status) {
        reply("updateDeviceConnectionStatus", false, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.updateDeviceConnectionStatus(DEVICE_ID, status, VALID);
            }
        });
    }

    private void appStatus(final int run) {
        reply("updateApplicationStatus", false, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.updateApplicationStatus(APP_ID, run, APPSTATUS_OK, VALID);
            }
        });
    }

    /** The phone asks for (or gives up) an audio channel: 0 ent, 1 phone, 2 nav, 3 ann, 4 voice. */
    public void audioRequested(final int type, final boolean on) {
        reply("updateAudioConnectionRequested", false, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.updateAudioConnectionRequested(type, on, VALID);
            }
        });
    }

    public synchronized String state() {
        return S.w(new String[] {"device", S.q(deviceName), "connected", S.b(connected),
            "app", S.b(appRunning), "visible", S.b(visible), "listeners",
            S.i(notified.size()), S.i(Dsi.listeners(ctx, LISTENER_NAME, 0).length)});
    }

    // ---- DSIBase ---------------------------------------------------------

    public void setNotification(int[] attrs, DSIListener l) {
        StringBuffer sb = new StringBuffer();
        for (int i = 0; attrs != null && i < attrs.length; i++) {
            sb.append(' ').append(attrs[i]);
        }
        sink.event(S.c("ML_IN setNotification", sb.toString()));
        addNotified(l);
    }

    public void setNotification(int attr, DSIListener l) {
        sink.event(S.c("ML_IN setNotification ", S.i(attr)));
        addNotified(l);
    }

    public void setNotification(DSIListener l) {
        sink.event("ML_IN setNotification all");
        addNotified(l);
    }

    private void addNotified(DSIListener l) {
        synchronized (notified) {
            if (l != null && !notified.contains(l)) {
                notified.addElement(l);
            }
        }
        // a new listener gets the current state, as a DSI provider would send it
        publishDevices();
        if (connected) {
            connectionStatus(CONNECTED);
        }
    }

    public void clearNotification(int[] attrs, DSIListener l) {
        sink.event("ML_IN clearNotification");
    }

    public void clearNotification(int attr, DSIListener l) {
        sink.event("ML_IN clearNotification");
    }

    public void clearNotification(DSIListener l) {
        sink.event("ML_IN clearNotification all");
        synchronized (notified) {
            notified.removeElement(l);
        }
    }

    // ---- DSIMirrorLink requests from the HMI ---------------------------

    public void requestClientCapabilities(ClientCapabilities c) {
        String d = "null";
        if (c != null && c.displayCapabilities != null) {
            d = S.w(new String[] {S.i(c.displayCapabilities.screenWidthInPx), S.i(c.displayCapabilities.screenHeightInPx),
                S.i(c.displayCapabilities.screenWidthInMm), S.i(c.displayCapabilities.screenHeightInMm),
                "events", S.i(c.numberOfSimultaneousEvents)});
        }
        sink.event(S.c("ML_IN requestClientCapabilities ", d));
        reply("responseClientCapabilities", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseClientCapabilities(RESULT_OK);
            }
        });
    }

    public void requestAccessMode(final int mode) {
        sink.event(S.c("ML_IN requestAccessMode ", S.i(mode)));
        reply("responseAccessMode", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseAccessMode(mode, RESULT_OK);
            }
        });
    }

    public void requestDayNightMode(final int mode) {
        sink.event(S.c("ML_IN requestDayNightMode ", S.i(mode)));
        reply("responseDayNightMode", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseDayNightMode(mode, RESULT_OK);
            }
        });
    }

    public void requestUsableViewport(final int x, final int y, final int w, final int h) {
        sink.event(S.w(new String[] {"VIEWPORT", S.i(x), S.i(y), S.i(w), S.i(h)}));
        reply("responseUsableViewPort", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseUsableViewPort(x, y, w, h, RESULT_OK);
            }
        });
    }

    public void requestContextVisible(final boolean z) {
        synchronized (this) {
            visible = z;
        }
        sink.event(S.c("VISIBLE ", S.b(z)));
        reply("responseContextVisible", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseContextVisible(z, RESULT_OK);
            }
        });
    }

    public void requestConnectDevice(final int id) {
        sink.event(S.c("ML_IN requestConnectDevice ", S.i(id)));
        synchronized (this) {
            connected = deviceName != null;
        }
        final int result = connected ? RESULT_OK : 8; // RESULTTYPE_OP_FAILED
        reply("responseConnectDevice", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseConnectDevice(id, result);
            }
        });
        if (connected) {
            connectionStatus(CONNECTED);
            sink.event("CONNECT");
        }
    }

    public void requestDisconnectDevice(final int id) {
        sink.event(S.c("ML_IN requestDisconnectDevice ", S.i(id)));
        synchronized (this) {
            connected = false;
            appRunning = false;
        }
        reply("responseDisconnectDevice", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseDisconnectDevice(id, RESULT_OK);
            }
        });
        connectionStatus(DISCONNECTED);
        sink.event("DISCONNECT");
    }

    public void requestRotateScreen(final int dir) {
        sink.event(S.c("ML_IN requestRotateScreen ", S.i(dir)));
        reply("responseRotateScreen", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseRotateScreen(dir, RESULT_OK);
            }
        });
    }

    public void requestChangeOrientation(int o) {
        sink.event(S.c("ML_IN requestChangeOrientation ", S.i(o)));
    }

    public void requestSoftKeyEvent(final int key, final int ev) {
        sink.event(S.w(new String[] {"SOFTKEY", S.i(key), S.i(ev)}));
        reply("responseSoftKeyEvent", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseSoftKeyEvent(key, ev, RESULT_OK);
            }
        });
    }

    public void requestLaunchApp(final int app) {
        sink.event(S.c("ML_IN requestLaunchApp ", S.i(app)));
        synchronized (this) {
            appRunning = connected;
        }
        final int result = appRunning ? RESULT_OK : 3; // RESULTTYPE_LAUNCH_FAILED
        reply("responseLaunchApp", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseLaunchApp(app, result);
            }
        });
        if (appRunning) {
            appStatus(APPRUN_FOREGROUND);
            sink.event("LAUNCH");
        }
    }

    public void requestTerminateApp(final int app) {
        sink.event(S.c("ML_IN requestTerminateApp ", S.i(app)));
        synchronized (this) {
            appRunning = false;
        }
        reply("responseTerminateApp", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseTerminateApp(app, RESULT_OK);
            }
        });
        appStatus(APPRUN_NOT_RUNNING);
    }

    public void requestStartSpeller(String s) {
        sink.event(S.c("ML_IN requestStartSpeller ", S.q(s)));
    }

    public void requestAddSpellerChars(String s) {
        sink.event(S.c("ML_IN requestAddSpellerChars ", S.q(s)));
    }

    public void requestRemoveSpellerChar() {
        sink.event("ML_IN requestRemoveSpellerChar");
    }

    public void requestClearSpeller() {
        sink.event("ML_IN requestClearSpeller");
    }

    public void requestSendString(String s) {
        sink.event(S.c("ML_IN requestSendString ", S.q(s)));
        reply("responseSendString", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseSendString(RESULT_OK);
            }
        });
    }

    public void requestAudioOption(final int o) {
        sink.event(S.c("ML_IN requestAudioOption ", S.i(o)));
        reply("responseAudioOption", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseAudioOption(o, RESULT_OK);
            }
        });
    }

    public void requestAudioConnectionAudible(final int type, final boolean z) {
        sink.event(S.w(new String[] {"AUDIBLE", S.i(type), S.b(z)}));
        reply("responseAudioConnectionAudible", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseAudioConnectionAudible(type, z, RESULT_OK);
            }
        });
    }

    public void requestSendTouchEvents(Event[] ev) {
        for (int i = 0; ev != null && i < ev.length; i++) {
            Event e = ev[i];
            if (e != null) {
                sink.event(S.w(new String[] {"TOUCH", S.i(e.xPosition), S.i(e.yPosition), S.i(e.eventID), S.i(e.pressureValue)}));
            }
        }
        reply("responseSendTouchEvents", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseSendTouchEvents(RESULT_OK);
            }
        });
    }

    public void requestKeyboardMode(final int m) {
        sink.event(S.c("ML_IN requestKeyboardMode ", S.i(m)));
        reply("responseKeyboardMode", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseKeyboardMode(m, RESULT_OK);
            }
        });
    }

    public void requestAvailableApplicationsWindow(final int start, final int count) {
        sink.event(S.w(new String[] {"ML_IN requestAvailableApplicationsWindow", S.i(start), S.i(count)}));
        final Application[] apps;
        synchronized (this) {
            apps = connected && start == 0 && count > 0
                ? new Application[] {new Application(APP_ID, "Apple CarPlay", APPCATEGORY_HOME_SCREEN, null, CERT_DRIVING, 0)}
                : new Application[0];
        }
        reply("responseAvailableApplicationsWindow", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseAvailableApplicationsWindow(start, apps, RESULT_OK);
            }
        });
    }

    public void requestDisplayKeyboard() {
        sink.event("ML_IN requestDisplayKeyboard");
    }

    public void requestDismissHMIKeyboard() {
        sink.event("ML_IN requestDismissHMIKeyboard");
    }

    public void requestFactorySettings() {
        sink.event("ML_IN requestFactorySettings");
        reply("responseFactorySettings", true, new Call() {
            public void to(DSIMirrorLinkListener l) {
                l.responseFactorySettings(RESULT_OK);
            }
        });
    }

    public void requestPhoneView() {
        sink.event("ML_IN requestPhoneView");
    }
}
