package mibcp;

import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;

/**
 * Line log: "<ms since start> <text>", flushed per line so nothing is lost
 * when the unit is switched off. Goes to the SD card when it is there.
 */
public final class Log {
    private static OutputStream out;
    private static long t0 = System.currentTimeMillis();
    private static final Object LOCK = new Object();

    private Log() {}

    public static void open(String path) {
        synchronized (LOCK) {
            try {
                out = new FileOutputStream(path, true);
            } catch (IOException e) {
                out = null;
            }
        }
        line(S.c("=== mibcp log opened ", path));
    }

    /** For the PC tests: log to stdout. */
    public static void toStdout() {
        synchronized (LOCK) {
            out = System.out;
        }
    }

    public static void line(String text) {
        String s = S.c(new String[] {S.i((int) (System.currentTimeMillis() - t0)), " ", text, "\n"});
        synchronized (LOCK) {
            if (out == null) {
                return;
            }
            try {
                out.write(s.getBytes());
                out.flush();
            } catch (IOException e) {
                // card removed: keep running without a log
            }
        }
    }

    public static void error(String what, Throwable t) {
        line(S.c(new String[] {"ERROR ", what, ": ", String.valueOf(t)}));
    }
}
