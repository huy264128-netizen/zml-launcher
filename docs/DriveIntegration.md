# Google Drive 与 OneDrive 接入调研

目标是让官方版用户在「设置 → 云存储」选择服务后直接用浏览器授权，同时保留自建应用入口。两者都可以沿用桌面端直连，存档和令牌无需经过 ZML 服务器。

## 已有能力

[云存储设置](CloudStorage.md)默认使用 ZML 的微软应用连接个人 OneDrive，并在[构建时注入](CI.md)桌面应用凭据后提供 Google Drive 默认授权。两者均可勾选「使用自定义应用」。[授权实现](../src/CloudStorage/StorageOAuth.cpp)已使用系统浏览器、PKCE S256、随机 state 和动态回环端口。[账号管理器](../src/CloudStorage/StorageManager.cpp)负责刷新与保存，刷新令牌进入系统钥匙串。云盘授权与 Minecraft 游戏登录分开。

[网盘实现](../src/CloudStorage/SyncDrives.cpp)已支持分页、建目录、上传和下载。[实例同步](InstanceSync.md)把文件拆成 4 MiB 内容块，最后发布清单。单块符合 [Google 多部分上传建议的 5 MB 范围](https://developers.google.com/workspace/drive/api/guides/manage-uploads)和 [Graph 单次上传的 250 MB 上限](https://learn.microsoft.com/en-us/graph/api/driveitem-put-content?view=graph-rest-1.0)。首版保留现有格式，网络中断后重新预览并复用已上传且通过校验的块。

## 官方应用注册与发布

### OneDrive

1. 个人 OneDrive 优先复用游戏登录的 `AppCredentials::Microsoft::clientId`。核对现有 Entra 应用的账号受众、桌面回调 `http://localhost/` 和 Graph 委托授权。仅在需要独立管理应用授权或现有注册不满足目标账号类型时考虑另行注册。[微软授权码流程](https://learn.microsoft.com/en-us/entra/identity-platform/v2-oauth2-auth-code-flow)
2. 官方个人账号配置的授权和令牌端点都使用 `consumers`，与游戏登录一致。自定义应用保留现有 `common` 行为。每次授权独立生成 PKCE 验证值和 state，用户连接 OneDrive 时再请求 Graph 权限。游戏与云盘分别取得和保存各自的令牌。
3. 使用 Microsoft Graph 委托权限 `Files.ReadWrite.AppFolder`，授权时另请求 `offline_access`。以 `/me/drive/special/approot` 为根。微软[应用目录指南](https://learn.microsoft.com/en-us/graph/onedrive-sharepoint-appfolder)支持此用法，[权限表](https://learn.microsoft.com/en-us/graph/permissions-reference#filesreadwriteappfolder)仍将委托权限列为预览。先验证个人账号，再单独验证组织租户的同意策略。遇到拒绝时提示原因，保留原权限范围。

### Google Drive

1. 在 Google Cloud 建立项目，启用 Drive API，配置 Google Auth Platform 品牌、支持邮箱、受众和测试用户，创建 Desktop app 客户端。沿用 `http://127.0.0.1:<动态端口>/` 和离线授权。
2. 仅申请 [drive.file](https://developers.google.com/workspace/drive/api/guides/api-specific-auth)。它属于非敏感范围，可管理应用创建的文件。保留「我的云端硬盘」根目录下的可见同步目录。若以后支持用户指定已有目录，可单独评估 Google Picker。
3. [桌面 OAuth 文档](https://developers.google.com/identity/protocols/oauth2/native-app)将令牌请求中的 `client_secret` 列为可选，ZML 当前在账号校验、界面及授权层均要求填写。先用新桌面客户端实测省略该字段的首次换令牌和重启后刷新，分别记录结果。若两步都成功，仅对该官方配置放宽校验。若服务要求该字段，先保留自建模式，评估官方构建时注入桌面凭据的分发方案。桌面程序无法保密，构建注入只能避免凭据进入源码。遵守 [Google OAuth 政策](https://developers.google.com/identity/protocols/oauth2/policies)，禁止将 Google 应用凭据提交到公开仓库。
4. 外部应用处于 Testing 时，申请 Drive 权限的[刷新令牌有效期为 7 天](https://developers.google.com/identity/protocols/oauth2)。发布前切换到正式状态，按控制台要求完成品牌验证，并验证长期刷新。

## 改动和迁移建议

- [云存储页](../src/Gui/CloudSettingsSection.cpp)为新账号提供「使用 ZML 应用」和「自定义应用」。构建缺少对应官方配置时只显示自定义入口。旧账号保持原配置，保存实际 Client ID，防止升级后静默切换。
- [凭据范围](../src/CloudStorage/StorageAccount.cpp)已包含 Client ID，[同步目标摘要](../src/CloudStorage/InstanceSync.cpp)还包含本地账号 UUID。更换应用后，即便网盘账号和同步编号相同，也可能看不到原目录。重新授权同一应用时也可能选中另一个用户。建议重新交互授权后暂停旧自动任务，要求重新预览并确认绑定。
- 迁移时保留旧账号，先用旧应用核对并下载所需版本，另做本地备份。新增官方账号，用新同步编号首次上传，再在第二台设备下载核对。这样迁移的是所选状态，旧版本历史仍留在原位置。若旧授权不可用且本地不完整，先恢复旧访问权限，避免把空列表当作迁移成功。
- 检测服务能力只查询列表、授权范围和可用配额。首次写入应由用户确认。对旧绑定突然返回空目录、Google 重名目录、权限撤销和配额不足，暂停自动传输并给出恢复入口。

## 验证范围

本次按[本地测试说明](CloudStorage.md#测试)重新构建，允许监听回环端口后，`cloud_storage`、`cloud_instance_sync`、`cloud_sync_drives` 均通过。使用模拟网络，未启用可选钥匙串集成测试，未使用真实云账号。

发布前使用临时测试世界，在 Linux 和 Windows 分别验证以下流程。

1. 浏览器授权、取消、重启后钥匙串读取、刷新令牌轮换、服务端撤销后重新授权。
2. 设备 A 上传跨多个块的世界，设备 B 使用同一应用、网盘账号和同步编号下载，比较文件摘要。验证 OneDrive 实际下载跳转域名及 Google 空目录首次创建。
3. 两端分别修改同一世界后双向同步，确认保留双方副本。再测试并发首传、断网重试、限流和配额不足，核对未完整上传时不会发布新清单。
4. 同一应用切换用户、同一用户切换应用，确认旧绑定不会自动向新目标上传。
