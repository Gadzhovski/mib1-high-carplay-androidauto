// compile-only stub; the real class is in the unit's /ifs/lsd.jxe
package org.dsi.ifc.mirrorlink;

public interface DSIMirrorLink extends org.dsi.ifc.base.DSIBase {
  void requestClientCapabilities(ClientCapabilities c); void requestAccessMode(int a); void requestDayNightMode(int a); void requestUsableViewport(int a, int b, int c, int d);
  void requestContextVisible(boolean z); void requestConnectDevice(int a); void requestDisconnectDevice(int a); void requestRotateScreen(int a); void requestChangeOrientation(int a);
  void requestSoftKeyEvent(int a, int b); void requestLaunchApp(int a); void requestTerminateApp(int a); void requestStartSpeller(String s); void requestAddSpellerChars(String s);
  void requestRemoveSpellerChar(); void requestClearSpeller(); void requestSendString(String s); void requestAudioOption(int a); void requestAudioConnectionAudible(int a, boolean z);
  void requestSendTouchEvents(Event[] e); void requestKeyboardMode(int a); void requestAvailableApplicationsWindow(int a, int b); void requestDisplayKeyboard();
  void requestDismissHMIKeyboard(); void requestFactorySettings(); void requestPhoneView(); }
