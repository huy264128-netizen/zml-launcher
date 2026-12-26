# 游戏账号设置页

`AccountsSettingsSection` 是 [SettingsPage](../settings-page-contract.md) 下的 `Managed` 分类，键为 `accounts`，顺序为 30。页面直接提供账号列表、默认选择和两块皮肤预览。登录、刷新、移除、保存默认选择和上传皮肤彼此独立。只有默认选择草稿与本地待上传的 PNG 会标记为未保存，认证、移除、提交及可取消的皮肤读取会标记为处理中。切换分类不提交。未保存的两项可以分别放弃，失去写权限后仍可放弃。

## 账号操作与回调

`makeAccountsSettingsPage` 复用首页的认证会话。读取、刷新、保存和移除以 UUID 标识账号。设置页浏览的账号与当前实例绑定的账号相互独立。

| `Services` 成员 | 行为与完成条件 |
| --- | --- |
| `access()` | 返回 `Access`。仅在账号已加载、具有修改权限、`!isBusy()` 且没有安装等互斥操作时设置 `writable`。不能用 `canStartSession()`。写入和回滚期间保持 `savingProfiles`，不得展示暂存列表。只在本页发起的认证仍可取消时给出对应的 `cancellableRequest`。读取失败后的重试权限单独用 `canRetryLoad`。 |
| `observe(receiver, notify)` | 用 `receiver` 作为 Qt 连接上下文。账号读取、认证阶段、钥匙串写入、游戏运行、安装、修复、关闭状态、默认偏好和账号列表变动时调用 `notify()`。通知只要求重新查询，不携带账号对象、令牌、原始错误或授权链接。 |
| `authenticate(request, target, done)` | `request` 是本次请求的临时标识。空 `target` 表示调用首页现有会话的 `signIn()`。非空时按玩家 UUID 重新定位并先 `invalidateSession()`，再用同一会话 `refresh()`。首页先登记请求再启动，拒绝受理返回 `false`。只接受来自该次会话并通过 `launchAccount()`、目标 UUID 匹配检查的结果。复用首页现有的 `context.saveOnlineProfiles` 路径，保存或回滚完成后释放写锁、刷新首页列表并调用 `done(AuthResult, actualUuid)`。仅 `Saved` 要传入实际玩家 UUID。其他结果为 `Cancelled`、`Failed`、`SaveFailed`。不要把 `authenticated` 当作保存成功。 |
| `cancel(request)` | 复核请求标识、手动认证来源、会话仍忙且未进入写入阶段。沿用首页 `cancelAuthentication()` 作废旧会话，确认失效后才返回 `true`。不取消其他页面或游戏启动的刷新。异步取消可返回 `false` 并由原请求的完成回调报告最终结果。 |
| `remove(target, done)` | 页面已做默认否的确认。首页仍须重新核验身份和写权限，按 UUID 移除，复用 `savingAccounts`、`AppContext::saveOnlineProfiles` 和 `refreshOnlineAccounts()`。拒绝受理返回 `false`，受理后在持久化及必要的回滚完成、释放锁后调用 `done(ok)`。只处理在线账号。钥匙串清理可能在 JSON 提交后失败，此时需重新核对账号列表并报告清理失败。 |
| `retryLoad()` | 调用 `HomePage::retryOnlineProfilesLoad()`，通过 `whenOnlineProfilesReady` 等待结果。 |
| `saveDefault(baseline, desired)` | `AppContext::saveDefaultAccount` 核对基线并保存 UUID，成功后刷新未绑定账号的实例。 |
| `skins` | `settingsSkinService()` 提供皮肤服务，一次处理一个请求。 |

## 保存与隐私

- 默认选择仅保存空字符串或 `QUuid::Id128`。列表增删时按 UUID 保留选择，不自动回退到其他默认账号。出现字段冲突时保留草稿并要求放弃后再选。已移除的默认账号会显示为失效项。移除已保存的默认账号时，只有确认框明确说明、没有其他默认草稿且基线未变时才随后清除它。若第二步失败，页面保留清除草稿供重试。不会写入 `Instance::selectedOnlineAccount`。
- 仅有在线元数据的账号不代表可启动。登录刷新、启动前的权益检查仍由首页负责。此页没有启动入口。皮肤操作和确认后都会重新检查权限、所选 UUID 及 `launchAccount()`。本地预览绑定到选图时的 UUID，切换账号前需上传或放弃。换肤会影响此账号的所有 Java 版实例。
- 使用 `SkinService::decode` 处理不超过 256 KiB 的 64×64 或 64×32 PNG，旧版限经典模型。另存使用 `QSaveFile`。网络读取可取消，已发出的上传和恢复不会在关闭时撤销，网络中断后请重新读取确认。服务的网络和材质校验见 [账号皮肤](../PlayerServices.md)。
- 登录和钥匙串错误只显示本地脱敏提示。账号对象、刷新令牌、访问令牌、认证请求与本地文件路径不放入注册信息、公共状态、控件属性、提示或日志。没有明文回退。

## 测试

```sh
cmake -S tests/settings-accounts -B build/settings-accounts-tests
cmake --build build/settings-accounts-tests -j2
ctest --test-dir build/settings-accounts-tests --output-on-failure
```
