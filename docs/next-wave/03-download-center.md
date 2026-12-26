# 下载中心

打开顶栏“下载中心”可查看各实例的下载进度、速度和来源，按状态筛选，暂停、恢复、取消或重试任务。清除已结束的记录会保留下载的文件。并发上限只在本次运行期间生效。

## 任务来源和取消行为

| 文件及位置 | 任务行为 |
| --- | --- |
| `src/InstallVersion/GameInstallation.cpp`，`GameInstallOperation::pump/failure/inspect` | 显式游戏分类、实例名和文件名。失败或所有者销毁时撤销同一次安装的其他在途任务，保留独立任务。区分主动取消，暂停与排队不消耗停滞预算 |
| `src/InstallVersion/GameInstaller.cpp`，`ManifestDownload::start/checkTask/abandon` 和创建处 | 清单标注来源。使用生效的传输时间计算 30 秒超时，超时或操作销毁后取消任务并保留目录到终态 |
| `src/JavaRuntime/JavaRuntimeInstaller.cpp`，`InstallJob::fetch/abort/inspect` | 明确 Java 分类。先解绑接收方再取消，排除等待与暂停时间，区分取消和安装失败 |
| `src/Update/LauncherUpdater.cpp`，`download/cancel` 和析构 | 更新下载、取消、超时与析构联动。先清除本次任务引用，保护同步回调和目录租约 |
| `src/ModLibrary/ModInstaller.cpp`，`Operation::download` | 传入真实模组文件名，允许缺省首页通知，并保护回调里同步取消的情况 |
| `src/ModLibrary/ResourceInstaller.cpp`，`Operation::step` | 资源分类。沿用原有终态检查和安装校验 |
| `src/ModUpdate/UpdateOperation.cpp`，`Transfer::start/inspect` 和 `Operation::next` | 标明模组或整合包更新。应用期间单项取消更新批次标志，业务取消也撤销在途下载。预览与应用分开 |

## 使用契约

- `DownloadCenterWidget(DownloadManager &downloads, QWidget *parent = nullptr)` 在同一 Qt 线程读 `tasks()` 快照，订阅 `taskAdded/taskChanged/taskMetadataChanged/taskForgotten/concurrencyChanged`。关闭页面不撤销任务。`DownloadListWidget::addTask` 按指针去重，`removeTask/clear` 仅改变展示。控件在管理器销毁后停用操作。
- 旧 `download(urls, directory, fileName)` 保留。业务暂存请使用 `downloadFor(DownloadTask::Category, urls, directory, fileName, displayName = {})`，目录须已存在。分类为 `Game/Manifest/Java/LauncherUpdate/Mod/ModUpdate/Resource/Other`。旧调用按已知文件名、暂存路径和主程序的临时目录前缀推断，无法可靠区分所有文件类型。显示名只传可公开的名称。搜索支持所有去重后的来源主机，卡片和错误信息不显示签名查询串。
- `summary()` 汇总保留记录，字节数排除失败、取消，速度仅统计活动传输。大小未知时显示已接收量与未知项数。未结束项全部保留，终态历史上限 128 条，优先保留近期错误。`clearFinished()` 只移除历史，不删文件。筛选只影响显示，批量操作针对操作时的快照，取消默认选「否」并提示包括被筛选隐藏的任务。
- `can(task, DownloadTask::Action)` 检查操作。调用 `pauseTask/resumeTask/cancelTask` 返回的布尔值表示是否受理，实际状态取自 `taskChanged`。`pendingAction()` 区分请求与确认。只有 `Complete` 可交给业务校验，`Failed/Removed` 结束且不提交。`Waiting/Active/Paused/Retryable` 都未结束。用 `isTerminal()` 管理目录租约，`excludesStallTimeout()` 排除本地排队、暂停和等待人工重试。
- `retryTask(task)` 返回任务指针，拒绝时返回空。普通下载在失败或取消后重新建任务，新任务使用新 GID。原卡片只能成功发起一次，不能接管同一目标的其他传输。业务传输可重试错误进入 20 秒 `Retryable` 窗口，原事务仍持有目录。点击重试沿用同一任务，增加 `attempt()`，更换 GID 和暂存目录，不重放安装回调。到期转为 `Failed`，此后只允许从业务页重新发起。没有后台自动重放事务。
- `AriaManager` 自动轮询，`ownsPolling()` 使列表停用自己的定时器。保留 `refreshTask` 兼容现有调用，同一传输串行处理 RPC 并合并重复查询。`setConcurrency(1..128)` 仅影响本次会话，本地并发默认 32，调低不抢占。暂停后让出名额，恢复须重新排队。
- RPC 使用仅本机监听的私有进程。按 [aria2 JSON-RPC 手册](https://aria2.github.io/manual/en/html/aria2c.html#rpc-interface) 处理 `addUri/pause/unpause/remove/tellStatus` 和 `system.multicall`。低层批量查询用 `sendRpc("system.multicall", {QJsonValue(calls)}, done)` 保留嵌套数组。预分配 GID，避免响应丢失导致重复提交。实测 aria2 1.37 删除暂停项后可能直接遗忘 GID，用户取消请求或匹配的移除回执可确认取消，其他丢失 GID 报错。进程退出会终止受影响任务，反复无法确认状态时只停止本管理器的进程。
- 相同目标、来源列表、分类与暂存策略的在途请求共用任务，其他目标冲突拒绝。下载到目标目录下独立的 `.zml-transfer-XXXXXX/payload`。仅远端完成、长度与本地正常文件一致、无控制文件、目标未变化且未被取消时才改名发布。原业务仍负责摘要、归档、版本与事务校验。断开、取消、失败或重试不发布未完成文件。

## 测试

在仓库根目录运行以下命令。

```sh
cmake -S tests/download -B build/download-tests
cmake --build build/download-tests -j2
ctest --test-dir build/download-tests --output-on-failure
```

真实下载后端测试需要本机安装 aria2c。使用 `-DZML_DOWNLOAD_LONG_TESTS=ON` 可检查长时间暂停后的超时行为。
