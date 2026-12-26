#pragma once
#include <QDir>
#include <QFile>
#include <QNetworkProxy>
#include <QTemporaryDir>
#include <QTest>

// Use an isolated home before Qt starts, even when launched outside CTest.
template <class App, class Suite> int runProviderTests(int argc, char **argv) {
  QTemporaryDir home;
  if (!home.isValid())
    return 1;
  const QDir root(home.path());
  for (const auto *var : {"HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME",
                          "XDG_DATA_HOME", "XDG_STATE_HOME", "XDG_RUNTIME_DIR",
                          "TMPDIR", "TMP", "TEMP", "APPDATA", "LOCALAPPDATA"}) {
    if (!root.mkdir(var,
                    QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner))
      return 1;
    if (!qputenv(var, QFile::encodeName(root.filePath(var))))
      return 1;
  }
  App application(argc, argv);
  QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
  Suite tests;
  return QTest::qExec(&tests, argc, argv);
}
