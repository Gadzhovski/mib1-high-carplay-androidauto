// compile-only stub; the real class is in the unit's /ifs/lsd.jxe
package org.osgi.framework;

public class ServiceEvent extends java.util.EventObject {
  public static final int REGISTERED = 1; public static final int MODIFIED = 2; public static final int UNREGISTERING = 4;
  private final ServiceReference reference; private final int type;
  public ServiceEvent(int type, ServiceReference r) { super(r); this.type = type; this.reference = r; }
  public ServiceReference getServiceReference() { return reference; }
  public int getType() { return type; } }
