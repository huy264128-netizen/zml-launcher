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

- `Model` 按协议、版本根地址、模型名、密钥构造。Responses 追加 `/responses`，使用 Bearer。Gemini 追加 `/models/<名称>:generateContent`，使用 x-goog-api-key。密钥由调用方提供，不写入历史或配置。只接受 HTTPS 和数字回环地址的 HTTP，不跟随重定向。
- 支持普通和流式文本与函数调用。签名和加密推理随消息保留，仅在协议、端点及模型名相同时重放。更换服务时显式传入的文本历史和工具结果仍会发送。
- 在 Agent 所在线程注册和调用。运行时禁止新增工具，RunOptions.context.tools 须留空。注册即允许模型调用，默认没有内置工具。参数仅检查是否为 JSON 对象，具体字段、权限和副作用由处理器校验。不要将账号令牌等敏感信息放入上下文或工具返回值。
- 同批工具在线程池并发执行，按声明顺序回填。未知工具、无效参数和执行异常作为错误结果交给模型。工具须持有独立快照，不能直接操作 GUI。取消和超时会请求停止，忽略迟到结果，无法强制结束处理器或撤销副作用。
- 默认最多执行 8 轮工具，每次模型请求和每批工具分别限时 60 秒。接受运行后会发出 finished、failed 或 canceled 之一，析构时静默停止。继续对话时复制 history()、追加用户消息再 start。

## 流式聊天

在启动器顶部打开“助手”，点击“选择模型”，填写协议、带版本的 API 根地址、模型 ID 和密钥。地址或协议变化时会清空密钥输入框。模型设置和对话仅保留在内存中。切换模型或服务会开启新对话。普通聊天不注册本地工具。选择实例后可使用下方的只读查询。

Enter 发送，Shift+Enter 换行。停止或出错后，已显示的片段留在界面，本轮不会加入后续请求。输入框中没有新草稿时会恢复原问题。

代码中使用 `agent->start(history, {.stream = true})` 开启流式输出。监听 `Agent::textDelta` 追加文本，`finished` 返回完整最终回答。默认仍为非流式。流式模式的 timeoutMs 是读取空闲时限。Responses 使用 stream 参数，Gemini 使用 streamGenerateContent 和 alt=sse。工具参数仅在模型完整返回后执行。测试使用回环 HTTP 服务和 Qt 离屏窗口。

## 选择实例

聊天输入框左下角默认为普通聊天。选择实例后，快捷按钮会填入示例问题，点击发送才会请求模型。保留原问题时首轮指定对应工具，编辑问题后由模型选择工具。已有草稿时按钮不会覆盖它。实例选择只影响助手，不修改首页的启动目标。切换实例会清空当前会话并保留未发送的草稿。

同名实例按游戏目录区分。发送前重新取得目标快照，生成时锁定选择。实例被移除后回到普通聊天。模型无法指定实例路径。选中实例时，模型可调用以下只读工具，返回的结果会随对话发给模型服务。

| 工具 | 返回内容 |
| --- | --- |
| `instance_info` | 实例名称、Minecraft 版本、加载器、版本关联和启动模式 |
| `check_java` | 最低 Java 主版本、架构及手动或自动选择的兼容性，不执行 Java |
| `search_mods` | 按名称或 ID 搜索当前模组索引，可用 query 和 offset，每页 20 条 |
| `duplicate_mods` | 多个文件声明的同一 ID 和版本，最多展示 30 个 ID，重复不一定是冲突 |
| `log_summary` | 固定读取 logs/latest.log 末尾最多 512 KiB，仅报告预定义错误特征的出现次数，不返回日志原文 |

## 新增实例工具

在 `src/Agent/InstanceTools.cpp` 的 `instanceTools()` 返回列表中加入一个 `ToolSpec`。例如，只返回实例启动方式的工具可以写成下面这样。

```cpp
{"launch_mode", "启动方式", "查询当前实例所在目录的启动模式。",
 "这个实例使用哪种启动方式？", {},
 [mode = target.info.value("launchMode")](const QJsonObject &, std::stop_token) {
   return QJsonObject{{"mode", mode}};
 }}
```

名称、按钮标题、模型描述、示例问题、字段和处理器放在一起。聊天页自动创建按钮并按当前实例注册。字段使用 `TextField{最大字符数}` 或 `IntegerField{下限, 上限}`，均可省略。处理器负责省略时的默认值。ToolSpec 生成参数 Schema，并在执行前拒绝未知字段、类型错误和越界参数。直接使用 Agent::addTool 的工具仍自行校验。

需要更多实例数据时，在 `src/Agent/InstanceCatalog.cpp` 中取得最小快照。耗时查询在工具线程中执行，只捕获值或线程安全的索引，不捕获 AppContext、实例引用或界面对象。用 ToolSpec::invoke 测试结果和错误参数，再用模拟服务验证续轮。不要把本机路径、原始命令行、账号或任意文件内容加入返回值。

## 离线测试

```sh
cmake -S tests/agent -B build/agent-tests
cmake --build build/agent-tests -j2
ctest --test-dir build/agent-tests --output-on-failure
```
