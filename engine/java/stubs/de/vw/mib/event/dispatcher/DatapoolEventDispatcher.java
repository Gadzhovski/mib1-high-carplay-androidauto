package de.vw.mib.event.dispatcher;

/** Compile-only stub of the HMI interface (lsd.jxe; only the method the hook calls). */
public interface DatapoolEventDispatcher extends de.vw.mib.timer.Invoker {
    void createAndSubmitDatapoolUpdateEvent(int id, boolean value);
}
