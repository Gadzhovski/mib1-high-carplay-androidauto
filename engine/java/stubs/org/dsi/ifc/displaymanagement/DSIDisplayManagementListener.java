// compile-only stub; the real class is in the unit's /ifs/lsd.jxe
package org.dsi.ifc.displaymanagement;

public interface DSIDisplayManagementListener extends org.dsi.ifc.base.DSIListener {
  void getExtents(int a, int b, int c); void activeContext(int a, int b, int c); void fadeStarted(int a, int b); void fadeComplete(int a, int b);
  void getDisplayPower(int a, int b); void getDisplayBrightness(int a, int b); void getBrightness(int a, int b); void getContrast(int a, int b);
  void getColor(int a, int b); void getTint(int a, int b); void lockDisplayResult(int a); void unlockDisplayResult(int a);
  void setCroppingResult(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j, int k); }
