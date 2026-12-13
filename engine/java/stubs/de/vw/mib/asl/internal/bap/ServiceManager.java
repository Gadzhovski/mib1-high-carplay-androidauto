package de.vw.mib.asl.internal.bap;

/** PC test stand-in (the HMI's real class is in lsd.jxe; Cluster.java uses reflection only). */
public class ServiceManager {
    public static ServiceManager serviceManager;
    public Object bapDispatcher;
}
