import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.HashMap;
import java.util.Map;

public final class RunFixture {
    public static void main(String[] args) throws Exception {
        Map<String, String> options = new HashMap<>();
        for (int i = 0; i < args.length; i += 2) options.put(args[i], args[i + 1]);
        Path cwd = Paths.get(System.getProperty("user.dir")).toRealPath();
        if (!Files.isSameFile(cwd, Paths.get(options.get("--gameDir"))))
            throw new AssertionError("Wrong game directory");
        String tag = cwd.getFileName().toString();
        String user = options.get("--username");
        String token = options.get("--accessToken");
        if (!("fixture-token-" + user).equals(token)) throw new AssertionError("Wrong account");
        // Deliberately put the mock token in a thread name as well as across two log chunks.
        Thread.currentThread().setName(tag + ":" + token);
        System.out.println(tag + ":READY " + user);
        System.out.println(tag + ":JVM=" + java.lang.management.ManagementFactory.getRuntimeMXBean().getName());
        System.err.println(tag + ":stderr");
        System.out.print("secret=" + token.substring(0, 8));
        System.out.flush();
        Thread.sleep(50);
        System.out.println(token.substring(8));
        if (options.containsKey("--quickPlayMultiplayer"))
            System.out.println(tag + ":server=" + options.get("--quickPlayMultiplayer"));
        long end = System.currentTimeMillis() + 90000;
        try {
            while (System.currentTimeMillis() < end) {
                if (Files.exists(cwd.resolve("exit"))) {
                    byte[] bytes = Files.readAllBytes(cwd.resolve("exit"));
                    System.out.println(tag + ":DONE");
                    System.exit(Integer.parseInt(new String(bytes, "UTF-8").trim()));
                    return;
                }
                if (Files.exists(cwd.resolve("failure"))) throw new IllegalStateException(tag + ":fixture-failure");
                if (Files.deleteIfExists(cwd.resolve("ping"))) System.out.println(tag + ":PONG");
                Thread.sleep(40);
            }
            throw new AssertionError("Fixture timed out");
        } catch (InterruptedException stop) {
            System.out.println(tag + ":INTERRUPTED");
        }
    }
}
