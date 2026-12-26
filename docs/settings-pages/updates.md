# 启动器更新子页

`UpdatesSettingsSection` 为[设置页](../settings-page-contract.md)的 `updates` 分类，顺序为 80，使用 `Managed` 模式。此页与首页共用同一个 `LauncherUpdater`，只管理启动器稳定版及启动检查偏好。

## 更新信息

页面只在版本和 SHA-256 均匹配时显示更新器返回的发行说明。缺少正文时仍可核对版本、包名、大小、摘要、安装位置和替换范围。页面不单独请求发行说明。

## 操作和状态

- 打开页面只同步已有状态。手动检查、下载并校验、确认安装是三个独立操作。下载进度见顶栏“下载中心”。
- 使用“保存启动偏好”提交启动检查开关。`AppContext::saveCheckLauncherUpdates` 复核基线，若有冲突则保留草稿。点击“取消更改”可载入最新值。
- 本页检查、下载、校验、安装确认、安装和保存期间报告 `busy`，未提交的开关报告 `dirty`。取消调用原有 `cancel()`，由更新器向共享下载管理器请求取消。以下载管理器的任务终态为准，拒绝取消或迟到的完成通知均不会继续安装。权限撤回后可放弃本页发起的操作和本地草稿。安装写入期间不可取消。失败后可重新检查或重试保存。
- 仅 `Ready` 阶段可打开安装确认框，默认选“否”。同意后重新核对权限、阶段、目标路径、版本、摘要、文件名、大小及来源。只有匹配时才调用原有 `installConfirmed()`。目标或发行包改变时须放弃旧结果并重新检查。备份和替换由该服务完成，用户自己退出并重启。

## 测试

```sh
cmake -S tests/settings-updates -B build/settings-updates-tests
cmake --build build/settings-updates-tests -j2
ctest --test-dir build/settings-updates-tests --output-on-failure
```
