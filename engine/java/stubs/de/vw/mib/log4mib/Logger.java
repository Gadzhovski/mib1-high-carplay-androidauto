package de.vw.mib.log4mib;

/** Compile-only stub of the HMI interface (lsd.jxe; the methods the image/i18n classes call). */
public interface Logger {
    LogMessage error(int c);

    LogMessage info(int c);

    LogMessage trace(int c);

    LogMessage warn(int c);

    LogMessage normal(int c);

    boolean isTraceEnabled(int c);
}
