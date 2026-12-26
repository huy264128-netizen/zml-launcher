# ZML 助手 01–11 最终接线与验收

## 使用这份交接

**本地工作树已接线，请勿重复应用补丁。** [联合增量](INTEGRATION-FINAL.patch) 用于审阅和在同一基线上复核。它依赖 [01–06](INTEGRATION-01.md) 已接入、[07](07.md)、[08](08.md)、[09](09.md)、[10](10.md)、[11](11.md) 独立模块、测试与同一工作树的并行开发成果。直接套用到早期提交、干净的旧检出或已接线的目录都不适用。

本轮在用户电脑原目录操作。接手时实际 HEAD 为 `82a9756bd001ac9b37e05d7ef527e697ec4bf126`，工作树已有未提交内容。保留现有 `Agent.cpp`、`ToolSpec`、`ModelFetcher` 模型目录修正、Modrinth 与 CurseForge 的本地优先解析与缓存、设置关闭提示、引导、间距、按钮样式和无实例整合包搜索。控件间距沿用本机布局，保留当前试用的 Material 按钮样式，未统一增高控件。保留九个 CI 和二进制分发文件，沿用并行更新的 `scripts/ci/source.py`，仅为助手旧译文增量补一条精确的清单排除规则。本轮没有改发布版本、打标签、提交、推送、制作正式包或发布。已公开的 v0.1.1 不代表这些功能已经上线。

在独立副本对 07→08 和 08→07 做了无模糊匹配的交叉合并，结果一致。随后按 09 联合增量、10 的 `10-after-07-09.patch` 和 11 的 `11-after-07-10.patch` 接入，依照实际代码逐段保留并行变动。英文表按上下文、原文和消歧字段去重。根 CMake 已自动收集生产模块，显式源列表只补到相关测试目标。[运行会话工程](../../tests/run-sessions/CMakeLists.txt) 一并补上现有的 `DownloadRange` 和 `MirrorRanker`。重链发现 `ModProbe` 引用的 `inflate` 缺少 zlib，随后显式链接 `ZLIB::ZLIB`。会话工程重新配置、链接和运行通过，含 18 个 QtTest 功能行，无内部跳过。扩展队列最初保留了这次链接失败的退出码，修正后执行 `bash "$B/extra.sh" run-sessions` 单独验证通过。最终报告核对每个工程最近一次执行的状态和 JUnit。

## 用户入口和权限

- 从启动器顶部“助手”进入。实例、模型、会话和草稿沿用原有保留策略。页面提供历史列表、消息卡片、结构化进度、结果和取消。按最新界面决定，用户直接输入问题，保留会话、草稿、模型和实例绑定。场景选择器和四个快捷草稿按钮均已移除，入口测试检查这些控件不存在。首轮请求不强制指定工具。
- 工具卡片可进入下载中心、实例快照及实例启动设置。跳转使用内置枚举和本机重查过的实例身份，不接受模型提供的目标路径。切换其他实例仍须确认。变更处理中限制切换，页面没有为跳转自动发起安装。
- 统一设置中的助手表单单独滚动，保存、添加、仅本次使用和放弃操作固定在底部。可切换多个服务配置，已有未保存提示和钥匙串流程继续生效。窄窗口按宿主宽度缩短英文审批和新对话标题，保留完整可访问名称，重新放宽后恢复全称。
- 保留所有当前实例和本机服务支持的工具。`InstanceTarget` 提供能力，`instanceTools` 组装工具，`ToolSpec::install` 注册。敏感读取、联网和变更默认按类别询问。用户可在本次会话内主动批准并逐类撤销，撤销仅影响后续请求。世界恢复、同步提交、结构化批改、撤销及恢复中断仍逐次确认。未配置同步服务时不会提供对应写入工具。
- 继续按原调用标识消费审批和工具结果。取消后丢弃迟到回复，批量任务结果按 ID 配对和去重。传输操作的 `submitted` 仅说明已提交。只有已生效的版本操作、实例恢复或同步 `apply` 才触发这组工具重新绑定。

## 领域兼容

| 范围 | 接线与限制 |
| --- | --- |
| 07 Java 和版本 | 使用现有目录、安装器、运行时服务和批准回调。版本复用和切换按本地记录与目录身份核对，保留实例锁及共享引用校验。 |
| 08 资源和世界 | 复用实例资源服务，按现有来源、作者许可和导入目录约束预览、安装、启停及备份。不会运行下载到的模组。 |
| 09 下载与存储 | `InstanceCatalog.cpp` 逐实例复制 `ModServices`，先包装 `mods.taskAdded`，再构建版本、模组和资源服务。保留 `TransferScope_p.hpp`。只展示关联到该实例的任务，继续、暂停、重试各按现有权限判断。共享存储只提供预览。 |
| 10 快照与同步 | 同时保留 `storageCoordinator`、`services.maintenance` 和已有自动化、存储后端。配置修订、实例快照和单世界快照分开列出。恢复和同步沿用目标、版本、锁及冲突检查。 |
| 11 结构化配置 | `config_values` 复用受保护读取。`config_batch` 预览显示变更清单，批准前复核位置、类型、原值、摘要及实例身份。撤销和中断恢复可从本机进行。 |

### 从代码定位验收用例

下表列出主干接线文件和对应的 CTest 名称。可在所在工程执行 `ctest --test-dir "$B/<工程>" -R '<名称或正则>' -j1 --output-on-failure`。正式入口依赖临时配置和本地服务，请经由 CTest 启动。用 `git apply --numstat docs/assistant-next-wave/INTEGRATION-FINAL.patch` 可以查看全部改动路径和逐文件统计。

| 核对内容 | 主要文件 | 工程和用例 |
| --- | --- | --- |
| 助手入口、引导和断流重开 | [LauncherPages.cpp](../../src/Gui/LauncherPages.cpp)、[ChatPage.cpp](../../src/Gui/ChatPage.cpp)、[LauncherEntryTest.cpp](../../tests/assistant-entry/LauncherEntryTest.cpp) | `assistant-entry` 的 `^assistant_(entry|guide)_` |
| 工具声明、审批、卡片与跳转 | [InstanceTools.hpp](../../include/Agent/InstanceTools.hpp)、[InstanceTools.cpp](../../src/Agent/InstanceTools.cpp)、[AssistantToolFeed_p.hpp](../../src/Gui/AssistantToolFeed_p.hpp) | `offline` 的 `^offline_assistant(Workflow|Navigation|TaskResults)$`，`agent` 的 `agent_run_test`、`task_chat_test` |
| 设置和多服务配置 | [AssistantSettingsSection.cpp](../../src/Gui/AssistantSettingsSection.cpp)、[SettingsPage.cpp](../../src/Gui/SettingsPage.cpp) | `assistant-provider` 的 `^provider_ui_`、`^settings_assistant_` |
| 依赖修复与 JVM 设置 | [GameInstallation.cpp](../../src/InstallVersion/GameInstallation.cpp)、[VersionAssistantInstall.cpp](../../src/Agent/VersionAssistantInstall.cpp)、[VersionGuards.hpp](../../tests/assistant-versions/VersionGuards.hpp) | `offline` 的 `^offline_assistantVersion`，`assistant-versions` 的 `^assistant_version_entry_` |
| 资源、模组清单与传输 | [InstanceCatalog.cpp](../../src/Agent/InstanceCatalog.cpp)、[ProbeLoopback.cpp](../../tests/assistant-mods/ProbeLoopback.cpp)、[DownloadAssistantTest.cpp](../../tests/assistant-downloads/DownloadAssistantTest.cpp) | `assistant-resources` 的 `^resource_entry_`，`assistant-mods` 的 `assistant_mod_manifest_restart`，`assistant-downloads` 的 `^assistant_download_(entry_|mirrorLoopback|retryLoopback)` |
| 快照与同步、配置恢复 | [InstanceActions.cpp](../../src/Agent/InstanceActions.cpp)、[InstanceInventory.cpp](../../src/Agent/InstanceInventory.cpp)、[InstanceFiles.cpp](../../src/Agent/InstanceFiles.cpp) | `assistant-history` 的 `^assistant_history_(launcher|worldRestore|syncCancel|syncRollback)_`，`assistant-config` 的 `^assistant_config_(entry_|interruptedProcess|journalConflict)` |

### 自定义版本与依赖修复

同一游戏和加载器组合不足以认定版本相同。`GameInstaller::checkInstallation` 会区分异常总数和可修复依赖数。按继承链中**实际客户端 JAR 所在目录**的 `zml/version.json` 核对托管标记。普通依赖修复保留已存在的非托管客户端，缺失客户端仅允许首次发布，托管替换前再次检查标记。原有下载来源、大小与摘要校验继续执行。保留不一致的自定义客户端时，工具回执区分 `dependenciesVerified=true`、`verified=false` 和 `localClientMismatch=true`。没有将此状态视为完整安装验证通过，也没有放宽启动校验。

合成回归包含同规格但不同目录的托管与自定义版本、继承父 JAR、修复期间出现本地 JAR、托管标记变化及选中目标变化。检查仅下载损坏的依赖，原 JAR 字节和文件身份、现有版本描述、实例绑定及托管同规格文件均保持不变。相关客户端只作为测试数据读写。

### 模组清单与镜像

- 保留已有 `ModResolver`、`ModProbe`、按摘要持久化的清单和下载后复核。`tests/assistant-mods/probe_loopback.py` 启动独立子进程，共用临时缓存。固定 URL、相同字节长度，切换强 ETag、SHA-512 和依赖 `dep_a`、`dep_b`。验证跨重启命中、表示变化后重新解析、跨表示分段读取失败、无摘要重新读取，以及校验匹配的本地 JAR 优先。测试替身只把受控地址送入回环 HTTP 服务，不验证公网 TLS 或上游复用错误摘要的行为。
- `assistant_download_mirrorLoopback` 用测试回调模拟异步握手延迟，然后按实际 `MirrorRanker` 和 `DownloadManager::routeFiles` 给出的顺序映射到两个本地 HTTP 服务。系统 `aria2c` 收到快镜像单文件 404 后，同一次下载从较慢且已启用的源站完成，逐字节核对内容。禁用源站后重新排序和请求，确认该源站请求数没有增加，任务进入可重试状态。下载设置测试另验默认开启、手动排序和过期回调。测试未修改用户镜像偏好。

### 可恢复性边界

每个实例最多保留最近一批结构化配置修改，`zml/assistant-config-undo.json` 最长 96 KiB，**明文**保存相对路径、摘要、键、类型及变更前后字面值。每批合计最多 16 项，分布在最多 8 个文件中，单文件最多 64 KiB。逐文件原子替换，普通失败尝试补偿回滚。进程中断、断电、存储损坏或并发外部改写可能留下部分更新。没有整批断电原子性保证。重启后不会自动重放或恢复，必须核对当前内容并明确批准。移动目录、更改文件或丢失记录可能影响撤销能力。

## 本轮实测

### 入口和故障恢复

- 生产主程序使用本机 Qt 6.12.1、CMake 4.5.2、Ninja、JDK 和系统 QtKeychain 构建，开发版本保持 `0.0.0`。未加测试回调的 `app/zml` 采用 Qt minimal 后端、隔离空白 HOME 和 XDG 配置。中英文各启动一次，各导出 6 帧并持续运行 3 秒，随后由检查脚本停止。这一步只检查启动和绘制，未模拟真实桌面操作。
- 交互验收走 `src/Main/main.cpp`、`registerLauncherPages`、实际标签页及随程序加载的样式和翻译。测试目标加入 Qt 启动回调和内存钥匙串。`assistant-entry` 每种语言分别启动三次，验证模型发现与选择、保存、会话和草稿恢复、过滤诊断信息、断流后保留输入，第三次由用户动作手动重试一次。`assistant-config` 另验批准写入后的回复中断、重开不重复写入、第三次启动在本机撤销且没有新增模型请求。
- 正式入口使用 720×480 逻辑像素、150% 缩放，中英文分别核对浅色输入、深色诊断审批和结果、固定设置操作栏。首次引导使用独立的未完成配置，Tab 导航和空格触发完成、收起、重开及选择实例。检查可见区域与焦点外观变化。已存在实例时只进入选择，不创建、安装或启动。窄屏时下方的实例管理区可横向、纵向滚动，长路径和较长的审阅正文也需要滚动查看。更多组合在 `offline`、`assistant-provider`、`settings-page`、`settings-assistant` 和 `settings-downloads` 中核验。
- 真实注册页面和本机模型替身覆盖两个服务配置的切换与重开、历史保留、拒绝、批准、连续审批、分类撤销、错误、取消、迟到回调、批量结果配对和去重。检查声明列表包含各可用领域工具且没有重名。没有同步绑定时不提供 `manage_sync`，另用合成绑定验证同步和冲突处理。`assistantNavigation` 还覆盖下载中心、快照和切换实例的确认与取消。
- 证据位于 `shots/entry-{en,zh}-{light,dark-approval,dark-result}.png`、`shots/guide-*.png`、`shots/profiles-*.png`、`shots/approval-*.png`、`out/smoke-current.log` 及各工程 JUnit。图中路径和日志都是临时合成数据。

### 测试统计

同名工程独立配置，各组按最后一次通过的 CTest 结果计数。嵌套工程、编译开关、重复执行和内存检查构建之间有重合，表内各行不能相加作为唯一用例数。

| 组 | CTest 通过 | 子工程及条目数 |
| --- | ---: | --- |
| 主回归 | 244 / 244 | `assistant-entry` 4、`assistant-provider` 11、`agent` 8、`assistant-transcript` 3、`assistant-sessions` 3、`assistant-mods` 3、`curseforge-updates` 44、`offline` 99、`settings-page` 3、`modupdates` 19、`modlibrary` 2、`mod-dependency-audit` 25、`packmigration` 20 |
| 07–11 | 101 / 101 | `assistant-versions` 2、`assistant-resources` 19、`assistant-downloads` 23、`assistant-history` 24、`assistant-config` 33。资源和下载各嵌入两项模组测试，配置嵌入八项 Agent 测试 |
| 补充组合 | 32 / 32 | `assistant-diagnostics` 9、`diagnostics-default` 1、`transcript-page` 10、`sessions-page` 10、`agent-tasks` 2 |
| 相邻功能 | 26 / 26 | `installer` 2、`download` 3、`storage` 2、`lifecycle` 1、`resources` 1、`cloud` 3、`packexport` 2、`java-runtime` 1、`version` 1、`settings-assistant` 7、`settings-downloads` 3 |
| 扩展工程 | 45 / 45 | `run-sessions` 1、`settings-java` 3、`settings-storage` 3、`settings-updates` 3、`settings-accounts` 3、`settings-cloud` 3、`instance-operations` 1、`automation` 2、`io` 1、`jni` 17、`jvm` 1、`oauth` 1、`player-services` 4、`runner` 1、`scanner` 1 |
| ASan 与 UBSan | 31 / 31 | 独立构建 `tests/assistant-config`，领域 23 项和嵌套 Agent 8 项，启动器入口另行验证 |

主回归包含用工程提供的合成 Java 测试数据进行的 JNI 和 GraalVM Native Image 往返。相邻功能中 `download` 启用真实等待超时，`installer` 启用系统 aria2c 回环检查。安装器内部跳过了 4 个额外 QtTest 项，分别是 `releaseLoaderProfiles`、`releaseFabric`、`releaseQuilt` 和 `officialLoader`。它们依赖未提供的真实发行归档或官方加载器资料。没有把这些场景算作已验证。

本轮在 47 个独立测试工程中亲自运行 46 个。遵照最新要求，未重复编译已由引导专项验证的 `settings-general`，其独立结果不计入本表。对实际选择的构建开关，逐目录将 `ctest --show-only=json-v1` 注册名称与 JUnit 对照，额外配置另列。这里的“通过”仅代表本地选择的合成测试组合。

扩展工程使用临时 HOME。需要核对凭据不可用状态时，测试禁用会话总线，未启动桌面钥匙串或独立的 Secret Service。运行会话、账号和云设置的负向用例链接系统 QtKeychain，运行前将会话总线指定为临时目录内不存在的地址。其他助手入口使用内存替身。云设置三档缩放各跳过一次 `privateKeychainAndLoopback`。自动化默认入口跳过可选 WebDAV 私有服务与真实分钟计时，计时另由独立的 `automation_timer` 运行通过。授权协议测试只对本地 HTTP 替身发送合成数据，浏览器交互由测试处理器截获。没有登录、刷新或修改真实账户。

另以 `ctest --repeat until-fail:3` 将 35 项关键用例各连续执行三次。覆盖双语入口、迟到回调与批处理、版本身份、缓存重启、世界恢复和同步、提交中断、回环镜像和重试。另在 150% 和 200% 缩放运行 `assistantNavigation`、`assistantWorkflow` 与 `assistantTaskResults`，并单独运行未筛选的 `assistant_mod_regression`。这些重复结果不计入分组总数。

### 构建、翻译和 CI

- 使用本机现有 `build/windows-sdk`、MinGW-w64 GCC 16.2.0 和静态 Qt，按 `cmake/toolchains/windows-mingw-x64.cmake` 交叉构建 `win/zml.exe`。`file` 和 `x86_64-w64-mingw32-objdump -p` 验证 PE32+ x64、GUI 子系统、`NvOptimusEnablement` 导出和 51 项系统 DLL 导入。对照 `scripts/build-windows.py` 中的系统库集合，无意外依赖。Linux 产物是 x86-64 ELF。静态报告和两端 SHA-256 见 `out/binaries.log`。
- Qt 抽取涉及助手与关联入口的 1228 个键，均有英文译文。`lrelease6 -nounfinished` 生成 4976 条，未完成 0 条，占位符逐条核对。相对接手时译表，助手接线新增 304 个键，其余变化来自并行编辑。保持最新本机译表，已移除场景菜单对应的 18 个旧键。
- CI 离线测试 16 / 16，另检查 6 个 Python 脚本与 6 个 Bash 脚本语法。实际工作树清单核对通过，所需文件齐全。七份历史增量 `docs/assistant-next-wave/{01,06,07,08,09,10,11}.ts` 的 305 个键和译文均已与总译表逐条核对，其中已有的键没有重复写入。它们曾令 `source_files(worktree=True)` 拒绝列举源码，现仅精确跳过这七份，其他未审核的文档目录 TS 文件仍会被拒绝。保留公开 ZIP 仅携带二进制、必要说明和对应源码链接的原规则。没有制作或上传发行资产。
- [补丁](INTEGRATION-FINAL.patch) 覆盖 75 个路径，新增 3302 行，删除 256 行。用本轮接手副本加上需保留的并行改动作为输入，`patch --batch --fuzz=0 -p1` 正向重放并逐文件比对，全部字节一致。`git apply --check --reverse --whitespace=error-all docs/assistant-next-wave/INTEGRATION-FINAL.patch` 仅检查，没有执行反向修改。补丁 SHA-256 为 `1571d20bd0dce74787e3679e12106719448b8424293f673cf37e108e20d65689`。各组 JUnit 的 SHA-256 和逐项统计在 `out/verified-all.json`。
- 调整了窄屏英文标题、修复边界的测试预期与继承链依赖样本。并行接口暂未完成时出现的链接错误已在最新工作树重编验证。早期轮次结果不计入最终表。离屏平台仍会发出不支持窗口尺寸提示传播的 Qt 提示。

### 仍未验证

未使用真实用户账号、凭据、真实游戏存档或个人日志。模型、资源平台、授权服务和网络数据均由本地替身提供，未验证真实模型、外部下载成功率、真实登录或云端存储。**早期一轮下载入口测试恰逢并行引入默认镜像测速，不能排除程序尝试了公开镜像的 DNS 或 TLS 探测，没有证据确认连接是否建立。** 发现后在六组正式入口的临时配置和原程序启动检查中显式关闭该选项，重新运行相关测试。镜像排序与回退使用单独的合成测速和回环传输。

未接入独立的云端 OAuth 实验，未对任何真实服务发起授权，也不据本轮测试判断真实授权状态。没有在实体桌面、Windows 设备或真实游戏进程验收。没有执行用户自定义 JAR 或未知模组。测试中的进程强制退出覆盖了中断状态，未模拟物理断电或文件系统损毁。未运行远端 CI、签名、正式打包或发布。

## 复现

工作目录取源码根。本次本机独立目录为 `build-assistant-final-INTu7Y`，用 `nice -n 16`，每次只有一个编译队列，主要工程 `-j2`，扩展工程 `-j1`，CTest 串行。内存检查编译时电脑断连，重连核对进程和文件后，以 `-j1` 在原构建目录完成剩余 39 个目标和全部 31 个测试。保留了 `out/<工程名>.log`、`out/<工程名>.xml`、`out/history/`、`out/repeats/` 和 `shots/`。这些是被忽略的本机测试产物，路径可供本机复查，不随补丁分发。旧轮次和试错日志没有累加进最终数量。

下列命令在该目录复跑检查。各组使用独立目录。重新验证某一个工程时，可单独传该工程名。`verify.sh`、`extra.sh`、`repeat.py`、`smoke.py`、`sanitized-resume.sh` 和统计脚本均只存在于本机隔离目录。需要安装本机 Qt 6、QtKeychain、LibArchive、zlib、JDK、GraalVM、aria2c、Python、CMake、Ninja 和 ccache。无需公网或真实账号。

```bash
B="$PWD/build-assistant-final-INTu7Y"
bash "$B/verify.sh" app
bash "$B/verify.sh" assistant-entry assistant-provider agent assistant-transcript assistant-sessions assistant-mods curseforge-updates offline settings-page modupdates modlibrary mod-dependency-audit packmigration
bash "$B/verify.sh" assistant-versions assistant-history assistant-resources assistant-downloads assistant-config
bash "$B/verify.sh" assistant-diagnostics diagnostics-default transcript-page sessions-page agent-tasks
bash "$B/verify.sh" installer download storage lifecycle resources cloud packexport java-runtime version settings-assistant settings-downloads
bash "$B/extra.sh" run-sessions settings-java settings-storage settings-updates settings-accounts settings-cloud instance-operations automation io jni jvm oauth player-services runner scanner
bash "$B/verify.sh" fixture python3 -B "$B/repeat.py"
bash "$B/verify.sh" fixture python3 -B "$B/smoke.py"
bash "$B/sanitized-resume.sh"
bash "$B/verify.sh" fixture python3 -B "$B/results_all.py"
bash "$B/verify.sh" fixture python3 -B "$B/check_offline.py"
bash "$B/verify.sh" fixture python3 -B -m unittest discover -s scripts/ci -p 'test_*.py' -v
bash "$B/verify.sh" win
bash "$B/verify.sh" fixture python3 -B "$B/check_binaries.py"
bash "$B/verify.sh" fixture python3 -B "$B/ci_inventory_all.py"
bash "$B/verify.sh" fixture python3 -B "$B/recap_all.py"
```

### 不依赖本机临时脚本的复现示例

在 Linux 新建隔离构建目录。`assistant-entry` 与各领域的 `entry.py` 会分别另建临时配置，关闭更新和外部镜像测速。只使用本地合成数据，保持系统钥匙串测试关闭。`offline` 最后一项需要本机已有 GraalVM。以下命令假定核 0、1 可用。未装对应依赖时不要将跳过的场景登记为已验证。

```bash
set -eu
out="$(mktemp -d "$PWD/build-assistant-verify-XXXXXX")"
p="$out/profile"
mkdir -p "$p"/{config,cache,state,data,tmp,runtime} "$out/shots"
chmod 700 "$p/runtime"
fixture() {
  env -i PATH=/usr/bin:/bin LANG=C.UTF-8 HOME="$p" TMPDIR="$p/tmp" TMP="$p/tmp" TEMP="$p/tmp" \
    XDG_CONFIG_HOME="$p/config" XDG_CACHE_HOME="$p/cache" XDG_STATE_HOME="$p/state" \
    XDG_DATA_HOME="$p/data" XDG_RUNTIME_DIR="$p/runtime" \
    DBUS_SESSION_BUS_ADDRESS="unix:path=$p/runtime/no-session" \
    DBUS_SYSTEM_BUS_ADDRESS="unix:path=$p/runtime/no-system" \
    QT_QPA_PLATFORM=offscreen QT_QPA_PLATFORMTHEME= QT_STYLE_OVERRIDE=Fusion \
    QT_IM_MODULE=compose QT_IM_MODULES=compose NO_PROXY=127.0.0.1,localhost,::1 \
    no_proxy=127.0.0.1,localhost,::1 CMAKE_BUILD_PARALLEL_LEVEL=2 CTEST_PARALLEL_LEVEL=1 \
    nice -n 16 "$@"
}
fixture cmake -S . -B "$out/app" -G Ninja -DCMAKE_AUTOGEN_PARALLEL=1
fixture cmake --build "$out/app" -j2
check_suite() {
  local project="$1" dest="$out/$1"
  shift
  local -a flags=("-DQt6Keychain_DIR=$PWD/tests/settings-assistant/fakes" -DZML_TEST_KEYCHAIN=OFF)
  case "$project" in
    run-sessions) flags=(-DSESSION_DBUS:FILEPATH=OFF -DZML_SESSION_LEGACY=OFF) ;;
    settings-cloud) flags=(-DCLOUD_DBUS:FILEPATH=OFF) ;;
    settings-accounts) flags=() ;;
  esac
  fixture cmake -S "tests/$project" -B "$dest" -G Ninja -DCMAKE_AUTOGEN_PARALLEL=1 \
    "${flags[@]}" "$@"
  fixture cmake --build "$dest" -j"${jobs:-2}"
  fixture env ZML_TEST_ARIA=1 ZML_INTEGRATION_SCREENSHOTS="$out/shots" \
    ZML_GRAALVM_HOME=/usr/lib/jvm/java-25-graalvm 'NATIVE_IMAGE_OPTIONS=--parallelism=2 -J-Xmx3g' \
    taskset --cpu-list 0,1 ctest --test-dir "$dest" -j1 --no-tests=error \
    --output-on-failure --output-junit "$out/$project.xml"
}
check_suite assistant-entry
check_suite assistant-provider -DZML_PROVIDER_UI=ON
check_suite assistant-mods
check_suite assistant-versions
check_suite assistant-resources -DZML_RESOURCE_LAUNCHER=ON
check_suite assistant-downloads -DZML_DOWNLOAD_ASSISTANT_ENTRY=ON
check_suite assistant-history
check_suite assistant-config -DZML_CONFIG_ENTRY=ON
check_suite offline
check_suite agent
check_suite download -DZML_DOWNLOAD_CONSUMERS=ON -DZML_DOWNLOAD_LONG_TESTS=ON
check_suite storage -DZML_STORAGE_WITH_INSTANCE_OPERATIONS=ON
jobs=1
check_suite run-sessions
for ptest in settings-java settings-storage settings-updates settings-accounts settings-cloud io jni jvm oauth player-services runner scanner
do
  check_suite "$ptest"
done
check_suite instance-operations -DZML_TEST_STORAGE_AUDIT=ON
check_suite automation -DZML_TEST_AUTOMATION_STORAGE=ON -DZML_TEST_AUTOMATION_TIMER=ON
fixture cmake -S tests/assistant-config -B "$out/sanitize" -G Ninja -DCMAKE_AUTOGEN_PARALLEL=1 \
  -DQt6Keychain_DIR="$PWD/tests/settings-assistant/fakes" -DZML_CONFIG_ENTRY=OFF \
  "-DCMAKE_CXX_FLAGS=-g1 -fno-omit-frame-pointer -fsanitize=address,undefined" \
  "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address,undefined"
fixture cmake --build "$out/sanitize" -j1
fixture env ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir "$out/sanitize" -j1 --no-tests=error --output-on-failure --output-junit "$out/sanitize.xml"
fixture ctest --test-dir "$out/assistant-downloads" -R '^assistant_download_mirrorLoopback$' --repeat until-fail:3 --output-on-failure
fixture python3 -B -m unittest discover -s scripts/ci -v
fixture lrelease6 -nounfinished translations/zml_en.ts -qm "$out/check.qm"
```

其余同名工程按 `check_suite 工程名` 配置。`assistant-diagnostics` 分别使用 `-DZML_DIAGNOSTICS_INTEGRATED=ON` 和 `OFF`，`assistant-transcript`、`assistant-sessions` 的额外页面测试使用 `-DZML_TRANSCRIPT_PAGE_TEST=ON` 和 `-DZML_SESSION_PAGE_TEST=ON`。在不同构建目录中区分这些配置，避免把同一个缓存中的开关带入另一轮测试。

若已有本项目预编译的 Windows 依赖，可单独复查交叉构建，无需下载或打包。

```bash
fixture cmake -S . -B "$out/win" -G Ninja -DCMAKE_AUTOGEN_PARALLEL=1 \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/toolchains/windows-mingw-x64.cmake" \
  -DZML_WINDOWS_PREFIX="$PWD/build/windows-sdk/prefix" -DCMAKE_INSTALL_PREFIX="$out/windows-prefix" \
  -DQT_HOST_PATH=/usr -DZML_TARGET_JAVA_HOME="$PWD/build/windows-sdk/jni" \
  -DZML_STATIC_MINGW_RUNTIME=ON -DZML_STATIC_LIBARCHIVE=ON
fixture cmake --build "$out/win" -j2
file "$out/app/zml" "$out/win/zml.exe"
x86_64-w64-mingw32-objdump -p "$out/win/zml.exe" | grep -E '^(Magic|Subsystem)|NvOptimusEnablement|DLL Name'
```
