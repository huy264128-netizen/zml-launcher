#include "Agent/ConfigUndo.hpp"
#include "Agent/InstanceTools.hpp"
#include "Agent/TaskResultStore.hpp"
#include "ConfigAssistant_p.hpp"
#include "ConfigDocument_p.hpp"
#include "ConfigTransaction_p.hpp"
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <cstdlib>

using namespace zml::agent;
namespace cfg = zml::agent::detail::config;

namespace {
const QString json = "config/display.json";
const QString toml = "defaultconfigs/client/video.toml";
const QString record = "zml/assistant-config-undo.json";
const QByteArray startJson = "{\r\n  \"video\": {\"distance\": 8, "
                             "\"mode\":\"fast\", \"gamma\":0.75},\r\n"
                             "  \"levels\": [false, {\"n\": 16}], \"other\": "
                             "\"unrelated-text\"\r\n}\r\n";
const QByteArray startToml =
    "# display\r\n[video]\r\n  distance = +1_024  # preserve me\r\n"
    "  enabled = true\r\n  mode = 'fast #1'\r\n  zoom = 1.20e+0\r\n"
    "  levels = [1, # comment\r\n   2, 3,]\r\n";

bool put(const QString &path, const QByteArray &content) {
  QFile out(path);
  return out.open(QIODevice::WriteOnly) &&
         out.write(content) == content.size() && out.flush();
}
QByteArray read(const QString &path) {
  QFile in(path);
  return in.open(QIODevice::ReadOnly) ? in.readAll() : QByteArray{};
}
QString sha(const QByteArray &data) {
  return QString::fromLatin1(
      QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}
QString row(const QString &path, const QString &format, const QString &hash,
            const QString &key, const QString &type, QJsonValue before,
            QJsonValue after) {
  return QString::fromUtf8(
      QJsonDocument(QJsonArray{path, format, hash, key, type, before, after})
          .toJson(QJsonDocument::Compact));
}
QString distance(int from = 8, int to = 12) {
  return row(json, "json", sha(startJson), "video.distance", "integer", from,
             to);
}
QString toggle() {
  return row(toml, "toml", sha(startToml), "video.enabled", "bool", true,
             false);
}
QJsonObject request(const QJsonArray &rows = {distance(), toggle()}) {
  return {{"action", "apply"}, {"changes", rows}};
}
QJsonObject undo(const QJsonObject &out) {
  return {{"action", "undo"}, {"undoRef", out["undoRef"]}};
}
QJsonObject run(ToolReview plan, std::stop_token token = {}) {
  QEventLoop loop;
  QJsonObject out;
  plan.apply(&loop, token, [&](QJsonObject value) {
    out = std::move(value);
    loop.quit();
  });
  QTimer::singleShot(15000, &loop, &QEventLoop::quit);
  if (out.isEmpty())
    loop.exec();
  return out;
}
struct Fixture {
  QTemporaryDir temp;
  QDir game{temp.filePath("root/instances/Solo")};
  InstanceTarget target;
  ToolSpec inspect, batch;
  Fixture() {
    if (!temp.isValid() || !game.mkpath("zml") || !game.mkpath("config") ||
        !game.mkpath("defaultconfigs/client") ||
        !put(game.filePath(json), startJson) ||
        !put(game.filePath(toml), startToml))
      qFatal("Could not create temporary configuration fixture");
    registerTarget();
  }
  explicit Fixture(const QDir &existing) : game(existing) { registerTarget(); }
  void registerTarget() {
    target.directory = game.absolutePath();
    target.name = "Solo";
    target.identity = directoryIdentity(game.filesystemAbsolutePath()).value();
    target.reserveFiles = [dir = game]() -> std::shared_ptr<const void> {
      return InstanceModLock::acquire(dir).value_or(nullptr);
    };
    bind();
  }
  void bind(std::optional<cfg::FileAccess> access = {}) {
    QList<ToolSpec> tools;
    if (access)
      cfg::addTools(tools, detail::Folder(target), *access);
    else
      tools = instanceTools(target);
    inspect = {};
    batch = {};
    for (const auto &tool : tools) {
      if (tool.name == "config_values")
        inspect = tool;
      if (tool.name == "config_batch")
        batch = tool;
    }
  }
  QByteArray contents(const QString &path) const {
    return read(game.filePath(path));
  }
  bool untouched() const {
    return contents(json) == startJson && contents(toml) == startToml &&
           !game.exists(record);
  }
};

class ConfigAssistantTest final : public QObject {
  Q_OBJECT
private slots:
  void contract();
  void jsonFields();
  void tomlFields();
  void unsupportedDocuments();
  void unsafeContent();
  void invalidRequests();
  void batchRoundTrip();
  void staleReview();
  void instanceScope();
  void journalScope();
  void journalTamper();
  void locks();
  void cancellation();
  void stagingFailure();
  void commitFailure();
  void undoFailure();
  void partialRecovery();
  void externalWriter();
  void maximumBatch();
  void versionInstance();
  void interruptedPublication();
  void journalConflict();
  void interruptedProcess();
};

void ConfigAssistantTest::contract() {
  Fixture f;
  QVERIFY(f.inspect.run && f.inspect.gate && f.inspect.gate({}));
  QVERIFY(f.batch.prepare && !f.batch.run && !f.batch.query);
  QCOMPARE(queryApproval(f.inspect.name, {}), InstanceApproval::ReadFiles);
  QVERIFY(!changeApproval(f.batch.name, request()));
  QVERIFY(!changeApproval(f.batch.name, {{"action", "undo"}}));
  QVERIFY(f.batch.invoke(request()).contains("error"));
  QVERIFY(!f.batch.schema()["additionalProperties"].toBool());
  QVERIFY(f.inspect.invoke({})["canUndo"] == false);
  QVERIFY(f.untouched());
  const auto id = f.target.identity;
  f.target.identity.reset();
  f.bind();
  QVERIFY(!f.batch.prepare && !f.inspect.run);
  QVERIFY(!hasConfigUndoRecord(f.target));
  f.target.identity = id;
  f.target.reserveFiles = {};
  f.bind();
  QVERIFY(!f.batch.prepare);
}

void ConfigAssistantTest::jsonFields() {
  Fixture f;
  const auto data = f.inspect.invoke({{"path", json}});
  QCOMPARE(data["format"], "json");
  QCOMPARE(data["sha256"], sha(startJson));
  QCOMPARE(data["total"], 6);
  const auto field = f.inspect.invoke({{"path", json}, {"key", "levels.1.n"}});
  QCOMPARE(field["entries"].toArray().size(), 1);
  QCOMPARE(field["entries"][0]["value"], 16);
  QCOMPARE(field["entries"][0]["type"], "integer");
  QVERIFY(!QJsonDocument(field).toJson().contains("unrelated-text"));
  const auto plan = f.batch.preview(request(
      {distance(),
       row(json, "json", sha(startJson), "video.mode", "string", "fast",
           "清晰"),
       row(json, "json", sha(startJson), "levels.0", "bool", false, true),
       row(json, "json", sha(startJson), "video.gamma", "float", 0.75, 1),
       row(json, "json", sha(startJson), "levels.1.n", "integer", 16, 2)}));
  QVERIFY(plan);
  QCOMPARE(run(*plan)["changes"], 5);
  auto expected = startJson;
  expected.replace(" 8,", " 12,")
      .replace("fast", "清晰")
      .replace("false", "true")
      .replace("0.75", "1.0")
      .replace("16", "2");
  QCOMPARE(f.contents(json), expected);

  QJsonArray numbers;
  for (int i = 0; i < 14; ++i)
    numbers.append(i);
  const auto array = QJsonDocument(numbers).toJson(QJsonDocument::Compact);
  QVERIFY(put(f.game.filePath(json), array));
  const auto page = f.inspect.invoke({{"path", json}});
  QCOMPARE(page["entries"].toArray().size(), 12);
  QCOMPARE(page["nextOffset"], 12);
  const auto last = f.inspect.invoke({{"path", json}, {"offset", 12}});
  QCOMPARE(last["entries"].toArray().size(), 2);
  QVERIFY(!last.contains("nextOffset"));
  QVERIFY(f.inspect.invoke({{"path", json}, {"offset", 15}}).contains("error"));
  QVERIFY(f.inspect.invoke({{"path", json}, {"key", "00"}}).contains("error"));
  const auto edit = f.batch.preview(
      request({row(json, "json", sha(array), "0", "integer", 0, 99)}));
  QVERIFY(edit);
  QCOMPARE(run(*edit)["status"], "applied");
  numbers[0] = 99;
  QCOMPARE(f.contents(json),
           QJsonDocument(numbers).toJson(QJsonDocument::Compact));
}

void ConfigAssistantTest::tomlFields() {
  Fixture f;
  const auto data = f.inspect.invoke({{"path", toml}});
  QCOMPARE(data["format"], "toml");
  QCOMPARE(data["total"], 7);
  QCOMPARE(f.inspect.invoke(
               {{"path", toml}, {"key", "video.mode"}})["entries"][0]["value"],
           "fast #1");
  const auto edit = f.batch.preview(request(
      {row(toml, "toml", sha(startToml), "video.distance", "integer", 1024,
           1536),
       row(toml, "toml", sha(startToml), "video.mode", "string", "fast #1",
           "slow #2"),
       row(toml, "toml", sha(startToml), "video.zoom", "float", 1.2, 2.5),
       row(toml, "toml", sha(startToml), "video.levels.1", "integer", 2, 7),
       toggle()}));
  QVERIFY(edit);
  const auto out = run(*edit);
  QCOMPARE(out["files"], 1);
  QCOMPARE(out["changes"], 5);
  auto expected = startToml;
  expected.replace("+1_024", "1536")
      .replace("fast #1", "slow #2")
      .replace("1.20e+0", "2.5")
      .replace(" 2,", " 7,")
      .replace("true", "false");
  QCOMPARE(f.contents(toml), expected);
  const auto back = f.batch.preview(undo(out));
  QVERIFY(back);
  QCOMPARE(run(*back)["status"], "applied");
  QVERIFY(f.untouched());
  const auto quoted = QByteArray(
      "\xef\xbb\xbf[graphics.view]\n\"Frame rate\"=60\ncolor.blue = 0.5\n");
  QVERIFY(put(f.game.filePath(toml), quoted));
  const auto field =
      f.inspect.invoke({{"path", toml}, {"key", "graphics.view.Frame rate"}});
  QCOMPARE(field["entries"][0]["value"], 60);
  const auto plan = f.batch.preview(
      request({row(toml, "toml", sha(quoted), "graphics.view.color.blue",
                   "float", 0.5, 0.75)}));
  QVERIFY(plan);
  QCOMPARE(run(*plan)["status"], "applied");
  QCOMPARE(f.contents(toml), QByteArray(quoted).replace("0.5", "0.75"));
}

void ConfigAssistantTest::unsupportedDocuments() {
  Fixture f;
  for (const auto &bytes : QList<QByteArray>{
           "{\"x\":1,\"x\":2}", "{\"a\":{\"b\":1},\"a.b\":2}", "{\"x\":01}",
           "{\"x\":1,}", "42", "{\"x\":-}", "{\"x\":1} trailing",
           "{\"x\": \"broken}", "{\"x\": \"\\u0061\"}", "{\"x\":1e309}",
           QByteArray(23, '[') + "0" + QByteArray(23, ']'),
           QByteArray(12, '\xff')}) {
    QVERIFY(put(f.game.filePath(json), bytes));
    QVERIFY2(f.inspect.invoke({{"path", json}}).contains("error"),
             bytes.constData());
  }
  for (const auto &bytes : QList<QByteArray>{"x=1\nx=2",
                                             "x=1\n[x]\ny=2",
                                             "x.a=1\n[x]\ny=2",
                                             "[a]\n[a]\nx=1",
                                             "x = [1, , 2]",
                                             "[[items]]\nx = 1",
                                             "x = {n = 2}",
                                             "[a\nx=1",
                                             "x=1\ry=2",
                                             "x = 1e",
                                             "x = 01",
                                             "x = 1__2",
                                             "x = +inf",
                                             "x = 2.",
                                             "x = 1.2.3",
                                             "x = '''abc\ndef'''",
                                             "x = \"broken",
                                             "x = 'a' trailing",
                                             "x = 1 y = 2",
                                             "x = \"\\q\"",
                                             "[a.b]\nx=1\n[a]\nb=2",
                                             "[a.b]\nx=1\n[a]\nb.y=2"}) {
    QVERIFY(put(f.game.filePath(toml), bytes));
    QVERIFY2(f.inspect.invoke({{"path", toml}}).contains("error"),
             bytes.constData());
  }
  QVERIFY(!f.game.exists(record));
}

void ConfigAssistantTest::unsafeContent() {
  Fixture f;
  for (const auto &bytes : QList<QByteArray>{
           "[commands]\nenabled=true", "[video.server]\nname='example'",
           "graphics.scripts.enabled=true", "['upload']\nname='example'"}) {
    QVERIFY(put(f.game.filePath(toml), bytes));
    QVERIFY(f.inspect.invoke({{"path", toml}}).contains("error"));
    QVERIFY(!f.batch.preview(request({row(
        toml, "toml", sha(bytes), "commands.enabled", "bool", true, false)})));
  }
  QVERIFY(put(f.game.filePath(toml), startToml));
  for (const auto &bytes : QList<QByteArray>{
           "{\"safe\":1,\"password\":\"example\"}",
           "{\"safe\":1,\"file\":\"anything\"}", "{\"safe\":1,\"scripts\":[]}",
           "{\"safe\":1,\"mode\":\"file.jar\"}",
           "{\"safe\":1,\"mode\":\"/tmp/not-real\"}",
           "{\"safe\":1,\"mode\":\"a\xE2\x80\xAE\"}",
           QByteArray(65537, ' ') + "{\"safe\":1}"}) {
    QVERIFY(put(f.game.filePath(json), bytes));
    auto data = f.inspect.invoke({{"path", json}, {"key", "safe"}});
    QVERIFY(data.contains("error"));
    QVERIFY(!QJsonDocument(data).toJson().contains("example"));
    QVERIFY(!f.batch.preview(
        request({row(json, "json", sha(bytes), "safe", "integer", 1, 2)})));
  }
  QVERIFY(put(f.game.filePath(json), startJson));
  for (const auto &text :
       QStringList{"bad.jar", "bad\ntext", "hello@example.invalid", "../x",
                   "other/path", "token", "https://invalid", "input = value",
                   QString(97, 'z')})
    QVERIFY(!f.batch.preview(request({row(
        json, "json", sha(startJson), "video.mode", "string", "fast", text)})));
  const auto path = f.game.filePath("config/secret.json");
  QVERIFY(put(path, startJson));
  QVERIFY(put(f.game.filePath("zml/config.json"), startJson));
  for (const auto &bad :
       QStringList{"/config/display.json", "config//display.json",
                   "config/../config/display.json", "config\\display.json",
                   "config/./display.json", "config/secret.json",
                   "config/display.json:stream", "config/DISPLAY.json.exe",
                   "options.txt", "zml/config.json", record, "docs/x.json",
                   "config/missing.toml", "config/a.json5",
                   "defaultconfigs/settings.ini", "config/.hidden.json"}) {
    QVERIFY(!f.batch.preview(request({row(
        bad, "json", sha(startJson), "video.distance", "integer", 8, 12)})));
    QVERIFY(f.inspect.invoke({{"path", bad}}).contains("error"));
  }
  QVERIFY(f.untouched());
}

void ConfigAssistantTest::invalidRequests() {
  Fixture f;
  for (const auto &args :
       QList<QJsonObject>{{{"path", json}, {"offset", -1}},
                          {{"path", toml}, {"key", "distance"}, {"offset", 1}},
                          {{"path", json}, {"root", "other"}},
                          {{"key", "a"}},
                          {{"offset", 0}},
                          {{"path", QString(221, 'a')}}})
    QVERIFY(f.inspect.invoke(args).contains("error"));
  for (const auto &args : QList<QJsonObject>{
           {{"action", "apply"}},
           {{"action", "undo"}},
           {{"action", "undo"}, {"undoRef", "x"}},
           {{"action", "apply"}, {"undoRef", "x"}},
           {{"action", "undo"}, {"changes", QJsonArray{distance()}}},
           {{"action", "apply"},
            {"changes", QJsonArray{distance()}},
            {"extra", "x"}},
           {{"action", "apply"},
            {"changes", QJsonArray{distance()}},
            {"undoRef", "x"}},
           {{"action", "apply"}, {"changes", QJsonArray{}}},
           request({distance(), distance()}),
           request({distance(), distance(8, 16)}),
           request({distance(10, 12)}),
           request({distance(8, 8)}),
           request({distance(), "[]"}),
           request({42}),
           request({row(json, "toml", sha(startJson), "video.distance",
                        "integer", 8, 12)}),
           request({row(json, "json", sha(startToml), "video.distance",
                        "integer", 8, 12)}),
           request({row(json, "json", sha(startJson), "video.distance",
                        "integer", 8, 12.5)}),
           request({row(json, "json", sha(startJson), "video.distance",
                        "integer", 8, "12")}),
           request({row(json, "json", sha(startJson), "video.distance",
                        "integer", 8, true)}),
           request({row(json, "json", sha(startJson), "video.distance",
                        "integer", 8, 1.0e19)}),
           request({row(json, "json", sha(startJson), "video", "string", "fast",
                        "slow")}),
           request({row(json, "json", sha(startJson), "video.distance", "float",
                        8, 12)}),
           request({row(json, "json", sha(startJson), "video.distance",
                        "integer", "8", 12)}),
           request({row(json, "json", sha(startJson), "levels.0", "bool", false,
                        1)}),
           request({row(toml, "toml", sha(startToml), "video.enabled", "bool",
                        true, QJsonArray{})})})
    QVERIFY2(!f.batch.preview(args), QJsonDocument(args).toJson().constData());
  QJsonArray files;
  for (int i = 0; i < 9; ++i) {
    const auto path = QString("config/test%1.json").arg(i);
    QVERIFY(put(f.game.filePath(path), startJson));
    files.append(
        row(path, "json", sha(startJson), "video.distance", "integer", 8, 9));
  }
  QVERIFY(!f.batch.preview(request(files)));
  files.removeLast();
  QVERIFY(f.batch.preview(request(files)));
  for (int i = 0; i < 9; ++i)
    files.append(distance(8, i + 32));
  QVERIFY(!f.batch.preview(request(files)));
  QVERIFY(f.untouched());
}

void ConfigAssistantTest::batchRoundTrip() {
  Fixture f;
  auto change = f.batch.preview(request());
  QVERIFY(change);
  QVERIFY(f.untouched());
  for (const auto &text :
       QStringList{"Solo", json, toml, "video.enabled", "true → false",
                   "8 → 12", sha(startJson), sha(startToml)})
    QVERIFY(change->details.contains(text));
  QVERIFY(!change->details.contains(f.temp.path()));
  QVERIFY(!change->details.contains("unrelated-text"));
  auto applied = run(*change);
  QCOMPARE(applied["status"], "applied");
  QCOMPARE(applied["kind"], "configBatch");
  QCOMPARE(applied["files"], 2);
  QCOMPARE(applied["changes"], 2);
  QCOMPARE(applied["undoRef"].toString().size(), 24);
  QCOMPARE(TaskResultStore::outcome(applied), "completed");
  QCOMPARE(f.contents(json), QByteArray(startJson).replace(" 8,", " 12,"));
  QCOMPARE(f.contents(toml), QByteArray(startToml).replace("true", "false"));
  QVERIFY(!f.contents(record).contains("unrelated-text"));
  QVERIFY(!f.contents(record).contains(f.temp.path().toUtf8()));
  QVERIFY(!f.contents(record).contains("preserve me"));
  QCOMPARE(run(*change)["status"], "failed");
  f.bind();
  auto info = f.inspect.invoke({});
  QCOMPARE(info["undoRef"], applied["undoRef"]);
  QCOMPARE(info["needsRecovery"], false);
  QVERIFY(!QJsonDocument(info).toJson().contains("display.json"));
  auto back = f.batch.preview(undo(info));
  QVERIFY(back);
  QVERIFY(back->details.contains("12 → 8"));
  QCOMPARE(run(*back)["action"], "undo");
  QVERIFY(!f.batch.preview(undo(info)));
  QVERIFY(f.untouched());
  QCOMPARE(f.inspect.invoke({})["canUndo"], false);
  auto next = f.batch.preview(request());
  QVERIFY(next);
  QVERIFY(run(*next)["undoRef"] != info["undoRef"]);
  QVERIFY(!f.batch.preview(undo(info)));
}

void ConfigAssistantTest::staleReview() {
  Fixture f;
  auto pending = f.batch.preview(request());
  QVERIFY(pending);
  const auto changed = startToml + "# subsequent change\n";
  QVERIFY(put(f.game.filePath(toml), changed));
  QCOMPARE(run(*pending)["code"], "stale");
  QCOMPARE(f.contents(json), startJson);
  QCOMPARE(f.contents(toml), changed);
  QVERIFY(!f.game.exists(record));
  QVERIFY(put(f.game.filePath(toml), startToml));
  pending = f.batch.preview(request());
  QVERIFY(pending);
  QVERIFY(f.game.rename(json, "before.txt"));
  QVERIFY(put(f.game.filePath(json), startJson));
  QCOMPARE(run(*pending)["status"], "failed");
  QVERIFY(f.untouched());
  pending = f.batch.preview(request());
  QVERIFY(pending);
  QVERIFY(f.game.rename("config", "saved"));
  QVERIFY(f.game.mkdir("config"));
  QVERIFY(f.game.rename("saved/display.json", json));
  QCOMPARE(run(*pending)["status"], "failed");
  QVERIFY(f.untouched());

  const auto first = f.batch.preview(request({distance()}));
  const auto second = f.batch.preview(request({toggle()}));
  QVERIFY(first && second);
  auto done = run(*first);
  QCOMPARE(done["status"], "applied");
  QCOMPARE(run(*second)["code"], "stale");
  QCOMPARE(f.contents(toml), startToml);
  auto back = f.batch.preview(undo(done));
  QVERIFY(back);
  QVERIFY(put(f.game.filePath(json), startJson + " "));
  QCOMPARE(run(*back)["status"], "failed");
  QVERIFY(!f.batch.preview(undo(done)));
  QVERIFY(f.inspect.invoke({}).contains("error"));
  QCOMPARE(f.contents(json), startJson + " ");
}

void ConfigAssistantTest::instanceScope() {
  Fixture f;
  const auto pending = f.batch.preview(request());
  QVERIFY(pending);
  QDir parent(f.temp.filePath("root/instances"));
  QVERIFY(parent.rename("Solo", "Original"));
  QVERIFY(f.game.mkpath("zml") && f.game.mkpath("config") &&
          f.game.mkpath("defaultconfigs/client"));
  QVERIFY(put(f.game.filePath(json), startJson));
  QVERIFY(put(f.game.filePath(toml), startToml));
  QCOMPARE(run(*pending)["status"], "failed");
  QVERIFY(f.inspect.invoke({{"path", json}}).contains("error"));
  QVERIFY(!f.batch.preview(request()));
  QCOMPARE(read(parent.filePath("Original/" + json)), startJson);
  QVERIFY(f.untouched());
  f.bind();
  QVERIFY(!f.batch.prepare);
  const auto outside = f.temp.filePath("root/Other");
  QVERIFY(QDir().mkpath(outside));
  f.target.directory = outside;
  f.target.identity =
      directoryIdentity(QDir(outside).filesystemAbsolutePath()).value();
  f.bind();
  QVERIFY(!f.batch.prepare);

  Fixture links;
  const auto tmp = links.temp.filePath("out.json");
  QVERIFY(put(tmp, startJson));
  QVERIFY(links.game.rename(json, "moved.json"));
  QVERIFY(QFile::link(tmp, links.game.filePath(json)));
  QVERIFY(!links.batch.preview(request()));
  QVERIFY(links.inspect.invoke({{"path", json}}).contains("error"));
  QVERIFY(QFile::remove(links.game.filePath(json)));
  QVERIFY(createHardLink(QFileInfo(tmp).filesystemFilePath(),
                         QFileInfo(links.game, json).filesystemFilePath()));
  QVERIFY(!links.batch.preview(request()));
  QVERIFY(links.inspect.invoke({{"path", json}}).contains("error"));
  QCOMPARE(read(tmp), startJson);
  QVERIFY(links.game.rename("defaultconfigs/client", "oldClient"));
  QVERIFY(QFile::link(links.game.filePath("oldClient"),
                      links.game.filePath("defaultconfigs/client")));
  QVERIFY(!links.batch.preview(request({toggle()})));
}

void ConfigAssistantTest::journalScope() {
  Fixture f;
  const auto planned = f.batch.preview(request());
  QVERIFY(planned);
  const auto out = run(*planned);
  QCOMPARE(out["status"], "applied");
  Fixture other;
  for (const auto &name : {json, toml, record})
    QVERIFY(put(other.game.filePath(name), f.contents(name)));
  QVERIFY(!other.batch.preview(undo(out)));
  QVERIFY(other.inspect.invoke({}).contains("error"));
  const auto saved = f.contents(record);
  auto back = f.batch.preview(undo(out));
  QVERIFY(back);
  QVERIFY(f.game.rename(record, "old-record"));
  QVERIFY(put(f.game.filePath(record), saved));
  QCOMPARE(run(*back)["status"], "failed");
  back = f.batch.preview(undo(out));
  QVERIFY(back);
  QVERIFY(f.game.rename("zml", "former"));
  QVERIFY(f.game.mkdir("zml"));
  QVERIFY(f.game.rename("former/assistant-config-undo.json", record));
  QCOMPARE(run(*back)["status"], "failed");

  Fixture link;
  QString outside = link.temp.filePath("outside");
  QVERIFY(put(outside, "keep"));
  auto before = link.batch.preview(request());
  QVERIFY(before);
  QVERIFY(QFile::link(outside, link.game.filePath(record)));
  QCOMPARE(run(*before)["status"], "failed");
  QVERIFY(!link.batch.preview(request()));
  QVERIFY(!hasConfigUndoRecord(link.target));
  QVERIFY(QFile::remove(link.game.filePath(record)));
  QVERIFY(createHardLink(QFileInfo(outside).filesystemFilePath(),
                         QFileInfo(link.game, record).filesystemFilePath()));
  QVERIFY(!link.batch.preview(request()));
  QVERIFY(!hasConfigUndoRecord(link.target));
  QCOMPARE(read(outside), "keep");
  QVERIFY(link.game.rename("zml", "saved"));
  QVERIFY(QFile::link(link.game.filePath("saved"), link.game.filePath("zml")));
  QVERIFY(!link.batch.preview(request()));
}

void ConfigAssistantTest::journalTamper() {
  Fixture f;
  auto change = f.batch.preview(request({distance()}));
  QVERIFY(change);
  auto out = run(*change);
  QCOMPARE(out["status"], "applied");
  auto raw = f.contents(record);
  for (const auto &bad : QList<QByteArray>{
           raw + " ", QByteArray("{"), QByteArray(100000, 'a'),
           QByteArray(raw).replace("display.json", "other.json")}) {
    QVERIFY(put(f.game.filePath(record), bad));
    QVERIFY(f.inspect.invoke({}).contains("error"));
    QVERIFY(!f.batch.preview(undo(out)));
    QVERIFY(!f.batch.preview(request({toggle()})));
    QCOMPARE(f.contents(record), bad);
  }
  // 刻意重算外层摘要，仍不能把本机元数据变成任意路径、跨类型或插入字段的写入指令。
  auto ctx = cfg::Context{detail::Folder(f.target),
                          *detail::transfers::Scope::from(f.target),
                          cfg::fileAccess()};
  for (int attack = 0; attack < 5; ++attack) {
    auto batch = QJsonDocument::fromJson(raw).object()["ready"].toObject();
    auto file = batch["files"][0].toObject();
    auto cells = file["edits"][0].toArray();
    if (attack == 0)
      file["path"] = "../outside.json";
    else if (attack == 1)
      file["format"] = "toml";
    else if (attack == 2)
      cells[1] = "float";
    else {
      const auto literal = attack == 3 ? "8, \"extra\":true" : "8 ";
      cells[2] = literal;
      file["before"] = sha(QByteArray(startJson).replace(
          " 8,", QByteArray(" ") + literal + ","));
    }
    file["edits"] = QJsonArray{cells};
    batch["files"] = QJsonArray{file};
    const auto invalid = cfg::Journal{batch, {}}.bytes(ctx);
    QVERIFY(put(f.game.filePath(record), invalid));
    QVERIFY(f.inspect.invoke({}).contains("error"));
    QVERIFY(!f.batch.preview(
        {{"action", "undo"}, {"undoRef", cfg::reference(batch)}}));
    QCOMPARE(f.contents(json), QByteArray(startJson).replace(" 8,", " 12,"));
  }
}

void ConfigAssistantTest::locks() {
  Fixture f;
  auto change = f.batch.preview(request());
  QVERIFY(change);
  {
    const auto lease = InstanceModLock::acquire(f.game);
    QVERIFY(lease);
    QVERIFY(!f.batch.preview(request()));
    QCOMPARE(run(*change)["code"], "busy");
  }
  QVERIFY(f.untouched());
  f.target.reserveFiles = [] { return std::shared_ptr<const void>{}; };
  f.bind();
  change = f.batch.preview(request());
  QVERIFY(change);
  QCOMPARE(run(*change)["code"], "busy");
  QVERIFY(f.untouched());
  f.target.reserveFiles = [&]() -> std::shared_ptr<const void> {
    if (!put(f.game.filePath(toml), startToml + "# modified\n"))
      return {};
    return InstanceModLock::acquire(f.game).value_or(nullptr);
  };
  f.bind();
  change = f.batch.preview(request());
  QVERIFY(change);
  QCOMPARE(run(*change)["code"], "stale");
  QCOMPARE(f.contents(json), startJson);
  QVERIFY(!f.game.exists(record));
}

void ConfigAssistantTest::cancellation() {
  Fixture f;
  std::stop_source stop;
  auto first = f.batch.preview(request());
  QVERIFY(first);
  stop.request_stop();
  QVERIFY(!f.batch.preview(request(), stop.get_token()));
  QCOMPARE(run(*first, stop.get_token())["status"], "canceled");
  QVERIFY(f.untouched());
  stop = std::stop_source{};
  auto access = cfg::fileAccess();
  access.read = [&stop, readOriginal = access.read](const auto &game,
                                                    const auto &path) {
    auto observed = readOriginal(game, path);
    if (path == json && observed && observed->bytes.contains(" 12,"))
      stop.request_stop();
    return observed;
  };
  f.bind(access);
  auto plan = f.batch.preview(request());
  QVERIFY(plan);
  auto result = run(*plan, stop.get_token());
  QCOMPARE(result["status"], "canceled");
  QCOMPARE(result["rolledBack"], true);
  QCOMPARE(result["restoredFiles"], 1);
  QCOMPARE(TaskResultStore::outcome(result), "canceled");
  QVERIFY(f.untouched());
}

// 返回真正的同目录 QSaveFile，只在指定的提交点模拟设备取消写入。
cfg::FileAccess failCommit(bool restoring = false, bool failRollback = false) {
  auto access = cfg::fileAccess();
  access.stage = [restoring, failRollback,
                  stage = access.stage](const auto &game, const QString &path,
                                        const QByteArray &bytes) {
    auto out = stage(game, path, bytes);
    if (out && ((path == toml && (bytes == startToml) == restoring) ||
                (failRollback && path == json && bytes == startJson)))
      out->cancelWriting();
    return out;
  };
  return access;
}

void ConfigAssistantTest::stagingFailure() {
  Fixture f;
  auto access = cfg::fileAccess();
  access.stage = [stage = access.stage](const auto &game, const QString &path,
                                        const QByteArray &bytes) {
    return path == toml ? std::unique_ptr<QSaveFile>{}
                        : stage(game, path, bytes);
  };
  f.bind(access);
  auto plan = f.batch.preview(request());
  QVERIFY(plan);
  auto out = run(*plan);
  QCOMPARE(out["code"], "staging_failed");
  QCOMPARE(out["failedFile"], 2);
  QCOMPARE(out["changed"], false);
  QVERIFY(f.untouched());
  QCOMPARE(
      QDir(f.game.filePath("config")).entryList(QDir::Files | QDir::Hidden),
      QStringList{"display.json"});
}

void ConfigAssistantTest::commitFailure() {
  Fixture f;
  f.bind(failCommit());
  auto plan = f.batch.preview(request());
  QVERIFY(plan);
  auto out = run(*plan);
  QCOMPARE(out["status"], "failed");
  QCOMPARE(out["code"], "commit_failed");
  QCOMPARE(out["failedFile"], 2);
  QCOMPARE(out["restoredFiles"], 1);
  QCOMPARE(out["rolledBack"], true);
  QCOMPARE(out["changed"], false);
  QCOMPARE(TaskResultStore::outcome(out), "failed");
  QVERIFY(f.untouched());
  f.bind();
  plan = f.batch.preview(request({distance()}));
  QVERIFY(plan);
  auto old = run(*plan);
  const auto originalRecord = f.contents(record);
  const auto before = f.contents(json);
  f.bind(failCommit());
  plan = f.batch.preview(request(
      {row(json, "json", sha(before), "video.distance", "integer", 12, 14),
       toggle()}));
  QVERIFY(plan);
  QCOMPARE(run(*plan)["rolledBack"], true);
  QCOMPARE(f.contents(json), before);
  QCOMPARE(f.contents(record), originalRecord);
  QCOMPARE(f.inspect.invoke({})["undoRef"], old["undoRef"]);
}

void ConfigAssistantTest::undoFailure() {
  Fixture f;
  auto plan = f.batch.preview(request());
  QVERIFY(plan);
  auto out = run(*plan);
  const auto appliedJson = f.contents(json), appliedToml = f.contents(toml),
             saved = f.contents(record);
  f.bind(failCommit(true));
  auto revert = f.batch.preview(undo(out));
  QVERIFY(revert);
  QCOMPARE(run(*revert)["rolledBack"], true);
  QCOMPARE(f.contents(json), appliedJson);
  QCOMPARE(f.contents(toml), appliedToml);
  QCOMPARE(f.contents(record), saved);
  f.bind();
  revert = f.batch.preview(undo(out));
  QVERIFY(revert);
  QCOMPARE(run(*revert)["status"], "applied");
  QVERIFY(f.untouched());
}

void ConfigAssistantTest::partialRecovery() {
  Fixture f;
  f.bind(failCommit(false, true));
  auto plan = f.batch.preview(request());
  QVERIFY(plan);
  auto result = run(*plan);
  QCOMPARE(result["status"], "failed");
  QCOMPARE(result["changed"], true);
  QCOMPARE(result["rolledBack"], false);
  QCOMPARE(result["needsRecovery"], true);
  QCOMPARE(result["unresolvedFiles"][0], 1);
  QCOMPARE(f.contents(json), QByteArray(startJson).replace(" 8,", " 12,"));
  QCOMPARE(f.contents(toml), startToml);
  QVERIFY(f.game.exists(record));
  f.bind();
  QVERIFY(!f.batch.preview(request({toggle()})));
  const auto info = f.inspect.invoke({});
  QCOMPARE(info["canUndo"], true);
  QCOMPARE(info["needsRecovery"], true);
  QCOMPARE(info["changes"], 1);
  auto recovery = f.batch.preview(undo(info));
  QVERIFY(recovery);
  QVERIFY(recovery->details.contains("12 → 8"));
  QVERIFY(recovery->details.contains("跳过写入"));
  const auto untouched =
      regularFileIdentity(QFileInfo(f.game, toml).filesystemFilePath());
  auto out = run(*recovery);
  QCOMPARE(out["status"], "applied");
  QCOMPARE(out["files"], 1);
  QVERIFY(f.untouched());
  QVERIFY(regularFileIdentity(QFileInfo(f.game, toml).filesystemFilePath()) ==
          untouched);
}

void ConfigAssistantTest::externalWriter() {
  Fixture f;
  auto access = failCommit();
  bool replaced = false;
  access.read = [&replaced, readOriginal = access.read](
                    const detail::Folder &game, const QString &path) {
    auto observed = readOriginal(game, path);
    if (path == json && observed && observed->bytes.contains(" 12,") &&
        !replaced)
      replaced = put(QDir(game.path).filePath(json), "{\"external\":true}\n");
    return observed;
  };
  f.bind(access);
  auto plan = f.batch.preview(request());
  QVERIFY(plan);
  const auto out = run(*plan);
  QVERIFY(replaced);
  QCOMPARE(out["status"], "failed");
  QCOMPARE(out["needsRecovery"], true);
  QCOMPARE(out["unresolvedFiles"][0], 1);
  QCOMPARE(f.contents(json), "{\"external\":true}\n");
  QCOMPARE(f.contents(toml), startToml);
  f.bind();
  QVERIFY(f.inspect.invoke({}).contains("error"));
  QVERIFY(!f.batch.preview(request({toggle()})));
  QCOMPARE(f.contents(json), "{\"external\":true}\n");
}

void ConfigAssistantTest::maximumBatch() {
  Fixture f;
  QJsonArray changes;
  QStringList paths;
  for (int n = 0; n < cfg::maxFiles; ++n) {
    const auto path = QString("config/graphics%1.json").arg(n);
    paths.append(path);
    QVERIFY(put(f.game.filePath(path), startJson));
    changes.append(
        row(path, "json", sha(startJson), "video.distance", "integer", 8, 12));
    changes.append(
        row(path, "json", sha(startJson), "levels.0", "bool", false, true));
  }
  QCOMPARE(changes.size(), cfg::maxChanges);
  auto plan = f.batch.preview(request(changes));
  QVERIFY(plan);
  QCOMPARE(plan->details.count("SHA-256"), 16);
  QCOMPARE(plan->details.count(" → "), 16);
  const auto result = run(*plan);
  QCOMPARE(result["files"], 8);
  QCOMPARE(result["changes"], 16);
  const auto updated =
      QByteArray(startJson).replace(" 8,", " 12,").replace("false", "true");
  for (const auto &name : paths)
    QCOMPARE(f.contents(name), updated);
  auto back = f.batch.preview(undo(result));
  QVERIFY(back);
  QCOMPARE(run(*back)["changes"], 16);
  for (const auto &name : paths)
    QCOMPARE(f.contents(name), startJson);
  QVERIFY(f.untouched());
  // 原文件刚好在上限，改完超限时，整批其他修改也不能提交。
  const auto full = startJson + QByteArray(65536 - startJson.size(), ' ');
  QVERIFY(put(f.game.filePath(json), full));
  QCOMPARE(f.inspect.invoke({{"path", json}})["sha256"], sha(full));
  const auto large = f.batch.preview(
      request({toggle(), row(json, "json", sha(full), "video.distance",
                             "integer", 8, 99)}));
  QVERIFY(!large);
  QCOMPARE(large.error()["code"], "invalid_result");
  QCOMPARE(f.contents(json), full);
  QCOMPARE(f.contents(toml), startToml);
  QVERIFY(!f.game.exists(record));
}

void ConfigAssistantTest::versionInstance() {
  Fixture f;
  const auto original = f.game;
  const auto before =
      regularFileIdentity(QFileInfo(original, json).filesystemFilePath());
  f.game = QDir(f.temp.filePath("root/versions/Display"));
  QVERIFY(f.game.mkpath("config"));
  QVERIFY(put(f.game.filePath(json), startJson));
  f.target.name = "Display";
  f.target.directory = f.game.absolutePath();
  f.target.identity =
      directoryIdentity(f.game.filesystemAbsolutePath()).value();
  f.target.reserveFiles = [dir = f.game]() -> std::shared_ptr<const void> {
    auto lock = InstanceModLock::acquire(dir);
    if (!lock || !dir.mkpath("zml"))
      return {};
    return *lock;
  };
  f.bind();
  QVERIFY(!hasConfigUndoRecord(f.target));
  auto first = f.batch.preview(request({distance()}));
  QVERIFY(first && first->details.contains("Display"));
  QVERIFY(!f.game.exists("zml"));
  auto out = run(*first);
  QCOMPARE(out["status"], "applied");
  QVERIFY(hasConfigUndoRecord(f.target));
  QCOMPARE(f.contents(json), QByteArray(startJson).replace(" 8,", " 12,"));
  const auto file = QFileInfo(f.game, record);
#ifdef Q_OS_UNIX
  QVERIFY(!(file.permissions() & (QFile::ReadGroup | QFile::WriteGroup |
                                  QFile::ReadOther | QFile::WriteOther)));
#endif
  auto back = f.batch.preview(undo(out));
  QVERIFY(back);
  QCOMPARE(run(*back)["status"], "applied");
  QVERIFY(!hasConfigUndoRecord(f.target));
  QCOMPARE(f.contents(json), startJson);
  QCOMPARE(read(original.filePath(json)), startJson);
  QVERIFY(regularFileIdentity(QFileInfo(original, json).filesystemFilePath()) ==
          before);
}

// 合成落盘状态对应进程在写入 pending 后、首次配置提交前退出。
// 还原时跳过全部原版本，保留更早的成功记录，不能重新写入未变的配置。
void ConfigAssistantTest::interruptedPublication() {
  Fixture f;
  auto first = f.batch.preview(request({distance()}));
  QVERIFY(first);
  auto out = run(*first);
  const auto old = f.contents(record);
  auto context = cfg::Context{detail::Folder(f.target),
                              *detail::transfers::Scope::from(f.target),
                              cfg::fileAccess()};
  const auto next = cfg::prepare(context, request({toggle()}), {});
  QVERIFY(next);
  QVERIFY(put(f.game.filePath(record), next->pending));
  const auto id =
      regularFileIdentity(QFileInfo(f.game, toml).filesystemFilePath());
  f.bind();
  const auto info = f.inspect.invoke({});
  QCOMPARE(info["needsRecovery"], true);
  QCOMPARE(info["changes"], 0);
  QVERIFY(!f.batch.preview(undo(out)));
  QVERIFY(!f.batch.preview(request({toggle()})));
  auto repair = f.batch.preview(undo(info));
  QVERIFY(repair);
  QCOMPARE(f.contents(record), next->pending);
  const auto result = run(*repair);
  QCOMPARE(result["status"], "applied");
  QCOMPARE(result["files"], 0);
  QCOMPARE(result["changed"], false);
  QCOMPARE(f.contents(record), old);
  QCOMPARE(f.inspect.invoke({})["undoRef"], out["undoRef"]);
  QVERIFY(regularFileIdentity(QFileInfo(f.game, toml).filesystemFilePath()) ==
          id);
  const auto reverse = cfg::prepare(context, undo(out), {});
  QVERIFY(reverse);
  // 模拟撤销已经还原了配置，尚未清理 pending。
  QVERIFY(put(f.game.filePath(record), reverse->pending));
  QVERIFY(put(f.game.filePath(json), startJson));
  f.bind();
  const auto interrupted = f.inspect.invoke({});
  QCOMPARE(interrupted["needsRecovery"], true);
  QCOMPARE(interrupted["changes"], 0);
  repair = f.batch.preview(undo(interrupted));
  QVERIFY(repair);
  QCOMPARE(run(*repair)["status"], "applied");
  QVERIFY(f.untouched());
}

void ConfigAssistantTest::journalConflict() {
  Fixture f;
  auto access = cfg::fileAccess();
  bool interference = false;
  access.read = [&interference, original = access.read](
                    const detail::Folder &game, const QString &path) {
    auto observed = original(game, path);
    if (!interference && path == json && observed &&
        observed->bytes.contains(" 12,"))
      interference = put(QDir(game.path).filePath(record), "foreign data");
    return observed;
  };
  f.bind(access);
  const auto edit = f.batch.preview(request());
  QVERIFY(edit);
  const auto outcome = run(*edit);
  QVERIFY(interference);
  QCOMPARE(outcome["status"], "failed");
  QCOMPARE(outcome["needsRecovery"], true);
  QCOMPARE(outcome["committedFiles"], 1);
  QCOMPARE(outcome["restoredFiles"], 1);
  QCOMPARE(outcome["rolledBack"], true);
  QCOMPARE(f.contents(json), startJson);
  QCOMPARE(f.contents(toml), startToml);
  QCOMPARE(f.contents(record), "foreign data");
  f.bind();
  QVERIFY(f.inspect.invoke({}).contains("error"));
  QVERIFY(!f.batch.preview(request()));
}

// 子进程只创建自己的临时实例。第一份新内容回读成功时立即退出，刻意跳过
// 析构、补偿及后续提交。父进程只从它创建的临时目录中发现合成实例。
void ConfigAssistantTest::interruptedProcess() {
  const auto mode = qEnvironmentVariable("ZML_CONFIG_INTERRUPT_FIXTURE");
  const auto newJson = QByteArray(startJson).replace(" 8,", " 12,");
  const auto newToml = QByteArray(startToml).replace("true", "false");
  if (mode == "apply" || mode == "undo") {
    Fixture f;
    QJsonObject action = request();
    if (mode == "undo") {
      auto change = f.batch.preview(action);
      QVERIFY(change);
      const auto out = run(*change);
      QCOMPARE(out["status"], "applied");
      action = undo(out);
    }
    const auto expected = mode == "apply" ? newJson : startJson;
    auto access = cfg::fileAccess();
    access.read = [expected, original = access.read](const auto &game,
                                                     const auto &path) {
      auto observed = original(game, path);
      if (path == json && observed && observed->bytes == expected)
        std::_Exit(73);
      return observed;
    };
    f.bind(access);
    const auto change = f.batch.preview(action);
    QVERIFY(change);
    run(*change);
    QFAIL("Expected the child to exit after the first published file");
  }
  for (const auto &phase : QStringList{"apply", "undo"}) {
    QTemporaryDir isolated;
    QVERIFY(isolated.isValid());
    QProcessEnvironment env;
    for (const auto &key : {"HOME", "TMPDIR", "TEMP", "TMP"})
      env.insert(key, isolated.path());
    env.insert("LANG", "C.UTF-8");
    env.insert("ZML_CONFIG_INTERRUPT_FIXTURE", phase);
    QProcess child;
    child.setWorkingDirectory(isolated.path());
    child.setProcessEnvironment(env);
    child.start(QCoreApplication::applicationFilePath(),
                {"interruptedProcess"});
    QVERIFY2(child.waitForFinished(15000), qPrintable(child.errorString()));
    QCOMPARE(child.exitStatus(), QProcess::NormalExit);
    QVERIFY2(child.exitCode() == 73,
             (child.readAllStandardOutput() + child.readAllStandardError())
                 .constData());
    const QDir root(isolated.path());
    const auto dirs =
        root.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    QCOMPARE(dirs.size(), 1);
    Fixture resumed{QDir(root.filePath(dirs.first() + "/root/instances/Solo"))};
    QVERIFY(hasConfigUndoRecord(resumed.target));
    QCOMPARE(resumed.contents(json), phase == "apply" ? newJson : startJson);
    QCOMPARE(resumed.contents(toml), phase == "apply" ? startToml : newToml);
    const auto pending = resumed.contents(record);
    const auto info = resumed.inspect.invoke({});
    QCOMPARE(info["needsRecovery"], true);
    QCOMPARE(info["files"], 2);
    QCOMPARE(info["changes"], 1);
    QVERIFY(!resumed.batch.preview(request()));
    auto recovery = resumed.batch.preview(undo(info));
    QVERIFY(recovery);
    QCOMPARE(resumed.contents(record), pending);
    QCOMPARE(resumed.contents(json), phase == "apply" ? newJson : startJson);
    QCOMPARE(resumed.contents(toml), phase == "apply" ? startToml : newToml);
    const auto result = run(*recovery);
    QCOMPARE(result["status"], "applied");
    QCOMPARE(result["files"], 1);
    QVERIFY(resumed.untouched());
  }
}
} // namespace
QTEST_GUILESS_MAIN(ConfigAssistantTest)
#include "ConfigAssistantTest.moc"
