# ZML 助手 01–06 联合验收

**Linux 启动器构建成功。13 个项目合计 217/217 通过，无失败或跳过。** 另有 10 项关键路径各连续通过三轮，5 组独立构建验证 32/32 通过，Agent 的 ASan 与 UBSan 验证 8/8 通过。附加运行不重复计入主套件。实测使用离屏 Qt 窗口、临时配置和本机服务替身。

## 工作树与交接

本轮只整合 [01 消息与审批](01.md)、[02 会话](02.md)、[03 异步任务](03.md)、[04 模型服务](04.md)、[05 诊断](05.md) 和 [06 模组](06.md)。07–11 未实现。使用用户电脑的 `/home/aaa/zminecraftlauncher`，没有检出其他工作树、重置、清理、提交、推送或发布。

接手时 HEAD 为 `c9041535846e95ce3075f475eb9d59189b7a4ad0`。实测工作树有 234 行状态记录，包含此前六项独立源码、测试和其他并行修改。03 的主循环和 ChatGPT 目录修复都已在本地。只补缺失接线。验证期间其他操作把 HEAD 推进到 `6917a06` 和 `f101db0`，后者已纳入入口测试修正、双语审批修复及并行的 Qt JSON 迭代兼容改动。随后本地 `0480c54ac1022d0cfb3f840e0853889a1b0efe81` 又显式初始化了 `Agent.cpp` 与会话存储中的空 UUID。保留该改动并重编所有受影响的目标。最后在此版本上补充了完整窗口的 Modrinth 测试，涉及 `tests/offline/AssistantIntegrationScenario.hpp`、`tests/offline/CMakeLists.txt` 和 `tests/offline/OfflineTest.cpp`。同时修正了 `tests/assistant-diagnostics/CMakeLists.txt` 的可选构建依赖。

**当前工作树已经接入，勿重复套用补丁。** [联合补丁](INTEGRATION-01.patch) 基于接手时的本地文件，依赖 01–06 已交付的独立模块，不能直接用于旧 HEAD 的空白检出。它覆盖下列 43 个接线、测试和说明文件，合计 2,108 行新增、637 行删除。独立副本先保留并行的空 UUID 修正，再正向应用本补丁，43 个文件均与最终实测工作树逐字节一致。并行修正本身没有混入补丁。下方的反向检查只验证匹配，不执行回退。

```sh
git apply --reverse --check --whitespace=error-all docs/assistant-next-wave/INTEGRATION-01.patch
sha256sum docs/assistant-next-wave/INTEGRATION-01.patch
```

SHA-256 为 `21c39b2ccdda7e621d9dc23813e4a8dd1b2b8f2dd88fcbede51e1f586ab4f0f3`。旧文档中在构建目录复制文件、套用单项补丁的步骤只用于各项交付时的历史基线。现在直接构建本地源码。

## 文件范围

| 位置 | 本轮接线或新增文件 |
| --- | --- |
| `include/Agent/` | `AssistantSettings.hpp`、`InstanceTools.hpp` |
| `include/GameRunner/` 与 `include/Gui/` | `OfflineLaunchController.hpp`、`AssistantSettingsSection.hpp`、`ChatPage.hpp` |
| `src/Agent/` | `Agent.cpp`、`AssistantSettings.cpp`、`InstanceCatalog.cpp`、`InstanceModTools.cpp`、`InstanceModTools_p.hpp`、`InstanceRuntime.cpp`、`InstanceTools.cpp` |
| `src/Gui/` | `AssistantSettingsSection.cpp`、`ChatPage.cpp`、`LauncherPages.cpp`、`LauncherStyle_p.hpp` |
| 运行、事务和翻译 | `src/GameRunner/OfflineLaunchController.cpp`、`src/ModUpdate/CurseForgeMods.cpp`、`translations/zml_en.ts` |
| `tests/agent/` 与 `tests/agent-tasks/` | `AgentTest.cpp`、`InstanceToolTest.cpp`、两个目录的 `CMakeLists.txt` |
| `tests/assistant-*/` | `diagnostics`、`mods`、`provider`、`sessions`、`transcript` 五个项目的 `CMakeLists.txt`，另有 `assistant-sessions/ChatSessionPageTest.cpp` |
| `tests/assistant-entry/` | 新建 `CMakeLists.txt`、`LauncherEntryTest.cpp`、`AssistantUi.hpp`、`entry.py` |
| `tests/offline/` | `CMakeLists.txt`、`OfflineTest.cpp`、`AssistantScenarios.hpp`、新增 `AssistantIntegrationScenario.hpp` |
| `tests/settings-assistant/` | `CMakeLists.txt`、`AssistantSettingsSectionTest.cpp`、新增 `fakes/Qt6KeychainConfig.cmake` |
| `docs/` | [Agent.md](../Agent.md)、[Privacy.md](../Privacy.md)、[LauncherSettings.md](../LauncherSettings.md) |

根项目原有 `src/*/*.cpp`、`include/*/*.hpp` 收集规则已包含新模块。独立测试工程显式列出依赖。正式程序未加入测试回调。`tests/assistant-entry` 单独引入根项目，沿用 `src/Main/main.cpp`、真实页面、资源和设置服务，仅在该测试目标加入 Qt 启动回调与内存凭据替身。`readelf -d` 核对生产程序链接 `libqt6keychain.so.1`，入口测试、离线测试和 `agent_run_test` 均未链接桌面钥匙串。

## 入口行为与回归修复

- 从顶栏“助手”进入。选择模型仍转至统一设置中的助手分类。测试用回环 `/v1/models` 目录选择模型，保存两份配置，取消切换、取消删除、确认切换，检查文件内容、激活 ID 和请求次数。取消选择、关闭列表或取消确认不会删除记录。删除当前模型配置、清除全部配置和删除一条本地会话是三项独立操作。
- 同模型同服务从已保存配置切到临时模式时，旧实现没有把空的配置 ID 视为切换，导致历史跨配置保留。现在一并比较配置 ID，切换时清空旧上下文并重置授权，预算单改不触发模型切换。普通未发送输入可以保留，旧绑定的历史只读。
- 720 像素宽的英文设置页在 1、1.5、2 倍缩放均出现 26 像素横向溢出。保留原文案，按钮分组并允许表单长行换行。另在同一进程中先中文再英文复现“采样秒数”沿用旧语种，已移除参数标签的首次翻译缓存。
- 两个语言各真实启动测试程序两次。首次自愿开启 7 天本地保存及草稿，发送普通问题和需审批的诊断问题，再输入草稿并关闭。重启后模型、同一实例、普通问答和草稿恢复，诊断回复显示省略提示，不恢复旧卡片。首次测试误把敏感工具之后的回复也当作可恢复文本，核对 `ChatSessions.cpp` 中 `privateContext` 的规则后改为同时验证普通回复恢复、敏感回复省略、磁盘无工具原文。未放宽保存规则。
- 失败回归使用 HTTP 503。保留可安全恢复的问题，观察没有自动重发，点击发送后才产生一个新请求。自动读取模型目录、模型的工具续轮和用户手动重发分别计数。已经确认的变更不会靠恢复草稿自动重做。
- 启动器全窗口用例还核对拒绝与批准、成功结果树、离线采样失败、会话搜索重开与删除、合成实例的完整工具集。三项异步采样先审批，`wait` 等待 a，`yield` 合并按 c、b 完成的两项。a 到达前模型请求仍为两次。取消另一批并新建会话，旧回调既不显示，也不进入新请求。
- 本机仅运行仓库的 `OfflineFixture.java` 合成进程。真实 JNI 子进程的采样与获批的同轮诊断按 `uptimeMs` 对上，来源为 `processWindow`，原始路径、运行 ID、合成敏感标记未传出。另一个轮次和重启后的普通 Java 进程均没有复用该采样。GraalVM 的独立进程和 JNI 两项 Native Image 旧回归也实际执行。
- 模组来源采用本机 Modrinth 与有授权的 CurseForge 替身，测试搜索、必需前置、批量预览、审批、分发许可复核、撤销和事务失败回滚。两种来源都从真实顶栏进入。Modrinth 路径验证预览只选必需前置、拒绝变更没有下载、损坏前置时原文件和索引不变、手动重新审批成功、凭收据撤销时没有新下载。CurseForge 路径检查同批两个更新的快照、下载中心、表格刷新、撤销后的原文件字节及存档保留。第二次传输失败、审批后权限撤回、索引或计划过期、混合历史、锁冲突都不能提交错误结果。
- 现有 `src/Agent/ModelFetcher.cpp` 的 Git blob 保持 `be98a9d4144e3b56b856940fba405b3db18c52bb`。模拟登录目录保留 `visibility=list` 且 `supported_in_api=false` 的模型，沿用旧目录和 `data/id` 回退。没有登录任何真实账号。
- 翻译按上下文与原文增量合并。4,546 条既有译文没有一条被替换。新增 52 条，含 `01.ts` 的 1 条、`06.ts` 的 17 条、04 和 05 的 28 条及补抽取的 6 条会话文字。`lrelease6` 生成 4,598 条完成译文。另向临时 TS 提取 726 个相关键，全有英文翻译且占位符一致。

## 供 07–11 使用的接口

| 入口 | 已接入的契约 |
| --- | --- |
| 页面和会话 | `registerLauncherPages` 组装 `ChatPage`，传入 `setPreferredInstance`、`setInstanceSource` 和 `setSessionDirectory(context.launcherProfileDir)`。`ChatSessions::selectedId()` 传入 `RunOptions::sessionId`。`ChatSessionList::render` 只渲染历史文本。默认关闭磁盘保留，启用后 `assistant-sessions.json` 是未加密的本地 JSON。 |
| 消息和审批 | `AssistantTranscript::beginTools / setToolState / finishTool` 以消息 UUID 和调用 ID 定位工具行。`Agent::toolCallChanged` 只传状态和标识。结果按 `Message::resultFor` 配对。延迟审批取当次 `Agent::reviewReply()`，不得复用上次的答复。 |
| 模型与预算 | `AssistantSettings::profiles / activeProfileId / addProfile / selectProfile / removeCurrentProfile`。`AssistantConfig::limits` 保存 `ProviderOptions`，`options()` 生成运行选项。由 `Model::capabilities()` 选择流式与工具支持。协议为 Responses、Chat Completions、Gemini 和 ChatGPT。 |
| 运行与取消 | `Agent::start(History, RunOptions)`，`state()`、`taskSnapshot()`、`cancelTask(id)`、`cancel()`。控制接口在有可用别名时提供。本轮仅为 `jni_metrics` 安装 `addTaskAlias`，模型可见 `jni_metrics_async`、`monitor`、`wait`、`yield`。任务结果只领取一次。取消请求不保证已提交的变更被撤回。 |
| 实例范围 | `instanceTargets(context, ModServices, InstanceServices)` → `instanceTools(target)` → `ToolSpec::install(agent)`。`InstanceTarget::sameInstance / current` 与 `RunOptions::stillSelected` 复核身份。默认声明该实例和服务可用的全部工具。敏感读取、联网、变更默认询问。保留用户显式选择的本次对话自动批准，切换实例或模型后重置。 |
| 诊断证据 | `InstanceTarget::diagnosticRun` 只在 GUI 线程按目录找到当前运行，向工作线程传值快照。`diagnose_crash` 走 `InstanceApproval::Logs`。只复用同一轮、同一运行的已批准样本。时间、PID、运行 ID 在本地匹配，禁止用设置中的 GraalVM 开关替代 `nativeImageExecuted` 证据。 |
| 模组服务 | `InstanceTarget::modSources / modExtensions` 和 `ModServices::downloads / taskAdded / protection`。使用 `mod_catalog`、`mod_updates`、`mod_impact`、`manage_mod`、`undo_mod_update`。平台查询分别走 `Online`、`CurseForgeOnline`，实际安装或更新另走 `InstallMods`。历史检查与撤销分别走 `ModImpact`、`UndoMods`。仅纯模组事务可用当次预览的 `undoRef`。 |

模组计划内部复用 `src/ModUpdate/SourceModReview_p.hpp` 的 `ModUpdate::reviewSourceMods`，精确安装根项目和更新选择不能同时传入。该函数是内部接口，页面应通过领域工具提交请求。

沿用 `ToolSpec` 的参数验证、实例身份、目录限制、账户权限、实例锁和下载分发规则。新增领域工具继续走查询门槛、变更预览与审批后的复核。后台别名只允许符合条件的异步查询，任务快照、审批、执行句柄不跨重启恢复。未增加命令执行入口、提权设置、任意文件访问或额外账号能力。

## 测试与复现

Linux x86_64，GCC 16.2.1，Qt 6.12.1，JDK 26，GraalVM 25，CMake 4.5.2，Ninja。私有构建目录为 `build-assistant-integration-01-NbfCAI`。以 `out/final/*.xml` 的 CTest 条目计数，重复执行、同一条目内的 QtTest 数据行和初始化、清理均不另加。不同项目可能覆盖同一行为。

| CTest 项目 | 通过 / 注册 | 主要核对项 |
| --- | ---: | --- |
| `assistant-entry` | 2 / 2 | 中英文各两次 `main()` 进程，使用同一份临时配置和回环模型 |
| `assistant-provider` | 11 / 11 | 协议、助手设置、模型目录、会话页面及三档缩放 |
| `agent` | 8 / 8 | 历史、实例工具、运行循环、诊断、任务存储、任务与聊天页 |
| `assistant-transcript` | 3 / 3 | 卡片、结构化工具结果、滚动、复制 |
| `assistant-sessions` | 3 / 3 | 存储、列表、高 DPI |
| `assistant-mods` | 2 / 2 | 22 个工具用例与 4 个旧回归，包括传输失败及收据复核 |
| `curseforge-updates` | 41 / 41 | Modrinth 与获授权 CurseForge 的来源、更新和包事务 |
| `offline` | 80 / 80 | 17 个集成入口、其他旧回归、真实合成 JNI 和 Native Image |
| `settings-page` | 3 / 3 | 统一设置页三档缩放 |
| `modupdates` | 17 / 17 | 选择、过期、取消、批量回滚、撤销及对话框 |
| `modlibrary` | 2 / 2 | 本地库与合成安装 |
| `mod-dependency-audit` | 25 / 25 | 依赖链、冲突、批量影响、锁与只读操作 |
| `packmigration` | 20 / 20 | 迁移、保护、撤销、授权来源与取消 |
| **合计** | **217 / 217** | **0 失败，0 跳过** |

首轮报告在 `out/f101db0/`，有 216 条。最终增加 `offline_assistantModrinth` 并重编受影响目标。没有把首轮与最终结果相加。另将两个启动器入口、六个离线助手场景及两项模组套件各连续运行三次，结果在 `out/repeats/`。完整 `assistant_mod_regression -silent` 单独运行，覆盖 15 个旧功能用例。

没有未解决的测试失败。遇到的界面、会话边界和测试预期问题已在上文说明。原有离线测试仍有 Qt 6.12 的拖放事件构造函数弃用警告及一处 `qWaitFor` 返回值未使用的警告，已与接手前的同一段源码核对，没有改动这些旧代码。没有将未复现的失败归为历史问题。

### 本机命令

在仓库根目录运行。下列为本机隔离脚本的等价命令。复用已有构建时只重编变动目标，生产构建没有替换 QtKeychain。入口测试工程自动选用内存替身。离线与 Agent 工程显式使用同一内存替身，关闭可选的系统钥匙串测试。

```bash
set -eu
B="$(mktemp -d "$PWD/build-assistant-integration-01-XXXXXX")"
P="$B/profile"
mkdir -p "$P/runtime" "$P/tmp" "$B/out/final"
chmod 700 "$P/runtime"
run_zml_check() {
  env -i PATH=/usr/bin:/bin LANG=C.UTF-8 HOME="$P" TMPDIR="$P/tmp" \
    XDG_CONFIG_HOME="$P/config" XDG_CACHE_HOME="$P/cache" \
    XDG_DATA_HOME="$P/data" XDG_STATE_HOME="$P/state" XDG_RUNTIME_DIR="$P/runtime" \
    DBUS_SESSION_BUS_ADDRESS="unix:path=$P/runtime/no-session-bus" \
    DBUS_SYSTEM_BUS_ADDRESS="unix:path=$P/runtime/no-system-bus" \
    QT_QPA_PLATFORM=offscreen QT_STYLE_OVERRIDE=Fusion QT_IM_MODULE=compose QT_IM_MODULES=compose \
    NO_PROXY=127.0.0.1,localhost,::1 no_proxy=127.0.0.1,localhost,::1 \
    CCACHE_DIR="$B/cache" CCACHE_MAXSIZE=4G CMAKE_BUILD_PARALLEL_LEVEL=2 \
    CTEST_PARALLEL_LEVEL=1 "$@"
}
opts=(-G Ninja -DCMAKE_AUTOGEN_PARALLEL=1 -DCMAKE_CXX_COMPILER_LAUNCHER=/usr/bin/ccache)
run_zml_check cmake -S . -B "$B/app" "${opts[@]}"
run_zml_check nice -n 12 cmake --build "$B/app" --target zml -j2
for suite in assistant-entry assistant-provider agent assistant-transcript assistant-sessions \
             assistant-mods curseforge-updates offline settings-page modupdates modlibrary \
             mod-dependency-audit packmigration; do
  extra=()
  native=()
  case "$suite" in
    agent|offline) extra+=("-DQt6Keychain_DIR=$PWD/tests/settings-assistant/fakes" -DZML_TEST_KEYCHAIN=OFF) ;;
    packmigration) extra+=("-DQt6Keychain_DIR=$PWD/tests/settings-assistant/fakes") ;;
    assistant-provider) extra+=(-DZML_PROVIDER_UI=ON) ;;
  esac
  if test "$suite" = offline; then
    native=(env ZML_GRAALVM_HOME=/usr/lib/jvm/java-25-graalvm \
            "NATIVE_IMAGE_OPTIONS=--parallelism=2 -J-Xmx3g" taskset --cpu-list 0,1)
  fi
  run_zml_check cmake -S "tests/$suite" -B "$B/$suite" "${opts[@]}" "${extra[@]}"
  run_zml_check nice -n 12 cmake --build "$B/$suite" -j2
  run_zml_check "${native[@]}" nice -n 12 ctest --test-dir "$B/$suite" -j1 \
    --no-tests=error --output-on-failure --test-output-size-passed 500000 \
    --test-output-size-failed 500000 --output-junit "$B/out/final/$suite.xml"
done
```

本机设置的 `ZML_GRAALVM_HOME` 指向已有工具链，使用允许的 CPU 0、1。未设置该变量时原套件会跳过 `offline_nativeImageRoundTrip`，首次运行出现这个跳过后分别补跑并在完整套件中启用。其他机器如无此工具链，应单列跳过。没有下载 JDK 或执行来历不明的模组。独立入口依赖 Qt LinguistTools。离线工程会在存在 `lrelease6`、`lrelease-qt6` 或 `lrelease` 时注册 `assistantWorkflow(en)` 数据行，本机 XML 已核对中英文两行均通过。

### 重点复验

```bash
run_zml_check ctest --test-dir "$B/assistant-entry" -j1 --output-on-failure --repeat until-fail:3
run_zml_check ctest --test-dir "$B/offline" -j1 --output-on-failure --repeat until-fail:3 \
  -R '^offline_assistant(Workflow|TaskResults|Sessions|Runtime|Mods|Modrinth)$'
run_zml_check ctest --test-dir "$B/assistant-mods" -j1 --output-on-failure --repeat until-fail:3
run_zml_check "$B/assistant-mods/assistant_mod_regression" -silent
run_zml_check env ZML_INTEGRATION_SCREENSHOTS="$B/shots" \
  "$B/offline/offline_test" assistantWorkflow assistantTaskResults
run_zml_check lupdate6 -I include src/Agent include/Agent src/Gui/Assistant* \
  src/Gui/Chat*.cpp src/Gui/LauncherPages.cpp include/Gui/Assistant*.hpp \
  include/Gui/Chat*.hpp src/ModUpdate/CurseForgeMods.cpp -source-language zh_CN \
  -target-language en -locations none -no-obsolete -ts "$B/out/final/re-extracted.ts"
run_zml_check lrelease6 -nounfinished translations/zml_en.ts -qm "$B/out/final/verify_en.qm"
```

### 独立测试工程的兼容性

接手时 `tests/assistant-diagnostics/CMakeLists.txt` 已使用 `EXCLUDE_FROM_ALL` 引入设置测试。开启 `ZML_DIAGNOSTICS_INTEGRATED` 时，CTest 仍会注册子目录测试。联合接线后在新目录复现了两个诊断测试通过、七个界面测试因三个可执行文件未生成而未运行的问题。原始声明与接手备份一致，“七个”是整合后的复现数量。去掉排除选项后在同一目录复验 9/9。未删掉注册或跳过用例。

另外验证了消息页开关 10/10、会话页开关 10/10、独立诊断默认模式 1/1 和独立任务工程 2/2。五组补充验证共 32 个 CTest 条目，与主套件多处重合，未计入 217 项。修复前后的报告分别在 `out/options/diagnostics-before.xml` 和 `out/options/recheck/`。

```bash
for name in assistant-diagnostics assistant-transcript assistant-sessions diagnostics-default agent-tasks; do
  source_dir="tests/$name"
  extra=()
  case "$name" in
    assistant-diagnostics) extra+=(-DZML_DIAGNOSTICS_INTEGRATED=ON) ;;
    assistant-transcript) extra+=(-DZML_TRANSCRIPT_PAGE_TEST=ON) ;;
    assistant-sessions) extra+=(-DZML_SESSION_PAGE_TEST=ON) ;;
    diagnostics-default) source_dir=tests/assistant-diagnostics; extra+=(-DZML_DIAGNOSTICS_INTEGRATED=OFF) ;;
  esac
  run_zml_check cmake -S "$source_dir" -B "$B/options-$name" "${opts[@]}" "${extra[@]}"
  run_zml_check nice -n 12 cmake --build "$B/options-$name" -j2
  run_zml_check nice -n 12 ctest --test-dir "$B/options-$name" --no-tests=error --output-on-failure -j1
done
```

### 内存与未定义行为检查

另用 AddressSanitizer 和 UndefinedBehaviorSanitizer 编译并运行整套 `tests/agent`，8 个 CTest 条目全部通过，含 70 个 QtTest 功能数据行。已启用泄漏检测和首错停止，未报告异常。结果保存在 `out/agent-sanitized/agent.xml`，不重复计入 217 项。

```bash
run_zml_check cmake -S tests/agent -B "$B/agent-sanitized" "${opts[@]}" \
  -DCMAKE_CXX_FLAGS="-O0 -g1 -fsanitize=address,undefined -fno-omit-frame-pointer" \
  "-DQt6Keychain_DIR=$PWD/tests/settings-assistant/fakes" -DZML_TEST_KEYCHAIN=OFF
run_zml_check nice -n 15 cmake --build "$B/agent-sanitized" -j2
run_zml_check env ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  nice -n 15 ctest --test-dir "$B/agent-sanitized" --output-on-failure -j1
```

### 验证边界

- 生产 `app/zml` 使用无账号的中英文临时配置、关闭更新检查与 Java 扫描，在 Qt minimal 下各运行 3 秒，各生成 7 帧，随后由测试驱动结束。按钮操作在使用正式 `main()` 的独立测试目标和已注册的 Qt 离屏窗口中进行。已检查 `shots/assistant-zh.png`、`shots/assistant-en.png`，窗口测试覆盖顶栏切换、模拟拖动、最小化、还原和关闭。没有手动操作真实桌面。
- 模型、授权端点、模组服务、下载内容和账号均为本机合成数据。未读取用户的密钥、系统钥匙串内容、个人游戏目录、日志或存档。没有接触正式模型、真实网络服务或下载真实模组。测试内容不能证明真实授权链路、网络状态或在线目录现状。
- 未实测 Windows、其他 Qt 版本或发布包。没有进行提交、推送、打包和发布。构建目录包含临时副本、测试输出和截图，未作为源码交付。
