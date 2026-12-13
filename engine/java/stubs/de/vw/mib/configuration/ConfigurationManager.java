package de.vw.mib.configuration;

/** Compile-only stub of the HMI interface (lsd.jxe; 54 methods there, these are the ones the image classes and TileLook call). */
public interface ConfigurationManager {
    int getSkinImageCacheSizeKB();

    int getDynamicImageCacheSizeKB();

    int getCurrentSkinId();

    String getSkinPath(int skinId);
}
