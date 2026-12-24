# ZML Launcher

**Unofficial launcher for Minecraft: Java Edition. Mojang and Microsoft do not approve, endorse, or associate with this project.**

ZML Launcher（ZML）是一个开源的 Minecraft Java 版桌面启动器，使用 C++23 和 Qt 6 Widgets 开发，由 [huy264128-netizen](https://github.com/huy264128-netizen) 维护。

ZML 按实例管理游戏。你可以把日常玩的生存档和测试中的整合包分开，为每个实例单独选择模组、Java 和启动参数。

[功能取舍](#为什么我们不这么做) · [快速开始](#快速开始) · [从源码构建](#从源码构建) · [反馈与文档](#反馈与文档)

> **项目仍在开发中。** 启动游戏需要有效的微软登录会话、Java 版游戏权益和玩家档案。微软 OAuth 已在 Linux 上实测，后续 Xbox 和 Minecraft 服务流程仅通过本地模拟测试。AppID 是否获批尚未确认，进入游戏世界和 Windows 实机运行仍待验证。

## 为什么我们不这么做

> **我们考虑的问题是功能集成到我们的启动器上以后能否做到1+1>2。**

**Q　为什么不内置「一键联机」，让我和朋友直接开房？**

**A**　我们认为，单纯把组网工具搬进启动器毫无意义。如果你和朋友建房、邀请、连接的步骤都没变，这样做就只换了个入口。

**Q　为什么不支持盗版玩家？**

**A**　我们要遵守 [Minecraft EULA](https://www.minecraft.net/en-us/eula)，也不愿让项目和维护者因支持盗版启动而承担法律风险。

**Q　既然电脑上已经装了基岩版，为什么不顺手加个启动按钮？**

**A**　基岩版用不上 ZML 为 Java 版提供的运行环境管理、加载器安装和模组依赖检查。只加一个打开游戏的按钮，和桌面快捷方式没什么区别。

**Q　装整合包时总有几个模组下不下来，为什么不把所有模组都放到镜像站？**

**A**　玩家能免费下载，不代表我们有权转载。比如 [CurseForge 允许作者关闭第三方分发](https://support.curseforge.com/support/solutions/articles/9000207877)。没有获得再分发许可，我们就不会把模组上传到镜像站。

**Q　我只想让几个版本共用一套资源包，为什么不让我关掉版本隔离？**

**A**　关掉隔离后，几个版本会连模组、配置和存档一起共用。你给测试实例换了一个模组，平时玩的实例就可能启动不了。我们希望每次改动只影响你选中的实例，所以保留了独立的运行目录。

**Q　为什么把便携版拷到另一台电脑后还得重新登录？**

**A**　如果拷走一个目录就能免登录，拿到这份副本的其他人也可能用上你的账号。所以我们只把微软刷新令牌保存在系统钥匙串里，即使钥匙串不可用，也不会把令牌明文写进配置文件。

## 快速开始

1. 在[首次设置](docs/LauncherSettings.md)中选择已有的 `.minecraft` 或新建游戏目录，扫描本机 Java。可管理多个游戏目录、首选 Java 和默认账号。
2. 在[实例管理](docs/InstanceManagement.md)中新建实例，选择游戏版本和可选的加载器，点击「创建并安装」。也可以[导入 Modrinth 整合包](docs/InstanceManagement.md#导入-modrinth-整合包)。实际进度见「首页 → 下载管理」，顶部的「下载预览」使用演示数据。
3. 在首页双击实例，打开「启动设置」，通过系统浏览器登录微软账号。验证通过后，确认 Java 和运行目录，再点「启动游戏」。

| 使用场景 | 开发版说明 |
| --- | --- |
| [安装游戏](docs/GameInstaller.md) | 原版或单个加载器。可选 Forge、NeoForge、Fabric、LiteLoader、Rift、CleanroomLoader 和 OptiFine。OptiFine 需提供可信的本地安装包。各加载器实机兼容性待验证。 |
| [管理模组](docs/InstalledMods.md) | 在「实例管理 → 模组管理」搜索已安装的 JAR，拖入本地文件，批量启用、禁用或卸载。 |
| [安装模组](docs/ModSource.md) | 「资源下载」按 Fabric、Forge 或 NeoForge 实例筛选 Modrinth 模组，解析此次安装声明的前置依赖。 |
| [加入服务器](docs/LauncherSettings.md#服务器收藏) | 本地收藏服务器地址。支持多人 Quick Play 的版本可用所选实例「启动并加入」。 |
| [启动诊断](docs/LauncherSettings.md#本地启动诊断) | 本机分析日志、校验版本文件，确认后修复依赖。可选的 [AI 助手](docs/Agent.md)需要自行配置模型，对话和只读查询结果会发给所选服务。 |
| [运行监控](docs/JniGameRunner.md) | 默认使用独立 JVM。切换到 JNI 独立宿主并关闭 GraalVM，可查看堆内存和垃圾回收情况。线程快照需要 JVM 支持 JVMTI。 |
| [GraalVM 实验模式](docs/NativeImage.md) | 在顶部勾选「使用 GraalVM 启动」。首次采集、正常退出后编译原生程序或共享库，后续自动复用或重新构建。仅用 Java 测试程序验证过，真实游戏兼容性和帧率收益待验证。 |

## 从源码构建

Linux 构建需要 CMake 3.20+、支持 C++23 的编译器、Qt 6.9+（含 Concurrent、NetworkAuth 和 Widgets）、Qt6Keychain、LibArchive 和 JDK 17+（含 JNI 头文件和 `javac`）。运行游戏时使用该版本要求的 Java。

```sh
cmake -S . -B build
cmake --build build -j2
./build/zml
```

[文件下载](docs/DownloadManager.md)使用 aria2。Linux 下如未安装，可先通过系统包管理器安装。Windows x64 交叉编译和便携 ZIP 打包见 [Windows 构建说明](docs/WindowsBuild.md)。

## 反馈与文档

欢迎在 [Issues](https://github.com/huy264128-netizen/zml-launcher/issues) 描述你遇到的问题、现在的做法，以及希望 ZML 帮你省掉的步骤。报告故障时请附游戏版本、加载器、Java 版本和复现步骤，先从日志中移除账号信息、令牌和授权回调地址。

- [实例分组](docs/InstanceNodes.md) · [Java 自动匹配](docs/JvmScanner.md) · [JVM 参数](docs/JvmArgs.md) · [登录与启动](docs/OfflineLaunch.md)
- [账号数据与隐私](docs/Privacy.md) · [微软 OAuth 与手动测试](docs/OAuth.md) · [Mojang AppID 审核准备](docs/MojangReview.md) · [开发进度](TODO.md)

问答选题参考了 [HMCL 的联机说明](https://docs.hmcl.net/multiplayer/feedback.html)、[PCL 的常见反馈](https://github.com/Meloong-Git/PCL/discussions/1930)、Prism Launcher 社区关于[模组下载限制](https://github.com/PrismLauncher/PrismLauncher/issues/599)和[实例共用目录](https://github.com/PrismLauncher/PrismLauncher/issues/422)的讨论，以及 HMCL 社区关于[登录凭据保护](https://github.com/HMCL-dev/HMCL/issues/6483)的讨论。

## Sign-in and game ownership

ZML Launcher manages local instances and downloads game files to the player's device. It does not bundle the game. Sign-in opens Microsoft's website in the system browser. The [authentication code](src/Account/OAuth.cpp) uses OAuth with PKCE, exchanges Xbox Live and XSTS credentials for a game token, checks Java Edition entitlements and retrieves the player's profile.

The [launch controller](src/GameRunner/OfflineLaunchController.cpp) checks the verified session before every JVM or native launch. Local usernames cannot unlock gameplay. Refresh tokens are stored in the system keychain. [Local integration tests](tests/offline/OfflineTest.cpp) use mock services and a Java test fixture. Live Minecraft Services access remains unverified.

## 游戏文件与许可证

原版安装以 Mojang 的版本清单为入口，在用户设备上下载所需文件。发布包仅分发启动器及其依赖和对应源码，游戏客户端、资源和已安装实例应留在用户本地。使用游戏须遵守 [Minecraft EULA](https://www.minecraft.net/en-us/eula) 和 [Minecraft Usage Guidelines](https://www.minecraft.net/en-us/usage-guidelines)。

ZML Launcher 采用 GPL-3.0-only。第三方依赖沿用各自许可证，详见 [LICENSE](LICENSE) 和 Windows 发布包中的第三方声明。
