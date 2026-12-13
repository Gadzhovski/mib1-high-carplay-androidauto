package mibcp;

import java.io.BufferedReader;
import java.io.FileInputStream;
import java.io.InputStreamReader;
import java.io.RandomAccessFile;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.nio.ByteBuffer;
import java.util.Iterator;

/**
 * The main MENU's MirrorLink tile shows our picture and caption (RAM only;
 * docs/HMI_HOOK.md "The tile's text and icon"). Nothing on the unit is
 * written, and every step checks what it finds first; anything unexpected
 * leaves the tile as it is.
 *
 * Caption: the language table's "MirrorLink" text. I18nDatapoolUpdaterImpl
 * .getString(id) returns currentLanguage.literals[id], loading it from the
 * table's string pool (rawI18nTable[1]) only while the slot is empty; we put
 * our text into the pool and into loaded slots that hold "MirrorLink", then
 * let the screens re-read their texts (I18nListener.updateI18n(), as a
 * language change does). A new language is patched again.
 *
 * Picture: CachingImageManager keeps skin pictures in skinImageCache under
 * calculateHashCode(skinId, 0, mifIndex); BufferImage(id, pixels, format,
 * width, height); the GPU atlas finds a picture by its id. We take the
 * tile's mif index from the skin's own mapping.txt (it differs per skin),
 * check its size in images.mif, and put our picture (same size, RGBA = format
 * 7, own id) under that key on the HMI's thread, holding one reference so the
 * cache does not drop it. A new skin is handled the same way.
 *
 * Never the first to touch an HMI class: a class whose static set-up runs
 * before the HMI's services exist fails for good (J9 test, 2026-11-07: the
 * image manager, i.e. no pictures for the whole HMI). Only the service
 * holders (no set-up code) are read until the HMI's own objects are there:
 * the image manager the widgets draw with (widgets ServiceManager.imageManager)
 * and the language updater (skin ServiceManager.i18nGuiUpdater).
 */
final class TileLook {
    static final String IMG_MGR = "de.vw.mib.graphics.image.internal.CachingImageManager";
    static final String IMG_SM = "de.vw.mib.graphics.image.internal.ServiceManager";
    // the language/skin bundle that holds the HMI's text updater: on MIB1 High
    // S1054 the car starts LscTNG (bundles.properties: de.vw.mib.lsctng.internal.Activator),
    // not de.vw.mib.skin (drives 8-13: the skin one stayed null, no text change);
    // both ServiceManagers have no static init, so reading them is harmless
    static final String LSC_SM = "de.vw.mib.lsctng.internal.ServiceManager";
    static final String SKIN_SM = "de.vw.mib.skin.internal.ServiceManager";
    static final String VIEW_SM = "de.vw.mib.view.internal.ServiceManager";
    static final String WIDGETS_SM = "de.vw.mib.widgets.internal.ServiceManager";
    static final String HCB = "de.vw.mib.collections.HashCodeBuilder";
    static final String BUFIMG = "de.vw.mib.graphics.image.BufferImage";
    static final String I18N_LISTENER = "de.vw.mib.datapool.I18nListener";
    static final String ORIG_TEXT = "MirrorLink";
    static final int FORMAT_RGBA = 7;            // BufferImage.FORMAT_R8G8B8A8
    static final long OWN_ID = 0x6D63705449L;    // "mcpTI": our picture's own id (key ^ this)

    interface Out {
        void note(String line);
    }

    private final String text;
    private final String tileName;     // mapping.txt path part, e.g. "/Main_Menu/Mirror_Link_NC/"
    private final byte[] rgba;
    private final int w, h;
    private final Out out;
    private ByteBuffer pixels;

    private Object patchedLang;        // the language object our text is in
    private int lastSkin = -1;
    private int[] mifs;                // the tile's mif indices in lastSkin (day, night: distinct)
    private boolean skinOk;
    private volatile int placed;       // pictures put in place (HMI thread)
    private boolean firstRun;
    private boolean busyNoted;
    private int textHits;

    TileLook(String text, String tileName, byte[] rgba, int w, int h, Out out) {
        this.text = text;
        this.tileName = tileName;
        this.rgba = rgba;
        this.w = w;
        this.h = h;
        this.out = out;
    }

    /** Our picture: width*height RGBA bytes from a file (null if it is not that). */
    static byte[] readPicture(String path, int w, int h) {
        try {
            RandomAccessFile f = new RandomAccessFile(path, "r");
            try {
                if (f.length() != (long) w * h * 4) {
                    return null;
                }
                byte[] b = new byte[w * h * 4];
                f.readFully(b);
                return b;
            } finally {
                f.close();
            }
        } catch (Throwable t) {
            return null;
        }
    }

    // ---- reflection helpers (nothing of the HMI at compile time) ----

    static Field fieldOf(Class c, String name) throws Exception {
        for (Class k = c; k != null; k = k.getSuperclass()) {
            try {
                Field f = k.getDeclaredField(name);
                f.setAccessible(true);
                return f;
            } catch (NoSuchFieldException e) {
                // the superclass
            }
        }
        throw new NoSuchFieldException(name);
    }

    static Object get(Object o, String name) throws Exception {
        return fieldOf(o.getClass(), name).get(o);
    }

    static Object getStatic(String cls, String name) throws Exception {
        return fieldOf(Class.forName(cls), name).get(null);
    }

    static Method methodOf(Class c, String name, Class[] args) throws Exception {
        for (Class k = c; k != null; k = k.getSuperclass()) {
            try {
                Method m = k.getDeclaredMethod(name, args);
                m.setAccessible(true);
                return m;
            } catch (NoSuchMethodException e) {
                // the superclass
            }
        }
        throw new NoSuchMethodException(name);
    }

    static boolean isOrig(Object s) {
        if (!(s instanceof String)) {
            return false;
        }
        String t = (String) s;
        // "MirrorLink", also with a trademark sign or private-use glyph after it
        return t.equals(ORIG_TEXT) || (t.startsWith(ORIG_TEXT) && t.length() <= ORIG_TEXT.length() + 2
                && t.indexOf(' ') < 0);
    }

    // ---- caption ----

    /** Our text in the current language (again after a language change). */
    private boolean noUpdaterSaid;

    void keepText() throws Exception {
        Object upd = getStatic(LSC_SM, "i18nGuiUpdater");
        if (upd == null) {
            upd = getStatic(SKIN_SM, "i18nGuiUpdater");
        }
        if (upd == null) {
            if (!noUpdaterSaid) {
                noUpdaterSaid = true;
                out.note("TILE text: the HMI's text updater is not there yet (LscTNG and skin)");
            }
            return;
        }
        Object lang = get(upd, "currentLanguage");
        if (lang == null || lang == patchedLang) {
            return;
        }
        int n = 0;
        Object[] raw = (Object[]) get(lang, "rawI18nTable");
        if (raw != null && raw.length > 1 && raw[1] instanceof String[]) {
            String[] pool = (String[]) raw[1];
            for (int i = 0; i < pool.length; i++) {
                if (isOrig(pool[i])) {
                    pool[i] = text;
                    n++;
                }
            }
        }
        String[] lit = (String[]) get(lang, "literals");
        for (int i = 0; lit != null && i < lit.length; i++) {
            if (isOrig(lit[i])) {
                lit[i] = text;
                n++;
            }
        }
        String[][] arr = (String[][]) get(lang, "arrays");
        for (int a = 0; arr != null && a < arr.length; a++) {
            for (int j = 0; arr[a] != null && j < arr[a].length; j++) {
                if (isOrig(arr[a][j])) {
                    arr[a][j] = text;
                    n++;
                }
            }
        }
        patchedLang = lang;
        textHits = n;
        Object id = get(lang, "id");
        out.note(S.c(new String[] {"TILE text: \"", text, "\" in ", S.i(n), " place(s) of language ",
                String.valueOf(id)}));
        if (n > 0) {
            final Object views = get(upd, "registeredViews");
            onHmiThread(new Runnable() {
                public void run() {
                    refreshTexts(views);
                }
            });
        }
    }

    /** The screens read their texts again (what a language change does). */
    static void refreshTexts(Object views) {
        try {
            Method upd = Class.forName(I18N_LISTENER).getMethod("updateI18n", new Class[0]);
            Iterator it = (Iterator) views.getClass().getMethod("iterator", new Class[0]).invoke(views, new Object[0]);
            while (it.hasNext()) {
                try {
                    upd.invoke(it.next(), new Object[0]);
                } catch (Throwable t) {
                    // one screen less; the others go on
                }
            }
        } catch (Throwable t) {
            Log.error("tile text refresh", t);
        }
    }

    // ---- picture ----

    /** The tile's mif indices from the skin's mapping.txt ("1135d = 1922 = Icons/.../Mirror_Link_NC/...png"). */
    static int[] tileMifs(String mapping, String name) throws Exception {
        BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(mapping)));
        int[] found = new int[4];
        int n = 0;
        try {
            String l;
            while ((l = r.readLine()) != null) {
                if (l.indexOf(name) < 0) {
                    continue;
                }
                int a = l.indexOf('='), b = a < 0 ? -1 : l.indexOf('=', a + 1);
                if (b < 0) {
                    continue;
                }
                int v = S.toInt(l.substring(a + 1, b).trim(), -1);
                boolean dup = false;
                for (int i = 0; i < n; i++) {
                    dup |= found[i] == v;
                }
                if (v >= 0 && !dup && n < found.length) {
                    found[n++] = v;
                }
            }
        } finally {
            r.close();
        }
        int[] res = new int[n];
        System.arraycopy(found, 0, res, 0, n);
        return res;
    }

    /** Width, height and bytes per pixel of picture #index in images.mif
     * (records: "ESOMIF" + 4 bytes, then [width][height][bpp][zlib length] + data). */
    static int[] mifSize(String mif, int index) throws Exception {
        RandomAccessFile f = new RandomAccessFile(mif, "r");
        try {
            byte[] hd = new byte[16];
            long pos = 10, len = f.length();
            for (int i = 0; i <= index; i++) {
                if (pos + 16 > len) {
                    return null;
                }
                f.seek(pos);
                f.readFully(hd);
                if (i == index) {
                    return new int[] {le(hd, 0), le(hd, 4), le(hd, 8)};
                }
                pos += 16 + (le(hd, 12) & 0xffffffffL);
            }
            return null;
        } finally {
            f.close();
        }
    }

    static int le(byte[] b, int o) {
        return (b[o] & 0xff) | (b[o + 1] & 0xff) << 8 | (b[o + 2] & 0xff) << 16 | (b[o + 3] & 0xff) << 24;
    }

    /** The HMI's image manager once the widgets draw with it (null before;
     * also when it is not the caching one we know). */
    static Object imageManager() throws Exception {
        Object m = getStatic(WIDGETS_SM, "imageManager");
        return m != null && IMG_MGR.equals(m.getClass().getName()) ? m : null;
    }

    /** Our picture in the current skin's image cache (again after a skin change or a flush). */
    void keepPicture() throws Exception {
        if (rgba == null || rgba.length != w * h * 4) {
            return;
        }
        Object conf = getStatic(IMG_SM, "configurationManager");
        final Object mgr = imageManager();
        if (conf == null || mgr == null) {
            return;
        }
        final int skin = ((Integer) methodOf(conf.getClass(), "getCurrentSkinId", new Class[0])
                .invoke(conf, new Object[0])).intValue();
        if (skin != lastSkin) {
            lastSkin = skin;
            skinOk = false;
            String dir = (String) methodOf(conf.getClass(), "getSkinPath", new Class[] {Integer.TYPE})
                    .invoke(conf, new Object[] {new Integer(skin)});
            mifs = tileMifs(S.c(dir, "/mapping.txt"), tileName);
            String why = mifs.length == 0 ? "the tile is not in mapping.txt" : null;
            for (int i = 0; why == null && i < mifs.length; i++) {
                int[] sz = mifSize(S.c(dir, "/images.mif"), mifs[i]);
                if (sz == null || sz[0] != w || sz[1] != h || sz[2] != 4) {
                    why = S.c(new String[] {"picture #", S.i(mifs[i]), " is ",
                            sz == null ? "missing" : S.c(new String[] {S.i(sz[0]), "x", S.i(sz[1]), "x", S.i(sz[2])}),
                            ", ours ", S.i(w), "x", S.i(h), "x4"});
                }
            }
            skinOk = why == null;
            out.note(S.c(new String[] {"TILE picture: skin ", S.i(skin), " ", dir, skinOk
                    ? S.c(" - mif ", join(mifs)) : S.c(" - not changed: ", why)}));
        }
        if (!skinOk) {
            return;
        }
        final Object cache = get(mgr, "skinImageCache");
        final Object hcb0 = get(mgr, "hcb"); /* its class is set up: the manager made one */
        final Method hash = methodOf(mgr.getClass(), "calculateHashCode",
                new Class[] {hcb0.getClass(), Integer.TYPE, Integer.TYPE, Integer.TYPE});
        final Object hcb = hcb0.getClass().newInstance();
        for (int i = 0; i < mifs.length; i++) {
            final long key = ((Long) hash.invoke(null, new Object[] {hcb, new Integer(skin), new Integer(0),
                    new Integer(mifs[i])})).longValue();
            onHmiThread(new Runnable() { /* checked and placed there: the cache is the HMI's */
                public void run() {
                    place(cache, key);
                }
            });
        }
    }

    static String join(int[] v) {
        StringBuffer sb = new StringBuffer();
        for (int i = 0; i < v.length; i++) {
            sb.append(i == 0 ? "" : ",").append(v[i]);
        }
        return sb.toString();
    }

    static Object cacheGet(Object cache, long key) throws Exception {
        return methodOf(cache.getClass(), "get", new Class[] {Long.TYPE}).invoke(cache, new Object[] {new Long(key)});
    }

    /** Only on the HMI's thread, holding the cache. */
    static boolean ours(Object cache, long key) throws Exception {
        Object cur = cacheGet(cache, key);
        return cur != null && ((Long) methodOf(cur.getClass(), "getId", new Class[0]).invoke(cur, new Object[0]))
                .longValue() == (key ^ OWN_ID);
    }

    /** On the HMI's thread: the original entry out, ours in (held once more: never evicted). */
    void place(Object cache, long key) {
        if (!firstRun) {
            firstRun = true;
            try { /* which thread the cache work runs on, and how the HMI guards its cache */
                out.note(S.c(new String[] {"TILE picture: HMI thread \"", Thread.currentThread().getName(),
                        "\", image preloading ", String.valueOf(getStatic(IMG_MGR, "IMAGE_PRELOADING"))}));
            } catch (Throwable t) {
                // only a note
            }
        }
        try {
            synchronized (cache) {
                if (ours(cache, key)) {
                    return;
                }
                Object cur = cacheGet(cache, key);
                if (cur != null) {
                    int fw = ((Integer) methodOf(cur.getClass(), "getWidth", new Class[0]).invoke(cur, new Object[0])).intValue();
                    int fh = ((Integer) methodOf(cur.getClass(), "getHeight", new Class[0]).invoke(cur, new Object[0])).intValue();
                    int ff = ((Integer) methodOf(cur.getClass(), "getFormat", new Class[0]).invoke(cur, new Object[0])).intValue();
                    if (fw != w || fh != h || ff != FORMAT_RGBA) {
                        out.note(S.c(new String[] {"TILE picture: the original is ", S.i(fw), "x", S.i(fh), " format ",
                                S.i(ff), " - not changed"}));
                        skinOk = false;
                        return;
                    }
                    /* out only when nothing else holds it - the cache's own rule
                     * (ImageCache.canEvict: reference count 1); else next round */
                    int refs = ((Integer) methodOf(cur.getClass(), "getReferenceCount", new Class[0])
                            .invoke(cur, new Object[0])).intValue();
                    if (refs != 1) {
                        if (!busyNoted) {
                            busyNoted = true;
                            out.note(S.c("TILE picture: the original is in use (references ", S.i(refs), ") - later"));
                        }
                        return;
                    }
                    methodOf(cache.getClass(), "remove", new Class[] {Long.TYPE}).invoke(cache, new Object[] {new Long(key)});
                }
                if (pixels == null) {
                    pixels = ByteBuffer.allocateDirect(rgba.length);
                    pixels.put(rgba);
                    ((java.nio.Buffer) pixels).rewind();
                }
                Class bi = Class.forName(BUFIMG);
                java.lang.reflect.Constructor mk = bi.getDeclaredConstructor(new Class[] {Long.TYPE,
                        Class.forName("java.nio.ByteBuffer"), Integer.TYPE, Integer.TYPE, Integer.TYPE});
                mk.setAccessible(true);
                Object img = mk.newInstance(new Object[] {new Long(key ^ OWN_ID), pixels.slice(), new Integer(FORMAT_RGBA),
                        new Integer(w), new Integer(h)});
                methodOf(bi, "reference", new Class[0]).invoke(img, new Object[0]);
                methodOf(cache.getClass(), "put", new Class[] {Long.TYPE, Class.forName("de.vw.mib.cache.Cacheable")})
                        .invoke(cache, new Object[] {new Long(key), img});
                placed++;
                out.note(S.c(new String[] {"TILE picture: ours in place (", cur == null ? "before" : "instead of",
                        " the original, key ", Long.toHexString(key), ")"}));
            }
        } catch (Throwable t) {
            Log.error("tile picture", cause(t));
        }
    }

    private int errors;

    /** at most 5 per drive in the log (it runs every few seconds) */
    private void err(String what, Throwable t) {
        if (++errors <= 5) {
            Log.error(errors == 5 ? S.c(what, " (no more of these this drive)") : what, cause(t));
        }
    }

    /** the HMI's own exception behind a reflection call */
    static Throwable cause(Throwable t) {
        if (t instanceof java.lang.reflect.InvocationTargetException) {
            Throwable c = ((java.lang.reflect.InvocationTargetException) t).getTargetException();
            return c != null ? c : t;
        }
        return t;
    }

    // ---- both ----

    /** Runs r on the HMI's own thread (the screens' event queue). */
    static void onHmiThread(Runnable r) throws Exception {
        Object d = getStatic(VIEW_SM, "viewEventDispatcher");
        if (d == null) {
            return;
        }
        methodOf(d.getClass(), "invoke", new Class[] {Class.forName("java.lang.Runnable")}).invoke(d, new Object[] {r});
    }

    /** Called every few seconds by the tile loop: puts both in place and keeps them so. */
    void keep() {
        try {
            keepText();
        } catch (Throwable t) {
            err("tile text", t);
        }
        try {
            keepPicture();
        } catch (Throwable t) {
            err("tile picture", t);
        }
    }

    /** The hook stops: the original caption back and our pictures out of the
     * cache (the HMI loads the original again when it needs it). */
    void undo() {
        try {
            Object lang = patchedLang;
            if (lang != null) {
                Object[] raw = (Object[]) get(lang, "rawI18nTable");
                if (raw != null && raw.length > 1 && raw[1] instanceof String[]) {
                    String[] pool = (String[]) raw[1];
                    for (int i = 0; i < pool.length; i++) {
                        if (text.equals(pool[i])) {
                            pool[i] = ORIG_TEXT;
                        }
                    }
                }
                String[] lit = (String[]) get(lang, "literals");
                for (int i = 0; lit != null && i < lit.length; i++) {
                    if (text.equals(lit[i])) {
                        lit[i] = ORIG_TEXT;
                    }
                }
                patchedLang = null;
            }
            final Object mgr = imageManager();
            if (mgr != null && mifs != null && lastSkin >= 0) {
                final Object cache = get(mgr, "skinImageCache");
                Object hcb0 = get(mgr, "hcb");
                Method hash = methodOf(mgr.getClass(), "calculateHashCode",
                        new Class[] {hcb0.getClass(), Integer.TYPE, Integer.TYPE, Integer.TYPE});
                Object hcb = hcb0.getClass().newInstance();
                for (int i = 0; i < mifs.length; i++) {
                    long key = ((Long) hash.invoke(null, new Object[] {hcb, new Integer(lastSkin), new Integer(0),
                            new Integer(mifs[i])})).longValue();
                    final long k = key;
                    onHmiThread(new Runnable() {
                        public void run() {
                            try {
                                synchronized (cache) {
                                    if (ours(cache, k)) {
                                        methodOf(cache.getClass(), "remove", new Class[] {Long.TYPE})
                                                .invoke(cache, new Object[] {new Long(k)});
                                    }
                                }
                            } catch (Throwable t) {
                                Log.error("tile undo", t);
                            }
                        }
                    });
                }
            }
        } catch (Throwable t) {
            Log.error("tile undo", t);
        }
    }

    int placed() {
        return placed;
    }

    int textHits() {
        return textHits;
    }
}
