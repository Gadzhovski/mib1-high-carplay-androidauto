package mibcp;

import java.lang.reflect.Array;
import java.lang.reflect.Field;
import java.lang.reflect.Modifier;
import java.util.Collection;
import java.util.Iterator;
import java.util.Vector;

/**
 * Read-only look at the instrument cluster code inside the HMI (run 23).
 *
 * The unit feeds the cluster over BAP: de.vw.mib.asl.internal.bap.ServiceManager
 * .serviceManager.bapDispatcher (BAPDispatcherTarget) holds the logical control
 * units in theBAPLogicalControlUnits - AudioSD, NavSD, Telephone, MFL, either
 * the mqbab or the mqbab2 generation, chosen at start from the cluster's
 * version. Their stages (CurrentStationInfo, ManeuverDescriptor, ...) send
 * what the cluster shows. This walks those objects by reflection and writes
 * class names and plain field values to the hook log ("CLUSTER ..."), so the
 * next step (CarPlay's song and route on the cluster) is built on what this
 * car really runs. Nothing is called, set or sent.
 */
public final class Cluster {
    private Cluster() {}

    static final String BAP_SM = "de.vw.mib.asl.internal.bap.ServiceManager";

    /** Where the lines go (the hook log; a list in the tests). */
    public interface Out {
        void line(String text);
    }

    /** Walks the BAP units; returns the number of lines written. */
    public static int probe(Out out, int budget) {
        return probe(out, budget, null);
    }

    /** As probe, only units whose class name contains only (null = audio, nav, phone). */
    public static int probe(Out out, int budget, String only) {
        Walker w = new Walker(out, budget);
        try {
            Object sm = staticField(BAP_SM, "serviceManager");
            if (sm == null) {
                w.say("CLUSTER no BAP ServiceManager (not started)");
                return w.lines;
            }
            Object disp = field(sm, "bapDispatcher");
            if (disp == null) {
                w.say("CLUSTER no BAP dispatcher");
                return w.lines;
            }
            w.say(S.c("CLUSTER dispatcher ", disp.getClass().getName()));
            Object units = field(disp, "theBAPLogicalControlUnits");
            if (!(units instanceof Collection)) {
                w.say("CLUSTER no unit list");
                return w.lines;
            }
            Iterator it = ((Collection) units).iterator();
            int n = 0;
            while (it.hasNext()) {
                Object u = it.next();
                String name = u == null ? "null" : u.getClass().getName();
                w.say(S.w(new String[] {"CLUSTER unit", S.i(n++), name}));
                /* the parts the cluster shows: audio, navigation, phone */
                if (only != null ? name.indexOf(only) >= 0
                        : name.indexOf("audiosd") >= 0 || name.indexOf("navsd") >= 0 || name.indexOf("telephone") >= 0) {
                    w.walk(S.c("u", S.i(n - 1)), u, 4);
                }
            }
        } catch (Throwable t) {
            w.say(S.c("CLUSTER probe error ", String.valueOf(t)));
        }
        return w.lines;
    }

    /* ---- run 23: CarPlay's song on the cluster's audio page ----
     * The HMI's AudioSD CurrentStationInfo stage sends nothing for AUX (source
     * 3, how the car sees CarPlay); for USB/BT music it sends title (type 72),
     * artist (73), album (74). We send the same through that stage, as the
     * HMI does: dequeueBAPEntity() -> fill -> setCurrentStationInfo(). */
    static final int PI_TITLE = 72, SI_ARTIST = 73, TI_ALBUM = 74;
    private static Object songStage;
    private static java.lang.reflect.Method songTake, songSend;
    /* any other AudioSD stage, by its setter name: {stage, take, send} */
    private static java.util.Hashtable stages = new java.util.Hashtable();
    private static Object srcOriginal;  /* the HMI's own last ActiveSource while ours is out */
    private static String hmiHad = "?";  /* ... as text, for the log */

    /** "type 13 reference 5 list state 3" of an ActiveSource status (log only). */
    static String describe(Object st) {
        String[] n = {"sourceType", "sourceList_Reference", "list_State"};
        String[] t = {"type ", " reference ", " list state "};
        StringBuffer b = new StringBuffer();
        for (int i = 0; i < n.length; i++) {
            Field f = st == null ? null : find(st.getClass(), n[i]);
            try {
                b.append(t[i]).append(f == null ? "?" : String.valueOf(f.getInt(st)));
            } catch (Throwable e) {
                b.append(t[i]).append('?');
            }
        }
        return b.toString();
    }

    /** Looks for the stage again at the next song (tests). */
    static synchronized void forgetSong() {
        songStage = null;
        stages.clear();
        srcOriginal = null;
    }

    /** {stage, dequeueBAPEntity, setter} of the AudioSD stage with that setter, or null. */
    static Object[] stage(String setter) throws Exception {
        return stageIn("audiosd", setter);
    }

    /** {stage, dequeueBAPEntity, setter} of the stage with that setter in the BAP
     * unit whose class name contains unit ("audiosd", "telephone"), or null. */
    static Object[] stageIn(String unit, String setter) throws Exception {
        String key = S.c(unit, "/", setter);
        Object[] st = (Object[]) stages.get(key);
        if (st != null) {
            return st;
        }
        Object sm = staticField(BAP_SM, "serviceManager");
        Object disp = sm == null ? null : field(sm, "bapDispatcher");
        Object units = disp == null ? null : field(disp, "theBAPLogicalControlUnits");
        if (!(units instanceof Collection)) {
            return null;
        }
        Iterator it = ((Collection) units).iterator();
        while (it.hasNext()) {
            Object u = it.next();
            if (u != null && u.getClass().getName().indexOf(unit) >= 0) {
                Object found = searchFor(u, 4, new Vector(), setter);
                if (found != null) {
                    st = new Object[] {found, method(found.getClass(), "dequeueBAPEntity", null),
                        method(found.getClass(), setter, "")};
                    stages.put(key, st);
                    return st;
                }
            }
        }
        return null;
    }

    /* the first object (depth-limited) with dequeueBAPEntity() and setter(x) */
    private static Object searchFor(Object o, int depth, Vector seen, String setter) {
        if (o == null || depth < 0) {
            return null;
        }
        for (int i = 0; i < seen.size(); i++) {
            if (seen.elementAt(i) == o) {
                return null;
            }
        }
        seen.addElement(o);
        Class c = o.getClass();
        if (c.isArray() || o instanceof Collection) {
            Vector items = new Vector();
            if (c.isArray()) {
                for (int i = 0; i < Array.getLength(o) && i < 128; i++) {
                    items.addElement(Array.get(o, i));
                }
            } else {
                Iterator it = ((Collection) o).iterator();
                for (int i = 0; it.hasNext() && i < 128; i++) {
                    items.addElement(it.next());
                }
            }
            for (int i = 0; i < items.size(); i++) {
                Object e = items.elementAt(i);
                Object r = e != null && Walker.enter(e) ? searchFor(e, depth - 1, seen, setter) : null;
                if (r != null) {
                    return r;
                }
            }
            return null;
        }
        if (method(c, "dequeueBAPEntity", null) != null && method(c, setter, "") != null) {
            return o;
        }
        for (Class k = c; k != null && !k.getName().equals("java.lang.Object"); k = k.getSuperclass()) {
            Field[] fs;
            try {
                fs = k.getDeclaredFields();
            } catch (Throwable e) {
                continue;
            }
            for (int i = 0; i < fs.length; i++) {
                if (Modifier.isStatic(fs[i].getModifiers()) || fs[i].getType().isPrimitive()) {
                    continue;
                }
                Object v;
                try {
                    fs[i].setAccessible(true);
                    v = fs[i].get(o);
                } catch (Throwable e) {
                    continue;
                }
                if (v != null && (v.getClass().isArray() || v instanceof Collection || Walker.enter(v))) {
                    Object r = searchFor(v, depth - 1, seen, setter);
                    if (r != null) {
                        return r;
                    }
                }
            }
        }
        return null;
    }

    /* copies the int/boolean fields (and one level of BAP sub-objects) of a to b */
    static void copyFields(Object a, Object b) throws Exception {
        for (Class k = a.getClass(); k != null && !k.getName().equals("java.lang.Object"); k = k.getSuperclass()) {
            Field[] fs = k.getDeclaredFields();
            for (int i = 0; i < fs.length; i++) {
                Field f = fs[i];
                if (Modifier.isStatic(f.getModifiers()) || Modifier.isFinal(f.getModifiers())) {
                    continue;
                }
                f.setAccessible(true);
                Class t = f.getType();
                if (t == Integer.TYPE) {
                    f.setInt(b, f.getInt(a));
                } else if (t == Boolean.TYPE) {
                    f.setBoolean(b, f.getBoolean(a));
                } else if (!t.isPrimitive()) {
                    Object va = f.get(a), vb = f.get(b);
                    if (va != null && vb != null && va.getClass() == vb.getClass() && Walker.enter(va)
                            && va.getClass().getName().indexOf("serializer") >= 0) {
                        copyFields(va, vb);
                    }
                }
            }
        }
    }

    /** While CarPlay's music plays: the cluster's active source as a media player
     * (type, e.g. 16 generic player) named name; type 0 = the HMI's own again. */
    public static synchronized String source(int type, String name) {
        try {
            Object[] a = stage("setActiveSource");
            if (a == null || a[1] == null || a[2] == null) {
                return "CLUSTER source: no AudioSD ActiveSource stage found";
            }
            Object cur = lastSent(a[0]);
            Object st = ((java.lang.reflect.Method) a[1]).invoke(a[0], new Object[0]);
            if (st == null) {
                return "CLUSTER source: no status object";
            }
            String what;
            if (type > 0) {
                Field ct = cur == null ? null : find(cur.getClass(), "sourceType");
                if (srcOriginal == null && cur != null && (ct == null || ct.getInt(cur) != type)) { /* the HMI's own (not ours), for later */
                    srcOriginal = ((java.lang.reflect.Method) a[1]).invoke(a[0], new Object[0]);
                    copyFields(cur, srcOriginal);
                    hmiHad = describe(cur);
                }
                if (cur != null) {
                    copyFields(cur, st);
                }
                setInt(st, "sourceType", type);
                what = S.c("type ", S.i(type));
            } else {
                if (srcOriginal == null) {
                    return "CLUSTER source: nothing to put back";
                }
                copyFields(srcOriginal, st);
                srcOriginal = null;
                what = "the HMI's own back";
            }
            ((java.lang.reflect.Method) a[2]).invoke(a[0], new Object[] {st});
            String r = S.w(new String[] {"CLUSTER source", what, "sent via", a[0].getClass().getName()});
            if (type > 0) {
                r = S.c(r, cur == null ? " (the HMI's own source not readable)" : S.c(" (the HMI had ", hmiHad, ")"));
            }
            Object[] n = stage("setActiveSourceName");
            if (n != null && n[1] != null && n[2] != null) {
                Object ns = ((java.lang.reflect.Method) n[1]).invoke(n[0], new Object[0]);
                setText(ns, "sourceName", type > 0 ? name : "");
                ((java.lang.reflect.Method) n[2]).invoke(n[0], new Object[] {ns});
                r = S.c(r, S.c(", name \"", type > 0 ? name : "", "\""));
            }
            return r;
        } catch (Throwable t) {
            return S.c("CLUSTER source error ", String.valueOf(t));
        }
    }

    /**
     * What the cluster got last from this stage, read where the HMI keeps it:
     * the stage's context is the unit's data pool (AbstractBAPDataPool, the only
     * BAPStageContext), dataPool maps the stage's functionId() to a
     * BAPDataPoolValueAdapter, getLastValidValue() is the value sent last (by
     * the HMI or by us; sendUpdate compares against it). Drives 11-13: the
     * S1054 ActiveSource.lastReportedData() returns null (always), so the
     * HMI's own source was never kept for CL_CLEAR. Reads only; null if not found.
     */
    static Object lastSent(Object stage) {
        try {
            java.lang.reflect.Method lr = method(stage.getClass(), "lastReportedData", null);
            Object v = lr == null ? null : lr.invoke(stage, new Object[0]);
            if (v != null) {
                return v;
            }
            Object ctx = field(stage, "context");
            Object dp = ctx == null ? null : field(ctx, "dataPool");
            java.lang.reflect.Method fid = method(stage.getClass(), "functionId", null);
            java.lang.reflect.Method get = dp == null ? null : method(dp.getClass(), "get", "int");
            if (fid == null || get == null) {
                return null;
            }
            Object ad = get.invoke(dp, new Object[] {fid.invoke(stage, new Object[0])});
            java.lang.reflect.Method lv = ad == null ? null : method(ad.getClass(), "getLastValidValue", null);
            return lv == null ? null : lv.invoke(ad, new Object[0]);
        } catch (Throwable t) {
            return null;
        }
    }

    /* the HMI's own CallState / CallInfo while ours are out (put back at the end) */
    private static Object callOrig, infoOrig;
    private static String origName = "", origNumber = "";
    private static boolean callOut;

    /** a BAPString field's text ("" if none or not readable) */
    static String getText(Object o, String name) {
        try {
            Field f = o == null ? null : find(o.getClass(), name);
            Object bs = f == null ? null : f.get(o);
            Object c = bs == null ? null : field(bs, "content");
            return c instanceof String ? (String) c : "";
        } catch (Throwable t) {
            return "";
        }
    }

    /**
     * CarPlay's call on the cluster's phone page (drive 12: the phone sends
     * CallName/CallNumber): the Telephone unit's CallState (callState0: 1
     * ringing, 2 active, 3 dialing; callType0 1 = single voice call) and
     * CallInfo (pbName0 / telNumber0), filled from the HMI's last values (only
     * these fields changed) and sent through the stages - sent only if they
     * differ from what the cluster has (the HMI's dedupe), so it is also the
     * keeper. Returns a log line, null if nothing was sent.
     */
    public static synchronized String call(int state, String name, String number) {
        try {
            Object[] cs = stageIn("telephone", "setCallstate");
            Object[] ci = stageIn("telephone", "setCallInfo");
            if (cs == null || cs[1] == null || cs[2] == null) {
                return "CLUSTER call: no Telephone CallState stage found";
            }
            Object curS = lastSent(cs[0]);
            Object curI = ci == null ? null : lastSent(ci[0]);
            if (!callOut) { /* the HMI's own, for later */
                callOrig = copyOf(cs, curS);
                infoOrig = ci == null ? null : copyOf(ci, curI);
                origName = getText(curI, "pbName0"); /* texts are not copied by copyFields */
                origNumber = getText(curI, "telNumber0");
                callOut = true;
            }
            Object st = copyOf(cs, curS);
            setInt(st, "callState0", state);
            setInt(st, "callType0", 1);
            Object okS = ((java.lang.reflect.Method) cs[2]).invoke(cs[0], new Object[] {st});
            Object okI = null;
            if (ci != null && ci[1] != null && ci[2] != null) {
                Object inf = copyOf(ci, curI);
                setText(inf, "pbName0", name);
                setText(inf, "telNumber0", number);
                setInt(inf, "category0", 0);
                okI = ((java.lang.reflect.Method) ci[2]).invoke(ci[0], new Object[] {inf});
            }
            if (!Boolean.TRUE.equals(okS) && !Boolean.TRUE.equals(okI)) {
                return null;
            }
            return S.w(new String[] {"CLUSTER call state", S.i(state), S.c("\"", name, "\""), number, "sent: state",
                String.valueOf(okS), "info", String.valueOf(okI)});
        } catch (Throwable t) {
            return S.c("CLUSTER call error ", String.valueOf(t));
        }
    }

    /** The call is over: the HMI's own CallState / CallInfo back (from before ours). */
    public static synchronized String callEnd() {
        if (!callOut) {
            return null;
        }
        callOut = false;
        try {
            Object[] cs = stageIn("telephone", "setCallstate");
            Object[] ci = stageIn("telephone", "setCallInfo");
            Object st = copyOf(cs, callOrig);
            if (callOrig == null) { /* nothing readable before: idle */
                setInt(st, "callState0", 0);
                setInt(st, "callType0", 0);
            }
            ((java.lang.reflect.Method) cs[2]).invoke(cs[0], new Object[] {st});
            if (ci != null && ci[2] != null) {
                Object inf = copyOf(ci, infoOrig);
                setText(inf, "pbName0", origName);
                setText(inf, "telNumber0", origNumber);
                ((java.lang.reflect.Method) ci[2]).invoke(ci[0], new Object[] {inf});
            }
            callOrig = infoOrig = null;
            return "CLUSTER call over: the HMI's own phone page back";
        } catch (Throwable t) {
            return S.c("CLUSTER call end error ", String.valueOf(t));
        }
    }

    /** a fresh status from the stage (dequeueBAPEntity), with from's fields copied if given */
    private static Object copyOf(Object[] stage, Object from) throws Exception {
        Object st = ((java.lang.reflect.Method) stage[1]).invoke(stage[0], new Object[0]);
        if (st != null && from != null) {
            copyFields(from, st);
        }
        return st;
    }

    /** The source type in the AudioSD ActiveSource the cluster got last (-1: not known). */
    static int reportedSourceType() {
        try {
            Object[] a = stage("setActiveSource");
            Object cur = a == null ? null : lastSent(a[0]);
            Field f = cur == null ? null : find(cur.getClass(), "sourceType");
            return f == null ? -1 : f.getInt(cur);
        } catch (Throwable t) {
            return -1;
        }
    }

    /**
     * Drives 11-13 (owner: the cluster showed "loading audio source", not the
     * song): our ActiveSource went out once per drive and the song every 20 s;
     * the HMI's own stages send theirs again whenever its media state changes.
     * Called every 2 s while CarPlay's music plays: the ActiveSource back to
     * ours if the HMI changed it (its latest kept for CL_CLEAR), the song again
     * (the stage itself sends only when it differs from what the cluster has:
     * true = it had been replaced). Returns a log line when it changed
     * something, else null.
     */
    public static synchronized String keep(int type, String name, String title, String artist, String album) {
        String r = null;
        int had = reportedSourceType();
        if (type > 0 && had >= 0 && had != type) {
            srcOriginal = null; /* the HMI's newest is its own state now: put back at the end */
            r = S.c(S.c("CLUSTER keep: the HMI had set source type ", S.i(had), " - "), source(type, name));
        }
        try {
            if (songStage != null || findSongStage()) {
                Object st = songTake.invoke(songStage, new Object[0]);
                if (st != null) {
                    fillSong(st, title, artist, album);
                    Object ok = songSend.invoke(songStage, new Object[] {st});
                    if (Boolean.TRUE.equals(ok)) {
                        r = S.c(r == null ? "" : S.c(r, "; "), "CLUSTER keep: the song had been replaced - sent again");
                    }
                }
            }
        } catch (Throwable t) {
            songStage = null;
            r = S.c("CLUSTER keep error ", String.valueOf(t));
        }
        return r;
    }

    /** Sends title/artist/album (all "" = no information, as for AUX); returns a log line. */
    public static synchronized String song(String title, String artist, String album) {
        try {
            if (songStage == null && !findSongStage()) {
                return "CLUSTER song: no AudioSD CurrentStationInfo stage found";
            }
            Object st = songTake.invoke(songStage, new Object[0]);
            if (st == null) {
                return "CLUSTER song: the stage gave no status object";
            }
            fillSong(st, title, artist, album);
            Object ok = songSend.invoke(songStage, new Object[] {st});
            return S.w(new String[] {"CLUSTER song sent via", songStage.getClass().getName(), "->", String.valueOf(ok)});
        } catch (Throwable t) {
            songStage = null;
            return S.c("CLUSTER song error ", String.valueOf(t));
        }
    }

    /** Fills a CurrentStationInfo_Status (both BAP generations use these names). */
    static void fillSong(Object st, String title, String artist, String album) throws Exception {
        boolean any = title.length() > 0;
        setText(st, "primaryInformation", title);
        setInt(st, "pi_Type", any ? PI_TITLE : 0);
        setInt(st, "pi_Id", 0);
        setText(st, "secondaryInformation", artist);
        setInt(st, "si_Type", artist.length() > 0 ? SI_ARTIST : 0);
        setText(st, "tertiaryInformation", album);
        setInt(st, "ti_Type", album.length() > 0 ? TI_ALBUM : 0);
        setText(st, "quaternaryInformation", "");
        setInt(st, "qi_Type", 0);
    }

    static void setInt(Object o, String name, int v) throws Exception {
        Field f = find(o.getClass(), name);
        if (f == null) {
            throw new NoSuchFieldException(name);
        }
        f.setInt(o, v);
    }

    static void setText(Object o, String name, String v) throws Exception {
        Field f = find(o.getClass(), name);
        Object bs = f == null ? null : f.get(o);
        if (bs == null) {
            throw new NoSuchFieldException(name);
        }
        java.lang.reflect.Method m = method(bs.getClass(), "setContent", "java.lang.String");
        if (m == null) {
            throw new NoSuchMethodException(S.c(name, ".setContent"));
        }
        m.invoke(bs, new Object[] {v});
    }

    /** A method by name and (one or no) parameter type, declared anywhere up the hierarchy. */
    static java.lang.reflect.Method method(Class c, String name, String param) {
        for (Class k = c; k != null; k = k.getSuperclass()) {
            java.lang.reflect.Method[] ms;
            try {
                ms = k.getDeclaredMethods();
            } catch (Throwable e) {
                continue;
            }
            for (int i = 0; i < ms.length; i++) {
                Class[] ps = ms[i].getParameterTypes();
                if (!ms[i].getName().equals(name)) {
                    continue;
                }
                if ((param == null && ps.length == 0)
                        || (param != null && ps.length == 1 && (param.length() == 0 || ps[0].getName().equals(param)))) {
                    try {
                        ms[i].setAccessible(true);
                    } catch (Throwable e) {
                        /* public anyway */
                    }
                    return ms[i];
                }
            }
        }
        return null;
    }

    /** Searches the AudioSD unit's objects for the stage that can take and send a CurrentStationInfo. */
    static boolean findSongStage() throws Exception {
        Object sm = staticField(BAP_SM, "serviceManager");
        Object disp = sm == null ? null : field(sm, "bapDispatcher");
        Object units = disp == null ? null : field(disp, "theBAPLogicalControlUnits");
        if (!(units instanceof Collection)) {
            return false;
        }
        Vector seen = new Vector();
        Iterator it = ((Collection) units).iterator();
        while (it.hasNext()) {
            Object u = it.next();
            if (u != null && u.getClass().getName().indexOf("audiosd") >= 0 && search(u, 4, seen)) {
                return true;
            }
        }
        return false;
    }

    private static boolean search(Object o, int depth, Vector seen) {
        if (o == null || depth < 0) {
            return false;
        }
        for (int i = 0; i < seen.size(); i++) {
            if (seen.elementAt(i) == o) {
                return false;
            }
        }
        seen.addElement(o);
        Class c = o.getClass();
        if (c.isArray()) {
            int n = Array.getLength(o);
            for (int i = 0; i < n && i < 128; i++) {
                Object e = Array.get(o, i);
                if (e != null && Walker.enter(e) && search(e, depth - 1, seen)) {
                    return true;
                }
            }
            return false;
        }
        if (o instanceof Collection) {
            Iterator it = ((Collection) o).iterator();
            for (int i = 0; it.hasNext() && i < 128; i++) {
                Object e = it.next();
                if (e != null && Walker.enter(e) && search(e, depth - 1, seen)) {
                    return true;
                }
            }
            return false;
        }
        java.lang.reflect.Method take = method(c, "dequeueBAPEntity", null);
        java.lang.reflect.Method send = method(c, "setCurrentStationInfo", "");
        if (take != null && send != null) {
            songStage = o;
            songTake = take;
            songSend = send;
            return true;
        }
        for (Class k = c; k != null && !k.getName().equals("java.lang.Object"); k = k.getSuperclass()) {
            Field[] fs;
            try {
                fs = k.getDeclaredFields();
            } catch (Throwable e) {
                continue;
            }
            for (int i = 0; i < fs.length; i++) {
                if (Modifier.isStatic(fs[i].getModifiers()) || fs[i].getType().isPrimitive()) {
                    continue;
                }
                Object v;
                try {
                    fs[i].setAccessible(true);
                    v = fs[i].get(o);
                } catch (Throwable e) {
                    continue;
                }
                if (v != null && (v.getClass().isArray() || v instanceof Collection || Walker.enter(v))
                        && search(v, depth - 1, seen)) {
                    return true;
                }
            }
        }
        return false;
    }

    /* the NavSD stage that reads the route guidance state (732) */
    private static Object rgStage;
    private static java.lang.reflect.Method rgGet;

    /** The car's own route guidance state as the cluster code reads it (0 = none), -1 unknown. Read only. */
    public static synchronized int routeState() {
        try {
            if (rgStage == null) {
                Object sm = staticField(BAP_SM, "serviceManager");
                Object disp = sm == null ? null : field(sm, "bapDispatcher");
                Object units = disp == null ? null : field(disp, "theBAPLogicalControlUnits");
                if (!(units instanceof Collection)) {
                    return -1;
                }
                Iterator it = ((Collection) units).iterator();
                while (it.hasNext() && rgStage == null) {
                    Object u = it.next();
                    if (u != null && u.getClass().getName().indexOf("navsd") >= 0) {
                        rgStage = searchFor(u, 4, new Vector(), "setRgStatus");
                    }
                }
                if (rgStage == null) {
                    return -1;
                }
                rgGet = method(rgStage.getClass(), "getRouteGuidanceState", null);
            }
            Object v = rgGet == null ? null : rgGet.invoke(rgStage, new Object[0]);
            return v instanceof Integer ? ((Integer) v).intValue() : -1;
        } catch (Throwable t) {
            rgStage = null;
            return -1;
        }
    }

    static Object staticField(String cls, String name) throws Exception {
        Field f = find(Class.forName(cls), name);
        return f == null ? null : f.get(null);
    }

    static Object field(Object o, String name) throws Exception {
        Field f = find(o.getClass(), name);
        return f == null ? null : f.get(o);
    }

    static Field find(Class c, String name) {
        for (Class k = c; k != null; k = k.getSuperclass()) {
            try {
                Field f = k.getDeclaredField(name);
                f.setAccessible(true);
                return f;
            } catch (Throwable e) {
                /* not in this class */
            }
        }
        return null;
    }

    /** Bounded, cycle-safe object walk (only HMI objects are entered). */
    static final class Walker {
        final Out out;
        int budget, lines;
        final Vector seen = new Vector();

        Walker(Out out, int budget) {
            this.out = out;
            this.budget = budget;
        }

        void say(String s) {
            if (lines < budget) {
                out.line(s);
            } else if (lines == budget) {
                out.line("CLUSTER ... (line budget used up)");
            }
            lines++;
        }

        static boolean enter(Object v) {
            String n = v.getClass().getName();
            return n.startsWith("de.vw.mib.bap") || n.startsWith("de.vw.mib.collections");
        }

        boolean visited(Object o) {
            for (int i = 0; i < seen.size(); i++) {
                if (seen.elementAt(i) == o) {
                    return true;
                }
            }
            seen.addElement(o);
            return false;
        }

        static String plain(Object v) {
            if (v == null) {
                return "null";
            }
            if (v instanceof String) {
                String s = (String) v;
                return S.c("\"", s.length() > 60 ? s.substring(0, 60) : s, "\"");
            }
            if (v instanceof Number || v instanceof Boolean || v instanceof Character) {
                return String.valueOf(v);
            }
            return null;
        }

        void walk(String path, Object o, int depth) {
            if (o == null || lines > budget || visited(o)) {
                return;
            }
            say(S.w(new String[] {"CLUSTER", path, o.getClass().getName()}));
            readers(path, o);
            for (Class k = o.getClass(); k != null && !k.getName().equals("java.lang.Object"); k = k.getSuperclass()) {
                Field[] fs;
                try {
                    fs = k.getDeclaredFields();
                } catch (Throwable e) {
                    continue;
                }
                for (int i = 0; i < fs.length && lines <= budget; i++) {
                    Field f = fs[i];
                    if (Modifier.isStatic(f.getModifiers())) {
                        continue;
                    }
                    Object v;
                    try {
                        f.setAccessible(true);
                        v = f.get(o);
                    } catch (Throwable e) {
                        continue;
                    }
                    String p = S.c(path, ".", f.getName());
                    value(p, v, depth);
                }
            }
        }

        /* the generated BAP stages' datapool readers (getX(), no arguments,
         * int/boolean/String): what the cluster would be sent now - e.g. the
         * NavSD route state (732), distance (741), street (744). They only
         * read the HMI's datapool. */
        void readers(String path, Object o) {
            for (Class k = o.getClass(); k != null && !k.getName().equals("java.lang.Object"); k = k.getSuperclass()) {
                String kn = k.getName();
                if (kn.indexOf(".generated.") < 0 || !kn.endsWith("Stage")) {
                    continue;
                }
                java.lang.reflect.Method[] ms;
                try {
                    ms = k.getDeclaredMethods();
                } catch (Throwable e) {
                    continue;
                }
                for (int i = 0; i < ms.length && lines <= budget; i++) {
                    java.lang.reflect.Method m = ms[i];
                    Class r = m.getReturnType();
                    if (!m.getName().startsWith("get") || m.getParameterTypes().length != 0
                            || Modifier.isStatic(m.getModifiers())
                            || !(r == Integer.TYPE || r == Boolean.TYPE || r.getName().equals("java.lang.String"))) {
                        continue;
                    }
                    String v;
                    try {
                        m.setAccessible(true);
                        v = plain(m.invoke(o, new Object[0]));
                    } catch (Throwable e) {
                        v = S.c("error ", String.valueOf(e));
                    }
                    say(S.w(new String[] {"CLUSTER", S.c(path, ".", S.c(m.getName(), "()")), "=", v}));
                }
            }
        }

        void value(String p, Object v, int depth) {
            String s = plain(v);
            if (s != null) {
                say(S.w(new String[] {"CLUSTER", p, "=", s}));
                return;
            }
            if (v.getClass().isArray()) {
                int len = Array.getLength(v);
                say(S.w(new String[] {"CLUSTER", p, S.c("[", S.i(len), "]"), v.getClass().getName()}));
                for (int i = 0; i < len && i < 64 && depth > 0; i++) {
                    Object e = Array.get(v, i);
                    if (e != null && enter(e)) {
                        walk(S.c(p, "[", S.c(S.i(i), "]")), e, depth - 1);
                    }
                }
                return;
            }
            if (v instanceof Collection) {
                Collection c = (Collection) v;
                say(S.w(new String[] {"CLUSTER", p, S.c("size ", S.i(c.size())), v.getClass().getName()}));
                Iterator it = c.iterator();
                for (int i = 0; it.hasNext() && i < 64 && depth > 0; i++) {
                    Object e = it.next();
                    if (e != null && enter(e)) {
                        walk(S.c(p, "[", S.c(S.i(i), "]")), e, depth - 1);
                    }
                }
                return;
            }
            if (depth > 0 && enter(v)) {
                walk(p, v, depth - 1);
            } else {
                say(S.w(new String[] {"CLUSTER", p, ":", v.getClass().getName()}));
            }
        }
    }
}
