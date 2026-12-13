package de.vw.mib.event.dispatcher;

import de.vw.mib.event.HMIEvent;

/** Compile-only stub of the HMI interface (lsd.jxe, exactly these methods + Invoker.invoke). */
public interface ViewEventDispatcher extends de.vw.mib.timer.Invoker {
    void createAndSubmitHMIEvent(int id);

    void submitEvent(HMIEvent e);
}
