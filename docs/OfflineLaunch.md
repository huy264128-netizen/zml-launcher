# 登录与启动游戏

首页使用左右布局：左侧是游戏目录、实例树和底部启动按钮，右侧是堆叠内容区及底部标签。
右侧提供“下载管理”和“游戏日志”两个底部标签；下载页展示本页安装器发布的真实安装任务，外层“下载预览”仍为独立演示页。
账号、Java 和运行方式设置通过“启动设置”弹窗访问。游戏日志页已明确标记查看器为临时实现，目前提供只读文本显示和清空。
启动入口会检查实例要求的版本，缺失原版时通过安装器下载后启动。已有版本的依赖缺失仍显示具体路径，不自动修复。
首页版本选择仍来自本地扫描；创建尚未安装的独立实例可通过下面的代码接口启动。

## 使用

1. 构建并运行 `zml`，进入首个“首页”标签。
2. 选择包含 `versions`、`libraries`、`assets` 的完整 `.minecraft` 目录，点击“加载”。
3. 在左侧实例树双击选择版本，选择会保存并在重新加载目录时恢复。
4. 点击“启动设置”，选择“登录微软账号”，在系统浏览器中完成登录。等待验证游戏所有权、玩家资料并保存账号。
5. 选择 Java。界面会从常见安装目录扫描候选；可以手动输入 Java 安装目录或可执行文件路径。
6. 确认“运行目录”和运行方式，关闭设置后点击左侧底部“启动游戏”。

游戏始终使用实例自己的 gameDir：版本实例为 `versions/<名称>`，独立实例为 `instances/<名称>`。
存档、模组、设置和游戏日志使用此目录；libraries/assets 等依赖仍从所选游戏根目录读取。
不提供关闭隔离的选项，旧配置中的 `isolateGameDirectory` 被忽略，并在保存实例配置时移除。
共享根目录中已有的存档和设置不会自动迁移。

独立 JVM 可反复启动，停止时先请求退出再按 Runner 的超时策略强制结束。
内嵌 JVM 每进程只能创建一次，停止需要游戏响应；已拦截常规 Java exit/halt，
但 JVM/native 崩溃或绕过保护的系统退出仍可能关闭启动器。
选择内嵌模式前，界面会显示这些影响。

准备阶段的文件检查和解压在后台执行，期间界面继续处理事件；实例树和启动设置暂时禁用。
“停止”可取消待启动任务，但会等待当前本地检查结束再丢弃结果，不会中途杀死准备线程。
运行阶段显示 stdout/stderr，按 UTF-8 流式解码；支持跨日志块的字符及清空日志。
失败会恢复启动按钮，便于补齐文件或更换 Java 后重试。

## 账号与配置

启动器只接受已验证的微软账号。已保存账号在重启后需要联网刷新，游戏访问令牌临近过期时也会刷新。验证失败会停止启动。历史离线账号记录不会被当作凭据。详见[账号数据与隐私](Privacy.md)。

启动设置保存在应用目录的 `dotMinecraft.json` 和实例的 `zml/config.json`。前者记录游戏根目录与 `launchMode`，后者保存 `selectedJvm`、`selectedOnlineAccount` 和 `selectedAccountType`。实例 JVM 参数仍在 `zml/jvmArgs.json` 中。

## 代码接口

`TabManager::setupTabView(QTabBar *, QStackedWidget *)` 支持独立标签栏和堆叠页面，
首页用它将标签放在右侧内容下方，注册下载列表和临时日志页。重新加载目录前会先销毁树，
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
minecraft->launchMode = "process"; // 或 "jni"；保存目录列表时持久化
const Profile &profile = player; // 必须提供已验证的启动快照
minecraft->launchInstance(instance, profile, controller, installer);
// controller / installer 需要保持有效；从 controller 接收状态、错误、日志和 finished。
```

先重新读取原关联目录的版本 JSON，再按 `requiredVersion` 搜索磁盘上的匹配版本；
版本内容匹配忽略 requiredVersion 中的 managed 存储标志，但独立实例只接受目录名以
`[Managed]` 开头且 ZML 配置 `managed: true` 的版本；匹配、关联和启动准备均检查该限制。
`Instance::versionAsInstance` 默认 false（独立实例），扫描 versions 得到的兼容实例设为 true，
因此普通版本仍可作为自己的实例启动，不会被独立实例自动复用。
缺失原版时获取官方清单，统一安装到 `versions/[Managed]<Minecraft 版本号>`，
写入 `managed: true`，安装成功后重新关联版本并在后台准备。
例如 1.21.1 安装为 `[Managed]1.21.1`，目录内 JSON/JAR 也使用该名称，上游 JSON 的 id 不改写。
托管版本保留在版本库中，不再扫描成可直接选择的普通实例；旧版只有 managed 标志但没有前缀的版本不符合独立实例引用条件。
加载器自动安装尚未实现，缺失加载器、损坏的原关联 JSON 或目标目录冲突会报错，不覆盖。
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
窗口测试以 offscreen 模式检查顶部标签、最小化/关闭和拖动事件入口；系统实际拖动仍需桌面验证。
自动测试显式禁用桌面平台主题插件，避免依赖本机 KDE/DBus 服务。

真实游戏请从首页登录并验证。自动测试使用独立的 Java 测试类，不提供用模拟账号启动本机游戏的选项。
