package de.vw.mib.bap.internal.datapool;

/** PC test stand-in: a stage's context is the unit's data pool (dataPool: function id -> value). */
public class AbstractBAPDataPool {
    public de.vw.mib.collections.ints.IntObjectOptHashMap dataPool = new de.vw.mib.collections.ints.IntObjectOptHashMap();

    public BAPDataPoolValueAdapter adapter(int fid) {
        BAPDataPoolValueAdapter a = (BAPDataPoolValueAdapter) dataPool.get(fid);
        if (a == null) {
            a = new BAPDataPoolValueAdapter();
            dataPool.put(fid, a);
        }
        return a;
    }
}
