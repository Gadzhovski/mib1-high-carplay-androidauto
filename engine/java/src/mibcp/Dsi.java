package mibcp;

import java.util.Hashtable;

import org.osgi.framework.BundleContext;
import org.osgi.framework.ServiceReference;
import org.osgi.framework.ServiceRegistration;

/**
 * DSI over OSGi, as the HMI does it (de.esolutions.fw.dsi, JDSI):
 *  - a DSI service is an OSGi service named after its interface
 *    (org.dsi.ifc.keypanel.DSIKeyPanel) with properties DEVICE_NAME (same
 *    name) and DEVICE_INSTANCE (Integer);
 *  - a client registers its listener as an OSGi service of class
 *    org.dsi.ifc.base.DSIListener with DEVICE_NAME = listener interface name
 *    and DEVICE_INSTANCE, and calls setNotification(attrs, listener).
 */
public final class Dsi {
    public static final String LISTENER = "org.dsi.ifc.base.DSIListener";
    public static final String DEVICE_NAME = "DEVICE_NAME";
    public static final String DEVICE_INSTANCE = "DEVICE_INSTANCE";

    private Dsi() {}

    public static Hashtable props(String name, int instance) {
        Hashtable p = new Hashtable();
        p.put(DEVICE_NAME, name);
        p.put(DEVICE_INSTANCE, new Integer(instance));
        return p;
    }

    /** All providers of a DSI interface (any instance). */
    public static ServiceReference[] providers(BundleContext ctx, String iface) {
        try {
            return ctx.getServiceReferences(iface, null);
        } catch (Throwable t) {
            Log.error(S.c("getServiceReferences ", iface), t);
            return null;
        }
    }

    /** The object of a DSI provider (instance 0 preferred), or null. */
    public static Object service(BundleContext ctx, String iface) {
        ServiceReference[] refs = ctx == null ? null : providers(ctx, iface);
        if (refs == null || refs.length == 0) {
            return null;
        }
        ServiceReference best = refs[0];
        for (int i = 0; i < refs.length; i++) {
            if (instanceOf(refs[i]) == 0) {
                best = refs[i];
            }
        }
        return ctx.getService(best);
    }

    public static int instanceOf(ServiceReference r) {
        Object o = r.getProperty(DEVICE_INSTANCE);
        if (o instanceof Integer) {
            return ((Integer) o).intValue();
        }
        if (o instanceof String) {
            return S.toInt((String) o, 0);
        }
        return 0;
    }

    public static ServiceRegistration registerListener(BundleContext ctx, String listenerIface, int instance, Object listener) {
        return ctx.registerService(LISTENER, listener, props(listenerIface, instance));
    }

    public static ServiceRegistration registerProvider(BundleContext ctx, String iface, int instance, Object provider) {
        return ctx.registerService(iface, provider, props(iface, instance));
    }

    /** Listeners the HMI registered for one DSI listener interface. */
    public static Object[] listeners(BundleContext ctx, String listenerIface, int instance) {
        ServiceReference[] refs;
        try {
            refs = ctx.getServiceReferences(LISTENER, S.c("(DEVICE_NAME=", listenerIface, ")"));
        } catch (Throwable t) {
            Log.error("listener lookup", t);
            return new Object[0];
        }
        if (refs == null) {
            return new Object[0];
        }
        java.util.Vector v = new java.util.Vector();
        for (int i = 0; i < refs.length; i++) {
            if (instanceOf(refs[i]) != instance) {
                continue;
            }
            Object o = ctx.getService(refs[i]);
            if (o != null && !v.contains(o)) {
                v.addElement(o);
            }
        }
        Object[] out = new Object[v.size()];
        v.copyInto(out);
        return out;
    }
}
