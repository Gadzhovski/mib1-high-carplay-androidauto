// compile-only stub; the real class is in the unit's /ifs/lsd.jxe
package org.dsi.ifc.audio;

public interface DSIAudioManagement extends org.dsi.ifc.base.DSIBase {
  void fadeToConnection(int a, int b); void releaseConnection(int a, int b); void getActiveConnection(int a); void getActiveEntertainmentConnection(int a);
  void requestConnection(int a, int b, int c); void setVolumelock(int a, int b, boolean z); void getVolumelock(int a, int b); }
