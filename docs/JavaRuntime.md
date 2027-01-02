# 安装和更新 Java

打开「设置 → Java 运行时」，也可从「实例管理 → 启动设置 → 管理 Java…」进入。确认操作系统、架构、主版本和安装位置，点击「安装或更新」。下载进度见顶栏「下载中心」。安装成功后立即更新 `java.json`，取消偏好更改不会撤销安装。

## 缺少 Java 时启动

1. 在「启动设置」选「自动按版本匹配」。ZML 优先使用兼容的全局首选 Java，再检查本地候选列表。[查看匹配规则](JvmScanner.md)
2. 点击「启动游戏」。通过微软账号和游戏权益验证、确定游戏版本后，如果找不到兼容的 Java，会先显示所需版本和下载来源。点击「下载并继续启动」，或取消后手动添加 Java。
3. 安装成功后自动继续本次启动。准备期间若登录过期，仍需完成重新验证。安装失败时可在原窗口重试，取消会停止本次启动。

手动指定的实例 Java 会保留原路径。路径失效、版本或架构不兼容时，请在启动设置中改选或恢复自动匹配。需要 Java 来执行加载器安装处理器时，也可以先从「设置 → Java 运行时」安装，再重试创建实例。

[使用 GraalVM 启动](NativeImage.md)仍按原规则检查镜像及工具链。这里安装的是 Eclipse Temurin HotSpot JRE，不能代替 Native Image 编译器、采集 Agent 或编译 ZML 所需的 JDK。

## 下载和更新选项

两个开关均在「设置 → Java 运行时」，默认关闭，保存后写入 `launcher.json`。

| 选项 | 行为 |
| --- | --- |
| 缺少时自动安装（`autoInstallJava`） | 自动匹配没有可用候选时直接开始下载。关闭时先征求确认。 |
| 自动更新托管 Java（`autoUpdateJava`） | 仅在自动匹配选中 ZML 托管的 Java 时检查同一主版本的新补丁。上次成功检查后的 24 小时内不重复请求。 |

手动选择、兼容的全局首选和外部安装均不会被自动更新。更新失败时，ZML 对旧安装重新核对文件摘要。通过后继续启动，失败则提示修复。也可以随时手动点击「安装或更新…」，检查清单和已安装文件。

## 系统、架构和版本

| 系统 | 目标架构 | 压缩包 |
| --- | --- | --- |
| Linux（Alpine 单独匹配） | x64、AArch64 | `.tar.gz` |
| Windows | x64、AArch64 | `.zip` |

根据版本元数据声明的最低 Java 主版本，优先选择满足要求的 8、11、17、21、25 中最小的一项。例如要求 16 时选择 17。要求高于 25 时按所需主版本查询。Windows ARM64 从 21 起选择原生包，不改用 x64。某一系统和版本组合没有合适清单时，需手动添加兼容的 Java。模组或旧加载器可能有额外版本限制，可为单个实例指定安装目录。

配置了 [`requireJavaOverride`](Version.md#指定允许的-java-主版本) 时，补装按主版本升序检查，只选择集合中能直接安装的主版本。例如 `[16, 21]` 可使用本地 Java 16，但自动补装选择 21，不能向上取整到集合外的 17。如果只允许 16，需手动添加。安装后会按同一集合再次检查候选。全局设置的运行时管理列表仍面向所有实例。

ZML 使用 Adoptium 的最新版本清单选择安装包。可用组合以服务返回结果为准。[Adoptium API 说明](https://github.com/adoptium/api.adoptium.net/blob/main/docs/cookbook.adoc) · [Temurin 平台列表](https://adoptium.net/supported-platforms/)

## 校验、共享和恢复

- 同一启动器配置下的游戏目录和实例共用 `<应用配置目录>/runtimes`。不修改系统 `PATH`、`JAVA_HOME` 或其他 Java 安装。安装和检查以系统、架构和主版本加锁。
- 清单和安装包均经 [DownloadManager](DownloadManager.md) 下载。仅接受匹配目标的 Eclipse Temurin JRE 清单和对应 Adoptium GitHub Releases 地址，核对包大小和 SHA-256。摘要来自 HTTPS 清单，未进行独立签名验证。
- 清单限 1 MiB，压缩包限 256 MiB，解压后限 512 MiB、10,000 个条目。安装器拒绝越界路径、重复条目、特殊文件和外部链接。指向包内普通文件的相对链接按文件内容复制。
- 在同一文件系统的临时目录中检查可执行文件、`release`、JVM 库和运行时类库。记录文件摘要后整体重命名发布。相同安装通过校验后直接复用。损坏时另建目录，新补丁也并排安装，拒绝降级。
- 「移出列表」仅删除候选记录。为保留其他实例指定的 Java，旧目录不会自动清理。若安装已发布但登记失败，解决配置写入问题后重试可复用已校验的目录。
- 取消后不会继续启动。已提交的下载可能继续写入临时目录，下载结束后释放该目录。不要在下载过程中手动删除它。

## 本地验证

```sh
cmake -S tests/java-runtime -B build/java-runtime-tests
cmake --build build/java-runtime-tests -j2
ctest --test-dir build/java-runtime-tests --output-on-failure
cmake -S tests/offline -B build/java-runtime-offline
cmake --build build/java-runtime-offline -j2
ctest --test-dir build/java-runtime-offline --output-on-failure -R 'offline_javaRuntime'
```

测试使用模拟清单、临时配置、内存下载后端和本地归档。首页启动测试使用构建 JDK 的 `jlink` 制作最小运行时并运行测试主类，缺少匹配的 JDK 或 `jlink` 时跳过。模拟 Windows 归档和交叉编译不能验证 Windows 实机启动。真实外网下载、微软账号及实际游戏世界另需验证。
