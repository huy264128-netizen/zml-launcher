# ZML Launcher

ZML 是一款面向 Windows 和 Linux 的开源 Minecraft Java 版启动器，专注于帮助玩家管理多套游戏环境。

[快速开始](#快速开始) · [常见问题](#常见问题) · [启动与排错](#启动与排错) · [实例和资源管理](#实例和资源管理) · [从源码构建](#从源码构建) · [反馈与文档](#反馈与文档)

## 特色功能

### 用硬链接让十个实例共用一份模组

在 ZML 里，一套独立的游戏环境叫作一个「实例」。比如，把「生存」复制一份，取名叫「光影测试」。两个实例各有自己的存档和配置。即使你用 ZML 在「光影测试」里更新或卸载了模组，「生存」里的旧版也能照常用。

同一游戏目录下的实例通过**硬链接**共用[资源库](docs/ModSource.md#共享-mod-库)里的模组。哪怕十个实例的 `mods` 里都能看到同一个 100 MiB 的 JAR，磁盘上也只存一份。

即使换了下载源，ZML 也能根据[文件内容摘要](docs/ModSource.md#按文件内容查找-mod)找到已有的模组。只要库里的文件同名且通过校验，就不用重新下载。资源包、光影包、数据包和地图安装包也支持共享。[怎么查省了多少空间？](#怎么知道哪些文件用了硬链接)

### 装模组自动找前置，卸载前先看谁依赖它

有些模组需要先装其他模组才能运行，这些依赖通常叫「前置」。ZML 会沿着[依赖链](docs/ModSource.md#一次安装怎样形成依赖图)一层层查找。如果几个模组能用同一版本的前置，装一次就够了。

卸载前，右键点击前置模组，选择[「预览依赖变化 → 卸载所选」](docs/next-wave/09-mod-dependency-audit.md)，就能看到哪些模组会受影响。

### 整合包可以回到昨天，存档留在今天

开启[自动备份](docs/next-wave/05-instance-automation.md)，让 ZML 在更新模组前保存配置。更新后出了问题，打开[配置时间线](docs/InstanceLifecycle.md#配置时间线)就能查到哪些模组换了版本，还能逐行对比小型文本配置。**回滚模组和设置时，存档和截图都保留。**

### 游戏卡顿时，看看渲染线程在忙什么

关闭 GraalVM，用 [ZML Host](docs/JniGameRunner.md) 启动游戏。在「运行监控」里，你能看到最近一分钟的堆内存曲线、垃圾回收次数和耗时。卡顿时点「获取线程快照」，可以查到渲染线程当时在执行哪个方法、哪些线程在等锁。

### 让 AI 助手查闪退、改配置、装模组

游戏运行时，[AI 助手](docs/Agent.md#实例管理与运行监控)可以连续采集几秒钟的内存和垃圾回收数据，结合线程调用栈帮你排查卡顿。游戏闪退后，你可以让助手对照同一次运行的日志、崩溃报告和退出状态，提取**崩溃摘要**。你还可以让它备份实例、改配置、安装模组或撤销更新。[试试这些问法](#怎么让-ai-助手帮忙)

### 把 Minecraft 编译成本机程序（实验性）

启用 [GraalVM Native Image](docs/NativeImage.md) 后，ZML 会在第一次游玩时采集数据，正常退出后开始编译。「标准启动」生成可执行文件，「ZML Host」生成共享库。下次启动时，只要编译好的文件通过校验，ZML 就能直接运行它，**无需再启动 JVM**。部分版本可能在启动或加载世界时崩溃，详见[使用说明](#要不要开启-graalvm)。

### 换台电脑接着玩，两份进度都能留

你可以把存档同步到[自己的云存储](docs/CloudStorage.md)。如果你在台式机和笔记本上分别玩过同一个世界，手动执行[双向同步](docs/InstanceSync.md#差异与恢复)时，ZML 会保留本机进度，把云端进度另存为副本。

ZML 把文件分成 4 MiB 的数据块传输。断线后重试，已经传完并通过校验的部分就不用再传了。

> **非官方 Minecraft Java 版启动器。** 本项目与 Mojang 或 Microsoft 无关联，未经其批准或背书。

## 快速开始

安装方法见 [Windows 和 Linux 安装说明](docs/CI.md#安装)，也可以[从源码构建](#从源码构建)。

1. **选择游戏目录。** 首次打开 ZML，在[「设置 → 常规」](docs/LauncherSettings.md)保留默认位置、选择已有的 `.minecraft` 或输入新目录的完整路径。点击「完成设置」后，首页会显示入门引导。
2. **准备实例。** 如果首页左侧已经列出了想玩的实例，双击名称即可选中。每个实例都有独立的存档和模组。
   - 玩原版或自己配模组，点[「新建实例」](docs/InstanceManagement.md)，填写名称，选择游戏版本，再点「创建并安装」。玩原版可以跳过加载器。
   - 已经有整合包，点「导入整合包」，选择 [Modrinth](docs/InstanceManagement.md#导入-modrinth-整合包) 或 [CurseForge](docs/Resources.md#导入-curseforge-整合包) 文件。
3. **登录微软账号。** 在「设置 → 游戏账号」点击「登录微软账号」，在浏览器里选择拥有 Minecraft Java 版的微软账号，完成授权后回到首页。[为什么只支持正版？](#为什么只支持正版)
4. **启动游戏。** 打开「启动与运行 → 启动设置」，确认账号和运行目录。Java 选[「自动按版本匹配」](docs/JvmScanner.md)即可。点击左下角的「启动游戏」。如果提示找不到兼容的 Java，点[「下载并继续启动」](docs/JavaRuntime.md#缺少-java-时启动)。

## 常见问题

### 为什么只支持正版？

为了遵守 [Mojang 的游戏授权要求](https://www.minecraft.net/en-us/eula)，ZML 不支持只填昵称、跳过正版验证的离线账号。启动游戏时，请登录拥有 Minecraft Java 版的微软账号。

### 什么时候需要联网登录？

首次登录需要联网。重启 ZML 或登录状态即将过期时，ZML 也需要联网刷新凭据。如果[账号验证](docs/OfflineLaunch.md#账号与配置)失败，游戏就无法启动。

### 为什么换了电脑还要重新登录？

ZML 把用来刷新登录状态的凭据保存在这台电脑的[系统钥匙串](docs/Privacy.md)里。即使把整个便携版目录复制到另一台电脑，凭据也不会跟着过去。钥匙串不可用时，ZML 也不会把凭据明文写进配置文件。

### 选了原来的 `.minecraft`，怎么找不到以前的存档？

每个实例只读取自己目录里的存档。ZML 不会自动导入 `.minecraft/saves` 里的世界。

在首页双击目标实例，打开[「复制、备份与存档 → 本地存档」](docs/InstanceLifecycle.md#本地存档)，点击「导入存档文件夹…」，选中包含 `level.dat` 的世界文件夹。

### 怎么知道哪些文件用了硬链接？

在「模组管理」双击模组，查看「存储方式」和「共享资源库以外的硬链接数」。禁用模组或保留旧版时，链接仍可能存在，所以这个数字可能比实际启用该模组的实例数多。

> **为什么 Windows 文件资源管理器显示的占用更大？** 多个实例通过硬链接共享同一份文件时，资源管理器可能按路径重复计算。打开[「设置 → 存储与备份」](docs/next-wave/02-storage-management.md)，点「重新扫描」，查看「占用空间」。ZML 在扫描范围内对同一文件只计一次。

勾选「按游戏目录查看用量」，还可以查看「硬链接预计节省」和「快照间共享的数据」。

[共享资源库](docs/ModSource.md#共享-mod-库)在游戏目录的 `.modlib` 下。库和实例必须位于同一个支持硬链接的文件系统。手动拖进「模组管理」的本地 JAR 会复制到实例，原文件保持独立。

**请通过 ZML 更新或卸载共享文件。** 直接改写 JAR 或 ZIP 的内容会影响所有链接到它的实例。通过 ZML 卸载模组时，只会移除当前实例的链接。最后一个库外链接移除后，ZML 才能回收库里的文件。

### ZML 怎么认出已经下载过的模组？

ZML 扫描模组时，读一遍文件就能算出 SHA-512、SHA-256、SHA-1 和 MD5 四种[内容摘要](docs/ModSource.md#按文件内容查找-mod)。遇到同一文件的其他硬链接，连摘要都不用重算。安装时可以用下载源提供的摘要查找已有文件，再核对大小和内容，避免把同名的不同版本混在一起。

### 为什么整合包里的某些文件下载失败了？

文件可能已经下架，也可能是作者[关闭了 CurseForge 的第三方下载](https://support.curseforge.com/support/solutions/articles/9000207877)。先到项目页确认对应版本是否还在。ZML 只从获准的来源下载，具体条件见 [CurseForge 支持与限制](#curseforge-支持与限制)。

### 能和朋友联机吗？

可以。在[「启动与运行 → 服务器」](docs/LauncherSettings.md#服务器收藏)收藏地址，查看服务器版本、在线人数和响应时间。支持多人 Quick Play 的版本可以点「启动并加入」，地址只对本次启动生效。开服和组网需要另行配置。

### 能玩基岩版吗？

不能。ZML 只支持 Minecraft Java 版。

## 启动与排错

### 游戏打不开，先看哪里？

在首页双击实例，打开「启动与运行」。

1. 先看[「启动诊断」](docs/LauncherSettings.md#本地启动诊断)里的退出码和排查建议。常见的 Java 版本不符、内存不足和模组冲突都可以在本机排查，无需配置 AI 助手。
2. 如果提示缺少依赖，点击「校验版本文件」。核对结果后，点击「修复游戏文件…」。修复会按清单补齐客户端、依赖库和游戏资源，跳过存档和个人模组。
3. 如果还没找到原因，打开[「游戏日志」](docs/OfflineLaunch.md#游戏日志)，选「错误及以上」，按 `Ctrl+F` 搜索关键词。清空关键词，切回「全部级别」，就能看报错前后的输出。

### 怎么调内存、查卡顿？

- **调内存。** 在[「启动设置」](docs/JvmArgs.md#实例持久化)点「设置内存和 JVM 参数…」。内存大小以 MiB 为单位。调整内存或垃圾回收器时，下方的 JVM 参数会跟着变，手动修改参数也会同步更新上方的选项。每行填一个参数，需要单独传入的值另起一行。保存前会检查堆大小、缺失值和互斥选项。

- **看进程占用。** 日常游玩用「标准启动」即可。在「运行监控」中可以查看最近一分钟的 CPU 和内存占用。

- **看 Java 线程。** 在「启动设置」选择「ZML Host」，关闭 GraalVM 后重新启动游戏。ZML Host 会在独立进程里通过 JNI 加载 JVM。打开[「运行监控」](docs/JniGameRunner.md#jvm-监控与按需线程快照)，点「获取线程快照」，搜 `Render thread` 查看渲染线程的调用栈，或搜 `BLOCKED` 查看正在等锁的线程。抓取需要 JVM 支持 JVMTI，游戏可能短暂停顿。

账号、Java、JVM 参数和 GraalVM 开关按实例保存。**「标准启动」和「ZML Host」的选择对同一游戏目录下的所有实例生效。** 在 Windows 上，ZML Host 还会向 [NVIDIA Optimus](docs/JniGameRunner.md#windows-独显偏好) 请求优先使用独显，实际选择由驱动决定。

### 能同时运行多个实例吗？

[不同实例可以同时运行](docs/next-wave/04-run-sessions.md)，同一个实例只能开一次。每个实例都有独立的游戏日志和监控数据。

关闭游戏前，请先在游戏里保存进度。注意区分这两个按钮。

- 「停止此游戏」关闭你在「启动与运行」里正在查看的游戏。
- 「停止游戏」位于左下角，关闭左侧实例树中选中的游戏。

### 怎么让 AI 助手帮忙？

在[「设置 → AI 助手」](docs/Agent.md#配置助手)中选择 ChatGPT 登录，或配置 OpenAI Responses、Chat Completions、Gemini 等接口，也可以接入兼容的自建服务。打开「助手」，确认左下角选中的是你想操作的实例，就可以像下面这样提问。

| 想做什么 | 可以这样问 |
| --- | --- |
| 临时切换启动方式 | 这次用 ZML Host 启动，别改默认设置。 |
| 排查卡顿 | 观察 5 秒堆内存和垃圾回收次数的变化，再抓一份线程快照，看看渲染线程在做什么。 |
| 查看崩溃摘要 | 刚才为什么闪退？把日志、崩溃报告和退出码对照一下，告诉我先查哪里。 |
| 复制实例 | 我想试一套新光影，帮我把当前实例复制一份，叫「光影测试」。 |
| 查找兼容模组 | 找一个适合这个实例的 Sodium 稳定版，先让我看看要装哪些文件。 |
| 修改配置 | 先保存当前配置，再把视距调到 12。 |
| 恢复前做比较 | 最近两个快照有什么区别？恢复旧快照会替换哪些文件？ |

要让助手查看内存变化或抓取线程快照，请关闭 GraalVM，用 ZML Host 启动游戏。

**工具结果会发给你选择的模型。** 崩溃诊断只发送过滤后的结构化摘要。读取日志片段、联网查询或修改实例前，助手默认逐次询问。你可以按类别为本次对话开启自动批准。

改配置前可以在卡片里逐行[审阅差异](docs/Agent.md#审阅与撤销)。即使模型断线，也能在本机点「撤销上次文件操作…」。聊天记录默认只保留到启动器关闭，也可以[在本机保存会话和草稿](docs/Agent.md#流式聊天)。

### 要不要开启 GraalVM？

日常游玩建议保持关闭。想试用的话，先看[版本兼容性](docs/GraalVMCompatibility.md)，准备好 [GraalVM Native Image 和 C 编译工具](docs/NativeImage.md#使用步骤)，再到「启动设置」勾选「使用 GraalVM 启动（实验性）」。

首次运行时，尽量把常用操作都做一遍，比如进入世界、打开背包、加载资源包。采集工具只能记录实际执行过的代码。正常退出后，可以在「游戏日志」查看编译进度。更换游戏版本或改动模组后，ZML 会检查是否需要重新编译。

## 实例和资源管理

### 多套游戏环境，共用一套基础文件

[新建实例](docs/InstanceManagement.md)时，默认选择的是独立实例，以后可以更换 Minecraft 版本和加载器。多个实例使用相同的游戏版本和加载器时，可以共用一套[托管版本](docs/GameInstaller.md#托管安装与本地检查)，缺少的部分由 ZML 按需安装。每个实例都可以单独选择账号、Java 和启动参数。

- **保留手动修改的版本文件。** `versions/` 目录中已有的普通版本可以作为「版本绑定实例」使用。ZML 保留原来的 JSON 和 JAR，界面中不能更换版本和加载器。

- **整理实例。** 首页左侧可以建[多级分组](docs/InstanceNodes.md)，拖动实例只会改变分组，磁盘上的文件位置不变。右键实例可以[重命名或删除](docs/next-wave/01-instance-operations.md)。确认删除后，实例目录、存档和本地快照会永久删除，无法恢复。

- **复制实例。** 从[「复制、备份与存档 → 复制与迁移 → 复制实例」](docs/InstanceLifecycle.md#文件与隐私)创建副本。已共享的模组、资源包、光影包和地图安装包可以继续用硬链接。存档、截图、配置和普通本地文件各有一份，解压后的地图也能独立游玩。

### 安装、更新和分享整合包

[安装游戏](docs/GameInstaller.md)时，可以直接安装原版，也可以选择 Forge、NeoForge、Fabric、Quilt、LiteLoader、Rift、CleanroomLoader 和 OptiFine 中的一种。OptiFine 需要你提供可信的本地安装包。

| 想做什么 | 去哪里操作 |
| --- | --- |
| [找模组和前置](docs/ModSource.md) | 在「资源下载」按实例的游戏版本和加载器筛选 Modrinth 或 CurseForge 模组。ZML 会列出必需的前置，可选依赖由你勾选。已禁用的文件如果正好匹配，可以确认后直接启用。 |
| [管理本地模组](docs/InstalledMods.md) | 把 JAR 拖进「模组管理」。可以查看重复 ID 和加载器不匹配的提示，按名称、ID 或文件名搜索，批量启用、禁用或卸载。 |
| [只补缺少的前置](docs/ModUpdates.md#选择模组和版本) | 在「模组管理 → 检查更新」里取消全选，点「检查依赖」，核对后补装必需前置。 |
| [更新或撤销](docs/ModUpdates.md) | 更新模组前可以预览文件和依赖变化。选「撤销上次更新」可在本机恢复，无需重新下载。 |
| [批量更新整合包](docs/ModUpdates.md#更新整合包) | 选「此游戏目录的整合包」，一次检查多个 Modrinth 整合包。直接更新原实例时，ZML 会保留你改过的配置，也不会恢复你删掉的配置文件。 |
| [给整合包换游戏版本](docs/next-wave/07-pack-migration.md) | 在首页选中独立实例，打开右侧「跨版本迁移」标签，选择目标包，预览新增、替换和保留的文件。迁移会创建新实例，默认复制存档，旧实例保留。 |
| [分享整合包](docs/next-wave/08-pack-export.md) | 从「复制、备份与存档」导出 Modrinth `.mrpack`。核对其他玩家安装时需要下载的文件，选好要分享的配置。存档、截图和账号不会随包导出。 |
| [从其他启动器迁入](docs/InstanceLifecycle.md#外部实例与版本) | 在「复制与迁移」导入 Prism Launcher 或 MultiMC 的实例目录或 ZIP。也可导出 Prism ZIP，保留模组的启用状态。 |
| [管理资源和地图](docs/Resources.md) | 在首页可以导入本地 ZIP，启用或禁用资源包、光影包、数据包和地图。数据包可以装到指定世界。地图页可单独备份存档，移除安装包缓存会保留游戏进度。 |

### 备份和恢复怎么选？

在首页选好实例，打开[「复制、备份与存档」](docs/InstanceLifecycle.md)。恢复前可以核对将要新增、替换或移除的文件。

| 想保留什么 | 怎么做 |
| --- | --- |
| 当前存档和截图 | 用[配置时间线](docs/InstanceLifecycle.md#配置时间线)对比模组、加载器、JVM 参数和小型文本配置，回滚到之前保存的版本。回滚前会自动保存当前配置，方便再切回来。 |
| 同一个世界的两份进度 | 在[本地存档](docs/InstanceLifecycle.md#本地存档)创建世界快照。恢复时指定新的文件夹名，新旧进度就能并存。 |
| 某一刻的整个实例 | 用[实例快照](docs/InstanceLifecycle.md#实例与世界快照)一起恢复模组、设置和存档。还可以和当前文件比较，找出在启动器外改过的内容。 |
| 放在另一块硬盘的备份 | 用「保存完整备份…」导出 ZML ZIP。要分享配置和模组，可以改用不含存档和截图的「导出 ZML 便携包…」。 |

[本地快照](docs/InstanceLifecycle.md#快照结构和校验)按内容摘要去重。同一游戏目录下，哪怕不同实例的快照里都有相同的 JAR，快照库也只存一份。快照文件与运行中的游戏文件相互独立。

清理磁盘时，[存储与备份](docs/next-wave/02-storage-management.md)会检查实例、旧版回收站和历史记录仍在使用的文件，列出可清理的内容供你核对。

### 自动备份和跨设备同步

- **自动备份。** 在[「基本设置 → 实例自动化」](docs/next-wave/05-instance-automation.md)里选择何时保存配置，比如安装、更新或禁用模组之前。还可以定时或在游戏退出后保存实例快照。如果到了备份时间还在玩，ZML 会等游戏退出再备份。

- **换电脑。** 在[「设置 → 云存储」](docs/CloudStorage.md#配置服务)添加 WebDAV、S3 兼容存储、本地文件夹，或用 ZML 授权个人 OneDrive 和 Google Drive（需构建时配置 Google 凭据）。Dropbox 需自建应用。在[「基本设置 → 云同步」](docs/InstanceSync.md)里选择要同步的存档、模组或版本清单。然后在另一台电脑上绑定相同的存储位置，填入同一个同步编号，就能预览差异。接收模组后可重新建立共享资源库的硬链接。

- **退出时同步。** 在「实例自动化」里可以选择游戏正常退出后只预览差异，或允许自动传输新增内容。需要覆盖已有内容、处理冲突或确认模组来源时，ZML 会停下来，等你到「云同步」里核对。

### CurseForge 支持与限制

ZML 支持搜索和下载 CurseForge 上的模组、资源包、光影包、数据包和地图，也能检查模组更新。

- **查询资源。** 在[「设置 → 镜像源 → CurseForge」](docs/Resources.md#curseforge-设置)启用 MCIM 就能免密钥查询。使用官方 API 需要提供获授权的 API Key，每次重启 ZML 后都要重新输入。

- **[导入](docs/Resources.md#导入-curseforge-整合包)或[更新整合包](docs/next-wave/06-curseforge-updates.md)。** 选择从 CurseForge 导出的 ZIP 包或 `manifest.json`，确认来源可信、版本正确。首次关联已有整合包时，还需要当前版本的原始清单。要更换 Minecraft 版本、加载器或加载器版本，请用「跨版本迁移」。

- **下载文件。** 文件必须允许第三方分发，并提供可用的直链和 SHA-1 校验值。文件下架或不满足这些条件时，ZML 会停止下载该文件，也不会通过镜像或本地缓存绕过限制。

### 其他常用设置

- 在[「设置 → Java 运行时」](docs/JavaRuntime.md)中，你可以让 ZML 在找不到兼容的 Java 时自动安装 Temurin JRE，也可以开启同一主版本内的自动更新。多个游戏目录可以共用 ZML 管理的 Java，无需改动系统的 `PATH` 和 `JAVA_HOME`。

- [下载中心](docs/next-wave/03-download-center.md)汇总各实例的游戏、Java、模组和资源下载。可以按状态和类别筛选、按文件名或来源搜索、调整并发、暂停或重试任务。[镜像源](docs/LauncherSettings.md#镜像源)可按服务分别设置官方源与 BMCLAPI、MCIM 的优先顺序。

- 在[「设置 → 游戏账号」](docs/PlayerServices.md#皮肤管理)可以预览皮肤正反面，另存 PNG，上传新皮肤或恢复默认皮肤。

- 顶栏换肤按钮与「设置 → 常规」都能打开[主题中心](docs/themes/THEME-CENTER.md)，选择不应用 QSS 的「系统原生」或九款内置配色，也可以导入[三件套主题包和旧 QSS](docs/themes/THEME-PACKAGE.md)。想自己配色，可以跟着[主题设计教程](docs/themes/THEME-DESIGN.md)制作「藤紫」主题。[中英文界面](docs/LauncherSettings.md#界面语言)仍在常规设置切换。

- [启动器更新](docs/PlayerServices.md#更新启动器)支持手动检查 GitHub 上的最新稳定版，也可以设置为每次启动时自动检查。安装包通过校验后，你可以确认安装。ZML 会先备份当前程序，再进行更新。

## 从源码构建

ZML 使用 C++23 和 Qt 6 Widgets 开发，由 [huy264128-netizen](https://github.com/huy264128-netizen) 维护，采用 [GPL-3.0-only](LICENSE) 许可证。

在 Linux 上构建前，请先安装以下依赖。

- CMake 3.20+ 和支持 C++23 的编译器
- Qt 6.9+（含 Concurrent、NetworkAuth、Widgets 和 LinguistTools）、Qt6Keychain、LibArchive 和 zlib
- JDK 17+（含 JNI 头文件和 `javac`）
- Linux 原生构建默认包含[实验性沙盒](docs/Sandbox.md)，需要 Rust 1.89+、Cargo、Python 3、pkg-config、OpenSSL 和 libseccomp 开发文件。首次构建会下载 Cargo 和 Maven 依赖。无需沙盒时可在配置命令后添加 `-DZML_SANDBOX=OFF`。
- 可选的壁纸加速需要 Qt GuiPrivate 和与 Qt 主次版本一致的 `qsb`。缺少时使用 CPU 渲染。

以上是编译启动器所需的环境。运行游戏时，请按 Minecraft 版本选择对应的 Java。

在仓库根目录运行以下命令。

```sh
cmake -S . -B build
cmake --build build -j2
./build/zml
```

[文件下载](docs/DownloadManager.md)使用 aria2。Linux 下可通过系统包管理器安装。

[Windows 构建与打包](docs/WindowsBuild.md) · [语言设置与翻译维护](docs/LauncherSettings.md#界面语言) · [自动构建与发行](docs/CI.md)

## 反馈与文档

欢迎在 [Issues](https://github.com/huy264128-netizen/zml-launcher/issues) 里反馈问题或提出建议。报告故障时，请附上游戏版本、加载器、Java 版本和复现步骤。上传日志前，请先移除账号信息、令牌和授权回调地址。

- [术语表](docs/Terminology.md) · [实例分组](docs/InstanceNodes.md) · [Java 自动匹配](docs/JvmScanner.md) · [JVM 参数](docs/JvmArgs.md) · [登录与启动](docs/OfflineLaunch.md)

- [账号数据与隐私](docs/Privacy.md) · [微软登录](docs/OAuth.md) · [登录验证源码](src/Account/OAuth.cpp) · [启动检查源码](src/GameRunner/OfflineLaunchController.cpp)

## 游戏文件与许可证

ZML 从 Mojang 的版本清单获取原版游戏信息，按需下载游戏文件。发行包不含游戏客户端、资源或玩家存档。使用游戏须遵守 [Minecraft EULA](https://www.minecraft.net/en-us/eula) 和 [Minecraft Usage Guidelines](https://www.minecraft.net/en-us/usage-guidelines)。

ZML Launcher 采用 GNU General Public License 第 3 版（GPL-3.0-only），与项目依赖的 Qt Network Authorization 模块的开源授权一致。详见 [GPLv3 许可证全文](LICENSE) 和 [Qt 官方许可说明](https://doc.qt.io/qt-6/licensing.html)。

第三方组件沿用各自的许可证，包括采用 [MIT 许可证的 MaoTL](include/MaoTL/LICENSE)。发行时提供项目许可证、对应源码及第三方许可信息。
