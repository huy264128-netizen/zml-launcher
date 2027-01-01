# ZML Host（宿主启动）

在图形界面的「启动设置 → 运行方式」选择 **ZML Host** 后，启动器会为每次游戏启动创建独立的宿主进程。默认通过 JNI 加载 JVM。启用 [GraalVM Native Image](NativeImage.md) 后，宿主也可以直接加载已编译的原生共享库。

在 JVM 模式下，启动器使用 `launchMode = "jni"`，通过 `JniProcessGameRunner` 每次运行同一可执行文件
`zml --jni-worker`，工作目录为实例目录。宿主只初始化 QCoreApplication 和 JniRuntime，
不创建主窗口，不读取账号配置，也不调用 java 可执行程序。每个宿主只创建一次 JVM。
关闭游戏后可直接再次启动。首页可同时管理[多个实例的运行会话](next-wave/04-run-sessions.md)，每个实例一次只运行一个会话。

## 为什么命令行和图形界面使用不同的宿主

- **命令行只启动一次游戏**。使用 `--launch` 时，游戏结束后 ZML 随之退出。为了兼容 Steam 等外部程序，
  ZML 直接在调用方启动的进程内加载 JVM，让调用方可以通过同一个 PID 跟踪游戏运行时间和退出状态。
- **图形界面支持多次启动**。启动器自行管理游戏会话，无需让外部程序通过启动器 PID 跟踪某次游戏。
  用户可以在同一个窗口中反复启动游戏，也可以同时运行不同实例。由于每个进程只能尝试创建一次 JVM，
  GUI 每次使用独立的 JNI 宿主，游戏退出后主窗口仍可继续使用。

## 命令行启动已保存的实例

首次使用时，在 ZML 图形界面登记游戏目录，登录拥有 Minecraft Java 版的微软账号，
并保存实例的启动设置。随后可以直接运行以下命令，无需手动获取或传递 access token。

```sh
zml --launch --instance "生存"
zml --launch --instance "光影测试" --root "/home/player/Games/.minecraft"
zml --launch --help
```

- `--instance` 必填，使用实例名称。集合名称、任意目录、主类、JVM 参数和令牌均不能作为启动目标或附加选项。
- `--root` 可选，只能选择已登记的游戏根目录。省略时使用全局默认目录，未设置时使用唯一的游戏目录。有多个目录且没有默认值时需明确指定。
- 账号按实例绑定、全局默认、唯一已登录的微软账号依次选择。已指定的账号不可用时停止，避免误用其他账号。未指定且有多个账号时，请先在图形界面选择。
- 使用实例的版本、JVM 参数和 Java 设置。自动匹配时需要已安装的兼容 Java。缺少托管版本时沿用启动器的补装流程。本次强制使用 JNI，跳过 Native Image，保留原来的启动方式和 GraalVM 设置。

### 从启动设置复制命令

在「启动与运行 → 启动设置」选择实例。如果刚修改了账号或 Java，请先点「保存启动设置」。
点击 CLI 一栏的「导出启动命令」即可复制完整命令。导出不会保存设置或启动游戏。
Linux Wayland 下优先使用 `wl-copy`，退出 ZML 后仍可粘贴。未安装或执行失败时回退到 Qt 剪贴板，届时请在退出前粘贴。

命令通过绝对路径调用当前 ZML 可执行文件，在 Linux 下可粘贴到 Bash，在 Windows 下可粘贴到 PowerShell。
以下是 Linux 下的导出示例。

```sh
'/home/player/Games/zml' --launch --instance '生存' --root '/home/player/Games/.minecraft'
```

CLI 启动无需 `.desktop` 文件。命令包含实例名和游戏根目录，后续切换默认目录不会改变目标。
移动 ZML、移动游戏目录或重命名实例后请重新导出。
导出内容不含账号或令牌，但包含本机路径，分享前请检查。

### 认证与退出

CLI 通过 `QCoreApplication` 启动，无需打开主窗口。每次新进程都要联网刷新。启动器异步读取系统钥匙串，
用 `MinecraftAuthSession` 校验游戏权益和玩家 UUID，保存轮换后的刷新凭据，再让 `RunSessionManager`
继续启动。当前 `--launch` 进程直接通过 `JniGameRunner` 在工作线程中创建 JVM，
无需再启动 `--jni-worker`。访问令牌随内存中的启动计划传递，不写入账号 JSON 或进程命令行。
Java 的 `user.dir` 和相对类路径以实例目录为准，进程工作目录保持不变。开启 prime-run 时，
Linux CLI 在加载 JVM 前设置自身的显卡环境变量。
钥匙串不可用、刷新失败或账号不匹配时不会离线启动。请只启动自己信任的实例、模组和 Java 运行时。

游戏日志输出到 stdout，启动状态和错误输出到 stderr。正常结束返回 0，参数错误返回 2，
启动失败或内部结果为 -1 时返回 1，其余退出码沿用游戏返回值，受操作系统退出码范围限制。
Linux 下收到 SIGINT 或 SIGTERM 时请求中断游戏线程组，等待 JVM 退出后分别返回 130 或 143。
游戏忽略中断时可能一直等待。JVM 或原生库崩溃也会结束 CLI 进程。请优先在游戏内保存并退出。
Windows 仍使用 GUI 子系统，脚本需要显式等待进程结束并按需重定向输出。

## 图形界面启动时的父子进程通信

父进程持有 LaunchPlan 和 natives 租约直到宿主退出。两个方向都用
[PacketStream](PacketStream.md) 分包。每包依次为 4 字节小端无符号总长（含包头）、
1 字节类型和正文。父子进程使用同一个可执行文件，不兼容旧的逐行输入和退出码尾标。

| 方向 | 类型 | 正文 |
| --- | --- | --- |
| 父 → 宿主 | 1 Launch | UTF-8 JSON，含类型最多 16 MiB。字段为 java、main、jvm 和 game，后两者为字符串数组 |
| 父 → 宿主 | 2 Stop | 空，协作式请求停止 |
| 宿主 → 父 | 3 Log | 最多 64 KiB 的原始日志字节，分包可跨行或跨 UTF-8 字符 |
| 宿主 → 父 | 4 Exit | 4 字节小端有符号游戏退出码，整个会话的最后一包 |
| 宿主 → 父 | 5 Metrics | UTF-8 JSON，约每秒一次 |
| 父 → 宿主 | 6 SnapshotRequest | 空，请求一次平台线程快照 |
| 宿主 → 父 | 7 Snapshot | UTF-8 JSON，快照或错误对象，最多 2 MiB |

宿主保留原 stdin/stdout 管道用于协议，启动 JVM 前将标准输入切到空设备，
原生 stdout 重定向到 stderr。父进程将 stderr 作为独立日志流处理。启动参数可能
含访问令牌，不应写入命令行或日志。

父进程先发送一次 Launch，保持写端打开。宿主在创建 JVM 前先检查控制管道，
若已收到完整的 Stop，直接返回退出码 -1。启动后收到 Stop 或父端断开时请求中断游戏线程组。
发出停止请求 3 秒后仍未退出，父进程强制结束宿主。销毁 Runner 会直接结束宿主，
未保存的游戏进度可能丢失。父进程仅在宿主正常退出、进程退出码为零且完整收到
合法的响应流和唯一末包 Exit 时采纳游戏退出码，否则返回 -1。

GUI 进程与 JVM 分离，宿主崩溃时启动器可以继续运行。Windows 下宿主与主程序使用
同一 EXE 的独显偏好导出，实际显卡选择仍需实机验证。

## JVM 监控与按需线程快照

ZML Host 在创建 JVM 后通过 GetEnv 获取 JVMTI 1.2。无需额外 agent。
采集由独立 Java 守护线程执行，Qt 线程只传递请求和结果。普通外部 Java 进程及
直接使用的 JniGameRunner 不启用这套监控。JniProcessGameRunner 和 ZML Host 模式下的
OfflineLaunchController 均提供以下接口。

- `metricsUpdated(const QJsonObject &)` 返回 Java Management API 读数。时间单位为毫秒，
  内存为字节。字段有 uptimeMs、heapUsed、heapCommitted、heapMax、nonHeapUsed、
  threads、loadedClasses、gcCount、gcTimeMs 和布尔值 jvmti。GC 值是支持该指标的
  收集器累计值，全部不支持时为 -1。heapMax 为 -1 表示上限未定义。
- `requestThreadSnapshot()` 返回是否提交成功。每次仅允许一个未完成请求。
  停止或退出时可能没有回包，消费者应在结束信号中清除等待状态。
- `threadSnapshotReady(const QJsonObject &)` 返回 total、threads 和 truncated。
  每项含 name、state、JVMTI 原始 stateBits、由栈顶向下的 frames 和 depthLimitReached。
  方法以类名和方法名表示，名称最多 512 个 UTF-16 单元。最多发送 256 个平台线程，
  每个线程最多 32 帧。JVMTI 不可用或抓栈失败时返回含 error 的对象，游戏继续运行。

GetAllStackTraces 可能短暂停顿 JVM，仅按需调用。采集依赖 JVM 仍能响应，不保证
完全卡死时能返回。监控不读取局部变量或方法参数，也不会将快照写入游戏日志。

## 底层同进程接口

以下说明针对直接使用 JniGameRunner 的调用方。独立宿主复用其底层 JniRuntime。

`JniGameRunner` 继承 `AbstractGameRunner`，在启动器进程中的专用工作线程里动态加载
`jvm.dll` / `libjvm.so`，调用 `JNI_CreateJavaVM`，再调用 Java 主类的
`public static void main(String[] args)`。运行时不调用 `java` 可执行程序、不创建游戏子进程。
与外部 JVM 后端共用 `LaunchPlan`，计划内部拆分 JVM 参数、主类和游戏参数：

```cpp
#include "GameRunner/JniGameRunner.hpp"

// plan 来自 Version::prepareLaunch()，参见 Version.md。
auto *runner = new JniGameRunner(context, minecraft, instance, plan, owner);
QObject::connect(runner, &AbstractGameRunner::sendLog, owner,
                 [](const QByteArray &bytes) { /* 接收日志字节块 */ });
QObject::connect(runner, &AbstractGameRunner::streamFinished, owner,
                 [](int code) { /* 0：正常；-1：失败或收到停止请求 */ });
runner->launch();
// 需要协作式停止时：runner->terminate();
```

`plan.javaHome` 支持 Java 安装目录或 `bin/java[.exe]` 的路径；工作目录和参数也读取计划快照。
动态库查找支持常见 Java 8 及 Java 9+ 的目录布局；所选 JVM 架构必须与启动器一致。
主类名可用 `net.minecraft.client.main.Main` 或斜杠形式。
游戏参数通过 UTF-16 JNI 字符串传递，保留空参数、中文及补充平面字符。
游戏参数、规则求值、占位符和 natives 由 [Version::prepareLaunch()](Version.md) 准备。
JNI 工作线程持有计划的 native 目录租约，即使 Runner 被销毁也不会提前移除仍在使用的目录。

## JVM 参数与路径

支持 JNI 原生 JVM 选项，例如 `-Xmx4G`、`-Djava.class.path=...`、`-Djava.library.path=...`。
也支持将 `-cp`、`-classpath`、`--class-path` 及后续值转换成 `-Djava.class.path=...`。
常用带值模块选项（如 `--add-opens`）会转换成 JNI 所需的 `--option=value` 形式。
未知参数交给 JVM 严格检查，不静默忽略。不要传入 Java 可执行程序路径、`-jar` 或主类。
JNI classpath 不执行 Java 命令行启动器的通配符展开；请传入具体 JAR 路径。

同进程无法设置独立的操作系统工作目录。本实现保持启动器的 cwd，默认传入
`-Duser.dir=<实例绝对目录>`；classpath、module-path 和 `java.library.path` 中的
相对路径也转换为相对实例目录的绝对路径。其他路径（尤其 agent、JNI/native 游戏库、
游戏参数中的资源及游戏目录）应使用绝对路径。`user.dir` 不等同于更改 native cwd。
未显式指定 classpath 时默认使用实例目录。
默认添加 `-Xrs`，减少 JVM 对进程退出信号的接管；JVM 仍会安装其运行所需的内部处理器。

## 日志与生命周期

内嵌 Java 桥接类把 `System.out` 和 `System.err` 转发为 UTF-8 `sendLog` 字节块，
Java 主类异常输出完整堆栈。通过 JVM 的 `vfprintf` 钩子也接收部分 JVM 诊断信息。
直接写操作系统 stdout/stderr 的 native 库、日志文件及绕过这些接口的输出不在转发范围内。
单块不保证包含完整行或 UTF-8 字符；GUI 来不及消费时日志缓存限制为约 1 MiB，超出会截断旧日志。

`launch()` 异步执行，活动期间重复调用无效。`main` 返回后，工作线程调用
`DestroyJavaVM()` 等待其他非守护 Java 线程退出；销毁成功后才通知完成。
正常结束返回 `0`；拦截到的 Java exit/halt 返回原始 int 退出码（第一次请求优先）。
配置错误、JVM/主类错误、普通异常或没有显式退出码的停止请求返回 `-1`。
配置错误会立即发信号，所以应先连接信号再启动。

每个宿主进程只允许一个 Runner 尝试创建 JVM，销毁后也不重建。
在调用 `JNI_CreateJavaVM` 前发生的配置/动态库加载错误可修正后重试。
JVM 库在销毁后仍保持加载，不能在它可能仍有 native 线程时卸载。

`terminate()` 设置停止请求；Java 守护监视线程中断游戏线程组及其子线程组。
这是一次协作式请求，游戏忽略中断、创建不属于该组的线程或阻塞在 native 代码中时，
不能保证退出；本实现不会强制杀死 Java 线程，也不会调用 `System.exit()`。
Runner 析构同样只提出停止请求，不阻塞 GUI；工作线程仅使用共享状态和启动参数快照，
不再访问已销毁的 Runner。游戏仍可能在后台运行至进程退出。

游戏的 `System.exit()`、`Runtime.exit()` 和 `Runtime.halt()` 已通过退出保护拦截：

1. 游戏 main 调用前，用 JNI `RegisterNatives` 重新绑定 OpenJDK 的 `java.lang.Shutdown.halt0(int)`。
2. 该 native 回调记录第一个退出码，设置协作停止请求，并用 `JNIEnv::Throw` 抛出预先创建的 Java `ThreadDeath`。
3. 返回 JVM 后异常解开 Java 栈和监视器；桥接类不把这次请求输出成游戏异常。
4. 等非守护线程退出后调用 `DestroyJavaVM()`，成功销毁后发送捕获的退出码，Qt 宿主继续运行。

这不是在 JNI `exit` 回调中抛 C++ 异常。HotSpot 的 `exit` 回调位于 VM 退出末尾，
返回后仍会调用进程退出；跨 JVM 栈传播 C++ 异常也不受支持。
参考 [HotSpot VM_Exit 实现](https://github.com/openjdk/jdk/blob/master/src/hotspot/share/runtime/vmOperations.cpp)
及 [JNI Throw / RegisterNatives](https://docs.oracle.com/en/java/javase/21/docs/specs/jni/functions.html)。

该保护依赖 JDK 内部方法，已在 Linux Java 8/17/26 验证；绑定失败会拒绝执行游戏 main，
不会默默退回无保护运行。JVM 销毁后仍不能在本进程再次创建。
正常 `System.exit` 的 Java shutdown hooks 通常在拦截前已执行；异常会导致 `finally` 执行。
`Runtime.halt` 也被转换为可清理退出，后续 `DestroyJavaVM` 会运行 shutdown hooks，
因此不会保持原本“立刻终止且跳过 hooks”的语义。
若游戏吞掉 `ThreadDeath`、忽略中断或留下非守护线程，仍可能无法结束；
此保护不是 native 崩溃隔离。JVM 崩溃、native 库直接调用系统退出、重新绑定/绕过该方法等情况
仍可能结束整个启动器，且无法保证发送完成信号。Windows 实机尚未验证。

其他生命周期约束参考
[JNI Invocation API](https://docs.oracle.com/en/java/javase/21/docs/specs/jni/invocation.html) 和
[Runtime 的 JVM 终止说明](https://docs.oracle.com/en/java/javase/21/docs/api/java.base/java/lang/Runtime.html)。
Linux Minecraft 26.3 已通过内嵌 JVM 完成音频/纹理初始化，并通过关闭游戏窗口正常返回退出码 0，宿主测试进程继续运行。
该客户端此次关闭没有调用退出保护；显式 exit/halt 的保护由独立 Java 测试覆盖。
2026-12-25 在 Linux 上用[已保存的微软账号](OfflineLaunch.md#真实账号验证)和 Java 26 通过 ZML Host 进入原版 26.3 单人世界，验证了键鼠操作、JVM 指标、线程快照、保存与正常退出。使用的是虚拟桌面和软件渲染，Optimus 及 Windows 实机行为仍待验证。

## Windows 独显偏好

Windows 启动器通过 `src/Main/win/GpuPreference.cpp` 在主 EXE 中导出
`NvOptimusEnablement`（32 位 DWORD，值为 1），向 NVIDIA Optimus 请求高性能显卡。
该文件由现有 CMake Windows 平台源码规则直接编入可执行文件，使用 C 链接和
`__declspec(dllexport)` 保留未修饰的导出名称，无须运行时调用初始化函数。

ZML Host 模式的游戏使用宿主进程的显卡选择策略；独立 Java 进程模式
仍由 `java.exe` / `javaw.exe` 自身的策略决定，不会继承启动器的导出表。
这是显卡偏好请求，驱动中优先级更高的策略可以覆盖它，最终效果需在 Windows Optimus 设备上验证。
参见 [NVIDIA Optimus 渲染策略](https://developer.download.nvidia.com/devzone/devcenter/gamegraphics/files/OptimusRenderingPolicies.pdf)。

## 构建和验证

构建额外需要 JDK 17+ 的 `javac` 及 JNI 头文件（必要时配置 `JAVA_HOME`）。
CMake 自动把 Java 桥接类编译为 Java 8 字节码并嵌入 C++，运行时不用携带 `.class` 文件。
仅使用构建 JDK 的头文件，不链接其 JVM 库；运行时使用实例选择的 Java 8+。

```sh
cmake -S . -B build
cmake --build build -j2
cmake -S tests/jni -B build/jni-tests
cmake --build build/jni-tests -j2
ctest --test-dir build/jni-tests --output-on-failure
```

Linux 上可用以下命令验证 CLI 登录和宿主启动。需要 Python 3、`dbus-run-session` 和
`gnome-keyring-daemon`。测试使用临时 HOME、独立钥匙串、本地模拟认证服务和 Java 测试程序，
不使用真实微软账号。缺少依赖时 CMake 不注册此项测试。

```sh
cmake -S tests/run-sessions -B build/run-sessions-test
cmake --build build/run-sessions-test -j2
ctest --test-dir build/run-sessions-test -R run_session_keychain --no-tests=error --output-on-failure
```

每项 JNI 测试在独立进程执行。可以用环境变量 `ZML_TEST_JAVA_HOME` 指定测试运行时，
验证与构建 JDK 不同的 JVM。测试包含参数和日志、相对 classpath、异常、重复创建拒绝、
中断主/后台线程、等待非守护线程和 Runner 析构。
退出保护用独立测试进程覆盖零/非零/负数退出码、System/Runtime exit、halt、后台线程退出、
中断剩余工作线程和第一次退出码优先，并检查 JVM 销毁后 Qt 事件循环继续工作。
