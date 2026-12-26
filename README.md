# ZML Launcher

## 特色功能

ZML 是一款开源的 Minecraft Java 版启动器。你可以尝试把游戏编译成本机程序，也可以在游戏运行时查看渲染线程的调用栈，让 AI 助手帮你排查卡顿。

### 把 Minecraft 编译成本机程序

开启 [GraalVM Native Image](docs/NativeImage.md) 后，第一次照常进游戏。正常退出后，ZML 会用这次运行采集的数据编译游戏。选「标准启动」会生成独立的可执行文件，选「ZML Host」则会生成由宿主直接加载的共享库。

**下次启动时，ZML 可以直接运行校验通过的编译产物，无需再启动 JVM。** 这是[实验功能](#要不要开启-graalvm)，部分版本会在启动或加载世界时崩溃。

### 游戏卡住时，看看渲染线程在干什么

[ZML Host](docs/JniGameRunner.md) 为每次游戏启动创建独立进程，通过 JNI 直接加载 JVM。关闭 GraalVM 后，打开「运行监控」就能看到最近 60 秒的堆内存曲线、垃圾回收次数和耗时。

卡顿时点「获取线程快照」，搜索 `Render thread`，就能查看那一刻渲染线程的状态和 Java 调用栈。也可以筛选 `BLOCKED`，看看哪些线程正在等锁。这个功能需要 JVM 支持 JVMTI，抓取时游戏可能短暂停顿。

### 让 AI 助手在游戏运行时帮你排查

在「设置 → AI 助手」配置模型，关闭 GraalVM，然后在「助手」里选中要玩的实例。试着依次发这三条消息。

> 这次用 ZML Host 启动，别改默认设置。
>
> 观察 5 秒，看看堆内存、垃圾回收次数和线程数怎么变。
>
> 现在有点卡，抓一份线程快照，帮我看看渲染线程在做什么。

[助手](docs/Agent.md#实例管理与运行监控)能实际启动游戏、采样和抓取调用栈。游戏已经闪退时，它也能从同一次运行的退出状态、日志和崩溃报告中提取摘要。**工具结果会发给你选择的模型**，读取敏感信息、联网和修改文件前默认会先征求你的同意。

### 给整合包留一条时间线

在「基本设置 → [实例自动化](docs/next-wave/05-instance-automation.md)」中，可以让 ZML 在安装、更新或禁用模组前自动保存配置。打开[配置时间线](docs/InstanceLifecycle.md#配置时间线)，选两个版本就能看出换了哪些模组，还能逐行对比小型文本配置。**回滚模组和设置时，今天的存档和截图照样保留。**

### 同一个世界，两台电脑都玩过怎么办？

ZML 可以在游戏正常退出后把存档[同步到自己的云存储](docs/CloudStorage.md)。[双向同步](docs/InstanceSync.md#差异与恢复)会对照上次同步的记录。如果两台电脑都改过同一个世界，本机进度会保留，云端进度另存为副本。传输中断后，已经传完并通过校验的数据块也能继续复用。

[快速开始](#快速开始) · [常见问题](#常见问题) · [启动与排错](#启动与排错) · [实例和资源管理](#实例和资源管理) · [从源码构建](#从源码构建) · [反馈与文档](#反馈与文档)

> **非官方 Minecraft Java 版启动器。** 本项目与 Mojang 或 Microsoft 无关联，未经其批准或背书。

## 快速开始

请准备一个拥有 Minecraft Java 版的微软账号。[为什么只支持正版？](#为什么只支持正版)

1. **选好游戏目录。** 首次打开 ZML，在[「设置 → 常规」](docs/LauncherSettings.md)选择已有的 `.minecraft`，或输入新目录的完整路径，点击「完成设置」。
2. **登录微软账号。** 打开「设置 → 游戏账号」，点击「登录微软账号」。在浏览器里完成授权，等 ZML 验证并保存账号。
3. **选择要玩的游戏。** ZML 把一套独立的游戏环境称为「实例」。每个实例都有自己的存档、模组和设置。回到首页后，按你的情况选一种方式。
   - **已有实例**，跳到第 4 步。
   - **从头开始**，点击[「新建实例」](docs/InstanceManagement.md)，填好名称，选好游戏版本，点击「创建并安装」。玩原版可以跳过加载器。
   - **已有整合包**，点击「导入整合包」，选择 [Modrinth](docs/InstanceManagement.md#导入-modrinth-整合包) 或 [CurseForge](docs/Resources.md#导入-curseforge-整合包) 文件。
4. **启动游戏。** 在左侧双击要玩的实例，打开「启动与运行 → 启动设置」，确认账号和运行目录，点击左下角的「启动游戏」。让 ZML [自动匹配 Java](docs/JvmScanner.md) 即可。找不到合适的版本时，按提示[安装 Java](docs/JavaRuntime.md)。

## 常见问题

### 为什么只支持正版？

为了遵守 [Mojang 的游戏授权要求](https://www.minecraft.net/en-us/eula)，ZML 不支持只填昵称、跳过正版验证的离线账号。启动游戏时，请登录拥有 Minecraft Java 版的微软账号。

### 什么时候需要联网登录？

第一次登录需要联网。重启 ZML 后，或登录即将过期时，也需要联网刷新登录状态。如果[账号验证](docs/OfflineLaunch.md#账号与配置)失败，游戏就无法启动。

### 为什么换了电脑还要重新登录？

ZML 把用来刷新登录状态的凭据保存在这台电脑的[系统钥匙串](docs/Privacy.md)里。即使把整个便携版目录复制到另一台电脑，凭据也不会跟着过去。钥匙串不可用时，ZML 也不会把凭据明文写进配置文件。

### 选了原来的 `.minecraft`，怎么找不到以前的存档？

每个实例只读取自己目录里的存档。ZML 不会自动导入 `.minecraft/saves` 里的世界。

在首页双击目标实例，打开[「复制、备份与存档 → 本地存档」](docs/InstanceLifecycle.md#本地存档)，点击「导入存档文件夹…」。选择包含 `level.dat` 的世界文件夹。

### 同一个资源包要给每个实例下载一遍吗？

不用。同一游戏目录下的多个实例可以通过硬链接共用[资源库](docs/Resources.md)里的同一份 ZIP，各自决定是否启用。复制实例时，已入库的模组和光影包也能复用，存档和配置则各有一份。

### 为什么整合包里有些文件下不下来？

文件可能已经下架，也可能是作者[关闭了 CurseForge 的第三方下载](https://support.curseforge.com/support/solutions/articles/9000207877)。先到项目页确认对应版本是否还在。ZML 只从获准的来源下载，具体条件见 [CurseForge 支持与限制](#curseforge-支持与限制)。

### 能和朋友联机吗？

可以。如果朋友已经开了服务器，在「启动与运行 → [服务器](docs/LauncherSettings.md#服务器收藏)」里收藏地址。支持多人 Quick Play 的版本可以直接点「启动并加入」。如果想自己开服，需要另外配置服务器。ZML 不提供组网服务。

### 能玩基岩版吗？

不能。ZML 只支持 Minecraft Java 版。

## 启动与排错

在首页双击实例，打开「启动与运行」。日常游玩建议用「标准启动」。

### 游戏打不开，先看哪里？

1. 打开[「启动诊断」](docs/LauncherSettings.md#本地启动诊断)，查看退出码和排查建议。这个功能在本机运行，无需配置 AI 助手。
2. 如果提示缺少依赖，点击「校验版本文件」。核对结果后，点击「修复游戏文件…」。
3. 如果还没找到原因，打开[「游戏日志」](docs/OfflineLaunch.md#游戏日志)，选「错误及以上」，按 `Ctrl+F` 搜索关键词。想看报错前后发生了什么，清空关键词，再切回「全部级别」。筛选只影响日志显示。

### 怎么调内存、查卡顿？

- **调整内存**。在[「启动设置」](docs/JvmArgs.md#实例持久化)点击「编辑内存、垃圾收集器和 JVM 参数…」。内存单位是 MiB。手写参数时每行填一个参数，独立的选项值另起一行。保存前，ZML 会检查堆大小、缺失值和参数冲突。
- **排查卡顿**。在「运行监控」查看 CPU 和内存占用。需要[查看线程调用栈](#游戏卡住时看看渲染线程在干什么)时，在「启动设置 → 运行方式」选择「ZML Host」，关闭 GraalVM 后重新启动游戏。

账号、Java 和 JVM 参数只对当前实例生效。**切换「标准启动」和「ZML Host」会影响同一游戏目录下的所有实例。**

### 同时开了几个实例，怎么停掉其中一个？

[不同实例可以同时运行](docs/next-wave/04-run-sessions.md)，同一实例只能开一次。先在游戏里保存进度，再在首页左侧双击要关闭的实例，点击「停止游戏」。在「游戏日志」或「运行监控」中切换会话，左侧选中的实例不会跟着变。

### 要不要开启 GraalVM？

日常游玩建议保持关闭。想试用的话，先看[版本兼容性](docs/GraalVMCompatibility.md)，准备好 [GraalVM Native Image 和 C 编译工具](docs/NativeImage.md#使用步骤)，再到「启动设置」勾选「使用 GraalVM 启动（实验性）」。

第一次运行时，尽量把常用操作都做一遍，比如进入世界、打开背包、加载资源包。采集工具只能记录实际执行过的代码。正常退出后，可以在「游戏日志」查看编译进度。更换游戏版本或改动模组后，ZML 会检查是否需要重新编译。

## 实例和资源管理

### 安装游戏和模组

[新建实例](docs/GameInstaller.md)时可以直接玩原版，也可以选一个加载器。ZML 支持 Forge、NeoForge、Fabric、Quilt、LiteLoader、Rift、CleanroomLoader 和 OptiFine。安装 OptiFine 需要自行提供可信的本地安装包。

| 想做什么 | 去哪里操作 |
| --- | --- |
| [下载模组](docs/ModSource.md) | 在「资源下载」按游戏版本和加载器筛选 Modrinth 或 CurseForge 模组，安装前可以查看还需要哪些前置模组。 |
| [装本地模组](docs/InstalledMods.md) | 把 JAR 文件拖进「首页 → 模组管理」。这里也能搜索、批量启用、禁用或卸载模组，并[预览对其他模组的影响](docs/next-wave/09-mod-dependency-audit.md)。 |
| [更新模组或整合包](docs/ModUpdates.md) | 打开「模组管理 → 检查更新」，先看哪些文件和依赖会变。更新后出了问题，可以撤销上次更新。 |
| [导入资源](docs/Resources.md) | 在首页打开「资源包」「光影包」「数据包」或「地图」，导入本地 ZIP。 |
| [查看下载进度](docs/next-wave/03-download-center.md) | 顶栏「下载中心」汇总所有实例的任务，可以筛选、暂停、恢复、取消或重试。下载来源的优先级在[「设置 → 镜像源」](docs/LauncherSettings.md#镜像源)调整。 |

### 备份、恢复和迁移

在首页选好实例，打开[「复制、备份与存档」](docs/InstanceLifecycle.md)。恢复之前，先看你想保留什么。

- **只撤销模组和设置的改动**，更新前在[「配置时间线」](docs/InstanceLifecycle.md#配置时间线)点击「创建修订版…」。以后回滚到这个版本时，存档和截图会保留。
- **恢复一个世界**，用[「世界快照」](docs/InstanceLifecycle.md#本地存档)。恢复到新文件夹就能保留现在的进度。
- **还原整个实例**，用[「实例快照」](docs/InstanceLifecycle.md#实例与世界快照)。它包含存档，恢复前请核对会被替换或移除的文件。

这里还可以复制实例、导入或导出 ZML ZIP、迁移 Prism / MultiMC 实例，以及[导出 Modrinth 整合包](docs/next-wave/08-pack-export.md)。想换 Minecraft 版本或加载器，可以用[「跨版本迁移」](docs/next-wave/07-pack-migration.md)创建新实例，原实例会保留。

想在两台电脑上接着玩，打开[「基本设置 → 云同步」](docs/InstanceSync.md)，绑定存储位置，预览差异后再传输。也可以在[「实例自动化」](docs/next-wave/05-instance-automation.md)里开启自动快照或退出时同步。

### CurseForge 支持与限制

ZML 支持搜索和下载 CurseForge 上的模组、资源包、光影包、数据包和地图，也能检查模组更新。

- **查询资源**。在[「设置 → 镜像源 → CurseForge」](docs/Resources.md#curseforge-设置)启用 MCIM 就能免密钥查询。使用官方 API 需要提供获授权的 API Key，每次重启 ZML 后都要重新输入。
- **[导入](docs/Resources.md#导入-curseforge-整合包)或[更新整合包](docs/next-wave/06-curseforge-updates.md)**。手动选择目标版本的 CurseForge 导出 ZIP 或 `manifest.json`，请确认文件来源可信。首次关联已有整合包时，还需要当前版本的原始清单。要更换 Minecraft 版本、加载器或加载器版本，请用「跨版本迁移」。
- **下载文件**。文件必须允许第三方分发，并提供可用的直链和 SHA-1 校验值。文件下架或不满足这些条件时，ZML 会停止下载该文件，也不会通过镜像或本地缓存绕过限制。

### 账号、助手与更新

- 在[「设置 → 游戏账号」](docs/PlayerServices.md#皮肤管理)可以预览、另存、上传皮肤或恢复默认皮肤。
- [AI 助手](docs/Agent.md#审阅与撤销)也能帮你改配置、管理模组和复制实例。试着说「先保存当前配置，再把视距调到 12」或「找一个适合这个实例的 Sodium 稳定版，先让我看看要装哪些文件」。在确认卡片上核对改动后再批准。
- 在[「设置 → 启动器更新」](docs/PlayerServices.md#更新启动器)可以手动检查 GitHub 稳定版，也可以开启启动时检查。找到适合当前平台的发行包并通过校验后，你可以确认安装。

## 从源码构建

ZML 使用 C++23 和 Qt 6 Widgets 开发，由 [huy264128-netizen](https://github.com/huy264128-netizen) 维护，采用 [GPL-3.0-only](LICENSE) 许可证。

在 Linux 上构建前，请先安装以下依赖。

- CMake 3.20+ 和支持 C++23 的编译器
- Qt 6.9+（含 Concurrent、NetworkAuth、Widgets 和 LinguistTools）、Qt6Keychain 和 LibArchive
- JDK 17+（含 JNI 头文件和 `javac`）。玩游戏时，按 Minecraft 版本选择对应的 Java。

在仓库根目录运行以下命令。

```sh
cmake -S . -B build
cmake --build build -j2
./build/zml
```

[文件下载](docs/DownloadManager.md)使用 aria2。Linux 下可通过系统包管理器安装。

[Windows 构建与打包](docs/WindowsBuild.md) · [语言设置与翻译维护](docs/LauncherSettings.md#界面语言) · [自动构建与发行](docs/CI.md)

## 反馈与文档

欢迎在 [Issues](https://github.com/huy264128-netizen/zml-launcher/issues) 描述你遇到的问题、现在的做法，以及希望 ZML 帮你省掉的步骤。报告故障时请附游戏版本、加载器、Java 版本和复现步骤，先从日志中移除账号信息、令牌和授权回调地址。

- [术语表](docs/Terminology.md) · [实例分组](docs/InstanceNodes.md) · [Java 自动匹配](docs/JvmScanner.md) · [JVM 参数](docs/JvmArgs.md) · [登录与启动](docs/OfflineLaunch.md)
- [账号数据与隐私](docs/Privacy.md) · [微软登录](docs/OAuth.md) · [登录验证源码](src/Account/OAuth.cpp) · [启动检查源码](src/GameRunner/OfflineLaunchController.cpp)

## 游戏文件与许可证

ZML 从 Mojang 的版本清单获取原版游戏信息，按需下载游戏文件。发行包不含游戏客户端、资源或玩家存档。使用游戏须遵守 [Minecraft EULA](https://www.minecraft.net/en-us/eula) 和 [Minecraft Usage Guidelines](https://www.minecraft.net/en-us/usage-guidelines)。

ZML Launcher 采用 GNU General Public License 第 3 版（GPL-3.0-only），与项目依赖的 Qt Network Authorization 模块的开源授权一致。详见 [GPLv3 许可证全文](LICENSE) 和 [Qt 官方许可说明](https://doc.qt.io/qt-6/licensing.html)。

第三方组件沿用各自的许可证，包括采用 [MIT 许可证的 MaoTL](include/MaoTL/LICENSE)。发行时提供项目许可证、对应源码及第三方许可信息。
