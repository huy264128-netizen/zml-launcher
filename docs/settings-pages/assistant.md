# AI 助手设置

[AssistantSettingsSection](../../include/Gui/AssistantSettingsSection.hpp) 是 [SettingsPage](../settings-page-contract.md) 的 `Managed` 子页，键为 `assistant`，顺序为 50。表单直接放在分类内容区。注册时不读配置或钥匙串，首次进入并获得权限后调用共享服务的 `ensureLoaded()`。

## 访问权限

- `CanConfigure` 是 GUI 线程上同步、无副作用的 `std::function<bool()>`。宿主判断当前是否允许编辑模型设置及发起测试。缺少回调或返回假时禁用写操作并说明原因。提交前会复核权限和服务状态。这个判断不赋予文件、实例、网络搜索等聊天工具权限。
- `Bind` 是可选的 `std::function<void(AssistantSettingsSection &)>`，惰性工厂创建子页时调用一次。用传入的子页作为连接接收者，把宿主的权限变化通知接到 `AssistantSettingsSection::refreshAccess()`。捕获宿主对象时用 `QPointer` 并检查存活。撤权后可放弃草稿，已提交的写入要等待最终结果。
- 共享服务的 `modelChanged` 已由 [ChatPage](../../src/Gui/ChatPage.cpp) 监听。更换协议、根地址、模型或密钥会中断旧回复、开启新对话并重置额外工具权限，保留未发送文本。仅调整超时或流式开关时无需清空对话。

## 操作和数据范围

- 可通过 ChatGPT 账号登录，也可配置 OpenAI Responses 或 Gemini 服务，填写模型 ID、API 根地址和密钥。沿用 `AssistantConfig::validate()` 和 `Model::normalizedBaseUrl()`。服务地址与凭据满足查询条件时，会自动获取模型列表。仅数字回环地址可用 HTTP。流式显示默认开启，关闭后等待完整回复。超时 1–600 秒，默认 60 秒，流式按读取空闲时间计时。
- ChatGPT 浏览器授权完成并换取令牌后，自动向钥匙串保存凭据。同一服务的当前登录立即更新，不提交模型、超时等编辑。首次登录尚无对应配置时，凭据引用以 `loginOnly` 记录放在 `assistant.json` 末尾，按规范化地址匹配，不计入模型列表，保存模型时再关联。取消表单更改不会撤销登录，清除全部配置会同时清除这些登录。
- 密码框从不回填已有密钥。只有协议和规范化后的根地址相同且基线未变，留空才沿用当前密钥。切换协议或修改地址会清空输入和撤销历史。无需认证的自建服务可选择“不使用密钥”。丢失原有密钥时须补填或明确选择不使用。
- “测试连接”单独确认目标和可能费用。使用临时 `Agent` 和空白 `History`，只发送一条要求模型回复 OK 的测试消息，不带聊天历史、实例或工具，`maxToolRounds = 0`。可停止测试，不会自动保存。设置变化或撤权时取消测试。只显示结果及客户端生成的纯文本错误，不显示回复正文、请求头或密钥。
- “保存”直接调用 `apply`，“仅本次使用”保留确认。前者由服务写入 `assistant.json` 和系统钥匙串，后者不改已保存内容。可确认恢复已保存配置。读取失败时可重试或明确选择“填写临时配置”，此时持久保存仍禁用。
- 无草稿时才可清除。确认后 `clear()` 移除当前临时配置及已保存设置并请求删除相应密钥。仅有临时配置时只清空本次会话。所有确认默认取消。若配置已发布而旧密钥清理失败，显示清理警告，不会重复提交。真正写入失败保留草稿，用户可重试。
- `Managed` 使用页内按钮。容器的 `applyRequested`、`discardRequested` 仅供 `Explicit` 页使用。控件回填使用 `QSignalBlocker`，只在干净且空闲时刷新。“取消更改”只放弃未提交编辑。草稿、在途写入或连接测试通过 `pendingPageKeys()` 保护，普通读取不阻止退出。
- 基线只记录模型变化次数、超时、流式开关和保存状态等非敏感信息。其他入口通过同一服务提交或重新读取时，存在冲突就保留草稿并要求取消更改后查看最新内容。本页依赖共享服务通知，未自行监视磁盘或钥匙串。不会读写 `launcher.json`、更改 `initialized` 或调用全量配置保存。

## 测试

```sh
cmake -S tests/settings-assistant -B build/settings-assistant-tests
cmake --build build/settings-assistant-tests -j2
ctest --test-dir build/settings-assistant-tests --output-on-failure
```
