package de.vw.mib.bap.mqbab.audiosd.functions;

import de.vw.mib.bap.mqbab.generated.audiosd.serializer.ActiveSource_Status;

/**
 * PC test stand-in, as the car's (S1054 lsd.jxe): lastReportedData() returns
 * null; the value the cluster got last is in the stage's context (the data
 * pool) under its function id; setActiveSource sends only what differs and
 * then that is the last value. The HMI reported AUX (13) at source list entry 5.
 */
public class ActiveSource {
    public de.vw.mib.bap.internal.datapool.AbstractBAPDataPool context = new de.vw.mib.bap.internal.datapool.AbstractBAPDataPool();
    public ActiveSource_Status sent;
    public int sends;

    public ActiveSource() {
        ActiveSource_Status a = new ActiveSource_Status();
        a.sourceType = 13;
        a.sourceList_Reference = 5;
        a.list_State = 3;
        hmiSends(a);
    }

    /** the HMI's own stage sending (a test step) */
    public void hmiSends(ActiveSource_Status s) {
        context.adapter(functionId()).currentValue = s;
    }

    public int functionId() {
        return 16;
    }

    public ActiveSource_Status dequeueBAPEntity() {
        return new ActiveSource_Status();
    }

    public void setActiveSource(ActiveSource_Status s) {
        ActiveSource_Status last = (ActiveSource_Status) context.adapter(functionId()).currentValue;
        if (last != null && last.sourceType == s.sourceType && last.sourceList_Reference == s.sourceList_Reference
                && last.list_State == s.list_State && last.typeOfNumber == s.typeOfNumber && last.number == s.number) {
            return;
        }
        context.adapter(functionId()).currentValue = s;
        sent = s;
        sends++;
    }

    public Object lastReportedData() {
        return null;
    }
}
