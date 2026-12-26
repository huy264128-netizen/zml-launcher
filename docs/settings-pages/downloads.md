# 下载与网络

`DownloadsSettingsSection` 是 [SettingsPage](../settings-page-contract.md) 的 `Managed` 子页。注册键为 `downloads`，顺序为 40。并发即时调整，只在本次启动器运行期间有效。本页不需要 `AppContext`，不写 `launcher.json`、Keychain 或其他配置，不完成首次引导。

- 直接使用同一 `DownloadManager` 的 `concurrency()`、`setConcurrency()` 和 `concurrencyChanged`。aria2 支持 1–128，调低上限不会中断正在下载的文件。后端不支持该范围时隐藏调整控件。拒绝、未确认或发现旧值过期时恢复管理器当前值并允许重试。控件同步用 `QSignalBlocker` 避免回写。不创建下载器、提交任务或启动轮询。

## 镜像源

[MirrorSettingsSection](../../include/Gui/MirrorSettingsSection.hpp) 的注册键为 `mirrors`，顺序为 45。工厂注册时读取应用配置目录下的 `mirrorSources.json`。数组中的每条记录保存服务标识 `service`、手动顺序 `order` 和已勾选的 `enabled`。只接受内置来源标识。文件不存在时默认启用所有源，初始顺序为官方源在前。文件存在时按保存的配置加载，记录缺失或无效的服务只使用官方源。手动更改通过 `ConfigWriteBatch` 提交后才更新运行中的路由，失败恢复列表。这里不修改首次引导标记。

同目录下 `mirrorPolicy.json` 的布尔值 `autoRankOnStartup` 默认是 `true`。注册时或重新开启开关后，[MirrorRanker](../../src/Download/MirrorRanker.cpp) 对至少有两个已选来源的服务异步测速。每台主机只建立一次 TLS 连接，超时为 4 秒。每个服务独立完成排序并更新 `Routes`，失败的源排在最后，同延迟时保留手动顺序。延迟和自动顺序仅保存在内存。关闭开关会取消未完成的测量并恢复手动顺序。手动改动某项服务会让它退出本轮排序，不影响其他服务。

CurseForge 密钥由镜像源页管理。密钥变化时，`sourceChanged` 通知资源下载页刷新。其他入口修改同一密钥时，镜像源页会保留未提交的输入并提示冲突。

- 密钥输入框以密码模式显示，已有密钥不回填。“仅本次使用”调用 `CurseForgeSource::setSessionKey`，由服务验证格式。该动作不请求网络，也无法证明密钥已获官方授权。格式错误保留草稿供修改。清空输入或“放弃输入”只丢弃本地编辑。“清除密钥”仅在已有密钥且无草稿时可用。成功提交或放弃后清空输入和撤销历史。
- 非空输入即置 `dirty`。切换分类、一级导航、刷新和并发通知保留草稿。撤销写权限后仍可放弃输入。容器通过 `pendingPageKeys()` 和 `closeBlocked` 保护未提交编辑。两项写入均为同步操作，无待处理的异步保存。`Managed` 模式使用页内按钮，容器的 `applyRequested` 和 `discardRequested` 仅供 `Explicit` 页面使用。

## 测试

```sh
cmake -S tests/settings-downloads -B build/settings-downloads-tests
cmake --build build/settings-downloads-tests -j2
ctest --test-dir build/settings-downloads-tests --output-on-failure
```
