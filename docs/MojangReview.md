# Mojang AppID 审核准备

**Unofficial launcher for Minecraft: Java Edition. Mojang and Microsoft do not approve, endorse, or associate with this project.**

依据 [AppID Review](https://aka.ms/mce-reviewappid) 和 [Minecraft Usage Guidelines](https://www.minecraft.net/en-us/usage-guidelines) 整理。审核表对新应用名称列出了禁用词，包括 Mojang、Minecraft、Microsoft、Live、Xbox、Discord 和 Hypixel。项目用 ZML Launcher 作为主名称，游戏名称只用于说明兼容性。

## 提交前核对

- 在 [Microsoft Entra 管理中心](https://entra.microsoft.com/) 的“应用注册”中按下方 Client ID 找到原应用。在“品牌和属性”中核对显示名称、主页和隐私说明。仓库改名不会同步到应用注册。保留原 Client ID 和桌面回调 `http://localhost/`。
- 在授权页核对实际名称。在公开仓库确认审核版本的代码和文档可访问，提供能联系维护者的有效邮箱。检查发布包和历史下载链接，避免分发可绕过验证的旧构建，禁止打包游戏、资源、玩家数据或已安装实例。
- 新登录和刷新均通过 [MinecraftAuthSession](../src/Account/OAuth.cpp) 验证游戏权益与玩家资料。启动控制器和版本准备只接受未过期且与认证结果一致的快照。两个 JVM 后端共用此流程。旧离线资料不提供启动能力。
- [本地模拟测试](OfflineLaunch.md#验证) 覆盖无权益、玩家 UUID 不符、伪造快照、无账号及正常启动。模拟结果不能证明 API 已获批。[Linux 实测](OfflineLaunch.md#真实账号验证)覆盖已保存账号的刷新、权益验证和两种 JVM 启动方式。提交前还需核对首次登录、移除账号和无权益拒绝行为，复查[隐私说明](Privacy.md)。
- 由提交人阅读 [EULA](https://www.minecraft.net/en-us/eula) 和使用指南，按实际情况确认。不要重复提交同一申请。

## 申请表字段

| 表单字段 | 内容 |
| --- | --- |
| Request type | `New AppID for Approval` |
| Application Name | `ZML Launcher`，先核对 Entra 显示名称 |
| Application ID | `77127448-5598-40e7-affd-7e5c9272df2d` |
| Tenant ID | 对应 Entra 应用「概述」中的 **Directory (tenant) ID** |
| Associated website or domain | `https://github.com/huy264128-netizen/zml-launcher` |
| Contact Information | 可与 Azure Portal 联系信息核对的有效邮箱 |
| EULA and Usage Guidelines | 由提交人阅读并确认后填写 |
| Any other information | 如需补充，可链接到与申请版本对应的代码和验证说明 |

`Justification` 可用以下文字描述当前开发进度和申请用途。提交时按实际实现和测试结果更新。

> ZML Launcher is an independent, open-source desktop launcher for Minecraft: Java Edition. It manages separate local instances and installs game files from official sources. We request Minecraft Services access to exchange Xbox credentials for a game token, verify Java Edition entitlements and retrieve the signed-in player's profile. Both launch modes require a valid authenticated session and verified ownership. The launcher has no offline launch option. Microsoft sign-in has been tested on Linux. A saved account was used on Linux to verify token refresh, Xbox and Minecraft service exchanges, ownership checks and player profile retrieval.
