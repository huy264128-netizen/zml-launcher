# 存储与备份

`StorageSettingsSection` 是 [SettingsPage](../settings-page-contract.md) 的 `Managed` 子页。注册键 `storage`，顺序 70。子页直接提供目录用量、回收类别、可筛选的预览表、完整路径和确认操作。共用容器滚动与 ZML 样式。只在执行永久回收前打开确认框。实例备份和自动策略由明确选中的实例入口处理。

| `Services` 字段 | 行为 |
| --- | --- |
| `snapshot()` | 每次从受信任的内存状态同步返回 `std::optional<Snapshot>`。服务失效时返回空值。首次显示、重扫、后台读取返回、确认前后及转交实例入口前都会复核。禁止在这里扫描磁盘、创建游戏根或启动下载。 |
| `observe(StorageSettingsSection &section)` | 惰性创建后接入目录、授权、选中实例和服务变化信号，接收者为子页，槽为 `&StorageSettingsSection::invalidate`。正在确认时撤回确认，正在执行时请求协作式取消。避免把此次回收自己取得租约的通知误接为权限撤销。 |
| `afterReclaim(const QStringList &roots)` | 每次真正提交给 `reclaim` 后调用一次，含取消、拒绝租约和部分失败。按[存储审计](../next-wave/02-storage-management.md)刷新受影响的实例、模组索引和当前视图，保留草稿、首页当前目录及运行方式。不要逐根切换首页。缺少此回调时禁用回收。 |
| `openLifecycle(const Target &, QWidget *)` | 路由到现有实例的 `InstanceLifecycle` 入口，按 `Target.root`、`Target.game` 和 `Target.identity` 重查实例和权限。 |
| `openAutomation(const Target &, QWidget *)` | 复用已有 `InstanceAutomation` 及该实例最新的 `SyncTarget`。策略保存、授权、任务和退出同步均在实例业务中处理。 |

两个入口回调只返回是否受理，拒绝时可重试。接收方负责后续任务、关闭保护和完成通知，异步工作应复制目标值。操作改变引用、实例或策略后更新版本并通知子页失效。页面不会自行创建生命周期或自动化服务。

## 快照和回收保护

- `Snapshot.request` 使用[存储审计接口](../../include/Storage/StorageAudit.hpp)。`StorageCoordinator` 合并磁盘登记、内存目录、默认目录和首页打开的游戏目录，按绝对路径去重。暂时离线的根目录仍参与检查，无法核实完整范围时禁用回收。

- `allowReclaim` 默认关闭。只有确认覆盖范围完整、用户有权限、任务允许并且能取得真实排他租约时才开启。服务、保留源、策略或授权有变化时递增 `revision`。目录集合和暂存区会直接比较。在预览工作结束且回收尚未启动时，页面会切换到此次确认时最新的引用与租约回调。原预览中的候选、身份和引用基线保持不变。
- `request.readReferences(root)` 在后台每次从可信来源重新读取保留信息。无法证明完整时返回 `std::unexpected`。下载暂存只接受真实下载方明确放弃续传的路径与校验值。`request.reserve(roots)` 须在同一受保护操作中重验版本、权限、全部目录及任务占用，非阻塞取得真实的非空 `Request::Lease` 并阻止新任务，持有到提交或回退结束。两个回调只捕获可跨线程安全使用、独立存活的状态，不能读 GUI、`AppContext` 或 `DownloadTask`。不要用空的保留清单或虚假租约代替缺失的服务。
- 缺少保留源、租约、授权、索引刷新入口或审计出现警告时，仍展示可取得的统计和明细，禁用回收。外部服务错误转换为本页的纯文本提示。按文件身份去重的物理分配和逻辑大小均取全局 `Report.total`，各根用量不能直接相加。硬链接节省、可复用对象与快照复用分别显示。
- `selectedGame` 仅填明确选中的实例绝对路径，留空时不推断默认实例。只有当前 `AppContext` 中的匹配实例、有效目录及其标识文件、对应的 `allowLifecycle` 或 `allowAutomation` 和入口回调齐备才启用该入口。页面在后台复核目录身份，拒绝失效或换名的目标。只保留值快照，实例服务仍需在实际操作前复验。自动策略的保留建议不能触发自动回收。
- 所有类别初始不选。选择即置 `dirty`，切页、隐藏和刷新不会提交或丢弃选择。用页内“放弃选择”清除。`Managed` 不使用仅限 `Explicit` 的 `applyRequested` 或 `discardRequested`。扫描、提交和核实实例身份时置 `busy`，直到后台返回。未处理的选择和操作受容器关闭保护。
- 确认框默认取消，详情列出本次选中且符合条件的全部路径。确认后只将原始不可改写的 `Preview`、同一组类别、`DeletePermanently` 和取消令牌交给 `reclaim`。存储服务持锁重扫、隔离并再次核实引用和文件身份。开始永久删除后可能无法取消。成功自动重扫。失败后只保留本地勾选供放弃，旧预览立即失效。请先检查详细错误中的已删除数量或隔离路径，放弃选择后重新扫描、选择和确认。

## 测试

```sh
cmake -S tests/settings-storage -B build/settings-storage-tests
cmake --build build/settings-storage-tests -j2
ctest --test-dir build/settings-storage-tests --output-on-failure
```
