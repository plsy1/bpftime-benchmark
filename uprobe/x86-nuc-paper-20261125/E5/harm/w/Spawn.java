// E5-harm workload J: OpenJDK ProcessBuilder (posix_spawn of jspawnhelper on Linux), from two named threads.
public class Spawn {
    public static void main(String[] a) throws Exception {
        int n = Integer.parseInt(a[0]);
        Thread[] t = new Thread[2];
        for (int k = 0; k < 2; k++) {
            t[k] = new Thread(() -> {
                try {
                    for (int i = 0; i < n / 2; i++) new ProcessBuilder("true").start().waitFor();
                } catch (Exception e) { throw new RuntimeException(e); }
            }, "spawner-" + k);
            t[k].start();
        }
        for (Thread x : t) x.join();
    }
}
