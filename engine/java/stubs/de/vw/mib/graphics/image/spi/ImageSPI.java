package de.vw.mib.graphics.image.spi;

/** Compile-only stub of the HMI interface (lsd.jxe; the method the image cache calls when it drops a picture). */
public interface ImageSPI {
    void releaseImage(java.nio.ByteBuffer b);
}
