# 登录与启动游戏

左侧图标栏用于切换功能页面，顶栏提供主题、设置和账户中心。运行管理和设置的分类导航位于内容区上方。首页左下角显示启动按钮，右侧实例库用于切换目录和实例。
双击右侧实例库中的实例，可切换启动目标。如果该实例正在运行，日志和监控也会切到对应会话。单独切换查看的会话不会改变启动目标。

“实例管理 → 启动设置”标签可设置当前实例的账号、Java 和 GraalVM 开关，以及当前游戏目录的运行方式。游戏日志页的临时查看器支持按级别着色和筛选。
启动入口会检查实例要求的版本，按需补装原版和单个加载器。已有版本的依赖缺失时显示具体路径，可在[启动诊断](LauncherSettings.md)中确认修复。

## 使用

1. 构建并运行 `zml`，进入首个“首页”标签。
2. 选择包含 `versions`、`libraries`、`assets` 的完整 `.minecraft` 目录，点击“加载”。
3. 在右侧实例树双击选择实例，选择会保存并在重新加载目录时恢复。
4. 在“启动设置”中点击“管理账号…”，选择登录微软账号，在系统浏览器中完成登录。等待验证游戏所有权、玩家资料并保存账号。
5. 保留自动匹配或手动输入 Java 安装目录、可执行文件路径。可点击[安装或更新](JavaRuntime.md) 获取兼容 Java。自动匹配找不到 Java 时，启动器默认先询问，安装完成后继续启动。需要时可在此编辑实例 JVM 参数。
6. 确认“运行目录”和运行方式，可单独保存设置。返回首页点击左下角“启动游戏”，也可以使用“运行管理 → 服务器”直接加入。

游戏始终使用实例自己的 gameDir：版本绑定实例为 `versions/<名称>`，独立实例为 `instances/<名称>`。
存档、模组、设置和游戏日志使用此目录；libraries/assets 等依赖仍从所选游戏根目录读取。
不提供关闭隔离的选项，旧配置中的 `isolateGameDirectory` 被忽略，并在保存实例配置时移除。
共享根目录中已有的存档和设置不会自动迁移。

日常游玩可选「标准启动」，在「运行监控」中查看 CPU 和内存占用。排查卡顿时，选择「[ZML Host](JniGameRunner.md)」并关闭 GraalVM，即可查看 Java 堆内存和垃圾回收情况。运行方式适用于该游戏目录下的所有实例。

首页支持[多个实例同时运行](next-wave/04-run-sessions.md)。点击「停止游戏」只会停止选中的实例。若游戏未及时退出，启动器会强制结束该实例的进程。请先在游戏内保存进度。

要试用 [GraalVM Native Image](NativeImage.md)，选中目标实例后，在「实例管理 → 启动设置」中勾选「使用 GraalVM 启动（实验性）」并保存。
ZML 沿用目录的运行方式，自动决定采集构建还是直接运行。首次采集后请在游戏内正常退出，等待编译结束。

准备阶段的文件检查和解压在后台执行，期间界面继续处理事件；实例树和启动设置暂时禁用。
“停止”可取消待启动任务，但会等待当前本地检查结束再丢弃结果，不会中途杀死准备线程。
失败会恢复启动按钮，便于补齐文件或更换 Java 后重试。

配置好实例和微软账号后，也可以通过 `zml --launch --instance "生存"` 从命令行启动。
启动器自动刷新游戏令牌，详见[命令行启动已保存的实例](JniGameRunner.md#命令行启动已保存的实例)。

## 游戏日志

切换到“运行管理 → 游戏日志”即可查看运行输出。查看器按 UTF-8 流式解码，识别常见的
`[时间] [线程/级别]` 文本和 Log4j XML 事件。INFO 标签为蓝色，WARN 为橙色，ERROR 为红色，
FATAL 为紫红色。Java 异常堆栈随错误显示，支持 ANSI 和 Minecraft `§` 常用颜色及样式码。

- 在级别下拉框中选择单一级别、“警告及以上”或“错误及以上”。未识别级别的行归入“其他输出”。
- 按 `Ctrl+F` 输入关键词，按行匹配可见文本，不区分大小写。级别与关键词可组合使用，同时作用于历史和新输出。
- 向上滚动时可停留在旧日志，回到底部后继续跟随输出。查看器最多保留 10,000 个文本块，包含末尾未换行的文本。
- 清除关键词并选择“全部级别”可恢复保留的日志。“清空日志”和重新启动会清除查看器的历史和未完成的输出，不删除磁盘日志。

## 运行监控

在启动设置中关闭 GraalVM，选择“ZML Host”并启动游戏，切换到运行管理中“游戏日志”旁的“运行监控”。
页面约每秒更新 JVM 运行时间、堆与非堆内存、活动线程、已加载类以及累计 GC 次数和耗时。
曲线显示最近 60 秒的已用堆内存，纵轴按这段时间的已提交堆内存峰值缩放。约 5 秒没有新数据时会显示提示。

点击“抓取快照”后，可按线程名或状态筛选，选择线程查看从栈顶开始排列的调用栈。
快照只在点击时更新，切换标签不会清空。退出后保留最后的读数和快照，下一次启动准备时清空。
Java 运行数据仅在 ZML Host 的 JVM 模式下提供。开启 GraalVM 后仍可查看进程的 CPU 和内存占用。采样范围和快照限制见 [ZML Host 说明](JniGameRunner.md)。

## 账号与配置

启动器只接受已验证的微软账号。已保存账号在重启后需要联网刷新，游戏访问令牌临近过期时也会刷新。验证失败会停止启动。历史离线账号记录不会被当作凭据。详见[账号数据与隐私](Privacy.md)。

安装或准备期间登录过期时，控制器向首页请求刷新原账号。首页等待重新验证和钥匙串保存成功，控制器检查 UUID 后，使用原实例快照重新生成启动参数，最多重试一次。取消、账号不匹配或再次过期都会结束本次启动。未接入 `refreshRequired` 的调用方会收到过期错误。

启动设置保存在应用目录的 `dotMinecraft.json` 和实例的 `zml/config.json`。前者记录游戏根目录与 `launchMode`，后者保存 `selectedJvm`、`useGraalVM`、`selectedOnlineAccount` 和 `selectedAccountType`。实例 JVM 参数仍在 `zml/jvmArgs.json` 中。

## 代码接口

`TabManager::setupTabView(QTabBar *, QStackedWidget *)` 支持独立标签栏和堆叠页面，
运行管理用它在内容上方提供游戏日志、运行监控、服务器和启动诊断。重新加载目录前会先销毁树，
然后替换目录对象，避免树组件持有失效的引用。

`HomePage(context, downloads)` 接收 `DownloadManager &`，不创建具体下载后端。
应用入口目前创建唯一的生产后端 `AriaManager` 并注入，下载管理器必须比页面存活更久。

`AppContext::initializeInstances()` 发现版本 JSON 后关联 `Version`，解析失败保留错误信息供界面显示。
`Instance::usingVersion` 使用共享的不可变版本快照，不再指向 QList 内部地址，刷新或复制实例不会使活动任务悬空。

```cpp
auto minecraft = DotMinecraft::open(QDir(gameRoot), context);
if (!minecraft || minecraft->instances.isEmpty()) return;
auto instance = minecraft->instances.first();
instance.selectedJvm = javaHome;

// player 来自 MinecraftAuthSession::authenticated。
if (!player.launchAccount()) return;
// 同步准备接口；调用方须避免在 GUI 线程中执行大量文件检查。
auto plan = instance.generateBootArg(player); // expected<LaunchPlan, VersionError>
```

`DotMinecraft::launchInstance()`、控制器入口和 `Instance::generateBootArg()` 均接收 `const Profile &`，
通过虚函数 `Profile::launchAccount()` 获取 `expected<LaunchAccount, QString>`。
账号校验及转换在调用线程完成，查询、下载和后台准备只捕获值快照，不保留账号引用，
因此账号对象只需在入口调用期间有效。在线认证尚未完成时，微软账号实现返回明确错误，不会回退为离线。
GUI 由控制器持有目录/实例快照，并在所属 Qt 线程创建 Runner：

```cpp
GameInstaller installer(downloadManager, owner, false); // downloadManager 必须比 installer 存活更久
OfflineLaunchController controller(context, owner);
minecraft->launchMode = "process"; // 可用 process 或 jni，GraalVM 开关取自 instance.useGraalVM。
const Profile &profile = player; // 必须提供已验证的启动快照
minecraft->launchInstance(instance, profile, controller, installer);
// controller / installer 需要保持有效；从 controller 接收状态、错误、日志和 finished。
```

先重新读取原关联目录的版本 JSON，再按 `requiredVersion` 搜索磁盘上的匹配版本；
版本内容匹配忽略 requiredVersion 中的 managed 存储标志，但独立实例只接受已成功加载且 ZML 配置 `managed: true` 的版本；匹配、关联和启动准备均检查该限制。
`Instance::versionAsInstance` 默认 false（独立实例），扫描 `versions` 得到的版本绑定实例设为 true。
版本绑定实例可以直接启动，不会被独立实例自动复用。
缺失原版时获取官方清单，默认安装到 `versions/[Managed]<Minecraft 版本号>`，
写入 `managed: true`，安装成功后重新关联版本并在后台准备。
例如 1.21.1 安装为 `[Managed]1.21.1`，目录内 JSON/JAR 也使用该名称，上游 JSON 的 id 不改写。
托管版本保留在版本库中，不再扫描成可直接选择的普通实例。目录名不影响托管身份，已有目录无需改名。
单加载器版本的目录名追加 `-<加载器名>-<加载器版本>`。安装流程与实例管理共用 `ManagedInstall`，详见[安装说明](GameInstaller.md)。OptiFine 缺失时需先在「实例管理 → 基本设置」中选择可信的本地包。原关联 JSON 损坏会报错。自动安装的目标名称已占用时，在完整名称后依次追加 `-2`、`-3` 等，已有目录保持不变。
取消查询/安装阶段只取消后续启动，已提交的安装可继续完成。
`OfflineLaunchController::start()` 仍提供仅本地准备的入口。
同一控制器同时只允许一个准备/运行任务，支持 `stop()`，并发送状态、日志、错误和退出通知。
准备线程不访问 GUI、controller 或 AppContext；销毁页面后结果会被丢弃。

## 验证

```sh
cmake -S tests/offline -B build/offline-tests
cmake --build build/offline-tests -j2
ctest --test-dir build/offline-tests --output-on-failure
```

测试使用临时安装和 Java 主类，通过本机回环模拟认证服务，验证登录与所有权、启动参数、继承、natives、页面启动、
错误后重试、后台准备取消、运行停止、独立/JNI 后端以及配置恢复。
目录启动接口另覆盖缺失原版的清单获取、下载后启动、下载失败、取消、损坏 JSON 及未知启动模式。
窗口测试以 offscreen 模式检查顶部标签、最小化、关闭和拖动事件入口。另在 Linux 的 Xvfb 和 Openbox 桌面验证了标签切换、窗口拖动、最小化、还原和关闭。
自动测试显式禁用桌面平台主题插件，避免依赖本机 KDE/DBus 服务。

Linux 上可在配置时添加 `-DZML_TEST_KEYCHAIN=ON`，安装 Python 3、`dbus-run-session` 和 `gnome-keyring-daemon` 后运行
`ctest --test-dir build/offline-tests -R offline_accountKeychain --output-on-failure`。
该测试创建临时 HOME 和独立的 Secret Service，使用模拟账号检查重新加载、启动时刷新、保存新令牌、移除账号及钥匙串不可用时拒绝启动。它不访问用户的钥匙串。

启动游戏前请在“账户中心”中完成登录。自动测试使用独立的 Java 测试类，不提供用模拟账号启动本机游戏的选项。

### 真实账号验证

2026-12-25 在 Linux x64 上使用系统钥匙串中已保存的微软账号、Java 26 和原版 Minecraft 26.3 进行验证。测试使用临时配置和独立的游戏目录副本，启动器按正常流程将刷新的凭据保存到钥匙串。

1. 重启后先拒绝未验证的启动请求。通过首页刷新登录，依次完成微软令牌刷新、Xbox Live、XSTS、Minecraft 登录、Java 版权益和玩家资料验证。
2. 通过首页启动游戏，确认使用所选玩家的已验证身份。ZML Host 创建并保存单人世界，独立 JVM 重新打开同一存档。两种方式都能进入世界、移动、保存并以退出码 0 退出。
3. 退出后检查启动按钮恢复、会话释放和钥匙串重读。账号 JSON 未保存令牌，皮肤窗口能读取并预览所选玩家的皮肤。

本次使用 Xvfb 和 Mesa 软件渲染。首次浏览器授权、多人联机、硬件显卡和 Windows 实机不在本次验证范围内。
