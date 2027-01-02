#pragma once

#include "Agent/Model.hpp"
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QStringList>

class QNetworkReply;

namespace zml::agent {

class ChatGptAuth;
class ChatGptRefreshPool;

class ModelFetcher final : public QObject {
  Q_OBJECT
public:
  explicit ModelFetcher(QObject *parent = nullptr);
  ~ModelFetcher() override;
  void setRefreshPool(ChatGptRefreshPool &pool);

  [[nodiscard]] bool busy() const { return running; }
  // 自动获取该服务商当前可用的模型列表；条件不足时返回 false。
  bool fetch(Model model);
  void cancel();

  static QStringList parseModels(Protocol protocol, const QByteArray &payload,
                                 QString *nextPageToken = nullptr);

signals:
  // 成功解析的空目录也发 fetched。无法获取或识别目录时只发 failed。
  void fetched(const QStringList &models);
  void tokenRefreshed(const zml::agent::Model &updated);
  void failed(const QString &reason);

private:
  void sendRequest(const QString &pageToken = {});
  void stopInternal();

  QNetworkAccessManager network;
  QPointer<QNetworkReply> reply;
  QPointer<ChatGptRefreshPool> refreshPool;
  QPointer<ChatGptAuth> refresher;
  Model current;
  QStringList collected;
  int pageCount = 0;
  bool running = false;
};

} // namespace zml::agent
