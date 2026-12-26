# Minecraft Java 版客户端与 GraalVM 兼容性

调研日期为 2026-12-26，范围从 1.7.10 到 [26.4.1](https://www.minecraft.net/en-us/article/minecraft-java-edition-26-4-1) 的正式版。日常游玩建议按实例匹配 Java 主版本。要试用 GraalVM 的 JVM，在实例中指定对应的 GraalVM JDK，关闭“使用 GraalVM 启动（实验性）”。勾选后，ZML 会在首次运行时采集数据，正常退出后再用 [Native Image](NativeImage.md) 编译可执行文件或共享库。

**目前没有足够证据把任何版本的 ZML Native Image 标为已验证可正常游玩。** 本文区分官方清单、局部测试和此前项目验证，未测试帧率、启动耗时或内存收益。

## 按游戏版本选择 JVM

逐项读取 [Mojang 版本清单](https://piston-meta.mojang.com/mc/game/version_manifest_v2.json) 中 78 份正式版 JSON，按清单 SHA-1 校验后统计 `javaVersion.majorVersion`。该字段描述原版运行时基线。加载器和整合包可能另有约束。

| Minecraft | 清单 Java | 正式版数 | 普通 JVM 建议 |
| --- | ---: | ---: | --- |
| 1.7.10–1.16.5 | 8 | 42 | 优先使用维护中的 Java 8。老 Forge 还应核对具体构建与 Java 补丁版本。 |
| 1.17、1.17.1 | 16 | 2 | 原版清单为 16。Fabric 推荐 17，可优先试 GraalVM JDK 17，其他加载器单独确认。 |
| 1.18–1.20.4 | 17 | 13 | 可选 GraalVM JDK 17，包括 1.18.2、1.19.2 和 1.20.1。 |
| 1.20.5–1.21.11 | 21 | 14 | 可选 GraalVM JDK 21，包括 1.21.1。旧加载器避免直接跳到 JDK 25。 |
| 26.1–26.4.1 | 25 | 7 | 可选 GraalVM JDK 25。Mojang 随游戏提供 Microsoft OpenJDK 25。 |

参考 [1.17.1 原版清单](https://piston-meta.mojang.com/v1/packages/e0e7ab5ed6f55bbd874ef95be3c9356d67e64b57/1.17.1.json)、[Fabric 安装建议](https://wiki.fabricmc.net/install)、[Prism Launcher 的旧 Forge 兼容性记录](https://prismlauncher.org/wiki/overview/troubleshooting/)、[26.1 官方说明](https://feedback.minecraft.net/hc/en-us/articles/44551668333837-Minecraft-Java-Edition-26-1)及 [Oracle GraalVM 下载页](https://www.oracle.com/downloads/graalvm-downloads.html)。旧指南中“1.20.5 及以后使用 21”的范围到 1.21.11 为止。

[ZML 的自动选择](JvmScanner.md)允许选择高于最低要求的 Java，首选路径还会先于候选列表匹配。旧实例若被选到过高版本，可显式指定该实例的 Java。快照、特殊加载器及修改过的实例应看最终合并的版本配置。

## Native Image 的版本差异

| 版本 | 已知情况与验证边界 |
| --- | --- |
| 1.7.10–1.16.5 | 本次只核对了清单。旧版 LWJGL、加载器和 Java 8 依赖需另测，不建议自动启用。 |
| 1.17–1.20.4 | 未验证 ZML 完整客户端。[MCNativeBuilder](https://github.com/thejudge156/MCNativeBuilder) 以 1.20.4 为示例，项目自述处于 alpha 阶段。 |
| 1.20.5–1.21.8 | 原版清单中没有下述 `netty-codec-http` 模块。1.21.1 在 GraalVM JDK 21 上的[临时构建](#临时构建对照)能进入主菜单，加载单人世界失败。 |
| 1.21.9–1.21.10 | 使用 Netty HTTP 4.1.118.Final，依赖测试复现镜像堆冲突。 |
| 1.21.11、26.1–26.1.2 | 使用 4.2.7.Final，同样复现。两代游戏的 Java 基线不同，测试统一用 JDK 25。 |
| 26.2 | 使用 4.2.15.Final，同样复现。LWJGL 核心包是 3.4.1 的 `unsafe` 变体。 |
| 26.3 | ZML 已处理 JOML 1.10.9 和 Netty HTTP 4.2.16.Final。此前在没有游戏采集数据的情况下编译过原版主类。 |
| 26.4、26.4.1 | 两版原版清单的 libraries 相同，包含 JOML 1.10.9、Netty HTTP 4.2.19.Final 和 LWJGL 3.4.3-mojang。26.4 的 NeoForge 共享库有局部验证。26.4.1 原版[临时构建](#临时构建对照)能进入世界，生成区块时崩溃。 |

### 本次实测

第一轮依赖测试使用 Linux x86-64、[Oracle GraalVM 25.6.5.1](https://www.graalvm.org/release-notes/25.6/)（JDK 25.0.5.1）。测试在临时目录进行，使用官方清单校验原版客户端和所用依赖。下列三项未读取账号、调用游戏主方法或打开存档。

- **原版入口与本地库。** 1.21.1、26.3、26.4、26.4.1 各测试两次，分别关闭和开启 `native-image-agent`。八次均能在不初始化主类的情况下解析 `Main.main(String[])`、计算 JOML 向量长度、用 LWJGL `MemoryUtil` 分配和读写本地内存并释放。未测试渲染、输入、游戏启动或镜像运行。
- **JOML。** 显式加载 1.10.9 的 `org.joml.package-info` 复现 `ClassFormatError`，其三个包描述的 class 版本均为 46。1.10.5 和 1.10.8 没有这三个文件。三个版本的 `Vector3f` 都能加载，不能据此判定整个 JOML 在 JVM 上不可用。
- **旧加载器。** 用 ASM 的 `ClassReader` 读取当前 JDK 的 `java.lang.Object`，9.3 和 9.5 报 `Unsupported class file major version 69`，9.10.1 和 9.11 通过。本机 NeoForge 21.1.1（MC 1.21.1）带 ASM 9.5。只有实际解析这类字节码时才会触发该问题，未判定整个加载器启动失败。

### Netty 最小复现

分别取 [1.21.9](https://piston-meta.mojang.com/v1/packages/e69b4a13479b9b0bb2710357bca3904d2a0453b4/1.21.9.json)、[1.21.11](https://piston-meta.mojang.com/v1/packages/4d5135cf09ae5cffc9af649d7a5ab24934ebca7b/1.21.11.json)、[26.2](https://piston-meta.mojang.com/v1/packages/fee09fdb5a5345b3299abdf8c3bf3510ecbb145a/26.2.json) 的 `io.netty`、`org.apache.logging.log4j`、`org.slf4j` 依赖，排除名称含 `native-` 的平台包。同组其他版本的这部分 JAR 顺序和 SHA-1 一致。第一轮未加入客户端、其他游戏依赖或采集元数据。

```java
import io.netty.buffer.Unpooled;
import io.netty.util.internal.logging.InternalLoggerFactory;

public class NetProbe {
    public static void main(String[] args) {
        System.out.println(InternalLoggerFactory.getInstance(NetProbe.class).getClass());
        var b = Unpooled.buffer(4);
        try { System.out.println(b.writeInt(42).readInt()); }
        finally { b.release(); }
    }
}
```

在 Linux 上用同一 GraalVM JDK 编译和运行。每组使用独立目录，`CP` 包含当前目录和该组按清单顺序列出的 JAR。以下对照命令以 26.2 为例，其他两组替换文件名中的版本号。

```sh
javac -proc:none -cp "$CP" NetProbe.java
java -cp "$CP" NetProbe
native-image -J-Xmx3g --parallelism=5 -Ob -cp "$CP" -o baseline NetProbe
native-image -J-Xmx3g --parallelism=5 -Ob \
  --exclude-config '.*netty-codec-http-4\.2\.15\.Final\.jar' \
  'META-INF/native-image/io\.netty/netty-codec-http/native-image\.properties' \
  -cp "$CP" -o control NetProbe
./control
```

三组均在普通 JVM 中输出 42，默认构建均在分析阶段发现镜像堆包含应在运行时初始化的 `org.apache.logging.slf4j.Log4jLogger`。对应 HTTP 模块都要求在构建期初始化整个 `io.netty` 包。详见 [Native Image 类初始化](https://www.graalvm.org/jdk25.6/reference-manual/native-image/optimizations-and-performance/ClassInitialization/)。

只排除 HTTP 模块这一份配置后，三组均可生成可执行文件。运行结果有区别。

| 实测清单 | Netty HTTP / Log4j | 不含 Agent 元数据的原生程序 |
| --- | --- | --- |
| 1.21.9 | 4.1.118.Final / 2.24.1 | Log4j 报格式错误，随后 Netty 找不到 `AbstractByteBufAllocator.toLeakAwareBuffer`，退出码 1。 |
| 1.21.11 | 4.2.7.Final / 2.25.2 | 输出 42，退出码 0。 |
| 26.2 | 4.2.15.Final / 2.26.0 | 输出 42，退出码 0。 |

再对 1.21.9 组运行 `java -agentlib:native-image-agent=config-output-dir=netmeta -cp "$CP" NetProbe`，保留上述排除项并在构建时增加 `-H:ConfigurationFileDirectories=netmeta`。原生程序输出 42，退出码 0，只观察到 `Unsafe` 弃用警告。此结果说明[采集元数据](https://www.graalvm.org/jdk25.6/reference-manual/native-image/metadata/)对该测试的运行结果有影响。实际客户端还需覆盖渲染、联网和世界加载等路径。

ZML 已把以上三组与 4.2.16.Final、4.2.19.Final 一并纳入兼容处理。仅在同时有 `log4j-slf4j2-impl` 时排除该配置。`offline_nativeImageNetty` 覆盖了五个版本、有无日志桥接包及两个未列入的相邻版本。

修改后在 GraalVM JDK 25 上对三组依赖分别运行 Agent，使用 ZML 的 `prepareCompilerInputs` 和 `compilerArguments` 生成构建参数，将入口指定为 `NetProbe`。三个独立原生程序都输出 42 并以 0 退出。该测试验证了 Netty 缓冲区读写以及构建配置匹配，未运行这三组依赖对应的完整游戏。

### 原版客户端入口测试

在 Linux x86-64 临时目录中按 Mojang 清单核对原版客户端与 Linux 依赖的 SHA-1，不加载模组或加载器。先用 `native-image-agent` 运行 `net.minecraft.client.main.Main`，仅提供版本、游戏目录、资源目录和资源索引参数，不提供账号。再用 ZML 的编译输入处理和参数生成代码，以 `-Ob` 构建独立可执行文件并传入同样的游戏参数。

这是独立的入口测试。正式启动器要求账号验证成功且采集进程正常退出，不能用此次异常退出生成的元数据发布镜像。本次测试未写入 ZML 镜像缓存，没有验证图形初始化、主菜单、世界或共享库。

| MC | Oracle GraalVM JDK | 编译堆上限参数 | 结果 |
| --- | --- | --- | --- |
| 26.4.1 | 25.0.5.1 | `-J-Xmx9g` | 生成 83.44 MiB 的可执行文件。JVM 和原生程序均在 `Main.java:125` 因缺少 `accessToken` 退出，退出码 251。 |
| 1.21.1 | 21.0.12 | `-J-Xmx14g` | 生成 118.69 MiB 的可执行文件。JVM 和原生程序均在 `Main.main(SourceFile:100)` 因缺少 `accessToken` 退出，退出码 1。 |
| 1.21.1 | 25.0.5.1 | `-J-Xmx9g` | 编译器静态分析时出现 `OutOfMemoryError: Java heap space`，没有生成可执行文件。 |

1.21.1 两次构建同时改变了 JDK 版本和编译堆上限，无法据此判定 JDK 25 不兼容，也无法推断最低内存需求。表中的大小仅统计主可执行文件，不含旁边的共享库。两版原版都没有使用本次新增的三个 Netty HTTP 版本，新增规则由上面的独立测试覆盖。

### 使用微软账号的原版实测

2026-12-26 在 Linux x86-64 上复测。测试程序调用 ZML 的账号刷新与权益校验、`Version::prepareLaunch`、`NativeImagePlan` 和进程 Runner，使用隔离的游戏目录与镜像缓存。测试对象为原版客户端和独立可执行文件，未测试 ZML Host 共享库。使用 Xvfb、Mesa llvmpipe 和 OpenGL 4.6 软件渲染。26.4.1 在默认 GLX 下无法创建窗口，仅在测试环境设置 `SDL_VIDEO_FORCE_EGL=1` 后成功。

旧镜像只采集过参数错误路径。传入已验证账号后，1.21.1 报 `NoClassDefFoundError`，26.4.1 找不到 JNA 的 `libjnidispatch.so`。两者都未到达主菜单。

两版均重新使用 GraalVM 的 `java` 加载采集 Agent，进入主菜单，新建并进入单人世界，移动、保存并返回主菜单，随后正常退出（退出码 0）。已核对游戏画面、玩家加入记录和测试存档。**这些操作发生在 JVM 采集阶段。** 之后按 ZML 生成的 classpath 和兼容参数构建独立程序，使用 `-Ob` 快速编译，并限制构建器的线程数和内存。

| 原版客户端 | Oracle GraalVM JDK | 主程序大小 | 已验证账号启动新镜像 |
| --- | --- | ---: | --- |
| 1.21.1 | 21.0.12 | 133.89 MiB | 初始化认证库时退出，退出码 255。未进主菜单或世界。 |
| 26.4.1 | 25.0.5.1 | 114.06 MiB | 加载 OpenGL 时退出，退出码 253。未进主菜单或世界。 |

- 1.21.1 的 `HttpAuthenticationService.constantURL` 创建 HTTPS 地址时抛出 `MalformedURLException`，明确提示构建时未启用 HTTPS。此前 ZML 已验证微软账号与游戏权益。
- 26.4.1 的日志先出现 `UnsupportedFeatureError`，LWJGL 尝试动态定义 `org.lwjgl.system.JNIBindingsImpl`。随后 `org.lwjgl.system.JNI` 初始化失败，崩溃报告显示 `GL.create` 找不到 OpenGL 上下文管理 API。另有 OSHI 读取硬件信息时缺少 `Windows-1252` 字符集的错误。相同虚拟显示器和 EGL 设置下，JVM 采集可以正常渲染。

### 临时构建对照

以下改动仅用于隔离目录中的对照镜像，未改变启动器默认参数，也未修改原始 JAR。

- 1.21.1 加入 `--enable-url-protocols=https` 后，通过认证库初始化，随后因找不到 `minecraft:shaders/core/blit_screen.json` 而退出。
- 26.4.1 加入 HTTPS 和 `-H:+AddAllCharsets`，并沿用 ZML 为 FML 13 准备的 LWJGL 基础版 `JNI.class` 和 `Upcalls.class`。程序成功初始化 OpenGL 4.6，随后无法读取 `minecraft:shaders/core/gui.vsh`，导致 `minecraft:pipeline/gui_default` 加载失败。日志还提示 `assets/.mcassetsroot` 和 `data/.mcassetsroot` 使用了非预期的 `resource:` URL。此轮同时改变了多项参数，无法单独判断每项的效果。

已在各自的原版客户端 JAR 中核对到上述两个着色器文件。两份 Agent 资源元数据都包含 `.mcassetsroot`，但没有直接列出对应着色器文件。

保留各自的上述改动，再加上 `-H:IncludeResources=^(assets|data)/.*` 后，两个独立原生程序均进入主菜单，能列出 JVM 采集阶段创建的单人测试世界。选择该世界后结果如下。

| 原版客户端 | 进入世界 | 观察到的结果 |
| --- | --- | --- |
| 1.21.1 | 否 | 内置服务器初始化 `WorldLoadFinishedEvent` 时抛出 `InternalError: Flight Recorder is not supported on this VM`。再加 `--enable-monitoring=jfr` 构建后，两次选择世界均以 99 退出，复测捕获到 `Fatal error reported via JNI: Could not allocate library name`。尚未定位具体库。 |
| 26.4.1 | 是，随后崩溃 | 日志确认玩家加入，画面显示地形、生命值和快捷栏，向前移动后视角位置变化。生成区块时，`MonomorphicDelegateTemplate.create` 尝试动态定义 `$MonomorphicDelegate$PolymorphicUpscaler`，触发 `UnsupportedFeatureError`。未能正常保存退出。 |

1.21.1 的原生菜单显示 `Modded`，测试未加载第三方模组或加载器。26.4.1 还报告了 `MinecraftProfileTexture` 的反射实例化未注册。上述测试未验证原生程序新建世界、长期游玩或多人联机。

## 加载器与下一步验证

[当前代码](../src/GameRunner/NativeImagePlan.cpp)只对入口为 `net.neoforged.fml.startup.Client` 且含 `loader-13.*.jar` 的实例启用专门的运行时类加载和类保留设置。[GraalVM 运行时类加载](https://www.graalvm.org/dev/reference-manual/native-image/runtime-class-loading/)仍属实验功能，静态分析可能移除动态代码需要的方法和字段。应检查工具链是否实际支持相关参数。

[项目此前的测试](NativeImage.md#验证范围)中，26.4 + NeoForge 26.4.0.0-beta + FML 13 在 Linux 的 ZML Host 中完成了离屏窗口初始化和 CoreMod 转换，进入游戏主方法后停在账号参数检查。模组目录为空。该结果不能外推到 FML 12、Forge、[Fabric 的 Knot 和 Mixin](https://github.com/FabricMC/fabric-loader/blob/master/src/main/java/net/fabricmc/loader/impl/launch/knot/KnotClassDelegate.java)、第三方模组或 Windows。

下一步应排查 1.21.1 加载世界时的 JNI 错误和 26.4.1 地形生成时的动态类定义，分别验证新建世界、生成新区块、保存退出和再次进入。ZML Host 共享库、空加载器和单个 Mixin 模组应分别验证。
