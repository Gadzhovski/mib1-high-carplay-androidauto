package de.vw.mib.bap.internal.dispatcher;

/** PC test stand-in: the HMI keeps its BAP units in this private list. */
public class BAPDispatcherTarget {
    private java.util.ArrayList theBAPLogicalControlUnits;

    public BAPDispatcherTarget(java.util.ArrayList units) {
        theBAPLogicalControlUnits = units;
    }
}
