# 存储审计与回收

在“设置 → 存储与备份”中点击“重新扫描”，查看各游戏目录的占用和可回收空间。勾选类别后点击“核对并回收…”，逐项检查路径。永久删除无法撤销。存档、回收站、快照清单和云端历史会保留。

## 扫描与回收接口

- `zml::storage::preview(const Request &, Cancel = {})` 返回 `std::expected<Preview, QString>`。`Preview::report()` 提供 `total`、`byRoot`、`items`、`warnings`。只读扫描不创建目录、不改配置、不登录或访问云端。`Report::estimate(QSet<Kind>)` 仅统计所选类别中状态为 `Eligible` 的项目。`Referenced`、`Uncertain`、`ReportOnly` 都保留。
- `zml::storage::reclaim(const Preview &, const QSet<Kind> &, Confirmation, Cancel = {})` 只接受不可改写的原预览与类别。仅 `Confirmation::DeletePermanently` 提交，`Cancel`、空选、无候选、混入 `CloudHistory` 或过期预览都会失败。成功返回 `Estimate{items, files, logicalBytes, allocatedBytes}`，失败返回可展示的错误。`Cancel` 是共享原子布尔量。设置页在后台扫描，全部类别初始不勾选，确认框默认取消，展开明细可检查全部选中路径。
- `Request::roots` 传全部已配置的本机游戏根绝对路径。不能自行过滤暂时离线的根。`Request::readReferences(root)` 按根返回 `Result<References>`。额外的 `retainedPaths` 是相对该根的路径，同时保护其祖先与后代。`versionRequirements` 使用启动器的 `minecraftVersion` 等版本字段，`libraryEntries` 为库键，`snapshotHashes` 为小写十六进制 SHA-256。`coveredMetadata` 仅在提供独占租约并完整解析额外根级策略后填写，例如 `zml/retention.json`。无法核实就返回 `std::unexpected(说明)`。各次读取得到的列表顺序须稳定。不要缓存首次预览的结果。
- `Request::reserve(roots)` 在回收开始时非阻塞取得一次 `Result<Request::Lease>`。成功用非空 `std::shared_ptr<const void>` 持有真实的任务排他令牌，直到提交或回退结束。存在进行中的下载、启动、恢复、同步或无法排除新任务时返回错误。两个回调都在工作线程执行，必须独立拥有线程安全的服务状态，不能直接访问 GUI、账号、`DownloadTask` 或页面裸指针。隔离后会再次读取外部引用，此时暂存文件已离开原路径，释放凭据应来自租约登记表。
- **实例回收站与迁移副本**　读取 `zml/instance-trash/<32位ID>/{entry.json,game,history}`，核对 `game/zml/instance-id.json`，保护已移入回收站的依赖、回退记录和全部历史。`purging`、残缺日志、未知回收站格式都阻止回收。`zml/pack-migrations/<UUID>/instances/<名称>` 按撤销副本处理。完成改名、还原、清空或撤销后须重新扫描。
- **下载和运行会话**　可在 GUI 线程先用 `installer.downloads().summary().unfinished()` 和 `HomePage::runSessions().hasActiveInRoot(root)` 给用户提示。提交期间的实际约束依靠持锁及 `reserve`。`Paused`、`Retryable` 仍占用目录，`isTerminal()` 后仍须等待业务验证和晚到回调释放。只在下载方明确放弃续传及发布后，填 `References::releasedDownloads[绝对路径] = 已核验的 SHA-256 小写十六进制字节串`。临时安装根须另用 `installerWorkspaces[绝对的 zml-install-XXXXXX 目录] = 所属游戏根` 登记。路径和摘要都须来自可信的下载业务。未提供凭据和独占租约时，下载暂存只报告。
- **自动快照**　`InstanceAutomation::retentionRequested(QDir, int, QString)` 只展示保留建议，所有仍在磁盘的恢复点都受保护，不因标签或保留份数推断过期。可通过 `readReferences` 追加工作中的保留项。若以后提供历史清理，须另行预览与授权并使用对应的生命周期锁，再重做存储审计。始终保留云历史和同步副本，不依据本机缓存推断远程完备性。

## 统计与边界

- 存储预览和回收复查均跳过 `<游戏根>/runtime/`。其中的 Java 运行时不计入用量，许可证链接也不会触发警告。实例等子目录中同名的 `runtime/` 仍正常扫描。
- 普通文件逐路径累计 `pathBytes`。Linux 以设备号和 inode 去重，分配量取 `st_blocks × 512`。Windows 用卷标识和 128 位文件 ID，取 `FileStandardInfo.AllocationSize`。`logicalBytes`、`allocatedBytes` 和文件数在每根及全局分别去重，不能把各根的结果相加当作全局总量。登记的安装暂存计入所属根。目录本身、系统元数据和未扫描路径不计入文件占用。
- `hardLinkSavings` 是额外路径若改成同等分配量的独立文件，估计增加的字节。`reusableObjects/reusableBytes` 按身份统计识别出的共享资源库与内容对象。`snapshotReuseBytes` 按根计算每次重复引用内容对象的逻辑字节。这几项含义不同，不能相加。预计释放按候选的单链接文件当前分配量计算。稀疏文件、文件系统压缩、写时复制、已打开的文件和文件系统快照都可能使可用空间增量不同。
- 只认 `versions/<名称>/zml/version.json` 的布尔 `managed: true`。按实际版本与八个加载器字段匹配所有同规格版本，检查 `inheritsFrom`、`jar`、独立实例、实例选择、树和历史。多余文件或目录、客户端 ID/大小/SHA-1 不符、版本绑定实例、存档、`assets` 和 `libraries` 均保留。受管理目录也只逐文件处理，最后仅尝试移除核准的空目录。
- `.modlib` 只将 `ModLibrary::makeKey` 格式的非空 JAR/ZIP 视为共享资源库文件。键里的摘要表示来源身份。保留启用和禁用的 `zml/mods.json`、`zml/last-mod-update.json` 及历史索引引用的条目。其他根、保管目录、扫描范围外的任一额外硬链接都阻止回收。不会调用按整个库删除的接口。
- 按顺序回放 `zml/snapshots/<实例摘要>/versions` 中第 1、17 等基线、重启基线和每一条差量，同时读取实例快照与旧版自包含快照。验证目录摘要、实例、父链、状态摘要、文件和大小，读取快照中的模组记录。只可能回收标准 `objects/<前两位>/<SHA-256>` 路径下、内容摘要匹配且所有历史均不引用的对象。扫描不会逐块验证仍被引用的普通存档内容，不能替代恢复测试。
- 下载候选仅限登记安装目录内的 `requests/<序号>/<支持的下载文件名>`、`.modlib/.import-XXXXXX/payload` 及 `zml/downloads/<32位小写十六进制>/payload.part`。不会遍历系统临时目录、按时间过期或清除 `.aria2`。相邻续传记录也保护原文件。
- 目录嵌套、符号链接或重解析点、异常文件类型、独立挂载点、过深路径、未知根级保留策略、配置或历史损坏、锁冲突等会中止或令所有根仅报告。最多 100 万目录项、相对路径深 128，快照单份清单最多 48 MiB，重建状态最多 20 万文件和 32 GiB。内存随目录项和历史规模增长。缺少 `zml` 的游戏根不自动初始化。

## 提交、取消和错误

按固定顺序取得外部租约、各活动实例的 `InstanceModLock` 和本机文件锁。锁包括根内 `zml/.storage-management.lock`、`zml/.instance-create.lock`、`zml/install.lock`、`zml/.lifecycle-<相对路径摘要>.lock`、已有的 `.modlib/.lock` 及实例的 `zml/cloud-sync.lock`。检测 `saves/*/session.lock` 与启动工作目录。锁冲突不等待，不按时间强制解锁。Linux 独占创建与 `QLockFile` 兼容的记录并持有 `flock`，释放前按目录描述符、设备号和 inode 确认身份，避免删除复用同一路径的新文件。Windows 使用 `QLockFile`。

持锁重扫并比较文件身份、元数据摘要、引用和候选集合。把本次选中文件以禁止覆盖的同目录移动放入 `.zml-storage-<随机ID>`。再次确认隔离区只有核准文件，复核内容、租约、未移动路径、清单和锁，随后才开始永久删除。Linux 使用校验过的目录描述符及 `renameat2`、`unlinkat`，要求可访问 `/proc/self/fd`。Windows 校验文件 ID，通过文件句柄删除。没有跨卷复制回退，也没有递归删除。

首次永久删除前可取消并逆序回退，原路径已有文件时不覆盖。若回退失败，错误会列出隔离位置。暂存文件保持原名，其目标是隔离目录上一级的同名路径。先退出相关任务并核对两个文件，保留冲突双方。后续扫描发现遗留隔离目录会停止回收。首次永久删除后不再响应取消。部分提交失败会报告已删除的文件数，并尝试恢复剩余文件。此流程依赖写入方遵守共享锁和任务租约，不提供跨根断电原子性，也无法对抗同一用户持续绕过锁替换目录。根目录由调用方信任和登记。Linux 除设备号外还使用 `statx` 的 `STATX_MNT_ID` 辨别同设备下的绑定挂载，扫描和写入前都会核对。缺少挂载标识的环境仅报告。

## 测试

在仓库根目录运行以下命令。

```sh
cmake -S tests/storage -B build/storage-tests -DZML_STORAGE_WITH_INSTANCE_OPERATIONS=ON
cmake --build build/storage-tests -j2
ctest --test-dir build/storage-tests --output-on-failure
```

测试使用临时目录，覆盖硬链接、回收站引用、目录变化、取消及回退。
