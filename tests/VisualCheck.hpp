#pragma once

#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

namespace VisualCheck {
// Keep paths and fixture data out of the report. Only the assertion source
// and the synthetic display/test parameters identify an observation.
inline bool record(const QString &path, bool passed, const char *expression,
                   const char *file, int line) {
  const auto location = QFileInfo(QString::fromUtf8(file)).fileName()
                        + ':' + QString::number(line);
  const QStringList context{
      QString::fromLatin1(QTest::currentTestFunction()),
      qEnvironmentVariable("ZML_THEME_TEST_UI", qEnvironmentVariable("ZML_TEST_LANG")),
      qEnvironmentVariable("QT_SCALE_FACTOR"), qEnvironmentVariable("ZML_THEME_PALETTE"),
      qEnvironmentVariable("ZML_THEME_PHASE", qEnvironmentVariable("ZML_TEST_PHASE")),
      qEnvironmentVariable("ZML_THEME_NEXT", qEnvironmentVariable("ZML_TEST_THEME"))};
  const QJsonObject check{{"passed", passed}, {"source", location},
                          {"context", context.join('/')},
                          {"expression", QString::fromUtf8(expression)}};
  const auto data = QJsonDocument(check).toJson(QJsonDocument::Compact) + '\n';
  QFile log(path);
  return log.open(QIODevice::WriteOnly | QIODevice::Append)
         && log.write(data) == data.size() && log.flush();
}
} // namespace VisualCheck

// Direct QtTest runs remain strict. CI evaluates the same expression once
// and checks its result separately, without interrupting later interactions.
#define ZML_VISUAL(expression)                                                 \
  do {                                                                         \
    const auto visualLog = qEnvironmentVariable("ZML_VISUAL_REPORT");           \
    if (visualLog.isEmpty()) {                                                 \
      QVERIFY(expression);                                                     \
    } else {                                                                   \
      QVERIFY2(VisualCheck::record(visualLog, (expression), #expression,        \
                                   __FILE__, __LINE__),                        \
               "Cannot record visual check");                                  \
    }                                                                          \
  } while (false)
