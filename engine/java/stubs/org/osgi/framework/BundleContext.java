// compile-only stub; the real class is in the unit's /ifs/lsd.jxe
package org.osgi.framework;

public interface BundleContext {
  String getProperty(String k); Bundle getBundle();
  void addServiceListener(ServiceListener l, String filter); void addServiceListener(ServiceListener l); void removeServiceListener(ServiceListener l);
  ServiceRegistration registerService(String[] c, Object s, java.util.Dictionary p); ServiceRegistration registerService(String c, Object s, java.util.Dictionary p);
  ServiceReference[] getServiceReferences(String c, String filter); ServiceReference getServiceReference(String c);
  Object getService(ServiceReference r); boolean ungetService(ServiceReference r); java.io.File getDataFile(String f); Filter createFilter(String f); }
