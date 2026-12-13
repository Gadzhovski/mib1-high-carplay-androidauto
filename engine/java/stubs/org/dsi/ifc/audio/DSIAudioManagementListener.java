// compile-only stub; the real class is in the unit's /ifs/lsd.jxe
package org.dsi.ifc.audio;

public interface DSIAudioManagementListener extends org.dsi.ifc.base.DSIListener {
  void errorConnection(int a, int b, int c); void fadedIn(int a, int b); void pauseConnection(int a, int b); void updateActiveConnection(int a, int b, int c);
  void updateActiveEntertainmentConnection(int a, int b, int c); void startConnection(int a, int b); void stopConnection(int a, int b);
  void updateAMAvailable(int a, int b, int c); void responseVolumelock(int a, int b, boolean z); }
