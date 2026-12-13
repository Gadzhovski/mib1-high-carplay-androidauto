// compile-only stub; the real class is in the unit's /ifs/lsd.jxe
package org.dsi.ifc.powermanagement;

public class ClampSignal {
  public boolean clampS, clamp15, clampX, clamp50;
  public ClampSignal() {}
  public ClampSignal(boolean s, boolean k15, boolean x, boolean k50) { clampS = s; clamp15 = k15; clampX = x; clamp50 = k50; }
  public boolean isClampS() { return clampS; } public boolean isClamp15() { return clamp15; }
  public boolean isClampX() { return clampX; } public boolean isClamp50() { return clamp50; }
}
