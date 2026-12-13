package de.vw.mib.bap.mqbab.telephone.functions;

import de.vw.mib.bap.mqbab.generated.telephone.serializer.CallInfo_Status;

/** PC test stand-in, as the car (see CallState). */
public class CallInfo {
    public de.vw.mib.bap.internal.datapool.AbstractBAPDataPool context = new de.vw.mib.bap.internal.datapool.AbstractBAPDataPool();
    public CallInfo_Status sent;
    public int sends;

    public CallInfo() {
        CallInfo_Status s = new CallInfo_Status();
        s.pbName0.content = "";
        s.telNumber0.content = "";
        context.adapter(functionId()).currentValue = s;
    }

    public int functionId() {
        return 19;
    }

    public CallInfo_Status dequeueBAPEntity() {
        return new CallInfo_Status();
    }

    public boolean setCallInfo(CallInfo_Status s) {
        CallInfo_Status l = (CallInfo_Status) context.adapter(functionId()).currentValue;
        if (l != null && l.pbName0.content.equals(s.pbName0.content) && l.telNumber0.content.equals(s.telNumber0.content)) {
            return false;
        }
        context.adapter(functionId()).currentValue = s;
        sent = s;
        sends++;
        return true;
    }
}
