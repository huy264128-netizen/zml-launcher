# 云存储账号与服务能力协商

打开顶栏 **设置 → 云存储**。选择“添加”，填写服务信息并保存。OAuth 服务需要点击“授权并保存”，在系统浏览器中登录。选择已保存的账号后点击“检测服务能力”。

账号检测不会扫描或上传游戏目录。服务端可能记录 API 请求，OneDrive 可能在首次访问时创建应用文件夹。需要跨设备同步时，双击已有实例，打开「基本设置 → [云同步](InstanceSync.md)」，单独保存绑定、预览差异并确认传输。

## 配置服务

| 服务 | 需要填写 | 检测内容 |
| --- | --- | --- |
| WebDAV | 最终 HTTPS 目录地址、用户名、密码或应用密码 | Basic 认证，OPTIONS 和 Depth 0 PROPFIND，读取目录属性、可选 ACL 和剩余空间。不会跟随重定向 |
| Google Drive | 默认使用 ZML。自定义时填写已启用 Drive API 的桌面应用 Client ID 和 Client Secret | 在 drive.file 授权范围内查询一页文件 ID 和 storageQuota |
| OneDrive | 个人账号默认使用 ZML。自定义时填写已注册桌面回调 http://localhost/ 的 Microsoft Entra 应用 Client ID | 使用 Files.ReadWrite.AppFolder 和 offline_access，在应用文件夹内查询一页子项 ID |
| Dropbox | 建议使用 App Folder 应用，将 App key 填入 Client ID。登记精确回调 http://localhost:53683/ | 查询应用目录与空间用量，申请 files.metadata.read、files.content.read、files.content.write 和 account_info.read |
| S3 兼容存储 | HTTPS 桶地址、签名区域、Access Key ID 和 Secret Access Key | 使用 SigV4 请求 ListObjectsV2，最多返回一个键。需要 ListBucket 权限 |
| 本地文件夹 | 已存在的绝对路径，可为已挂载网盘目录 | 后台检查目录属性、卷只读标志和可用空间。不能据此判断网盘客户端是否在线或已经上传 |

S3 可填写虚拟主机形式的桶地址，也可填写服务端支持的路径形式，如 `https://storage.example.org/my-bucket`。当前使用长期密钥，不支持临时会话令牌。WebDAV 和 S3 的地址不能携带用户信息、查询参数或片段。请不要将凭据放进名称、地址、路径等普通字段。

新建个人 OneDrive 或 Google Drive 账号时，填写名称后点击「授权并保存」即可。勾选「使用自定义应用」可改用自己的应用，Google 需同时填写 ID 和密钥。未[配置 Google 构建凭据](CI.md)时直接显示手填字段。已有账号继续使用原应用。Dropbox 仍需自建应用。

授权流程使用 PKCE S256 和本机回环回调。Google 和微软使用动态端口，Dropbox 使用固定端口 53683。OneDrive 与 Minecraft 游戏账号分别授权。参考 [Google 桌面 OAuth](https://developers.google.com/identity/protocols/oauth2/native-app)、[Drive 权限](https://developers.google.com/workspace/drive/api/guides/api-specific-auth)、[OneDrive 应用目录](https://learn.microsoft.com/graph/onedrive-sharepoint-appfolder) 和 [Dropbox 授权指南](https://developers.dropbox.com/oauth-guide)。

## 账号生命周期

- 同一服务可以有多个账号，首次保存自动分配 UUID，编辑保留 UUID。首个账号默认选中，移除默认账号后选用剩余的首个账号。显示名称无需唯一。
- 账号单独保存，关闭外层设置不会撤销已提交的修改。移除只清理本机记录及对应钥匙串项，不会删除远端文件或撤销服务端授权。
- `AppContext::storageAccounts()` 首次使用时读取应用配置目录中的 `storageAccounts.json`。元数据包括服务、UUID、名称、默认标记、目录或地址、用户名、区域、Client ID 和已授予的权限范围。列表不会进入游戏账号、实例配置或启动参数。
- WebDAV 密码、OAuth 刷新令牌、Google Client Secret、S3 的两个密钥字段仅绑定到系统 Keychain。密钥用 UUID 和服务身份分隔。编辑时留空可以沿用同一身份下的凭据，更换地址或用户后要重新填写。编辑应用注册后需重新授权。普通检测结束即释放访问令牌。同步预览可在内存中缓存本次访问令牌，供五分钟内确认的计划使用。该令牌不写入同步绑定、计划或磁盘。
- 读取失败时禁用写入，可通过“重新加载”重试。Keychain 与文件没有跨介质事务，保存出错时会尝试重新读取实际状态。提交后清理失败可能留下旧密钥，错误会返回界面。没有明文回退。

## 能力如何参与决策

`StorageManager` 在所属 Qt 线程串行执行操作。检查 `state()`，连接 `finished(QUuid, QString)` 后再调用 `save`、`check` 或 `remove`。返回 false 表示当前状态不接受该操作。操作可能同步完成，完成信号的错误字符串为空才代表成功。授权或检测可以取消，凭据提交期间请等待完成。

每份检测结果带有账号 UUID 和检测编号，有效期五分钟。修改、移除、重新加载和重新检测会清除相应缓存。检测失败时不会复用旧结论。使用前从管理器重新取结果。以下示例只计算下载计划。

```cpp
using namespace zml::storage;
auto &storage = context.storageAccounts();
if (auto report = storage.capabilities(id)) {
    const auto plan = report->negotiate({
        .required = {Capability::List, Capability::Download},
        .preferred = {Capability::RangeDownload, Capability::RemoteChecksum}
    });
    // plan.ready() 为 false 时查看 missing，不能继续该操作。
    // plan.allows(Capability::RangeDownload) 为 false 时，若计划可用则下载整文件。
}
```

“已确认”表示操作收到可验证的结果。“服务声明”来自服务接口、授权范围或本地权限，可作为尝试依据。“未知”包括服务未返回属性、缺少可验证证据等情况。“不支持”表示已知不可用。缺少必要能力会阻止计划，缺少可选能力会列入 `fallback`。服务明确不支持某项操作时可调用 `markUnsupported(*report, feature)`，旧检测编号无法改写当前结果。临时网络错误、限流或单个文件拒绝访问不能代表全局能力变化。

常规账号检测不会通过写入、删除文件来试验权限。S3 的实例同步单独提供「验证 S3 读写」操作，经确认后会在当前同步前缀下创建并保留一个 16 字节的随机测试对象。仅下载只读已有清单。条件写入、原子重命名和区分大小写必须有明确验证才能依赖。当前探测无法证明并发写入安全，目录 ETag、MOVE、列桶成功都不足以做出保证。WebDAV 的 Allow 还会受当前账号的目录新增和删除权限限制。参考 [WebDAV](https://www.rfc-editor.org/rfc/rfc4918)、[WebDAV ACL](https://www.rfc-editor.org/rfc/rfc3744)、[WebDAV 配额](https://www.rfc-editor.org/rfc/rfc4331) 和 [S3 ListObjectsV2](https://docs.aws.amazon.com/AmazonS3/latest/API/API_ListObjectsV2.html)。

## 测试

```sh
cmake -S tests/cloud -B build/cloud-tests
cmake --build build/cloud-tests -j2
ctest --test-dir build/cloud-tests --output-on-failure
```

测试使用临时目录、模拟网盘响应和本机 OAuth 回调，不打开真实登录页。Linux 安装 Python 3、OpenSSL 命令行、dbus-run-session 和 gnome-keyring-daemon 后，可以给配置命令追加 `-DZML_TEST_KEYCHAIN=ON`，在独立 D-Bus 会话和临时 HOME 中验证钥匙串读写、旧密钥清理、后端不可用和回环 HTTPS WebDAV、S3 同步。详见[同步验证范围](InstanceSync.md#验证范围)。
