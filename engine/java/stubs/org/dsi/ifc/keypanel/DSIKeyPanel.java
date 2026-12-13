// compile-only stub; the real class is in the unit's /ifs/lsd.jxe
package org.dsi.ifc.keypanel;

public interface DSIKeyPanel extends org.dsi.ifc.base.DSIBase {
  void setIllumination(int a, int b, int c); void setTMDisplayState(boolean z); void setRecognizerLanguage(int a, String s); void setRecognizerMode(int a, int b);
  void setGenericSetting(int a, int b, int c); void resetDevice(int a); void requestGenericSetting(int a, int b); void requestLastKey(int a); }
