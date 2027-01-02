# Java 运行时设置页

[JavaSettingsSection](../../include/Gui/JavaSettingsSection.hpp) 是[设置页](../settings-page-contract.md)的 `java` 分类，顺序为 20，使用 `Explicit` 保存。安装器和下载中心共用同一个下载管理器。

## 保存与通知

提交时复核 `HomePage::canModifyGlobalSettings()`，再由 `AppContext::saveJavaSettings` 一起保存 `launcher.json` 和 `java.json`。运行时列表与偏好全部写入成功后才更新内存，保留首次设置状态。

| 通知 | 处理方式 |
| --- | --- |
| 子页发出 `taskAdded(DownloadTaskPtr)` | 任务由共享下载管理器持有，可在下载中心查看。 |
| 子页发出 `javaChanged()` | 本页已成功应用或安装，首页调用 `applyJavaSettingsChange()` 更新候选和启动提示，保留实例选择。 |
| 首页可写性或配置变化 | 调用子页 `contextChanged()`。运行中撤权应及时通知，子页会放弃仍在处理的扫描或安装。 |
| 其他入口已成功登记 Java | 用同一上下文的安装成功路径调用子页 `runtimeAdded(home)`，再发布通用配置变化通知。 |

## 提交边界

子页仅持有全局首选、启动扫描、缺失自动安装、托管更新四项和 Java 列表的基线与草稿。应用前复核权限、基线和新首选的有效性。若其他入口修改了本页字段或候选记录，则保留草稿并提示冲突。取消更改会重新读取最新配置。未冲突时，从最新的 `context.settings` 复制候选，只更新 `preferredJava`、`scanJavaOnStartup`、`autoInstallJava` 和 `autoUpdateJava`。

扫描只将路径快照传给后台的 `JvmScanner::scan`，取消即忽略其结果。添加检查所选目录本身并按真实路径去重。浏览候选不会改变首选，双击或选择下拉项可指定首选。移出列表只改草稿，保留磁盘文件。实例指定的 Java、GraalVM 启动开关和 JVM 参数由“实例管理 → 启动设置”管理。

安装使用 [JavaRuntimeInstaller](../JavaRuntime.md) 及其宿主平台筛选、校验、发布和登记流程。首次进入时，安装主版本优先参考已登记的首选 Java，没有合适首选时默认选择 Java 21。重新进入分类或取消偏好草稿时会保留仍可用的手选安装目标，避免重试时切换版本。安装成功后，只有已登记的运行时进入基线和草稿，保留未应用的首选、选项和移除。取消安装调用现有 `cancel()`，已提交的下载可能继续写临时目录。取消更改不撤销已登记的安装。

## 测试

```sh
cmake -S tests/settings-java -B build/settings-java-tests
cmake --build build/settings-java-tests -j2
ctest --test-dir build/settings-java-tests --output-on-failure
```
