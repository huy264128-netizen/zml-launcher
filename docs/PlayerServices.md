# 账号皮肤、服务器状态与启动器更新

## 皮肤管理

顶栏账户中心的头像跟随当前实例选择的启动账号。登录或刷新登录成功后，启动器从官方材质服务读取皮肤，将脸部与外层叠加，按玩家 UUID 在配置目录的 `avatars/` 下缓存 8×8 PNG。读取或更换皮肤也会更新头像。没有缓存且无法获取皮肤时显示默认头像，恢复默认皮肤或移除账号时清除对应缓存。

1. 打开“账户中心”，选择已通过微软登录和 Java 版权益验证的账号。如需重新验证，请点击“刷新登录”并等待验证和钥匙串写入完成。
2. 点击“读取当前皮肤”查看正反面和手臂模型。已有材质时可以先点击“另存为 PNG…”备份 PNG。没有可用材质时会提示。
3. 点击“选择 PNG…”在本机预览。支持 64×64 和旧版 64×32，文件上限 256 KiB。请按图片选择经典或纤细模型，旧版仅支持经典。预览按皮肤像素拼接正反面，游戏内光照和外层衣物的立体效果会不同。[Minecraft 皮肤说明](https://www.minecraft.net/en-us/article/what-is-minecraft-skin)
4. 点击“上传并使用…”或“恢复默认皮肤…”，核对账号并确认。变更影响使用这个账号的所有 Java 版实例。网络中断、超时或离开页面不能撤销已发出的请求，请重新读取确认。游戏内显示可能稍有延迟。

每次操作重新调用所选微软资料的 `launchAccount()`，有效期或账号检查失败则停止。游戏令牌仅用于 `api.minecraftservices.com` 的资料和皮肤请求。当前皮肤通过 `GET /minecraft/profile` 查询，响应中的玩家 UUID 必须匹配。只从 `https://textures.minecraft.net/texture/<材质 ID>` 读取图片，不附带账号令牌。上传通过 `POST /minecraft/profile/skins`，表单传递 `variant` 和重新编码的 PNG。恢复默认皮肤使用 `DELETE /minecraft/profile/skins/active`。接口格式参考 [Minecraft Wiki 的 Mojang API 记录](https://minecraft.wiki/w/Mojang_API)。

**验证范围**　2026-12-25 在 Linux 上用[已保存的微软账号](OfflineLaunch.md#真实账号验证)验证了玩家资料查询、官方材质读取、PNG 解码和皮肤模型预览。上传和恢复默认皮肤仅通过本地模拟服务验证。出现 403 时可在 Minecraft 官网管理账号皮肤。

## 服务器状态

打开首页的“服务器”，选中收藏或直接输入地址，点击“查询状态”。无需选择实例或登录。打开列表、编辑地址和保存收藏都不会发起查询。修改地址、点击“取消查询”或关闭窗口会停止正在进行的查询。

查询使用 Java 版 [Server List Ping](https://minecraft.wiki/w/Java_Edition_protocol/Server_List_Ping)。支持域名、IPv4 和方括号 IPv6。未指定端口的多段域名先查询 `_minecraft._tcp` 的 SRV 记录。没有记录时使用端口 25565。显式端口优先。超时为 6 秒，包含域名解析。

状态栏显示服务端声明的版本、在线人数与上限、MOTD 和收到状态响应的耗时。耗时从发送请求算起，不含域名解析和建立连接。MOTD 去除样式与控制字符，较长时可悬停查看。服务器可以隐藏人数、禁止状态查询或拒绝通用协议号，查询失败不能证明服务器已关闭。此功能不登录游戏、不展示玩家样本或加载服务器图标。加入规则见[服务器收藏](LauncherSettings.md#服务器收藏)。

## 更新启动器

在“设置 → 启动器更新”点击“检查更新”。勾选“启动时检查稳定版”并点击“保存启动偏好”后，每次启动时会检查一次。有新版时，顶栏显示“设置 · 有更新”。该选项默认关闭，检查不会下载或执行程序。

1. 检查源固定为 [huy264128-netizen/zml-launcher 的 GitHub Releases](https://github.com/huy264128-netizen/zml-launcher/releases)。只接受稳定版和本机平台匹配的发行包。缺少发行版、平台包或可信校验信息时会说明原因。
2. 核对版本、来源、安装位置和文件大小，点击“下载并校验”。可在顶栏“下载中心”查看进度。放弃更新会请求取消下载，取消后不会继续安装。
3. 校验通过后点击“安装更新…”，确认才会备份并替换当前启动器可执行文件。默认回答为否。更新不会自动运行新文件。请退出并重新打开启动器。系统包管理器安装的启动器建议沿用原安装方式。
4. 如需恢复，关闭所有启动器进程，将新文件移至别处，再把安装时提示的同目录 `*.previous-<随机标识>` 备份改回原文件名。Windows 若遇到文件占用，会提示无法更新。替换使用两次同目录移动，第二步失败会尝试恢复，并在恢复失败时提示备份路径。

[GitHub 最新发行版接口](https://docs.github.com/en/rest/releases/releases#get-the-latest-release)通过 HTTPS 获取。ZML 按固定仓库、标签、文件名和平台重建下载地址，核对发行信息中的地址，并用 [GitHub 提供的 SHA-256](https://github.blog/changelog/2025-06-03-releases-now-expose-digests-for-release-assets/) 校验收到的字节。信任边界包括 GitHub、项目发布账号和本机 TLS 信任库。摘要来自同一发行服务，不提供独立的发布者签名保证。

### 发行包约定

[GitHub Actions 发行流程](CI.md)只接受带 `v` 的发行标签，例如 `v0.3.1`。标签和包内标记携带版本，两个 x64 ZIP 的文件名必须保持下表中的固定格式。

构建时将标签中的数字版本传给 CMake，例如 `-DZML_RELEASE_VERSION=0.3.1`。未指定时为开发版 `0.0.0`。开发版可手动切换到稳定版，可能失去本机尚未发布的功能。Windows 构建脚本支持 `--release-version 0.3.1`，打包时会加入构建目录生成的 `zml-version.txt`。

| 构建平台 | ZIP 文件名 | 程序相对路径 |
| --- | --- | --- |
| Linux x64 | `zml-linux-x64.zip` | `zml-linux-x64/zml` |
| Linux ARM64 | `zml-linux-arm64.zip` | `zml-linux-arm64/zml` |
| Windows x64 | `zml-windows-x64.zip` | `zml-windows-x64/zml.exe` |

归档内的程序旁须有 `zml-version.txt`，内容与标签中的数字版本一致。更新包上限 256 MiB，程序上限 128 MiB。校验与解包共用一份内存快照，只取指定的程序和版本文件，检查平台文件头，拒绝符号链接、路径越界和重复程序。安装前重新核对旧程序散列并加锁。更新只替换可执行文件，系统运行库、源码、许可证和其他附带文件如有变化，请查阅并下载完整发行包。以上为格式约定，不代表各平台已经提供发行包。

## 本地验证

需要项目构建依赖和 Qt Test。以下测试使用回环服务、测试后端、临时目录和临时程序，不要求登录真实账号，也不会更新正在使用的启动器。

```sh
cmake -S tests/player-services -B build/player-services-tests
cmake --build build/player-services-tests -j2
ctest --test-dir build/player-services-tests --output-on-failure

cmake -S tests/offline -B build/player-services-offline
cmake --build build/player-services-offline -j2
ctest --test-dir build/player-services-offline --output-on-failure -R 'offline_(playerServices|serverBookmarks|quickPlay|launcherSettings|windowControls)$'
```

前一组覆盖皮肤预览、授权失败、表单上传与恢复，服务器分段响应、SRV、IPv6、异常帧与超时，以及更新包来源、摘要、版本、变更冲突、用户确认和备份。后一组从首页实际按钮进入，检查账号失效、设置保存和重启后按偏好检查更新。

其中 `running_update` 复制自身到临时目录，在副本运行时替换它，比较备份内容并启动测试用的小程序。交叉编译时可给专项测试工程设置 `-DZML_RUNNING_UPDATE_ONLY=ON`，无需目标平台的 Qt Test。还可以执行 `running_update --verify-package <构建目录>` 检查当前平台 ZIP 是否能被更新器解包，比较其中的程序和同目录构建产物。这个选项不会安装或执行包中程序，按本地文件计算的摘要只能检查打包兼容性。
