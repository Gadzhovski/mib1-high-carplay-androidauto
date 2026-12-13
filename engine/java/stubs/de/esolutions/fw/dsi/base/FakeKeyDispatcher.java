package de.esolutions.fw.dsi.base;

import org.dsi.ifc.keypanel.DSIKeyPanelListener;

/** PC test stand-in for DSIKeyPanelDispatcher: the two maps and its updateKey walk. */
public class FakeKeyDispatcher {
    public ListenerMap confirmedListeners = new ListenerMap(), unconfirmedListeners = new ListenerMap();

    public void updateKey(int a, int b, int c, int d) {
        java.util.Set s = confirmedListeners.set(1);
        java.util.Iterator it = new java.util.ArrayList(s).iterator();
        while (it.hasNext()) {
            ((DSIKeyPanelListener) it.next()).updateKey(a, b, c, d);
        }
    }

    public void updateEncoder(int a, int b, int c, int d) {
        java.util.Iterator it = new java.util.ArrayList(confirmedListeners.set(2)).iterator();
        while (it.hasNext()) {
            ((DSIKeyPanelListener) it.next()).updateEncoder(a, b, c, d);
        }
    }

    public void updateGesture(int a, int b, int c, int d) {
        java.util.Iterator it = new java.util.ArrayList(confirmedListeners.set(13)).iterator();
        while (it.hasNext()) {
            ((DSIKeyPanelListener) it.next()).updateGesture(a, b, c, d, 0, 0, 0, 0);
        }
    }
}
