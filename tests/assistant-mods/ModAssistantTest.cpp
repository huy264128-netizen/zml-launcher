#include "../../src/PackMigration/Migration_p.hpp"
#include "../agent/Server.hpp"
#include "../curseforge-updates/Scene.hpp"
#include "AppContext/AppContext.hpp"
#include "Gui/ChatPage.hpp"
#include "InstanceModTools_p.hpp"
#include <qt6keychain/keychain.h>

#include <QCheckBox>
#include <QComboBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QtTest>

using namespace zml::agent;

namespace {
InstanceTarget targetFor(fixture::Fixture &f, bool withDownloads = true,
                         ModChangeGuards protection = {}) {
  InstanceTarget target;
  target.directory = f.t.instance.absolutePath();
  target.name = f.t.instance.dirName();
  target.minecraft = f.t.spec.minecraftVersion;
  target.identity =
      directoryIdentity(QFileInfo(target.directory).filesystemFilePath())
          .value();
  detail::attachModTools(
      target, f.t,
      {withDownloads ? &f.downloads : nullptr, {}, std::move(protection)},
      PackMigration::checkJars);
  return target;
}

QMap<QString, ToolSpec> toolsFor(const InstanceTarget &target) {
  QMap<QString, ToolSpec> result;
  for (const auto &tool : instanceTools(target))
    result.insert(tool.name, tool);
  return result;
}

QJsonObject applyReview(const ToolReview &plan, std::stop_token token = {}) {
  QEventLoop owner;
  QJsonObject result;
  plan.apply(&owner, token,
             [&](QJsonObject value) { result = std::move(value); });
  if (!QTest::qWaitFor([&] { return !result.isEmpty(); }, 12000))
    qFatal("Mod review timed out");
  return result;
}
QByteArray manifest(const QString &id, QJsonObject deps = {},
                    QStringList provides = {}, QJsonObject breaks = {}) {
  const QJsonObject data{{"schemaVersion", 1},
                         {"id", id},
                         {"name", id},
                         {"version", "1.0"},
                         {"depends", deps},
                         {"breaks", breaks},
                         {"provides", QJsonArray::fromStringList(provides)}};
  return fixture::zip({{"fabric.mod.json", QJsonDocument(data).toJson()}});
}

bool addLocal(fixture::Fixture &f, const QString &name, const QByteArray &bytes,
              bool enabled = true) {
  return fixture::write(
      instanceModDirectory(f.t.instance, enabled).filePath(name), bytes);
}

struct MockModrinth {
  fixture::Api api;
  explicit MockModrinth(fixture::Fixture &f) {
    if (!api.start(f))
      qFatal("Cannot start loopback Modrinth fixture");
    for (const auto &project : f.projects) {
      const auto id = project.project.ref.projectId;
      const auto path = "/project/" + id + "/version";
      auto rows = QJsonDocument::fromJson(api.replies.value(path)).array();
      for (int i = 0; i < rows.size(); ++i) {
        auto row = rows[i].toObject();
        const auto &release = project.releases[i];
        row["game_versions"] =
            QJsonArray::fromStringList(release.minecraftVersions);
        row["loaders"] = QJsonArray::fromStringList(release.loaders);
        if (release.channel == ModRelease::Channel::Beta)
          row["version_type"] = "beta";
        if (release.dependencies) {
          QJsonArray deps;
          for (const auto &dep : *release.dependencies) {
            const auto kind =
                dep.kind == ModDependency::Kind::Required       ? "required"
                : dep.kind == ModDependency::Kind::Optional     ? "optional"
                : dep.kind == ModDependency::Kind::Incompatible ? "incompatible"
                : dep.kind == ModDependency::Kind::Embedded     ? "embedded"
                                                                : "unknown";
            QJsonObject entry{{"dependency_type", kind},
                              {"file_name", dep.fileName}};
            if (dep.target) {
              entry["project_id"] = dep.target->projectId;
              entry["version_id"] = dep.target->releaseId;
            }
            deps.append(entry);
          }
          row["dependencies"] = deps;
        } else {
          row.remove("dependencies");
        }
        rows[i] = row;
        api.replies["/version/" + release.releaseId] =
            QJsonDocument(row).toJson();
      }
      api.replies[path] = QJsonDocument(rows).toJson();
    }
  }
};

bool containsRow(const QJsonObject &out, const QJsonObject &fields) {
  for (const auto &item : out["items"].toArray()) {
    const auto row = item.toObject();
    bool matches = true;
    for (auto it = fields.begin(); it != fields.end(); ++it)
      matches &= row.value(it.key()) == it.value();
    if (matches)
      return true;
  }
  return false;
}

QJsonObject undoArguments(const QMap<QString, ToolSpec> &tools) {
  const auto out = tools["mod_impact"].invoke({{"action", "undo_preview"}});
  return {{"undoRef", out["undoRef"]}};
}

QByteArray call(const QString &tool, const QJsonObject &args,
                const QString &id) {
  const QJsonObject request{
      {"type", "function_call"},
      {"name", tool},
      {"call_id", id},
      {"arguments",
       QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact))}};
  return QJsonDocument(QJsonObject{{"status", "completed"},
                                   {"output", QJsonArray{request}}})
      .toJson();
}

struct Chat {
  QTemporaryDir profile;
  Server model;
  AssistantSettings settings{QDir(profile.path())};
  ChatPage page{settings};
  QComboBox *picker = page.findChild<QComboBox *>("chatInstance");
  QPlainTextEdit *input = page.findChild<QPlainTextEdit *>();
  QPushButton *send = page.findChild<QPushButton *>("send");
  int action = 0;

  bool open(InstanceTarget target) {
    if (!profile.isValid() || !model.listen(QHostAddress::LocalHost))
      return false;
    settings.ensureLoaded();
    if (!settings.apply({model.model(), false, 10}, true))
      return false;
    page.setInstanceSource([target] { return QList<InstanceTarget>{target}; });
    page.resize(1040, 720);
    page.show();
    return picker && input && send && picker->currentIndex() == 1;
  }
  void ask(const QString &name, const QJsonObject &args) {
    model.replies = {
        call(name, args, QString::number(++action)),
        R"({"status":"completed","output":[{"type":"message","content":[{"type":"output_text","text":"done"}]}]})"};
    input->setPlainText(
        QStringLiteral("检查测试实例的指定模组操作 %1").arg(action));
    send->click();
  }

  AssistantCard *card() const {
    for (auto *item : page.findChildren<AssistantCard *>("approvalCard"))
      if (item->isVisible())
        return item;
    return nullptr;
  }
  QString details() const {
    const auto *field =
        card() ? card()->findChild<QPlainTextEdit *>("changePreview") : nullptr;
    return field ? field->toPlainText() : QString{};
  }
  void decide(bool approve) {
    QVERIFY(card());
    auto *button = card()->findChild<QPushButton *>(
        approve ? "applyInstanceChange" : "declineInstanceChange");
    QVERIFY(button);
    button->click();
  }
  QJsonObject last() const {
    if (model.requests.isEmpty())
      return {};
    const auto input = model.requests.last()["input"].toArray();
    if (input.isEmpty())
      return {};
    return QJsonDocument::fromJson(
               input.last().toObject()["output"].toString().toUtf8())
        .object();
  }
};
} // namespace

class ModAssistantTest final : public QObject {
  Q_OBJECT
private slots:
  void registrationAndScope() {
    fixture::Fixture f;
    const auto target = targetFor(f);
    const auto tools = toolsFor(target);
    for (const auto name : {"mod_catalog", "mod_impact", "mod_updates",
                            "manage_mod", "undo_mod_update"}) {
      QVERIFY(tools.contains(name));
      QVERIFY(!tools[name].schema().isEmpty());
      QVERIFY(!tools[name].schema()["additionalProperties"].toBool());
    }
    QVERIFY(tools["mod_catalog"].gate({}));
    QVERIFY(tools["mod_updates"].gate({}));
    QVERIFY(tools["mod_impact"].gate({}));
    QVERIFY(!tools["undo_mod_update"].gate);
    QVERIFY(tools["manage_mod"].gate({{"action", "update"}}));
    QVERIFY(tools["manage_mod"].gate({{"action", "repair_dependencies"}}));
    QVERIFY(!tools["manage_mod"].gate({{"action", "disable"}}));
    QVERIFY(changeApproval("undo_mod_update", {}) ==
            InstanceApproval::UndoMods);
    QVERIFY(queryApproval("mod_impact", {}) == InstanceApproval::ModImpact);
    QVERIFY(queryApproval("mod_updates", {}) == InstanceApproval::Online);
    const QJsonObject remote{{"source", "curseforge"}, {"action", "update"}};
    QVERIFY(queryApproval("mod_catalog", remote) ==
            InstanceApproval::CurseForgeOnline);
    QVERIFY(queryApproval("mod_updates", remote) ==
            InstanceApproval::CurseForgeOnline);
    QVERIFY(queryApproval("manage_mod", remote) ==
            InstanceApproval::CurseForgeOnline);
    QVERIFY(changeApproval("manage_mod", remote) ==
            InstanceApproval::InstallMods);
    QVERIFY(changeApproval("manage_mod", {{"action", "update"}}) ==
            InstanceApproval::InstallMods);
    const auto readOnly = toolsFor(targetFor(f, false));
    QVERIFY(readOnly.contains("mod_updates"));
    QVERIFY(!readOnly.contains("undo_mod_update"));
    QCOMPARE(readOnly["manage_mod"].schema()["properties"].toObject().size(),
             2);
    QVERIFY(!readOnly["manage_mod"].preview({{"action", "install"},
                                             {"projectId", "demo"},
                                             {"releaseId", "demo1"}}));
    QVERIFY(f.downloads.requests.isEmpty());
    QVERIFY(f.t.instance.rename("../demo", "../old"));
    QVERIFY(f.t.instance.mkpath("."));
    QVERIFY(tools["mod_impact"]
                .invoke({{"action", "compatibility"}})
                .contains("error"));
    QVERIFY(tools["mod_catalog"].invoke({{"query", "demo"}}).contains("error"));
  }

  void validationBeforeNetwork() {
    cfTest::Scene f;
    MockModrinth api(f);
    const auto tools = toolsFor(targetFor(f));
    for (const QJsonObject &args : QList<QJsonObject>{
             {{"query", "../../config"}},
             {{"query", "access token"}},
             {{"projectId", "42"}, {"query", "example"}},
             {{"releaseId", "1"}},
             {{"source", "curseforge"}, {"projectId", "042"}},
             {{"source", "curseforge"}, {"projectId", "abc"}},
             {{"projectId", "A"}, {"releaseId", "B"}, {"cursor", "1"}},
             {{"source", "other"}, {"query", "Demo"}},
             {{"query", "Demo"}, {"offset", 1}},
             {{"query", "A"}, {"cursor", "0001"}},
             {{"query", "demo"}, {"confirmed", true}}})
      QVERIFY(tools["mod_catalog"].invoke(args).contains("error"));
    for (const QJsonObject &args : QList<QJsonObject>{
             {{"action", "update"}, {"selection", QJsonArray{}}},
             {{"action", "update"}, {"selection", QJsonArray{"a@a2", "a@a3"}}},
             {{"action", "update"}, {"selection", QJsonArray{"a@a2", "a@a2"}}},
             {{"action", "update"}, {"selection", QJsonArray{"A@../B"}}},
             {{"action", "update"},
              {"selection", QJsonArray{"a@b"}},
              {"projectId", "a"},
              {"releaseId", "b"}},
             {{"action", "install"}, {"selection", QJsonArray{"a@b"}}},
             {{"action", "install"},
              {"projectId", "demo"},
              {"releaseId", "demo1"},
              {"confirmed", true}},
             {{"action", "update"},
              {"source", "curseforge"},
              {"selection", QJsonArray{"1@02"}}},
             {{"action", "repair_dependencies"}, {"projectId", "demo"}},
             {{"action", "disable"},
              {"modId", "demo"},
              {"source", "modrinth"}}})
      QVERIFY(!tools["manage_mod"].preview(args));
    QVERIFY(
        tools["mod_updates"].invoke({{"action", "preview"}}).contains("error"));
    QVERIFY(tools["mod_updates"]
                .invoke({{"action", "check"}, {"selection", QJsonArray{"a@b"}}})
                .contains("error"));
    QVERIFY(tools["mod_impact"]
                .invoke({{"action", "undo_preview"}, {"modId", "a"}})
                .contains("error"));
    QVERIFY(!tools["undo_mod_update"].preview({{"undoRef", "forged"}}));
    QVERIFY(f.downloads.requests.isEmpty());
    QVERIFY(f.api.received.isEmpty());
    QVERIFY(api.api.queries.isEmpty());
  }

  void modrinthCatalog() {
    fixture::Fixture f;
    f.add("lib", 1, "lib-local.jar");
    QVERIFY(f.install("lib"));
    f.add("main", 1, "main.jar",
          {fixture::dep("lib", "lib1"),
           fixture::dep("opt", {}, fixture::Kind::Optional),
           fixture::dep("embed", {}, fixture::Kind::Embedded),
           fixture::dep("bad", {}, fixture::Kind::Incompatible),
           {fixture::Kind::Unknown, {}, "private-file.jar"}});
    f.add("main", 2, "main-2.jar");
    f.projects["main"].releases.last().loaders = {"forge"};
    f.add("main", 3, "main-3.jar");
    f.projects["main"].releases.last().dependencies.reset();
    MockModrinth api(f);
    api.api.replies["/search"] =
        R"({"hits":[{"project_id":"lib","title":"Library"}],"total_hits":3})";
    const auto find = toolsFor(targetFor(f))["mod_catalog"];
    const auto search = find.invoke({{"query", "Library"}});
    QCOMPARE(search["source"].toString(), "modrinth");
    QCOMPARE(search["nextCursor"].toString(), "1");
    QCOMPARE(search["projects"]
                 .toArray()
                 .first()
                 .toObject()["installed"]
                 .toObject()["enabled"]
                 .toInt(),
             1);
    QVERIFY(api.api.queries.first().contains("fabric"));
    QVERIFY(api.api.queries.first().contains("1.21"));
    const auto compatible = find.invoke({{"projectId", "main"}});
    QCOMPARE(compatible["releases"].toArray().size(), 2);
    auto exact = [&](QString release) {
      return find.invoke({{"projectId", "main"}, {"releaseId", release}});
    };
    const auto detail = exact("main1");
    const auto row = detail["release"].toObject();
    QVERIFY(row["compatible"].toBool() && row["downloadable"].toBool());
    const auto deps = row["dependencies"].toArray();
    QCOMPARE(deps.size(), 5);
    QCOMPARE(deps[0].toObject()["kind"].toString(), "required");
    QVERIFY(deps[0].toObject()["installed"].toObject()["exact"].toBool());
    QCOMPARE(deps[0].toObject()["installed"].toObject()["exactEnabled"].toInt(),
             1);
    QCOMPARE(deps[1].toObject()["kind"].toString(), "optional");
    QCOMPARE(deps[2].toObject()["kind"].toString(), "embedded");
    QCOMPARE(deps[3].toObject()["kind"].toString(), "incompatible");
    QVERIFY(deps[4].toObject()["unresolved"].toBool());
    QVERIFY(!exact("main2")["release"].toObject()["compatible"].toBool());
    QVERIFY(
        !exact("main3")["release"].toObject()["dependenciesKnown"].toBool());
    QVERIFY(exact("lib1").contains("error"));
    const auto json = QJsonDocument(detail).toJson();
    QVERIFY(!json.contains(".jar") && !json.contains("https://") &&
            !json.contains("sha512"));
    QCOMPARE(f.t.index.trustedReleases().size(), 1);
    QVERIFY(f.t.index.trustedReleases()
                .first()
                .releases.first()
                .files.first()
                .urls.isEmpty());
    QVERIFY(f.downloads.requests.isEmpty());
  }

  void curseForgeCatalog() {
    cfTest::Scene f;
    f.addFile(81, 93, "pinned.jar", {cfTest::dep(82), cfTest::dep(83, 2)});
    f.addFile(81, 94, "private.jar");
    f.files[94].remove("downloadUrl");
    QVERIFY(f.installFile(93));
    f.api.respond = [&](const auto &req) {
      if (req.url.path() == "/v1/mods/search")
        return MockApi::curse(req, f.mods[81], f.files[93]);
      return f.reply(req);
    };
    const auto find = toolsFor(targetFor(f))["mod_catalog"];
    const auto hits =
        find.invoke({{"source", "curseforge"}, {"query", "Demo"}});
    QCOMPARE(hits["projects"].toArray().size(), 1);
    QCOMPARE(hits["nextCursor"].toString(), "1");
    QVERIFY(f.api.received.first().keyMatches);
    const auto query = QUrlQuery(f.api.received.first().url);
    QCOMPARE(query.queryItemValue("gameVersion"), "1.21");
    QVERIFY(!query.queryItemValue("modLoaderType").isEmpty());
    f.pageSize = 1;
    const QJsonObject project{{"source", "curseforge"}, {"projectId", "81"}};
    auto page = find.invoke(project);
    QCOMPARE(page["nextCursor"].toString(), "1");
    const auto version = page["releases"].toArray().first().toObject();
    QVERIFY(version["installed"].toObject()["exact"].toBool());
    auto exact = project;
    exact["releaseId"] = "93";
    const auto out = find.invoke(exact);
    QCOMPARE(out["release"].toObject()["dependencyCount"].toInt(), 2);
    auto restricted = project;
    restricted["releaseId"] = "94";
    QVERIFY(!find.invoke(restricted)["release"]
                 .toObject()["downloadable"]
                 .toBool());
    f.mods[81]["allowModDistribution"] = false;
    const auto blocked = find.invoke(exact);
    QCOMPARE(blocked["code"].toString(), "accessDenied");
    const auto data =
        QJsonDocument(QJsonArray{hits, page, out, blocked}).toJson();
    QVERIFY(!data.contains("mock-token") && !data.contains("forgecdn") &&
            !data.contains(".jar"));
    QVERIFY(!data.contains(f.temp.path().toUtf8()));
    const auto count = f.api.received.size();
    QVERIFY(CurseForgeSource::setSessionKey({}));
    QVERIFY(find.invoke(project).contains("error"));
    QCOMPARE(f.api.received.size(), count);
    QVERIFY(f.downloads.requests.isEmpty());
  }

  void localEvidenceAndCompatibility() {
    fixture::Fixture f;
    QVERIFY(addLocal(f, "secret-local-name.jar",
                     manifest("base", {{"minecraft", ">=1.21"}})));
    QVERIFY(addLocal(f, "first.jar", manifest("middle", {{"base", ">=1"}})));
    QVERIFY(addLocal(f, "second.jar", manifest("leaf", {{"middle", "*"}})));
    QVERIFY(addLocal(f, "existing.jar", manifest("other", {{"absent", "*"}})));
    QVERIFY(
        addLocal(f, "blocked.jar", manifest("off", {{"base", "*"}}), false));
    QVERIFY(addLocal(f, "unknown.jar", fixture::zip({{"example.json", "{}"}})));
    f.t.index.rebuild();
    f.t.index.ready().waitForFinished();
    const auto tool = toolsFor(targetFor(f))["mod_impact"];
    const auto original = fixture::read(f.t.instance.filePath("zml/mods.json"));
    QVERIFY(!original.isEmpty());
    const auto reverse =
        tool.invoke({{"action", "dependents"}, {"modId", "base"}});
    QCOMPARE(reverse["total"].toInt(), 1);
    QVERIFY(containsRow(
        reverse,
        {{"consumer", "middle"}, {"kind", "required"}, {"match", "yes"}}));
    const auto effect = tool.invoke({{"action", "disable"}, {"modId", "base"}});
    QVERIFY(containsRow(
        effect,
        {{"group", "impact"}, {"consumer", "middle"}, {"issue", "missing"}}));
    QVERIFY(
        containsRow(effect, {{"group", "impact"},
                             {"consumer", "leaf"},
                             {"issue", "indirect"},
                             {"chain", QJsonArray{"leaf", "middle", "base"}}}));
    QVERIFY(containsRow(
        effect,
        {{"group", "existing"}, {"consumer", "other"}, {"target", "absent"}}));
    QVERIFY(containsRow(effect, {{"issue", "unknown"}}));
    const auto compat =
        tool.invoke({{"action", "compatibility"}, {"minecraft", "1.20"}});
    QCOMPARE(compat["enabled"].toInt(), 5);
    QVERIFY(compat["blockers"].toInt() >= 1);
    const auto forge = tool.invoke({{"action", "compatibility"},
                                    {"loader", "forge"},
                                    {"loaderVersion", "51.0.1"}});
    QVERIFY(forge["blockers"].toInt() >= 4);
    QVERIFY(tool.invoke({{"action", "compatibility"}, {"loader", "forge"}})
                .contains("error"));
    QVERIFY(tool.invoke({{"action", "compatibility"}, {"minecraft", "../../x"}})
                .contains("error"));
    const auto all =
        QJsonDocument(QJsonArray{reverse, effect, compat, forge}).toJson();
    QVERIFY(!all.contains(".jar") && !all.contains("secret-local-name") &&
            !all.contains(f.temp.path().toUtf8()));
    QCOMPARE(fixture::read(f.t.instance.filePath("zml/mods.json")), original);
    QVERIFY(f.t.instance.exists("mods/secret-local-name.jar"));
    QVERIFY(f.downloads.requests.isEmpty());
    auto lock = InstanceModLock::acquire(f.t.instance);
    QVERIFY(lock);
    QVERIFY(tool.invoke({{"action", "disable"}, {"modId", "base"}})
                .contains("error"));
  }

  void alternateAndVerifiedProviders() {
    fixture::Fixture f;
    const auto provider =
        f.add("provider", 1, "one.jar", {}, manifest("provider", {}, {"api"}));
    f.add("consumer", 1, "two.jar", {fixture::dep("provider", "provider1")});
    QVERIFY(f.install("consumer"));
    QVERIFY(addLocal(f, "one.jar",
                     f.downloads.payloads.value(
                         provider.files.first().urls.first().toString())));
    QVERIFY(addLocal(f, "alt.jar", manifest("alternate", {}, {"api"})));
    QVERIFY(addLocal(f, "optional-provider.jar",
                     manifest("observer", {{"api", "*"}})));
    f.t.index.rebuild();
    f.t.index.ready().waitForFinished();
    QCOMPARE(f.t.index.findByModId("api").size(), 2);
    auto record = f.t.index.findByModId("provider").first();
    record.sourceId = "modrinth";
    record.projectId = "provider";
    record.releaseId = "provider1";
    QVERIFY(f.t.index.upsert(record));
    const auto release = f.projects["consumer"].releases.first();
    f.t.index.rememberRelease({"modrinth", "consumer", "consumer1"}, release);
    const auto tool = toolsFor(targetFor(f))["mod_impact"];
    const auto deps =
        tool.invoke({{"action", "dependents"}, {"modId", "provider"}});
    QVERIFY(containsRow(deps,
                        {{"consumer", "observer"}, {"evidence", "manifest"}}));
    QVERIFY(containsRow(
        deps, {{"consumer", "consumer"}, {"evidence", "verifiedRelease"}}));
    const auto effect =
        tool.invoke({{"action", "uninstall"}, {"modId", "provider"}});
    QVERIFY(
        containsRow(effect, {{"consumer", "consumer"}, {"issue", "missing"}}));
    QVERIFY(
        !containsRow(effect, {{"consumer", "observer"}, {"group", "impact"}}));
    QVERIFY(tool.invoke({{"action", "disable"}, {"modId", "api"}})
                .contains("error"));
    auto bad = release;
    bad.files[0].hashes["sha512"] = QString(128, '0');
    f.t.index.rememberRelease({"modrinth", "consumer", "consumer1"}, bad);
    const auto unconfirmed =
        tool.invoke({{"action", "dependents"}, {"modId", "provider"}});
    QVERIFY(!containsRow(unconfirmed, {{"consumer", "consumer"}}));
    QVERIFY(unconfirmed["unverifiedManifests"].toInt() > 0);
    QVERIFY(f.downloads.requests.isEmpty());
  }

  void batchPreviewApplyUndo() {
    fixture::Fixture f;
    f.add("alpha", 1, "alpha-v1.jar");
    f.add("alpha", 2, "alpha-v2.jar",
          {fixture::dep("lib"),
           fixture::dep("skip", {}, fixture::Kind::Optional)});
    f.add("bravo", 1, "bravo.jar");
    f.add("bravo", 2, "bravo.jar");
    f.add("lib", 1, "lib.jar");
    f.add("lib", 2, "unstable.jar");
    f.projects["lib"].releases.last().channel = ModRelease::Channel::Beta;
    f.add("skip", 1, "skip.jar");
    QVERIFY(f.install("alpha", true));
    QVERIFY(f.install("bravo"));
    MockModrinth api(f);
    const auto oldIndex = fixture::read(f.t.instance.filePath("zml/mods.json"));
    const auto peer = fixture::read(f.peer.filePath("mods/alpha-v1.jar"));
    const auto before = fixture::read(f.t.instance.filePath("mods/bravo.jar"));
    std::atomic_int protectedCount = 0;
    ModChangeGuards guards;
    guards.update = [&](const QDir &game, const auto &lock,
                        const auto &) -> ModUpdate::Result<void> {
      if (!lock || !lock->covers(game) || game != f.t.instance)
        return std::unexpected("wrong lease");
      ++protectedCount;
      return {};
    };
    const auto tools = toolsFor(targetFor(f, true, guards));
    const auto query = tools["mod_updates"];
    const auto check = query.invoke({});
    QCOMPARE(check["updatableProjects"].toInt(), 2);
    QVERIFY(containsRow(check, {{"selection", "alpha@alpha2"}}));
    const QJsonArray selection{"alpha@alpha2", "bravo@bravo2"};
    const auto preview =
        query.invoke({{"action", "preview"}, {"selection", selection}});
    QVERIFY2(preview["executable"].toBool(),
             qPrintable(QJsonDocument(preview).toJson()));
    QVERIFY(containsRow(
        preview,
        {{"type", "incoming"}, {"projectId", "lib"}, {"releaseId", "lib1"}}));
    QVERIFY(containsRow(preview, {{"type", "relationAdded"},
                                  {"projectId", "skip"},
                                  {"kind", "optional"}}));
    QVERIFY(
        !containsRow(preview, {{"type", "incoming"}, {"projectId", "skip"}}));
    QCOMPARE(preview["addedFiles"].toInt(), 2);
    QCOMPARE(preview["removedFiles"].toInt(), 1);
    QCOMPARE(preview["replacedFiles"].toInt(), 1);
    QVERIFY(preview["maxDownloadBytes"].toInteger() > 0);
    QVERIFY(!QJsonDocument(preview).toJson().contains(".jar"));
    const QJsonObject args{{"action", "update"}, {"selection", selection}};
    const auto review = tools["manage_mod"].preview(args);
    QVERIFY(review);
    QVERIFY(review->details.contains("alpha-v2.jar") &&
            review->details.contains("lib.jar"));
    QCOMPARE(protectedCount.load(), 0);
    QCOMPARE(fixture::read(f.t.instance.filePath("zml/mods.json")), oldIndex);
    QVERIFY(f.downloads.requests.isEmpty());
    const auto result = applyReview(*review);
    QCOMPARE(result["status"].toString(), "applied");
    QCOMPARE(result["selected"].toInt(), 2);
    QCOMPARE(protectedCount.load(), 1);
    QCOMPARE(f.downloads.requests.size(), 3);
    QVERIFY(!f.downloads.wrongThread);
    QVERIFY(!f.t.instance.exists("mods/alpha-v1.jar"));
    QVERIFY(f.t.instance.exists("mods/alpha-v2.jar") &&
            f.t.instance.exists("mods/lib.jar"));
    QVERIFY(!f.t.instance.exists("mods/skip.jar") &&
            !f.t.instance.exists("mods/unstable.jar"));
    QCOMPARE(fixture::read(f.peer.filePath("mods/alpha-v1.jar")), peer);
    const auto requests = api.api.queries.size();
    const auto undo = tools["undo_mod_update"];
    QVERIFY(!undo.preview({{"undoRef", QString(24, 'a')}}));
    const auto undoArgs = undoArguments(tools);
    const auto back = undo.preview(undoArgs);
    QVERIFY(back);
    QCOMPARE(applyReview(*back)["status"].toString(), "applied");
    QCOMPARE(protectedCount.load(), 2);
    QCOMPARE(fixture::read(f.t.instance.filePath("mods/bravo.jar")), before);
    QCOMPARE(fixture::read(f.t.instance.filePath("mods/alpha-v1.jar")), peer);
    QVERIFY(!f.t.instance.exists("mods/alpha-v2.jar") &&
            !f.t.instance.exists("mods/lib.jar"));
    QVERIFY(!undo.preview(undoArgs));
    QCOMPARE(f.downloads.requests.size(), 3);
    QCOMPARE(api.api.queries.size(), requests);
  }

  void curseForgeBatchAndPermissionRecheck() {
    cfTest::Scene f;
    f.addFile(11, 101, "a.jar");
    f.addFile(11, 102, "a2.jar", {cfTest::dep(13), cfTest::dep(14, 2)});
    f.addFile(12, 201, "b.jar");
    f.addFile(12, 202, "b2.jar");
    f.addFile(13, 301, "required.jar");
    f.addFile(13, 302, "beta.jar");
    f.files[302]["releaseType"] = 2;
    f.files[202]["releaseType"] = 2;
    f.addFile(14, 401, "optional.jar");
    QVERIFY(f.installFile(101, true));
    QVERIFY(f.installFile(201));
    const auto tools = toolsFor(targetFor(f));
    const auto query = tools["mod_updates"];
    const QJsonObject check{{"source", "curseforge"}};
    const auto stable = query.invoke(check);
    QCOMPARE(stable["updatableProjects"].toInt(), 1);
    const auto beta =
        query.invoke({{"source", "curseforge"}, {"channel", "beta"}});
    QCOMPARE(beta["updatableProjects"].toInt(), 2);
    QVERIFY(containsRow(beta, {{"selection", "12@202"}, {"channel", "beta"}}));
    const QJsonArray selection{"11@102", "12@202"};
    QJsonObject args{{"action", "preview"},
                     {"source", "curseforge"},
                     {"selection", selection}};
    const auto preview = query.invoke(args);
    QVERIFY2(preview["executable"].toBool(),
             qPrintable(QJsonDocument(preview).toJson()));
    QVERIFY(containsRow(preview, {{"type", "incoming"}, {"releaseId", "301"}}));
    QVERIFY(
        !containsRow(preview, {{"type", "incoming"}, {"releaseId", "401"}}));
    QVERIFY(f.downloads.requests.isEmpty());
    args["action"] = "update";
    const auto manager = tools["manage_mod"];
    const auto plan = manager.preview(args);
    QVERIFY(plan);
    const auto requests = f.api.received.size();
    f.mods[13]["allowModDistribution"] = false;
    QCOMPARE(applyReview(*plan)["status"].toString(), "failed");
    QVERIFY(f.api.received.size() > requests);
    QCOMPARE(f.read("mods/a.jar"), f.bytes[101]);
    QCOMPARE(f.read("mods/b.jar"), f.bytes[201]);
    QVERIFY(f.downloads.requests.isEmpty());
    QVERIFY(!manager.preview(args));
    f.mods[13]["allowModDistribution"] = true;
    const auto again = manager.preview(args);
    QVERIFY(again);
    QCOMPARE(applyReview(*again)["status"].toString(), "applied");
    QCOMPARE(f.downloads.requests.size(), 3);
    QCOMPARE(f.read("mods/a2.jar"), f.bytes[102]);
    QCOMPARE(f.read("mods/b2.jar"), f.bytes[202]);
    QCOMPARE(f.read("mods/required.jar"), f.bytes[301]);
    QCOMPARE(fixture::read(f.peer.filePath("mods/a.jar")), f.bytes[101]);
    QVERIFY(!f.t.instance.exists("mods/beta.jar") &&
            !f.t.instance.exists("mods/optional.jar"));
    const auto beforeUndo = f.api.received.size();
    QVERIFY(CurseForgeSource::setSessionKey({}));
    const auto undo = tools["undo_mod_update"].preview(undoArguments(tools));
    QVERIFY(undo);
    QCOMPARE(applyReview(*undo)["status"].toString(), "applied");
    QCOMPARE(f.api.received.size(), beforeUndo);
    QCOMPARE(f.read("mods/a.jar"), f.bytes[101]);
    QCOMPARE(f.read("mods/b.jar"), f.bytes[201]);
    QVERIFY(!f.t.instance.exists("mods/required.jar"));
  }

  void curseForgeInstallAndRestrictions() {
    cfTest::Scene f;
    f.addFile(11, 101, "root.jar", {cfTest::dep(12)});
    f.addFile(12, 201, "lib.jar");
    const auto tools = toolsFor(targetFor(f));
    QJsonObject args{{"source", "curseforge"},
                     {"action", "install"},
                     {"projectId", "11"},
                     {"releaseId", "101"}};
    const auto manage = tools["manage_mod"];
    const auto original = f.files[101];
    for (const auto &deny : QList<QJsonObject>{
             {{"downloadUrl", ""}},
             {{"downloadUrl", "https://example.invalid/file.jar"}},
             {{"isServerPack", true}},
             {{"isEarlyAccessContent", true}},
             {{"isAvailable", false}},
             {{"fileStatus", 2}},
             {{"hashes", QJsonArray{}}},
             {{"gameVersions", QJsonArray{"1.21", "Forge"}}},
             {{"fileName", "../escape.jar"}},
             {{"fileName", "fake\nrow.jar"}}}) {
      f.files[101] = original;
      for (auto it = deny.begin(); it != deny.end(); ++it)
        f.files[101][it.key()] = it.value();
      QVERIFY(!manage.preview(args));
    }
    f.files[101] = original;
    const auto preview = manage.preview(args);
    QVERIFY(preview);
    QVERIFY(preview->details.contains("CurseForge") &&
            preview->details.contains("lib.jar"));
    f.files[101]["dependencies"] = QJsonArray{};
    QCOMPARE(applyReview(*preview)["status"].toString(), "failed");
    QVERIFY(f.downloads.requests.isEmpty());
    f.files[101] = original;
    const auto valid = manage.preview(args);
    QVERIFY(valid);
    QCOMPARE(applyReview(*valid)["status"].toString(), "applied");
    QCOMPARE(f.read("mods/root.jar"), f.bytes[101]);
    QCOMPARE(f.read("mods/lib.jar"), f.bytes[201]);
    QCOMPARE(f.downloads.requests.size(), 2);
    QVERIFY(!manage.preview(args));
  }

  void conflictAndMissingDependency() {
    fixture::Fixture f;
    f.add("base", 1, "base.jar");
    f.add("base", 2, "base2.jar");
    f.add("consumer", 1, "consumer.jar",
          {fixture::dep("base", "base1"), fixture::dep("helper")});
    f.add("helper", 1, "helper.jar");
    QVERIFY(f.install("base"));
    QVERIFY(f.install("consumer"));
    MockModrinth api(f);
    const auto tools = toolsFor(targetFor(f));
    const auto query = tools["mod_updates"];
    const auto conflict = query.invoke(
        {{"action", "preview"}, {"selection", QJsonArray{"base@base2"}}});
    QVERIFY(conflict["blocked"].toBool());
    QVERIFY(!conflict["executable"].toBool());
    QVERIFY(containsRow(conflict, {{"type", "retainedReverse"},
                                   {"consumer", "consumer"},
                                   {"releaseId", "base1"},
                                   {"proposedReleaseId", "base2"}}));
    QVERIFY(!tools["manage_mod"].preview(
        {{"action", "update"}, {"projectId", "base"}, {"releaseId", "base2"}}));
    const auto required = query.invoke({{"action", "dependencies"}});
    QVERIFY(required["executable"].toBool());
    QVERIFY(
        containsRow(required, {{"type", "incoming"}, {"projectId", "helper"}}));
    const auto repair =
        tools["manage_mod"].preview({{"action", "repair_dependencies"}});
    QVERIFY(repair);
    QVERIFY(f.downloads.requests.isEmpty());
    QCOMPARE(applyReview(*repair)["status"].toString(), "applied");
    QVERIFY(f.t.instance.exists("mods/base.jar") &&
            !f.t.instance.exists("mods/base2.jar"));
    QVERIFY(f.t.instance.exists("mods/helper.jar"));
    QCOMPARE(query.invoke({{"action", "dependencies"}})["status"].toString(),
             "unchanged");
    const auto disable = tools["manage_mod"].preview(
        {{"action", "disable"}, {"modId", "helper"}});
    QVERIFY(disable);
    QCOMPARE(applyReview(*disable)["status"].toString(), "applied");
    QVERIFY(!tools["manage_mod"].preview({{"action", "repair_dependencies"}}));
    QVERIFY(f.t.instance.exists("zml/disabled-mods/helper.jar"));
    QCOMPARE(f.downloads.requests.size(), 1);
  }

  void dependencyInstallAndUpdateGuards() {
    fixture::Fixture f;
    f.add("base", 1, "old.jar", {fixture::dep("helper")});
    f.add("base", 2, "new.jar", {fixture::dep("helper")});
    f.add("helper", 1, "helper.jar");
    QVERIFY(f.install("base"));
    MockModrinth api(f);
    std::atomic_int installs = 0, updates = 0;
    std::atomic_bool permitAdd = false;
    ModChangeGuards guards;
    guards.install = [&](const auto &dir, const auto &lock,
                         const auto &) -> ModUpdate::Result<void> {
      if (!lock || !lock->covers(dir) || dir != f.t.instance)
        return std::unexpected("wrong lease");
      ++installs;
      if (!permitAdd)
        return std::unexpected("install snapshot refused");
      return {};
    };
    guards.update = [&](const auto &dir, const auto &lock,
                        const auto &) -> ModUpdate::Result<void> {
      if (lock && lock->covers(dir) && dir == f.t.instance)
        ++updates;
      return std::unexpected("update snapshot refused");
    };
    const auto manage = toolsFor(targetFor(f, true, guards))["manage_mod"];
    const QJsonObject repair{{"action", "repair_dependencies"}};
    const QJsonObject update{{"action", "update"},
                             {"selection", QJsonArray{"base@base2"}}};
    const auto tryApply = [&](const QJsonObject &args) {
      const auto plan = manage.preview(args);
      return plan ? applyReview(*plan)["status"].toString() : QString{};
    };
    QCOMPARE(tryApply(repair), "failed");
    QCOMPARE(tryApply(update), "failed");
    QCOMPARE(installs.load(), 2);
    QCOMPARE(updates.load(), 0);
    permitAdd = true;
    QCOMPARE(tryApply(update), "failed");
    QCOMPARE(installs.load(), 3);
    QCOMPARE(updates.load(), 1);
    QVERIFY(f.downloads.requests.isEmpty());
    QVERIFY(!f.t.instance.exists("mods/helper.jar"));
    QCOMPARE(tryApply(repair), "applied");
    QCOMPARE(installs.load(), 4);
    QCOMPARE(updates.load(), 1);
    QVERIFY(f.t.instance.exists("mods/helper.jar"));
    // 所需前置已存在，只改名更新原项目，不能再次触发安装快照。
    QCOMPARE(tryApply(update), "failed");
    QCOMPARE(installs.load(), 4);
    QCOMPARE(updates.load(), 2);
    QCOMPARE(f.downloads.requests.size(), 1);
    QVERIFY(f.t.instance.exists("mods/old.jar"));
    QVERIFY(!f.t.instance.exists("mods/new.jar"));
  }

  void protectedAndStaleOperations() {
    fixture::Fixture f;
    f.add("demo", 1, "old.jar");
    f.add("demo", 2, "new.jar");
    QVERIFY(f.install("demo"));
    MockModrinth api(f);
    const QJsonObject args{
        {"action", "update"}, {"projectId", "demo"}, {"releaseId", "demo2"}};
    ModChangeGuards guards;
    guards.update = [](const auto &, const auto &,
                       const auto &) -> ModUpdate::Result<void> {
      return std::unexpected("fixture snapshot refused");
    };
    const auto blocked =
        toolsFor(targetFor(f, true, guards))["manage_mod"].preview(args);
    QVERIFY(blocked);
    QCOMPARE(applyReview(*blocked)["status"].toString(), "failed");
    const auto tools = toolsFor(targetFor(f));
    const auto valid = tools["manage_mod"].preview(args);
    QVERIFY(valid);
    {
      const auto held = InstanceModLock::acquire(f.t.instance);
      QVERIFY(held);
      QCOMPARE(applyReview(*valid)["status"].toString(), "failed");
      QVERIFY(!tools["manage_mod"].preview(args));
    }
    std::stop_source stop;
    stop.request_stop();
    QCOMPARE(applyReview(*valid, stop.get_token())["status"].toString(),
             "failed");
    QVERIFY(f.downloads.requests.isEmpty());
    QVERIFY(f.t.instance.exists("mods/old.jar"));
    QVERIFY(addLocal(f, "other.jar", manifest("other")));
    QCOMPARE(applyReview(*valid)["status"].toString(), "failed");
    QVERIFY(f.downloads.requests.isEmpty());
    QVERIFY(!tools["manage_mod"].preview(args));
  }

  void realChatApprovalAndUndo() {
    cfTest::Scene f;
    f.addFile(11, 101, "one-old.jar");
    f.addFile(11, 102, "one-next.jar");
    f.addFile(12, 201, "two-old.jar");
    f.addFile(12, 202, "two-next.jar");
    QVERIFY(f.installFile(101));
    QVERIFY(f.installFile(201));
    AppContext context;
    DotMinecraft root(context);
    root.dotMinecraftDirectory = f.t.root;
    root.modHashIndex = f.t.hashes;
    Instance game(context);
    game.directory = game.instanceDirectory = f.t.instance;
    game.minecraftDirectory = f.t.root;
    game.requiredVersion = f.t.spec;
    game.mods = f.t.index;
    root.instances.append(game);
    // 相同索引不能让根目录以外的路径出现在选择器中。
    const QDir outside(f.temp.filePath("unselected"));
    QVERIFY(outside.mkpath("."));
    game.directory = game.instanceDirectory = outside;
    root.instances.append(game);
    context.minecraftDirs.append(root);
    const auto targets = instanceTargets(context, {&f.downloads, {}, {}});
    QCOMPARE(targets.size(), 1);
    QCOMPARE(targets.first().directory, f.t.instance.absolutePath());
    const auto probe = toolsFor(targets.first())["mod_impact"].invoke(
        {{"action", "compatibility"}});
    QCOMPARE(probe["enabled"].toInt(), 2);
    QCOMPARE(probe["loader"].toString(), "fabric");
    Chat chat;
    QVERIFY(chat.open(targets.first()));
    QSignalSpy changed(&chat.page, &ChatPage::instanceModsChanged);
    const QJsonObject args{{"source", "curseforge"},
                           {"action", "update"},
                           {"selection", QJsonArray{"11@102", "12@202"}}};
    const auto before = f.read("zml/mods.json");
    chat.ask("manage_mod", args);
    QTRY_VERIFY(chat.card());
    QVERIFY(chat.details().contains("CurseForge") &&
            chat.details().contains("11@102"));
    QVERIFY(f.api.received.isEmpty());
    chat.decide(false);
    QTRY_VERIFY(chat.picker->isEnabled());
    QCOMPARE(chat.last()["status"].toString(), "declined");
    QVERIFY(f.api.received.isEmpty() && f.downloads.requests.isEmpty());

    auto preview = args;
    preview["action"] = "preview";
    chat.ask("mod_updates", preview);
    QTRY_VERIFY(chat.card());
    QVERIFY(chat.details().contains("CurseForge") &&
            chat.details().contains("11@102"));
    chat.decide(true);
    QTRY_VERIFY(chat.picker->isEnabled());
    QVERIFY(chat.last()["previewOnly"].toBool() &&
            chat.last()["executable"].toBool());
    QCOMPARE(chat.last()["selected"].toInt(), 2);
    QCOMPARE(changed.size(), 0);
    QCOMPARE(f.read("zml/mods.json"), before);
    QVERIFY(f.downloads.requests.isEmpty());

    chat.ask("manage_mod", args);
    QTRY_VERIFY(chat.card());
    chat.decide(true);
    QTRY_VERIFY(chat.card());
    QVERIFY(chat.details().contains("one-next.jar") &&
            chat.details().contains("two-next.jar"));
    QVERIFY(!f.api.received.isEmpty() && f.downloads.requests.isEmpty());
    chat.decide(false);
    QTRY_VERIFY(chat.picker->isEnabled());
    QCOMPARE(chat.last()["status"].toString(), "declined");
    QCOMPARE(f.read("zml/mods.json"), before);
    QCOMPARE(changed.size(), 0);
    QVERIFY(f.downloads.requests.isEmpty());

    chat.ask("manage_mod", args);
    QTRY_VERIFY(chat.card());
    chat.decide(true);
    QTRY_VERIFY(chat.card());
    QVERIFY(f.downloads.requests.isEmpty());
    chat.decide(true);
    QTRY_VERIFY_WITH_TIMEOUT(chat.picker->isEnabled(), 15000);
    QCOMPARE(chat.last()["status"].toString(), "applied");
    QCOMPARE(changed.size(), 1);
    QCOMPARE(changed.first().first().toString(), f.t.instance.absolutePath());
    QCOMPARE(f.read("mods/one-next.jar"), f.bytes[102]);
    QCOMPARE(f.read("mods/two-next.jar"), f.bytes[202]);
    QCOMPARE(f.downloads.requests.size(), 2);
    const auto queries = f.api.received.size();
    chat.ask("mod_impact", {{"action", "undo_preview"}});
    QTRY_VERIFY(chat.card());
    chat.decide(true);
    QTRY_VERIFY(chat.picker->isEnabled());
    const auto ref = chat.last()["undoRef"].toString();
    QCOMPARE(ref.size(), 24);
    chat.ask("undo_mod_update", {{"undoRef", ref}});
    QTRY_VERIFY(chat.card());
    QVERIFY(chat.details().contains("one-old.jar") &&
            chat.details().contains("two-old.jar"));
    chat.decide(false);
    QTRY_VERIFY(chat.picker->isEnabled());
    QCOMPARE(chat.last()["status"].toString(), "declined");
    QCOMPARE(changed.size(), 1);
    QCOMPARE(f.read("mods/one-next.jar"), f.bytes[102]);
    QCOMPARE(f.api.received.size(), queries);
    chat.ask("undo_mod_update", {{"undoRef", ref}});
    QTRY_VERIFY(chat.card());
    chat.decide(true);
    QTRY_VERIFY(chat.picker->isEnabled());
    QCOMPARE(chat.last()["action"].toString(), "undo_update");
    QCOMPARE(chat.last()["status"].toString(), "applied");
    QCOMPARE(f.api.received.size(), queries);
    QCOMPARE(f.downloads.requests.size(), 2);
    QCOMPARE(changed.size(), 2);
    QCOMPARE(f.read("mods/one-old.jar"), f.bytes[101]);
    QCOMPARE(f.read("mods/two-old.jar"), f.bytes[201]);
    QCOMPARE(QKeychain::fixture.reads, 0);
    QCOMPARE(QKeychain::fixture.writes, 0);
    QCOMPARE(QKeychain::fixture.deletions, 0);
    for (const auto &request : chat.model.requests) {
      const auto bytes = QJsonDocument(request).toJson();
      QVERIFY(!bytes.contains(f.temp.path().toUtf8()) &&
              !bytes.contains("mock-token") && !bytes.contains("forgecdn") &&
              !bytes.contains("one-next.jar") &&
              !bytes.contains("one-old.jar") &&
              !bytes.contains("last-mod-update"));
    }
  }

  void failedSecondTransferPreservesBoth() {
    fixture::Fixture f;
    f.add("apple", 1, "one-old.jar");
    f.add("apple", 2, "one-next.jar");
    f.add("berry", 1, "two-old.jar");
    f.add("berry", 2, "two-next.jar");
    QVERIFY(f.install("apple", true));
    QVERIFY(f.install("berry"));
    MockModrinth api(f);
    const auto tools = toolsFor(targetFor(f));
    const auto old = [&](const QString &name) {
      return fixture::read(f.t.instance.filePath(name));
    };
    const auto before = old("zml/mods.json");
    const auto one = old("mods/one-old.jar");
    const auto two = old("mods/two-old.jar");
    const auto review = tools["manage_mod"].preview(
        {{"action", "update"},
         {"selection", QJsonArray{"apple@apple2", "berry@berry2"}}});
    QVERIFY(review);
    // 故意破坏第二个暂存文件，校验失败时前一个也不能写进实例。
    f.downloads.during = [&] {
      if (f.downloads.requests.size() == 2)
        f.downloads.payloads[f.downloads.requests.last()] = "fixture-corrupted";
    };
    QCOMPARE(applyReview(*review)["status"].toString(), "failed");
    QCOMPARE(f.downloads.requests.size(), 2);
    QCOMPARE(old("mods/one-old.jar"), one);
    QCOMPARE(old("mods/two-old.jar"), two);
    QCOMPARE(fixture::read(f.peer.filePath("mods/one-old.jar")), one);
    QCOMPARE(old("zml/mods.json"), before);
    QVERIFY(!f.t.instance.exists("mods/one-next.jar"));
    QVERIFY(!f.t.instance.exists("mods/two-next.jar"));
    QVERIFY(!f.t.instance.exists("zml/last-mod-update.json"));
    QVERIFY(tools["mod_impact"]
                .invoke({{"action", "undo_preview"}})
                .contains("error"));
  }

  void undoBoundToOriginalReceipt() {
    fixture::Fixture f;
    f.add("one", 1, "old.jar");
    f.add("one", 2, "new.jar");
    QVERIFY(f.install("one"));
    MockModrinth api(f);
    const auto tools = toolsFor(targetFor(f));
    const auto update = tools["manage_mod"].preview(
        {{"action", "update"}, {"projectId", "one"}, {"releaseId", "one2"}});
    QVERIFY(update);
    QCOMPARE(applyReview(*update)["status"].toString(), "applied");
    const auto queryCount = api.api.queries.size();
    const auto args = undoArguments(tools);
    const auto undo = tools["undo_mod_update"].preview(args);
    QVERIFY(undo);
    const auto path = f.t.instance.filePath("zml/last-mod-update.json");
    const auto receipt = fixture::read(path);
    const auto installed = fixture::read(f.t.instance.filePath("mods/new.jar"));
    const auto inventory =
        fixture::read(f.t.instance.filePath("zml/mods.json"));
    auto data = QJsonDocument::fromJson(receipt).object();
    auto files = data["files"].toObject();
    QVERIFY(files.contains("mods/new.jar") && files.contains("mods/old.jar"));
    const auto config = f.t.instance.filePath("config/test.json");
    QVERIFY(fixture::write(config, installed));
    // 保持历史槽 ID、大小和摘要有效，把文件范围扩到配置。整批必须拒绝。
    files["config/test.json"] = files.value("mods/new.jar");
    data["files"] = files;
    QVERIFY(fixture::write(path, QJsonDocument(data).toJson()));
    QVERIFY(ModUpdate::executable(ModUpdate::planUndo(f.t)));
    QVERIFY(tools["mod_impact"]
                .invoke({{"action", "undo_preview"}})
                .contains("error"));
    QVERIFY(!tools["undo_mod_update"].preview(args));
    QCOMPARE(applyReview(*undo)["status"].toString(), "failed");
    QCOMPARE(fixture::read(config), installed);
    QCOMPARE(fixture::read(f.t.instance.filePath("mods/new.jar")), installed);
    QCOMPARE(fixture::read(f.t.instance.filePath("zml/mods.json")), inventory);
    QVERIFY(!f.t.instance.exists("mods/old.jar"));
    // 同一路径的纯模组收据也不能沿用旧预览。
    files.remove("config/test.json");
    files.remove("mods/old.jar");
    data["files"] = files;
    QVERIFY(fixture::write(path, QJsonDocument(data).toJson()));
    QVERIFY(undoArguments(tools)["undoRef"].isString());
    QVERIFY(undoArguments(tools) != args);
    QVERIFY(!tools["undo_mod_update"].preview(args));
    QCOMPARE(applyReview(*undo)["status"].toString(), "failed");
    QCOMPARE(fixture::read(f.t.instance.filePath("mods/new.jar")), installed);
    QVERIFY(fixture::write(path, receipt));
    const auto valid = tools["undo_mod_update"].preview(args);
    QVERIFY(valid);
    QCOMPARE(applyReview(*valid)["status"].toString(), "applied");
    QCOMPARE(fixture::read(config), installed);
    QCOMPARE(api.api.queries.size(), queryCount);
    QCOMPARE(f.downloads.requests.size(), 1);
  }

  void packManagedAndMixedHistory() {
    cfTest::Scene f;
    f.addFile(11, 101, "pack-old.jar");
    f.addFile(11, 102, "pack-new.jar");
    const auto first =
        f.archive(cfTest::manifest("1.0", {cfTest::pin(11, 101)}),
                  {{"config/pack.txt", "before"}});
    QVERIFY(f.importOriginal(first));
    const auto associate = f.packPlan(first, true);
    QVERIFY(associate.executable());
    QCOMPARE(f.applyPlan(associate), QString{});
    const auto tools = toolsFor(targetFor(f));
    const auto check = tools["mod_updates"].invoke({{"source", "curseforge"}});
    QVERIFY2(!check.contains("error"),
             qPrintable(QJsonDocument(check).toJson()));
    QCOMPARE(check["updatableProjects"].toInt(), 0);
    QCOMPARE(check["retained"].toObject()["packManaged"].toInt(), 1);
    QVERIFY(
        !tools["manage_mod"].preview({{"source", "curseforge"},
                                      {"action", "update"},
                                      {"selection", QJsonArray{"11@102"}}}));
    QCOMPARE(f.read("mods/pack-old.jar"), f.bytes[101]);
    QVERIFY(f.downloads.requests.isEmpty());
    const auto second =
        f.archive(cfTest::manifest("2.0", {cfTest::pin(11, 102)}),
                  {{"config/pack.txt", "after"}});
    const auto updatePack = f.packPlan(second);
    QVERIFY(updatePack.executable());
    QCOMPARE(f.applyPlan(updatePack), QString{});
    QVERIFY(ModUpdate::executable(ModUpdate::planUndo(f.t)));
    const auto transfers = f.downloads.requests.size();
    const auto queries = f.api.received.size();
    QVERIFY(tools["mod_impact"]
                .invoke({{"action", "undo_preview"}})
                .contains("error"));
    QVERIFY(!tools["undo_mod_update"].preview({{"undoRef", QString(24, 'a')}}));
    QCOMPARE(f.read("config/pack.txt"), QByteArray("after"));
    QCOMPARE(f.read("mods/pack-new.jar"), f.bytes[102]);
    QCOMPARE(f.downloads.requests.size(), transfers);
    QCOMPARE(f.api.received.size(), queries);
  }

  void pagedDependencyAndUpdateResults() {
    fixture::Fixture f;
    QList<ModDependency> deps;
    for (int i = 0; i != 22; ++i)
      deps.append(fixture::dep("lib" + QString::number(i)));
    f.add("large", 1, "root.jar", deps);
    for (int i = 1; i <= 19; ++i)
      f.add("many", i, "version" + QString::number(i) + ".jar");
    QVERIFY(f.install("many"));
    MockModrinth api(f);
    const auto tools = toolsFor(targetFor(f));
    QJsonObject args{{"projectId", "large"}, {"releaseId", "large1"}};
    auto first = tools["mod_catalog"].invoke(args);
    QCOMPARE(first["release"].toObject()["dependencies"].toArray().size(), 20);
    QCOMPARE(first["nextOffset"].toInt(), 20);
    args["offset"] = first["nextOffset"];
    const auto last = tools["mod_catalog"].invoke(args);
    QCOMPARE(last["release"].toObject()["dependencies"].toArray().size(), 2);
    QVERIFY(!last.contains("nextOffset"));
    const auto check = tools["mod_updates"].invoke({});
    QCOMPARE(check["updatableProjects"].toInt(), 1);
    QCOMPARE(check["items"].toArray().size(), 16);
    QCOMPARE(check["total"].toInt(), 18);
    QCOMPARE(check["nextOffset"].toInt(), 16);
    const auto more =
        tools["mod_updates"].invoke({{"offset", check["nextOffset"]}});
    QCOMPARE(more["items"].toArray().size(), 2);
    QVERIFY(!more.contains("nextOffset"));
    QVERIFY(f.downloads.requests.isEmpty());
  }

  void cancelledWhileResolvingSource() {
    cfTest::Scene f;
    f.addFile(11, 101, "root.jar");
    f.addFile(11, 102, "latest.jar");
    QVERIFY(f.installFile(101));
    const auto tools = toolsFor(targetFor(f));
    std::stop_source stop;
    f.api.respond = [&](const auto &request) {
      stop.request_stop();
      return f.reply(request);
    };
    const auto result = tools["mod_updates"].invoke({{"source", "curseforge"}},
                                                    stop.get_token());
    QVERIFY(stop.stop_requested());
    QVERIFY(result.contains("error") && !result.contains("items"));
    QVERIFY(f.downloads.requests.isEmpty());
    QCOMPARE(f.read("mods/root.jar"), f.bytes[101]);
    QVERIFY(!f.t.instance.exists("mods/latest.jar"));
  }

  void sameIdsAreDistinctAcrossPlatforms() {
    cfTest::Scene f;
    f.addFile(10, 101, "cf.jar");
    QVERIFY(f.installFile(101));
    f.add("10", 1, "mr.jar");
    MockModrinth mr(f);
    const auto tools = toolsFor(targetFor(f));
    const auto catalog = tools["mod_catalog"];
    QJsonObject ref{
        {"source", "modrinth"}, {"projectId", "10"}, {"releaseId", "101"}};
    const auto state = [&] {
      return catalog.invoke(ref)["release"].toObject()["installed"].toObject();
    };
    const auto wrongSource = state();
    QVERIFY(wrongSource["known"].toBool());
    QVERIFY(!wrongSource["exact"].toBool());
    QCOMPARE(wrongSource["enabled"].toInt(), 0);
    const auto check = tools["mod_updates"].invoke({});
    QCOMPARE(check["retained"].toObject()["otherSource"].toInt(), 1);
    QVERIFY(f.api.received.isEmpty());
    ref["source"] = "curseforge";
    QCOMPARE(state()["exactEnabled"].toInt(), 1);
    const auto disable = tools["manage_mod"].preview(
        {{"action", "disable"}, {"modId", "test10"}});
    QVERIFY(disable);
    QCOMPARE(applyReview(*disable)["status"].toString(), "applied");
    const auto off = state();
    QCOMPARE(off["enabled"].toInt(), 0);
    QCOMPARE(off["exactEnabled"].toInt(), 0);
    QCOMPARE(off["exactDisabled"].toInt(), 1);
    const auto disabled =
        tools["mod_updates"].invoke({{"source", "curseforge"}});
    QCOMPARE(disabled["retained"].toObject()["disabled"].toInt(), 1);
    QVERIFY(f.downloads.requests.isEmpty());
  }

  void staleIndexDoesNotReportInstalled() {
    fixture::Fixture f;
    f.add("example", 1, "example.jar");
    QVERIFY(f.install("example"));
    MockModrinth api(f);
    const auto tools = toolsFor(targetFor(f));
    auto folder = instanceModDirectory(f.t.instance, true);
    QVERIFY(folder.rename("example.jar", "renamed.jar"));
    const auto info = tools["mod_catalog"].invoke(
        {{"projectId", "example"}, {"releaseId", "example1"}});
    QCOMPARE(info["installedBasis"].toString(), "unavailable");
    const auto release = info["release"].toObject();
    QVERIFY(release["compatible"].toBool());
    const auto status = release["installed"].toObject();
    QVERIFY(status["known"].isBool() && !status["known"].toBool());
    QVERIFY(!status.contains("enabled") && !status.contains("exact"));
    QVERIFY(f.t.index.trustedReleases().isEmpty());
    QVERIFY(tools["mod_updates"].invoke({}).contains("error"));
    QVERIFY(f.downloads.requests.isEmpty());
  }

  void installPreviewAndSnapshotGuard() {
    fixture::Fixture f;
    f.add("example", 1, "example.jar", {fixture::dep("library")});
    f.add("library", 1, "lib.jar");
    MockModrinth api(f);
    std::atomic_int protectedCount = 0;
    ModChangeGuards guards;
    guards.install = [&](const auto &game, const auto &lock,
                         const auto &) -> ModUpdate::Result<void> {
      if (lock && lock->covers(game) && game == f.t.instance)
        ++protectedCount;
      return std::unexpected("fixture refused");
    };
    const auto tools = toolsFor(targetFor(f, true, guards));
    QJsonObject args{{"action", "install_preview"},
                     {"projectId", "example"},
                     {"releaseId", "example1"}};
    const auto report = tools["mod_updates"].invoke(args);
    QVERIFY(report["previewOnly"].toBool() && report["executable"].toBool());
    QCOMPARE(report["addedFiles"].toInt(), 2);
    QVERIFY(
        containsRow(report, {{"type", "incoming"}, {"projectId", "library"}}));
    QCOMPARE(protectedCount.load(), 0);
    QVERIFY(f.downloads.requests.isEmpty());
    args["action"] = "install";
    const auto install = tools["manage_mod"].preview(args);
    QVERIFY(install);
    QCOMPARE(protectedCount.load(), 0);
    QCOMPARE(applyReview(*install)["status"].toString(), "failed");
    QCOMPARE(protectedCount.load(), 1);
    QVERIFY(f.downloads.requests.isEmpty());
    QVERIFY(!f.t.instance.exists("mods/example.jar"));
    QVERIFY(!f.t.instance.exists("mods/lib.jar"));
  }

  void rememberedQueriesStayWithTheirSource() {
    cfTest::Scene f;
    f.addFile(11, 101, "cf.jar");
    f.add("demo", 1, "demo.jar");
    MockModrinth mr(f);
    Chat chat;
    QVERIFY(chat.open(targetFor(f)));
    const QJsonObject first{{"projectId", "demo"}};
    chat.ask("mod_catalog", first);
    QTRY_VERIFY(chat.card());
    auto *allow = chat.card()->findChild<QCheckBox *>("rememberApproval");
    QVERIFY(allow && allow->text().contains("Modrinth") &&
            !allow->text().contains("CurseForge"));
    allow->click();
    chat.decide(true);
    QTRY_VERIFY(chat.picker->isEnabled());
    QCOMPARE(chat.last()["source"].toString(), "modrinth");
    const auto requests = mr.api.queries.size();
    QVERIFY(requests > 0);
    chat.ask("mod_catalog", {{"source", "curseforge"}, {"projectId", "11"}});
    QTRY_VERIFY(chat.card());
    auto *other = chat.card()->findChild<QCheckBox *>("rememberApproval");
    QVERIFY(other && other->text().contains("CurseForge") &&
            !other->isChecked());
    QVERIFY(f.api.received.isEmpty());
    chat.decide(false);
    QTRY_VERIFY(chat.picker->isEnabled());
    QCOMPARE(chat.last()["status"].toString(), "declined");
    chat.ask("mod_catalog", first);
    QTRY_VERIFY(chat.picker->isEnabled());
    QCOMPARE(chat.last()["source"].toString(), "modrinth");
    QVERIFY(mr.api.queries.size() > requests);
    QVERIFY(f.api.received.isEmpty() && f.downloads.requests.isEmpty());
  }
};
QTEST_MAIN(ModAssistantTest)
#include "ModAssistantTest.moc"
