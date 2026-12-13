package mibcp;

import org.dsi.ifc.audio.DSIAudioManagementListener;
import org.dsi.ifc.displaymanagement.DSIDisplayManagementListener;
import org.dsi.ifc.generalvehiclestates.AirbagData;
import org.dsi.ifc.generalvehiclestates.DSIGeneralVehicleStatesListener;
import org.dsi.ifc.generalvehiclestates.ESPData;
import org.dsi.ifc.generalvehiclestates.IlluminationData;
import org.dsi.ifc.generalvehiclestates.TankInfo;
import org.dsi.ifc.keypanel.DSIKeyPanelListener;

/**
 * Listeners on the DSI services the HMI uses for input, audio and display.
 * They only report: every callback becomes one event line (log + bridge).
 */
public final class Spies {
    public interface Sink {
        void event(String line);
    }

    private Spies() {}

    static String n(String name, int[] v) {
        String[] p = new String[v.length + 1];
        p[0] = name;
        for (int i = 0; i < v.length; i++) {
            p[i + 1] = S.i(v[i]);
        }
        return S.w(p);
    }

    /** DSIKeyPanel: hard keys (attr 1), encoders (2), touch/gestures (13), proximity (18). */
    public static final class KeyPanel implements DSIKeyPanelListener {
        public static final int[] ATTRS = {1, 2, 13, 18};
        private final Sink sink;

        public KeyPanel(Sink sink) {
            this.sink = sink;
        }

        public void updateKey(int a, int b, int c, int d) {
            Keys.installHere(); /* the dispatch thread: it walks a copy of each set (Keys.java) */
            sink.event(n("KP_KEY", new int[] {a, b, c, d}));
        }

        public void updateEncoder(int a, int b, int c, int d) {
            Keys.installHere();
            sink.event(n("KP_ENCODER", new int[] {a, b, c, d}));
        }

        public void updateDisplayTurnMechStatus(int a, int b) {
            sink.event(n("KP_TURNMECH", new int[] {a, b}));
        }

        public void updateRecognizerLanguage(int a, String s, int b) {
            sink.event(S.w(new String[] {"KP_RECOGLANG", S.i(a), S.q(s), S.i(b)}));
        }

        public void updateRecognizerMode(int a, int b, int c) {
            sink.event(n("KP_RECOGMODE", new int[] {a, b, c}));
        }

        public void updateCharacterEvent(int a, String s, int b) {
            sink.event(S.w(new String[] {"KP_CHAR", S.i(a), S.q(s), S.i(b)}));
        }

        public void updateGesture(int a, int b, int c, int d, int e, int f, int g, int h) {
            Keys.installHere();
            sink.event(n("KP_GESTURE", new int[] {a, b, c, d, e, f, g, h}));
        }

        public void genericSettingResponse(int a, int b, int c) {
            sink.event(n("KP_SETTING", new int[] {a, b, c}));
        }

        public void updateProximity(int a, int b, int c) {
            Keys.installHere();
            sink.event(n("KP_PROXIMITY", new int[] {a, b, c}));
        }

        public void lastKey(int a, int b, int c) {
            sink.event(n("KP_LASTKEY", new int[] {a, b, c}));
        }

        public void asyncException(int a, String s, int b) {
            sink.event(S.w(new String[] {"KP_EXCEPTION", S.i(a), S.q(s), S.i(b)}));
        }
    }

    /** DSIAudioManagement: AM available (1), active connection (2), active entertainment (3) + responses. */
    public static final class Audio implements DSIAudioManagementListener {
        public static final int[] ATTRS = {1, 2, 3};
        private final Sink sink;

        public Audio(Sink sink) {
            this.sink = sink;
        }

        public void errorConnection(int a, int b, int c) {
            sink.event(n("AM_ERROR", new int[] {a, b, c}));
        }

        public void fadedIn(int a, int b) {
            sink.event(n("AM_FADEDIN", new int[] {a, b}));
        }

        public void pauseConnection(int a, int b) {
            sink.event(n("AM_PAUSE", new int[] {a, b}));
        }

        public void updateActiveConnection(int a, int b, int c) {
            sink.event(n("AM_ACTIVE", new int[] {a, b, c}));
        }

        public void updateActiveEntertainmentConnection(int a, int b, int c) {
            sink.event(n("AM_ACTIVE_ENT", new int[] {a, b, c}));
        }

        public void startConnection(int a, int b) {
            sink.event(n("AM_START", new int[] {a, b}));
        }

        public void stopConnection(int a, int b) {
            sink.event(n("AM_STOP", new int[] {a, b}));
        }

        public void updateAMAvailable(int a, int b, int c) {
            sink.event(n("AM_AVAILABLE", new int[] {a, b, c}));
        }

        public void responseVolumelock(int a, int b, boolean z) {
            sink.event(S.w(new String[] {"AM_VOLUMELOCK", S.i(a), S.i(b), S.b(z)}));
        }

        public void asyncException(int a, String s, int b) {
            sink.event(S.w(new String[] {"AM_EXCEPTION", S.i(a), S.q(s), S.i(b)}));
        }
    }

    /**
     * DSIDisplayManagement: active context and fades. The interface has no
     * attributes, only responses, which reach every registered listener.
     */
    public static final class Display implements DSIDisplayManagementListener {
        public static final int[] ATTRS = {};
        private final Sink sink;

        public Display(Sink sink) {
            this.sink = sink;
        }

        public void getExtents(int a, int b, int c) {
            sink.event(n("DM_EXTENTS", new int[] {a, b, c}));
        }

        public void activeContext(int a, int b, int c) {
            Keys.context(a); /* our picture shown or not: what the HMI behind may get (Keys) */
            sink.event(n("DM_ACTIVE_CONTEXT", new int[] {a, b, c}));
        }

        public void fadeStarted(int a, int b) {
            sink.event(n("DM_FADE_STARTED", new int[] {a, b}));
        }

        public void fadeComplete(int a, int b) {
            sink.event(n("DM_FADE_COMPLETE", new int[] {a, b}));
        }

        public void getDisplayPower(int a, int b) {
            sink.event(n("DM_POWER", new int[] {a, b}));
        }

        public void getDisplayBrightness(int a, int b) {
            sink.event(n("DM_DISPLAY_BRIGHTNESS", new int[] {a, b}));
        }

        public void getBrightness(int a, int b) {
            sink.event(n("DM_BRIGHTNESS", new int[] {a, b}));
        }

        public void getContrast(int a, int b) {
            sink.event(n("DM_CONTRAST", new int[] {a, b}));
        }

        public void getColor(int a, int b) {
            sink.event(n("DM_COLOR", new int[] {a, b}));
        }

        public void getTint(int a, int b) {
            sink.event(n("DM_TINT", new int[] {a, b}));
        }

        public void lockDisplayResult(int a) {
            sink.event(n("DM_LOCK", new int[] {a}));
        }

        public void unlockDisplayResult(int a) {
            sink.event(n("DM_UNLOCK", new int[] {a}));
        }

        public void setCroppingResult(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j, int k) {
            sink.event(n("DM_CROPPING", new int[] {a, b, c, d, e, f, g, h, i, j, k}));
        }

        public void asyncException(int a, String s, int b) {
            sink.event(S.w(new String[] {"DM_EXCEPTION", S.i(a), S.q(s), S.i(b)}));
        }
    }

    /**
     * DSIPowerManagement (ride mode, drives 9/10 2026-11-10): the unit's power
     * state (attr 1) and clamps (attr 4), logged. The car moving the unit from
     * on to standby/off is a normal switch-off - onSwitchOff runs then (the
     * start counts as good; a crash sends no such event). The first report
     * only sets the state: only a change into standby/off counts - also from
     * one down state to another (drives 18/19/22/26/27, 2026-11-15: the car
     * unlocked wakes the unit in power-save standby 9, without the ignition it
     * goes 9 -> 0 (off) and shuts down; that counted as a failed start and two
     * of them paused ride mode). onStandbyStart: the first report is a down
     * state (woken by the car, not switched on).
     */
    public static final class Power implements org.dsi.ifc.powermanagement.DSIPowerManagementListener {
        public static final int[] ATTRS = {1, 4};
        private final Sink sink;
        private final Runnable onSwitchOff, onSwitchOn;
        private Runnable onStandbyStart;
        private int last = -1;
        private boolean said;

        public Power(Sink sink, Runnable onSwitchOff) {
            this(sink, onSwitchOff, null);
        }

        /** onSwitchOn: each change from a down state to ON (1) - a start from standby (drive 15) */
        public Power(Sink sink, Runnable onSwitchOff, Runnable onSwitchOn) {
            this.sink = sink;
            this.onSwitchOff = onSwitchOff;
            this.onSwitchOn = onSwitchOn;
        }

        /** OFF 0, STANDBY 2, STANDBY_RESTRICTED 4, STANDBY_PWR_SAVE 9 */
        static boolean down(int s) {
            return s == 0 || s == 2 || s == 4 || s == 9;
        }

        /** runs once if the first state reported is a down one (the unit woken by the car) */
        public Power standbyStart(Runnable r) {
            onStandbyStart = r;
            return this;
        }

        public void updatePowerManagementState(int state, int a, int v) {
            sink.event(S.w(new String[] {"PM_STATE", S.i(state), S.i(a), S.i(v)}));
            boolean change = last >= 0 && last != state && down(state);
            boolean on = last >= 0 && down(last) && state == 1;
            boolean first = last < 0 && down(state);
            last = state;
            if (first && onStandbyStart != null) {
                onStandbyStart.run();
            }
            if (change && !said) {
                said = true;
                onSwitchOff.run();
            }
            if (on && onSwitchOn != null) {
                onSwitchOn.run();
            }
        }

        public void updateClampSignal(org.dsi.ifc.powermanagement.ClampSignal c, int v) {
            if (c != null) {
                sink.event(S.w(new String[] {"PM_CLAMP S", S.b(c.isClampS()), "15", S.b(c.isClamp15()), "X", S.b(c.isClampX()),
                    "50", S.b(c.isClamp50()), S.i(v)}));
            }
        }

        public void updatePowerManagementStateRight(int state, int a, int v) {}

        public void updateBEMState(int s, int v) {}

        public void updateTelMaxPopup(boolean z, int v) {}

        public void updateRVCActive(boolean z, int v) {}

        public void updateChildLockState(int s, int v) {}

        public void updateLastOn(int s, int v) {}

        public void updateSplashScreenAnimation(int s, int v) {}

        public void asyncException(int a, String s, int b) {}
    }

    /**
     * DSIGeneralVehicleStates: the display's day/night design (attr 16, what
     * the HMI's own screens follow: CarPlay's night mode), the illumination
     * (1: terminal 58 dimming + night design), dipped headlights (5) and the
     * car-moving threshold (7). Only reports.
     */
    public static final class Vehicle implements DSIGeneralVehicleStatesListener {
        public static final int[] ATTRS = {1, 5, 7, 16};
        private final Sink sink;

        public Vehicle(Sink sink) {
            this.sink = sink;
        }

        static String z(String name, boolean z, int v) {
            return S.w(new String[] {name, S.b(z), S.i(v)});
        }

        public void updateDisplayDayNightDesign(boolean night, int v) {
            sink.event(z("VS_NIGHT", night, v));
        }

        public void updateIllumination(IlluminationData d, int v) {
            if (d != null) {
                sink.event(S.w(new String[] {"VS_ILLUMINATION", S.i(d.getClamp58d()), S.i(d.getClamp58s()),
                    S.b(d.isDisplayNightDesign()), S.i(v)}));
            }
        }

        public void updateDimmedHeadlight(boolean z, int v) {
            sink.event(z("VS_HEADLIGHT", z, v));
        }

        public void updateCarVelocityThreshold(boolean z, int v) {
            sink.event(z("VS_MOVING", z, v));
        }

        public void updateAirbagData(AirbagData d, int v) {}

        public void updateESPData(ESPData d, int v) {}

        public void updateTankInfo(TankInfo d, int v) {}

        public void updateAcousticParkingSystem(boolean z, int v) {}

        public void updateTVVelocityThreshold(boolean z, int v) {}

        public void updateHDDVelocityThreshold(boolean z, int v) {}

        public void updateBrowserSlideShowVelocityThreshold(boolean z, int v) {}

        public void updateBrowserBordBookVelocityThreshold(boolean z, int v) {}

        public void updateBrowserTravelAgentVelocityThreshold(boolean z, int v) {}

        public void updateBrowserWebVelocityThreshold(boolean z, int v) {}

        public void updateBWSVelocityThreshold(boolean z, int v) {}

        public void updateRadiotextVelocityThreshold(boolean z, int v) {}

        public void updateBTBondingVelocityThreshold(boolean z, int v) {}

        public void updateMessagingVelocityThreshold(boolean z, int v) {}

        public void updateDestinationInputVelocityThreshold(boolean z, int v) {}

        public void asyncException(int a, String s, int b) {
            sink.event(S.w(new String[] {"VS_EXCEPTION", S.i(a), S.q(s), S.i(b)}));
        }
    }
}
