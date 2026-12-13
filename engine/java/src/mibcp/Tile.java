package mibcp;

import java.lang.reflect.Field;

import de.vw.mib.event.HMIEvent;
import de.vw.mib.event.dispatcher.DatapoolEventDispatcher;
import de.vw.mib.event.dispatcher.ViewEventDispatcher;

/**
 * The MirrorLink tile of the main MENU as the CarPlay entry (S1054, decompiled:
 * docs/HMI_HOOK.md "The MirrorLink tile"):
 *  - the tile is enabled while model datapool boolean 23875 is true; nothing
 *    stores it (Testmode -> HMI debug toggles it, every start resets it), so we
 *    set it through the datapool's event queue (processed on the HMI thread);
 *  - pressing it sends HMI event 3435, whose state-machine action is empty on
 *    S1054: we see it on its way, in a wrapper around the screens' event
 *    dispatcher (de.vw.mib.view.internal.ServiceManager.viewEventDispatcher)
 *    that hands every event on unchanged and first, untouched.
 * Nothing is written to the unit; stop() puts the original dispatcher back.
 */
final class Tile implements ViewEventDispatcher {
    /* The tile's datapool switch and its "pressed" event: generated numbers that
     * differ between firmware versions (S1054: 23875 / 3435; K1540: the switch
     * is 24261 - tools/fw/fwcheck.py). Read by name from the car's own constant
     * classes (no static set-up code in them: safe to read at any time); the
     * S1054 numbers only if a name is not there. */
    static final String DP_IDS = "generated.de.vw.mib.datapool.nontarget.ModelDataPoolIds";
    static final String EV_IDS = "generated.de.vw.mib.event.nontarget.EventMap";
    static String ids = ""; /* (before the two below: static set-up runs in this order) */
    static final int DP_TILE_ENABLED = constant(DP_IDS, "TESTMODE_MIRRORLINK", 23875);
    static final int EV_TILE_PRESSED = constant(EV_IDS, "EID_MENU_DESKTOP_FLOWLIST_LIST_ITEM_MIRROR_LINK_BUTTON_RELEASED", 3435);

    static int constant(String cls, String name, int dflt) {
        int v = dflt;
        String how = "default";
        try {
            java.lang.reflect.Field f = Class.forName(cls).getDeclaredField(name);
            f.setAccessible(true);
            v = f.getInt(null);
            how = "car";
        } catch (Throwable t) {
            // an unknown firmware: the S1054 number
        }
        ids = S.c(new String[] {ids, ids.length() > 0 ? ", " : "", name, "=", S.i(v), " (", how, ")"});
        return v;
    }
    static final String VIEW_SM = "de.vw.mib.view.internal.ServiceManager";
    static final String DATAPOOL_SM = "de.vw.mib.datapool.internal.ServiceManager";

    private final ViewEventDispatcher orig;
    private final Spies.Sink sink;
    private final Worker worker;
    private volatile int presses;

    private Tile(ViewEventDispatcher orig, Spies.Sink sink, Worker worker) {
        this.orig = orig;
        this.sink = sink;
        this.worker = worker;
    }

    // ---- ViewEventDispatcher: everything goes on as before ----

    public void submitEvent(HMIEvent e) {
        try {
            if (e != null && e.getId() == EV_TILE_PRESSED) {
                pressed();
            }
        } catch (Throwable t) {
            // never in the HMI's way
        }
        orig.submitEvent(e);
    }

    public void createAndSubmitHMIEvent(int id) {
        if (id == EV_TILE_PRESSED) {
            pressed();
        }
        orig.createAndSubmitHMIEvent(id);
    }

    public void invoke(Runnable r) {
        orig.invoke(r);
    }

    /** On the HMI's thread: only a note for our worker. */
    private void pressed() {
        final int n = ++presses;
        worker.post(new Runnable() {
            public void run() {
                sink.event(S.c("ML_TILE ", S.i(n)));
            }
        });
    }

    int presses() {
        return presses;
    }

    // ---- install / remove ----

    static Field field(String cls, String name) throws Exception {
        Class c = Class.forName(cls);
        try {
            return c.getField(name);
        } catch (NoSuchFieldException e) {
            Field f = c.getDeclaredField(name);
            f.setAccessible(true);
            return f;
        }
    }

    /** The wrapper in place: null until the HMI's screens have their dispatcher. */
    static Tile install(Spies.Sink sink, Worker worker) throws Exception {
        Field f = field(VIEW_SM, "viewEventDispatcher");
        Object cur = f.get(null);
        if (cur == null) {
            return null;
        }
        if (cur instanceof Tile) {
            return (Tile) cur;
        }
        Tile t = new Tile((ViewEventDispatcher) cur, sink, worker);
        f.set(null, t);
        return f.get(null) == t ? t : null;
    }

    /** Back to the HMI's own dispatcher (if it is still ours). */
    void remove() {
        try {
            Field f = field(VIEW_SM, "viewEventDispatcher");
            if (f.get(null) == this) {
                f.set(null, orig);
            }
        } catch (Throwable t) {
            Log.error("tile remove", t);
        }
    }

    /** Is the wrapper still the screens' dispatcher? */
    boolean installed() {
        try {
            return field(VIEW_SM, "viewEventDispatcher").get(null) == this;
        } catch (Throwable t) {
            return false;
        }
    }

    /** The tile enabled (RAM only, as the Testmode switch does); false if the datapool is not up. */
    static boolean show() throws Exception {
        Object d = field(DATAPOOL_SM, "eventDispatcher").get(null);
        if (d == null) {
            return false;
        }
        ((DatapoolEventDispatcher) d).createAndSubmitDatapoolUpdateEvent(DP_TILE_ENABLED, true);
        return true;
    }
}
