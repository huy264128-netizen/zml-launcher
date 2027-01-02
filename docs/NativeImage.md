# GraalVM Native Image 启动（实验性）

在首页双击目标实例，打开 **实例管理 → 启动设置**，勾选 **使用 GraalVM 启动（实验性）**，点击 **保存启动设置**。直接点击 **启动游戏** 也会先保存。

每个实例独立保存 `zml/config.json` 中的 `useGraalVM`，默认关闭。旧版 `launcher.json` 中的全局开关不再生效。取消勾选后恢复普通 JVM 启动，保留已构建的镜像。

每次启动时，ZML 按当前实例和游戏目录的 `launchMode` 检查镜像。只有已发布的镜像与当前输入匹配且通过文件校验，才会直接运行。否则自动进入**首次启动模式**，无需手动切换。首次启动模式会在游戏中采集数据，正常退出后再编译。取消、异常退出或构建失败都不会标记为已完成，下次启动时会重新检查。

如果需要采集但找不到 GraalVM 工具链，本次启动会失败并提示缺少的工具。添加兼容的 GraalVM 后，再次点击 **启动游戏** 即可重试。

| 运行方式 | 首次采集并构建 | 后续运行 |
| --- | --- | --- |
| 标准启动（`process`） | 用 GraalVM 的 Java 运行游戏，退出后编译可执行文件 | 直接启动本机程序 |
| ZML Host（`jni`） | 在 ZML Host 中通过 JNI 运行 GraalVM，退出后编译共享库 | 在新的 ZML Host 进程中加载本机共享库并调用 `run_main` |

## 使用步骤

1. 准备满足游戏 Java 版本和 CPU 架构要求的 GraalVM，安装对应平台的 [Native Image 编译工具链](https://www.graalvm.org/latest/reference-manual/native-image/)。需要构建时，ZML [自动寻找](JvmScanner.md)同时提供 `native-image` 和 `native-image-agent` 的安装。若未找到，可在“设置 → Java 运行时”中添加安装目录。自动匹配不会覆盖实例的 Java 选择。
2. 开启此功能后，使用已验证的微软账号照常启动游戏。首次运行时尽可能使用需要的功能，例如进入世界、打开背包和加载资源包。[采集 Agent](https://www.graalvm.org/reference-manual/native-image/Agent/) 只能观察本次执行经过的路径。
3. 在游戏内正常退出。退出码为零且有采集结果时，启动器进入编译阶段。“游戏日志”中显示编译输出。构建可能耗时较长并占用大量内存。点击“停止”会取消当前任务，保留上次成功构建的镜像。
4. 下次点击同一个“启动游戏”按钮。镜像校验通过后直接运行，缺失、损坏或输入变化时会自动重新采集并构建。不同实例和两种进程方式的镜像相互独立。

后续运行已有镜像无需 Java，仍需有效的微软账号、游戏权益和本地游戏文件。ZML 会重新准备本次游戏参数、资源和 natives，把新的目录和账号参数交给原生程序。运行时传递 `-D` 系统属性和 `-Xms`、`-Xmx`、`-Xss`，其余 JVM 选项仅在采集时使用。ZML 将原始 JAR 的有序绝对路径写入运行时属性 `java.class.path`，供加载器枚举磁盘依赖。安装缺失版本时，加载器处理器仍可能需要 Java。

## 本地文件和失效规则

- 镜像保存在启动器配置目录下的 `native-images/<实例实际路径的 SHA-256>/process` 或 `shared`。当前版本由 `current.json` 指向。原生程序、采集元数据和构建路径只供本机使用，请勿随整合包分发。
- ZML 从最终 JVM 参数提取有序 classpath，使用参数文件传给编译器。构建命令和镜像清单不包含游戏参数、登录令牌或本次临时 natives 路径。独立进程运行时的命令行可见性见 [账号数据与隐私](Privacy.md)。
- 同一实例的同一种镜像在构建或运行时加锁。每次构建使用独立暂存目录，校验产物和输入后原子切换清单。失败或取消不会覆盖上一次成功的镜像。
- 重新启动时，ZML 校验系统、架构、版本 ID、主类、有序 classpath 的路径和内容、实例 `mods` 顶层 JAR 及镜像文件的 SHA-256。游戏日志会说明复用或重新构建的原因。登录失败、依赖不可读、镜像目录被占用或缺少构建工具时会给出错误，避免意外启动其他模式。
- 加载器配置、影响字节码转换的参数和 GraalVM 工具链本身的变化不会触发自动重建。构建使用明确列出的 classpath 文件，不支持目录或通配符，也不会提前执行 Mixin 转换或把任意动态加载的模组自动编入镜像。

## 编译阶段的兼容处理

如果游戏正常退出后出现 `ClassFormatError: Illegal class name "org/joml/package-info"`，问题出在编译器读取 JOML 的包注解时。JOML 1.10.9 的三个 `package-info.class` 使用 class 文件版本 46，触发了 [HotSpot 对旧类名的检查](https://github.com/openjdk/jdk25u/blob/master/src/hotspot/share/classfile/classFileParser.cpp#L4389-L4422)。ZML 仅将这些版本为 46 的包描述复制到构建目录，将副本的版本改为 49，并让编译器在原 JAR 之前读取它们。采集和文件校验仍使用原 JAR，无需删除或替换游戏依赖。

**直接修改 class 版本号是不得已的临时兼容措施。** 修改版本号会改变 JVM 的校验规则。我们用 `javap -v` 核对过原版 JOML 1.10.9 的这三个包描述，均无字段和方法，只携带包注解等元数据。此做法不得推广到普通类。当前实现按 JAR 文件名、条目路径和 class 文件头匹配，无法保证同名重打包文件的内容一致。待受影响的游戏版本能直接使用原始依赖构建镜像并通过回归测试后，移除此处理。

当 `netty-codec-http` 与 `log4j-slf4j2-impl` 同时存在，且 HTTP 模块为 4.1.118.Final、4.2.7.Final、4.2.15.Final、4.2.16.Final 或 4.2.19.Final 时，ZML 使用 [`--exclude-config`](https://www.graalvm.org/latest/reference-manual/native-image/overview/Options/) 跳过该 HTTP 模块的 `native-image.properties`，避免构建期初始化整个 Netty 并将 `Log4jLogger` 存入镜像堆。其他模块和采集配置仍然生效。4.1.118.Final 的[最小复现](GraalVMCompatibility.md#netty-最小复现)还需要采集运行时反射信息。

GraalVM JDK 25 起，ZML 省略已弃用的 `--no-fallback`。旧日志中的这条警告本身不会导致上述异常。

### NeoForge 客户端

对于主类为 `net.neoforged.fml.startup.Client`、classpath 包含 `loader-13.*.jar` 的 FML 13 客户端，ZML 启用以下兼容处理并更新构建指纹。旧镜像会在下次启动时重新采集和构建。镜像校验通过只表示文件完整且构建输入匹配。

- 对于 `lwjgl-3.4.3-mojang.jar`，编译时优先使用该 JAR 基础目录中的 `JNI.class` 和 `Upcalls.class`，避开 Java 25 版本动态生成的 FFM 绑定。原始 JAR 不变。
- FML 在生产环境下需要从磁盘加载打过补丁的客户端。编译时排除原版客户端的四个资源标记，防止 FML 将镜像内的资源识别为开发环境。
- 模块可见性在编译时确定。若启动参数中声明了向 `ALL-UNNAMED` 开放 `java.base/java.lang.invoke`、导出 `java.base/jdk.internal.misc`，或向 `java.naming` 导出 `jdk.naming.dns/com.sun.jndi.dns`，ZML 会将对应参数传给编译器并纳入镜像指纹。其他模块参数仍只用于采集。
- 构建器需要支持实验性的 [运行时类加载](https://www.graalvm.org/dev/reference-manual/native-image/runtime-class-loading/) 和 JNI 注册回退。ZML 用 `-H:Preserve` 保留 CoreMod、Mixin 和游戏入口依赖的部分 JDK 及库包，减少运行时缺少方法或字段的问题。此设置会增加构建内存和镜像体积，因此采用 `-Ob` 快速构建。运行时加载的类仍可能引用已被裁剪的代码。

## 验证范围

Linux x64 的[原版客户端入口测试](GraalVMCompatibility.md#原版客户端入口测试)已分别用 GraalVM JDK 21 和 25 编译并运行 Minecraft 1.21.1 和 26.4.1 的独立可执行文件。两者都在缺少 `accessToken` 时退出，位置与 JVM 一致。此次仅验证参数解析，未发布镜像或进入主菜单。

Linux x64 已用 GraalVM Community JDK 25 和临时 Java 测试程序验证两种采集、两种编译产物及后续原生运行。另用 Oracle GraalVM JDK 25 和 Minecraft 26.3 原版依赖验证了 JOML 测试程序的采集、编译和原生运行，并在没有游戏采集数据的情况下编译了原版主类。

Linux x64 使用 Oracle GraalVM 25.0.5.1、Minecraft 26.4、NeoForge 26.4.0.0-beta、FML 13.0.0 和 LWJGL 3.4.3 测试了共享库。复用该实例的采集元数据，在临时目录通过 ZML Host 运行正式客户端入口。空模组目录下，FML 发现 2 个早期服务 JAR（共扫描 94 个），SDL 离屏 OpenGL 窗口初始化成功，识别了补丁客户端和 NeoForge，完成 CoreMod 加载并执行了转换后的 `net.minecraft.client.main.Main.main`。该测试未传入账号，按预期停在 `Main.java:121` 的 `accessToken` 参数检查处。此轮共享库约 487 MiB，编译峰值常驻内存约 15.6 GiB。

随后[使用微软账号的原版实测](GraalVMCompatibility.md#使用微软账号的原版实测)确认，1.21.1 和 26.4.1 在 JVM 采集阶段均能进入主菜单和单人世界并正常保存退出。按当前 ZML 兼容参数编译的独立原生程序均在主菜单前退出，分别遇到 HTTPS 协议和 OpenGL 初始化问题。

另用[临时构建参数](GraalVMCompatibility.md#临时构建对照)验证，两个原生程序均能进入主菜单。1.21.1 在加载世界时失败，26.4.1 能进入世界并移动，随后在生成区块时崩溃。这些实验参数未应用到启动器。真实显示器、第三方模组、NeoForge 独立可执行文件及 Windows 实机兼容性仍未验证。遇到兼容性问题时可取消勾选“使用 GraalVM 启动”。

```sh
cmake -S tests/offline -B build/offline-tests
cmake --build build/offline-tests -j2
ZML_GRAALVM_HOME=/path/to/graalvm ctest --test-dir build/offline-tests -R nativeImage --output-on-failure
```

未设置 `ZML_GRAALVM_HOME` 时跳过需要真实编译器的往返测试。测试使用本机回环认证模拟服务，仅启动临时测试类。
