# 实例自动快照与退出同步

在首页选择实例，打开“基本设置 → 自动化…”。各项策略默认关闭。启用退出同步前，先在“云同步”中核对目标和范围。遇到冲突、授权失效或异常退出时，请打开云同步预览，手动确认下一步。

## 运行与计划

实例管理页持有自动化服务。`registerLauncherPages()` 将运行会话的 `gameStarted` 和 `gameExited` 信号连接到该服务。准备失败或取消排队不会触发退出同步。

- 初次扫描、目录刷新、创建、迁移或恢复后，对每个实际实例调用 `automation->watch(item.directory)`，检查 `expected` 的错误。重复登记相同策略保留原到期时间。移除、改名或切换不再监视的目录前先 `forget(game)`，不要因为页面换了选中项而忘记仍运行的实例。等待 `activeJob(game)` 为空再改动目录。新路径需重新登记和确认。
- 传入规范绝对路径，按事件路径查最新实例，目标缺失或不一致时停止。首次启动延迟到期时间从登记起算，启动器关闭期间没有系统任务。到期时游戏仍运行则延到退出，与退出全量快照合并。强制停止或非零退出可保存本地恢复点，云端操作停在 `NeedsReview`。
- 监听 `stageChanged(id, game, stage)`、`previewReady(id, game, plan)` 和 `finished(report)`。按任务编号路由进度和结果，尤其应把 `NeedsReview`、`Failed` 提示给用户，并提供重新打开策略或云同步的入口。成功下载后刷新对应实例的资源和索引。每次重试重新扫描两端。进程内 `history(game)` 从所有实例最近 128 条结果中筛选，详细信息不写入持久日志。Qt 日志分类为 `zml.automation` 与 `zml.automation.checkpoint`。

手动同步对话框通过 `reserveManualSync` 占用同步队列，关闭后释放。策略窗口关闭时放弃未保存的编辑。已启动的任务可通过“取消任务”单独停止。

### 修改前的保护

用户确认后、首次修改前创建一次快照。调用方一直持有同一份 `InstanceModLock::Ptr`，直到修改完成或回退。后台事务直接使用下列同步入口，`profileDir` 为事先按值复制的 `context.launcherProfileDir`，不能在工作线程读取上下文或界面。

```cpp
const auto saved = zml::automation::InstanceAutomation::protectChange(
    profileDir, game, zml::automation::Change::Update, reservation, cancelled);
if (!saved) return std::unexpected(saved.error());
```

## 快照保留

- `keepFull` 从 0 到 1000，0 表示关闭建议。按同一实例仍可读取的全量恢复点计数，包括手动备份，不计世界备份和配置版本。生成新全量快照后超过阈值时会发出 `retentionRequested(game, keepFull, protectedSnapshot)`，复用、取消、已移除实例不重复建议。

超过建议份数时，启动器提示最新恢复点的位置。可在“设置 → 存储与备份”预览磁盘占用。[存储回收](02-storage-management.md)只清理确认没有引用的对象，不会按保留份数自动删除快照。

## 行为与恢复

- 初始全部关闭。策略写入 `<launcherProfileDir>/automation/<绝对路径摘要>.json`，使用既有 `ConfigWriteBatch` 提交。实例目录替换后不继承策略。版本或字段非法、策略文件有链接、目录异常时返回错误，界面允许明确重置正常文件。路径含链接或没有访问权限时需用户先修复路径。策略只记录选项、实例身份及许可摘要，不写密钥、远端 URL、绑定明文、快照数据或同步状态。
- 配置版本使用 `configurationVersions`、`createConfigurationVersion` 和 `SnapshotSource::Update`，全量使用 `snapshots` 和 `createSnapshot`。`compareSnapshots` 确认最近同范围快照可以恢复且无变化才复用。通过生命周期内部 `publicationLock(locate(game))` 与现有运行、迁移、回收共用互斥。恢复仍走现有生命周期界面。同步式 `protectChange` 的结果交给调用方并记录 Qt 日志，异步服务记录可在窗口回看。
- 每个实例最多一个任务，同一服务的云端检测、预览和提交串行。真实运行编号按路径配对，忽略重复或不匹配的退出。运行中不拍计划快照，快速重启会取消旧任务并等待工作线程退出后处理最新退出。锁冲突、请求失败和取消可用 `canRetry(game)`、`retry(game)` 重试自动任务。换策略、忘记目录或再次运行会使重试失效。`NeedsReview` 需重新核对授权或进入手动云同步，不能一键绕过确认。
- `cancel(id)` 为协作式取消。等待中的任务可直接取消，正在创建的快照由底层完整提交后停止后续操作。云端最终发布阶段拒绝取消。已经提交的恢复点、云端版本和保留副本均不作撤销操作，重试使用新的任务编号和预览。退出启动器时没有持久后台队列，若要保证全部完成，窗口关闭前须等待 `finished`。
- 上传、下载和双向只允许无冲突且仅新增文件的分组。先用 `InstanceSync::preview` 双向检查三方状态，避免单向优先模式掩盖删除或冲突，再按用户授权筛选整份计划。有冲突、并发分支、合并、需要信任模组、反向操作、目标组已存在、改变共享关系或覆盖清单时整单停止。初次两端内容相同且已允许传输的情况下，仅记录三方比对基线，避免以后误把本地已删除的存档自动下载回来。仅预览也会连接已确认的存储服务，但不提交或记录基线。手动确认通过原有 `InstanceSyncDialog` 完成。
- 同步前和预览后复核实例、账号、存储位置、同步编号、范围、方向和版本。只有 `InstanceSync::apply` 使用刚生成的计划编号，不自动授予模组信任。本地目录许可绑定目录身份，可跨启动器会话使用。`StorageManager` 不公开密钥版本，因此远程许可限当前会话，保存、重载账号和刷新凭据时失效，用户须再次核对并保存。无法观察绕过该管理器在外部直接替换钥匙串的操作。S3 自动化只允许验证现有对象后预览或下载，写入探测与上传请使用手动同步。

## 测试

在仓库根目录运行以下命令。

```sh
cmake -S tests/automation -B build/automation-tests -DZML_TEST_AUTOMATION_STORAGE=ON
cmake --build build/automation-tests -j2
ctest --test-dir build/automation-tests --output-on-failure
```

可选 `-DZML_TEST_AUTOMATION_TIMER=ON` 验证计时器。`tests/automation/launcher` 另行验证启动、退出和同步的事件顺序。
