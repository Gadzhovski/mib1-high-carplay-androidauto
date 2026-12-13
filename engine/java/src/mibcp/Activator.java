package mibcp;

import java.io.File;

import org.osgi.framework.BundleActivator;
import org.osgi.framework.BundleContext;

/**
 * Entry point as an HMI bundle (bundles.properties, id 97, late load):
 *   Bundle.Name.97 = mibcp
 *   Bundle.Activator.97 = mibcp.Activator
 * with the jar on the HMI's boot class path (lsd.sh, see make_hook_files.py).
 *
 * The hook starts at once (an optional DSIMirrorLink provider, mirrorlink=1, has
 * to exist before the HMI's MirrorLinkTarget starts: the ASL's DSI proxy drops
 * calls to services that are not registered yet). Safety does not depend on the SD
 * card: lsd.sh loads this bundle for one start only (mibcp/armed). The card's
 * hook.properties (mibcp.config) can still switch the hook off with enabled=0;
 * it is read once the card is mounted (~13 s after power-on, waited for up to
 * mibcp.wait seconds, default 120).
 */
public final class Activator implements BundleActivator {
    private volatile Hook hook;
    private volatile boolean stopped;

    public void start(final BundleContext c) {
        newStart(); /* confirmed once again */
        if (new File(System.getProperty("mibcp.ridefile", "/tmp/mibcp_ride")).exists()) {
            startRide(c);
            return;
        }
        try {
            Hook h = new Hook(c);
            hook = h;
            h.start();
        } catch (Throwable t) {
            Log.error("mibcp start", t);
            return;
        }
        final String cfg = System.getProperty("mibcp.config", "/fs/sda0/mibcarplay/hook/hook.properties");
        final int wait = S.toInt(System.getProperty("mibcp.wait"), 120);
        Thread t = new Thread(new Runnable() {
            public void run() {
                try {
                    long end = System.currentTimeMillis() + 1000L * wait;
                    while (!stopped && !new File(cfg).exists()) {
                        if (System.currentTimeMillis() >= end) {
                            Log.line("no SD card config: running with defaults");
                            return;
                        }
                        Hook.sleep(1000);
                    }
                    Hook h = hook;
                    if (stopped || h == null) {
                        return;
                    }
                    h.loadConfig(cfg);
                    Log.line(S.c("SD card config read: ", cfg));
                    if ("0".equals(h.get("enabled"))) {
                        Log.line("enabled=0 on the SD card: stopping the hook");
                        h.stop();
                    }
                } catch (Throwable t) {
                    Log.error("mibcp config", t);
                }
            }
        }, "mibcp-config");
        t.setDaemon(true);
        t.start();
    }

    /** Ride mode (lsd.sh wrote /tmp/mibcp_ride): nothing happens in the HMI
     * until the SD card's ride switch is seen (then the card's settings are
     * read FIRST and the hook starts); without it the hook stays idle. 30 s
     * after this start /tmp/mibcp_hmi_up tells ride_ok.sh the HMI is up. */
    private void startRide(final BundleContext c) {
        final String cfg = System.getProperty("mibcp.config", "/fs/sda0/mibcarplay/hook/hook.properties");
        final String sw = System.getProperty("mibcp.rideswitch", "/fs/sda0/mibcarplay/ride/on");
        final int wait = S.toInt(System.getProperty("mibcp.wait"), 120);
        final int upAfter = S.toInt(System.getProperty("mibcp.upafter"), 30); // 90 until 2026-11-07: short drives (drives 6/7) stayed unconfirmed
        Thread t = new Thread(new Runnable() {
            public void run() {
                try {
                    long end = System.currentTimeMillis() + 1000L * wait;
                    while (!stopped && !(new File(sw).exists() && new File(cfg).exists())) {
                        if (System.currentTimeMillis() >= end) {
                            Log.line("ride: no SD card with the ride switch - the hook stays idle");
                            return;
                        }
                        Hook.sleep(1000);
                    }
                    if (stopped) {
                        return;
                    }
                    Hook h = new Hook(c);
                    h.loadConfig(cfg);
                    h.set("log", "/tmp/mibcp.log"); /* the card is read-only now; supervisor.sh copies it */
                    if ("0".equals(h.get("enabled"))) {
                        Log.line("ride: enabled=0 on the SD card - the hook stays idle");
                        return;
                    }
                    hook = h;
                    h.start();
                    Log.line(S.c("ride: hook started with the SD card's settings ", cfg));
                } catch (Throwable t) {
                    Log.error("mibcp ride start", t);
                }
            }
        }, "mibcp-ride");
        t.setDaemon(true);
        t.start();
        Thread up = new Thread(new Runnable() {
            public void run() {
                Hook.sleep(1000L * upAfter);
                if (stopped) {
                    return;
                }
                markUp("up");
            }
        }, "mibcp-up");
        up.setDaemon(true);
        up.start();
    }

    private static boolean marked;

    private static synchronized void newStart() {
        marked = false;
    }

    /** /tmp/mibcp_hmi_up for ride_ok.sh: this start was good (why: "up" = the
     * HMI ran upAfter s; "switch-off" = the car put the unit to standby/off
     * before that - a short power-on, not a failure). Once per start. */
    static synchronized void markUp(String why) {
        if (marked) {
            return;
        }
        marked = true;
        try {
            java.io.FileOutputStream o = new java.io.FileOutputStream(
                System.getProperty("mibcp.upfile", "/tmp/mibcp_hmi_up"));
            o.write(S.c(why, "\n").getBytes());
            o.close();
            Log.line(S.c("ride: start confirmed (", why, ")"));
        } catch (Throwable t) {
            Log.error("hmi_up", t);
        }
    }

    public void stop(BundleContext c) {
        stopped = true;
        if (hook != null) {
            hook.stop();
        }
    }
}
