# 云存储设置

[CloudSettingsSection](../../include/Gui/CloudSettingsSection.hpp) 是 [SettingsPage](../settings-page-contract.md) 的 `Managed` 子页。注册键为 `cloud`，标题为“云存储”，顺序为 60。宽窗左列列出账号，右列显示详情或编辑表单。窄窗把账号列表放在详情上方，编辑时收起列表。子页沿用启动器样式和容器提供的滚动区域。

## 账号服务

首次进入分类时，页面在 GUI 线程取得 `context.storageAccounts()`，与实例云同步共用同一个存储管理器。

| `Access` 字段 | 用途 |
| --- | --- |
| `std::function<bool()> canManage` | 在 GUI 线程无副作用地检查宿主是否允许管理存储账号和发起检测。结合首页实际忙碌状态和业务锁，不要把本次操作造成的管理器忙碌当成宿主撤权。缺失或返回假时仅可查看、重试加载和处理本地草稿。 |
| `std::function<bool()> canAuthorize` | 检查宿主是否允许交互式 OAuth 和刷新已有授权。缺失或返回假时禁用应用凭据输入、授权和 OAuth 检测，仍可在有管理权限时操作其他类型。浏览器、回调端口或服务端拒绝等错误由原有授权流程返回。 |
| `std::function<void(CloudSettingsSection &)> watch` | 子页创建时调用一次。可将宿主的权限变化信号连接到 `&section, &CloudSettingsSection::refreshAccess`，使有草稿的隐藏页也能响应撤权。跨对象捕获使用 `QPointer` 或保证生命周期，不捕获短期局部变量的引用。 |

## 操作边界

- 添加、编辑、默认选择、授权、检测与断开都通过现有 [StorageManager](../../include/CloudStorage/StorageManager.hpp) 完成。账号校验使用 `StorageAccount::validate`、`credentialScope`。本地目录、WebDAV、S3、Google Drive、OneDrive 和 Dropbox 的配置见[云存储账号说明](../CloudStorage.md)。同名账号按 UUID 区分，已保存的服务类型不可改。
- 本页只管理账号。默认账号不会改动已绑定实例。`check(id)` 只查询普通账号能力，不发起传输、不申请同步令牌、不进行写入测试。OneDrive 可能在首次访问时创建应用文件夹，因此检测前单独确认。断开需确认，只移除本机记录及关联凭据。远程文件和服务端授权保留。绑定、预览和传输仍由[实例云同步](../InstanceSync.md)处理。
- `accounts()` 只返回元数据。密码、S3 两个密钥、Google Client Secret 和刷新令牌交给系统钥匙串。编辑时不回填，服务身份不变时可留空沿用。切换服务、保存成功或取消编辑会清空敏感输入和撤销记录。界面仅解释已识别的授权范围，能力表区分已确认、服务声明、不支持和未知，过期或重新检测后不沿用旧结论。
- 页内按钮管理单次提交和取消。修改输入标记 `dirty`，恢复原值后清除标记，本页在途操作标记 `busy`。先监听 `finished` 再提交，兼容同步完成和服务拒绝。只取消本页的授权或检测，进入凭据提交阶段需等待结果。直接释放子页时也不会取消其他入口的操作。取消授权与放弃草稿分开。保存失败保留草稿，读取失败时禁止写入并可重新加载。宿主暂时拒绝权限时可点“重新检查权限”。公共状态不传账号、凭据、认证请求或后端错误原文。
- 通过 `refreshRequested` 和共享管理器通知更新视图，填值应用 `QSignalBlocker`。保存时复核目标元数据、默认账号选择及权限。其他入口提交同一 UUID 时即使只改变凭据也保护已有草稿。页面比较 `storageAccounts.json` 的文件内容版本，检测到外部修改时要求重新加载。无关账号的变动可合并，同一账号冲突需取消编辑并核对。版本检查不提供跨进程写锁，无法排除检查后并发写入或服务未通知的钥匙串外部修改。
- 不写 `launcher.json`，不改变 `initialized`、`requireInit`、游戏账号、实例绑定或自动同步策略。

## 测试

```sh
cmake -S tests/settings-cloud -B build/settings-cloud-tests
cmake --build build/settings-cloud-tests -j2
ctest --test-dir build/settings-cloud-tests --output-on-failure
```
