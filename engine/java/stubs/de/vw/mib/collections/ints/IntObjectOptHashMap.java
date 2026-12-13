package de.vw.mib.collections.ints;

/** PC test stand-in for the HMI's int -> object map (only get/put). */
public class IntObjectOptHashMap {
    private final java.util.Hashtable m = new java.util.Hashtable();

    public Object get(int k) {
        return m.get(new Integer(k));
    }

    public void put(int k, Object v) {
        m.put(new Integer(k), v);
    }
}
