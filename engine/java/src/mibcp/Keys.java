package mibcp;

import java.lang.reflect.Field;
import java.util.Collection;
import java.util.Iterator;
import java.util.Map;
import java.util.Set;
import java.util.Vector;

import org.dsi.ifc.keypanel.DSIKeyPanelListener;

/**
 * CarPlay takes some hard keys while the phone is connected (ride mode,
 * "keys.takeover", off by default): the voice key (the car's own voice control
 * otherwise starts too and takes the speaker/mic from Siri, runs 22/23),
 * PHONE (the car's phone redialled through its own Bluetooth, run 22) and
 * MEDIA (switched the car to the iPhone's Bluetooth audio).
 *
 * How: the HMI gets hard keys from the key panel provider's dispatcher
 * (DSIKeyPanelProvider.dispatcher -> DSIKeyPanelDispatcher, AbstractDispatcher
 * confirmedListeners / unconfirmedListeners: ListenerMap.attribute2listeners,
 * a TreeMap of HashSets per attribute). In the ATTR_KEY sets every listener
 * that is not ours is replaced by a Filter that hands everything on, except
 * the listed keys while CarPlay owns them (press and its own release). Our own
 * spy stays in the set, so carplayd still sees every key. The swap happens
 * in our spy's own callbacks: on the dispatch thread itself (the dispatcher
 * walks a copy of each set, ListenerMap.iterate), so a set is never changed
 * under a running dispatch. remove() puts the HMI's listeners back.
 *
 * Drives 16-29 (2026-11-15): our picture is a window over the HMI's own
 * screen, and the HMI behind it went on getting touches, the right knob and
 * RADIO. Taps on CarPlay pressed the hidden screen's buttons (MENU -> Setup ->
 * Language: French, then Russian, drive 20; radio presets), RADIO switched
 * the band to AM (drives 21, 25: the radio screen was "already shown"). Now,
 * while CarPlay's picture is on screen (the display's active context is
 * ours, DM_ACTIVE_CONTEXT, and carplayd holds the keys), the HMI behind gets
 * no touch (attr 13: a touch is held back from its press to its release), no
 * right-knob turn or press and no RADIO (keys.screen, "1:16,1:15"). carplayd
 * still sees them all (our spy): touch and knob go to the phone, RADIO
 * switches to the car's screen.
 */
public final class Keys {
    private Keys() {}

    /** keys "panel:code", e.g. 4:50 voice, 4:53 phone (steering wheel), 1:1 MEDIA */
    private static int[][] owned = new int[0][];
    private static volatile boolean active;   /* CarPlay owns them now (carplayd: KEYS 1, keys.takeover=1) */
    private static volatile boolean phone;    /* carplayd has a phone (KEYS 1, also without takeover) */
    private static volatile boolean wanted;   /* something to filter: keys.takeover=1 or keys.screen */
    private static volatile boolean touchToo = true; /* keys.screen.touch */
    private static Vector filters = new Vector();
    private static Object ownSpy;
    private static Spies.Sink sink;
    private static String status = "not installed";
    private static org.osgi.framework.BundleContext ctx;
    /** keys and knobs ("panel:code", encoders too) the HMI behind does not get while CarPlay is on screen */
    private static int[][] screenOwned = parse("1:16,1:15");
    private static volatile int ownCtx = 250;   /* carplayd's own display context (KEYS 1 <ctx>) */
    private static volatile int shownCtx = -1;  /* the display's active context, last reported (DM_ACTIVE_CONTEXT) */
    private static volatile boolean rewrapWanted;
    static int touchesHeld, knobsHeld, keysHeld; /* (log, tests) */
    /** the key panel attributes whose sets get our Filter: keys, encoders, touch */
    static final int[] ATTRS_DEFAULT = {1, 2, 13};

    public static synchronized void configure(org.osgi.framework.BundleContext c, String list, Object spy, Spies.Sink s) {
        configure(c, list, null, spy, s);
    }

    /** screenList: keys.screen (null = "1:16,1:15": right knob, RADIO); touch: hold touches back too */
    public static synchronized void configure(org.osgi.framework.BundleContext c, String list, String screenList, Object spy,
            Spies.Sink s) {
        configure(c, list, screenList, true, spy, s);
    }

    public static synchronized void configure(org.osgi.framework.BundleContext c, String list, String screenList,
            boolean touch, Object spy, Spies.Sink s) {
        ctx = c;
        owned = parse(list);
        screenOwned = parse(screenList == null ? "1:16,1:15" : screenList);
        touchToo = touch;
        ownSpy = spy;
        sink = s;
        wanted = owned.length > 0 || screenOwned.length > 0 || touch;
    }

    static int[][] parse(String list) {
        Vector v = new Vector();
        String[] parts = S.split(list == null ? "" : list, ',');
        for (int i = 0; i < parts.length; i++) {
            int colon = parts[i].indexOf(':');
            if (colon > 0) {
                v.addElement(new int[] {S.toInt(parts[i].substring(0, colon), -1), S.toInt(parts[i].substring(colon + 1), -1)});
            }
        }
        int[][] r = new int[v.size()][];
        for (int i = 0; i < r.length; i++) {
            r[i] = (int[]) v.elementAt(i);
        }
        return r;
    }

    /** The display's active context (the Display spy, DM_ACTIVE_CONTEXT). */
    public static void context(int c) {
        shownCtx = c;
    }

    /** carplayd's own context (KEYS 1 <ctx>; 250 if it does not say). */
    public static void ownContext(int c) {
        if (c >= 0) {
            ownCtx = c;
        }
    }

    /** CarPlay's picture is on screen now: the HMI's screen is hidden behind it. */
    static boolean screen() {
        return phone && shownCtx >= 0 && shownCtx == ownCtx;
    }

    private static Thread owner; /* the bridge client (carplayd) that took the keys */

    public static synchronized void setActive(boolean on) {
        setActive(on, on);
    }

    /** KEYS 1/0 from carplayd: own = the listed keys are CarPlay's (keys.takeover), on = it has a phone */
    public static synchronized void setActive(boolean own, boolean on) {
        active = own && on;
        phone = on;
        owner = on ? Thread.currentThread() : null;
    }

    /** A bridge client went away: if it had the keys (carplayd ended or crashed), the car gets them back. */
    public static synchronized void clientGone(Thread t) {
        if (owner == t) {
            active = false;
            phone = false;
            owner = null;
        }
    }

    public static boolean active() {
        return active;
    }

    public static String status() {
        return status;
    }

    static void say(String line) {
        Spies.Sink k = sink;
        if (k != null) {
            k.event(line);
        }
    }

    /** for the log: what the HMI behind CarPlay did not get */
    public static String heldBack() {
        return S.w(new String[] {"touch events", S.i(touchesHeld), "knob turns", S.i(knobsHeld), "keys", S.i(keysHeld)});
    }

    static boolean owns(int panel, int code) {
        return in(owned, panel, code);
    }

    static boolean screenOwns(int panel, int code) {
        return in(screenOwned, panel, code);
    }

    private static boolean in(int[][] o, int panel, int code) {
        for (int i = 0; i < o.length; i++) {
            if (o[i][0] == panel && o[i][1] == code) {
                return true;
            }
        }
        return false;
    }

    /** From our spy's callbacks (the dispatch thread): installs once; a re-wrap asked for by Again runs here. */
    public static void installHere() {
        if (rewrapWanted) {
            rewrapWanted = false;
            String r = rewrap();
            if (sink != null) {
                sink.event(S.c("KEYS again after the key panel came back: ", r));
            }
            return;
        }
        if (!wanted || filters.size() > 0 || status.startsWith("failed")) {
            return;
        }
        try {
            Object disp = dispatcher();
            if (disp == null) {
                status = "failed: no key panel dispatcher";
            } else {
                int n = wrapAll(disp);
                status = n > 0 ? S.c("installed, HMI listeners wrapped: ", S.i(n)) : "failed: no HMI key listener found";
            }
        } catch (Throwable t) {
            status = S.c("failed: ", String.valueOf(t));
        }
        if (sink != null) {
            sink.event(S.c("KEYS ", status));
        }
    }

    /** Again (another thread): the re-wrap runs on the dispatch thread at the next key panel event. */
    public static void rewrapSoon() {
        if (wanted) {
            rewrapWanted = true;
        }
    }

    static int keyAttribute() {
        return attr("ATTR_KEY", 1);
    }

    static int attr(String name, int dflt) {
        try {
            Field f = Class.forName("org.dsi.ifc.keypanel.DSIKeyPanel").getField(name);
            return f.getInt(null);
        } catch (Throwable t) {
            return dflt;
        }
    }

    /** keys, encoders, touch */
    static int[] attrs() {
        return new int[] {attr("ATTR_KEY", ATTRS_DEFAULT[0]), attr("ATTR_ENCODER", ATTRS_DEFAULT[1]),
            attr("ATTR_GESTURE", ATTRS_DEFAULT[2])};
    }

    static int wrapAll(Object disp) throws Exception {
        int n = 0;
        int[] a = attrs();
        for (int i = 0; i < a.length; i++) {
            n += wrap(disp, a[i], "de.vw.mib");
        }
        return n;
    }

    /** The key panel dispatcher, through the provider's OSGi registration (Dsi). */
    static Object testDispatcher; /* (tests: the stand-in dispatcher) */

    static Object dispatcher() throws Exception {
        if (testDispatcher != null) {
            return testDispatcher;
        }
        Object p = Dsi.service(ctx, "org.dsi.ifc.keypanel.DSIKeyPanel");
        return p == null ? null : Cluster.field(p, "dispatcher");
    }

    /** Wraps every foreign listener in the attribute's sets; returns how many. */
    static synchronized int wrap(Object disp, int attr, String prefix) throws Exception {
        int n = 0;
        String[] maps = {"confirmedListeners", "unconfirmedListeners"};
        for (int m = 0; m < maps.length; m++) {
            Object lm = Cluster.field(disp, maps[m]);
            Object a2l = lm == null ? null : Cluster.field(lm, "attribute2listeners");
            if (!(a2l instanceof Map)) {
                continue;
            }
            Object set = ((Map) a2l).get(new Integer(attr));
            if (!(set instanceof Set)) {
                continue;
            }
            Set s = (Set) set;
            Vector foreign = new Vector();
            for (Iterator it = s.iterator(); it.hasNext();) {
                Object l = it.next();
                /* only the HMI's own listeners (de.vw.mib...): never ours or anything around ours */
                if (l != ownSpy && !(l instanceof Filter) && l instanceof DSIKeyPanelListener
                        && l.getClass().getName().startsWith(prefix)) {
                    foreign.addElement(l);
                }
            }
            for (int i = 0; i < foreign.size(); i++) {
                DSIKeyPanelListener l = (DSIKeyPanelListener) foreign.elementAt(i);
                if (wrappedIn(s, l)) {
                    /* the HMI subscribed again (its service came back): it is behind our filter already */
                    s.remove(l);
                    duplicates++;
                    if (sink != null) {
                        sink.event(S.c("KEYS HMI listener came again, already behind our filter: ", l.getClass().getName()));
                    }
                    continue;
                }
                Filter f = new Filter(l, s);
                s.remove(l);
                s.add(f);
                filters.addElement(f);
                n++;
                if (sink != null) {
                    sink.event(S.c("KEYS wrapped ", l.getClass().getName()));
                }
            }
        }
        return n;
    }

    static int duplicates;

    private static boolean wrappedIn(Set s, Object l) {
        for (Iterator it = s.iterator(); it.hasNext();) {
            Object o = it.next();
            if (o instanceof Filter && ((Filter) o).inner == l) {
                return true;
            }
        }
        return false;
    }

    /**
     * After the key panel's service came again (Again): the HMI's listener in
     * the current dispatcher wrapped (a new one) or its second copy taken out
     * (already behind our filter). Returns a short status for the log.
     */
    public static synchronized String rewrap() {
        if (!wanted) {
            return "takeover off";
        }
        try {
            Object disp = dispatcher();
            if (disp == null) {
                return "no key panel dispatcher";
            }
            int d0 = duplicates;
            int n = wrapAll(disp);
            if (n > 0 && !status.startsWith("installed")) {
                status = S.c("installed, HMI listeners wrapped: ", S.i(n));
            }
            return S.c(new String[] {"wrapped ", S.i(n), ", again ", S.i(duplicates - d0), ", filters ", S.i(filters.size())});
        } catch (Throwable t) {
            return S.c("failed: ", String.valueOf(t));
        }
    }

    /** Puts the HMI's own listeners back (hook stop). */
    public static synchronized void remove() {
        for (int i = 0; i < filters.size(); i++) {
            Filter f = (Filter) filters.elementAt(i);
            try {
                f.set.remove(f);
                f.set.add(f.inner);
            } catch (Throwable t) {
                /* the HMI is going down */
            }
        }
        filters.removeAllElements();
        status = "removed";
    }

    static int filtered;

    /** The HMI's listener behind our filter: everything handed on but owned keys while active. */
    static final class Filter implements DSIKeyPanelListener {
        final DSIKeyPanelListener inner;
        final Set set;
        private final Vector held = new Vector(); /* "panel:code" pressed while owned */

        Filter(DSIKeyPanelListener inner, Set set) {
            this.inner = inner;
            this.set = set;
        }

        private boolean inTouch, holdTouch; /* a touch in progress / held back from the HMI */

        public void updateKey(int panel, int code, int state, int d) {
            String k = S.c(S.i(panel), ":", S.i(code));
            boolean mine = active && owns(panel, code);
            boolean hidden = !mine && screen() && screenOwns(panel, code);
            if (state != 0 && (mine || hidden)) {
                if (!held.contains(k)) {
                    held.addElement(k);
                    if (hidden && ++keysHeld <= 3) {
                        say(S.c("KEYS key ", S.c(k, " held back from the HMI behind CarPlay's picture")));
                    }
                }
                filtered++;
                return; /* press / long / repeat: CarPlay's */
            }
            if (state == 0 && held.contains(k)) {
                held.removeElement(k);
                return; /* the release of a key CarPlay had */
            }
            inner.updateKey(panel, code, state, d);
        }

        public void updateEncoder(int a, int b, int c, int d) {
            if (screen() && screenOwns(a, b)) {
                if (++knobsHeld == 1) {
                    say("KEYS first knob turn held back from the HMI behind CarPlay's picture");
                }
                return; /* the right knob turns CarPlay's focus, not the hidden screen's list */
            }
            inner.updateEncoder(a, b, c, d);
        }

        public void updateDisplayTurnMechStatus(int a, int b) {
            inner.updateDisplayTurnMechStatus(a, b);
        }

        public void updateRecognizerLanguage(int a, String s, int b) {
            inner.updateRecognizerLanguage(a, s, b);
        }

        public void updateRecognizerMode(int a, int b, int c) {
            inner.updateRecognizerMode(a, b, c);
        }

        public void updateCharacterEvent(int a, String s, int b) {
            inner.updateCharacterEvent(a, s, b);
        }

        /** b = the phase (4 press, 5 drag, 6 flick, 1 tap, 2 double tap, 3 release, 8/9/11 more fingers):
         * a whole touch, press to release, goes to the HMI or is held back - never half of one. */
        public void updateGesture(int a, int b, int c, int d, int e, int f, int g, int h) {
            if (b == 4 || !inTouch) {
                holdTouch = touchToo && screen();
            }
            inTouch = !(b == 1 || b == 2 || b == 3);
            if (holdTouch) {
                if (++touchesHeld == 1) {
                    say("KEYS first touch held back from the HMI behind CarPlay's picture");
                }
                return;
            }
            inner.updateGesture(a, b, c, d, e, f, g, h);
        }

        public void genericSettingResponse(int a, int b, int c) {
            inner.genericSettingResponse(a, b, c);
        }

        public void updateProximity(int a, int b, int c) {
            inner.updateProximity(a, b, c);
        }

        public void lastKey(int a, int b, int c) {
            inner.lastKey(a, b, c);
        }

        public void asyncException(int a, String s, int b) {
            inner.asyncException(a, s, b);
        }

        public int hashCode() {
            return inner.hashCode();
        }

        public boolean equals(Object o) {
            return o == this;
        }
    }

    /** For the tests: the sets a Filter sits in. */
    static Collection installed() {
        return filters;
    }
}
