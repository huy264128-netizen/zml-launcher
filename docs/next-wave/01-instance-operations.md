# 实例重命名与删除

在首页左侧右键点击实例，选择「重命名实例…」或「删除实例…」。删除时核对实例名称和路径，点击一次「永久删除」即可。实例目录、存档、模组、设置、配置修订版和本地快照会一并删除，不经过回收站，无法撤销。版本绑定实例还会删除该目录中的版本 JSON 和 JAR。

如果游戏目录中还有旧版回收站条目，右键实例树空白区域可打开「管理旧版已删除实例…」恢复或清理这些条目。新删除的实例不会出现在这里。

## 目录和标识

实例和回收站编号均为 32 位小写十六进制 UUID，排除全零。实测 Qt 6.12.1 的 `QUuid::fromString(id)` 不能直接读取 `QUuid::Id128` 生成的无连字符文本。该格式同时适用于 `entry.json` 的 `id`、`instanceId` 和 `game/zml/instance-id.json` 的 `id`。有效记录示例见测试 `trashAndRestore`。

- 旧版回收站位于 `<游戏根>/zml/instance-trash/<条目 UUID>/`。每个条目有 `entry.json`、完整实例目录 `game/` 和可选的快照历史目录 `history/`。`entry.json` 记录 `name`、`versionAsInstance`、`instanceId` 等，版本绑定实例的入口仍为 `game/<name>.json`。
- [存储审计](02-storage-management.md)将上述目录内的实例、历史清单和共享硬链接计入引用。遇到回收站记录损坏或 `zml/.instance-operation-*` 未完成事务时禁止清理。删除实例不触碰 `zml/snapshots/objects`、共享资源库 `.modlib`、托管版本和共享游戏资源。
- 根级互斥使用现有 `zml/.instance-create.lock`、`zml/install.lock`。同实例复用 `InstanceModLock` 和 `zml/.lifecycle-<实例相对路径的 SHA-256>.lock`。跨进程运行者也应持有对应游戏目录的锁。写入期间均采用非阻塞申请并禁用按时间抢锁。
- 树发出 `InstanceTreeWidget::instancesChanged(const QString &root)`，接收者刷新整个页面的实例列表和选择。仅刷新树会让首页下拉框下标失配。

## 接口与数据约定

头文件 `GameInstance/InstanceOperations.hpp` 的命名空间为 `zml::instances`。除 `refreshInstances` 外，在后台线程使用。所有路径为绝对路径。`Result<T>` 为 `std::expected<T, QString>`，错误可按纯文本展示。

- `previewRename(game, newName, cancel)` 和 `previewDelete(game, cancel)` 接收 `instances/<名称>` 或非托管的 `versions/<名称>`。预览不写盘。直接删除不分配新身份，也不创建回收站目录。
- `trashEntries(root, cancel)` 按移入时间倒序返回条目。用 `TrashEntry::id` 定位，不使用名称或行号。损坏的记录仅显示 `error`，`purging` 为真时只允许重新预览永久删除。
- `previewRestore(root, id, newName, cancel)` 省略新名时恢复原名。`previewPurge(root, id, cancel)` 会列举隐藏文件和子目录，`change().files/bytes` 给出用户数据和历史记录的数量、逻辑字节数，不代表实际释放的磁盘空间。
- 调用方展示 `Preview::change()` 后，改名和恢复使用 `Confirmation::Proceed`。直接删除调用 `apply(preview, Confirmation::DeletePermanently, {}, cancel)`，仅清理旧回收站条目时需在第三个参数传入用户输入的原名。`Confirmation::Cancel` 从不落盘。取消令牌为可选 `std::shared_ptr<std::atomic_bool>`。提交前取消会回退，进入不可逆阶段后不再响应取消。
- `instanceId(game)` 对尚未分配身份的实例返回空字符串。首次成功改名时写入 `game/zml/instance-id.json`，格式为 `{"format":"zml-instance-identity","version":1,"id":"<32 位小写 UUID>"}`。实例 ID 随目录一起移动。副本若带有相同 ID 则停止操作，复制和导入新实例不应复制该身份文件。
- 改名保留原分组。删除时保留空分组，仅在被删除的实例是当前选择时清空选择。恢复旧条目时原分组已不存在则放回根目录，已有的新选择优先。树会聚焦恢复或改名后的节点，焦点与当前启动选择分别处理。
- `refreshInstances(DotMinecraft &)` 只能在 GUI 线程调用，重读游戏根并同步 `AppContext::minecraftDirs` 中同一根的副本。后台直接调用接口的其他入口在成功后也须刷新缓存和所有展示列表。处理 `Change::warning` 时应提示检查暂存目录，不能再次执行已经提交的操作。

### 版本与快照

- 根据 `zml/version.json` 的 `managed` 判断托管状态，不从名称前缀推断。版本绑定实例迁移同名 JSON、JAR 和已有 SHA-1 附件。JSON 中与目录同名的 `id` 及指向自身的 `jar` 跟随改名。校验并重算 JSON 的已有附加摘要，JAR 内容不改写。
- 在活跃目录和旧版回收站中查找 `inheritsFrom`、`jar`，改名时同步直接引用，间接依赖也申请锁。托管入口依赖该版本时阻止修改。仍有引用时阻止删除。若旧名已被另一个活跃版本使用，恢复到其他名字时不会重绑它的引用。裸版本改名引起基础版本标识变化时，将原 Minecraft 版本要求保存在缺省元数据中。
- 既有快照索引位置为 `zml/snapshots/<SHA-256(实例相对路径 UTF-8)>`。改名时搬移索引，迁移 V1 世界快照的名称、V2 清单的 `instance`、配置修订版 `parent` 和由清单摘要命名的目录。每个原清单的标识、摘要、序号和父指向都要通过检查。历史内容对象、配置增量和 `stateHash` 不改写。若新名称已有游离历史或冲突版本文件则停止。
- 直接删除会移除该实例的历史索引，保留共享快照对象。重新打开快照界面或恢复前，必须重新调用 `zml::lifecycle::snapshots(game)` 和 `configurationVersions(game)`，不要复用改名前的清单路径或恢复预览。
- 旧版实例快照可能把版本的 `.json.sha1`、`.jar.sha1` 附件作为普通文件收录。改名时将新附件路径加入快照清单的 `protected`，保护改名后当前附件。恢复旧快照仍可能还原旧文件名下的原始附件。若历史中已存在拟用名称的版本文件或校验附件，需换用其他名称。

### 互斥与异常处理

根级锁和按路径排序的源、目标、依赖实例租约在重新预览之前申请，并持有到提交或回退结束。另核对云同步锁、`zml/natives/launch-*`、已启用及禁用存档的 `session.lock`。世界锁按操作系统实际锁状态判定。出现残留启动工作目录或云锁时先核实再处理，程序不会冒险删除它们。`QLockFile` 按路径解锁，目录实际搬移时会释放源同步锁，在目标路径马上重新申请。两端的生命周期锁与根锁持续持有。

创建、编辑、分组和同步操作需要遵守同一锁协议。已经持有实例锁的调用方应复用该锁，避免同路径嵌套加锁。文件身份和摘要复核无法阻止其他程序在最后一次检查后写入。

同卷事务位于 `zml/.instance-operation-XXXXXX`，`journal.jsonl` 记录移动和创建的相对路径。直接删除先将实例及其历史移入本次事务的临时目录，提交分组和选择后逐项复核并删除预览中的文件。只解除实例内的硬链接，不清空共享资源目录。提交前保存或移动失败会按相反顺序回退。提交后清理失败会提示剩余文件的位置，避免将残缺的实例放回列表。旧回收站条目的清理仍用 `purging` 状态记录进度。

回退受阻时保留原文件、备份和日志，并拒绝新的变更。断电或强杀后不自动重放日志。应停止其他写入，先备份完整游戏根，再按日志核对源、目标和暂存内容，切勿直接删除暂存目录。

## 测试

在仓库根目录运行以下命令。

```sh
cmake -S tests/instance-operations -B build/instance-operations-tests -DZML_TEST_STORAGE_AUDIT=ON
cmake --build build/instance-operations-tests -j2
ctest --test-dir build/instance-operations-tests --output-on-failure
```

测试覆盖树菜单、跨进程互斥、历史迁移、版本引用、存储扫描、操作中断和回退。
