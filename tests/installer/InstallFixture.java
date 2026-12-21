import java.nio.file.Files;
import java.nio.file.Paths;

public final class InstallFixture {
    public static void main(String[] args) {
        if (!Files.isRegularFile(Paths.get(args[0], "native.txt")))
            throw new AssertionError("Native preparation is missing");
        if (!Paths.get(args[1]).equals(Paths.get(System.getProperty("user.dir"))))
            throw new AssertionError("Working directory mismatch");
        if (!Files.isRegularFile(Paths.get(args[2], "indexes", "test-assets.json")))
            throw new AssertionError("Installed asset index is missing");
        System.out.println("INSTALL_LAUNCH_OK " + args[3]);
    }
}
