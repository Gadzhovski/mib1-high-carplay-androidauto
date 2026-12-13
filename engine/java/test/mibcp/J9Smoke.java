package mibcp;

import java.util.Dictionary;
import java.util.Vector;

import org.dsi.ifc.base.DSIListener;
import org.dsi.ifc.generalvehiclestates.DSIGeneralVehicleStatesListener;
import org.dsi.ifc.generalvehiclestates.IlluminationData;
import org.dsi.ifc.keypanel.DSIKeyPanelListener;
import org.dsi.ifc.mirrorlink.Application;
import org.dsi.ifc.mirrorlink.DSIMirrorLink;
import org.dsi.ifc.mirrorlink.DSIMirrorLinkListener;
import org.dsi.ifc.mirrorlink.Device;
import org.dsi.ifc.mirrorlink.Event;
import org.osgi.framework.Bundle;
import org.osgi.framework.BundleContext;
import org.osgi.framework.Filter;
import org.osgi.framework.ServiceEvent;
import org.osgi.framework.ServiceListener;
import org.osgi.framework.ServiceReference;
import org.osgi.framework.ServiceRegistration;

/**
 * Smoke test for the unit's own J9 VM (QEMU, tools/qemu/qnxrun.sh): the
 * hook's classes load next to the HMI's real org.dsi/org.osgi classes from
 * lsd.jxe, and the MirrorLink flow runs. Java 1.4 only (no generics, no
 * string +, no autoboxing): it is checked by j14check/j9api like the hook.
 * Prints "J9SMOKE OK" or "J9SMOKE FAIL <what>".
 */
public class J9Smoke {
    static int fails = 0;

    static void check(boolean ok, String what) {
        System.out.println(S.c(ok ? "PASS " : "FAIL ", what));
        if (!ok) {
            fails++;
        }
    }

    static class Ref implements ServiceReference, ServiceRegistration {
        String clazz;
        Object service;
        Dictionary props;
        Ctx ctx;

        public Object getProperty(String k) {
            if ("objectClass".equals(k)) {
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

        public Bundle[] getUsingBundles() {
            return null;
        }

        public ServiceReference getReference() {
            return this;
        }

        public void setProperties(Dictionary d) {
        }

        public void unregister() {
            ctx.refs.removeElement(this);
        }
    }

    static class Ctx implements BundleContext {
        Vector refs = new Vector();
        Vector listeners = new Vector();

        public ServiceReference[] getServiceReferences(String c, String filter) {
            Vector out = new Vector();
            for (int i = 0; i < refs.size(); i++) {
                Ref r = (Ref) refs.elementAt(i);
                if (c != null && !r.clazz.equals(c)) {
                    continue;
                }
                if (filter != null) {
                    String f = filter.substring(1, filter.length() - 1);
                    int eq = f.indexOf('=');
                    Object v = r.getProperty(f.substring(0, eq));
                    if (v == null || !String.valueOf(v).equals(f.substring(eq + 1))) {
                        continue;
                    }
                }
                out.addElement(r);
            }
            if (out.size() == 0) {
                return null;
            }
            ServiceReference[] a = new ServiceReference[out.size()];
            out.copyInto(a);
            return a;
        }

        public ServiceRegistration registerService(String c, Object s, Dictionary p) {
            Ref r = new Ref();
            r.clazz = c;
            r.service = s;
            r.props = p;
            r.ctx = this;
            refs.addElement(r);
            Object dn = p == null ? null : p.get("DEVICE_NAME");
            if (c.startsWith("org.dsi.ifc.mirrorlink.") || (dn != null && String.valueOf(dn).startsWith("org.dsi.ifc.mirrorlink."))) {
                for (int i = 0; i < listeners.size(); i++) {
                    ((ServiceListener) listeners.elementAt(i)).serviceChanged(new ServiceEvent(ServiceEvent.REGISTERED, r));
                }
            }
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

        public void addServiceListener(ServiceListener l, String f) {
            listeners.addElement(l);
        }

        public void addServiceListener(ServiceListener l) {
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

        // the real BundleContext has more methods (bundle listeners, install, ...);
        // they are never called here
    }

    static class Hmi implements DSIMirrorLinkListener {
        Vector got = new Vector();

        synchronized void rec(String s) {
            got.addElement(s);
        }

        synchronized boolean has(String s) {
            for (int i = 0; i < got.size(); i++) {
                if (((String) got.elementAt(i)).startsWith(s)) {
                    return true;
                }
            }
            return false;
        }

        public void asyncException(int a, String b, int c) { rec("asyncException"); }
        public void responseClientCapabilities(int a) { rec(S.c("responseClientCapabilities ", S.i(a))); }
        public void responseAccessMode(int a, int b) { }
        public void responseDayNightMode(int a, int b) { }
        public void responseUsableViewPort(int a, int b, int c, int d, int e) { rec("responseUsableViewPort"); }
        public void responseContextVisible(boolean z, int a) { rec(S.c("responseContextVisible ", S.b(z))); }
        public void responseConnectDevice(int a, int b) { rec(S.w(new String[] {"responseConnectDevice", S.i(a), S.i(b)})); }
        public void responseDisconnectDevice(int a, int b) { }
        public void responseRotateScreen(int a, int b) { }
        public void responseSoftKeyEvent(int a, int b, int c) { }
        public void responseLaunchApp(int a, int b) { rec(S.w(new String[] {"responseLaunchApp", S.i(a), S.i(b)})); }
        public void responseTerminateApp(int a, int b) { }
        public void responseSpellerResult(String s, String t, boolean z, int a) { }
        public void responseSendString(int a) { }
        public void responseAudioOption(int a, int b) { }
        public void responseAudioConnectionAudible(int a, boolean z, int b) { }
        public void responseSendTouchEvents(int a) { rec("responseSendTouchEvents"); }
        public void updateDiscoveredDevices(Device[] d, int a) { rec(S.w(new String[] {"updateDiscoveredDevices", S.i(d.length), S.i(a)})); }
        public void updateDeviceConnectionStatus(int a, int b, int c) { rec(S.w(new String[] {"updateDeviceConnectionStatus", S.i(a), S.i(b), S.i(c)})); }
        public void updateDeviceSoftKeys(int[] k, int a) { }
        public void updateApplicationStatus(int a, int b, int c, int d) { rec(S.w(new String[] {"updateApplicationStatus", S.i(a), S.i(b)})); }
        public void updateScreenOrientation(int a, int b) { }
        public void updateShowKeyboard(int a, String s, int b) { }
        public void updateScreenOrientationAvailable(boolean z, int a) { }
        public void updateScreenRotationAvailable(boolean z, int a) { }
        public void updateAudioConnectionRequested(int a, boolean z, int b) { rec("updateAudioConnectionRequested"); }
        public void responseKeyboardMode(int a, int b) { }
        public void updateAvailableApplicationsList(int a, int b) { }
        public void responseAvailableApplicationsWindow(int a, Application[] x, int b) { rec(S.c("responseAvailableApplicationsWindow ", S.i(x.length))); }
        public void updateSingleApplicationMode(boolean z, int a) { }
        public void responseDisplayKeyboard(int a, int b) { }
        public void responseDismissHMIKeyboard(int a) { }
        public void responseFactorySettings(int a) { }
        public void updatePhoneViewAvailable(boolean z, int a) { }
        public void responsePhoneView(int a) { }
        public void updateUncertifiedContent(boolean z, int a) { }
    }

    static void waitFor(Hmi h, String s) {
        long end = System.currentTimeMillis() + 5000;
        while (!h.has(s) && System.currentTimeMillis() < end) {
            Hook.sleep(20);
        }
    }

    /** Stand-ins for the HMI's dispatchers, implementing the REAL lsd.jxe interfaces here. */
    static final class View implements de.vw.mib.event.dispatcher.ViewEventDispatcher {
        int submitted, created, invoked, lastId;

        public void createAndSubmitHMIEvent(int id) {
            created++;
            lastId = id;
        }

        public void submitEvent(de.vw.mib.event.HMIEvent e) {
            submitted++;
            lastId = e.getId();
        }

        public void invoke(Runnable r) {
            invoked++;
        }
    }

    static final class Dp implements de.vw.mib.event.dispatcher.DatapoolEventDispatcher {
        int id;
        boolean v;

        public void createAndSubmitDatapoolUpdateEvent(int i, boolean b) {
            id = i;
            v = b;
        }

        public void invoke(Runnable r) {
        }
    }

    static final class Ev implements de.vw.mib.event.HMIEvent {
        private final int id;

        Ev(int id) {
            this.id = id;
        }

        public int getId() {
            return id;
        }

        public int getType() {
            return 1;
        }
    }

    /** The MirrorLink tile against the real HMI classes in this J9: the static
     * fields are found and settable, the wrapper links against the real interface. */
    static void tile(Hook hook) throws Exception {
        java.lang.reflect.Field vf = Tile.field(Tile.VIEW_SM, "viewEventDispatcher");
        java.lang.reflect.Field df = Tile.field(Tile.DATAPOOL_SM, "eventDispatcher");
        check(vf.get(null) == null && Tile.install(hook, hook.worker()) == null, "tile: real ServiceManager field found; HMI not up -> no wrapper");
        check(!Tile.show(), "tile: real datapool field found; not up -> nothing submitted");
        View v = new View();
        Dp d = new Dp();
        vf.set(null, v);
        df.set(null, d);
        Tile t = Tile.install(hook, hook.worker());
        check(t != null && vf.get(null) == t, "tile: wrapper set into the real field");
        Object cur = vf.get(null);
        ((de.vw.mib.event.dispatcher.ViewEventDispatcher) cur).submitEvent(new Ev(42));
        ((de.vw.mib.event.dispatcher.ViewEventDispatcher) cur).submitEvent(new Ev(Tile.EV_TILE_PRESSED));
        ((de.vw.mib.event.dispatcher.ViewEventDispatcher) cur).createAndSubmitHMIEvent(7);
        ((de.vw.mib.event.dispatcher.ViewEventDispatcher) cur).invoke(null);
        check(v.submitted == 2 && v.created == 1 && v.invoked == 1 && v.lastId == 7 && t.presses() == 1,
            "tile: real interface calls handed on, the press counted");
        check(Tile.show() && d.id == Tile.DP_TILE_ENABLED && d.v, "tile: datapool update submitted through the real interface");
        t.remove();
        check(vf.get(null) == v, "tile: the HMI's dispatcher put back");
        vf.set(null, null);
        df.set(null, null);
    }

    /** Cluster.probe against the HMI's real BAP classes in this J9: the field
     * names exist, the walk runs on the real class library and reads a real
     * BAP status object. Reflection only (the stubs' field types differ). */
    static void cluster() throws Exception {
        final Vector got = new Vector();
        Cluster.Out out = new Cluster.Out() {
            public void line(String t) {
                got.addElement(t);
            }
        };
        Class smc = Class.forName(Cluster.BAP_SM);
        java.lang.reflect.Field smf = Cluster.find(smc, "serviceManager");
        check(smf != null && smf.get(null) == null, "cluster: real BAP ServiceManager.serviceManager found, not started");
        Cluster.probe(out, 50);
        check(got.size() == 1 && ((String) got.elementAt(0)).indexOf("not started") > 0, "cluster: not started -> one line");
        Object sm = null;
        Object disp = null;
        try {
            java.lang.reflect.Constructor k = smc.getDeclaredConstructor(new Class[0]);
            k.setAccessible(true);
            sm = k.newInstance(new Object[0]);
            Class dc = Class.forName("de.vw.mib.bap.internal.dispatcher.BAPDispatcherTarget");
            java.lang.reflect.Constructor kd = dc.getDeclaredConstructor(new Class[0]);
            kd.setAccessible(true);
            disp = kd.newInstance(new Object[0]);
        } catch (Throwable t) {
            check(false, S.c("cluster: real ServiceManager/BAPDispatcherTarget made ", String.valueOf(t)));
            return;
        }
        java.lang.reflect.Field bf = Cluster.find(smc, "bapDispatcher");
        java.lang.reflect.Field uf = Cluster.find(disp.getClass(), "theBAPLogicalControlUnits");
        check(bf != null && uf != null, "cluster: real fields bapDispatcher, theBAPLogicalControlUnits found");
        java.util.ArrayList units = new java.util.ArrayList();
        Object st = Class.forName("de.vw.mib.bap.mqbab.generated.audiosd.serializer.CurrentStationInfo_Status").newInstance();
        units.add(st);
        uf.set(disp, units);
        bf.set(sm, disp);
        smf.set(null, sm);
        got.removeAllElements();
        int n = Cluster.probe(out, 400);
        String all = got.toString();
        check(all.indexOf("CLUSTER dispatcher de.vw.mib.bap.internal.dispatcher.BAPDispatcherTarget") >= 0
            && all.indexOf("CLUSTER unit 0 de.vw.mib.bap.mqbab.generated.audiosd.serializer.CurrentStationInfo_Status") >= 0
            && all.indexOf("primaryInformation") >= 0, S.c("cluster: real BAP status object walked (", S.i(n), " lines)"));
        smf.set(null, null);
        // the song fields on the HMI's real status class (both field names and BAPString.setContent)
        Object st2 = Class.forName("de.vw.mib.bap.mqbab.generated.audiosd.serializer.CurrentStationInfo_Status").newInstance();
        Cluster.fillSong(st2, "Mwanga", "LB74", "Mwanga");
        java.lang.reflect.Field pt = Cluster.find(st2.getClass(), "pi_Type");
        java.lang.reflect.Field tt = Cluster.find(st2.getClass(), "ti_Type");
        Object pi = Cluster.find(st2.getClass(), "primaryInformation").get(st2);
        check(pt.getInt(st2) == 72 && tt.getInt(st2) == 74 && String.valueOf(pi).indexOf("Mwanga") >= 0,
            S.c("cluster: real CurrentStationInfo_Status filled: ", String.valueOf(pi)));
        Object st3 = Class.forName("de.vw.mib.bap.mqbab2.generated.audiosd.serializer.CurrentStationInfo_Status").newInstance();
        Cluster.fillSong(st3, "T", "A", "");
        check(Cluster.find(st3.getClass(), "si_Type").getInt(st3) == 73, "cluster: real mqbab2 status filled too");
        // the source copy on the HMI's real ActiveSource_Status (with its ListAvailable part)
        Class asc = Class.forName("de.vw.mib.bap.mqbab.generated.audiosd.serializer.ActiveSource_Status");
        Object a1 = asc.newInstance(), a2 = asc.newInstance();
        Cluster.setInt(a1, "sourceType", 13);
        Cluster.setInt(a1, "sourceList_Reference", 5);
        Cluster.copyFields(a1, a2);
        Cluster.setInt(a2, "sourceType", 16);
        check(Cluster.find(asc, "sourceList_Reference").getInt(a2) == 5 && Cluster.find(asc, "sourceType").getInt(a2) == 16,
            "cluster: real ActiveSource_Status copied, type changed");
        // drives 11-13: the HMI's last sent value is read from the stage's data pool
        // (ActiveSource.lastReportedData() is null on S1054) - the names Cluster.lastSent
        // uses exist on the real classes, and the real adapter gives back what was set
        Class acls = Class.forName("de.vw.mib.bap.mqbab.audiosd.functions.ActiveSource");
        Class dpc = Class.forName("de.vw.mib.bap.internal.datapool.AbstractBAPDataPool");
        Class mapc = Class.forName("de.vw.mib.collections.ints.IntObjectOptHashMap");
        check(Cluster.find(acls, "context") != null && Cluster.method(acls, "functionId", null) != null
            && Cluster.find(dpc, "dataPool") != null && Cluster.method(mapc, "get", "int") != null,
            "cluster: real ActiveSource.context / functionId, AbstractBAPDataPool.dataPool, IntObjectOptHashMap.get(int) found");
        Object ad = real("de.vw.mib.bap.internal.datapool.BAPDataPoolValueAdapter",
            new Class[] {Integer.TYPE, Integer.TYPE, Integer.TYPE, Class.forName("java.lang.String")},
            new Object[] {new Integer(16), new Integer(3), new Integer(1), "ActiveSource"});
        call(ad, "setCurrentValue", new Class[] {Class.forName("de.vw.mib.bap.datatypes.BAPEntity")}, new Object[] {a1});
        Object lv = Cluster.method(ad.getClass(), "getLastValidValue", null).invoke(ad, new Object[0]);
        check(lv == a1, S.c("cluster: real BAPDataPoolValueAdapter.getLastValidValue gives the value set (", String.valueOf(lv), ")"));
        check(Cluster.describe(a1).equals("type 13 reference 5 list state 0"), S.c("cluster: real status described: ", Cluster.describe(a1)));
        // the caller on the phone page: the real Telephone status classes and stage setters
        Object cst = Class.forName("de.vw.mib.bap.mqbab.generated.telephone.serializer.CallState_Status").newInstance();
        Cluster.setInt(cst, "callState0", 1);
        Cluster.setInt(cst, "callType0", 1);
        Object cin = Class.forName("de.vw.mib.bap.mqbab.generated.telephone.serializer.CallInfo_Status").newInstance();
        Cluster.setText(cin, "pbName0", "Robin");
        Cluster.setText(cin, "telNumber0", "+155501001234");
        Cluster.setInt(cin, "category0", 0);
        check(Cluster.find(cst.getClass(), "callState0").getInt(cst) == 1 && "Robin".equals(Cluster.getText(cin, "pbName0"))
            && "+155501001234".equals(Cluster.getText(cin, "telNumber0")), "cluster: real CallState_Status / CallInfo_Status filled and read back");
        Class css = Class.forName("de.vw.mib.bap.mqbab.generated.telephone.functions.CallStateStage");
        Class cis = Class.forName("de.vw.mib.bap.mqbab.generated.telephone.functions.CallInfoStage");
        check(Cluster.method(css, "setCallstate", "") != null && Cluster.method(css, "dequeueBAPEntity", null) != null
            && Cluster.method(cis, "setCallInfo", "") != null && Cluster.method(cis, "dequeueBAPEntity", null) != null
            && Cluster.find(css, "context") != null && Cluster.method(css, "functionId", null) != null,
            "cluster: real CallStateStage.setCallstate / CallInfoStage.setCallInfo, dequeue, context, functionId found");
        // the power spy is a real DSIPowerManagementListener (ride mode: short power-ons)
        Spies.Power pw = new Spies.Power(new Spies.Sink() {
            public void event(String line) {}
        }, new Runnable() {
            public void run() {}
        });
        check(Class.forName("org.dsi.ifc.powermanagement.DSIPowerManagementListener").isInstance(pw)
            && Class.forName("org.dsi.ifc.base.DSIListener").isInstance(pw), "power: the spy is a real DSIPowerManagementListener");
        Class.forName("org.dsi.ifc.powermanagement.DSIPowerManagementListener")
            .getMethod("updatePowerManagementState", new Class[] {Integer.TYPE, Integer.TYPE, Integer.TYPE})
            .invoke(pw, new Object[] {new Integer(1), new Integer(0), new Integer(1)});
        check(true, "power: the real interface method reaches the spy");
        Object nm = Class.forName("de.vw.mib.bap.mqbab.generated.audiosd.serializer.ActiveSourceName_Status").newInstance();
        Cluster.setText(nm, "sourceName", "CarPlay");
        check(String.valueOf(Cluster.find(nm.getClass(), "sourceName").get(nm)).indexOf("CarPlay") >= 0, "cluster: real ActiveSourceName filled");
    }

    /** A listener standing for the HMI's key handler in the real dispatcher. */
    static final class HmiKeys implements DSIKeyPanelListener {
        final Vector got = new Vector();

        public void updateKey(int a, int b, int c, int d) {
            got.addElement(S.c(S.i(a), ":", S.c(S.i(b), ":", S.i(c))));
        }

        public void updateEncoder(int a, int b, int c, int d) {
        }

        public void updateDisplayTurnMechStatus(int a, int b) {
        }

        public void updateRecognizerLanguage(int a, String s, int b) {
        }

        public void updateRecognizerMode(int a, int b, int c) {
        }

        public void updateCharacterEvent(int a, String s, int b) {
        }

        public void updateGesture(int a, int b, int c, int d, int e, int f, int g, int h) {
        }

        public void genericSettingResponse(int a, int b, int c) {
        }

        public void updateProximity(int a, int b, int c) {
        }

        public void lastKey(int a, int b, int c) {
        }

        public void asyncException(int a, String b, int c) {
        }
    }

    /** Keys against the HMI's real DSIKeyPanelDispatcher: its maps found, the
     * filter put in, the real updateKey walk goes through it. */
    static void keys() throws Exception {
        Class dc = Class.forName("de.esolutions.fw.dsi.keypanel.DSIKeyPanelDispatcher");
        java.lang.reflect.Constructor k = dc.getDeclaredConstructor(new Class[] {Integer.TYPE});
        k.setAccessible(true);
        Object disp = k.newInstance(new Object[] {new Integer(0)});
        HmiKeys hmi = new HmiKeys();
        final Vector spyGot = new Vector();
        Spies.KeyPanel spy = new Spies.KeyPanel(new Spies.Sink() {
            public void event(String e) {
                spyGot.addElement(e);
            }
        });
        java.lang.reflect.Method add = Cluster.method(dc, "addNotificationListener", "");
        if (add == null) {
            java.lang.reflect.Method[] ms = dc.getSuperclass().getDeclaredMethods();
            for (int i = 0; i < ms.length; i++) {
                if (ms[i].getName().equals("addNotificationListener")) {
                    add = ms[i];
                }
            }
        }
        add.setAccessible(true);
        add.invoke(disp, new Object[] {new Integer(Keys.keyAttribute()), hmi});
        add.invoke(disp, new Object[] {new Integer(Keys.keyAttribute()), spy});
        Keys.configure(null, "4:50,4:53,1:1", spy, null);
        int n = Keys.wrap(disp, Keys.keyAttribute(), "mibcp.J9Smoke$Hmi");
        check(n == 1, S.c("keys: real dispatcher, the HMI-like listener wrapped: ", S.i(n)));
        java.lang.reflect.Method uk = dc.getMethod("updateKey", new Class[] {Integer.TYPE, Integer.TYPE, Integer.TYPE, Integer.TYPE});
        Keys.setActive(true);
        uk.invoke(disp, new Object[] {new Integer(4), new Integer(50), new Integer(1), new Integer(1)});
        uk.invoke(disp, new Object[] {new Integer(4), new Integer(50), new Integer(0), new Integer(1)});
        uk.invoke(disp, new Object[] {new Integer(4), new Integer(40), new Integer(1), new Integer(1)});
        check(hmi.got.toString().equals("[4:40:1]") && spyGot.size() == 3,
            S.c("keys: the real updateKey walk: voice held back, OK passed, our spy saw all ", hmi.got.toString()));
        Keys.setActive(false);
        uk.invoke(disp, new Object[] {new Integer(4), new Integer(50), new Integer(1), new Integer(1)});
        check(hmi.got.size() == 2, "keys: not active -> passed");
        Keys.remove();
        check(Keys.installed().size() == 0, "keys: removed");
    }

    public static void main(String[] args) {
        System.out.println(S.w(new String[] {"J9SMOKE start, java", S.q(System.getProperty("java.version")),
            S.q(System.getProperty("java.vm.name")), S.q(System.getProperty("java.vm.version"))}));
        try {
            Log.toStdout();
            Ctx ctx = new Ctx();
            Hook hook = new Hook(ctx);
            hook.set("mirrorlink", "1");
            hook.set("log", "-");
            hook.set("bridge.port", "17655");
            hook.set("spy.keypanel", "0");
            hook.set("spy.audio", "0");
            hook.set("spy.display", "0");
            hook.start();
            ServiceReference[] refs = ctx.getServiceReferences("org.dsi.ifc.mirrorlink.DSIMirrorLink", "(DEVICE_INSTANCE=0)");
            check(refs != null && refs.length == 1, "provider registered");
            // the real interface from lsd.jxe: our class must implement it
            DSIMirrorLink ml = (DSIMirrorLink) ctx.getService(refs[0]);
            check(ml instanceof org.dsi.ifc.base.DSIBase, "DSIMirrorLink is a DSIBase (real lsd.jxe interfaces)");
            Hmi hmi = new Hmi();
            ctx.registerService("org.dsi.ifc.base.DSIListener", hmi, Dsi.props("org.dsi.ifc.mirrorlink.DSIMirrorLinkListener", 0));
            ml.setNotification(new int[] {1, 3, 5}, (DSIListener) hmi);
            hook.mirrorLink().setDevice("iPhone");
            waitFor(hmi, "updateDiscoveredDevices 1 1");
            check(hmi.has("updateDiscoveredDevices 1 1"), "device list via real Device class");
            ml.requestConnectDevice(1);
            waitFor(hmi, "updateDeviceConnectionStatus 1 1 1");
            check(hmi.has("responseConnectDevice 1 0") && hmi.has("updateDeviceConnectionStatus 1 1 1"), "connect");
            ml.requestAvailableApplicationsWindow(0, 5);
            waitFor(hmi, "responseAvailableApplicationsWindow 1");
            check(hmi.has("responseAvailableApplicationsWindow 1"), "app list via real Application class");
            ml.requestLaunchApp(1);
            waitFor(hmi, "updateApplicationStatus 1 1");
            check(hmi.has("responseLaunchApp 1 0") && hmi.has("updateApplicationStatus 1 1"), "launch");
            ml.requestContextVisible(true);
            ml.requestSendTouchEvents(new Event[] {new Event(10, 20, 0, 255)});
            waitFor(hmi, "responseSendTouchEvents");
            check(hmi.has("responseContextVisible 1") && hmi.has("responseSendTouchEvents"), "visible + touch");
            DSIKeyPanelListener kp = new Spies.KeyPanel(hook);
            kp.updateGesture(1, 4, 400, 240, 0, 0, 0, 1);
            check(true, "keypanel listener on real interface");
            DSIGeneralVehicleStatesListener vs = new Spies.Vehicle(hook);
            vs.updateDisplayDayNightDesign(true, 1);
            vs.updateIllumination(new IlluminationData(10, 20, true), 1);
            check(true, "vehicle states listener on real interface + real IlluminationData");

            final Vector seen = new Vector();
            Watch.start(ctx, new Spies.Sink() {
                public void event(String line) {
                    seen.addElement(line);
                }
            });
            ctx.registerService("org.dsi.ifc.base.DSIListener", new Hmi(), Dsi.props("org.dsi.ifc.mirrorlink.DSIMirrorLinkListener", 3));
            boolean ok = false;
            for (int i = 0; i < seen.size(); i++) {
                ok |= "OSGI REGISTERED org.dsi.ifc.base.DSIListener org.dsi.ifc.mirrorlink.DSIMirrorLinkListener 3".equals(seen.elementAt(i));
            }
            check(ok, S.c("osgi watch with the real ServiceEvent: ", seen.toString()));

            // the bundle activator registers the provider at once (before the HMI's MirrorLinkTarget starts)
            System.setProperty("mibcp.log", "-");
            System.setProperty("mibcp.bridge.port", "17656");
            System.setProperty("mibcp.spy.keypanel", "0");
            System.setProperty("mibcp.spy.audio", "0");
            System.setProperty("mibcp.spy.display", "0");
            System.setProperty("mibcp.wait", "1");
            System.setProperty("mibcp.mirrorlink", "1");
            Ctx actx = new Ctx();
            Activator act = new Activator();
            act.start(actx);
            check(actx.getServiceReferences("org.dsi.ifc.mirrorlink.DSIMirrorLink", null) != null,
                "activator: provider registered synchronously in start()");
            act.stop(actx);
            tile(hook);
            cluster();
            keys();
            tileLook();
            hook.stop();
        } catch (Throwable t) {
            System.out.println(S.c("J9SMOKE exception ", String.valueOf(t)));
            t.printStackTrace();
            fails++;
        }
        System.out.println(fails == 0 ? "J9SMOKE OK" : S.c("J9SMOKE FAIL ", S.i(fails)));
        System.exit(fails == 0 ? 0 : 1);
    }

    // ---- TileLook against the HMI's REAL image cache, BufferImage, hash and
    // language classes (lsd.jxe); only the services around them are ours ----

    static final class TLog implements de.vw.mib.log4mib.LoggerFactory, de.vw.mib.log4mib.Logger, de.vw.mib.log4mib.LogMessage {
        public de.vw.mib.log4mib.Logger getLogger(int c) { return this; }
        public de.vw.mib.log4mib.LogMessage error(int c) { return this; }
        public de.vw.mib.log4mib.LogMessage info(int c) { return this; }
        public de.vw.mib.log4mib.LogMessage trace(int c) { return this; }
        public de.vw.mib.log4mib.LogMessage warn(int c) { return this; }
        public de.vw.mib.log4mib.LogMessage normal(int c) { return this; }
        public boolean isTraceEnabled(int c) { return false; }
        public de.vw.mib.log4mib.LogMessage append(String s) { return this; }
        public de.vw.mib.log4mib.LogMessage append(int i) { return this; }
        public de.vw.mib.log4mib.LogMessage append(long l) { return this; }
        public de.vw.mib.log4mib.LogMessage append(Object o) { return this; }
        public void log() {}
    }

    static final class TThreads implements de.vw.mib.threads.MIBThreadManager, de.vw.mib.threads.MIBThread {
        public de.vw.mib.threads.MIBThread createThread(int id, de.vw.mib.threads.MIBRunnable r) { return this; }
        public void start() {}
        public void suspend() {}
        public void resume() {}
    }

    /** the unit's ImageSPIImpl.releaseImage is buffer.dispose(): a no-op for allocateDirect buffers */
    static final class TSpi implements de.vw.mib.graphics.image.spi.ImageSPI {
        volatile int released;
        public void releaseImage(java.nio.ByteBuffer b) { released++; }
    }

    static final class TConf implements de.vw.mib.configuration.ConfigurationManager {
        volatile int skin = 1;
        public int getSkinImageCacheSizeKB() { return 1200; }
        public int getDynamicImageCacheSizeKB() { return 500; }
        public int getCurrentSkinId() { return skin; }
        public String getSkinPath(int id) { return S.c("/tmp/mcpt/skin", S.i(id)); }
    }

    /** The screens' dispatcher: invoke() runs on its own "HMI" thread, in order. */
    static final class THmi extends Thread implements de.vw.mib.event.dispatcher.ViewEventDispatcher {
        final Vector q = new Vector();
        volatile int ran;
        volatile String lastThread = "";
        THmi() { super("HMI"); setDaemon(true); start(); }
        public void createAndSubmitHMIEvent(int id) {}
        public void submitEvent(de.vw.mib.event.HMIEvent e) {}
        public void invoke(Runnable r) { synchronized (q) { q.addElement(r); q.notifyAll(); } }
        public void run() {
            while (true) {
                Runnable r;
                synchronized (q) {
                    while (q.isEmpty()) {
                        try { q.wait(); } catch (InterruptedException e) { return; }
                    }
                    r = (Runnable) q.elementAt(0);
                    q.removeElementAt(0);
                }
                lastThread = Thread.currentThread().getName();
                r.run();
                ran++;
            }
        }
        void idle() {
            for (int i = 0; i < 200; i++) {
                synchronized (q) { if (q.isEmpty()) { break; } }
                Hook.sleep(10);
            }
            Hook.sleep(30);
        }
    }

    static final class TView implements de.vw.mib.datapool.I18nListener {
        volatile int updates;
        public void updateI18n() { updates++; }
    }

    static void writeFile(String path, byte[] b) throws Exception {
        java.io.FileOutputStream o = new java.io.FileOutputStream(path);
        o.write(b);
        o.close();
    }

    static void le(java.io.ByteArrayOutputStream o, int v) {
        o.write(v & 0xff); o.write((v >> 8) & 0xff); o.write((v >> 16) & 0xff); o.write((v >> 24) & 0xff);
    }

    /** a skin folder like the unit's: mapping.txt + images.mif whose picture #3 is the tile (w x h x 4) */
    static void skinDir(int id, int tw, int th) throws Exception {
        String d = S.c("/tmp/mcpt/skin", S.i(id));
        new java.io.File(d).mkdirs();
        writeFile(S.c(d, "/mapping.txt"), S.c(new String[] {"Mapping table:\n",
            "1131d = 1 = Icons/General/Main_Menu/Addressbook_NC/Addressbook_NC-06.png\n",
            "1135d = 3 = Icons/General/Main_Menu/Mirror_Link_NC/Mirror_Link_NC-06.png\n",
            "1135n = 3 = Icons/General/Main_Menu/Mirror_Link_NC/Mirror_Link_NC-06.png\n"}).getBytes());
        java.io.ByteArrayOutputStream o = new java.io.ByteArrayOutputStream();
        o.write("ESOMIF".getBytes()); le(o, 0);
        int[][] dims = {{3, 26}, {39, 39}, {54, 54}, {tw, th}, {10, 10}};
        for (int i = 0; i < dims.length; i++) {
            le(o, dims[i][0]); le(o, dims[i][1]); le(o, 4); le(o, 5 + i);
            for (int k = 0; k < 5 + i; k++) { o.write(0x78); }
        }
        writeFile(S.c(d, "/images.mif"), o.toByteArray());
    }

    static Object call(Object o, String m, Class[] t, Object[] a) throws Exception {
        return TileLook.methodOf(o.getClass(), m, t).invoke(o, a);
    }

    static Object real(String cls, Class[] t, Object[] a) throws Exception {
        java.lang.reflect.Constructor k = Class.forName(cls).getDeclaredConstructor(t);
        k.setAccessible(true);
        return k.newInstance(a);
    }

    /** before the widgets have the image manager: TileLook leaves the picture alone */
    static void look0(Object mgr) throws Exception {
        check(TileLook.imageManager() == null, "tile look: widgets have no image manager yet -> no picture work");
    }

    static void tileLook() throws Exception {
        final Vector notes = new Vector();
        TLog lf = new TLog();
        TConf conf = new TConf();
        Tile.field("de.vw.mib.hmi.internal.ServiceManager", "loggerFactory").set(null, lf);
        Tile.field(TileLook.IMG_SM, "loggerFactory").set(null, lf);
        Tile.field(TileLook.IMG_SM, "configurationManager").set(null, conf);
        Tile.field(TileLook.IMG_SM, "threadManager").set(null, new TThreads());
        TSpi spi = new TSpi();
        Tile.field(TileLook.IMG_SM, "imageSPI").set(null, spi);
        THmi hmi = new THmi();
        Tile.field(TileLook.VIEW_SM, "viewEventDispatcher").set(null, hmi);
        skinDir(1, 196, 200);
        skinDir(2, 39, 39);

        // the HMI's real language objects: a table like the skin's i18n files
        String[] pool = {"Radio", "MirrorLink", "Navigation", "${0}:\\nMirrorLink connected."};
        Object[] raw = {new int[] {0x4931386e, 1}, pool, new int[] {0, 1, 2, 1, 3}, new int[] {1, 2}};
        Object lang = real("de.vw.mib.datapool.internal.I18nLanguageImpl", new Class[] {Class.forName("[Ljava.lang.Object;")},
            new Object[] {raw});
        Object upd = real("de.vw.mib.datapool.internal.I18nDatapoolUpdaterImpl", new Class[0], new Object[0]);
        TileLook.fieldOf(upd.getClass(), "currentLanguage").set(upd, lang);
        TView view = new TView();
        call(upd, "registerI18nListener", new Class[] {Class.forName("de.vw.mib.datapool.I18nListener")}, new Object[] {view});
        // as on the car (drives 8-13): LscTNG holds the updater, the skin bundle is not started
        Tile.field(TileLook.LSC_SM, "i18nGuiUpdater").set(null, upd);
        check(TileLook.getStatic(TileLook.SKIN_SM, "i18nGuiUpdater") == null,
            "tile look: the skin bundle's updater is empty, as on the car");
        Class[] gi = {Integer.TYPE};
        check("MirrorLink".equals(call(upd, "getString", gi, new Object[] {new Integer(3)})),
            "tile look: the real getString loads \"MirrorLink\" (slot 3 loaded before us)");

        // the HMI's real image manager and cache; the original tile loaded as the HMI does
        // the hook ran its tile loop earlier with no HMI: it must not have set up
        // the image manager class (that fails for good without the services)
        Object mgr = null;
        try {
            mgr = TileLook.methodOf(Class.forName(TileLook.IMG_MGR), "getInstance", new Class[0]).invoke(null, new Object[0]); // as the HMI does, once its services exist
        } catch (Throwable t) {
            System.out.println(S.c("  image manager: ", String.valueOf(t)));
        }
        check(mgr != null, "tile look: the hook did not set up the HMI's image manager early; the real one starts now");
        look0(mgr);
        Tile.field(TileLook.WIDGETS_SM, "imageManager").set(null, mgr); // the widgets draw with it from now on
        Object cache = TileLook.get(mgr, "skinImageCache");
        java.lang.reflect.Method hash = TileLook.methodOf(Class.forName(TileLook.IMG_MGR), "calculateHashCode",
            new Class[] {Class.forName(TileLook.HCB), Integer.TYPE, Integer.TYPE, Integer.TYPE});
        Object hcb = Class.forName(TileLook.HCB).newInstance();
        long key = ((Long) hash.invoke(null, new Object[] {hcb, new Integer(1), new Integer(0), new Integer(3)})).longValue();
        Class[] bt = {Long.TYPE, Class.forName("java.nio.ByteBuffer"), Integer.TYPE, Integer.TYPE, Integer.TYPE};
        Object orig = real(TileLook.BUFIMG, bt, new Object[] {new Long(key), java.nio.ByteBuffer.allocateDirect(196 * 200 * 4),
            new Integer(7), new Integer(196), new Integer(200)});
        Class[] put = {Long.TYPE, Class.forName("de.vw.mib.cache.Cacheable")};
        Class[] lk = {Long.TYPE};
        call(cache, "put", put, new Object[] {new Long(key), orig});
        check(call(cache, "get", lk, new Object[] {new Long(key)}) == orig, "tile look: the original tile in the real cache");

        call(orig, "reference", new Class[0], new Object[0]); // something draws with it right now
        byte[] pic = new byte[196 * 200 * 4];
        for (int i = 0; i < pic.length; i++) { pic[i] = (byte) (i * 7); }
        TileLook look = new TileLook("CarPlay / Android Auto", "/Main_Menu/Mirror_Link_NC/", pic, 196, 200, new TileLook.Out() {
            public void note(String l) { notes.addElement(l); System.out.println(S.c("  note: ", l)); }
        });
        look.keep();
        hmi.idle();
        check(call(cache, "get", lk, new Object[] {new Long(key)}) == orig, "tile look: original in use (2 references) -> left alone this round");
        call(orig, "dispose", new Class[0], new Object[0]); // drawing done: only the cache holds it
        look.keep();
        hmi.idle();

        // caption
        check("CarPlay / Android Auto".equals(call(upd, "getString", gi, new Object[] {new Integer(1)})),
            "tile look: real getString(1) (not loaded yet) gives our text");
        check("CarPlay / Android Auto".equals(call(upd, "getString", gi, new Object[] {new Integer(3)})),
            "tile look: real getString(3) (loaded before) gives our text");
        check("Radio".equals(call(upd, "getString", gi, new Object[] {new Integer(0)}))
            && "${0}:\\nMirrorLink connected.".equals(call(upd, "getString", gi, new Object[] {new Integer(4)})),
            "tile look: other texts untouched (also the one that only contains MirrorLink)");
        String[] arr = (String[]) call(upd, "getStrings", gi, new Object[] {new Integer(0)});
        check(arr != null && arr.length == 2 && "CarPlay / Android Auto".equals(arr[0]) && "Navigation".equals(arr[1]),
            "tile look: real getStrings (text arrays) give our text too");
        check(view.updates == 1 && "HMI".equals(hmi.lastThread), "tile look: screens re-read their texts once, on the HMI thread");
        check(spi.released == 1, S.c("tile look: the original dropped the cache's own way (releaseImage ", S.i(spi.released), ")"));

        // picture
        Object cur = call(cache, "get", lk, new Object[] {new Long(key)});
        long cid = ((Long) call(cur, "getId", new Class[0], new Object[0])).longValue();
        check(cur != orig && cid == (key ^ TileLook.OWN_ID), "tile look: our picture under the tile's key, with its own id (GPU atlas)");
        check(((Integer) call(cur, "getWidth", new Class[0], new Object[0])).intValue() == 196
            && ((Integer) call(cur, "getHeight", new Class[0], new Object[0])).intValue() == 200
            && ((Integer) call(cur, "getFormat", new Class[0], new Object[0])).intValue() == 7
            && ((Integer) call(cur, "getByteSize", new Class[0], new Object[0])).intValue() == pic.length,
            "tile look: real BufferImage 196x200 RGBA, byte size = our picture");
        java.nio.ByteBuffer bb = (java.nio.ByteBuffer) call(cur, "getBuffer", new Class[0], new Object[0]);
        check(bb.capacity() == pic.length && bb.get(1000) == pic[1000] && bb.get(pic.length - 1) == pic[pic.length - 1],
            "tile look: its pixels are ours");
        check(((Integer) call(cur, "getReferenceCount", new Class[0], new Object[0])).intValue() == 2,
            "tile look: held once more than the cache (never evicted)");
        int size0 = ((Integer) call(cache, "size", new Class[0], new Object[0])).intValue();
        check(size0 == 1, S.c("tile look: the original entry really gone (cache size ", S.i(size0), ")"));

        // the cache fills up (1200 KB): others are evicted, ours stays
        for (int i = 0; i < 12; i++) {
            long k2 = ((Long) hash.invoke(null, new Object[] {hcb, new Integer(1), new Integer(0), new Integer(100 + i)})).longValue();
            Object o2 = real(TileLook.BUFIMG, bt, new Object[] {new Long(k2), java.nio.ByteBuffer.allocateDirect(196 * 200 * 4),
                new Integer(7), new Integer(196), new Integer(200)});
            call(cache, "put", put, new Object[] {new Long(k2), o2});
        }
        int size1 = ((Integer) call(cache, "size", new Class[0], new Object[0])).intValue();
        check(call(cache, "get", lk, new Object[] {new Long(key)}) == cur && size1 < 13,
            S.c("tile look: cache full -> others evicted (", S.i(size1), " left), ours stays"));

        // again: nothing changes
        int ran = hmi.ran;
        look.keep();
        hmi.idle();
        check(call(cache, "get", lk, new Object[] {new Long(key)}) == cur && view.updates == 1 && look.placed() == 1,
            "tile look: next round - same picture, no second text refresh");

        // a flush (as at a skin/language switch): put back within one round
        call(cache, "clear", new Class[0], new Object[0]);
        look.keep();
        hmi.idle();
        Object again = call(cache, "get", lk, new Object[] {new Long(key)});
        check(again != null && ((Long) call(again, "getId", new Class[0], new Object[0])).longValue() == (key ^ TileLook.OWN_ID),
            "tile look: after a cache flush ours is put back");

        // a new language: patched again
        String[] pool2 = {"Radio", "MirrorLink", "Navigation"};
        Object lang2 = real("de.vw.mib.datapool.internal.I18nLanguageImpl", new Class[] {Class.forName("[Ljava.lang.Object;")},
            new Object[] {new Object[] {new int[] {0x4931386e, 2}, pool2, new int[] {0, 1, 2, 1, 0}, new int[] {1, 2}}});
        call(upd, "languageChanged", new Class[] {Class.forName("java.lang.String"), Class.forName("de.vw.mib.i18n.I18nLanguage")},
            new Object[] {"de_DE", lang2});
        check("MirrorLink".equals(call(upd, "getString", gi, new Object[] {new Integer(1)})), "tile look: real language change -> MirrorLink");
        look.keep();
        hmi.idle();
        check("CarPlay / Android Auto".equals(call(upd, "getString", gi, new Object[] {new Integer(1)})) && view.updates == 3,
            "tile look: the new language patched and the screens refreshed");

        // another skin whose tile has another size: nothing changed there
        conf.skin = 2;
        look.keep();
        hmi.idle();
        long key2 = ((Long) hash.invoke(null, new Object[] {hcb, new Integer(2), new Integer(0), new Integer(3)})).longValue();
        boolean noted = false;
        for (int i = 0; i < notes.size(); i++) {
            noted |= ((String) notes.elementAt(i)).indexOf("skin 2") > 0 && ((String) notes.elementAt(i)).indexOf("not changed: picture #3 is 39x39x4") > 0;
        }
        check(call(cache, "get", lk, new Object[] {new Long(key2)}) == null && noted, "tile look: skin with a 39x39 tile -> not changed, said why");

        // undo: the original text back, our picture out
        conf.skin = 1;
        look.keep();
        hmi.idle();
        look.undo();
        hmi.idle();
        check("MirrorLink".equals(call(upd, "getString", gi, new Object[] {new Integer(1)})), "tile look: undo -> MirrorLink again");
        check(call(cache, "get", lk, new Object[] {new Long(key)}) == null, "tile look: undo -> our picture out of the cache");

        // the real files: mapping.txt parser and images.mif reader against the unit's own skin (if present)
        int[] m = TileLook.tileMifs("/tmp/mcpt/skin1/mapping.txt", "/Main_Menu/Mirror_Link_NC/");
        check(m.length == 1 && m[0] == 3, "tile look: mapping.txt -> one mif index (day = night)");
        Tile.field(TileLook.VIEW_SM, "viewEventDispatcher").set(null, null);
    }
}
