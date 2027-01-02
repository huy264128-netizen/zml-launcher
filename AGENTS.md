# 项目协作说明

## 项目现状

ZML Launcher（ZML）是一个使用 C++23、Qt 6 Widgets 开发的 Minecraft 启动器。目前包含微软账号启动页、JSON 配置组件、实例与版本关联、本地启动准备和 JVM/JNI Runner。首次设置、Java 自动选择、启动诊断、服务器收藏及单次 Quick Play 已接入，说明见 `docs/LauncherSettings.md`。Modrinth 下载支持递归解析必需前置。真实账号全流程、进入世界及 Windows 实机尚待验证。

## 代码位置

- `src/Main/main.cpp`：创建 `QApplication`，通过 `registerLauncherPages()` 注册首页、实例管理、下载中心、资源下载、助手和设置（`SettingsPage`）标签，再启动主窗口。
- `include/Gui/`、`src/Gui/`：无边框主窗口、顶部栏、标签注册和页面切换、启动页 `HomePage`，以及下载卡片和列表。登录与启动说明见 `docs/OfflineLaunch.md`。
- `include/AppContext/`、`src/AppContext/`：运行环境和配置文件路径，以及 JSON 配置管理器。`AppContext` 启动时注册并读取在线、离线账号列表；`scanJvm()` 扫描常见 Java 安装目录，通过 `release` 文件读取信息并合并到 JVM 列表，不运行 Java、不自动写入配置。
- `include/Account/`、`src/Account/`：账号资料接口和令牌模型。`Profile::launchAccount()` 提供多态启动快照，由 MinecraftAuthSession 在验证游戏权益和玩家资料后生成。历史离线账号不能启动。
- `include/GameInstance/`、`src/GameInstance/`：游戏目录、实例及版本模型。`Version::loadJson()` 递归解析本地版本 JSON；`prepareLaunch()` 校验文件、解压 natives 并生成 `LaunchPlan`，不访问网络。说明见 `docs/Version.md`。
- `include/GameRunner/`、`src/GameRunner/`：外部 Java 进程和同进程 JNI 启动后端，均接收 `LaunchPlan` 快照。`JniGameRunner` 动态加载所选 JVM，在工作线程中运行 Java 桥接类。说明见 `docs/JniGameRunner.md`。
- `include/InstallVersion/`、`src/InstallVersion/`：清单获取与原版文件安装。`installVanilla()` 下载原版并最后发布 JSON；`installJson()` 修复本地版本及已有父版本的依赖；`ManagedInstall` 为实例管理与启动补装共用的安装流程，支持 Forge、NeoForge、Fabric、LiteLoader、Rift、CleanroomLoader 和 OptiFine 单加载器。任务/进度/完成信号见 `docs/GameInstaller.md`，实例管理安装任务接入首页下载列表。
- `include/Download/`、`src/Download/`：共享下载任务、下载后端接口，以及自管 aria2 RPC 进程。Linux 安装实现位于 `src/Download/linux/`；Windows 在 `src/Download/win/` 用 Qt Network 下载 x64 上游包或 ARM64 原生构建到本地应用数据目录，校验后使用系统 PowerShell 解压。使用说明见 `docs/DownloadManager.md`。
- `scripts/build-windows.py`：Linux/MinGW x64 静态 SDK、程序和便携 ZIP 的分阶段构建；上游版本及 SHA-256 固定在 `cmake/windows-dependencies.json`，使用同版本宿主 Qt 工具及目标 JNI 头文件。发布包附项目和依赖源码/许可证，并检查 GUI 子系统、导出和系统 DLL 依赖；说明见 `docs/WindowsBuild.md`。
- `CMakeLists.txt`：自动收集 `src/<模块>/*.cpp`、`include/<模块>/*.hpp`，链接 Qt6 Core、Concurrent、Gui、Network、NetworkAuth、Widgets 和 Qt6Keychain；平台源码目录支持 Windows 和 Linux。

## 构建与验证

需要 CMake 3.20 及以上、支持 C++23 的编译器、Qt 6.9 及以上（含 NetworkAuth、Concurrent）、Qt6Keychain、LibArchive 和 JDK 17 及以上（含 JNI 头文件和 javac，用于构建 Java 8 兼容的内嵌桥接类）。可在仓库根目录运行：

```sh
cmake -S . -B build
cmake --build build -j2
```

OAuth 本地模拟测试见 `docs/OAuth.md`。修改界面后，除编译外还应手动检查顶部标签切换、窗口拖动、最小化和关闭按钮。

## 修改约定

- 公共头文件放在 `include/<模块>/`，实现放在 `src/<模块>/`；新增文件应符合 `CMakeLists.txt` 的收集路径。
- GUI 页面按 `TabManager::createTab()` 的顺序注册；顶部标签和 `tabContents` 使用相同索引。窗口使用这些页面时，`TabManager` 必须保持有效。
- `KVConfigManager` 绑定变量引用，`ArrayConfigManager<T>` 绑定列表引用；被绑定对象必须比管理器存活更久。改动配置字段时，同时检查绑定、默认值和读写的 JSON 结构。
- `ArrayConfigManager<T>` 构造时调用 `T::configureConfig(ArrayConfigManager<T>&)` 注册字段；新增数组配置类型时，在该类型中声明并实现这个静态方法。
- 配置文件不存在时，`KVConfigManager` 恢复绑定时的默认值，`ArrayConfigManager<T>` 保留列表当前值；`AppContext` 直接读取所有已注册的管理器，无需另存文件路径列表。
- 数组配置中的敏感 `QString` 字段通过 `bindKeychain()` 注册，不能同时用 `bind()` 写入 JSON。启用时还需设置稳定的 Keychain 命名空间，并用 `bindKeychainIdentity()` 注册唯一且持久的元素 ID。调用方应使用 `readAsync()` / `writeAsync()` 的完成回调处理结果；系统 Keychain 不可用时不会回退为明文。
- 在线账号的 `refreshToken` 存在 Keychain，`uuid` 是稳定 ID；其他账号元数据写入 `onlineProfiles.json`。离线账号写入 `offlineProfiles.json`。在线账号读写是异步的，使用列表或依赖写入结果前需等待操作完成。
- `DotMinecraft::selectedInstance` 是实例名称，双击真实实例后通过 `selectInstance()` 原子保存到 `<游戏根>/zml/instanceSelection.json`；保存成功才更新内存及发送组件的 `instanceSelected` 信号。初始化扫描后恢复，不存在的实例或非法配置清空选择。双击集合不选中版本，也不自动启动游戏。
- `InstanceTreeWidget` 持有 `DotMinecraft &`，目录对象须比组件存活更久；创建、重命名和移动先在候选关系上校验，再调用 `setInstanceNodes()` 保存成功后提交内存并刷新。禁止在保存失败时先修改树；实例和根目录不能重命名，根目录不能移动。不再提供三个按钮或独立操作栏，创建/重命名/移动统一使用右键菜单；支持同树内拖放到集合/根目录/空白区域，必须绕过 Qt 默认的先改模型行为，保存成功后再刷新。首页左侧已接入树，双击选择同步启动目标；切换目录前必须先销毁树，再替换其引用的 DotMinecraft。
- `HomePage` 使用水平布局：左侧垂直排列实例树和底部启动区；右侧通过 `TabManager::setupTabView()` 组合 QStackedWidget 与底部 QTabBar，包含下载管理、游戏日志、运行监控、实例启动设置（含 GraalVM 开关）、服务器和启动诊断；全局设置由顶栏 `SettingsPage` 统一承载，包含常规、Java 运行时、游戏账号、下载与网络、AI 助手、云存储、存储与备份和启动器更新八个分类；日志查看器在界面和代码中明确标记为临时实现。本页安装器的 `installationTaskAdded` 显式接入列表。
- `InstanceManagementPage` 左侧为游戏目录下拉框、新建目录和实例树，右侧为版本/加载器网格；新建目录默认 `applicationDirPath()/.minecraft`。新建实例默认存入 `instances/<名称>`，仅新建时可勾选“作为版本”存入 `versions/<名称>`。新建版本入口通过继承托管依赖生成；已有版本实例的 Minecraft/加载器信息只读，UI 禁用选择与保存，storeInstance 同样拒绝修改，保留对 JSON/JAR 的侵入式修改。独立实例在自身配置保存 VersionSpec，可更改依赖；更改 Minecraft 清空加载器选择。通过 `DotMinecraft::storeInstance()` 校验后保存，安装成功前不改实例关联；所有名称跨实例、版本和集合去重。说明见 `docs/InstanceManagement.md`。
- GUI 和安装业务依赖 `DownloadManager`；`HomePage` 通过构造函数接收下载管理器，应用入口创建当前唯一生产后端 `AriaManager` 并保证其比页面存活更久。Windows aria2 引导安装仍由 `AriaInstaller` 直接使用 Qt Network。
- `DownloadTaskPtr` 使用 `QSharedPointer`，任务与下载管理器在同一 Qt 线程访问。GUI 监听 `taskChanged`，按需调用 `refreshTask` 更新进度。Linux 安装表先匹配 `ID`，再依次匹配 `ID_LIKE`；提权仅通过 `pkexec` 执行固定包管理器和参数，不经过 shell。安装完成前需保持管理器存活。
- `DownloadListWidget` 用 `addTask()` 显式添加任务，内部复用 `DownloadTaskWidget` 并自动刷新未结束的任务；删除或清空卡片只影响展示，不会取消后端下载。
- aria2 的查找统一使用 `AriaInstaller::executablePath()`；Windows 优先本地数据目录，其次 `PATH`。Windows 自动下载支持 x64、ARM64；ARM64 使用 minnyres/aria2-windows-arm64 的原生构建。更新发布版本时同步核对下载地址、压缩包目录布局和 SHA-256，不要将 x64 模拟执行标成 ARM64 原生支持。
- `JniGameRunner` 每个进程仅允许尝试创建一次 JVM；`terminate()` 和析构只请求中断游戏线程组，不能单独强制停止嵌入式 JVM。不要在 GUI 线程等待 `DestroyJavaVM()`，不要使用 `QThread::terminate()`。它不改变进程 cwd；相对 classpath 和 Java 的 `user.dir` 使用实例目录，JNI/native 路径应由调用方使用绝对路径。
- Java exit/halt 通过重新绑定 OpenJDK `Shutdown.halt0` 拦截，回调用 JNI 抛 Java `ThreadDeath`，不能抛 C++ 异常跨越 JVM 栈。记录首次退出码，等待 DestroyJavaVM 后通知；绑定失败拒绝执行游戏 main。该方法属 JDK 内部接口，不能宣传为 native 崩溃隔离或支持同进程重建 JVM。
- `Version::loadJson()` 失败不覆盖旧数据；版本 JSON 与 ZML 配置分开。`prepareLaunch()` 是同步本地操作，实例 JVM 参数优先于子、父版本；缺失文件返回错误，不下载。`LaunchPlan::nativeWorkspace` 共享管理本次 natives 目录，Runner 及 JNI 工作线程必须保持租约，不能提前手动删除。
- Forge/NeoForge 安装通过官方 Maven installer + SHA-1，提取与本地 Java 处理器均在后台；仅执行客户端处理器，DOWNLOAD_MOJMAPS 改走 DownloadManager。不得忽略处理器输出哈希（系统 zlib-ng 可能产生差异），全部成功后再发布 JSON、更新 Version。GameInstaller::javaHome 可指定处理器 Java；目标需为干净原版，传入 Version/AppContext 须存活且不移动到完成/失败。OptiFine 仅运行用户明确选定的可信本地安装包，旧 LiteLoader 构建和 Rift 历史依赖可能需要从备份恢复。
- 安装器与启动准备共用 `Version::installationPlan()`，不要另外实现不一致的平台/依赖筛选。所有下载经 DownloadManager，校验和原子发布在后台；任务对象始终在 Qt 所属线程访问。安装只下载 native JAR，解压仍在 prepare 阶段。失败/析构后在途下载的暂存目录需保持到任务结束。installJson 的 Version 引用必须保持有效且不移动到完成或失败通知。
- 启动入口接收 `const Profile &`，在调用线程通过虚函数 `launchAccount()` 校验并取得值快照；异步查询、安装及准备不能捕获账号引用或复制基类造成切片。微软账号认证尚未完成时返回明确错误，不能回退为离线。
- `DotMinecraft::instanceNodes` 用 `ArrayConfigManager<InstanceNode>` 保存 `parent`/`child` 逻辑分组到 `<游戏根>/zml/instanceNodes.json`；扫描实例后加载，未归属节点在根目录。集合不能与真实实例重名，禁止实例作父集合、重复归属和循环；补齐隐式根后必须全部可达。初始化及手动读取失败或数据不合法时清空内存分组，不立即覆盖磁盘文件。分组不移动实例文件，说明见 `docs/InstanceNodes.md`。
- `DotMinecraft::launchInstance()` 通过控制器检查磁盘版本，缺失原版时用 `GameInstaller` 以 managed=true 安装后启动，默认名为 `[Managed]<Minecraft 版本号>`，重名时在完整名称后依次追加 `-2`、`-3` 等；独立实例在匹配、关联和启动准备时检查版本加载状态和托管标志。目录名不决定托管身份。`Instance::versionAsInstance` 默认 false，versions 扫描的普通实例设为 true；托管版本仅进入版本库，不作为普通实例展示。`launchMode` 为 `process`/`jni`，随目录列表持久化。取消安装阶段只取消后续启动，不取消已提交下载。缺失的单加载器可随托管原版补装，OptiFine 需要在实例管理页选择本地包。
- `Instance::usingVersion` 为共享不可变快照，不能改回指向 QList 元素的裸指针。`generateBootArg()` 返回 LaunchPlan；GUI 用 `OfflineLaunchController` 在后台准备，线程只消费快照，不访问 AppContext/GUI。准备取消等待当前检查结束，不能强制终止线程。
- 旧离线资料仅用于兼容。启动必须使用通过认证且未过期的微软账号快照。刷新失败不得回退；账号变更等待 Keychain 异步完成。实例始终使用各自的 gameDir（versions/<名称> 或 instances/<名称>），不提供关闭隔离或共用根目录运行的模式；旧 isolateGameDirectory 配置忽略并在保存时清理。实例配置及 JVM 参数始终位于各自实例的 zml 配置目录。
- 注释描述实际行为和必要的约束。预留接口应明确标明尚未实现，不要把 `README.md` 中的计划功能写成已完成。
- 保留工作区现有改动；修改前先查看 `git status`，不要覆盖其他人的未提交内容。

## 发布与更新说明

- 每次推送正式版本前，对照上一正式标签至本次提交的实际改动，先写好并提交 `docs/releases/vX.Y.Z.md` 中文更新说明，再创建同名附注标签。面向用户说明新增功能、修复、已知限制及必要的升级操作，不把计划或未经验证的结果写成已完成。
- 发布脚本将对应版本的更新说明放在 GitHub Release 正文开头，保留安装、校验和源码信息。发布后核对远端标签、构建状态及正文。若标签已推送，补改该 Release 的说明，不移动或重建已发布标签。
