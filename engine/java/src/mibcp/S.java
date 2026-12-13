package mibcp;

/**
 * String helpers. The unit runs IBM J9 with the CDC Foundation 1.1 class
 * library (Java 1.4 API): no StringBuilder, no autoboxing, no String.format.
 * javac turns "a" + b into StringBuilder calls, so all text is built here.
 */
public final class S {
    private S() {}

    public static String c(String a, String b) {
        return new StringBuffer(a).append(b).toString();
    }

    public static String c(String a, String b, String c) {
        return new StringBuffer(a).append(b).append(c).toString();
    }

    public static String c(String[] parts) {
        StringBuffer sb = new StringBuffer();
        for (int i = 0; i < parts.length; i++) {
            sb.append(parts[i]);
        }
        return sb.toString();
    }

    /** Space separated: w(new String[]{"A", i(1)}) -> "A 1". */
    public static String w(String[] parts) {
        StringBuffer sb = new StringBuffer();
        for (int i = 0; i < parts.length; i++) {
            if (i > 0) {
                sb.append(' ');
            }
            sb.append(parts[i]);
        }
        return sb.toString();
    }

    public static String i(int v) {
        return String.valueOf(v);
    }

    public static String b(boolean v) {
        return v ? "1" : "0";
    }

    public static String q(String v) {
        return v == null ? "null" : v;
    }

    public static int toInt(String s, int dflt) {
        if (s == null) {
            return dflt;
        }
        try {
            return Integer.parseInt(s.trim());
        } catch (NumberFormatException e) {
            return dflt;
        }
    }

    /** Splits on one character, no empty parts. */
    public static String[] split(String line, char sep) {
        java.util.Vector v = new java.util.Vector();
        java.util.StringTokenizer t = new java.util.StringTokenizer(line, String.valueOf(sep));
        while (t.hasMoreTokens()) {
            String p = t.nextToken().trim();
            if (p.length() > 0) {
                v.addElement(p);
            }
        }
        String[] out = new String[v.size()];
        v.copyInto(out);
        return out;
    }

    /** Splits on single spaces (java.lang.String.split is 1.4 but regex-heavy). */
    public static String[] words(String line) {
        java.util.Vector v = new java.util.Vector();
        java.util.StringTokenizer t = new java.util.StringTokenizer(line, " \t");
        while (t.hasMoreTokens()) {
            v.addElement(t.nextToken());
        }
        String[] out = new String[v.size()];
        v.copyInto(out);
        return out;
    }
}
