// compile-only stub; the real class is in the unit's /ifs/lsd.jxe
package org.dsi.ifc.mirrorlink;

public interface DSIMirrorLinkListener extends org.dsi.ifc.base.DSIListener {
  void responseClientCapabilities(int a); void responseAccessMode(int a, int b); void responseDayNightMode(int a, int b); void responseUsableViewPort(int a, int b, int c, int d, int e);
  void responseContextVisible(boolean z, int a); void responseConnectDevice(int a, int b); void responseDisconnectDevice(int a, int b); void responseRotateScreen(int a, int b);
  void responseSoftKeyEvent(int a, int b, int c); void responseLaunchApp(int a, int b); void responseTerminateApp(int a, int b); void responseSpellerResult(String s, String t, boolean z, int a);
  void responseSendString(int a); void responseAudioOption(int a, int b); void responseAudioConnectionAudible(int a, boolean z, int b); void responseSendTouchEvents(int a);
  void updateDiscoveredDevices(Device[] d, int a); void updateDeviceConnectionStatus(int a, int b, int c); void updateDeviceSoftKeys(int[] k, int a); void updateApplicationStatus(int a, int b, int c, int d);
  void updateScreenOrientation(int a, int b); void updateShowKeyboard(int a, String s, int b); void updateScreenOrientationAvailable(boolean z, int a); void updateScreenRotationAvailable(boolean z, int a);
  void updateAudioConnectionRequested(int a, boolean z, int b); void responseKeyboardMode(int a, int b); void updateAvailableApplicationsList(int a, int b);
  void responseAvailableApplicationsWindow(int a, Application[] apps, int b); void updateSingleApplicationMode(boolean z, int a); void responseDisplayKeyboard(int a, int b);
  void responseDismissHMIKeyboard(int a); void responseFactorySettings(int a); void updatePhoneViewAvailable(boolean z, int a); void responsePhoneView(int a); void updateUncertifiedContent(boolean z, int a); }
