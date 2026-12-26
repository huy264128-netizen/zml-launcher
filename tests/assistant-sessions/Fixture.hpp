#pragma once
#include "Agent/ChatSessions.hpp"
#include "Agent/InstanceTools.hpp"
#include <QFile>
#include <QTemporaryDir>

namespace session_fixture {
using namespace zml::agent;
inline Model model() {
  return {Protocol::Responses,
          QUrl("https://model.invalid/v1"),
          "demo",
          "not-a-real-k",
          "short-refresh",
          "fake-member",
          0,
          "fake-label"};
}
inline InstanceTarget instance(const QDir &dir) {
  InstanceTarget target;
  target.directory = dir.absolutePath();
  target.name = dir.dirName();
  target.minecraft = "1.21";
  target.identity =
      directoryIdentity(QFileInfo(target.directory).filesystemFilePath())
          .value();
  return target;
}
inline QString path(const QTemporaryDir &dir) {
  return dir.filePath("assistant-sessions.json");
}
inline QByteArray read(const QTemporaryDir &dir) {
  QFile file(path(dir));
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
inline bool write(const QTemporaryDir &dir, const QByteArray &data) {
  QFile file(path(dir));
  return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}
inline bool turn(ChatSessions &store, const QString &question,
                 const QString &answer) {
  History history;
  return history.append({Role::User, question}) &&
         store.begin(store.selectedId(), history.messages().last(), model()) &&
         history.append({Role::Assistant, answer}) &&
         store.finish(store.selectedId(), history, model()).has_value();
}
} // namespace session_fixture
