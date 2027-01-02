# 自动构建与发行

## 获取构建产物

[ZML CI](../.github/workflows/ci.yml) 在拉取请求、分支推送和 Actions 页的手动运行时构建开发版 `0.0.0`。在本次运行的 Artifacts 区下载 `zml-v0.0.0-<提交 SHA>`，先解开 Actions 的外层归档。开发版仅供测试，来自外部 PR 的程序和日志应按不受信内容处理。

需要排查失败时，查看 `logs-linux` 和 `logs-tests-1` 至 `logs-tests-4` 中各工程的构建日志与 CTest JUnit XML、`logs-windows` 中各 SDK 阶段的日志，两个 `logs-*-smoke`，以及 `logs-arch`、`logs-fedora44`、`logs-el10` 中的制包和安装日志。中间制品和日志保留 7 天，全部目标通过后汇总的制品保留 14 天，均受仓库保留策略限制。普通 CI 不能创建 GitHub Release。

## 安装

以下文件名用 `1.0.0` 举例。以实际下载的版本为准。Linux 发行包使用各自发行版的系统库。请按系统与版本选择 x86_64 包，Linux ZIP 仅面向 Ubuntu 26.04 LTS。

| 文件 | 用途 |
| --- | --- |
| `zml_1.0.0_amd64.deb` | 在下载目录执行 `sudo apt install ./zml_1.0.0_amd64.deb`，通过桌面菜单或 `zml` 启动。升级时用 apt 安装新版 deb。 |
| `zml-1.0.0-1-x86_64.pkg.tar.zst` | Arch Linux 更新系统后执行 `sudo pacman -U ./zml-1.0.0-1-x86_64.pkg.tar.zst`。 |
| `zml-1.0.0-1.fc44.x86_64.rpm` | Fedora 44 执行 `sudo dnf install ./zml-1.0.0-1.fc44.x86_64.rpm`。 |
| `zml-1.0.0-1.el10.x86_64.rpm` | Rocky Linux 10 启用 CRB 和 EPEL 10 后执行 `sudo dnf install ./zml-1.0.0-1.el10.x86_64.rpm`。 |
| `zml-linux-x64.zip` | 解压到自己拥有且其他用户不可写的目录，按 `INSTALL.txt` 安装动态库，执行 `./zml-linux-x64/zml`。 |
| `zml-windows-x64.zip` | 解压整个目录后运行 `zml-windows-x64\zml.exe`。Qt、QtKeychain、LibArchive 和 MinGW 运行库静态链接。 |
| `LICENSE` | GPLv3 文本。两个二进制 ZIP 包含第三方许可及 `SOURCE.txt`，不内嵌源码、静态依赖源码包或 JNI 头。 |
| `manifest.json`、`SHA256SUMS` | 版本、提交 SHA、平台及各载荷的大小和 SHA-256。校验清单还覆盖 manifest 本身。 |

Linux 便携版启动图形界面时，若找不到已有的 `zml.desktop`，会在 `$XDG_DATA_HOME/applications`（默认 `~/.local/share/applications`）自动创建同名桌面入口，供桌面 Portal 注册。入口不显示在应用菜单中，`Exec` 记录当前程序的绝对路径。移动程序后再次运行即可更新路径。卸载单文件版时可删除带有 `X-ZML-Portable=true` 标记的入口。

Rocky Linux 10 上可先执行 `sudo dnf install dnf-plugins-core epel-release` 和 `sudo dnf config-manager --set-enabled crb`。[QtKeychain 开发包](https://packages.fedoraproject.org/pkgs/qtkeychain/qtkeychain-qt6-devel/)来自 EPEL。EL10 包的 CI 目标为 Rocky Linux 10，RHEL、AlmaLinux 和 CentOS Stream 尚未单独验证。Fedora 和 EL 的 RPM 分开构建，不能混用。

Ubuntu 需要启用 Universe。安装包声明了 Qt 图形插件、OpenSSL、CA 证书和 libsecret 等运行依赖。在线账号还需要桌面会话中可用的系统密钥环，下载需要 aria2，游戏需要对应版本的 Java。启动器不附带游戏客户端、实例、玩家资料或游戏 JVM。系统安装后请用普通用户运行 `zml`，升级时用原包管理器安装对应的新包。

源码归档继续作为独立 CI 构建输入和校验制品，但不进入汇总发行包。GitHub 自动生成的 Source code (zip/tar.gz) 链接仍保留；发行说明和 ZIP 内 SOURCE.txt 给出精确 Git 提交和依赖源码清单。维护者需确保 GPLv3 §6(d) 要求的对应源码持续可免费取得（包括静态链接依赖）。若上游链接失效，应提供等价的源码下载位置，不能只保留短期 Actions 制品。

下载全部附件到同一目录后，Linux 可执行 `sha256sum --check SHA256SUMS`。Windows 可用 `Get-FileHash .\zml-windows-x64.zip -Algorithm SHA256` 对照清单。摘要用于核对字节，发布者身份仍依赖 GitHub 和仓库权限。

[自更新器](PlayerServices.md#发行包约定)按固定 ZIP 名称、标签下载地址和 GitHub 的 `digest` 查找更新。ZIP 版本保存在标签、程序和包内的 `zml-version.txt` 中，不能给 ZIP 文件名追加版本。自更新只替换当前可执行文件。Linux 从 0.3.1 升级到 1.0.0 时请安装完整包。实验性沙盒需要与启动器匹配的 `SandboxAgent.jar`，单独替换程序无法补齐或更新它。

Linux 构建会校验 Maven 下载、按 Cargo.lock 编译沙盒并在 Ubuntu 运行 Rust 单元测试。Linux 安装包与 ZIP 均保留程序旁的 `SandboxAgent.jar` 和第三方许可证。沙盒运行需 Bubblewrap 和 xdg-dbus-proxy。真实桌面上的隔离检查见[沙盒测试](Sandbox.md#构建和核对)。Windows 构建不启用沙盒。

## 如何允许正式发行

[ZML release](../.github/workflows/release.yml) 默认关闭。当前微软登录 AppID 尚待确认。以下是维护者准备开放发行时的配置步骤。

1. 先在默认分支完成一次 ZML CI，检查各目标的运行日志、源码和许可文件。确认应用注册、AppID、登录行为与发行内容均符合预期。AppID 的人工确认由维护者负责，CI 不使用真实账号。
2. 在原仓库为 `v*` 标签设置[生效的规则集](https://docs.github.com/en/repositories/configuring-branches-and-merges-in-your-repository/managing-rulesets/available-rules-for-rulesets)，限制创建、更新和删除。仅允许仓库所有者创建发行标签。保护默认分支及工作流文件，并在 [release 环境](https://docs.github.com/en/actions/how-tos/deploy/configure-and-manage-deployments/manage-environments)中限制可用标签，条件允许时启用人工审批。
3. 确认后再设置仓库级 Actions 变量 `ZML_RELEASE_ENABLED=true`。不要在普通 CI 中配置发布令牌。若要暂停后续发行，删除此变量或改为 `false`。
4. 由 `huy264128-netizen` 在原仓库创建并推送一个新的受保护标签。例如，从 `v0.3.1` 升级到 `v1.0.0`，后续修订可以使用 `v1.0.1`。三段十进制数各最多 9 位，无多余前导零。`v0.0.0` 保留给开发构建。版本按数字比较，必须高于已公开的所有正式数字版本。

标签可直接指向提交，也可使用一层附注标签。提交必须已在默认分支历史中。工作流同时检查触发人和重跑人。移动、删除标签、普通提交、手动运行 CI、未受保护标签和 fork 都没有正式发布入口。GitHub 的非预发布通道用于兼容现有更新器。

只读任务先检查标签和版本，再对该提交重新运行完整 CI。所有目标的构建和运行检查都成功后，只有通过门禁的 `publish` 任务获得 `contents: write`。它按本次运行返回的制品 ID 下载汇总包，重新核对提交、版本、文件集合及摘要，调用 [gh release create](https://cli.github.com/manual/gh_release_create) 的 `--verify-tag --draft`，再核对标签和 [GitHub 返回的附件状态、大小及摘要](https://docs.github.com/en/rest/releases/assets)。核对通过才公开并设为 latest。草稿上传或校验失败时请检查已有草稿，流程不会覆盖或删除同名发行。若公开后的 URL 核对失败，需维护者检查已公开的 Release。

## Google Drive 桌面应用（可选）

在 GitHub 仓库的 Settings → Secrets and variables → Actions → Repository secrets 中创建 `GOOGLE_DESKTOP_JSON`，值为 Google 下载的完整桌面客户端 JSON（含 `installed`），无需 Base64。也可以在仓库目录运行 `gh secret set GOOGLE_DESKTOP_JSON < /path/to/client.json`。构建早于发布环境审批，因此只在 `release` 环境设置该值不会生效。

正式发布通过受保护标签校验后，Windows、Ubuntu、Arch 和 RPM 打包步骤将临时文件路径传给 CMake。PR、分支推送、手动 CI 和未配置 Secret 的构建保留自定义应用入口。提供无效凭据会导致配置失败。源码归档不含凭据，构建目录和发布程序中的应用凭据可以被提取，请勿上传整个构建目录。

本地使用 `cmake -S . -B build -DZML_GOOGLE_OAUTH_JSON=/path/to/client.json`，再执行 `cmake --build build`。CMake 缓存文件路径，使用 `-DZML_GOOGLE_OAUTH_JSON=` 可在重新构建时停用。测试使用模拟凭据。

## 构建与验证范围

- 构建运行在 [GitHub 托管的 Ubuntu 24.04 x64](https://docs.github.com/en/actions/reference/runners/github-hosted-runners) 上，Ubuntu 和 Windows 编译作业锁定 Ubuntu 26.04 amd64 镜像摘要。通过签名的 Ubuntu 软件源安装 [依赖](../scripts/ci/dependencies.sh)，接收同一发行版的安全更新。使用 C++23、CMake、Ninja 和 OpenJDK 17。镜像、包或 runner 更新时重新核查日志。
- Ubuntu 使用 GCC 15 和 [Ubuntu Qt 6.10.2](https://packages.ubuntu.com/resolute/amd64/qt6-base-dev)。打包任务运行 `player-services` 并保留验包工具，另外四个并行任务分组运行其余 `tests/*/CMakeLists.txt` 工程。全部测试组通过后才能汇总制品。测试时开启临时 Secret Service 和本地 aria2 回环测试。GraalVM Native Image 的完整回归在未提供 `ZML_GRAALVM_HOME` 时跳过。更新器用实际 ZIP 验包，新的 Ubuntu 容器再通过 apt 安装 .deb，在 Xvfb 中分别打开两份程序的主窗口。
- Arch、Fedora 44 和 Rocky Linux 10 使用各自固定摘要的 Docker 镜像和发行版软件源。普通用户使用 [PKGBUILD](../packaging/arch/PKGBUILD) 或 [RPM spec](../packaging/rpm/zml.spec) 从同一份源码编译。第二个干净容器用 pacman 或 dnf 安装包，检查版本、桌面入口、许可与隐私文件，再以普通用户用 Qt offscreen 插件运行 5 秒。这项检查不验证桌面显示或真实登录。三个包都必须通过才能汇总和发布。
- [Windows 交叉编译](WindowsBuild.md)采用 MinGW-w64 GCC 13 POSIX。按 [Qt 交叉编译要求](https://doc.qt.io/qt-6/cross-compiling-qt.html)，宿主工具和静态目标 Qt 均为 6.12.0。[依赖清单](../cmake/windows-dependencies.json)固定上游归档和 SHA-256。独立的 `windows-2025` x64 托管机解压实际 ZIP、核对原程序哈希、执行更新器验包和临时副本替换，再打开并关闭主窗口。此检查不覆盖真实登录、游戏、GPU 或 Windows 10 实机。
- 所有目标仅编译由 [source.py](../scripts/ci/source.py) 筛选出的同一份 Git 源码归档。新文件类型需要先复核再扩展白名单。不要在源码、测试或说明文件内嵌真实凭据。发布列表排除日志、探针、缓存、宿主 SDK、未跟踪文件和本机配置。
- 根据 [GitHub Actions 安全建议](https://docs.github.com/en/actions/reference/security/secure-use)，Action 均按完整提交 SHA 固定，PR 使用 `pull_request` 和只读权限。仅默认分支推送保存编译及下载缓存。发行标签不读取或写入这些缓存。普通构建仍会核对下载文件 SHA-256。

## 本地检查

在有 Git、Python 3.12+、ShellCheck 和 actionlint 的仓库根目录运行以下只读检查。发布回归使用模拟 API，既不创建标签也不访问真实 Release。

```sh
actionlint
shellcheck scripts/ci/*.sh
python3 -B -m unittest discover -v -s scripts/ci
```

在装好对应依赖的 Ubuntu 26.04 x64 环境中，可用普通用户复现构建。源码打包读取 Git 已跟踪路径，先确认新增文件都已纳入待构建快照。以下示例用于 Linux，在新的空目录中把最后一行目标换为 `windows` 即可交叉构建。`dependencies.sh` 会安装包并创建临时测试用户，仅供一次性容器使用。

```sh
out=$(mktemp -d)
python3 scripts/ci/source.py "$out/zml-source.tar.gz"
cd "$out"
tar -xzf zml-source.tar.gz --strip-components=1
bash scripts/ci/build.sh linux 0.0.0
```

在 Arch、Fedora 44 或 Rocky Linux 10 的对应环境中，按 [容器脚本](../scripts/ci/native-container.sh) 的构建分支准备依赖。该脚本会更新系统和创建用户，仅在一次性容器中运行。以下示例从仓库根目录生成本地开发快照，使用普通用户执行。根据本机系统选择 `arch`、`fedora44` 或 `el10`，输出位于快照内的 `build/dist/`。

```sh
out=$(mktemp -d)
python3 -B scripts/ci/source.py --worktree "$out/zml-source.tar.gz"
cd "$out"
tar -xzf zml-source.tar.gz --strip-components=1
python3 -B scripts/ci/source.py --verify zml-source.tar.gz
bash scripts/ci/native.sh arch 0.0.0
```

`--worktree` 包含白名单内未跟踪且未被忽略的文件，跳过已删除路径和补丁残留，不改动 Git 索引。分享前请检查本地快照。CI 禁止此选项，只接受与提交一致的跟踪文件。Arch 脚本在独立目录内为 PKGBUILD 填入版本与源码 SHA-256。RPM 脚本只收集主包，排除调试包。系统包与两个 ZIP 一起纳入 `manifest.json` 和 `SHA256SUMS`。

首轮云端运行仍需核验托管镜像、网络、缓存、制品传递、Windows 原生桌面与日志。首次真实发行时再核验仓库规则、环境审批、令牌权限和 GitHub 附件响应。
