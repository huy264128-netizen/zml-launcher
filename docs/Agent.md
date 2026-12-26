# Agent 上下文

`Agent/Context.hpp` 中的 `zml::agent::History` 参考 LyraLab 的
`Desktop/src/agent/history.hpp`、`contextBuilder.hpp` 和 `contextBudget.cpp`
实现文本与工具调用子集。上下文组件仅依赖 Qt Core，历史只在内存中保存。模型与工具执行另用 Qt Network、Concurrent。

```cpp
using namespace zml::agent;
History history;
if (history.append({Role::User, "当前实例需要哪个 Java 版本？"})) {
  auto request = history.buildContext({
      .window = 8192, .reserve = 1024, .foreground = "当前实例要求 Java 21"});
  // 成功时 request->messages 是本轮快照，失败时检查 request.error()。
}
```

- foreground 作为 Developer 消息插到开头的指令之后，仅用于可信上下文。调用方自行选择数据，组件不会读取实例、日志或账号。
- Assistant 可携带多个 calls。同一批次内调用 ID 唯一，后续每条 Tool 消息通过 resultFor 对应一个调用，顺序不限。全部返回前不能构建请求。工具续轮不强制 requiredTool。
- 预算按 UTF-8 字节和协议开销估算。删除最早的完整用户轮，保留指令和最新轮。仍超限时返回 TooLarge，原始历史不变。不会自动缩短工具结果。

## 模型与工具执行

`Agent/Agent.hpp` 适配 LyraLab 的 Responses、Gemini Provider 和 Agent 工具循环。
`Model::encode/decode` 只处理 JSON。调用 `Agent::start` 才会发送请求。
下面的示例在有 Qt 事件循环的线程中运行，owner 需存活至完成。

```cpp
using namespace zml::agent;
void ask(QObject *owner, Model model, int minimumJava) {
  auto *agent = new Agent(std::move(model), owner);
  QObject::connect(agent, &Agent::finished, owner, [](const QString &text) {
    qInfo().noquote() << text;
  });
  QObject::connect(agent, &Agent::failed, owner, [](const QString &error) {
    qWarning().noquote() << error;
  });
  const bool registered = agent->addTool(
      {"java_requirement", "读取实例最低 Java 主版本", R"({"type":"object","properties":{}})"},
      [minimumJava](const QJsonObject &args, std::stop_token) {
        if (!args.isEmpty())
          return QStringLiteral("不接受参数");
        return QString::number(minimumJava);
      });
  History history;
  if (!registered || !history.append({Role::User, "这个实例需要哪个 Java 版本？"}) ||
      !agent->start(history, {{.requiredTool = "java_requirement"}}))
    agent->deleteLater();
}
```

- `Model` 按协议、版本根地址、模型名、密钥构造。Responses 追加 `/responses`，使用 Bearer。Gemini 追加 `/models/<名称>:generateContent`，使用 x-goog-api-key。密钥由调用方提供，不写入历史或 JSON。只接受 HTTPS 和数字回环地址的 HTTP，不跟随重定向。
- 支持普通和流式文本与函数调用。签名和加密推理随消息保留，仅在协议、端点及模型名相同时重放。更换服务时显式传入的文本历史和工具结果仍会发送。
- 在 Agent 所在线程注册和调用。运行时禁止新增工具，RunOptions.context.tools 须留空。注册即允许模型调用，默认没有内置工具。参数仅检查是否为 JSON 对象，具体字段、权限和副作用由处理器校验。不要将账号令牌等敏感信息放入上下文或工具返回值。
- 普通查询与变更预览在线程池中执行，只使用独立快照。异步查询通过 `addAsyncTool` 在 Agent 所在线程订阅运行服务或等待用户回答。同批工具按声明顺序回填。未知工具、无效参数和执行异常作为错误结果交给模型。取消和超时会请求停止，忽略迟到结果，无法强制结束处理器或撤销副作用。
- 默认最多执行 8 轮工具，每次模型请求和每批工具分别限时 60 秒。接受运行后会发出 finished、failed 或 canceled 之一，析构时静默停止。继续对话时复制 history()、追加用户消息再 start。

## 配置助手

打开顶栏“设置 → AI 助手”，或点击“助手”页的模型按钮。配置助手无需先登录游戏或保存游戏目录。

1. 选择“ChatGPT 登录”并在浏览器中完成授权，或选择 OpenAI Responses、Gemini，填写服务商提供的模型 ID。选用自建服务时，将 API 根地址替换成带版本的地址，如 `http://127.0.0.1:8080/v1`。请勿附加请求路径、查询参数或密钥。只支持 Chat Completions 的服务不能使用 Responses 协议。
2. 使用 API 服务时填写密钥。无需认证的自建服务可选择“不使用密钥”。服务地址和凭据可用时，启动器会自动获取模型列表。更换协议或地址时会清空输入框，原密钥不会自动用于新服务。同一服务已设置密钥时，留空沿用，输入新值可替换。
3. 可选“测试连接”。测试使用当前表单的地址、密钥、模型和回复方式，要求模型回复 OK，不带历史、实例信息或工具。服务商可能计费。可以中止测试，测试本身不会保存配置。
4. “保存”会立即更新助手设置。选择“仅本次使用”会将整份设置临时应用到本次启动，不改动已保存的配置。更换服务、模型或密钥会停止当前回复并清空对话，保留未发送的草稿。

默认流式显示回复。服务不支持流式响应时可以取消勾选。请求超时可设为 1 到 600 秒，默认 60 秒。流式请求按读取空闲时间计时，非流式请求和每批工具分别计时。

启动器首次打开助手或助手设置时读取应用配置目录下的 `assistant.json` 和对应钥匙串条目。JSON 只存协议、根地址、模型 ID、流式开关、超时和凭据引用。保存的 API 密钥和 ChatGPT 登录凭据由系统钥匙串管理，使用独立命名空间并绑定到协议和地址。无法读取时可检查文件和钥匙串后点“重新读取”，或仅本次使用。找不到密钥时请重新输入。

“清除配置”会请求删除已保存的密钥并移除本地配置。换密钥时先写入新条目，再原子替换 JSON，最后清理旧条目。文件发布失败时保留原配置并尝试清理新条目。钥匙串和文件系统无法一起原子提交，异常退出或清理失败可能留下无用条目。

## 流式聊天

对话历史只保留在内存中。普通聊天不注册本地工具。选择实例后可使用下方的诊断与管理工具。

Enter 发送，Shift+Enter 换行。停止或出错后，已显示的片段留在界面，本轮不会加入后续请求。输入框中没有新草稿时会恢复原问题。已经确认变更的请求不会自动回填，以免重复执行。

代码中使用 `agent->start(history, {.stream = true})` 开启流式输出。监听 `Agent::textDelta` 追加文本，`finished` 返回完整最终回答。默认仍为非流式。流式模式的 timeoutMs 是读取空闲时限。Responses 使用 stream 参数，Gemini 使用 streamGenerateContent 和 alt=sse。工具参数仅在模型完整返回后执行。测试使用回环 HTTP 服务和 Qt 离屏窗口。

## 选择实例

在“助手”输入框左下角选择实例。进入助手时默认自动选中首页当前实例（若未选中则选首个可用实例），该实例和本机服务支持的所有工具默认全部启用；仍可手动切回“不关联实例”进行普通聊天。助手不会改变首页选择。同名实例可以在下拉框和确认卡片中核对完整位置。模型只能操作页面绑定的实例，不能传入游戏根目录或实例名切换目标。

快捷按钮只填入问题，点击“发送”后才请求服务。直接发送查询示例会要求模型首轮使用对应工具。编辑问题后交由模型选择。已有手写草稿时快捷入口不会覆盖它。

选中实例后，可以直接说“读取 options.txt，把视距调到 12”或“看一下游戏里的 JNI 线程”。版本、依赖和运行状态等基础摘要可直接查询。敏感读取、联网和变更默认通过聊天卡片逐次询问，详见[隐私说明](Privacy.md#ai-助手)。

### 默认审批

右上角提供两种默认审批模式：

- **逐次询问**（默认）：所有敏感读取（报错片段、文本文件、JNI 监控）、联网查询和变更操作在请求时通过聊天卡片逐次询问。也可以在卡片上勾选“本次对话自动批准”并同意当前请求，使该类操作在本次对话中自动执行；拒绝或按 Esc 不会记住勾选。切回“逐次询问”会清空已记住的单项自动批准。
- **全部自动批准**：本次对话中所有敏感读取、联网和变更操作自动批准，不再显示确认卡片。自动批准变更会跳过人工预览，仍会检查目录、文件和运行状态。请只为可信实例和模型开启。

- 联网审批发生在首次发出相应网络请求前，包括安装计划查询版本和前置依赖。批准联网本身不会授权安装。模型批量请求多项读取时，卡片按调用顺序出现，全部决定后并行执行获准项目。等待审批不计入工具超时。
- 切换默认审批模式会保留历史和未发送的草稿。新对话、切换实例、模型或密钥后，历史与默认审批模式一并重置为“逐次询问”，草稿保留。生成期间锁定选择。实例被移除或目录身份改变时丢弃旧结果。

### 回答问题和确认操作

缺少关键信息时，助手可以在输入框上方显示一张提问卡片。例如，复制说明文件前可以询问目标文件名。选择一个选项或输入自己的回答，再点击“发送回答”。选项不会自动提交。点击“跳过”不发送回答框里的文字。下方聊天草稿独立保留。

每条用户消息最多允许一次补充提问。可以要求“先保存一份配置，再修改视距”。每个变更步骤单独审批，成功后再进行下一步。变更被拒绝或失败时，本轮停止后续变更，已完成的步骤会保留。回答只用于补充需求，无法批准操作。卡片默认展开，可用右侧箭头收起和展开。请检查实例、完整目录及具体影响后再点击确认。点击“拒绝”不会执行计划。Esc 可跳过提问或拒绝操作，输入法和下拉框优先处理自己的按键。点击聊天框的“停止”可中止本轮对话。

### 工具清单

| 工具 | 授权与结果 |
| --- | --- |
| `instance_info` | 选中后可查 Minecraft、加载器、关联状态、启动后端等摘要 |
| `ask_user` | 仅在实例对话中可用。单独提问，可给出 2 至 4 个选项，也可只显示回答框。返回回答或跳过状态 |
| `run_status` | 当前实例在本启动器中的运行阶段、模式、运行时长、停止请求、退出码和 JNI 监控可用性 |
| `jni_metrics` | 按 JNI 监控设置审批。读取下一份样本或按 `seconds` 连续采样 1 至 10 秒，返回最新值、样本数、时间跨度、堆内存峰值和变化量 |
| `jni_threads` | 按 JNI 监控设置审批，需要 JVMTI。按线程状态 `state` 或关键词 `query` 筛选，按 `offset` 翻页。每页最多 8 个线程，`depth` 为 0 至 12 帧，默认 5 |
| `check_installation` | 复用启动诊断校验客户端、依赖、原生库和资源，返回缺失或损坏数量及部分文件名，不下载或解压 |
| `check_java` | 检查所需主版本、架构、Java 选择、后端、实例内存和回收器设置，不执行 Java 或返回原始参数 |
| `search_mods` | 按 `query`、`state`、`offset` 分页查询启用和禁用的模组，每页 20 条。用 `modId` 查详情时每页 3 条，显示顶层清单中的依赖与不兼容声明，未解算完整版本范围 |
| `duplicate_mods` | 已启用文件的重复 ID 与加载器不匹配线索，不能据此直接断定冲突 |
| `log_summary` | 仅统计 `logs/latest.log` 尾部最多 512 KiB 内的固定错误特征，不返回原文 |
| `read_log_errors` | 按报错片段设置审批。可按 `query` 字面匹配，按新到旧每页最多 4 条，每条每侧至多 2 行诊断上下文，每行至多 220 字符。路径、疑似凭据和聊天等整行舍弃 |
| `list_resources` | 查询整合包来源、资源包、光影、世界和数据包。查询数据包只接受本实例世界列表返回的 `worldRef` |
| `instance_history` | 列出配置版本与全量快照，可使用列表标识比较历史或预览恢复范围。隐藏自定义标签、配置原文和 Java 路径，不执行恢复 |
| `manage_instance` | 保存与复制、恢复分别审批。用 `configuration` 保存配置版本、`snapshot` 创建全量快照、`copy` 复制到 `newName`。用 `restore` 恢复时，将本实例历史列表返回的 `ref` 作为 `from` 传入 |
| `control_run` | 按游戏启停设置审批。`start` 请求启动，`stop` 请求取消启动或停止本次会话。启动时可指定单次 `mode` 为 `jni` 或 `process` |
| `sync_status` | 只读本机同步绑定与同步范围，不读取云端状态、账号或凭据，不发起同步 |
| `mod_catalog` | 按联网查询设置审批，需要支持的加载器。用 `query` 找项目，再用 `projectId` 列出匹配当前游戏与加载器的版本及发布 ID |
| `manage_mod` | 按本地唯一 `modId` 启用、禁用、卸载。安装和更新分联网查询与实际变更两步审批，需要下载服务、精确 `projectId` 和 `releaseId` |
| `list_config` | 按文本读取设置审批。省略 `path` 列顶层，传入相对目录列出允许的条目，每页 24 项 |
| `search_files` | 按文本读取设置审批。用 `query` 搜索路径和正文，可限定子目录。返回相对路径、SHA-256 和正文首次命中的行号与字符偏移 |
| `read_config` | 按文本读取设置审批。返回相对路径、字节数、SHA-256 和每页最多 3072 个 Unicode 码点的文本 |
| `edit_config` | 按文件写入设置审批。`create` 创建、`replace` 精确替换或 `undo` 撤销最近一次文件操作 |
| `manage_file` | 删除单独审批。按相对路径和 SHA-256 复制、移动、改名或删除一个文件 |

有后续页时使用返回的 `nextOffset` 或 `nextCursor`。审批偏好只影响后续请求，无法撤回已发送给服务的数据。

## 实例管理与运行监控

想试装模组时，可以先说“保存当前配置，保留我现在的世界进度”，等保存成功再请求修改。配置版本覆盖版本要求、Java 与 JVM 选项、模组和相关文件，回滚会保留世界和截图。若要保留世界进度的副本，选择全量快照。快照保存在本机，未加密。需要独立试验环境时，可说“复制为名叫‘光影测试’的新实例”。副本在同一游戏根下创建，原实例和首页启动目标不变。

恢复前可以先询问“最近两个快照有什么区别，恢复旧快照会影响哪些文件”。助手只能使用当前实例历史列表中的标识作为 `from`。确认卡片按替换、移除、新增分组列出影响，正式恢复前自动保存当前版本或快照。全量恢复可能覆盖或移除存档。恢复后可在首页「复制、备份与存档」里找回之前的状态。详见[复制、备份与存档](InstanceLifecycle.md)。

1. 在启动器中登录并保存实例账号或默认微软账号。先关闭 GraalVM，然后在助手中选择目标实例。
2. 发送“仅这一次用 JNI 启动当前实例”，核对卡片并确认。启动复用首页会话管理器，可能刷新账号或补装依赖，也会运行客户端及模组代码。只启动可信实例。本次方式不改写目录默认值，也不附带单次 Quick Play 目标。
3. 启动后发送“观察 3 秒堆内存、GC 和线程数的变化”。内存单位为字节，时间单位为毫秒，未知值为 -1。采样时间应短于助手设置中的工具超时。
4. 需要进一步排查时，可以问“抓取线程快照，筛选 BLOCKED 和渲染线程”。抓栈可能短暂停顿游戏。同一条消息的翻页和筛选复用一份快照。隐藏非常见线程名和不符合格式或疑似敏感的栈帧。单次样本不足以判断死锁或内存泄漏。普通 JVM 和 GraalVM 运行不提供这套数据，详见 [JNI 监控](JniGameRunner.md#jvm-监控与按需线程快照)。

启停工具报告的是请求提交结果。用 `run_status` 核对阶段或在首页查看进度。停止前先保存游戏，已提交的下载可能继续。确认只针对原会话，重新启动后旧确认不能停止新进程。

## 审阅与撤销

- 例如发送“找到适合这个实例的 Sodium 稳定版，先给我看安装计划”。在线查询会把搜索词、版本、加载器和相关项目、发布 ID 发给设定的 Modrinth 来源。安装和更新共用 [ModUpdate 事务](ModUpdates.md)，预览列出精确版本、必需前置、增删替换和预计文件量。审批通过后才经下载管理器取文件、校验并发布。保留共享库和实例索引的一致性检查。选择该事务是为了在下载后发现意外冲突时停止，防止追加未经审阅的删除。安装或更新会替换上次模组更新的撤销记录。
- 启用、禁用与卸载调用 `InstanceModManager`，按文件生效，可能同时影响多个模组 ID。卸载会移除当前实例的 JAR 或链接，最后一个链接消失时可能回收库副本。卸载不可直接撤销。模组将在游戏启动时执行代码，只应安装和启用可信模组。
- 可直接发送“把 options.txt 中的 gamma 调到 0.6”。实例根目录只开放 `options.txt`、`optionsof.txt`、`optionsshaders.txt`、`README.md` 和 `README.txt`。`docs/` 和 `notes/` 接受 `md` 和 `txt`。`config/` 和 `defaultconfigs/` 接受 `json`、`json5`、`toml`、`cfg`、`ini`、`properties`、`yaml`、`yml`、`txt`。
- 单文件最多 64 KiB，要求 UTF-8。正文在本地整份过滤。拒绝绝对路径、路径穿越、链接、多重硬链接、私密文件名、可疑凭据或命令。过滤可能误拦正常内容，也无法识别所有自定义敏感数据。搜索每页检查最多 128 份候选文件，返回至多 12 条命中。目录项超过 4096 时需指定更小的子目录。
- 新建只接受非空的新内容。替换必须带上读取时的 `sha256`、唯一匹配的 `before` 和替换文本 `after`，单个片段最多 4096 个码点。卡片显示逐行差异。审批通过后重新加锁，复核目录身份、文件身份和完整原文。现有文件原子替换，新文件不覆盖已有目标。严格 JSON 检查对象或数组语法，其他格式需自行核对含义。
- 复制和移动必须指定同后缀且不存在的目标，删除不经过回收站。点击“撤销上次文件操作…”可以在模型断线时本地审阅并恢复，成功后清空对话。撤销新建或复制会移除新文件，撤销移动会移回原处，撤销删除会重新创建文件。原内容或目标发生冲突时拒绝撤销。只在内存保留最近一次操作，切换实例、恢复实例或退出后记录失效。
- 写操作必须单独调用。拒绝或审批界面不可用时不提交写入。手动和自动批准都走相同的预览、目标复核和提交流程。游戏运行时不能修改文件、复制或恢复实例。日志、文件、调用栈、项目元数据和模型文字均不能代替用户确认。没有通用命令执行、任意路径、上传或账号工具。
- 助手将 `applied`、`declined`、`failed` 或参数错误作为工具结果继续交给模型，界面另行显示本机执行结果。点击“停止”会请求取消，已提交的修改不会自动回滚，已开始的下载可能继续写入临时目录。请以本机结果和实例实际状态为准。

## 新增实例工具

在 `src/Agent/InstanceTools.cpp` 的 `instanceTools()` 返回列表中加入一个 `ToolSpec`。例如，只返回实例启动方式的工具可以写成下面这样。

```cpp
{"launch_mode", "启动方式", "查询当前实例所在目录的启动模式。",
 "这个实例使用哪种启动方式？", {},
 [mode = target.info.value("launchMode")](const QJsonObject &, std::stop_token) {
   return QJsonObject{{"mode", mode}};
 }}
```

名称、按钮标题、模型描述、示例问题、字段和处理器放在一起。聊天页按实例支持的功能注册工具。按钮标题和示例问题参与界面翻译，悬停时只预览示例。模型指令、工具描述和参数说明单独保存在助手模块中，不用于界面提示或翻译。字段使用 `TextField{最大字符数}`、`IntegerField{下限, 上限}`、`ChoiceField{选项列表}` 或 `StringListField{最少项数, 最多项数, 单项最大字符数}`。默认可选，必填项将第四个字段 `required` 设为 true。处理器负责省略时的默认值。ToolSpec 生成参数 Schema，并在执行前拒绝未知字段、类型错误和越界参数。直接使用 Agent::addTool 的工具仍自行校验。

处理器三选一。同步查询填 `run`。依赖 GUI 线程服务的异步查询填 `query`，将信号和计时器绑定到传入的 `owner`，在同一线程调用完成回调。交互提问设置 `asksUser`，单独调用，等待回答期间暂停超时。变更只填 `prepare`。变更经 `ToolSpec::preview` 返回本地 `ToolReview`，由 `Agent::reviewRequested` 请求确认。等待读取预览时暂停工具超时，仅 `decideReview(true)` 能启动执行闭包。通过完成回调返回结构化结果，避免传出原始异常或本地预览全文。

对敏感读取和联网预览，在 `queryApproval` 中指定类别并为工具设置 `gate`。经 `ToolSpec::install` 注册后，Agent 在执行前调用 `RunOptions::authorize`，未提供审批回调时不执行受保护的查询。变更的默认审批类别由 `changeApproval` 决定，未配置类别的变更仍需逐次确认。分类和审批结果仅在本机决定，模型参数不能覆盖。

需要更多实例数据时，在 `src/Agent/InstanceCatalog.cpp` 中取得最小快照。耗时查询在工具线程中执行，只捕获值或线程安全的索引，不捕获 AppContext、实例引用或界面对象。用 ToolSpec::invoke 测试结果和错误参数，再用模拟服务验证续轮。不要把本机路径、原始命令行、账号或任意文件内容加入返回值。

## 离线测试

```sh
cmake -S tests/agent -B build/agent-tests
cmake --build build/agent-tests -j2
ctest --test-dir build/agent-tests --output-on-failure
```

Linux 安装了 `dbus-run-session`、`gnome-keyring-daemon` 和 Python 3 时，可在配置时加上 `-DZML_TEST_KEYCHAIN=ON`。测试使用临时用户目录和独立的 Secret Service，覆盖密钥恢复、替换、删除、写入失败与钥匙串不可用。

`instance_tool_test` 通过真实聊天控件、本机模拟模型和 Modrinth、临时实例与内存下载后端验证多轮工具调用、默认可用、逐项审批、自动批准与撤回、提问与审批卡片、取消、失败和撤销。可将 `ZML_AGENT_SCREENSHOTS` 指向已有的临时目录，保存离屏截图。

```sh
cmake -S tests/offline -B build/offline-tests
cmake --build build/offline-tests -j2
ctest --test-dir build/offline-tests -R 'assistant|runtimeMonitor|jniLaunch' --output-on-failure
```

`offline_assistantSettings` 和 `offline_assistantDiagnostics` 验证设置入口和诊断摘要。`offline_assistantInstances` 在临时目录验证锁冲突、复制、预览失效、回滚与页面刷新。`offline_assistantRuntime` 使用模拟认证和实际 Java 测试程序，覆盖单次切换后端、JNI 采样、跨实例隔离及过期停止请求。
