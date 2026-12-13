package de.vw.mib.asl.internal.system;

/** PC test stand-in for the HMI's key listener: records what it gets. */
public class AslTargetSystemKeyPanelHandling implements org.dsi.ifc.keypanel.DSIKeyPanelListener {
    public java.util.Vector got = new java.util.Vector();
    public void updateKey(int a, int b, int c, int d) { got.addElement(a + ":" + b + ":" + c); }
    public void updateEncoder(int a, int b, int c, int d) { got.addElement("enc" + a + ":" + b + ":" + c); }
    public void updateDisplayTurnMechStatus(int a, int b) { }
    public void updateRecognizerLanguage(int a, String s, int b) { }
    public void updateRecognizerMode(int a, int b, int c) { }
    public void updateCharacterEvent(int a, String s, int b) { }
    public void updateGesture(int a, int b, int c, int d, int e, int f, int g, int h) { got.addElement("touch" + b); }
    public void genericSettingResponse(int a, int b, int c) { }
    public void updateProximity(int a, int b, int c) { }
    public void lastKey(int a, int b, int c) { }
    public void asyncException(int a, String b, int c) { }
}
