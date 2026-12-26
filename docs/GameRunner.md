# JVM 子进程启动

独立宿主 JNI 后端见 [JniGameRunner.md](JniGameRunner.md)。两个后端均接受 `LaunchPlan`，生命周期约束不同。

开启 [GraalVM 启动](NativeImage.md)后，`OfflineLaunchController` 在准备线程校验镜像。仅需采集时才复用这里的 JVM 子进程或 ZML Host。已有有效镜像时，`NativeImageGameRunner` 直接运行本机程序或通过独立宿主加载共享库。

`JvmGameRunner` 实现 `AbstractGameRunner`，通过 `QProcess` 直接运行 Java，
Windows/Linux 共用实现，仅 `bin/java.exe` / `bin/java` 的选择使用平台宏。
Java 和工作目录读取计划快照，继承启动器的进程环境。

```cpp
#include "GameRunner/JvmGameRunner.hpp"

// context、minecraft、instance 和 owner 由调用方持有。
// plan 来自 Version::prepareLaunch()，参见 Version.md。
auto *runner = new JvmGameRunner(context, minecraft, instance, plan, owner);
QObject::connect(runner, &AbstractGameRunner::sendLog, owner,
                 [](const QByteArray &bytes) { /* 接收原始日志字节 */ });
QObject::connect(runner, &AbstractGameRunner::streamFinished, owner,
                 [](int code) { /* 处理退出结果 */ });
runner->launch();
// 需要停止时调用 runner->terminate()。
```

计划中的 JVM 参数、主类和游戏参数依次组成 argv，每个 `QString` 对应一个参数，不加 shell 引号。
准备阶段负责 classpath 分隔符、规则、占位符和 natives，详见 [Version.md](Version.md)。
Runner 不重复组装参数，不打印完整命令；计划的临时 native 目录会随快照保持有效。
外部进程不能传递含 NUL 的 argv，检测到时明确报错。实例和离线 UI 已接入，见 [OfflineLaunch.md](OfflineLaunch.md)。

标准输出和标准错误合并为 `sendLog(QByteArray)`，按可用字节块发送，
不保证一个信号对应一行，也不保证字符编码边界完整。
正常退出通过 `streamFinished(int)` 返回原始退出码；配置错误、启动失败、
崩溃或强制结束返回 `-1`，每次接受的启动仅通知一次。
连接信号应先于 `launch()`，因为配置校验失败会立即发送完成信号。

活动期间重复 `launch()` 无效，退出后可再次启动。
`terminate()` 先请求退出，3 秒后仍未退出则强制结束。
Windows 上无窗口的 Java 进程可能需要等待强制结束。
析构会强制结束当前 Java 进程并最多等待 3 秒，不发送完成通知；不管理其派生进程。
上下文、游戏目录和实例必须比 runner 存活更久；runner 的调用依赖所属 Qt 线程的事件循环。

验证：

```sh
cmake -S tests/runner -B build/runner-tests
cmake --build build/runner-tests -j2
ctest --test-dir build/runner-tests --output-on-failure
```

测试使用辅助进程检查参数、工作目录、日志、退出码、重启和终止；
Linux 额外检查启动失败及超时强制结束。PATH 中有 Java 时也运行真实 `java -version`。
