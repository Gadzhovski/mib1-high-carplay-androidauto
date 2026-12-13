package mibcp;

import java.util.Vector;

/**
 * One background thread running queued jobs in order. DSI callbacks into the
 * HMI are asynchronous in the real system, so replies to HMI requests are
 * queued here instead of being made from inside the request call.
 */
public final class Worker implements Runnable {
    private final Vector queue = new Vector();
    private volatile boolean running = true;
    private final Thread thread;

    public Worker(String name) {
        thread = new Thread(this, name);
        thread.setDaemon(true);
        thread.start();
    }

    public void post(Runnable r) {
        synchronized (queue) {
            queue.addElement(r);
            queue.notify();
        }
    }

    public void stop() {
        running = false;
        synchronized (queue) {
            queue.notify();
        }
    }

    public void run() {
        while (running) {
            Runnable r;
            synchronized (queue) {
                while (running && queue.isEmpty()) {
                    try {
                        queue.wait();
                    } catch (InterruptedException e) {
                        return;
                    }
                }
                if (!running) {
                    return;
                }
                r = (Runnable) queue.elementAt(0);
                queue.removeElementAt(0);
            }
            try {
                r.run();
            } catch (Throwable t) {
                Log.error("worker job", t);
            }
        }
    }

    /** For the tests: wait until everything queued so far has run. */
    public void drain() {
        final Object done = new Object();
        final boolean[] flag = new boolean[1];
        post(new Runnable() {
            public void run() {
                synchronized (done) {
                    flag[0] = true;
                    done.notify();
                }
            }
        });
        synchronized (done) {
            long end = System.currentTimeMillis() + 5000;
            while (!flag[0] && System.currentTimeMillis() < end) {
                try {
                    done.wait(100);
                } catch (InterruptedException e) {
                    return;
                }
            }
        }
    }
}
