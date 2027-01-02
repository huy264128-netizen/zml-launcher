#include "Agent/Agent.hpp"
#include "Agent/ChatGptAuth.hpp"
#include "Agent/Stream.hpp"
#include <QCoreApplication>
#include <QDateTime>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QMetaMethod>
#include <QNetworkReply>
#include <QSignalBlocker>
#include <QtConcurrentRun>
#include <algorithm>

namespace zml::agent {
namespace {
QString jsonText(const QJsonObject &value) {
  return QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Compact));
}

bool isControl(const QString &name) {
  return name == "monitor" || name == "wait" || name == "yield";
}

void appendControls(QList<ToolDefinition> &tools) {
  const auto handle = QStringLiteral(
      R"({"type":"object","properties":{"id":{"type":"string","minLength":1,"maxLength":64}},"required":["id"],"additionalProperties":false})");
  tools.append(
      {"monitor",
       QStringLiteral("用 task_id 查看本轮查询状态，不等待、不领取结果。"),
       handle});
  tools.append(
      {"wait",
       QStringLiteral("等待并领取指定 task_id 的查询结果。每项只能领取一次。"),
       handle});
  tools.append(
      {"yield",
       QStringLiteral("按完成顺序一次领取全部就绪结果。没有就绪结果时等待下一项"
                      "，有待领取结果时先领取再变更。"),
       QStringLiteral(
           R"({"type":"object","properties":{},"additionalProperties":false})")});
}

QString toolError(const QString &error) { return jsonText({{"error", error}}); }

// 不显示响应正文、请求头或带凭据的服务端错误描述。
QString requestError(int status, QNetworkReply::NetworkError error) {
  if (status == 401 || status == 403)
    return QCoreApplication::translate("Agent", "服务拒绝访问 (HTTP %1)，请核对密钥和模型权限。")
        .arg(status);
  if (status == 404)
    return QCoreApplication::translate("Agent",
        "未找到接口或模型 (HTTP 404)，请核对协议、根地址和模型 ID。");
  if (status == 429)
    return QCoreApplication::translate("Agent", "请求受限 (HTTP 429)，请检查额度或稍后重试。");
  if (status >= 300 && status < 400)
    return QCoreApplication::translate("Agent",
               "服务要求重定向 (HTTP %1)，请直接填写可信的目标地址。")
        .arg(status);
  if (error == QNetworkReply::SslHandshakeFailedError)
    return QCoreApplication::translate("Agent", "无法建立安全连接，请检查服务证书和系统时间。");
  if (!status)
    return QCoreApplication::translate("Agent", "无法连接服务 (Qt %1)，请检查地址、端口和网络。")
        .arg(int(error));
  return QCoreApplication::translate("Agent", "模型请求失败 (HTTP %1, Qt %2)")
      .arg(status)
      .arg(int(error));
}
} // namespace

Agent::Agent(Model model, QObject *parent)
    : QObject(parent), model(std::move(model)) {
  timer.setSingleShot(true);
  connect(&timer, &QTimer::timeout, this,
          [this] { fail(QCoreApplication::translate("Agent", "模型或工具执行超时")); });
}

void Agent::setRefreshPool(ChatGptRefreshPool &pool) {
  if (refreshPool)
    disconnect(refreshPool, &ChatGptRefreshPool::rotated, this, nullptr);
  refreshPool = &pool;
  // 执行工具期间，设置页也可能已完成续期。下一次生成不能再用旧快照。
  connect(&pool, &ChatGptRefreshPool::rotated, this,
          [this](const QByteArray &previous, const ChatGptTokens &tokens) {
            if (model.protocol == Protocol::ChatGpt && model.refreshToken == previous)
              tokens.applyTo(model);
          });
}

Agent::~Agent() {
  const QSignalBlocker blocker(this);
  stop();
}

bool Agent::addTool(ToolDefinition definition, Tool handler, ToolGate gate) {
  return addHandler(std::move(definition),
                    {std::move(handler), {}, {}, false, std::move(gate)});
}

bool Agent::addAsyncTool(ToolDefinition definition, AsyncTool handler,
                         bool asksUser, ToolGate gate) {
  return addHandler(std::move(definition),
                    {{}, {}, std::move(handler), asksUser, std::move(gate)});
}

bool Agent::addReviewedTool(ToolDefinition definition, ReviewTool handler,
                            ToolGate gate) {
  return addHandler(std::move(definition),
                    {{}, std::move(handler), {}, false, std::move(gate)});
}

bool Agent::addTaskAlias(const QString &name) {
  auto handler = handlers.value(name);
  if (!handler.query || handler.asksUser || !handler.original.isEmpty())
    return false;
  auto alias = *std::ranges::find(definitions, name, &ToolDefinition::name);
  alias.name += "_async";
  if (alias.name.size() > 64)
    return false;
  alias.description +=
      QStringLiteral(" 后台查询，沿用原审批。submitted "
                     "只表示已提交，须在本轮结束前用 wait 或 yield 领取结果。");
  handler.original = name;
  if (!addHandler(std::move(alias), std::move(handler)))
    return false;
  taskControls = true;
  return true;
}

bool Agent::addHandler(ToolDefinition definition, Handler handler) {
  if (phase != State::Idle || isControl(definition.name) ||
      (!handler.read && !handler.prepare && !handler.query) ||
      definition.name.trimmed().isEmpty() ||
      handlers.contains(definition.name) ||
      !QJsonDocument::fromJson(definition.parametersSchema.toUtf8()).isObject())
    return false;
  handlers.insert(definition.name, std::move(handler));
  definitions.append(std::move(definition));
  return true;
}

bool Agent::start(History input, RunOptions opts) {
  if (phase != State::Idle || opts.timeoutMs <= 0 || opts.maxToolRounds < 0 ||
      !opts.context.tools.isEmpty())
    return false;
  const auto &messages = input.messages();
  // 旧历史或状态快照不构成执行请求。提交过变更的用户轮不得直接重放。
  if (messages.isEmpty() || messages.last().role != Role::User ||
      messages.last().id == lastApprovedInput)
    return false;
  if (opts.sessionId.isNull())
    opts.sessionId =
        std::ranges::find(messages, Role::User, &Message::role)->id;
  inputId = messages.last().id;
  tasks = TaskResultStore(opts.sessionId);
  submittedChanges.clear();
  phase = State::Generating;
  changesStopped = false;
  asked = false;
  current = std::move(input);
  options = std::move(opts);
  options.context.tools = definitions;
  if (taskControls)
    appendControls(options.context.tools);
  source = std::stop_source{};
  QTimer::singleShot(0, this, [this, token = source.get_token()] {
    if (!token.stop_requested())
      generate();
  });
  return true;
}

void Agent::stop(bool canceled) {
  if (phase == State::Idle || phase == State::Stopping)
    return;
  const bool applying = phase == State::Applying;
  phase = State::Stopping;
  timer.stop();
  source.request_stop();
  const auto pending = tasks.close(canceled);
  for (auto &task : background) {
    task.stop.request_stop();
    if (task.owner)
      task.owner->deleteLater();
  }
  background.clear();
  for (const auto &request : std::as_const(pendingQueries))
    if (request)
      request->deleteLater();
  pendingQueries.clear();
  review.reset();
  if (authRefresher) {
    authRefresher->disconnect(this);
    authRefresher->cancel();
    authRefresher->deleteLater();
    authRefresher = nullptr;
  }
  if (reply) {
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
    reply = nullptr;
  }
  for (const auto &key : pending)
    emit toolCallChanged(key.messageId, key.callId, key.tool,
                         canceled ? "canceled" : "interrupted", key.taskId);
  for (qsizetype i = 0; i < calls.size(); ++i) {
    if (!outputs.at(i).isNull())
      continue;
    const auto status = canceled && !applying ? QStringLiteral("canceled")
                                              : QStringLiteral("interrupted");
    outputs[i] = jsonText({{"status", status},
                           {"completed", false},
                           {"error", QCoreApplication::translate(
                                         "Agent", "执行中止，结果未知")}});
    report(i, status, reviewTask ? reviewTask->taskId : QString{});
  }
  finishBatch();
  phase = State::Idle;
}

void Agent::finishBatch() {
  // 已提交到历史的调用必须全部配对，包括取消和超时。
  for (qsizetype i = 0; i < calls.size(); ++i) {
    const auto &result = outputs.at(i);
    Q_ASSERT(!result.isNull());
    const bool paired =
        current.append({Role::Tool, result, {}, calls.at(i).id});
    Q_ASSERT(paired);
  }
  calls.clear();
  arguments.clear();
  outputs.clear();
  reviewTask.reset();
  batchId = QUuid{};
}

void Agent::cancel() {
  if (phase == State::Idle || phase == State::Stopping)
    return;
  stop(true);
  emit canceled();
}

void Agent::fail(const QString &reason) {
  if (phase == State::Idle || phase == State::Stopping)
    return;
  stop();
  emit failed(reason);
}

void Agent::generate() {
  phase = State::Generating;
  if (options.stillSelected && !options.stillSelected())
    return cancel();
  if (model.protocol == Protocol::ChatGpt && !model.refreshToken.isEmpty() &&
      model.tokenExpiresAt > 0 &&
      QDateTime::currentSecsSinceEpoch() + 60 >= model.tokenExpiresAt) {
    authRefresher = new ChatGptAuth(this);
    connect(authRefresher, &ChatGptAuth::authenticated, this,
            [this](const ChatGptTokens &tokens) {
              if (authRefresher)
                authRefresher.data()->deleteLater();
              authRefresher = nullptr;
              if (phase != State::Generating)
                return;
              tokens.applyTo(model);
              sendGenerateRequest();
            });
    connect(authRefresher, &ChatGptAuth::failed, this,
            [this](const QString &err) {
              if (authRefresher)
                authRefresher.data()->deleteLater();
              authRefresher = nullptr;
              if (phase != State::Generating)
                return;
              fail(err);
            });
    timer.start(options.timeoutMs);
    authRefresher->refresh(model.refreshToken, refreshPool);
    return;
  }
  sendGenerateRequest();
}

void Agent::sendGenerateRequest() {
  if (options.stillSelected && !options.stillSelected())
    return cancel();
  auto request = current.buildContext(options.context);
  if (!request) {
    switch (request.error()) {
    case ContextError::TooLarge:
      return fail(QCoreApplication::translate(
                      "Agent", "对话超过模型可处理的长度（当前窗口为 %1 token）。"
                               "请缩短消息、新建对话，或调整窗口和输出预留。")
                      .arg(options.context.window));
    case ContextError::PendingTools:
      return fail(QCoreApplication::translate("Agent", "工具调用尚未完成"));
    case ContextError::UnknownTool:
      return fail(QCoreApplication::translate("Agent", "指定的工具未注册"));
    }
  }
  if (auto valid = model.validate(); !valid)
    return fail(valid.error());
  const bool responses = model.protocol != Protocol::Gemini;
  const bool chatgpt = model.protocol == Protocol::ChatGpt;
  const bool wireStream = options.stream || model.capabilities().requiresStream;
  auto url = model.endpoint(wireStream);
  auto body = model.encode(*request, options.reasoningEffort);
  if (!body)
    return fail(body.error());
  std::shared_ptr<Stream> stream;
  if (wireStream) {
    stream = std::make_shared<Stream>(model.protocol);
    if (responses)
      (*body)["stream"] = true;
    else
      url.setQuery("alt=sse");
  }
  QNetworkRequest http(url);
  if (stream)
    http.setRawHeader("Accept", "text/event-stream");
  http.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                    QNetworkRequest::ManualRedirectPolicy);
  http.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
  if (!model.apiKey.isEmpty()) {
    if (responses)
      http.setRawHeader("Authorization", "Bearer " + model.apiKey);
    else
      http.setRawHeader("x-goog-api-key", model.apiKey);
  }
  if (chatgpt) {
    if (!model.accountId.isEmpty())
      http.setRawHeader("ChatGPT-Account-ID", model.accountId.toUtf8());
    http.setRawHeader("OpenAI-Beta", "responses=experimental");
    http.setRawHeader("originator", "codex_cli_rs");
  }
  timer.start(options.timeoutMs);
  reply =
      network.post(http, QJsonDocument(*body).toJson(QJsonDocument::Compact));
  if (stream) {
    connect(reply, &QNetworkReply::readyRead, this, [this, stream] {
      const int status =
          reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      if (status < 200 || status >= 300)
        return;
      timer.start(options.timeoutMs);
      auto delta = stream->feed(reply->readAll());
      if (!delta)
        return fail(delta.error());
      if (options.stream && !delta->isEmpty())
        emit textDelta(*delta);
    });
  }
  connect(reply, &QNetworkReply::finished, this, [this, stream] {
    timer.stop();
    auto *response = reply.data();
    reply = nullptr;
    response->deleteLater();
    const auto status =
        response->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if ((status == 400 || status == 422) && !options.reasoningEffort.isEmpty())
      return fail(
          QCoreApplication::translate(
              "Agent", "服务拒绝了请求参数 (HTTP "
                       "%1)。请检查模型设置，或将思考强度改为默认后重试。")
              .arg(status));
    if (response->error() != QNetworkReply::NoError || status < 200 ||
        status >= 300)
      return fail(requestError(status, response->error()));
    const auto bytes = response->readAll();
    if (stream) {
      auto delta = stream->feed(bytes, true);
      if (!delta)
        return fail(delta.error());
      if (options.stream && !delta->isEmpty()) {
        auto token = source.get_token();
        emit textDelta(*delta);
        if (token.stop_requested())
          return;
      }
    }
    auto output = model.decode(
        stream ? stream->response() : QJsonDocument::fromJson(bytes).object());
    if (!output)
      return fail(output.error());
    accept(std::move(*output));
  });
}

void Agent::accept(Message message) {
  if (options.stillSelected && !options.stillSelected())
    return cancel();
  if (message.calls.size() > 16)
    return fail(QCoreApplication::translate("Agent", "单轮工具请求过多，请缩小问题范围。"));
  if (!current.append(message))
    return fail(QCoreApplication::translate("Agent", "模型消息无效"));
  if (message.calls.isEmpty()) {
    stop();
    emit finished(message.text);
    return;
  }
  calls = message.calls;
  outputs.resize(calls.size());
  batchId = current.messages().last().id;
  phase = State::Authorizing;
  for (qsizetype i = 0; i < calls.size(); ++i)
    if (!report(i, "declared"))
      return;
  if (options.maxToolRounds-- <= 0)
    return fail(QCoreApplication::translate("Agent", "超过工具轮次上限"));
  arguments.resize(calls.size());
  authorizeNext(0);
}

bool Agent::report(qsizetype index, const QString &status, QString taskId) {
  // 槽可以同步取消，信号的参数不能引用随后被清空的批次。
  const auto token = source.get_token();
  const auto message = batchId;
  const auto call = calls.at(index);
  emit toolCallChanged(message, call.id, call.name, status, taskId);
  return !token.stop_requested();
}

// 同批请求逐个核对。全部决定之后才开始计时并并行执行，避免多个卡片互相
// 覆盖，也避免用户阅读第二张卡片时第一项查询已经超时。
void Agent::authorizeNext(qsizetype index) {
  if (options.stillSelected && !options.stillSelected())
    return cancel();
  for (auto i = index; i < calls.size(); ++i) {
    const auto call = calls.at(i);
    auto &out = outputs[i];
    const auto handler = handlers.constFind(call.name);
    if (taskControls && isControl(call.name)) {
      const auto doc = call.arguments.size() <= 32768
                           ? QJsonDocument::fromJson(call.arguments.toUtf8())
                           : QJsonDocument{};
      if (doc.isObject())
        arguments[i] = doc.object();
      else
        out = toolError("invalid_arguments");
      continue;
    }
    if (handler == handlers.cend()) {
      out = toolError(QCoreApplication::translate("Agent", "工具未注册"));
      continue;
    }
    if ((handler->prepare || handler->asksUser) && changesStopped) {
      out = toolError(
          QStringLiteral("上一步变更未获批准或未完成，请停止后续变更。"));
      continue;
    }
    if ((handler->prepare || handler->asksUser) && tasks.hasPending()) {
      out = toolError(
          QStringLiteral("请先用 wait 或 yield 领取本轮全部后台查询结果。"));
      continue;
    }
    if (handler->prepare && calls.size() != 1) {
      out = toolError(
          QStringLiteral("变更须逐个单独调用，等待上一步的执行结果。"));
      continue;
    }
    if (handler->asksUser && (calls.size() != 1 || asked)) {
      out = toolError(
          QStringLiteral("每条用户消息最多补充提问一次，请单独调用。"));
      continue;
    }
    // 只有这一步实际完成，才允许基于新状态继续申请下一步变更。
    if (handler->prepare)
      changesStopped = true;
    if (call.arguments.size() > 32768) {
      out = toolError(QCoreApplication::translate("Agent", "工具参数过长"));
      continue;
    }
    const auto parsed = QJsonDocument::fromJson(call.arguments.toUtf8());
    if (!parsed.isObject()) {
      out = toolError(QCoreApplication::translate("Agent", "工具参数必须是 JSON 对象"));
      continue;
    }
    const auto args = arguments[i] = parsed.object();
    if (handler->prepare &&
        std::ranges::any_of(submittedChanges, [&](qsizetype pos) {
          const auto &previous = current.messages().at(pos).calls.first();
          // 调用 ID 只在同一条助手消息里唯一。换 ID 或调整 JSON
          // 排版也不能重放。
          return previous.name == call.name &&
                 QJsonDocument::fromJson(previous.arguments.toUtf8())
                         .object() == args;
        })) {
      out =
          toolError(QStringLiteral("此变更已提交，不得重试。请核对实例状态。"));
      continue;
    }
    try {
      if (!handler->gate || !handler->gate(args))
        continue;
    } catch (...) {
      out = toolError(QCoreApplication::translate("Agent", "无法核对审批范围，未执行。"));
      continue;
    }
    if (!options.authorize) {
      out = toolError(QCoreApplication::translate("Agent", "没有可用的用户确认界面，未执行。"));
      continue;
    }
    const auto original =
        handler->original.isEmpty() ? call.name : handler->original;
    if (!report(i, "authorizing"))
      return;
    auto decide = [self = QPointer<Agent>(this), token = source.get_token(), i,
                   answered = std::make_shared<bool>(false)](bool allowed) {
      if (!self || token.stop_requested() || std::exchange(*answered, true))
        return;
      if (!allowed)
        self->outputs[i] =
            QStringLiteral(R"({"status":"declined","changed":false})");
      self->authorizeNext(i + 1);
    };
    try {
      auto authorize = options.authorize;
      authorize(original, args, decide);
    } catch (...) {
      decide(false);
    }
    return;
  }
  runBatch();
}

void Agent::runBatch() {
  phase = State::Dispatching;
  QStringList names;
  for (qsizetype i = 0; i < calls.size(); ++i) {
    if (!outputs.at(i).isNull()) {
      const auto value =
          QJsonDocument::fromJson(outputs.at(i).toUtf8()).object();
      if (!report(i, TaskResultStore::outcome(value)))
        return;
      continue;
    }
    auto name = calls.at(i).name;
    if (isControl(name))
      continue;
    const auto &original = handlers.constFind(name)->original;
    if (!original.isEmpty())
      name = original;
    if (!names.contains(name))
      names.append(name);
  }
  const auto token = source.get_token();
  timer.start(options.timeoutMs);
  if (!names.isEmpty())
    emit toolsStarted(names);
  if (token.stop_requested())
    return;
  for (qsizetype i = 0; i < calls.size(); ++i) {
    if (!outputs.at(i).isNull() || isControl(calls.at(i).name))
      continue;
    const auto handler = handlers.value(calls.at(i).name);
    if (handler.original.isEmpty() && !report(i, "running"))
      return;
    if (options.stillSelected && !options.stillSelected())
      return cancel();
    if (!handler.original.isEmpty()) {
      startTask(i, handler.query);
      if (token.stop_requested())
        return;
      continue;
    }
    if (handler.query) {
      const auto args = arguments.at(i);
      startQuery(i, args);
      if (token.stop_requested())
        return;
      continue;
    }
    using Result = std::variant<QString, ToolReview>;
    auto *watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcher<Result>::finished, this,
            [this, watcher, i, token] {
              watcher->deleteLater();
              if (token.stop_requested())
                return;
              auto result = watcher->result();
              if (auto *plan = std::get_if<ToolReview>(&result))
                return requestReview(std::move(*plan));
              completeTool(i, std::get<QString>(std::move(result)));
            });
    watcher->setFuture(
        QtConcurrent::run([token, handler, args = arguments.at(i)]() -> Result {
          if (token.stop_requested())
            return QString{};
          try {
            if (handler.read)
              return handler.read(args, token);
            auto plan = handler.prepare(args, token);
            if (!plan)
              return QString::fromUtf8(
                  QJsonDocument(plan.error()).toJson(QJsonDocument::Compact));
            return std::move(*plan);
          } catch (...) {
            return toolError(QCoreApplication::translate("Agent", "工具执行异常"));
          }
        }));
  }
  advanceBatch();
}

void Agent::startQuery(qsizetype index, const QJsonObject &args) {
  if (options.stillSelected && !options.stillSelected())
    return cancel();
  const auto handler = handlers.value(calls.at(index).name);
  if (handler.asksUser) {
    asked = true;
    timer.stop(); // 和审批一样，用户可自行决定阅读时间，也可随时停止本轮。
  }
  auto *request = new QObject(this);
  pendingQueries.append(request);
  const auto token = source.get_token();
  auto done = [this, guard = QPointer<QObject>(request), token,
               index](QJsonObject result) {
    if (token.stop_requested() || !guard || !pendingQueries.removeOne(guard))
      return;
    guard->deleteLater();
    auto json = QJsonDocument(result).toJson(QJsonDocument::Compact);
    completeTool(index,
                 json.size() <= TaskResultStore::maxResultBytes
                     ? QString::fromUtf8(json)
                     : toolError(QCoreApplication::translate("Agent", "结果过大，请缩小查询范围。")));
  };
  try {
    handler.query(request, args, token, done);
  } catch (...) {
    done({{"error", QCoreApplication::translate("Agent", "无法完成本次查询。")}});
  }
}

void Agent::startTask(qsizetype index, const AsyncTool &query) {
  const auto call = calls.at(index);
  auto key = tasks.begin(batchId, call.id, call.name,
                         TaskResultStore::Kind::Query, call.localId);
  if (!key)
    return completeTool(index, toolError("task_limit_or_invalid_identity"));
  auto *owner = new QTimer(this);
  owner->setSingleShot(true);
  Background task{*key, owner, {}};
  const auto token = task.stop.get_token();
  background.insert(key->taskId, task);
  auto done = [self = QPointer<Agent>(this), key = *key,
               token](QJsonObject value) {
    if (self && !token.stop_requested())
      self->endTask(key, std::move(value));
  };
  connect(owner, &QTimer::timeout, this,
          [done] { done({{"error", "task_timeout"}}); });
  connect(owner, &QObject::destroyed, this,
          [done] { done({{"error", "task_owner_gone"}}); });
  owner->start(options.timeoutMs);
  QJsonObject receipt{{"status", "submitted"},
                      {"completed", false},
                      {"tool", call.name},
                      {"task_id", key->taskId}};
  if (!call.localId)
    receipt["call_id"] = call.id;
  outputs[index] = jsonText(receipt);
  if (!report(index, "submitted", key->taskId) || token.stop_requested())
    return;
  if (options.stillSelected && !options.stillSelected())
    return cancel();
  const auto args = arguments.at(index);
  try {
    query(owner, args, token, done);
  } catch (...) {
    done({{"error", "task_failed"}});
  }
}

bool Agent::cancelTask(const QString &taskId) {
  if (phase == State::Stopping || !background.contains(taskId))
    return false;
  const auto key = background.value(taskId).key;
  endTask(key, {{"status", "canceled"}});
  return true;
}

void Agent::endTask(const TaskIdentity &key, QJsonObject value) {
  if (phase == State::Stopping || !background.contains(key.taskId))
    return;
  if (options.stillSelected && !options.stillSelected())
    return cancel();
  const auto status = tasks.finish(key, value);
  if (status.isEmpty())
    return;
  const auto token = source.get_token();
  auto task = background.take(key.taskId);
  if (task.owner) {
    task.owner->stop();
    task.owner->deleteLater();
  }
  if (status == "canceled" || status == "failed")
    task.stop.request_stop();
  if (token.stop_requested())
    return;
  // 先收齐本次事件循环已就绪的结果。旧批次的唤醒不能推进新批次。
  if (!batchId.isNull())
    QTimer::singleShot(0, this, [this, token, id = batchId] {
      if (!token.stop_requested() && batchId == id &&
          (phase == State::Yielding || phase == State::WaitingTools))
        advanceBatch();
    });
  emit toolCallChanged(key.messageId, key.callId, key.tool, status, key.taskId);
}

void Agent::completeTool(qsizetype index, QString result) {
  if (options.stillSelected && !options.stillSelected())
    return cancel();
  outputs[index] = result.isNull() ? QStringLiteral("") : result;
  const auto value = QJsonDocument::fromJson(result.toUtf8()).object();
  // 进度槽可能同步交付同批另一个结果，内层回调已经推进到下一轮。
  const auto id = batchId;
  if (report(index, TaskResultStore::outcome(value)) && id == batchId &&
      phase != State::Dispatching)
    advanceBatch();
}

void Agent::advanceBatch() {
  if (options.stillSelected && !options.stillSelected())
    return cancel();
  const bool justStarted = phase == State::Dispatching;
  phase = State::Dispatching;
  // 先建立本批全部任务，再按声明顺序解析控制调用。同步回调也只填已有槽位。
  bool waiting = false;
  for (qsizetype i = 0; i < calls.size(); ++i) {
    const auto name = calls.at(i).name;
    if (!outputs.at(i).isNull() || !isControl(name))
      continue;
    auto value = tasks.resolve(name, arguments.at(i));
    if (!value) {
      waiting = true;
      if (justStarted && !report(i, "waiting"))
        return;
      continue;
    }
    outputs[i] = jsonText(*value);
    if (!report(i, TaskResultStore::outcome(*value)))
      return;
  }
  for (qsizetype i = 0; i < calls.size(); ++i) {
    if (outputs.at(i).isNull() && !isControl(calls.at(i).name)) {
      phase = State::WaitingTools;
      return;
    }
  }
  timer.stop(); // 每个后台查询另有自己的截止时间，等待不重置它。
  if (waiting) {
    phase = State::Yielding;
    return;
  }
  finishBatch();
  generate();
}

void Agent::requestReview(ToolReview plan) {
  if (options.stillSelected && !options.stillSelected())
    return cancel();
  timer.stop(); // 不把等待用户阅读预览的时间算入工具超时。
  if (!plan.apply ||
      !isSignalConnected(QMetaMethod::fromSignal(&Agent::reviewRequested)))
    return completeTool(
        0, toolError(QCoreApplication::translate("Agent", "没有可用的用户确认界面，未执行。")));
  const auto name = calls.first().name;
  const auto args = arguments.first();
  reviewTask = tasks.begin(batchId, calls.first().id, name,
                           TaskResultStore::Kind::Change);
  if (!reviewTask)
    return completeTool(0, toolError("invalid_task_identity"));
  phase = State::WaitingReview;
  if (!report(0, "review", reviewTask->taskId))
    return;
  review = plan;
  emit reviewRequested(plan.title, plan.details, plan.confirm, name, args);
}

ApprovalReply Agent::reviewReply() {
  if (!review || !reviewTask)
    return {};
  return [self = QPointer<Agent>(this), key = *reviewTask,
          token = source.get_token()](bool approved) {
    if (self && !token.stop_requested() && self->reviewTask == key)
      self->decideReview(approved);
  };
}

void Agent::decideReview(bool approved) {
  if (phase != State::WaitingReview || !review || !reviewTask)
    return;
  auto plan = std::move(*review);
  review.reset();
  if (options.stillSelected && !options.stillSelected())
    return cancel();
  const auto token = source.get_token();
  const auto key = *reviewTask;
  auto done = [self = QPointer<Agent>(this), token, key](QJsonObject value) {
    if (!self || token.stop_requested() || self->reviewTask != key)
      return;
    if (self->options.stillSelected && !self->options.stillSelected())
      return self->cancel();
    const auto status = self->tasks.finish(key, value);
    if (status.isEmpty())
      return;
    self->changesStopped = status != "completed";
    // 原始回执留给本机界面。模型不能把“请求已接受”当作服务已完成。
    auto wire = value;
    if (status == "submitted") {
      wire["status"] = status;
      wire["completed"] = false;
    }
    self->outputs[0] = jsonText(wire);
    emit self->reviewFinished(value);
    if (self && !token.stop_requested() && self->report(0, status, key.taskId))
      self->advanceBatch();
  };
  if (!approved)
    return done({{"status", "declined"}, {"changed", false}});
  if (!tasks.applying(key))
    return;
  phase = State::Applying;
  if (!report(0, "applying", key.taskId))
    return;
  if (options.stillSelected && !options.stillSelected())
    return cancel();
  lastApprovedInput = inputId;
  submittedChanges.append(current.messages().size() - 1);
  timer.start(options.timeoutMs);
  try {
    plan.apply(this, token, done);
  } catch (...) {
    done({{"status", "failed"}, {"error", QCoreApplication::translate("Agent", "无法执行操作。请检查实例是否正在使用或已被移动。")}});
  }
}
} // namespace zml::agent
