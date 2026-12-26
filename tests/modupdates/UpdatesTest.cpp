#include "Fixture.hpp"
#include <QComboBox>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTreeWidget>

using namespace fixture;

class UpdatesTest : public QObject {
  Q_OBJECT
private slots:
  void candidateSelection() {
    Fixture f;
    f.add("alpha", 1, "old.jar");
    f.add("alpha", 2, "stable.jar");
    f.add("alpha", 3, "beta.jar");
    f.add("alpha", 4, "forge.jar");
    f.add("alpha", 5, "later.jar");
    f.add("alpha", 6, "../bad.jar");
    f.add("alpha", 7, "undated.jar");
    auto &versions = f.projects["alpha"].releases;
    versions[1].version = versions[0].version;
    versions[2].channel = Channel::Beta;
    versions[3].loaders = {"forge"};
    versions[4].minecraftVersions = {"1.22"};
    versions[6].publishedAt = {};
    QVERIFY(f.install("alpha"));
    QVERIFY(write(f.t.instance.filePath("mods/manual.jar"), jar("local", "1")));
    QVERIFY(write(f.t.instance.filePath("zml/disabled-mods/off.jar"),
                  jar("off", "1")));
    const auto source = f.source();
    const auto stable = checkMods(f.t, source, Channel::Stable);
    QVERIFY2(stable.errors.isEmpty(), qPrintable(stable.errors.join("\n")));
    QCOMPARE(stable.projects.size(), 1);
    QCOMPARE(stable.projects.first().upgrades.size(), 1);
    QCOMPARE(stable.projects.first().upgrades.first().releaseId, "alpha2");
    QCOMPARE(stable.notes.size(), 2);
    const auto beta = checkMods(f.t, source, Channel::Beta);
    QCOMPARE(beta.projects.first().upgrades.size(), 2);
    QCOMPARE(beta.projects.first().upgrades.first().releaseId, "alpha3");
    QVERIFY(!executable(planMods(stable, {{"old.jar", "alpha3"}}, source)));
    const auto plan = planMods(stable, {{"old.jar", "alpha2"}}, source);
    QVERIFY2(executable(plan), qPrintable(preview(plan)));
    QVERIFY(preview(plan).contains("alpha1") &&
            preview(plan).contains("alpha2"));
    QVERIFY(f.downloads.requests.isEmpty());
    QVERIFY(!f.t.instance.exists("mods/stable.jar"));
  }

  void sourceIntegrity() {
    Fixture f;
    const auto old = f.add("alpha", 1, "old.jar");
    const auto next = f.add("alpha", 2, "next.jar");
    QVERIFY(f.install("alpha"));
    auto source = f.source();
    QStringList cursors;
    enum class Reply { Normal, Loop, Duplicated, Mixed, WrongSource };
    Reply reply = Reply::Normal;
    source.lookup =
        [&](ModInfoQuery query) -> std::expected<ModInfo, ModSourceError> {
      cursors.append(query.cursor);
      auto page = f.projects.value("alpha");
      if (query.cursor.isEmpty()) {
        page.releases = {next};
        page.nextCursor = "second";
      } else {
        page.releases = {reply == Reply::Duplicated ? next : old};
        if (reply == Reply::Mixed)
          page.project.ref.projectId = "bravo";
        if (reply == Reply::WrongSource)
          page.project.ref.sourceId = "other";
        if (reply == Reply::Loop)
          page.nextCursor = "second";
      }
      return page;
    };
    auto catalog = checkMods(f.t, source, Channel::Stable);
    QVERIFY(catalog.errors.isEmpty());
    QCOMPARE(cursors, QStringList({"", "second"}));
    QCOMPARE(catalog.projects.size(), 1);
    QCOMPARE(catalog.projects.first().upgrades.first().releaseId, "alpha2");
    for (auto fault :
         {Reply::Loop, Reply::Duplicated, Reply::Mixed, Reply::WrongSource}) {
      cursors.clear();
      reply = fault;
      catalog = checkMods(f.t, source, Channel::Stable);
      QVERIFY(!catalog.errors.isEmpty());
      QCOMPARE(cursors.size(), 2);
      QVERIFY(!executable(planMods(catalog, {{"old.jar", "alpha2"}}, source)));
    }
    QVERIFY(f.downloads.requests.isEmpty());
  }

  void serviceFailures() {
    Fixture f;
    const auto jar = f.add("alpha", 1, "alpha.jar");
    const auto pack =
        f.add("pack", 1, "pack.mrpack", {}, f.pack(1, {{"config/x", "v1"}}));
    const auto digest = pack.files.first().hashes.value("sha512");
    const auto other = jar.files.first().hashes.value("sha512");
    Api api;
    QVERIFY(api.start(f));
    auto session = modrinth();
    QVERIFY(!session.archive(other));
    QVERIFY(session.archive(digest));
    api.replies["/version_file/" + other] =
        api.replies.value("/version_file/" + digest);
    QVERIFY(!session.archive(other));
    QVERIFY(!session.archive("bad"));
    QCOMPARE(api.queries.size(), 3);
    for (const auto &status : {QByteArray("429 Too Many Requests"),
                               QByteArray("503 Service Unavailable")}) {
      api.statuses["/project/alpha"] = status;
      auto batch = modrinth();
      const auto requests = api.queries.size();
      const auto first = batch.lookup({{"modrinth", "alpha", {}}, {}, {}});
      QVERIFY(!first);
      QVERIFY(!batch.lookup({{"modrinth", "pack", {}}, {}, {}}));
      QVERIFY(!batch.archive(digest));
      QCOMPARE(api.queries.size(), requests + 1);
      // 用户发起新检查时重新连接。单个项目下架不会阻塞其他查询。
      auto retry = modrinth();
      QVERIFY(!retry.lookup({{"modrinth", "absent", {}}, {}, {}}));
      QVERIFY(retry.archive(digest));
      QCOMPARE(api.queries.size(), requests + 3);
    }
  }

  void constraints() {
    Fixture f;
    f.add("alpha", 1, "alpha.jar");
    f.add("alpha", 2, "alpha.jar",
          {dep("helper"), dep("bridge"), dep("maybe", {}, Kind::Optional),
           dep("bundled", {}, Kind::Embedded)});
    f.add("bravo", 1, "bravo.jar", {dep("alpha", "alpha1")});
    f.add("bravo", 2, "b.jar", {dep("", "helper1")});
    f.add("helper", 1, "helper.jar", {dep("alpha", "alpha2")});
    f.add("helper", 2, "unused.jar", {dep("unused")});
    f.add("bridge", 1, "bridge.jar", {dep("helper", "helper1")});
    QVERIFY(f.install("alpha"));
    QVERIFY(f.install("bravo"));
    const auto one = f.select({{"alpha.jar", "alpha2"}});
    QVERIFY(!executable(one));
    QVERIFY2(preview(one).contains("bravo") && preview(one).contains("冲突"),
             qPrintable(preview(one)));
    const QMap<QString, QString> both{{"alpha.jar", "alpha2"},
                                      {"bravo.jar", "bravo2"}};
    const auto plan = f.select(both);
    QVERIFY2(executable(plan), qPrintable(preview(plan)));
    const auto text = preview(plan);
    QVERIFY(text.contains("helper1") && text.contains("bridge") &&
            text.contains("可选"));
    QVERIFY(!text.contains("unused.jar") && !text.contains("maybe.jar"));
    QCOMPARE(text.count("新增 · mods/helper.jar"), 1);
    QVERIFY(text.contains("移除关系"));
    f.projects["bravo"].releases.last().dependencies =
        QList{dep("helper", "helper2")};
    auto conflict = f.select(both);
    QVERIFY(!executable(conflict));
    QVERIFY(preview(conflict).contains("helper1") &&
            preview(conflict).contains("helper2"));
    f.projects["bravo"].releases.last().dependencies =
        QList{dep("alpha", "alpha2", Kind::Incompatible)};
    conflict = f.select(both);
    QVERIFY(!executable(conflict));
    QVERIFY(preview(conflict).contains("不兼容"));
    f.projects["bravo"].releases.last().dependencies.reset();
    QVERIFY(!executable(f.select(both)));
    f.projects["bravo"].releases.last().dependencies =
        QList<ModDependency>{{Kind::Required, {}, "external.jar"}};
    QVERIFY(!executable(f.select(both)));
    QVERIFY(f.downloads.requests.isEmpty());
  }

  void manifestConstraints() {
    Fixture f;
    qputenv("XDG_CACHE_HOME", f.temp.path().toUtf8());
    f.add("main", 1, "old.jar");
    f.add("main", 2, "main2.jar", {dep("helper")},
          zip({{"fabric.mod.json",
                R"({"id":"main","version":"2","depends":{"helper":"<3"}})"}}));
    f.add("main", 3, "main3.jar", {dep("unused")}, jar("main", "3"));
    f.add("unused", 1, "unused.jar");
    f.add("helper", 2, "helper2.jar", {}, jar("helper", "2"));
    f.add("helper", 3, "helper3.jar", {}, jar("helper", "3"));
    f.add(
        "retained", 1, "retained.jar", {},
        zip({{"fabric.mod.json",
              R"({"id":"retained","version":"1","depends":{"main":"<3"}})"}}));
    f.add("retained", 2, "not-selected.jar");
    QVERIFY(f.install("main"));
    QVERIFY(f.install("retained"));
    auto source = f.source();
    int reads = 0;
    source.ranges = [&](const QUrl &url, qint64 first, qint64 last) {
      ++reads;
      const auto bytes = f.downloads.payloads.value(url.toString());
      return DownloadRange{
          bytes.mid(first, last - first + 1), bytes.size(), {}};
    };
    const auto catalog = checkMods(f.t, source, Channel::Stable);
    const auto locked = planMods(catalog, {{"old.jar", "main3"}}, source);
    QVERIFY(!executable(locked));
    QVERIFY2(preview(locked).contains("<3"), qPrintable(preview(locked)));
    const QMap<QString, QString> automatic{{"old.jar", {}}};
    const auto plan = planMods(catalog, automatic, source);
    QVERIFY2(executable(plan), qPrintable(preview(plan)));
    const auto text = preview(plan);
    QVERIFY(text.contains("main2.jar") && text.contains("helper2.jar"));
    QVERIFY(!text.contains("unused") && !text.contains("main3.jar") &&
            !text.contains("helper3.jar") &&
            !text.contains("not-selected.jar"));
    QVERIFY(f.downloads.requests.isEmpty());
    const auto before = reads;
    const auto again = planMods(catalog, automatic, source);
    QCOMPARE(preview(again), text);
    QCOMPARE(reads, before);
    QCOMPARE(f.run(again), QString{});
    QVERIFY(f.t.instance.exists("mods/main2.jar"));
    QVERIFY(f.t.instance.exists("mods/helper2.jar"));
    QVERIFY(f.t.instance.exists("mods/retained.jar"));
    QCOMPARE(f.downloads.requests.size(), 2);
  }

  void manifestMismatch() {
    Fixture f;
    qputenv("XDG_CACHE_HOME", f.temp.path().toUtf8());
    f.add("changed", 1, "old.jar");
    const auto release =
        f.add("changed", 2, "new.jar", {}, jar("changed", "2"));
    QVERIFY(f.install("changed"));
    auto source = f.source();
    // 分段预览通过条目 CRC，但 CDN 给出的预览内容与之后校验通过的完整 JAR
    // 不同。
    const auto other = jar("changed", "3");
    QCOMPARE(other.size(), release.files.first().size);
    source.ranges = [&](const QUrl &, qint64 first, qint64 last) {
      return DownloadRange{
          other.mid(first, last - first + 1), other.size(), {}};
    };
    const auto catalog = checkMods(f.t, source, Channel::Stable);
    const auto plan = planMods(catalog, {{"old.jar", "changed2"}}, source);
    QVERIFY2(executable(plan), qPrintable(preview(plan)));
    const auto error = f.run(plan);
    QVERIFY2(error.contains("清单与预览不一致"), qPrintable(error));
    QVERIFY(f.t.instance.exists("mods/old.jar"));
    QVERIFY(!f.t.instance.exists("mods/new.jar"));
    QVERIFY(!f.t.instance.exists("zml/last-mod-update.json"));
  }

  void disabledAndUnknown() {
    Fixture f;
    f.add("alpha", 1, "alpha.jar");
    f.add("alpha", 2, "alpha2.jar", {dep("helper")});
    const auto helper = f.add("helper", 1, "helper.jar");
    QVERIFY(f.install("alpha"));
    const auto bytes = f.downloads.payloads.value(
        helper.files.first().urls.first().toString());
    QVERIFY(
        write(f.t.instance.filePath("zml/disabled-mods/renamed.jar"), bytes));
    const QMap<QString, QString> pick{{"alpha.jar", "alpha2"}};
    const auto plan = f.select(pick);
    QVERIFY(!executable(plan));
    QVERIFY(preview(plan).contains("禁用"));
    QVERIFY(
        QFile::rename(f.t.instance.filePath("zml/disabled-mods/renamed.jar"),
                      f.t.instance.filePath("mods/renamed.jar")));
    const auto reuse = f.select(pick);
    QVERIFY2(executable(reuse), qPrintable(preview(reuse)));
    QVERIFY(preview(reuse).contains("复用本地"));
    f.projects["alpha"].releases.last().dependencies =
        QList{dep("helper", {}, Kind::Incompatible)};
    QVERIFY(!executable(f.select(pick)));
  }

  void bulkRollbackAndUndo() {
    Fixture f;
    f.add("alpha", 1, "alpha.jar");
    const auto next = f.add("alpha", 2, "alpha.jar", {dep("common")});
    f.add("bravo", 1, "old.jar");
    const auto second = f.add("bravo", 2, "bravo.jar", {dep("common")});
    f.add("common", 1, "common.jar");
    QVERIFY(f.install("alpha", true));
    QVERIFY(f.install("bravo"));
    const auto instance = f.t.instance;
    const auto a = instance.filePath("mods/alpha.jar");
    const auto old = read(a);
    const auto oldIndex = read(instance.filePath("zml/mods.json"));
    const auto peer = f.peer.filePath("mods/alpha.jar");
    const auto same = [&] {
      return isSameFile(QFileInfo(a).filesystemFilePath(),
                        QFileInfo(peer).filesystemFilePath()) == true;
    };
    QVERIFY(same());
    const auto key =
        f.t.index.findByProject("modrinth", "alpha").first().libraryEntry;
    const auto plan =
        f.select({{"alpha.jar", "alpha2"}, {"old.jar", "bravo2"}});
    QVERIFY2(executable(plan), qPrintable(preview(plan)));
    const auto bUrl = second.files.first().urls.first().toString();
    const auto b = f.downloads.payloads.take(bUrl);
    const auto failure = f.run(plan);
    QVERIFY2(failure.contains("下载失败"), qPrintable(failure));
    QCOMPARE(f.downloads.requests.size(), 2);
    QVERIFY(same());
    QVERIFY(!instance.exists("mods/bravo.jar"));
    QVERIFY(instance.exists("mods/old.jar"));
    QCOMPARE(read(instance.filePath("zml/mods.json")), oldIndex);
    QVERIFY(!executable(planUndo(f.t)));
    f.downloads.payloads[bUrl] = b;
    f.downloads.requests.clear();
    const auto done = f.run(plan);
    QVERIFY2(done.isEmpty(), qPrintable(done));
    QVERIFY(!f.downloads.wrongThread);
    QVERIFY(!f.downloads.requests.contains(
        next.files.first().urls.first().toString()));
    QVERIFY(!same());
    QCOMPARE(read(peer), old);
    QVERIFY(!instance.exists("mods/old.jar"));
    QCOMPARE(read(instance.filePath("mods/bravo.jar")), b);
    QCOMPARE(f.t.index.records().size(), 3);
    QVERIFY(f.t.hashes.find(next.files.first().hashes["sha512"])
                .modFiles.contains(a));
    QCOMPARE(f.t.library().referenceCount(key).value(), 2u);
    const auto receipt = read(instance.filePath("zml/last-mod-update.json"));
    QVERIFY(!receipt.contains("https://") &&
            !receipt.contains(f.temp.path().toUtf8()));
    f.t.index.rebuild();
    auto undo = planUndo(f.t);
    QVERIFY2(executable(undo), qPrintable(preview(undo)));
    f.downloads.requests.clear();
    const auto undone = f.run(undo);
    QVERIFY2(undone.isEmpty(), qPrintable(undone));
    QVERIFY(same());
    QVERIFY(f.downloads.requests.isEmpty());
    QVERIFY(instance.exists("mods/old.jar"));
    QVERIFY(!instance.exists("mods/common.jar"));
    QCOMPARE(f.t.index.findByProject("modrinth", "alpha").first().releaseId,
             "alpha1");
    QCOMPARE(f.t.index.records().size(), 2);
    QVERIFY(!executable(planUndo(f.t)));
  }

  void historyReplacement() {
    Fixture f;
    f.add("alpha", 1, "one.jar");
    f.add("alpha", 2, "two.jar");
    auto third = f.add("alpha", 3, "three.jar");
    QVERIFY(f.install("alpha", true));
    const auto entry =
        f.t.index.findByProject("modrinth", "alpha").first().libraryEntry;
    QCOMPARE(f.run(f.select({{"one.jar", "alpha2"}})), QString{});
    const auto record = f.t.instance.filePath("zml/last-mod-update.json");
    const auto first = read(record);
    const auto backup =
        "zml/" + QJsonDocument::fromJson(first).object().value("id").toString();
    QVERIFY(f.t.instance.exists(backup + "/old/mods/one.jar"));
    auto undoFirst = planUndo(f.t);
    QVERIFY(executable(undoFirst));
    const auto next = f.select({{"two.jar", "alpha3"}});
    const auto key = third.files.first().urls.first().toString();
    const auto payload = f.downloads.payloads.take(key);
    QVERIFY(f.run(next).contains("下载失败"));
    QCOMPARE(read(record), first);
    QVERIFY(executable(planUndo(f.t)));
    f.downloads.payloads.insert(key, payload);
    QCOMPARE(f.run(next), QString{});
    QVERIFY(read(record) != first);
    QVERIFY(!f.t.instance.exists(backup));
    QVERIFY(f.peer.exists("mods/one.jar"));
    QCOMPARE(f.t.library().referenceCount(entry).value(), 1u);
    QVERIFY(!f.run(undoFirst).isEmpty());
    QVERIFY(f.t.instance.exists("mods/three.jar"));
    QCOMPARE(f.run(planUndo(f.t)), QString{});
    QVERIFY(f.t.instance.exists("mods/two.jar"));
    QVERIFY(!f.t.instance.exists("mods/one.jar"));
    QVERIFY(!f.t.instance.exists("mods/three.jar"));
    QVERIFY(!executable(planUndo(f.t)));
  }

  void indexFailure() {
    Fixture f(true);
    f.add("alpha", 1, "same.jar");
    f.add("alpha", 2, "same.jar");
    QVERIFY(f.install("alpha", true));
    const auto old = f.t.index.records();
    const auto plan = f.select({{"same.jar", "alpha2"}});
    QVERIFY(executable(plan));
    const auto index = f.t.instance.filePath("zml/custom.json");
    QVERIFY(QFile::rename(index, index + ".original"));
    QVERIFY(QDir().mkdir(index));
    auto failure = f.run(plan);
    QVERIFY2(failure.contains("索引"), qPrintable(failure));
    QCOMPARE(f.t.index.records(), old);
    QVERIFY(isSameFile(QFileInfo(f.t.instance.filePath("mods/same.jar"))
                           .filesystemFilePath(),
                       QFileInfo(f.peer.filePath("mods/same.jar"))
                           .filesystemFilePath()) == true);
    QVERIFY(!f.t.instance.exists("zml/last-mod-update.json"));
    QVERIFY(f.t.index.error().isEmpty());
  }

  void instanceIdentity() {
    Fixture f;
    f.add("alpha", 1, "alpha.jar");
    f.add("alpha", 2, "alpha2.jar");
    for (const bool asVersion : {false, true}) {
      f.t.versionAsInstance = asVersion;
      f.t.spec.managed = !asVersion;
      f.t.instance =
          QDir(f.temp.filePath(asVersion ? "versions/[Managed]ordinary"
                                         : "instances/[Managed]ordinary"));
      QVERIFY(f.t.instance.mkpath("zml"));
      if (asVersion)
        QVERIFY(write(f.t.instance.filePath(f.t.instance.dirName() + ".json"),
                      "{}"));
      const auto config = f.t.instance.filePath(asVersion ? "zml/version.json"
                                                          : "zml/config.json");
      QVERIFY(write(
          config,
          R"({"managed":false,"minecraftVersion":"1.21","fabricVersion":"0.16"})"));
      f.t.index.initialize(f.t.instance);
      QVERIFY(f.install("alpha"));
      const auto plan = f.select({{"alpha.jar", "alpha2"}});
      QVERIFY2(executable(plan), qPrintable(preview(plan)));
      QCOMPARE(f.run(plan), QString{});
      QCOMPARE(f.run(planUndo(f.t)), QString{});
      QVERIFY(f.t.instance.exists("mods/alpha.jar"));
    }
    f.t.instance = QDir(f.temp.filePath("versions/ordinary-name"));
    QVERIFY(f.t.instance.mkpath("zml"));
    f.t.index.initialize(f.t.instance);
    QVERIFY(f.install("alpha"));
    const auto version = f.t.instance.filePath("ordinary-name.json");
    QVERIFY(write(version, "{}"));
    const auto path = f.t.instance.filePath("zml/version.json");
    QVERIFY(write(path, R"({"managed":false})"));
    const auto plan = f.select({{"alpha.jar", "alpha2"}});
    QVERIFY(executable(plan));
    QVERIFY(QFile::remove(version));
    QVERIFY(f.run(plan).contains("已丢失"));
    QVERIFY(write(version, "{}"));
    QVERIFY(write(path, R"({"managed":true})"));
    QVERIFY(f.run(plan).contains("托管"));
    QVERIFY(!executable(f.select({{"alpha.jar", "alpha2"}})));
    QVERIFY(write(path, R"({"managed":"false"})"));
    QVERIFY(!executable(f.select({{"alpha.jar", "alpha2"}})));
    QVERIFY(write(path, R"({"managed":false})"));
    f.t.spec.managed = true;
    QVERIFY(!executable(f.select({{"alpha.jar", "alpha2"}})));
    QVERIFY(f.t.instance.exists("mods/alpha.jar"));
  }

  void staleRuntimeAndSource() {
    Fixture f;
    f.add("alpha", 1, "alpha.jar");
    f.add("alpha", 2, "new.jar");
    QVERIFY(f.install("alpha"));
    const auto plan = f.select({{"alpha.jar", "alpha2"}});
    QVERIFY(executable(plan));
    const auto &dir = f.t.instance;
    QVERIFY(QFile::remove(dir.filePath("zml/config.json")));
    QVERIFY(f.run(plan).contains("已丢失"));
    QVERIFY(write(dir.filePath("zml/config.json"),
                  R"({"minecraftVersion":"1.21","fabricVersion":"0.17"})"));
    QVERIFY(f.run(plan).contains("版本已改变"));
    QVERIFY(write(dir.filePath("zml/config.json"),
                  R"({"minecraftVersion":"1.21","fabricVersion":"0.16"})"));
    QVERIFY(write(dir.filePath("zml/modpack.json"), R"({"source":"other"})"));
    QVERIFY(f.run(plan).contains("modpack.json"));
    QVERIFY(f.downloads.requests.isEmpty());
    QVERIFY(executable(f.select({{"alpha.jar", "alpha2"}})));
  }

  void staleAndCancelled() {
    Fixture f;
    f.add("alpha", 1, "alpha.jar");
    const auto next = f.add("alpha", 2, "new.jar");
    QVERIFY(f.install("alpha"));
    const auto plan = f.select({{"alpha.jar", "alpha2"}});
    QVERIFY(executable(plan));
    {
      const auto lock = InstanceModLock::acquire(f.t.instance);
      QVERIFY(lock);
      QVERIFY(f.run(plan).contains("稍后"));
      QVERIFY(f.downloads.requests.isEmpty());
    }
    auto cancel = std::make_shared<std::atomic_bool>(false);
    f.downloads.during = [cancel] { cancel->store(true); };
    QVERIFY(f.run(plan, cancel).contains("取消"));
    QVERIFY(f.t.instance.exists("mods/alpha.jar"));
    QVERIFY(!f.t.instance.exists("mods/new.jar"));
    f.downloads.during = {};
    QVERIFY(
        write(f.t.instance.filePath("mods/manual.jar"), jar("manual", "1")));
    QVERIFY(f.run(plan).contains("改变"));
    QVERIFY(f.t.instance.exists("mods/alpha.jar"));
    QVERIFY(!f.t.instance.exists("mods/new.jar"));
    const auto fresh = f.select({{"alpha.jar", "alpha2"}});
    QCOMPARE(f.run(fresh), QString{});
    QVERIFY(executable(planUndo(f.t)));
    QVERIFY(QFile::remove(f.t.instance.filePath("mods/new.jar")));
    QVERIFY(write(f.t.instance.filePath("mods/new.jar"), "manually edited"));
    QVERIFY(!executable(planUndo(f.t)));
  }

  void pausedCancellation() {
    Fixture f;
    f.add("alpha", 1, "alpha.jar");
    f.add("alpha", 2, "new.jar");
    QVERIFY(f.install("alpha"));
    const auto plan = f.select({{"alpha.jar", "alpha2"}});
    auto cancel = std::make_shared<std::atomic_bool>(false);
    f.downloads.pause = true;
    f.downloads.during = [cancel] {
      QTimer::singleShot(10, [cancel] { cancel->store(true); });
    };
    QVERIFY(f.run(plan, cancel).contains("取消"));
    QVERIFY(f.downloads.paused);
    const auto transfer = f.downloads.paused->directory();
    QVERIFY(QDir(transfer).exists());
    QVERIFY(InstanceModLock::acquire(f.t.instance));
    QVERIFY(f.t.instance.exists("mods/alpha.jar"));
    QVERIFY(!f.t.instance.exists("mods/new.jar"));
    f.downloads.finishPaused();
    QTRY_VERIFY(!QDir(transfer).exists());
    QVERIFY(!f.t.instance.exists("mods/new.jar"));
    QVERIFY(!executable(planUndo(f.t)));
  }

  void digestAndIdentity() {
    Fixture f;
    f.add("alpha", 1, "alpha.jar");
    auto next = f.add("alpha", 2, "new.jar", {}, jar("local", "2"));
    QVERIFY(f.install("alpha"));
    QVERIFY(write(f.t.instance.filePath("mods/manual.jar"), jar("local", "1")));
    const auto plan = f.select({{"alpha.jar", "alpha2"}});
    QVERIFY(executable(plan));
    const auto url = next.files.first().urls.first().toString();
    auto &bytes = f.downloads.payloads[url];
    bytes[20] ^= 0x7f;
    QVERIFY(!f.run(plan).isEmpty());
    bytes[20] ^= 0x7f;
    const auto conflict = f.run(plan);
    QVERIFY2(conflict.contains("模组 ID local 重复"), qPrintable(conflict));
    QVERIFY(conflict.contains("manual.jar") && conflict.contains("new.jar"));
    QVERIFY(f.t.instance.exists("mods/alpha.jar"));
    QVERIFY(!f.t.instance.exists("mods/new.jar"));
    QVERIFY(f.t.instance.exists("mods/manual.jar"));
    const auto file = f.t.instance.filePath("mods/alpha.jar");
    const auto original = read(file);
    QVERIFY(QFile::remove(file));
    QVERIFY(write(file, original));
    QVERIFY(!f.run(plan).isEmpty());
    QCOMPARE(read(file), original);
  }

  void localPack() {
    Fixture f;
    const auto &game = f.t.instance;
    const auto file = f.temp.filePath("old.mrpack");
    const auto oldJar = jar("alpha", "1");
    const auto newJar = jar("alpha", "2");
    const QMap<QString, QByteArray> config{{"config/defaults.json", "old"},
                                           {"config/edited.txt", "old"},
                                           {"config/gone.txt", "old"}};
    const auto old = f.pack(1, config, {{"mods/a.jar", oldJar}});
    QVERIFY(write(file, old));
    QVERIFY(!executable(planPack(f.t, file, true)));
    for (auto it = config.cbegin(); it != config.cend(); ++it)
      QVERIFY(write(game.filePath(it.key()), it.value()));
    QVERIFY(write(game.filePath("mods/a.jar"), oldJar));
    f.t.index.rebuild();
    QVERIFY(write(game.filePath("saves/main/level.dat"), "world"));
    const auto init = planPack(f.t, file, true);
    QVERIFY2(executable(init), qPrintable(preview(init)));
    QCOMPARE(f.run(init), QString{});
    const auto baseline = read(game.filePath("zml/modpack.json"));
    QVERIFY(baseline.contains(hash(old).toUtf8()));
    QVERIFY(!baseline.contains("https://"));
    QVERIFY(!executable(planPack(f.t, file, true)));
    QVERIFY(write(game.filePath("config/edited.txt"), "local"));
    const auto newFile = f.temp.filePath("new.mrpack");
    const auto next = f.pack(2,
                             {{"config/defaults.json", "new"},
                              {"config/edited.txt", "upstream"},
                              {"saves/main/level.dat", "never replace"},
                              {"resourcepacks/ui.zip", "resource"}},
                             {{"mods/b.jar", newJar}});
    QVERIFY(write(newFile, next));
    const auto plan = planPack(f.t, newFile);
    QVERIFY2(executable(plan), qPrintable(preview(plan)));
    QVERIFY(preview(plan).contains("保留本地修改"));
    QVERIFY(preview(plan).contains("移除 · config/gone.txt"));
    QCOMPARE(read(game.filePath("mods/a.jar")), oldJar);
    QCOMPARE(f.run(plan), QString{});
    QCOMPARE(read(game.filePath("saves/main/level.dat")), "world");
    QCOMPARE(read(game.filePath("config/defaults.json")), "new");
    QCOMPARE(read(game.filePath("config/edited.txt")), "local");
    QCOMPARE(read(game.filePath("mods/b.jar")), newJar);
    QVERIFY(!game.exists("mods/a.jar"));
    QVERIFY(!game.exists("config/gone.txt"));
    auto undo = planUndo(f.t);
    QVERIFY2(executable(undo), qPrintable(preview(undo)));
    QCOMPARE(f.run(undo), QString{});
    QCOMPARE(read(game.filePath("zml/modpack.json")), baseline);
    QCOMPARE(read(game.filePath("mods/a.jar")), oldJar);
    QCOMPARE(read(game.filePath("config/gone.txt")), "old");
    QCOMPARE(read(game.filePath("config/edited.txt")), "local");
    QVERIFY(!game.exists("mods/b.jar"));
    QVERIFY(write(newFile, f.pack(3, config, {}, "0.17")));
    const auto mismatch = planPack(f.t, newFile);
    QVERIFY(!executable(mismatch));
    QVERIFY(preview(mismatch).contains("0.17"));
    QVERIFY(write(newFile, next));
    QVERIFY(write(game.filePath("mods/b.jar"), "occupied"));
    QVERIFY(!executable(planPack(f.t, newFile)));
  }

  void unsafePaths() {
    Fixture f;
    const auto &game = f.t.instance;
    const auto file = f.temp.filePath("old.mrpack");
    QVERIFY(write(game.filePath("config/a.txt"), "old"));
    QVERIFY(write(file, f.pack(1, {{"config/a.txt", "old"}})));
    QCOMPARE(f.run(planPack(f.t, file, true)), QString{});
    for (const auto *path :
         {"../out", "zml/config.json", "mods/../out.jar", "C:/bad"}) {
      QVERIFY(write(file, f.pack(2, {{path, "bad"}})));
      QVERIFY(!executable(planPack(f.t, file)));
    }
#ifndef Q_OS_WIN
    QVERIFY(QFile::link(f.peer.path(), game.filePath("config/link")));
    QVERIFY(write(file, f.pack(2, {{"config/link/file", "bad"}})));
    QVERIFY(!executable(planPack(f.t, file)));
    QVERIFY(!f.peer.exists("file"));
#endif
    const auto receipt = game.filePath("zml/last-mod-update.json");
    auto doc = QJsonDocument::fromJson(read(receipt)).object();
    doc["id"] = "../other";
    QVERIFY(write(receipt, QJsonDocument(doc).toJson()));
    QVERIFY(!executable(planUndo(f.t)));
  }

  void dialogMods();
  void dialogPacks();
};

void UpdatesTest::dialogMods() {
  Fixture f;
  f.add("alpha", 1, "alpha.jar");
  f.add("alpha", 2, "a2.jar");
  f.add("alpha", 3, "a3.jar");
  f.add("bravo", 1, "b.jar");
  f.add("bravo", 2, "b2.jar");
  QVERIFY(f.install("alpha"));
  QVERIFY(f.install("bravo"));
  Api api;
  QVERIFY(api.start(f));
  ModUpdatesDialog dialog(f.downloads, f.t, {}, {"alpha.jar"});
  QSignalSpy updated(&dialog, &ModUpdatesDialog::updated);
  QSignalSpy tasks(&dialog, &ModUpdatesDialog::taskAdded);
  dialog.show();
  auto *table = dialog.findChild<QTreeWidget *>("updateCandidates");
  auto *previewButton = dialog.findChild<QPushButton *>("previewUpdates");
  auto *applyButton = dialog.findChild<QPushButton *>("applyUpdates");
  auto *details = dialog.findChild<QPlainTextEdit *>("updateChanges");
  auto *mode = dialog.findChild<QComboBox *>("updateMode");
  QVERIFY(table && previewButton && applyButton && details && mode);
  QVERIFY(api.queries.isEmpty());
  QVERIFY(mode->isEnabled());
  mode->setCurrentIndex(3);
  QTRY_VERIFY(mode->isEnabled());
  QVERIFY(api.queries.isEmpty());
  mode->setCurrentIndex(0);
  QTest::mouseClick(dialog.findChild<QPushButton *>("checkUpdates"),
                    Qt::LeftButton);
  QTRY_COMPARE(table->topLevelItemCount(), 2);
  QCOMPARE(table->topLevelItem(0)->checkState(0), Qt::Checked);
  QCOMPARE(table->topLevelItem(1)->checkState(0), Qt::Unchecked);
  QVERIFY(!applyButton->isEnabled());
  QTest::mouseClick(previewButton, Qt::LeftButton);
  QTRY_VERIFY(applyButton->isEnabled());
  QVERIFY(details->toPlainText().contains("a3.jar"));
  QVERIFY(!details->toPlainText().contains("b2.jar"));
  auto *version =
      qobject_cast<QComboBox *>(table->itemWidget(table->topLevelItem(0), 2));
  QVERIFY(version && version->count() == 3 &&
          version->currentData().toString().isEmpty());
  version->setCurrentIndex(2);
  QVERIFY(!applyButton->isEnabled());
  QTest::mouseClick(dialog.findChild<QPushButton *>("clearUpdates"),
                    Qt::LeftButton);
  QCOMPARE(previewButton->text(), "检查依赖");
  QTest::mouseClick(previewButton, Qt::LeftButton);
  QTRY_VERIFY(previewButton->isEnabled());
  QCOMPARE(applyButton->text(), "补装必需前置");
  QVERIFY(!applyButton->isEnabled());
  QVERIFY(details->toPlainText().contains("未发现缺少"));
  QTest::mouseClick(dialog.findChild<QPushButton *>("selectAllUpdates"),
                    Qt::LeftButton);
  QCOMPARE(previewButton->text(), "预览变更");
  QTest::mouseClick(previewButton, Qt::LeftButton);
  QTRY_VERIFY(applyButton->isEnabled());
  QVERIFY(details->toPlainText().contains("a2.jar") &&
          details->toPlainText().contains("b2.jar"));
  const auto screenshot = qEnvironmentVariable("ZML_MODUPDATE_SCREENSHOT");
  if (!screenshot.isEmpty())
    QVERIFY(dialog.grab().save(screenshot));
  QVERIFY(f.downloads.requests.isEmpty());
  QTest::mouseClick(applyButton, Qt::LeftButton);
  QTRY_COMPARE(updated.size(), 1);
  QCOMPARE(tasks.size(), 2);
  QCOMPARE(tasks.at(0).first().value<DownloadTaskPtr>()->fileName(), "a2.jar");
  QCOMPARE(tasks.at(1).first().value<DownloadTaskPtr>()->fileName(), "b2.jar");
  QVERIFY(f.t.instance.exists("mods/a2.jar") &&
          f.t.instance.exists("mods/b2.jar"));
  mode->setCurrentIndex(3);
  QTRY_VERIFY(applyButton->isEnabled());
  QTest::mouseClick(applyButton, Qt::LeftButton);
  QTRY_COMPARE(updated.size(), 2);
  QVERIFY(f.t.instance.exists("mods/alpha.jar") &&
          f.t.instance.exists("mods/b.jar"));
  QCOMPARE(tasks.size(), 2);
  for (const auto &query : std::as_const(api.queries)) {
    QVERIFY(!query.contains("instances") && !query.contains("demo") &&
            !query.contains("alpha.jar"));
    QVERIFY(!query.contains("version_file"));
  }
}

void UpdatesTest::dialogPacks() {
  Fixture f;
  const auto old = f.pack(1, {{"config/setting.txt", "before"}});
  const auto next = f.pack(2, {{"config/setting.txt", "after"}});
  f.add("project", 1, "old.mrpack", {}, old);
  f.add("project", 2, "new.mrpack", {}, next);
  auto peer = f.t;
  peer.instance = f.peer;
  peer.index.initialize(f.peer);
  const auto archive = f.temp.filePath("old.mrpack");
  QVERIFY(write(archive, old));
  for (const auto &t : {f.t, peer}) {
    QVERIFY(write(t.instance.filePath("config/setting.txt"), "before"));
    QCOMPARE(f.run(planPack(t, archive, true)), QString{});
  }
  Api api;
  QVERIFY(api.start(f));
  ModUpdatesDialog dialog(f.downloads, f.t, {f.t, peer}, {});
  QSignalSpy updated(&dialog, &ModUpdatesDialog::updated);
  QSignalSpy tasks(&dialog, &ModUpdatesDialog::taskAdded);
  dialog.show();
  auto *mode = dialog.findChild<QComboBox *>("updateMode");
  auto *table = dialog.findChild<QTreeWidget *>("updateCandidates");
  auto *applyButton = dialog.findChild<QPushButton *>("applyUpdates");
  auto *details = dialog.findChild<QPlainTextEdit *>("updateChanges");
  QVERIFY(mode && table && details && applyButton);
  QTRY_VERIFY(mode->isEnabled());
  mode->setCurrentIndex(2);
  QVERIFY(api.queries.isEmpty());
  QTest::mouseClick(dialog.findChild<QPushButton *>("checkUpdates"),
                    Qt::LeftButton);
  QTRY_COMPARE(table->topLevelItemCount(), 2);
  QVERIFY(
      api.queries.contains("/version_file/" + hash(old) + "?algorithm=sha512"));
  QVERIFY(f.downloads.requests.isEmpty());
  QTest::mouseClick(dialog.findChild<QPushButton *>("previewUpdates"),
                    Qt::LeftButton);
  QTRY_VERIFY(applyButton->isEnabled());
  QCOMPARE(details->toPlainText().count("替换 · config/setting.txt"), 2);
  QCOMPARE(tasks.size(), 2);
  for (const auto &row : std::as_const(tasks))
    QCOMPARE(row.first().value<DownloadTaskPtr>()->fileName(), "new.mrpack");
  QCOMPARE(read(f.t.instance.filePath("config/setting.txt")), "before");
  QTest::mouseClick(applyButton, Qt::LeftButton);
  QTRY_COMPARE(updated.size(), 2);
  QCOMPARE(read(f.t.instance.filePath("config/setting.txt")), "after");
  QCOMPARE(read(peer.instance.filePath("config/setting.txt")), "after");
  mode->setCurrentIndex(3);
  QTRY_VERIFY(applyButton->isEnabled());
  QTest::mouseClick(applyButton, Qt::LeftButton);
  QTRY_COMPARE(updated.size(), 3);
  QCOMPARE(read(f.t.instance.filePath("config/setting.txt")), "before");
  QCOMPARE(read(peer.instance.filePath("config/setting.txt")), "after");
}

QTEST_MAIN(UpdatesTest)
#include "UpdatesTest.moc"
