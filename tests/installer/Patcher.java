package optifine;

import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.jar.JarEntry;
import java.util.jar.JarOutputStream;

// 只验证启动器传入的三个路径和产物处理。不会运行第三方安装包。
public final class Patcher {
    public static void main(String[] args) throws Exception {
        if (args.length != 3 || !Files.isRegularFile(Paths.get(args[0])) ||
                !Files.isRegularFile(Paths.get(args[1]))) throw new IllegalArgumentException();
        if (!Paths.get(args[0]).getFileName().toString().equals("client.jar"))
            throw new AssertionError("Expected a staged client copy");
        try (JarOutputStream output = new JarOutputStream(Files.newOutputStream(Paths.get(args[2])))) {
            output.putNextEntry(new JarEntry("optifine/OptiFineTweaker.class"));
            output.write(42);
            output.closeEntry();
        }
    }
}
