# GraalVM Native Image 启动（实验性）

在首页双击目标实例，打开底部的 **启动设置**，勾选 **使用 GraalVM 启动（实验性）**，点击 **保存启动设置**。直接点击 **启动游戏** 也会先保存。

每个实例独立保存 `zml/config.json` 中的 `useGraalVM`，默认关闭。旧版 `launcher.json` 中的全局开关不再生效。取消勾选后恢复普通 JVM 启动，保留已构建的镜像。

每次启动时，ZML 按当前实例和游戏目录的 `launchMode` 检查镜像。只有已发布的镜像与当前输入匹配且通过文件校验，才会直接运行。否则自动进入**首次启动模式**，无需手动切换。首次启动模式会在游戏中采集数据，正常退出后再编译。取消、异常退出或构建失败都不会标记为已完成，下次启动时会重新检查。

如果需要采集但找不到 GraalVM 工具链，本次启动会失败并提示缺少的工具。添加兼容的 GraalVM 后，再次点击 **启动游戏** 即可重试。

| 运行方式 | 首次采集并构建 | 后续运行 |
| --- | --- | --- |
| 独立 JVM（`process`） | 用 GraalVM 的 Java 运行游戏，退出后编译可执行文件 | 直接启动本机程序 |
| JNI 独立宿主（`jni`） | 在独立 ZML 宿主中通过 JNI 运行 GraalVM，退出后编译共享库 | 在新的 ZML 宿主中加载本机共享库并调用 `run_main` |

## 使用步骤

1. 准备满足游戏 Java 版本和 CPU 架构要求的 GraalVM，安装对应平台的 [Native Image 编译工具链](https://www.graalvm.org/latest/reference-manual/native-image/)。需要构建时，ZML [自动寻找](JvmScanner.md)同时提供 `native-image` 和 `native-image-agent` 的安装。若未找到，可在“设置 → Java 运行时”中添加安装目录。自动匹配不会覆盖实例的 Java 选择。
2. 开启此功能后，使用已验证的微软账号照常启动游戏。首次运行时尽可能使用需要的功能，例如进入世界、打开背包和加载资源包。[采集 Agent](https://www.graalvm.org/reference-manual/native-image/Agent/) 只能观察本次执行经过的路径。
3. 在游戏内正常退出。退出码为零且有采集结果时，启动器进入编译阶段。“游戏日志”中显示编译输出。构建可能耗时较长并占用大量内存。点击“停止”会取消当前任务，保留上次成功构建的镜像。
4. 下次点击同一个“启动游戏”按钮。镜像校验通过后直接运行，缺失、损坏或输入变化时会自动重新采集并构建。不同实例和两种进程方式的镜像相互独立。

后续运行已有镜像无需 Java，仍需有效的微软账号、游戏权益和本地游戏文件。ZML 会重新准备本次游戏参数、资源和 natives，把新的目录和账号参数交给原生程序。运行时传递 `-D` 系统属性（classpath 除外）和 `-Xms`、`-Xmx`、`-Xss`，其余 JVM 选项仅在采集时使用。安装缺失版本时，加载器处理器仍可能需要 Java。

## 本地文件和失效规则

- 镜像保存在启动器配置目录下的 `native-images/<实例实际路径的 SHA-256>/process` 或 `shared`。当前版本由 `current.json` 指向。原生程序、采集元数据和构建路径只供本机使用，请勿随整合包分发。
- ZML 从最终 JVM 参数提取有序 classpath，使用参数文件传给编译器。构建命令和镜像清单不包含游戏参数、登录令牌或本次临时 natives 路径。独立进程运行时的命令行可见性见 [账号数据与隐私](Privacy.md)。
- 同一实例的同一种镜像在构建或运行时加锁。每次构建使用独立暂存目录，校验产物和输入后原子切换清单。失败或取消不会覆盖上一次成功的镜像。
- 重新启动时，ZML 校验系统、架构、版本 ID、主类、有序 classpath 的路径和内容、实例 `mods` 顶层 JAR 及镜像文件的 SHA-256。游戏日志会说明复用或重新构建的原因。登录失败、依赖不可读、镜像目录被占用或缺少构建工具时会给出错误，避免意外启动其他模式。
- 加载器配置、影响字节码转换的参数和 GraalVM 工具链本身的变化不会触发自动重建。构建使用明确列出的 classpath 文件，不支持目录或通配符，也不会提前执行 Mixin 转换或把任意动态加载的模组自动编入镜像。

## 验证范围

Linux x64 已用 GraalVM Community JDK 25 和临时 Java 测试程序验证两种采集、两种编译产物及后续原生运行。真实 Minecraft、LWJGL、不同加载器及 Windows 实机兼容性尚未验证。即使编译成功，未覆盖的反射、JNI、动态类定义或资源访问仍可能在运行时失败。遇到兼容性问题时可取消勾选“使用 GraalVM 启动”。

```sh
cmake -S tests/offline -B build/offline-tests
cmake --build build/offline-tests -j2
ZML_GRAALVM_HOME=/path/to/graalvm ctest --test-dir build/offline-tests -R nativeImage --output-on-failure
```

未设置 `ZML_GRAALVM_HOME` 时跳过需要真实编译器的往返测试。测试使用本机回环认证模拟服务，仅启动临时测试类。
