# ZML Launcher

**Unofficial launcher for Minecraft: Java Edition. Mojang and Microsoft do not approve, endorse, or associate with this project.**

ZML Launcher（ZML）是一个采用 [GPL-3.0-only](LICENSE) 开源许可证的 Minecraft Java 版桌面启动器，使用 C++23 和 Qt 6 Widgets 开发，由 [huy264128-netizen](https://github.com/huy264128-netizen) 维护。

ZML 按实例管理游戏。你可以把日常玩的生存档和测试中的整合包分开，为每个实例单独选择模组、Java 和启动参数。

[常见问题](#常见问题) · [快速开始](#快速开始) · [从源码构建](#从源码构建) · [反馈与文档](#反馈与文档)

> **项目仍在开发中。** 启动游戏需要有效的微软登录会话、Java 版游戏权益和玩家档案。Linux 上已用[已保存的微软账号](docs/OfflineLaunch.md#真实账号验证)实测登录刷新、Xbox 和 Minecraft 服务验证，以及原版 26.3 单人世界的保存与重载。AppID 审批状态和 Windows 实机运行仍待确认。

## 常见问题

**启动游戏需要什么账号？**

请使用拥有 Minecraft Java 版游戏权益和玩家档案的微软账号。ZML 在启动前验证登录状态和游戏权益。仅有本地用户名无法启动游戏。

**为什么换电脑后需要重新登录？**

微软刷新令牌保存在当前系统的钥匙串中。复制便携版目录不会带走登录凭据。钥匙串不可用时，启动器不会将令牌明文写入配置文件。

**不同实例能共用资源包吗？**

可以。相同的[资源包 ZIP](docs/Resources.md) 可通过共享库复用，各实例分别管理启用状态。每个实例使用独立的运行目录，存档、模组和配置互不影响。

**整合包里的文件为什么有时无法下载？**

文件可能已下架，或作者限制了第三方分发。[CurseForge 的分发设置](https://support.curseforge.com/support/solutions/articles/9000207877)允许作者关闭第三方下载。请核对缺失文件的项目页和版本。ZML 只使用获准的下载来源。

**可以联机吗？**

ZML 支持[服务器收藏和快速加入](docs/LauncherSettings.md#服务器收藏)。创建或托管服务器需要另行配置，启动器不提供组网服务。

**支持基岩版吗？**

ZML 只支持 Java 版。版本安装、Java 运行时、加载器和模组管理均针对 Java 版设计。

## 快速开始

1. 在[首次设置](docs/LauncherSettings.md)中选择已有的 `.minecraft` 或新建游戏目录，扫描本机 Java，或[安装兼容的 Java](docs/JavaRuntime.md)。可管理多个游戏目录、首选 Java 和默认账号。
2. 在首页点击[「新建实例」](docs/InstanceManagement.md)，选择游戏版本和可选的加载器，点击「创建并安装」。也可以导入 [Modrinth](docs/InstanceManagement.md#导入-modrinth-整合包) 或 [CurseForge](docs/Resources.md#导入-curseforge-整合包) 整合包。在顶栏[「下载中心」](docs/next-wave/03-download-center.md)查看进度。
3. 在首页双击实例，打开「启动与运行 → 启动设置 → 管理账号」，通过系统浏览器登录微软账号。验证通过后，返回首页确认账号、Java 和运行目录，再点「启动游戏」。

| 使用场景 | 开发版说明 |
| --- | --- |
| [迁移实例与备份存档](docs/InstanceLifecycle.md) | 「首页 → 复制、备份与存档」支持复制、ZML ZIP、Prism / MultiMC 迁移和单个世界管理。配置版本可比较和回滚，保留玩家进度。全量快照包含存档，可重新扫描磁盘查看外部改动。 |
| [安装游戏](docs/GameInstaller.md) | 原版或单个加载器。可选 Forge、NeoForge、Fabric、Quilt、LiteLoader、Rift、CleanroomLoader 和 OptiFine。OptiFine 需提供可信的本地安装包。各加载器实机兼容性待验证。 |
| [跨设备同步实例](docs/InstanceSync.md) | 在「首页 → 基本设置 → 云同步」绑定存储位置，预览存档、模组和版本清单差异，确认后按需传输。 |
| [管理模组](docs/InstalledMods.md) | 在「首页 → 模组管理」搜索已安装的 JAR，拖入本地文件，批量启用、禁用或卸载。 |
| [更新模组和整合包](docs/ModUpdates.md) | 在「模组管理 → 检查更新」选择 Modrinth 或 CurseForge 来源，预览依赖和文件变化，或撤销上次更新。 |
| [安装模组](docs/ModSource.md) | 「资源下载」按 Fabric、Quilt、Forge 或 NeoForge 实例筛选 Modrinth 或 CurseForge 模组，解析此次安装声明的前置依赖。 |
| [下载与管理资源](docs/Resources.md) | 首页的「资源包」「光影包」「数据包」「地图」各有独立标签，支持导入本地 ZIP。可在[镜像源](docs/LauncherSettings.md#镜像源)中设置优先级及 CurseForge 官方 API Key。 |
| [管理皮肤](docs/PlayerServices.md#皮肤管理) | 在「设置 → 游戏账号」预览、另存、上传或恢复默认皮肤。真实账号已验证读取和预览，上传和重置仅通过模拟测试。 |
| [加入服务器](docs/LauncherSettings.md#服务器收藏) | 本地收藏地址，按需查询状态、版本、MOTD 和在线人数。支持多人 Quick Play 的版本可「启动并加入」。 |
| [更新启动器](docs/PlayerServices.md#更新启动器) | 在「设置 → 启动器更新」检查项目的 GitHub 稳定版。可选启动时检查，需有对应平台的发行包，校验后确认安装。 |
| [启动诊断](docs/LauncherSettings.md#本地启动诊断) | 本机分析日志、校验版本文件，确认后修复依赖。 |
| [AI 助手](docs/Agent.md) | 选择实例后默认启用诊断、模组和文件管理、复制与恢复、启停游戏及 JNI 监控等可用工具。结果会发给所选模型。敏感读取、联网和变更默认逐次询问，可在确认卡片上按类别自动批准，或在右上角更改本次对话的审批模式。 |
| [运行监控](docs/JniGameRunner.md) | 默认使用独立 JVM。切换到 JNI 独立宿主并关闭 GraalVM，可查看堆内存和垃圾回收情况。线程快照需要 JVM 支持 JVMTI。 |
| [GraalVM 实验模式](docs/NativeImage.md) | 在首页选择实例，打开「启动设置」，勾选「使用 GraalVM 启动」并保存。首次采集、正常退出后编译原生程序或共享库，后续自动复用或重新构建。仅用 Java 测试程序验证过，真实游戏兼容性和帧率收益待验证。 |

## 从源码构建

Linux 构建需要 CMake 3.20+、支持 C++23 的编译器、Qt 6.9+（含 Concurrent、NetworkAuth、Widgets 和 LinguistTools）、Qt6Keychain、LibArchive 和 JDK 17+（含 JNI 头文件和 `javac`）。运行游戏时使用该版本要求的 Java。

```sh
cmake -S . -B build
cmake --build build -j2
./build/zml
```

在「设置 → 常规 → 界面语言」选择跟随系统、简体中文或 English，保存后重启生效。英文翻译随程序内嵌。修改文案后运行 `cmake --build build --target update_translations`，用 Qt Linguist 编辑 [英文翻译](translations/zml_en.ts)，然后重新构建。详见[语言设置与翻译维护](docs/LauncherSettings.md#界面语言)。

[文件下载](docs/DownloadManager.md)使用 aria2。Linux 下如未安装，可先通过系统包管理器安装。Windows x64 交叉编译和便携 ZIP 打包见 [Windows 构建说明](docs/WindowsBuild.md)。

[自动构建与发行](docs/CI.md)介绍 GitHub Actions 的回归测试、Ubuntu 26.04、Arch Linux、Fedora 44、Rocky Linux 10 和 Windows 的 x64 发行包、校验方法和发行条件。

## 反馈与文档

欢迎在 [Issues](https://github.com/huy264128-netizen/zml-launcher/issues) 描述你遇到的问题、现在的做法，以及希望 ZML 帮你省掉的步骤。报告故障时请附游戏版本、加载器、Java 版本和复现步骤，先从日志中移除账号信息、令牌和授权回调地址。

- [实例分组](docs/InstanceNodes.md) · [Java 自动匹配](docs/JvmScanner.md) · [JVM 参数](docs/JvmArgs.md) · [登录与启动](docs/OfflineLaunch.md)
- [账号数据与隐私](docs/Privacy.md) · [微软 OAuth 与手动测试](docs/OAuth.md) · [Mojang AppID 审核准备](docs/MojangReview.md) · [开发进度](TODO.md)

## Sign-in and game ownership

ZML Launcher manages local instances and downloads game files to the player's device. It does not bundle the game. Sign-in opens Microsoft's website in the system browser. The [authentication code](src/Account/OAuth.cpp) uses OAuth with PKCE, exchanges Xbox Live and XSTS credentials for a game token, checks Java Edition entitlements and retrieves the player's profile.

The [launch controller](src/GameRunner/OfflineLaunchController.cpp) checks the verified session before every JVM or native launch. Local usernames cannot unlock gameplay. Refresh tokens are stored in the system keychain. [Local integration tests](tests/offline/OfflineTest.cpp) use mock services and a Java test fixture. [Linux testing with a saved account](docs/OfflineLaunch.md#真实账号验证) also covered token refresh, live service checks and launching a single-player world. AppID approval remains unconfirmed.

## 游戏文件与许可证

原版安装以 Mojang 的版本清单为入口，在用户设备上下载所需文件。发布包仅分发启动器及其依赖和对应源码，游戏客户端、资源和已安装实例应留在用户本地。使用游戏须遵守 [Minecraft EULA](https://www.minecraft.net/en-us/eula) 和 [Minecraft Usage Guidelines](https://www.minecraft.net/en-us/usage-guidelines)。

ZML Launcher 采用 GNU General Public License 第 3 版（GPL-3.0-only），与项目依赖的 Qt Network Authorization 模块的开源授权一致。详见 [GPLv3 许可证全文](LICENSE) 和 [Qt 官方许可说明](https://doc.qt.io/qt-6/licensing.html)。

第三方组件沿用各自的许可证，包括采用 [MIT 许可证的 MaoTL](include/MaoTL/LICENSE)。发行时提供项目许可证、对应源码及第三方许可信息。
