#pragma once
#include "../agent/Server.hpp"
#include "Agent/ToolSpec.hpp"
#include <QJsonArray>
#include <QNetworkProxy>

namespace {
using namespace zml::agent;

const auto answer = QByteArrayLiteral(
    R"({"status":"completed","output":[{"type":"message","content":[{"type":"output_text","text":"done"}]}]})");

QJsonObject call(const QString &name, const QString &id,
                 const QJsonObject &args = {}) {
  return {{"type", "function_call"},
          {"name", name},
          {"call_id", id},
          {"arguments", QString::fromUtf8(QJsonDocument(args).toJson(
                            QJsonDocument::Compact))}};
}

QByteArray batch(const QJsonArray &items) {
  return QJsonDocument(QJsonObject{{"status", "completed"}, {"output", items}})
      .toJson(QJsonDocument::Compact);
}

QJsonObject output(const Server &server, const QString &id) {
  const auto input = server.requests.last()["input"].toArray();
  for (qsizetype i = input.size(); i > 0; --i) {
    auto item = input.at(i - 1).toObject();
    if (item["type"] == "function_call_output" && item["call_id"] == id)
      return QJsonDocument::fromJson(item["output"].toString().toUtf8())
          .object();
  }
  return {};
}

struct Scheduler {
  struct Pending {
    QPointer<QObject> owner;
    std::stop_token token;
    ToolCompletion done;
  };
  QList<Pending> pending;
  AsyncTool sample() {
    return [this](QObject *owner, const QJsonObject &, std::stop_token token,
                  ToolCompletion done) {
      pending.append({owner, token, std::move(done)});
    };
  }
};
} // namespace
