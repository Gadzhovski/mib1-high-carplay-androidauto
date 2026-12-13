package de.vw.mib.bap.mqbab.generated.audiosd.serializer;

import de.vw.mib.bap.datatypes.BAPString;

/** PC test stand-in with the HMI's field names. */
public class CurrentStationInfo_Status {
    public BAPString primaryInformation = new BAPString(), secondaryInformation = new BAPString(),
        tertiaryInformation = new BAPString(), quaternaryInformation = new BAPString();
    public int pi_Type = -1, pi_Id = -1, si_Type = -1, ti_Type = -1, qi_Type = -1;

    /** as the HMI's BAPEntity.equalTo: every field */
    public boolean equalTo(CurrentStationInfo_Status o) {
        return o != null && primaryInformation.content.equals(o.primaryInformation.content)
            && secondaryInformation.content.equals(o.secondaryInformation.content)
            && tertiaryInformation.content.equals(o.tertiaryInformation.content)
            && quaternaryInformation.content.equals(o.quaternaryInformation.content)
            && pi_Type == o.pi_Type && pi_Id == o.pi_Id && si_Type == o.si_Type && ti_Type == o.ti_Type && qi_Type == o.qi_Type;
    }
}
