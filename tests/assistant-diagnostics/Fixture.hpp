#pragma once

#include "../../src/Agent/InstanceDiagnostics_p.hpp"
#include "../../src/Agent/InstanceLogs_p.hpp"
#include "../agent/Server.hpp"
#include <QDateTime>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTimer>

namespace crash_test {
using namespace zml::agent;

inline const QString report =
    "crash-reports/crash-2025-02-18_10.20.30-client.txt";
inline const QByteArray header = "---- Minecraft Crash Report ----\n";
inline const QByteArray answer =
    R"({"status":"completed","output":[{"type":"message","content":[{"type":"output_text","text":"finished"}]}]})";
inline const qint64 stamp =
    QDateTime(QDate(2025, 2, 18), QTime(10, 20, 30)).toMSecsSinceEpoch();

inline bool put(const QDir &root, const QString &relative,
                const QByteArray &data, qint64 time = stamp) {
  QFile file(root.filePath(relative));
  return root.mkpath(QFileInfo(file).absolutePath()) &&
         file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
         file.write(data) == data.size() && file.flush() &&
         file.setFileTime(QDateTime::fromMSecsSinceEpoch(time),
                          QFileDevice::FileModificationTime);
}

inline DiagnosticRun failedRun() {
  return {QUuid::createUuid(),
          412365,
          stamp - 10000,
          {{"phase", "Idle"},
           {"active", false},
           {"failed", true},
           {"processStarted", true},
           {"stopRequested", false},
           {"exitCode", 1},
           {"mode", "jni"},
           {"elapsedMs", 20000},
           {"jniMonitorActive", false},
           {"error", "NEVER_SEND"},
           {"runtimeArgs", "NEVER_SEND"}}};
}

inline InstanceTarget targetFor(const QDir &game) {
  InstanceTarget target;
  target.name = "synthetic";
  target.directory = game.absolutePath();
  target.identity =
      directoryIdentity(QFileInfo(target.directory).filesystemFilePath())
          .value();
  target.info = {
      {"minecraft", "1.21.1"},
      {"versionLoaded", true},
      {"loaders", QJsonObject{{"Fabric", "0.16.3"}, {"NEVER_SEND", "1"}}},
      {"path", "NEVER_SEND"}};
  return target;
}

inline ToolSpec diagnostic(const InstanceTarget &target,
                           DiagnosticRunSource current = {}) {
  QList<ToolSpec> specs;
  zml::agent::detail::addCrashDiagnostics(specs, target, std::move(current));
  return specs.value(0);
}

inline QJsonObject query(const ToolSpec &tool, const QJsonObject &args = {},
                         std::stop_token token = {}) {
  QJsonObject result;
  bool completed = false;
  QEventLoop loop;
  tool.invokeAsync(&loop, args, token, [&](QJsonObject value) {
    completed = true;
    result = value;
    loop.quit();
  });
  QTimer::singleShot(8000, &loop, &QEventLoop::quit);
  if (!completed)
    loop.exec();
  return completed ? result : QJsonObject{{"testTimeout", true}};
}

inline QByteArray call(const QString &tool = "diagnose_crash",
                       const QJsonObject &args = {}) {
  const auto json =
      QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact));
  QJsonObject step{{"type", "function_call"},
                   {"call_id", "unit-" + tool},
                   {"name", tool},
                   {"arguments", json}};
  return QJsonDocument(
             QJsonObject{{"status", "completed"}, {"output", QJsonArray{step}}})
      .toJson();
}

inline QJsonObject output(const Server &server) {
  if (server.requests.isEmpty())
    return {};
  const auto items = server.requests.last().value("input").toArray();
  if (items.isEmpty())
    return {};
  return QJsonDocument::fromJson(
             items.last().toObject().value("output").toString().toUtf8())
      .object();
}

inline QByteArray compact(const QJsonObject &obj) {
  return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}
} // namespace crash_test
