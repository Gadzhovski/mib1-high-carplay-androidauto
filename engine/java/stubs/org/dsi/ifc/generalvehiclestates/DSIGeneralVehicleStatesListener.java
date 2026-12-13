// compile-only stub; the real class is in the unit's /ifs/lsd.jxe
package org.dsi.ifc.generalvehiclestates;

public interface DSIGeneralVehicleStatesListener extends org.dsi.ifc.base.DSIListener {
  void updateIllumination(IlluminationData d, int v); void updateAirbagData(AirbagData d, int v); void updateESPData(ESPData d, int v);
  void updateTankInfo(TankInfo d, int v); void updateDimmedHeadlight(boolean z, int v); void updateAcousticParkingSystem(boolean z, int v);
  void updateCarVelocityThreshold(boolean z, int v); void updateTVVelocityThreshold(boolean z, int v); void updateHDDVelocityThreshold(boolean z, int v);
  void updateBrowserSlideShowVelocityThreshold(boolean z, int v); void updateBrowserBordBookVelocityThreshold(boolean z, int v);
  void updateBrowserTravelAgentVelocityThreshold(boolean z, int v); void updateBrowserWebVelocityThreshold(boolean z, int v);
  void updateBWSVelocityThreshold(boolean z, int v); void updateRadiotextVelocityThreshold(boolean z, int v); void updateDisplayDayNightDesign(boolean z, int v);
  void updateBTBondingVelocityThreshold(boolean z, int v); void updateMessagingVelocityThreshold(boolean z, int v);
  void updateDestinationInputVelocityThreshold(boolean z, int v); }
