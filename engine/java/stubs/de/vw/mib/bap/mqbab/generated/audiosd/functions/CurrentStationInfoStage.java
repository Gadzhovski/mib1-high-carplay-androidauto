package de.vw.mib.bap.mqbab.generated.audiosd.functions;

import de.vw.mib.bap.mqbab.generated.audiosd.serializer.CurrentStationInfo_Status;

/** PC test stand-in: a datapool reader, the pool and the sender, as the generated stage. */
public class CurrentStationInfoStage {
    public CurrentStationInfo_Status sent;
    public int sends;

    public int getCurrentAudioSource() {
        return 3;
    }

    public String getCurrentTitle() {
        return "";
    }

    public CurrentStationInfo_Status dequeueBAPEntity() {
        return new CurrentStationInfo_Status();
    }

    /** as the HMI's AbstractBAPDataPool.sendUpdate: the same as the cluster's last
     * value -> nothing sent, false; else sent, true */
    public boolean setCurrentStationInfo(CurrentStationInfo_Status s) {
        if (sent != null && sent.equalTo(s)) {
            return false;
        }
        sent = s;
        sends++;
        return true;
    }
}
