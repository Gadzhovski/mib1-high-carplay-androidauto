package de.vw.mib.bap.mqbab.audiosd;

/** PC test stand-in for an AudioSD unit: names, numbers, an array of stages, a cycle. */
public class AudioSDFunctionControlUnit {
    private String controlUnitName = "AudioSD";
    private int state = 3;
    private Object[] stages;
    public AudioSDFunctionControlUnit self;

    public AudioSDFunctionControlUnit(Object[] stages) {
        this.stages = stages;
        self = this;
    }
}
