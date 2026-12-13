package mibcp;

import org.osgi.framework.BundleContext;
import org.osgi.framework.ServiceEvent;
import org.osgi.framework.ServiceListener;
import org.osgi.framework.ServiceReference;

/**
 * Logs every OSGi service event of the MirrorLink DSI interfaces: our own
 * provider, the HMI's listeners for it (DSISkeletonTarget registers one per
 * service it accepts) and any other provider. Shows from the log whether and
 * when the HMI picked our service up.
 */
public final class Watch implements ServiceListener {
    static final String FILTER = "(|(objectClass=org.dsi.ifc.mirrorlink.*)(DEVICE_NAME=org.dsi.ifc.mirrorlink.*))";

    private final Spies.Sink sink;

    private Watch(Spies.Sink sink) {
        this.sink = sink;
    }

    /** Starts watching and reports what is already registered. */
    public static void start(BundleContext ctx, Spies.Sink sink) {
        Watch w = new Watch(sink);
        try {
            ctx.addServiceListener(w, FILTER);
            ServiceReference[] refs = ctx.getServiceReferences(null, FILTER);
            for (int i = 0; refs != null && i < refs.length; i++) {
                w.report("PRESENT", refs[i]);
            }
        } catch (Throwable t) {
            Log.error("osgi watch", t);
        }
    }

    public void serviceChanged(ServiceEvent e) {
        String type;
        switch (e.getType()) {
        case ServiceEvent.REGISTERED: type = "REGISTERED"; break;
        case ServiceEvent.UNREGISTERING: type = "UNREGISTERING"; break;
        default: type = "MODIFIED"; break;
        }
        report(type, e.getServiceReference());
    }

    private void report(String type, ServiceReference r) {
        Object oc = r.getProperty("objectClass");
        String classes = "?";
        if (oc instanceof String[]) {
            String[] a = (String[]) oc;
            classes = a.length > 0 ? a[0] : "";
            for (int i = 1; i < a.length; i++) {
                classes = S.c(new String[] {classes, ",", a[i]});
            }
        }
        sink.event(S.w(new String[] {"OSGI", type, classes, S.q(String.valueOf(r.getProperty(Dsi.DEVICE_NAME))),
            String.valueOf(r.getProperty(Dsi.DEVICE_INSTANCE))}));
    }
}
