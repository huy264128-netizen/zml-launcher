# ZML Launcher

**ZML 是一款为模组和整合包玩家设计的开源 Minecraft Java 版启动器。** 它能帮你检查模组依赖、回滚配置、跨设备同步存档，还能通过 AI 助手分析游戏崩溃的原因。

**Unofficial launcher for Minecraft: Java Edition. Mojang and Microsoft do not approve, endorse, or associate with this project.**

[快速开始](#快速开始) · [常见问题](#常见问题) · [启动与排错](#启动与排错) · [实例和资源管理](#实例和资源管理) · [从源码构建](#从源码构建) · [反馈与文档](#反馈与文档)

## 功能亮点

- **回退模组，保留存档进度。** 昨天更新了模组，今天盖完房子才发现有问题？从[配置时间线](docs/InstanceLifecycle.md#配置时间线)恢复更新前保存的模组和设置，存档仍然是今天的。
- **装模组时一起找前置。** ZML 按游戏版本和加载器查找[必需的前置模组](docs/ModSource.md)。想删掉某个模组时，还能先看[哪些模组依赖它](docs/next-wave/09-mod-dependency-audit.md)。
- **保留旧整合包，另开一份试新版。** [跨版本迁移](docs/next-wave/07-pack-migration.md)会创建独立的游戏环境（实例），默认复制存档。新旧两套模组和设置互不影响。
- **游戏闪退，先看崩溃摘要。** [本地诊断](docs/LauncherSettings.md#本地启动诊断)能提示 Java 版本不符、内存不足等常见问题。也可以让 [AI 助手](docs/Agent.md)帮你分析。经你授权，崩溃诊断工具会把过滤后的摘要发给你选的模型。
- **换台电脑接着玩。** 把存档[同步到自己的云存储](docs/InstanceSync.md)，传输前可以预览差异。如果两台电脑上的同一个世界都有了新进度，双向同步可以保留两份存档。

<details>
<summary>开发进度与实测范围</summary>

ZML 仍在开发中。[Linux 实测](docs/OfflineLaunch.md#真实账号验证)已用保存的微软账号刷新登录、验证游戏权益，并在原版 26.3 中创建、保存和重新进入单人世界。测试使用虚拟桌面和软件渲染，尚未在硬件显卡或 Windows 实机上验证。AppID 审批状态尚未确认。

</details>

## 快速开始

请准备一个拥有 Minecraft Java 版的微软账号。[为什么只支持正版？](#为什么只支持正版)

1. **选好游戏目录。** 首次打开 ZML，在[「设置 → 常规」](docs/LauncherSettings.md)选择已有的 `.minecraft`，或输入新目录的完整路径，点击「完成设置」。
2. **登录微软账号。** 打开「设置 → 游戏账号」，点击「登录微软账号」。在浏览器里完成授权，等 ZML 验证并保存账号。
3. **选择要玩的游戏。** 回到首页，按你的情况选一种方式。
   - **已有实例**，跳到第 4 步。
   - **从头开始**，点击[「新建实例」](docs/InstanceManagement.md)，填好名称，选好游戏版本，点击「创建并安装」。玩原版可以跳过加载器。
   - **已有整合包**，点击「导入整合包」，选择 [Modrinth](docs/InstanceManagement.md#导入-modrinth-整合包) 或 [CurseForge](docs/Resources.md#导入-curseforge-整合包) 文件。
4. **启动游戏。** 在左侧双击要玩的实例，打开「启动与运行 → 启动设置」，确认账号和运行目录，点击左下角的「启动游戏」。让 ZML [自动匹配 Java](docs/JvmScanner.md) 即可。找不到合适的版本时，按提示[安装 Java](docs/JavaRuntime.md)。

## 常见问题

### 为什么只支持正版？

ZML 开源的是启动器，Minecraft Java 版仍需单独获得授权。仅凭本地游戏文件或一个昵称，无法确认你拥有游戏。所以即使只玩单人世界，ZML 也会通过微软账号验证游戏所有权并读取你的玩家档案。

### 什么时候需要联网登录？

第一次登录需要联网。重启 ZML 后，或登录即将过期时，也需要联网刷新登录状态。如果[账号验证](docs/OfflineLaunch.md#账号与配置)失败，游戏就无法启动。

### 为什么换了电脑还要重新登录？

ZML 把用来刷新登录状态的凭据保存在这台电脑的[系统钥匙串](docs/Privacy.md)里。即使把整个便携版目录复制到另一台电脑，凭据也不会跟着过去。钥匙串不可用时，ZML 也不会把凭据明文写进配置文件。

### 选了原来的 `.minecraft`，怎么找不到以前的存档？

每个实例只读取自己目录里的存档。ZML 不会自动导入 `.minecraft/saves` 里的世界。

在首页双击目标实例，打开[「复制、备份与存档 → 本地存档」](docs/InstanceLifecycle.md#本地存档)，点击「导入存档文件夹…」。选择包含 `level.dat` 的世界文件夹。

### 同一个资源包要给每个实例下载一遍吗？

不用。[共享资源库](docs/Resources.md)里存一份资源包 ZIP，多个实例就能一起用。每个实例都能单独开关这个资源包。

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

日志查看器目前是临时实现。后续改进和智能 JVM 参数分析见[开发计划](TODO.md#启动参数与游戏日志)。

### 怎么调内存、查卡顿？

- **调整内存**。在[「启动设置」](docs/JvmArgs.md#实例持久化)点击「编辑内存、垃圾收集器和 JVM 参数…」。内存单位是 MiB。手写参数时每行填一个参数，独立的选项值另起一行。保存前，ZML 会检查堆大小、缺失值和参数冲突。
- **查看占用**。用「标准启动」时，打开「运行监控」可以看 CPU 和内存占用。想看 Java 堆内存和垃圾回收情况，切换到「[ZML Host](docs/JniGameRunner.md)」，关闭 GraalVM 后启动游戏。抓取线程快照需要 JVM 支持 JVMTI。

账号、Java 和 JVM 参数只对当前实例生效。**切换「标准启动」和「ZML Host」会影响同一游戏目录下的所有实例。**

### 同时开了几个实例，怎么停掉其中一个？

[不同实例可以同时运行](docs/next-wave/04-run-sessions.md)，同一实例只能开一次。先在游戏里保存进度，再在首页左侧双击要关闭的实例，点击「停止游戏」。在「游戏日志」或「运行监控」中切换会话，左侧选中的实例不会跟着变。

<details>
<summary>实验功能 · 要不要开启 GraalVM？</summary>

日常游玩建议保持关闭。[Linux 实测](docs/GraalVMCompatibility.md#使用微软账号的原版实测)中，用默认参数编译的原版 1.21.1 和 26.4.1 都在主菜单出现前退出。加上临时参数后，1.21.1 能进主菜单，但加载世界失败。26.4.1 能进入世界，随后在生成区块时崩溃。帧率收益尚未验证。

要试用 [GraalVM Native Image](docs/NativeImage.md)，在「启动设置」中勾选「使用 GraalVM 启动（实验性）」并保存。首次运行会采集数据，正常退出游戏后开始编译原生程序或共享库。后续启动会复用已有结果，必要时重新编译。

</details>

## 实例和资源管理

### 安装游戏和模组

[新建实例](docs/GameInstaller.md)时可以直接玩原版，也可以选一个加载器。ZML 支持 Forge、NeoForge、Fabric、Quilt、LiteLoader、Rift、CleanroomLoader 和 OptiFine。安装 OptiFine 需要自行提供可信的本地安装包。各加载器的实机兼容性仍待验证。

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

ZML 可以搜索和下载 CurseForge 上的模组、资源包、光影包、数据包和地图，也能检查模组更新。**目前只用本地模拟服务做过测试**，发行版的官方 API 授权范围、实际下载和整合包启动仍[待验证](TODO.md#正式支持-curseforge)。

- **查询资源**。在[「设置 → 镜像源 → CurseForge」](docs/Resources.md#curseforge-设置)启用 MCIM 就能免密钥查询。使用官方 API 需要提供获授权的 API Key，每次重启 ZML 后都要重新输入。
- **[导入](docs/Resources.md#导入-curseforge-整合包)或[更新整合包](docs/next-wave/06-curseforge-updates.md)**。手动选择目标版本的 CurseForge 导出 ZIP 或 `manifest.json`，请确认文件来源可信。首次关联已有整合包时，还需要当前版本的原始清单。要更换 Minecraft 版本、加载器或加载器版本，请用「跨版本迁移」。
- **下载文件**。文件必须允许第三方分发，并提供可用的直链和 SHA-1 校验值。文件下架或不满足这些条件时，ZML 会停止下载该文件，也不会通过镜像或本地缓存绕过限制。

### 账号、助手与更新

- 在[「设置 → 游戏账号」](docs/PlayerServices.md#皮肤管理)可以预览、另存、上传皮肤或恢复默认皮肤。读取和预览已用真实账号验证，上传和重置只做过模拟测试。
- [AI 助手](docs/Agent.md)可以排查问题、管理模组和文件、复制或恢复实例、启停游戏，也能查看 ZML Host 的监控数据。**工具的执行结果会发给你选择的模型。** 读取敏感信息、联网或修改内容前，助手默认逐次询问。你可以在确认卡片上按类别自动批准，或在右上角调整本次对话的审批模式。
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

在「设置 → 常规 → 界面语言」选择跟随系统、简体中文或 English，保存后重启生效。英文翻译随程序内嵌。修改文案后运行 `cmake --build build --target update_translations`，用 Qt Linguist 编辑 [英文翻译](translations/zml_en.ts)，然后重新构建。详见[语言设置与翻译维护](docs/LauncherSettings.md#界面语言)。

[文件下载](docs/DownloadManager.md)使用 aria2。Linux 下如未安装，可先通过系统包管理器安装。Windows x64 交叉编译和便携 ZIP 打包见 [Windows 构建说明](docs/WindowsBuild.md)。

[自动构建与发行](docs/CI.md)介绍 GitHub Actions 的回归测试、Ubuntu 26.04、Arch Linux、Fedora 44、Rocky Linux 10 和 Windows 的 x64 发行包、校验方法和发行条件。

## 反馈与文档

欢迎在 [Issues](https://github.com/huy264128-netizen/zml-launcher/issues) 描述你遇到的问题、现在的做法，以及希望 ZML 帮你省掉的步骤。报告故障时请附游戏版本、加载器、Java 版本和复现步骤，先从日志中移除账号信息、令牌和授权回调地址。

- [术语表](docs/Terminology.md) · [实例分组](docs/InstanceNodes.md) · [Java 自动匹配](docs/JvmScanner.md) · [JVM 参数](docs/JvmArgs.md) · [登录与启动](docs/OfflineLaunch.md)
- [账号数据与隐私](docs/Privacy.md) · [微软 OAuth 与手动测试](docs/OAuth.md) · [Mojang AppID 审核准备](docs/MojangReview.md) · [开发进度](TODO.md)

## Sign-in and game ownership

ZML Launcher manages local instances and downloads game files to the player's device. It does not bundle the game. Sign-in opens Microsoft's website in the system browser. The [authentication code](src/Account/OAuth.cpp) uses OAuth with PKCE, exchanges Xbox Live and XSTS credentials for a game token, checks Java Edition entitlements and retrieves the player's profile.

The [launch controller](src/GameRunner/OfflineLaunchController.cpp) checks the verified session before every JVM or native launch. Local usernames cannot unlock gameplay. Refresh tokens are stored in the system keychain. [Local integration tests](tests/offline/OfflineTest.cpp) use mock services and a Java test fixture. [Linux testing with a saved account](docs/OfflineLaunch.md#真实账号验证) also covered token refresh, live service checks and launching a single-player world. AppID approval remains unconfirmed.

## 游戏文件与许可证

原版安装以 Mojang 的版本清单为入口，在用户设备上下载所需文件。发布包仅分发启动器及其依赖和对应源码，游戏客户端、资源和已安装实例应留在用户本地。使用游戏须遵守 [Minecraft EULA](https://www.minecraft.net/en-us/eula) 和 [Minecraft Usage Guidelines](https://www.minecraft.net/en-us/usage-guidelines)。

ZML Launcher 采用 GNU General Public License 第 3 版（GPL-3.0-only），与项目依赖的 Qt Network Authorization 模块的开源授权一致。详见 [GPLv3 许可证全文](LICENSE) 和 [Qt 官方许可说明](https://doc.qt.io/qt-6/licensing.html)。

第三方组件沿用各自的许可证，包括采用 [MIT 许可证的 MaoTL](include/MaoTL/LICENSE)。发行时提供项目许可证、对应源码及第三方许可信息。
