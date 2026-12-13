package mibcp;

/**
 * TileLook's readers against the unit's REAL skin files (extracted from its
 * app.img): mapping.txt -> the MirrorLink tile's mif index, images.mif -> its
 * size, in every skin; and our picture file. Run by "make tile-check".
 */
public class TileFiles {
    static int fails;

    static void check(boolean ok, String what) {
        System.out.println(S.c(ok ? "PASS " : "FAIL ", what));
        if (!ok) {
            fails++;
        }
    }

    public static void main(String[] a) throws Exception {
        String dir = a[0];
        int applies = 0;
        for (int k = 1; k <= 3; k++) {
            String d = S.c(dir, "/skin", S.i(k));
            int[] m = TileLook.tileMifs(S.c(d, "/mapping.txt"), "/Main_Menu/Mirror_Link_NC/");
            check(m.length == 1, S.c(new String[] {"skin", S.i(k), ": the tile in mapping.txt -> mif ", TileLook.join(m)}));
            int[] sz = m.length == 1 ? TileLook.mifSize(S.c(d, "/images.mif"), m[0]) : null;
            check(sz != null, S.c(new String[] {"skin", S.i(k), ": images.mif #", m.length == 1 ? S.i(m[0]) : "?", " = ",
                sz == null ? "-" : S.c(new String[] {S.i(sz[0]), "x", S.i(sz[1]), "x", S.i(sz[2])})}));
            if (sz != null && sz[0] == 196 && sz[1] == 200 && sz[2] == 4) {
                applies++;
            }
        }
        check(applies >= 2, S.c("our 196x200 picture fits the tile in ", S.i(applies), " of 3 skins (others: left as they are)"));
        byte[] p = TileLook.readPicture(a[1], 196, 200);
        check(p != null && p.length == 196 * 200 * 4, "our picture file: 196x200 RGBA");
        int opaque = 0;
        for (int i = 3; p != null && i < p.length; i += 4) {
            opaque += (p[i] & 0xff) > 200 ? 1 : 0;
        }
        check(opaque > 800 && opaque < 196 * 200 / 2, S.c("our picture: a shape on a transparent background (", S.i(opaque), " solid pixels)"));
        System.out.println(fails == 0 ? "TILE FILES OK" : S.c("TILE FILES FAIL ", S.i(fails)));
        System.exit(fails == 0 ? 0 : 1);
    }
}
