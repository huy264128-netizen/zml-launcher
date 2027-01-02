# 模组依赖影响预览

从「资源管理 → 模组管理」选择一个或多个文件。「预览影响…」按空格的切换规则只读预演。右键「预览影响」可单独预演禁用、卸载、启用或切换。禁用、启用、空格切换、复选框、右键菜单和 Delete 卸载共用 `InstalledModsWidget::run`。卸载仍需原有的文件删除确认。检查到新增影响或不能核实的清单时，再弹出默认取消的预览窗口。确认只对原选择集调用 `InstanceModManager::apply`，继续按文件报告成功和失败，不追加依赖方，不递归卸载。只卸载已禁用项时无需检查活动依赖。

- `include/ModLibrary/ModDependencyEvidence.hpp` 读取清单、核对已取得的平台发布记录和简单版本条件。
- `include/ModLibrary/ModDependencyAudit.hpp` 提供只读审计和反向依赖图。两者都是头文件，顶层和手工枚举源文件的离线测试均无需增加链接单元。
- `include/Gui/InstalledModsWidget.hpp`、`src/Gui/InstalledModsWidget.cpp` 负责后台检查、取消、实例切换、复核并交回原操作。
- `src/Gui/ModDependencyPreview_p.hpp` 为只读和确认两种弹窗。可用 Ctrl+F 和回车查找。依赖方在箭头左侧。

## 依赖检查与提交

`ModDependencyAudit::inspect(InstanceModManager manager, Action action, const QList<InstalledModInfo> &selection, const QList<ModInfo> &trusted = {}, std::stop_token stop = {})` 在工作线程中返回 `std::expected<Report, QString>`。输入来自同一实例的 `manager.list()`。检查阶段持有实例锁，返回后释放。结果包含 `before`、`changes`、`existing`、`resolved` 和 `verifiedReleases`。预期解除的冲突只列为信息。用户确认后重新取得锁，刷新并调用 `Report::stillCurrent` 检查文件身份、状态、索引和路径，失效时停止并刷新。取消和只读预览不提交变更。

**平台记录**　`InstanceManagementPage` 通过 `setTrustedModReleases` 传入当前实例已核验的发布记录，切换实例时清空。项目、发布、文件大小及摘要须与本地文件匹配。Modrinth 和 CurseForge 的 ID 按来源区分。没有可信记录时，仅依据本地清单和已识别的 ID 检查，不联网或上传 JAR。

**修改前快照**　`InstalledModsWidget::apply` 重新取得实例锁并调用 `stillCurrent`。需要保护时，在同一把锁下执行[自动快照](05-instance-automation.md)。校验或快照失败、操作取消时停止，成功后才按文件应用变更。

## 范围

- 以文件为单位合并多 ID 和别名。以整批操作后的启用集合判断，未选的禁用项不能满足依赖。保留可用的重复提供者时不报告缺失。硬依赖可跨层传递，可选关系只提示到本层。先传递明确影响，再处理不确定关系。每个受影响文件至多展开一次，长链逐层保留，单行路径最多展示 12 段。
- 复用 `readModMetadata` 支持的顶层清单，不展开内嵌 JAR。复杂表达式、无法确定的别名版本和不完整的清单显示待核实。基于范围的提示不能替代加载器实际解析。预览不会下载或修改文件。
- 原操作可能部分成功。预览按所选操作全部成功计算，最终结果和错误以落盘后列表为准。请勿在操作期间从外部原地改写文件。

## 测试

在仓库根目录运行以下命令。

```sh
cmake -S tests/mod-dependency-audit -B build/mod-dependency-audit-tests
cmake --build build/mod-dependency-audit-tests -j2
ctest --test-dir build/mod-dependency-audit-tests --output-on-failure
```

测试使用临时实例、模拟 JAR 和 Qt 离屏窗口，覆盖多 ID、别名、传递依赖、现有冲突和失效预览。
