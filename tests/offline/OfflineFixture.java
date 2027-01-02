import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.HashMap;
import java.util.Map;

public final class OfflineFixture {
    public static final class DynamicFeature {
        public String toString() { return "REFLECTION_OK"; }
    }

    // A mod can choose an arbitrary thread name. Only the method, never this
    // name, should be present in the assistant's filtered snapshot.
    private static final class Probe extends Thread {
        Probe() {
            super("fixture-private-name Notch mc-jwt-token");
            setDaemon(true);
        }
        public void run() {
            try {
                Thread.sleep(60000);
            } catch (InterruptedException expected) {
                // The JNI host is stopping.
            }
        }
    }

    public static void main(String[] args) throws Exception {
        if ((args.length & 1) != 0) throw new IllegalArgumentException("Expected argument pairs");
        Map<String, String> options = new HashMap<>();
        for (int i = 0; i < args.length; i += 2) options.put(args[i], args[i + 1]);
        String name = options.get("--username");
        String expected = "069a79f444e94726a5befca90e38aaf5";
        if (!expected.equals(options.get("--uuid"))) throw new AssertionError("UUID mismatch");
        if (!"mc-jwt-token".equals(options.get("--accessToken"))) throw new AssertionError("Token mismatch");
        if (!"msa".equals(options.get("--userType"))) throw new AssertionError("User type mismatch");
        if (!Paths.get(System.getProperty("user.dir")).equals(Paths.get(options.get("--gameDir"))))
            throw new AssertionError("Working directory mismatch");
        if (!Files.isRegularFile(Paths.get(options.get("--nativesDir"), "offline-native.txt")))
            throw new AssertionError("Native workspace was removed before launch");
        if (!Files.isRegularFile(Paths.get(options.get("--assetsDir"), "indexes", "offline.json")))
            throw new AssertionError("Asset index is missing");
        System.out.println("AUTH_OK " + name + " " + expected);
        System.out.println("version=" + options.get("--version"));
        if (options.containsKey("--quickPlayMultiplayer"))
            System.out.println("JOIN=" + options.get("--quickPlayMultiplayer"));
        System.out.println("cwd=" + System.getProperty("user.dir"));
        System.out.println("image=" + System.getProperty("org.graalvm.nativeimage.imagecode", "jvm"));
        System.out.println("probe=" + System.getProperty("zml.probe", ""));
        System.out.println("forceEgl=" + System.getenv("SDL_VIDEO_FORCE_EGL"));
        System.out.println("prime=" + System.getenv("__NV_PRIME_RENDER_OFFLOAD") + ","
            + System.getenv("__VK_LAYER_NV_optimus") + "," + System.getenv("__GLX_VENDOR_LIBRARY_NAME"));
        System.out.println("natives=" + System.getProperty("java.library.path"));
        String feature = System.getProperty("zml.reflect");
        if (feature != null) {
            String cp = System.getProperty("java.class.path");
            if (cp == null || !Files.isRegularFile(Paths.get(cp)))
                throw new AssertionError("Missing fixture JAR on the runtime classpath");
            System.out.println(Class.forName(feature).getConstructor().newInstance());
        }
        System.err.println("stderr-marker");
        boolean assistant = "assistant".equals(options.get("--test-mode"));
        if (assistant) new Probe().start();
        if (assistant || "wait".equals(options.get("--test-mode"))) {
            System.out.println("READY");
            try {
                Thread.sleep(60000);
            } catch (InterruptedException expectedInterrupt) {
                System.out.println("INTERRUPTED");
            }
        }
    }
}
