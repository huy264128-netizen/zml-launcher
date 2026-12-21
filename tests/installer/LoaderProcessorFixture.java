import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.nio.charset.StandardCharsets;

public final class LoaderProcessorFixture {
    public static void main(String[] args) throws Exception {
        if ("fail".equals(args[0])) System.exit(7);
        Path input = Paths.get(args[1]);
        Path output = Paths.get(args[2]);
        if (!"patch".equals(new String(Files.readAllBytes(Paths.get(args[3])), StandardCharsets.UTF_8)))
            throw new AssertionError("Bundled patch was not extracted");
        if (!"mapping".equals(new String(Files.readAllBytes(Paths.get(args[4])), StandardCharsets.UTF_8)))
            throw new AssertionError("Mappings were not supplied by the launcher");
        if ("skip".equals(args[0])) return;
        Files.createDirectories(output.getParent());
        if ("wait".equals(args[0])) {
            Files.write(Paths.get(output.toString() + ".started"), new byte[] {1});
            Thread.sleep(30000);
        }
        Files.copy(input, output);
        System.out.println("PROCESSOR_OK " + output);
    }
}
