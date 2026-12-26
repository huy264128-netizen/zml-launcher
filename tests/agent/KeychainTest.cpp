#include "Agent/AssistantSettings.hpp"
#include "AppContext/ConfigManager.hpp"
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace zml::agent;

namespace {
struct TestCredential {
  QUuid id;
  QString key;
  static void configureConfig(ArrayConfigManager<TestCredential> &config) {
    config.setKeychainNamespace("ZMinecraftLauncher", "assistantRollbackTest");
    config.rollbackNewSecretsOnFailure();
    config.bindKeychainIdentity("id", &TestCredential::id);
    config.bindKeychain("key", &TestCredential::key);
  }
};

QByteArray read(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool write(const QString &path, const QByteArray &data) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}
} // namespace

class KeychainTest : public QObject {
  Q_OBJECT
private slots:
  void roundTrip() {
    QVERIFY(qEnvironmentVariable("ZML_TEST_KEYCHAIN") == "isolated");
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath("assistant.json");
    AssistantSettings settings(QDir(dir.path()));
    settings.ensureLoaded();
    QSignalSpy saved(&settings, &AssistantSettings::saveFinished);
    AssistantConfig config{{Protocol::Responses, QUrl("https://example.org/v1"),
                            "test", "private-key-1"},
                           false,
                           20};
    QVERIFY(settings.apply(config));
    QVERIFY(settings.busy() && !settings.configured());
    QVERIFY(!settings.apply(config) && !settings.clear());
    QTRY_COMPARE(saved.size(), 1);
    QVERIFY2(saved.last().first().toString().isEmpty(),
             qPrintable(saved.last().first().toString()));
    const auto bytes = read(path);
    QVERIFY(!bytes.contains("private-key") && !bytes.contains("apiKey"));
    const auto json = QJsonDocument::fromJson(bytes).array().first().toObject();
    QVERIFY(!QUuid(json["uuid"].toString()).isNull());
    QCOMPARE(json["protocol"].toString(), "responses");
    QCOMPARE(json["baseUrl"].toString(), "https://example.org/v1");

    AssistantSettings restored(QDir(dir.path()));
    restored.ensureLoaded();
    QVERIFY(restored.busy());
    QTRY_VERIFY(!restored.busy());
    QVERIFY(restored.configured());
    QCOMPARE(restored.current().model.apiKey, config.model.apiKey);
    QCOMPARE(restored.current().timeoutSeconds, 20);
    QVERIFY(!restored.current().stream);

    for (const auto field : {"baseUrl", "protocol"}) {
      auto modified = json;
      modified[field] = QString(field) == "protocol"
                            ? "gemini"
                            : "https://other.example.org/v1";
      QVERIFY(write(path, QJsonDocument(QJsonArray{modified}).toJson()));
      restored.reload();
      QTRY_VERIFY(!restored.busy());
      QVERIFY(!restored.configured());
      QVERIFY(restored.current().model.apiKey.isEmpty());
      QVERIFY(!restored.loadError().isEmpty());
    }
    QVERIFY(write(path, bytes));
    config.model.name = "other";
    QVERIFY(settings.apply(config));
    QTRY_COMPARE(saved.size(), 2);
    QVERIFY(saved.last().first().toString().isEmpty());
    auto next = QJsonDocument::fromJson(read(path)).array().first().toObject();
    QCOMPARE(next["uuid"], json["uuid"]);
    QCOMPARE(next["keyRef"], json["keyRef"]);
    // 钥匙串异步写入途中使 JSON 无法发布，原配置和原密钥必须继续有效。
    auto rejected = config;
    rejected.model.apiKey = "uncommitted-key";
    rejected.model.name = "uncommitted";
    QVERIFY(settings.apply(rejected));
    QVERIFY(settings.busy());
    const auto backup = path + ".old";
    QVERIFY(QFile::rename(path, backup));
    QVERIFY(QDir().mkdir(path));
    QTRY_COMPARE(saved.size(), 3);
    QVERIFY(!saved.last().first().toString().isEmpty());
    QCOMPARE(settings.current().model.apiKey, config.model.apiKey);
    QCOMPARE(settings.current().model.name, config.model.name);
    QVERIFY(QDir().rmdir(path));
    QVERIFY(QFile::rename(backup, path));
    restored.reload();
    QTRY_VERIFY(!restored.busy());
    QCOMPARE(restored.current().model.apiKey, config.model.apiKey);

    config.model.apiKey = "private-key-2";
    QVERIFY(settings.apply(config));
    QTRY_COMPARE(saved.size(), 4);
    QVERIFY(saved.last().first().toString().isEmpty());
    const auto replacement = read(path);
    QVERIFY(!replacement.contains("private-key"));
    restored.reload();
    QTRY_VERIFY(!restored.busy());
    QCOMPARE(restored.current().model.apiKey, config.model.apiKey);
    QVERIFY(settings.clear());
    QTRY_COMPARE(saved.size(), 5);
    QVERIFY(saved.last().first().toString().isEmpty());
    QVERIFY(!settings.configured() && !settings.hasSavedConfig());
    QVERIFY(QJsonDocument::fromJson(read(path)).array().isEmpty());
    // 恢复两代旧元数据，都不应再能读到已删除的密钥。
    for (const auto &old : {bytes, replacement}) {
      QVERIFY(write(path, old));
      restored.reload();
      QTRY_VERIFY(!restored.busy());
      QVERIFY(!restored.configured());
      QVERIFY(restored.current().model.apiKey.isEmpty());
    }

    // 用已知的新条目标识验证配置写入失败后，钥匙串里也不会遗留新密钥。
    const auto fixture = dir.filePath("rollback.json");
    const auto id = QUuid::createUuid();
    QList<TestCredential> entries{{id, "uncommitted-key"}};
    ArrayConfigManager<TestCredential> manager(fixture, entries);
    std::optional<bool> written, loaded;
    manager.writeAsync([&](bool ok, const QString &) { written = ok; });
    QVERIFY(!written && QDir().mkdir(fixture));
    QTRY_VERIFY(written.has_value());
    QVERIFY(!*written && !manager.lastWriteCommitted());
    QVERIFY(QDir().rmdir(fixture));
    const auto metadata =
        QJsonArray{QJsonObject{{"id", id.toString(QUuid::WithoutBraces)}}};
    QVERIFY(write(fixture, QJsonDocument(metadata).toJson()));
    manager.readAsync([&](bool ok, const QString &) { loaded = ok; });
    QTRY_VERIFY(loaded.has_value());
    QVERIFY(*loaded && entries.size() == 1);
    QVERIFY(entries.first().key.isEmpty());
  }

  void unavailable() {
    QVERIFY(qEnvironmentVariable("ZML_TEST_KEYCHAIN") == "unavailable");
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath("assistant.json");
    AssistantSettings settings(QDir(dir.path()));
    settings.ensureLoaded();
    QSignalSpy saved(&settings, &AssistantSettings::saveFinished);
    AssistantConfig local{
        {Protocol::Responses, QUrl("http://127.0.0.1/v1"), "local", {}}};
    QVERIFY(settings.apply(local));
    QCOMPARE(saved.size(), 1);
    const auto original = read(path);
    QVERIFY(!original.isEmpty());
    AssistantConfig next{{Protocol::Gemini,
                          Model::defaultBaseUrl(Protocol::Gemini), "test",
                          "session-secret"}};
    QVERIFY(settings.apply(next));
    QTRY_COMPARE(saved.size(), 2);
    QVERIFY(!saved.last().first().toString().isEmpty());
    QVERIFY(!saved.last().first().toString().contains("session-secret"));
    QCOMPARE(settings.current().model.name, "local");
    QCOMPARE(read(path), original);
    QVERIFY(settings.apply(next, true));
    QVERIFY(settings.temporary() && settings.configured());
    QCOMPARE(settings.current().model.name, "test");
    QCOMPARE(read(path), original);
    settings.reload();
    QCOMPARE(settings.current().model.name, "local");
  }
};

QTEST_GUILESS_MAIN(KeychainTest)
#include "KeychainTest.moc"
