# ZML Launcher 账号数据与隐私

ZML Launcher 是 [huy264128-netizen](https://github.com/huy264128-netizen) 维护的非官方项目，未经 Mojang 或 Microsoft 批准，与两家公司没有关联。

## 登录时

启动器使用系统浏览器登录。密码在微软页面输入。启动器通过本机回环地址接收 OAuth 授权结果，向 Microsoft、Xbox 和 Minecraft Services 请求令牌、Java 版游戏权益和玩家资料。授权范围中的 `offline_access` 用于刷新登录。有关这些服务的数据处理方式，见 [Microsoft 隐私声明](https://privacy.microsoft.com/privacystatement)。

## 设备上的数据

- 应用配置目录中的 `onlineProfiles.json` 保存玩家名、UUID、XUID、显示名和描述。实例配置会记录所选账号 UUID。历史离线资料仍可能保存在 `offlineProfiles.json`，不能用于启动。
- 微软刷新令牌存入系统钥匙串。钥匙串不可用时不会改存明文。访问令牌保留在内存，启动时游戏需要收到游戏令牌。独立进程的命令行可能被本机其他有权限的程序读取。只运行可信版本和模组。
- 点击“启动设置”中的“移除”，启动器会更新本地账号列表并请求删除对应钥匙串条目。请检查操作结果。此操作不会删除游戏存档、实例配置、浏览器登录状态或撤销微软侧授权。

## 其他网络请求与反馈

版本安装、模组检索和文件下载会连接相应的清单、资源或模组服务，例如 Modrinth。这些请求可能包含检索词、版本号和文件标识。游戏及模组还可能自行联网、写入日志。

通过[项目问题跟踪](https://github.com/huy264128-netizen/zml-launcher/issues) 反馈一般问题。该页面公开可见，勿上传令牌、授权回调地址、账号文件或未经检查的日志。
