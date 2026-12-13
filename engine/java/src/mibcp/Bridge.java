package mibcp;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.util.Vector;

/**
 * Local TCP link to the native CarPlay program (and to hookctl for tests):
 * 127.0.0.1:port, text lines in both directions. Events from the HMI are
 * sent to every connected client; each command line gets one reply line.
 */
public final class Bridge implements Runnable {
    public interface Handler {
        /** Returns the reply line (without newline). */
        String command(String line);

        /** Lines sent to a new client right after HELLO (state it missed), or null. */
        String greeting();
    }

    private final int port;
    private final Handler handler;
    private final Vector clients = new Vector();
    private ServerSocket server;
    private volatile boolean running = true;

    public Bridge(int port, Handler handler) {
        this.port = port;
        this.handler = handler;
    }

    public void start() {
        Thread t = new Thread(this, "mibcp-bridge");
        t.setDaemon(true);
        t.start();
    }

    public int clientCount() {
        return clients.size();
    }

    public void stop() {
        running = false;
        try {
            if (server != null) {
                server.close();
            }
        } catch (IOException e) {
            // closing anyway
        }
    }

    /** Event line to all clients ("EV ..." is added by the caller). */
    public void send(String line) {
        byte[] b = S.c(line, "\n").getBytes();
        Object[] cs;
        synchronized (clients) {
            cs = new Object[clients.size()];
            clients.copyInto(cs);
        }
        for (int i = 0; i < cs.length; i++) {
            Socket s = (Socket) cs[i];
            try {
                OutputStream o = s.getOutputStream();
                synchronized (s) {
                    o.write(b);
                    o.flush();
                }
            } catch (IOException e) {
                drop(s);
            }
        }
    }

    private void drop(Socket s) {
        synchronized (clients) {
            clients.removeElement(s);
        }
        try {
            s.close();
        } catch (IOException e) {
            // already gone
        }
    }

    /** Loopback only; the network stack may come up after the HMI, so retry. */
    private ServerSocket listen() {
        for (int attempt = 0; running && attempt < 30; attempt++) {
            try {
                return new ServerSocket(port, 4, InetAddress.getByName("127.0.0.1"));
            } catch (IOException e) {
                if (attempt == 0 || attempt == 29) {
                    Log.error(S.c("bridge listen attempt ", S.i(attempt + 1)), e);
                }
            }
            Hook.sleep(10000);
        }
        return null;
    }

    public void run() {
        server = listen();
        if (server == null) {
            return;
        }
        Log.line(S.c("bridge listening on 127.0.0.1:", S.i(port)));
        while (running) {
            final Socket s;
            try {
                s = server.accept();
            } catch (IOException e) {
                if (running) {
                    Log.error("bridge accept", e);
                }
                return;
            }
            try {
                /* events are small lines (a drag: one every ~40 ms): without this
                 * Nagle holds each behind the previous one's (delayed) ACK */
                s.setTcpNoDelay(true);
            } catch (IOException e) {
                Log.error("bridge nodelay", e);
            }
            synchronized (clients) {
                clients.addElement(s);
            }
            Log.line("bridge client connected");
            Thread t = new Thread(new Runnable() {
                public void run() {
                    serve(s);
                }
            }, "mibcp-client");
            t.setDaemon(true);
            t.start();
        }
    }

    private void serve(Socket s) {
        try {
            InputStream in = s.getInputStream();
            OutputStream out = s.getOutputStream();
            synchronized (s) {
                out.write("HELLO mibcp 1\n".getBytes());
                String g = handler.greeting();
                if (g != null) {
                    out.write(g.getBytes());
                }
                out.flush();
            }
            StringBuffer line = new StringBuffer();
            int c;
            while ((c = in.read()) >= 0) {
                if (c == '\r') {
                    continue;
                }
                if (c != '\n') {
                    if (line.length() < 4096) {
                        line.append((char) c);
                    }
                    continue;
                }
                String cmd = line.toString().trim();
                line.setLength(0);
                if (cmd.length() == 0) {
                    continue;
                }
                String reply;
                try {
                    reply = handler.command(cmd);
                } catch (Throwable t) {
                    reply = S.c("ERR ", String.valueOf(t));
                }
                synchronized (s) {
                    out.write(S.c(reply, "\n").getBytes());
                    out.flush();
                }
                if (cmd.equals("QUIT")) {
                    break;
                }
            }
        } catch (IOException e) {
            // client went away
        }
        drop(s);
        Keys.clientGone(Thread.currentThread());
        try {
            handler.command("CLIENT_GONE");
        } catch (Throwable t) {
            Log.error("client gone", t);
        }
        Log.line("bridge client disconnected");
    }
}
