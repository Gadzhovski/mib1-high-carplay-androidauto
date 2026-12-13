package de.esolutions.fw.dsi.base;

/** PC test stand-in with the real field: attribute -> HashSet of listeners. */
public class ListenerMap {
    private java.util.Map attribute2listeners = new java.util.TreeMap();

    public void add(int attr, Object l) {
        java.util.Set s = (java.util.Set) attribute2listeners.get(new Integer(attr));
        if (s == null) {
            s = new java.util.HashSet();
            attribute2listeners.put(new Integer(attr), s);
        }
        s.add(l);
    }

    public java.util.Set set(int attr) {
        return (java.util.Set) attribute2listeners.get(new Integer(attr));
    }
}
