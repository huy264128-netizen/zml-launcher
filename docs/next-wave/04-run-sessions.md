# 多实例运行会话

在首页选择实例并启动游戏后，可以切换到其他实例继续启动。打开“启动与运行”可切换会话、查看日志和运行监控。每个实例同一时间只允许一个活动会话。

## 调用边界

- 在 GUI 线程使用 `auto &runs = home->runSessions();`。管理器由首页持有。`AppContext` 和传给首页的共享 `DownloadManager` 须比首页存活更久。现有 `OfflineLaunchController::start`、`startInstance` 与 `DotMinecraft::launchInstance` 仍可用于原有独立调用。应用内的多会话调用统一走管理器，直接调用旧入口不会进入首页队列。
- `runs.start(root, instance, profile)` 返回 `std::expected<QUuid, QString>`。ID 代表已受理的请求，准备也可能马上失败。读取 `find(id)`、`sessionChanged`、`sessionFinished(id, code)`，或订阅下文的进程事件。拒绝重复启动时返回错误，原会话保持不变。若调用方须先保存启动配置，先执行 `RunSessionManager::reserve(root.dotMinecraftDirectory, instance.directory)`，写入成功后将 `std::move(*held)` 作为第四个参数交给 `start`，不要在调用方保留锁副本。
- `find(QDir)`、`find(QUuid)`、`sessions()`、`activeCount()`、`isActive(QDir)`、`hasActiveInRoot(QDir)` 提供查询。活动包括排队、刷新、准备和停止中。`isInstalling()` 还包含取消启动后管理器内继续执行的托管安装。`RunSession` 提供 `phase()`、`status()`、`processId()`、`elapsedMs()`、`exitCode()`、`stopped()`、`error()`、`errorPath()`。结束后 PID 仅用于展示。`controller()` 用于读取或订阅 ZML Host 监控与日志。
- `stop(id)`、`stopAll()` 通过各自的控制器停止。`forget(id)` 只能移除已结束记录。每个目录保留最近一次运行，最多保留六个已结束目录，活动会话不被淘汰。重启分配新 ID，并清空该目录原日志和监控。异步回调持有运行 ID，每次回调重新查找，避免缓存会被复用或删除的指针。
- `sessionPrepared`、`sessionChanged`、`sessionRemoved` 服务于内存视图。`instanceResolved` 只回填匹配目录和所需版本的关联。下载任务由共享下载管理器统一展示，`installationStateChanged` 用于更新全局操作状态。
- `refreshRequired(runId, accountUuid)` 由首页串行处理，核对原账号、正版权益和资料，只有系统钥匙串异步保存成功才执行 `resumeAfterRefresh(runId, profile)`。失败走 `failRefresh` 并回滚，既不使用另一账号也不回退到明文。若两个请求需要同一个账号，后者复用已成功保存的验证结果。`javaRequired(runId, major, updating)` 由非模态提示按顺序处理，同一 Java 主版本成功登记后可共同续跑。取消提示只终止当前请求。`resumeAfterJava` 和刷新续跑都重新进入目录校验队列。
- 运行中的会话不持有界面账号引用。启动时在调用线程生成已验证的账号值快照，冻结实例、运行方式、GraalVM 开关、手动 Java 和单次 Quick Play 目标。后台刷新不会替换另一个实例当前选择的账号。账号增删、全局设置与依赖修复受忙碌状态保护。

## 目录与并发

实例必须实际位于所选根目录的 `instances/<名称>` 或 `versions/<名称>`。使用规范路径和 `File/HardLink.hpp` 的目录身份共同判断，同名的不同根可同时运行，同一实例的路径别名不能重复启动。按目录身份复核排队、安装、续跑与启动准备结果。版本绑定实例的关联文件缺失时要求重载，避免以同一基版的另一实例代跑。

1. 启动设置保存前即申请 `InstanceModLock`、`<根>/zml/.lifecycle-<相对路径 UTF-8 的 SHA-256 小写十六进制>.lock` 和 `<实例>/zml/cloud-sync.lock`。锁持续到准备结束或进程退出。Linux 通过 `/proc/self/fd` 固定锁父目录，防止旧目录改名后释放别的目录里的同名锁。拒绝不安全的锁路径。准备线程也持有租约，销毁页面时不会提前开放正在检查的目录。
2. 同一游戏根的版本查询、托管补装和文件准备串行。检查或准备时持有 `<根>/zml/install.lock`，托管安装时由现有 `GameInstaller` 自行加锁，发布后重新取得读取期间的锁。后续会话重新查磁盘以复用已安装的依赖。已有外部安装时不阻塞 GUI，排队请求可单独取消。不同根可同时准备。
3. 登录、Java 等待与实际游戏运行均释放共享安装锁。已提交的安装在取消启动后继续收尾，其他队列等待发布完成。首个下载失败后，等待者可独立重试。不同 JVM 或 ZML Host 分别使用各自的 `QProcess`、日志和停止通道。ZML Host 的入口仍为 `--jni-worker`，启动器主进程不创建游戏 JVM。

## 进程事件

`gameStarted(const QString &instancePath, const QUuid &runId)` 在操作系统确认创建游戏进程或 ZML Host 后发出。`gameExited(const QString &instancePath, const QUuid &runId, int exitCode, bool stopped)` 在对应会话释放锁后发出一次。准备失败、排队取消和未创建进程的情况只发 `sessionFinished`。事件里的规范绝对路径和运行 ID 是关联依据。手动停止、异常或非零退出由[实例自动化](05-instance-automation.md)复核同步策略。

## 限制

- 进程监控只采样本次子进程，单个核心满载为 100%，读不到时缺省。JNI 需要支持 JVMTI 的宿主才有线程快照。原生采集加编译按一个会话计算，编译期间不复用采集进程的 PID 采样。最终上报的是该会话的结束码。
- 日志和 JNI 快照会过滤当前会话访问令牌的原始文本，包括跨读取块的连续日志。无法识别任意编码、截断或第三方刻意改写的敏感文本。日志与监控历史只留在本次启动器的内存中。
- 不同进程之间依赖共同遵守文件锁。已有安装可能继续占锁到结束，等待者可取消。Linux 锁目录固定依赖可用的 `/proc/self/fd`，不可访问时拒绝启动。宿主异常被外部强制终止时不能保证执行退出回调。

## 测试

在仓库根目录运行以下命令。

```sh
cmake -S tests/run-sessions -B build/run-sessions-tests
cmake --build build/run-sessions-tests -j2
ctest --test-dir build/run-sessions-tests --output-on-failure
```

测试使用本机 JDK 构建的临时 Java 程序，覆盖独立进程、ZML Host、混合运行、重复启动、停止和重启。
