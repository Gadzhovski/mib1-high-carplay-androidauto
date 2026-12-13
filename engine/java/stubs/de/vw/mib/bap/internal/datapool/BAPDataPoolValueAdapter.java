package de.vw.mib.bap.internal.datapool;

/** PC test stand-in: the HMI keeps, per BAP function, the value the cluster got last. */
public class BAPDataPoolValueAdapter {
    public Object currentValue;

    public Object getLastValidValue() {
        return currentValue;
    }
}
