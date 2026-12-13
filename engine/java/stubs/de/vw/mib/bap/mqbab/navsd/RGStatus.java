package de.vw.mib.bap.mqbab.navsd;

/** PC test stand-in for the NavSD RGStatus stage (reads datapool 732). */
public class RGStatus {
    public int state;

    public int getRouteGuidanceState() {
        return state;
    }

    public Object dequeueBAPEntity() {
        return null;
    }

    public void setRgStatus(Object s) {
    }
}
