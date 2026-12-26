# 下载与网络

`DownloadsSettingsSection` 是 [SettingsPage](../settings-page-contract.md) 的 `Managed` 子页。注册键为 `downloads`，顺序为 40。并发即时调整，只在本次启动器运行期间有效。本页不需要 `AppContext`，不写 `launcher.json`、Keychain 或其他配置，不完成首次引导。

- 直接使用同一 `DownloadManager` 的 `concurrency()`、`setConcurrency()` 和 `concurrencyChanged`。aria2 支持 1–128，调低上限不会中断正在下载的文件。后端不支持该范围时隐藏调整控件。拒绝、未确认或发现旧值过期时恢复管理器当前值并允许重试。控件同步用 `QSignalBlocker` 避免回写。不创建下载器、提交任务或启动轮询。

## 镜像源

[MirrorSettingsSection](../../include/Gui/MirrorSettingsSection.hpp) 的注册键为 `mirrors`，顺序为 45。工厂注册时读取应用配置目录下的 `mirrorSources.json`。数组中的每条记录保存服务标识 `service`、所有候选的 `order` 和已勾选的 `enabled`。只接受内置来源标识。未配置或无效时使用官方源。通过 `ConfigWriteBatch` 提交后才更新运行中的路由，失败恢复列表。这里不修改首次引导标记。

CurseForge 密钥由镜像源页管理。密钥变化时，`sourceChanged` 通知资源下载页刷新。其他入口修改同一密钥时，镜像源页会保留未提交的输入并提示冲突。

- 密钥输入框以密码模式显示，已有密钥不回填。“仅本次使用”调用 `CurseForgeSource::setSessionKey`，由服务验证格式。该动作不请求网络，也无法证明密钥已获官方授权。格式错误保留草稿供修改。清空输入或“放弃输入”只丢弃本地编辑。“清除密钥”仅在已有密钥且无草稿时可用。成功提交或放弃后清空输入和撤销历史。
- 非空输入即置 `dirty`。切换分类、一级导航、刷新和并发通知保留草稿。撤销写权限后仍可放弃输入。容器通过 `pendingPageKeys()` 和 `closeBlocked` 保护未提交编辑。两项写入均为同步操作，无待处理的异步保存。`Managed` 模式使用页内按钮，容器的 `applyRequested` 和 `discardRequested` 仅供 `Explicit` 页面使用。

## 测试

```sh
cmake -S tests/settings-downloads -B build/settings-downloads-tests
cmake --build build/settings-downloads-tests -j2
ctest --test-dir build/settings-downloads-tests --output-on-failure
```
