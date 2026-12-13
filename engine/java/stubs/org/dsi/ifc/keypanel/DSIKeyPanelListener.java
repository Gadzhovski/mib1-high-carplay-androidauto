// compile-only stub; the real class is in the unit's /ifs/lsd.jxe
package org.dsi.ifc.keypanel;

public interface DSIKeyPanelListener extends org.dsi.ifc.base.DSIListener {
  void updateKey(int a, int b, int c, int d); void updateEncoder(int a, int b, int c, int d); void updateDisplayTurnMechStatus(int a, int b);
  void updateRecognizerLanguage(int a, String s, int b); void updateRecognizerMode(int a, int b, int c); void updateCharacterEvent(int a, String s, int b);
  void updateGesture(int a, int b, int c, int d, int e, int f, int g, int h); void genericSettingResponse(int a, int b, int c);
  void updateProximity(int a, int b, int c); void lastKey(int a, int b, int c); }
