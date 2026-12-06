public class Spawn {
    public static void main(String[] a) throws Exception {
        int n = Integer.parseInt(a[0]);
        for (int i = 0; i < n; i++) new ProcessBuilder("true").start().waitFor();
        Thread[] t = new Thread[4];
        for (int i = 0; i < 4; i++) { t[i] = new Thread(() -> {}, "java-worker-" + i); t[i].start(); }
        for (Thread x : t) x.join();
    }
}
