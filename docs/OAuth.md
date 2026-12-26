# 微软 OAuth

`MicrosoftAuth` 使用 Qt NetworkAuth 授权码流程，打开系统浏览器并通过仅监听
IPv4 回环地址的 HTTP 服务接收回调。使用 S256 PKCE 和每次重新生成的 state。
CMake 要求 Qt 6.9 及以上以及 NetworkAuth 组件。

保留现有拼写：调用 `aquire()`，成功时收到
`aquired(QString refreshToken, QString accessToken)`，失败时收到
`failed(QString message)`。应先连接信号，再调用方法；认证期间重复调用会被忽略。
在对象所属 Qt 线程使用，并保持对象存活到认证完成。浏览器直接关闭不会发送
拒绝授权回调，等待浏览器授权超过三分钟后会报告超时，可重新发起登录。

`MicrosoftAuth` 仅交换微软令牌。首页通过 `MinecraftAuthSession` 继续请求 Xbox Live、XSTS、游戏访问令牌、Java 版权益与玩家资料。仅接受权益列表中包含 `product_minecraft` 或 `game_minecraft` 的响应。刷新时检查玩家 UUID 与所选账号一致。只有全部成功才生成可启动的内存快照。账号读写须等待异步完成，详情见[隐私说明](Privacy.md)。

## 应用标识和公开令牌

随启动器发布的 App ID、Client ID 和公开 App Token 统一放在
[`AppCredentials.hpp`](../include/AppContext/AppCredentials.hpp)，按服务分组。
微软登录使用 `AppCredentials::Microsoft::clientId`。接入其他服务时，在
`AppCredentials` 内增加对应的命名空间，按需定义 `appId`、`appToken` 等
`inline const QString` 常量。修改后重新编译即可生效。

应用注册须支持个人微软账号，并将 `http://localhost/` 配置为桌面客户端回调。
使用动态端口，微软对 localhost 回调匹配忽略端口。

参考：[微软授权码流程](https://learn.microsoft.com/en-us/entra/identity-platform/v2-oauth2-auth-code-flow)、
[微软回调地址限制](https://learn.microsoft.com/en-us/entra/identity-platform/reply-url)、
[Qt 回环回调处理器](https://doc.qt.io/qt-6/qoauthhttpserverreplyhandler.html)。

## 本地模拟测试

独立测试工程，不连接微软、不打开真实浏览器、不使用真实凭据。需要 Qt Test，
并允许监听回环端口。

```sh
cmake -S tests/oauth -B build/oauth-tests
cmake --build build/oauth-tests -j2
ctest --test-dir build/oauth-tests --output-on-failure
```

测试覆盖授权与令牌交换使用的 Client ID、PKCE 参数、回调地址一致性、
重复登录保护、刷新令牌缺失时不沿用旧账号令牌、失败后重试及用户拒绝授权。

## 手动验证微软登录

2026-12-13 在 Linux 上使用项目现有 Client ID 完成过真实登录和微软令牌交换。该次验证早于此次改名，没有覆盖 Xbox 或游戏服务。提交前需再次核对授权页名称。

2026-12-25 在 Linux 上从[已保存的账号](OfflineLaunch.md#真实账号验证)完成微软刷新、Xbox Live、XSTS、Minecraft 登录、权益和玩家资料验证。本次复用了已有授权，未重新验证浏览器授权页。单个账号成功调用服务无法确认应用的整体审批状态。

在“设置 → 游戏账号”登录微软账号以验证完整流程。如需单独检查 OAuth，可在有系统浏览器的桌面环境中构建并运行
`oauth_login`，默认构建和 CTest 都不会触发真实登录。

```sh
cmake -S tests/oauth -B build/oauth-tests
cmake --build build/oauth-tests --target oauth_login -j2
./build/oauth-tests/oauth_login
```

在浏览器中确认应用名称，完成微软账号登录和授权。回调页只表示浏览器已返回，
以终端结果为准。收到微软访问令牌和刷新令牌后程序返回 0，登录失败返回 1，
等待超过 3 分钟返回 2。程序不打印或保存令牌，不写入启动器账号列表。
这项测试不调用 Xbox Live、XSTS 或 Minecraft 服务，无法验证 Minecraft API 审批状态。
