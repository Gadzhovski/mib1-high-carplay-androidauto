package de.vw.mib.bap.mqbab.telephone.functions;

import de.vw.mib.bap.mqbab.generated.telephone.serializer.CallState_Status;

/** PC test stand-in, as the car: the last value in the context's data pool,
 * setCallstate sends only what differs (true) - the HMI's idle state at first. */
public class CallState {
    public de.vw.mib.bap.internal.datapool.AbstractBAPDataPool context = new de.vw.mib.bap.internal.datapool.AbstractBAPDataPool();
    public CallState_Status sent;
    public int sends;

    public CallState() {
        context.adapter(functionId()).currentValue = new CallState_Status();
    }

    public int functionId() {
        return 18;
    }

    public CallState_Status dequeueBAPEntity() {
        return new CallState_Status();
    }

    public boolean setCallstate(CallState_Status s) {
        CallState_Status l = (CallState_Status) context.adapter(functionId()).currentValue;
        if (l != null && l.callState0 == s.callState0 && l.callType0 == s.callType0) {
            return false;
        }
        context.adapter(functionId()).currentValue = s;
        sent = s;
        sends++;
        return true;
    }
}
