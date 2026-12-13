// compile-only stub; the real class is in the unit's /ifs/lsd.jxe (S1054 signatures, j9api_s1054.txt)
package org.dsi.ifc.powermanagement;

public interface DSIPowerManagementListener extends org.dsi.ifc.base.DSIListener {
  void updatePowerManagementState(int state, int a, int v); void updatePowerManagementStateRight(int state, int a, int v);
  void updateBEMState(int s, int v); void updateTelMaxPopup(boolean z, int v); void updateClampSignal(ClampSignal c, int v);
  void updateRVCActive(boolean z, int v); void updateChildLockState(int s, int v); void updateLastOn(int s, int v);
  void updateSplashScreenAnimation(int s, int v); }
