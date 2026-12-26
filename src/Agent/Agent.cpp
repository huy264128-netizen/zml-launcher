#include "Agent/Agent.hpp"
#include "Agent/ChatGptAuth.hpp"
#include "Agent/Stream.hpp"
#include <QCoreApplication>
#include <QDateTime>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QMetaMethod>
#include <QNetworkReply>
#include <QtConcurrentRun>

namespace zml::agent {
namespace {
QString toolError(const QString &error) {
  return QString::fromUtf8(QJsonDocument(QJsonObject{{"error", error}})
                               .toJson(QJsonDocument::Compact));
}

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

Agent::~Agent() { stop(); }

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

bool Agent::addHandler(ToolDefinition definition, Handler handler) {
  if (running || (!handler.read && !handler.prepare && !handler.query) ||
      definition.name.trimmed().isEmpty() ||
      handlers.contains(definition.name) ||
      !QJsonDocument::fromJson(definition.parametersSchema.toUtf8()).isObject())
    return false;
  handlers.insert(definition.name, std::move(handler));
  definitions.append(std::move(definition));
  return true;
}

bool Agent::start(History input, RunOptions opts) {
  if (running || opts.timeoutMs <= 0 || opts.maxToolRounds < 0 ||
      !opts.context.tools.isEmpty())
    return false;
  running = true;
  changesStopped = false;
  asked = false;
  current = std::move(input);
  options = std::move(opts);
  options.context.tools = definitions;
  source = std::stop_source{};
  QTimer::singleShot(0, this, [this, token = source.get_token()] {
    if (!token.stop_requested())
      generate();
  });
  return true;
}

void Agent::stop() {
  timer.stop();
  source.request_stop();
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
  finishBatch();
  running = false;
}

void Agent::finishBatch() {
  // 已提交到历史的调用必须全部配对，包括取消和超时。
  for (qsizetype i = 0; i < calls.size(); ++i) {
    auto result = outputs.at(i);
    if (result.isNull())
      result = toolError(QCoreApplication::translate("Agent", "执行中止，结果未知"));
    const bool paired =
        current.append({Role::Tool, result, {}, calls.at(i).id});
    Q_ASSERT(paired);
  }
  calls.clear();
  arguments.clear();
  outputs.clear();
}

void Agent::cancel() {
  if (!running)
    return;
  stop();
  emit canceled();
}

void Agent::fail(const QString &reason) {
  stop();
  emit failed(reason);
}

void Agent::generate() {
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
              if (!running)
                return;
              model.apiKey = tokens.accessToken;
              if (!tokens.refreshToken.isEmpty())
                model.refreshToken = tokens.refreshToken;
              if (!tokens.accountId.isEmpty())
                model.accountId = tokens.accountId;
              if (tokens.expiresAt > 0)
                model.tokenExpiresAt = tokens.expiresAt;
              if (!tokens.email.isEmpty())
                model.accountLabel = tokens.email;
              sendGenerateRequest();
            });
    connect(authRefresher, &ChatGptAuth::failed, this,
            [this](const QString &err) {
              if (authRefresher)
                authRefresher.data()->deleteLater();
              authRefresher = nullptr;
              if (!running)
                return;
              fail(err);
            });
    timer.start(options.timeoutMs);
    authRefresher->refresh(model.refreshToken);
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
      return fail(QCoreApplication::translate("Agent", "模型上下文超限"));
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
  const bool wireStream = options.stream || chatgpt;
  auto url = model.endpoint(wireStream);
  auto body = model.encode(*request);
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
  if (options.maxToolRounds-- <= 0)
    return fail(QCoreApplication::translate("Agent", "超过工具轮次上限"));
  arguments.resize(calls.size());
  authorizeNext(0);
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
    if (handler == handlers.cend()) {
      out = toolError(QCoreApplication::translate("Agent", "工具未注册"));
      continue;
    }
    if ((handler->prepare || handler->asksUser) && changesStopped) {
      out = toolError(
          QStringLiteral("上一步变更未获批准或未完成，请停止后续变更。"));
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
    // 只有这一步实际提交成功，才允许基于新状态继续申请下一步变更。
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
      authorize(call.name, args, decide);
    } catch (...) {
      decide(false);
    }
    return;
  }
  runBatch();
}

void Agent::runBatch() {
  QStringList names;
  remaining = 0;
  for (qsizetype i = 0; i < calls.size(); ++i) {
    if (!outputs.at(i).isNull())
      continue;
    ++remaining;
    const auto &name = calls.at(i).name;
    if (!names.contains(name))
      names.append(name);
  }
  if (!remaining) {
    finishBatch();
    return generate();
  }
  const auto token = source.get_token();
  timer.start(options.timeoutMs);
  emit toolsStarted(names);
  if (token.stop_requested())
    return;
  for (qsizetype i = 0; i < calls.size(); ++i) {
    if (!outputs.at(i).isNull())
      continue;
    const auto handler = handlers.value(calls.at(i).name);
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
                 json.size() <= 24 * 1024
                     ? QString::fromUtf8(json)
                     : toolError(QCoreApplication::translate("Agent", "结果过大，请缩小查询范围。")));
  };
  try {
    handler.query(request, args, token, done);
  } catch (...) {
    done({{"error", QCoreApplication::translate("Agent", "无法完成本次查询。")}});
  }
}

void Agent::completeTool(qsizetype index, QString result) {
  outputs[index] = result.isNull() ? QStringLiteral("") : result;
  if (--remaining)
    return;
  timer.stop();
  // 按模型声明顺序追加，完成顺序与历史无关。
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
  review = plan;
  const auto name = calls.first().name;
  const auto args = arguments.first();
  emit reviewRequested(plan.title, plan.details, plan.confirm, name, args);
}

void Agent::decideReview(bool approved) {
  if (!running || !review)
    return;
  auto plan = std::move(*review);
  review.reset();
  if (options.stillSelected && !options.stillSelected())
    return cancel();
  const auto token = source.get_token();
  auto done = [self = QPointer<Agent>(this), token,
               completed = std::make_shared<bool>(false)](QJsonObject value) {
    if (!self || token.stop_requested() || std::exchange(*completed, true))
      return;
    self->changesStopped = value["status"] != "applied";
    emit self->reviewFinished(value);
    if (self && !token.stop_requested())
      self->completeTool(0, QString::fromUtf8(QJsonDocument(value).toJson(
                                QJsonDocument::Compact)));
  };
  if (!approved)
    return done({{"status", "declined"}, {"changed", false}});
  timer.start(options.timeoutMs);
  try {
    plan.apply(this, token, done);
  } catch (...) {
    done({{"status", "failed"}, {"error", QCoreApplication::translate("Agent", "无法提交操作，请检查实例状态。")}});
  }
}
} // namespace zml::agent
