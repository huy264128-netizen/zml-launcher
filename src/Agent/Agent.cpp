#include "Agent/Agent.hpp"
#include "Agent/Stream.hpp"
#include <QFutureWatcher>
#include <QJsonDocument>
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
    return QStringLiteral("服务拒绝访问 (HTTP %1)，请核对密钥和模型权限。").arg(status);
  if (status == 404)
    return QStringLiteral("未找到接口或模型 (HTTP 404)，请核对协议、根地址和模型 ID。");
  if (status == 429)
    return QStringLiteral("请求受限 (HTTP 429)，请检查额度或稍后重试。");
  if (status >= 300 && status < 400)
    return QStringLiteral("服务要求重定向 (HTTP %1)，请直接填写可信的目标地址。").arg(status);
  if (error == QNetworkReply::SslHandshakeFailedError)
    return QStringLiteral("无法建立安全连接，请检查服务证书和系统时间。");
  if (!status)
    return QStringLiteral("无法连接服务 (Qt %1)，请检查地址、端口和网络。").arg(int(error));
  return QStringLiteral("模型请求失败 (HTTP %1, Qt %2)").arg(status).arg(int(error));
}
} // namespace

Agent::Agent(Model model, QObject *parent)
    : QObject(parent), model(std::move(model)) {
  timer.setSingleShot(true);
  connect(&timer, &QTimer::timeout, this,
          [this] { fail(QStringLiteral("模型或工具执行超时")); });
}

Agent::~Agent() { stop(); }

bool Agent::addTool(ToolDefinition definition, Tool handler) {
  if (running || !handler || definition.name.trimmed().isEmpty() ||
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
      result = toolError(QStringLiteral("执行中止，结果未知"));
    const bool paired =
        current.append({Role::Tool, result, {}, calls.at(i).id});
    Q_ASSERT(paired);
  }
  calls.clear();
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
  auto request = current.buildContext(options.context);
  if (!request) {
    switch (request.error()) {
    case ContextError::TooLarge:
      return fail(QStringLiteral("模型上下文超限"));
    case ContextError::PendingTools:
      return fail(QStringLiteral("工具调用尚未完成"));
    case ContextError::UnknownTool:
      return fail(QStringLiteral("指定的工具未注册"));
    }
  }
  if (auto valid = model.validate(); !valid)
    return fail(valid.error());
  auto url = model.endpoint(options.stream);
  auto body = model.encode(*request);
  if (!body)
    return fail(body.error());
  std::shared_ptr<Stream> stream;
  if (options.stream) {
    stream = std::make_shared<Stream>(model.protocol);
    if (model.protocol == Protocol::Responses)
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
    if (model.protocol == Protocol::Responses)
      http.setRawHeader("Authorization", "Bearer " + model.apiKey);
    else
      http.setRawHeader("x-goog-api-key", model.apiKey);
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
      if (!delta->isEmpty())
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
      if (!delta->isEmpty()) {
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
  if (!current.append(message))
    return fail(QStringLiteral("模型消息无效"));
  if (message.calls.isEmpty()) {
    stop();
    emit finished(message.text);
    return;
  }
  calls = message.calls;
  outputs.resize(calls.size());
  if (options.maxToolRounds-- <= 0)
    return fail(QStringLiteral("超过工具轮次上限"));
  remaining = calls.size();
  timer.start(options.timeoutMs);
  const auto token = source.get_token();
  QStringList names;
  for (const auto &call : std::as_const(calls))
    if (handlers.contains(call.name) && !names.contains(call.name))
      names.append(call.name);
  if (!names.isEmpty())
    emit toolsStarted(names);
  if (token.stop_requested())
    return;
  for (qsizetype i = 0; i < calls.size(); ++i) {
    const auto call = calls.at(i);
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this,
            [this, watcher, i, token] {
              watcher->deleteLater();
              if (token.stop_requested())
                return;
              auto result = watcher->result();
              outputs[i] = result.isNull() ? QStringLiteral("") : result;
              if (--remaining)
                return;
              timer.stop();
              // 按模型声明顺序追加，完成顺序与历史无关。
              finishBatch();
              generate();
            });
    watcher->setFuture(
        QtConcurrent::run([token, call, handler = handlers.value(call.name)] {
          if (!handler)
            return toolError(QStringLiteral("工具未注册"));
          auto args = QJsonDocument::fromJson(call.arguments.toUtf8());
          if (!args.isObject())
            return toolError(QStringLiteral("工具参数必须是 JSON 对象"));
          if (token.stop_requested())
            return QString{};
          try {
            return handler(args.object(), token);
          } catch (...) {
            return toolError(QStringLiteral("工具执行异常"));
          }
        }));
  }
}
} // namespace zml::agent
