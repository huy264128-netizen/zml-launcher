import java.nio.file.*;
import java.io.*;
import java.util.Collections;

// Only the test's own files. No account, Minecraft client or network traffic.
public final class Boundary {
    public static void main(String[] args) throws Exception {
        if (Files.exists(Paths.get(args[0]))) throw new AssertionError("unexpected private file");
        Files.write(Paths.get("writable"), Collections.singletonList("ok"));
        Files.write(Paths.get("mods/cache"), Collections.singletonList("ok"));
        for (String name : new String[]{"mods/linked", "zml/metadata", args[1]}) {
            Path path = Paths.get(name);
            if (!Files.readAllLines(path).get(0).equals("original")) throw new AssertionError(name);
            try (OutputStream out = Files.newOutputStream(path, StandardOpenOption.APPEND)) {
                throw new AssertionError("write access to " + name);
            } catch (IOException denied) {}
        }
        if (!java.lang.management.ManagementFactory.getRuntimeMXBean().getInputArguments().stream()
                .anyMatch(a -> a.startsWith("-javaagent:") && a.endsWith("SandboxAgent.jar")))
            throw new AssertionError("agent");
        if (args.length == 2 && System.in.read() != 42) throw new AssertionError("stdin");
        System.out.println("boundary-ok");
        System.err.println("stderr-ok");
    }
}
