package de.vw.mib.bap.mqbab.audiosd.functions;

import de.vw.mib.bap.mqbab.generated.audiosd.serializer.ActiveSourceName_Status;

/** PC test stand-in. */
public class ActiveSourceName {
    public ActiveSourceName_Status sent;
    public int sends;

    public ActiveSourceName_Status dequeueBAPEntity() {
        return new ActiveSourceName_Status();
    }

    public void setActiveSourceName(ActiveSourceName_Status s) {
        sent = s;
        sends++;
    }
}
