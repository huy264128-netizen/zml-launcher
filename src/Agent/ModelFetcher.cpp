#include "Agent/ModelFetcher.hpp"
#include "Agent/ChatGptAuth.hpp"
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSet>
#include <QUrlQuery>
#include <algorithm>

namespace zml::agent {
namespace {
QString fetchError(int status, QNetworkReply::NetworkError error) {
  if (status == 401 || status == 403)
    return QObject::tr("凭据无效或无权获取模型列表 (HTTP %1)").arg(status);
  if (status == 404)
    return QObject::tr("该服务未提供模型列表接口 (HTTP 404)");
  if (status == 429)
    return QObject::tr("模型列表请求受限 (HTTP 429)");
  if (status >= 300 && status < 400)
    return QObject::tr("模型列表接口返回重定向 (HTTP %1)").arg(status);
  if (error == QNetworkReply::SslHandshakeFailedError)
    return QObject::tr("无法建立安全连接");
  if (!status)
    return QObject::tr("无法连接模型列表接口");
  return QObject::tr("获取模型列表失败 (HTTP %1)").arg(status);
}
} // namespace

ModelFetcher::ModelFetcher(QObject *parent) : QObject(parent) {}

ModelFetcher::~ModelFetcher() { stopInternal(); }

QStringList ModelFetcher::parseModels(Protocol protocol,
                                      const QByteArray &payload,
                                      QString *nextPageToken) {
  if (nextPageToken)
    nextPageToken->clear();
  const auto doc = QJsonDocument::fromJson(payload);
  if (!doc.isObject())
    return {};
  const auto root = doc.object();
  QStringList result;
  QSet<QString> seen;

  const auto addUnique = [&](const QString &id) {
    const auto trimmed = id.trimmed();
    if (!trimmed.isEmpty() && !seen.contains(trimmed)) {
      seen.insert(trimmed);
      result.append(trimmed);
    }
  };

  if (protocol == Protocol::Gemini) {
    if (nextPageToken)
      *nextPageToken =
          root[QStringLiteral("nextPageToken")].toString().trimmed();
    const auto models = root[QStringLiteral("models")].toArray();
    for (const auto &entry : models) {
      const auto obj = entry.toObject();
      const auto methods =
          obj[QStringLiteral("supportedGenerationMethods")].toArray();
      if (!methods.isEmpty()) {
        bool supportsGenerate = false;
        for (const auto &m : methods) {
          if (m.toString() == QStringLiteral("generateContent")) {
            supportsGenerate = true;
            break;
          }
        }
        if (!supportsGenerate)
          continue;
      }
      auto id = obj[QStringLiteral("name")].toString().trimmed();
      if (id.startsWith(QStringLiteral("models/")))
        id.remove(0, 7);
      addUnique(id);
    }
    std::ranges::sort(result);
    return result;
  }

  if (protocol == Protocol::ChatGpt) {
    const auto models = root.contains(QStringLiteral("models"))
                            ? root[QStringLiteral("models")].toArray()
                            : root[QStringLiteral("data")].toArray();
    for (const auto &entry : models) {
      const auto obj = entry.toObject();
      if (obj.contains(QStringLiteral("supported_in_api")) &&
          !obj[QStringLiteral("supported_in_api")].toBool())
        continue;
      auto id = obj[QStringLiteral("slug")].toString().trimmed();
      if (id.isEmpty())
        id = obj[QStringLiteral("id")].toString().trimmed();
      addUnique(id);
    }
    return result;
  }

  // OpenAI Responses / OpenAI-compatible
  const auto items = root.contains(QStringLiteral("data"))
                         ? root[QStringLiteral("data")].toArray()
                         : root[QStringLiteral("models")].toArray();
  for (const auto &entry : items) {
    const auto obj = entry.toObject();
    auto id = obj[QStringLiteral("id")].toString().trimmed();
    if (id.isEmpty())
      id = obj[QStringLiteral("slug")].toString().trimmed();
    if (id.isEmpty())
      id = obj[QStringLiteral("name")].toString().trimmed();
    addUnique(id);
  }
  std::ranges::sort(result);
  return result;
}

bool ModelFetcher::fetch(Model model) {
  stopInternal();
  model.baseUrl = model.normalizedBaseUrl();
  if (!model.validateService() || !model.modelsEndpoint().isValid())
    return false;
  if (model.protocol == Protocol::ChatGpt && model.apiKey.isEmpty() &&
      model.refreshToken.isEmpty())
    return false;

  current = std::move(model);
  collected.clear();
  pageCount = 0;
  running = true;

  if (current.protocol == Protocol::ChatGpt && !current.refreshToken.isEmpty() &&
      (current.apiKey.isEmpty() ||
       (current.tokenExpiresAt > 0 &&
        QDateTime::currentSecsSinceEpoch() + 60 >= current.tokenExpiresAt))) {
    refresher = new ChatGptAuth(this);
    connect(refresher, &ChatGptAuth::authenticated, this,
            [this](const ChatGptTokens &tokens) {
              if (refresher)
                refresher.data()->deleteLater();
              refresher = nullptr;
              if (!running)
                return;
              current.apiKey = tokens.accessToken;
              if (!tokens.refreshToken.isEmpty())
                current.refreshToken = tokens.refreshToken;
              if (!tokens.accountId.isEmpty())
                current.accountId = tokens.accountId;
              if (tokens.expiresAt > 0)
                current.tokenExpiresAt = tokens.expiresAt;
              if (!tokens.email.isEmpty())
                current.accountLabel = tokens.email;
              emit tokenRefreshed(current);
              sendRequest();
            });
    connect(refresher, &ChatGptAuth::failed, this, [this](const QString &err) {
      if (refresher)
        refresher.data()->deleteLater();
      refresher = nullptr;
      if (!running)
        return;
      if (!current.apiKey.isEmpty()) {
        sendRequest();
        return;
      }
      stopInternal();
      emit failed(err);
    });
    refresher->refresh(current.refreshToken);
    return true;
  }

  sendRequest();
  return true;
}

void ModelFetcher::sendRequest(const QString &pageToken) {
  QUrl url = current.modelsEndpoint();
  if (!pageToken.isEmpty()) {
    QUrlQuery query(url);
    query.addQueryItem(QStringLiteral("pageToken"), pageToken);
    url.setQuery(query);
  }
  QNetworkRequest http(url);
  http.setTransferTimeout(10000);
  http.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                    QNetworkRequest::ManualRedirectPolicy);
  http.setAttribute(QNetworkRequest::CookieLoadControlAttribute,
                    QNetworkRequest::Manual);
  http.setAttribute(QNetworkRequest::CookieSaveControlAttribute,
                    QNetworkRequest::Manual);
  http.setRawHeader("Accept", "application/json");
  if (!current.apiKey.isEmpty()) {
    if (current.protocol == Protocol::Gemini)
      http.setRawHeader("x-goog-api-key", current.apiKey);
    else
      http.setRawHeader("Authorization", "Bearer " + current.apiKey);
  }
  if (current.protocol == Protocol::ChatGpt) {
    if (!current.accountId.isEmpty())
      http.setRawHeader("ChatGPT-Account-ID", current.accountId.toUtf8());
    http.setRawHeader("originator", "codex_cli_rs");
  }

  ++pageCount;
  reply = network.get(http);
  connect(reply, &QNetworkReply::finished, this, [this, r = reply.data()] {
    if (!running || reply != r)
      return;
    reply = nullptr;
    r->deleteLater();
    const int status =
        r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (r->error() != QNetworkReply::NoError || status < 200 || status >= 300) {
      stopInternal();
      emit failed(fetchError(status, r->error()));
      return;
    }
    QString nextToken;
    const auto pageModels =
        parseModels(current.protocol, r->readAll(), &nextToken);
    for (const auto &m : pageModels)
      if (!collected.contains(m))
        collected.append(m);
    if (current.protocol == Protocol::Gemini && !nextToken.isEmpty() &&
        pageCount < 3) {
      sendRequest(nextToken);
      return;
    }
    if (current.protocol != Protocol::ChatGpt)
      std::ranges::sort(collected);
    auto out = std::move(collected);
    stopInternal();
    emit fetched(out);
  });
}

void ModelFetcher::cancel() { stopInternal(); }

void ModelFetcher::stopInternal() {
  running = false;
  collected.clear();
  pageCount = 0;
  if (refresher) {
    refresher->disconnect(this);
    refresher->cancel();
    refresher->deleteLater();
    refresher = nullptr;
  }
  if (reply) {
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
    reply = nullptr;
  }
}

} // namespace zml::agent
