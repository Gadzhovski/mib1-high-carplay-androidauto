package de.vw.mib.bap.mqbab.generated.telephone.serializer;

/** PC test stand-in with the HMI's field names (part of them). */
public class CallState_Status {
    public int callState0, callType0, callState1, callType1;
    public CallOptions0 callOptions0 = new CallOptions0();

    public static class CallOptions0 {
        public boolean acceptCall, callHold;
    }
}
