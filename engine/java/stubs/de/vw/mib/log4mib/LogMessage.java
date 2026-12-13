package de.vw.mib.log4mib;

/** Compile-only stub of the HMI interface (lsd.jxe; the methods the image/i18n classes call). */
public interface LogMessage {
    LogMessage append(String s);

    LogMessage append(int i);

    LogMessage append(long l);

    LogMessage append(Object o);

    void log();
}
