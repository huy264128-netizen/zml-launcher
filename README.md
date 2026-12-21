# ZML Launcher

**Unofficial launcher for Minecraft: Java Edition. Mojang and Microsoft do not approve, endorse, or associate with this project.**

ZML Launcher 是一个独立开发的开源桌面启动器，使用 C++23 和 Qt 6，提供 Java 版游戏版本安装、实例管理和启动调试。项目目前处于开发阶段，由 [huy264128-netizen](https://github.com/huy264128-netizen) 维护。

## Sign-in and game ownership

ZML Launcher manages local instances and downloads game files to the player's device. It does not bundle the game. Sign-in opens Microsoft's website in the system browser. The [authentication code](src/Account/OAuth.cpp) uses OAuth with PKCE, exchanges Xbox Live and XSTS credentials for a game token, checks Java Edition entitlements and retrieves the player's profile.

The [launch controller](src/GameRunner/OfflineLaunchController.cpp) checks the verified session before starting either Java backend. Local usernames cannot unlock gameplay. Refresh tokens are stored in the system keychain. [Local integration tests](tests/offline/OfflineTest.cpp) use mock services and a Java test fixture. Live Minecraft Services access remains unverified.

## 当前功能

- 管理多个游戏目录，按实例隔离存档、模组和设置。
- 下载和修复原版游戏文件，并安装 Forge 或 NeoForge。其他加载器目前仅支持部分版本查询。
- 扫描本地 Java，使用独立 Java 进程或内嵌 JVM 启动，查看游戏日志和下载进度。
- 在“启动设置”中通过系统浏览器登录微软账号。启动游戏需要有效的登录会话、Java 版游戏权益及玩家档案，不提供离线启动。微软 OAuth 曾在 Linux 上实测，后续游戏服务流程仅完成本地模拟测试，尚未确认 AppID 获批。

## 构建

需要 CMake 3.20+、支持 C++23 的编译器、Qt 6.9+（含 Concurrent、NetworkAuth 和 Widgets）、Qt6Keychain、LibArchive 和 JDK 17+（含 JNI 头文件和 javac）。运行游戏时使用该游戏版本要求的 Java。

```sh
cmake -S . -B build
cmake --build build -j2
./build/zml
```

Windows x64 交叉编译和便携 ZIP 打包见 [Windows 构建说明](docs/WindowsBuild.md)。Windows 实机启动和登录仍待验证。

## 文档

- [实例管理](docs/InstanceManagement.md)和[版本安装](docs/GameInstaller.md)
- [登录与启动](docs/OfflineLaunch.md)、[账号数据与隐私](docs/Privacy.md)、[微软 OAuth 与手动测试](docs/OAuth.md)
- [Mojang AppID 审核准备](docs/MojangReview.md)
- [项目问题跟踪](https://github.com/huy264128-netizen/zml-launcher/issues)

## 游戏文件与许可证

原版安装以 Mojang 的版本清单为入口，在用户设备上下载所需文件。发布包仅分发启动器及其依赖和对应源码，游戏客户端、资源和已安装实例应留在用户本地。使用游戏须遵守 [Minecraft EULA](https://www.minecraft.net/en-us/eula) 和 [Minecraft Usage Guidelines](https://www.minecraft.net/en-us/usage-guidelines)。

ZML Launcher 采用 GPL-3.0-only。第三方依赖沿用各自许可证，详见 [LICENSE](LICENSE) 和 Windows 发布包中的第三方声明。
