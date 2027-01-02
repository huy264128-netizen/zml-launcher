# 游戏进程沙盒（实验性）

在「实例管理 → 启动设置」中勾选“使用操作系统沙盒”，选择外部 Java 或独立 JNI 后保存或启动。实例配置 `zml/config.json` 中的 `useSandbox` 为布尔值，旧配置默认关闭。此选项不改变其他实例。CLI `--launch` 使用当前进程，GraalVM 原生镜像另有构建流程，两者遇到要求隔离的实例都会拒绝启动。无沙盒构建、Agent 校验失败、挂载或服务启动失败均不重试普通进程。

## 权限和账号

- Linux 桌面使用 Bubblewrap，沿用 Modrinth 的系统路径、图形、音频、网络及 seccomp 规则。游戏仍然能联网，仍可修改和删除本实例的存档。没有宿主 PATH 目录的自动挂载。HOME 和 XDG_DATA_HOME 位于私有临时文件系统。不要将个人文件放进实例目录。
- 只授予游戏目录写权限。ZML 元数据、版本文件、共享及版本局部库、资源、Java、Agent、模组 JAR 和 mods 下的硬链接只读。部分模组在 mods 内生成资源缓存，因此按文件保护。可写部分遇到其他硬链接、符号链接或特殊文件拒绝启动。需要支持强制嵌套只读挂载，Flatpak 内暂不支持。Windows 上游 AppContainer 和 HANDLE 接口保留，但未解决嵌套写权限隔离，默认不构建，不能用作已支持的沙盒。
- 每次运行使用独立的本机监听端口、随机替代令牌和账号 UUID。只启用上游认证转换与 Minecraft 服务路由，禁止桌面、文件、URI 操作。Qt 在主线程按 UUID 查询当前已验证且有效的账号。失效或已移除时拒绝请求，不从游戏请求触发交互登录。需要时在启动器重新登录。真实令牌不会加入沙盒启动命令、JNI 数据包或环境。
- JNI worker 在创建 JVM 前已被隔离。独立 worker 截获 Java 的 halt0 后给 JVM 五秒钟收尾。若仍未结束，worker 发送原始退出码并结束自己的进程。此处理不用于启动器进程内的 JVM。

## 构建和核对

源自 [Modrinth Sandbox 4f2c2d8](https://github.com/modrinth/code/tree/4f2c2d8451a45d0896c98c94bfe4ab58cadf83ba/packages/modrinth-sandbox)，MIT 或 Apache-2.0。许可证位于 `sandbox/modrinth-sandbox/`。保留 Rust 和 Agent 源码。省去上游 FFI 及 Gradle 引导，锁定 Cargo.lock 和 Maven SHA-256。上游本地调整包括预绑定认证端口、禁用非认证路由、导出默认路径和环境规则、限制挂载、回收空设备描述符。ZML 的 Rust 接口只转移管道所有权。读写和关闭由 Qt 端负责。

本机 Linux 默认启用构建。需要 Rust 2024 工具链、Python 3、JDK 17+、OpenSSL、libseccomp 开发文件、pkg-config、Bubblewrap 和 xdg-dbus-proxy。首次构建需要 Cargo 和 Maven Central 依赖。用 `cmake --build build -j1` 构建。安装时保留可执行文件旁的 SandboxAgent.jar 和许可证。可通过 `-DZML_SANDBOX=OFF` 构建无沙盒版本。

在真实桌面会话运行以下无账号测试。每次创建独立目录，仅操作测试文件。分别设置 Java 8 和 21 的实际路径。设定 ZML_WORKER 时使用真实 JNI worker，否则使用外部 JVM。

```sh
export ZML_AGENT_JAR="$PWD/build/SandboxAgent.jar" CARGO_PROFILE_DEV_DEBUG=0
export ZML_JAVA=/usr/lib/jvm/java-8-openjdk
# export ZML_WORKER="$PWD/build/zml"
export ZML_BOUNDARY="$(mktemp -d "$PWD/build/boundary.XXXXXX")"
javac --release 8 -d "$ZML_BOUNDARY/classes" tests/sandbox/Boundary.java
cargo test --locked -j1 --manifest-path sandbox/Cargo.toml --target-dir build/sbox-target boundary -- --ignored --test-threads=1
```
