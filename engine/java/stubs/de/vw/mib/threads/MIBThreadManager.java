package de.vw.mib.threads;

/** Compile-only stub of the HMI interface (lsd.jxe). */
public interface MIBThreadManager {
    MIBThread createThread(int id, MIBRunnable r);
}
