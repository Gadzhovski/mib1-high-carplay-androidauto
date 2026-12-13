package mibcp;

import java.net.URL;
import java.util.Properties;

import de.audi.tghu.dsitrace.IExtensionPointRegistry;
import de.audi.tghu.dsitrace.extension.ILauncherMain;

/**
 * Entry point when started by the DSI tracer's LauncherExtension (bundle 95,
 * /eso/hmi/lsd/DSITracer.jar), configured in traceConfig.properties:
 *
 *   extension.mibcp=de.audi.tghu.dsitrace.extension.LauncherExtension
 *   extension.mibcp.launcherClass=mibcp.Launcher
 *   extension.mibcp.libDir=/fs/sda0/mibcarplay/hook/mibcp.jar
 *
 * The tracer registers the HMI's BundleContext as an extension point.
 * Nothing here may throw or block: it runs inside the HMI's startup.
 */
public final class Launcher implements ILauncherMain {
    static Hook hook;

    public void start(IExtensionPointRegistry reg, Properties props, ClassLoader cl, URL[] urls) {
        try {
            Object ctx = reg.getExtensionPoint(Class.forName("org.osgi.framework.BundleContext"));
            if (!(ctx instanceof org.osgi.framework.BundleContext)) {
                return;
            }
            hook = new Hook((org.osgi.framework.BundleContext) ctx);
            hook.loadConfig(configPath(props, urls));
            hook.start();
        } catch (Throwable t) {
            Log.error("mibcp launcher", t);
        }
    }

    /** hookConfig property, else hook.properties next to the jar. */
    static String configPath(Properties props, URL[] urls) {
        String p = props == null ? null : props.getProperty("hookConfig");
        if (p != null) {
            return p;
        }
        if (urls != null && urls.length > 0 && urls[0] != null) {
            String f = urls[0].getFile();
            int slash = f.lastIndexOf('/');
            if (slash >= 0) {
                return S.c(f.substring(0, slash + 1), "hook.properties");
            }
        }
        return null;
    }
}
