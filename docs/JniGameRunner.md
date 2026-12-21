# 同进程 JNI 启动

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

每个启动器进程只允许一个 Runner 尝试创建 JVM，销毁后也不重建。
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
进入世界、Optimus、窗口输入及 Windows 实机行为仍待验证。

## Windows 独显偏好

Windows 启动器通过 `src/Main/win/GpuPreference.cpp` 在主 EXE 中导出
`NvOptimusEnablement`（32 位 DWORD，值为 1），向 NVIDIA Optimus 请求高性能显卡。
该文件由现有 CMake Windows 平台源码规则直接编入可执行文件，使用 C 链接和
`__declspec(dllexport)` 保留未修饰的导出名称，无须运行时调用初始化函数。

JNI 模式的游戏与启动器处于同一进程，使用该进程的显卡选择策略；独立 Java 进程模式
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

每项 JNI 测试在独立进程执行。可以用环境变量 `ZML_TEST_JAVA_HOME` 指定测试运行时，
验证与构建 JDK 不同的 JVM。测试包含参数和日志、相对 classpath、异常、重复创建拒绝、
中断主/后台线程、等待非守护线程和 Runner 析构。
退出保护用独立测试进程覆盖零/非零/负数退出码、System/Runtime exit、halt、后台线程退出、
中断剩余工作线程和第一次退出码优先，并检查 JVM 销毁后 Qt 事件循环继续工作。
