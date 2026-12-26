#include "File/HardLink.hpp"
#include "ModLibrary/InstanceModManager.hpp"
#include "ModLibrary/InstanceMods.hpp"
#include "ModLibrary/ModInstaller.hpp"
#include "ModLibrary/ModMetadata.hpp"
#include "ModLibrary/ModProbe.hpp"
#include "ModSource/ModrinthSource.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QEventLoop>
#include <QFile>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QProcess>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <archive.h>
#include <archive_entry.h>

#define CHECK(expr)                                                            \
  do {                                                                         \
    if (!(expr)) {                                                             \
      qCritical() << "Failed" << __LINE__ << #expr;                            \
      return 1;                                                                \
    }                                                                          \
  } while (false)

class Downloads final : public DownloadManager {
public:
  int count = 0;
  bool live = false;
  QHash<QString, QByteArray> fixture;
  QNetworkAccessManager network;
  DownloadTaskPtr download(QStringList urls, QString dir,
                           QString file) override {
    ++count;
    auto task = DownloadTaskPtr::create(urls, dir, file);
    const auto store = [this, task](const QByteArray &bytes) {
      QFile output(QDir(task->directory()).filePath(task->fileName()));
      if (bytes.isEmpty() || !output.open(QIODevice::WriteOnly) ||
          output.write(bytes) != bytes.size() || !output.flush()) {
        updateTask(task, DownloadTask::State::Failed, 0, 0, "failed fixture");
        return;
      }
      output.close();
      updateTask(task, DownloadTask::State::Complete, bytes.size(),
                 bytes.size());
    };
    if (live) {
      QNetworkRequest request(QUrl(urls.first()));
      request.setTransferTimeout(15000);
      auto *reply = network.get(request);
      connect(reply, &QNetworkReply::finished, this, [reply, store] {
        store(reply->error() == QNetworkReply::NoError ? reply->readAll()
                                                       : QByteArray{});
        reply->deleteLater();
      });
    } else {
      store(fixture.value(urls.first()));
    }
    return task;
  }
  void refreshTask(const DownloadTaskPtr &) override {}
};

static ModInfo project(const QString &id, const QStringList &deps = {}) {
  ModInfo info;
  info.project = {{"test", id, {}}, id, {}, {}, {}};
  ModRelease release;
  release.releaseId = "v1";
  release.minecraftVersions = {"1.21.1"};
  release.loaders = {"fabric"};
  release.dependencies.emplace();
  for (const auto &dep : deps)
    release.dependencies->append(
        {ModDependency::Kind::Required, ModRef{"test", dep, {}}, {}});
  const auto bytes = id.toUtf8();
  const auto hash =
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha512).toHex();
  release.files.append({id + ".jar",
                        bytes.size(),
                        {{"sha512", hash}},
                        {QUrl("https://example.org/" + id)},
                        true});
  info.releases.append(release);
  return info;
}

template <class T> static T await(QFuture<T> future) {
  QEventLoop loop;
  QFutureWatcher<T> watcher;
  QObject::connect(&watcher, &QFutureWatcher<T>::finished, &loop,
                   &QEventLoop::quit);
  watcher.setFuture(future);
  if (!watcher.isFinished())
    loop.exec();
  return watcher.result();
}

static QByteArray makeZipBytes(const QList<QPair<QString, QByteArray>> &files) {
  QTemporaryDir temp;
  if (!temp.isValid())
    return {};
  const QString path = temp.filePath("fixture.jar");
  archive *out = archive_write_new();
  archive_write_set_format_zip(out);
  archive_write_open_filename(out, QFile::encodeName(path).constData());
  for (const auto &[name, content] : files) {
    archive_entry *entry = archive_entry_new();
    archive_entry_set_pathname(entry, name.toUtf8().constData());
    archive_entry_set_size(entry, content.size());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_write_header(out, entry);
    archive_write_data(out, content.constData(), content.size());
    archive_entry_free(entry);
  }
  archive_write_close(out);
  archive_write_free(out);
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly))
    return {};
  return f.readAll();
}

static bool writeBytes(const QString &path, const QByteArray &bytes) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
}

static ModRelease makeJarRelease(const QString &releaseId,
                                 const QString &version,
                                 const QString &fileName,
                                 const QStringList &mcVersions,
                                 const QStringList &loaders,
                                 const QByteArray &jarBytes,
                                 const QList<ModDependency> &deps = {}) {
  ModRelease release;
  release.releaseId = releaseId;
  release.version = version;
  release.minecraftVersions = mcVersions;
  release.loaders = loaders;
  release.dependencies = deps;
  const auto hash =
      QCryptographicHash::hash(jarBytes, QCryptographicHash::Sha512).toHex();
  release.files.append({fileName,
                        jarBytes.size(),
                        {{"sha512", hash}},
                        {QUrl("https://example.org/" + fileName)},
                        true});
  return release;
}

static int runProbeTests() {
  QTemporaryDir temp;
  CHECK(temp.isValid());
  QDir root(temp.path());
  ModHashIndex index;
  index.initialize(root, {});
  QList<QPair<QString, QByteArray>> files{
      {"fabric.mod.json",
       R"({"id":"parent","version":"2.1","depends":{"sodium":"0.6.x"}})"}};
  for (int i = 0; i < 250; ++i)
    files.append({"content/" + QString::number(i), QByteArray(32, 'a')});
  auto jar = makeZipBytes(files);
  CHECK(jar.size() > 10000);
  auto file =
      makeJarRelease("r", "display", "fixture.jar", {"1.21.1"}, {"fabric"}, jar)
          .files.first();
  QList<QPair<qint64, qint64>> calls;
  auto read = [&](const QUrl &, qint64 first,
                  qint64 last) -> std::expected<DownloadRange, QString> {
    calls.append({first, last});
    return DownloadRange{jar.mid(first, last - first + 1), jar.size(), "same"};
  };
  file.size = -1;
  auto remote = await(probeModAsync(file, index, read));
  CHECK(remote && !remote->local && remote->size == jar.size());
  CHECK(remote->metadata.version == "2.1" &&
        remote->metadata.relations.first().versionRange == "0.6.x");
  CHECK(calls.size() == 4 && calls.first().first == 0 &&
        calls.first().second == 0);
  qint64 transferred = 0;
  for (auto [first, last] : calls)
    transferred += last - first + 1;
  CHECK(transferred < jar.size());
  calls.clear();
  const auto digest = file.hashes["sha512"];
  QProcess child;
  child.start(QCoreApplication::applicationFilePath(),
              {"--cached", QCoreApplication::applicationName(), digest,
               QString::number(jar.size())});
  CHECK(child.waitForFinished() && child.exitStatus() == QProcess::NormalExit &&
        child.exitCode() == 0);
  file.size = jar.size() + 1;
  CHECK(!probeMod(file, index, {}));
  file.size = jar.size();
  file.urls = {QUrl("https://example.org/renewed?session=private")};
  file.hashes["sha512"] = digest.toUpper();
  CHECK(probeMod(file, index, read) && calls.isEmpty());
  auto cache =
      QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation) +
           "/mod-manifests/v1");
  const auto entries = cache.entryList({"*.cbor"}, QDir::Files);
  CHECK(entries.size() == 1);
  CHECK(writeBytes(cache.filePath(entries.first()), "truncated"));
  CHECK(!probeMod(file, index, {}));
  CHECK(probeMod(file, index, read) && calls.size() == 3 &&
        calls.first().first == file.size - 4096);
  CHECK(probeMod(file, index, {}));
  file.hashes["sha512"] = QString(128, 'a');
  CHECK(!probeMod(file, index, [&](const QUrl &, qint64, qint64) {
    return DownloadRange{jar, jar.size(), {}};
  }));
  int changes = 0;
  CHECK(!probeMod(file, index, [&](const QUrl &url, qint64 first, qint64 last) {
    auto reply = read(url, first, last);
    reply->etag = QByteArray::number(++changes);
    return reply;
  }));
  auto directory = jar.indexOf("PK\x01\x02");
  CHECK(directory > 0);
  jar[directory + 16] ^= 1; // CRC 与清单不符
  CHECK(!probeMod(file, index, read));
  jar[directory + 16] ^= 1;
  CHECK(!probeMod(file, index, {}));
  file.hashes["sha512"] = digest;
  CHECK(writeBytes(root.filePath("mods/renamed.jar"), jar));
  index.rebuild();
  calls.clear();
  auto local = await(probeModAsync(file, index, read));
  CHECK(local && local->local && calls.isEmpty());
  CHECK(local->metadata.relations == remote->metadata.relations);

  auto forge = makeZipBytes(
      {{"META-INF/mods.toml", R"toml(modLoader="javafml"
[[mods]]
modId="lib"
version="${file.jarVersion}"
[[dependencies.lib]]
modId="child"
mandatory=true
versionRange="[2,3)"
)toml"},
       {"META-INF/MANIFEST.MF",
        "Specification-Version: 1\r\nImplementation-Version: 4.2.0\r\n"}});
  file =
      makeJarRelease("f", "display", "forge.jar", {"1.21.1"}, {"forge"}, forge)
          .files.first();
  jar = forge;
  auto parsed = probeMod(file, index, read);
  CHECK(parsed && parsed->metadata.version == "4.2.0");
  CHECK(parsed->metadata.relations.first().versionRange == "[2,3)");
  return 0;
}

static int runConstraintTests() {
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const QDir root(temp.path()), target(root.filePath("mods"));
  ModHashIndex index;
  index.initialize(root, {});
  QHash<QString, ModInfo> projects;
  QHash<QString, QByteArray> jars;
  auto add = [&](QString name, QString version, QStringList deps,
                 QByteArray manifest) {
    auto &info = projects[name];
    if (info.project.ref.projectId.isEmpty())
      info.project = project(name).project;
    const auto bytes = makeZipBytes({{"fabric.mod.json", manifest}});
    const auto filename = name + version + ".jar";
    jars[filename] = bytes;
    auto rel = makeJarRelease(
        version, "display", filename, {"1.21.1"}, {"fabric"}, bytes,
        *project(name, deps).releases.front().dependencies);
    rel.publishedAt = QDateTime::fromSecsSinceEpoch(version.toInt());
    info.releases.append(rel);
  };
  add("root", "1", {"a", "b"}, R"({"id":"root","version":"1"})");
  add("a", "3", {"c", "old"},
      R"({"id":"a","version":"3","depends":{"api":">=3"}})");
  add("a", "2", {"c", "new"},
      R"({"id":"a","version":"2","depends":{"api":"2.x"}})");
  add("b", "1", {"c"},
      R"json({"id":"b","version":"1","depends":{"api":"[2,3)"}})json");
  add("c", "3", {}, R"({"id":"api","version":"3.0"})");
  add("c", "2", {}, R"({"id":"api","version":"2.5+mc1.21"})");
  add("old", "1", {}, R"({"id":"old","version":"1"})");
  add("new", "1", {}, R"({"id":"new","version":"1"})");
  auto solve = [&](const QHash<QString, QString> &pins = {}) {
    return resolveMods(
        {"test", "root", "1"}, {"1.21.1", "fabric"}, target, index, {},
        [&](ModInfoQuery query) { return projects.value(query.ref.projectId); },
        {}, pins,
        [&](const ModFile &file) -> std::optional<ModMetadata> {
          const auto &jar = jars[file.fileName];
          auto parsed = probeMod(
              file, index, [&](const QUrl &, qint64 first, qint64 last) {
                return DownloadRange{
                    jar.mid(first, last - first + 1), jar.size(), {}};
              });
          if (!parsed)
            return {};
          return parsed->metadata;
        });
  };
  auto plan = solve();
  CHECK(plan.unresolved.isEmpty() && plan.unverified.isEmpty());
  CHECK(plan.options.contains("test:new") &&
        !plan.options.contains("test:old"));
  CHECK(plan.files.size() == 5);
  for (const auto &f : plan.files)
    if (f.ref.projectId == "a" || f.ref.projectId == "c")
      CHECK(f.ref.releaseId == "2");
  CHECK(!solve({{"test:a", "3"}}).unresolved.isEmpty());
  CHECK(!solve({{"test:c", "3"}}).unresolved.isEmpty());
  projects["root"].releases.first().dependencies->prepend(
      {ModDependency::Kind::Required, ModRef{"test", "c", {}}, {}});
  projects["b"].releases.first().dependencies->first().target->releaseId = "2";
  CHECK(solve().unresolved.isEmpty());
  CHECK(!solve({{"test:c", "3"}}).unresolved.isEmpty());

  // 只读本地清单，已有上游约束必须优先于新版偏好。JAR 文件名与项目 ID 不同。
  projects["b"]
      .releases.first()
      .dependencies->first()
      .target->releaseId.clear();
  CHECK(writeBytes(
      target.filePath("existing.jar"),
      makeZipBytes(
          {{"fabric.mod.json",
            R"({"id":"existing","version":"1","depends":{"api":"<3"}})"}})));
  for (auto it = jars.cbegin(); it != jars.cend(); ++it)
    CHECK(writeBytes(root.filePath(".modlib/" + it.key()), it.value()));
  index.rebuild();
  InstanceModIndex installed;
  installed.initialize(root);
  int remoteCalls = 0;
  auto fromLocal = resolveMods(
      {"test", "root", "1"}, {"1.21.1", "fabric"}, target, index, {},
      [&](ModInfoQuery query) { return projects.value(query.ref.projectId); },
      installed, {},
      [&](const ModFile &) -> std::optional<ModMetadata> {
        ++remoteCalls;
        return {};
      });
  CHECK(remoteCalls == 0 && fromLocal.unresolved.isEmpty() &&
        fromLocal.unverified.isEmpty());
  CHECK(fromLocal.options.contains("test:new") &&
        !fromLocal.options.contains("test:old"));

  const auto selectApi = [&](const QString &fixed) {
    return resolveMods(
        {"test", "c", fixed}, {"1.21.1", "fabric"}, target, index, {},
        [&](ModInfoQuery query) { return projects.value(query.ref.projectId); },
        installed);
  };
  const auto automatic = selectApi({});
  CHECK(automatic.unresolved.isEmpty() && automatic.files.size() == 1);
  CHECK(automatic.files.first().ref.releaseId == "2");
  const auto pinned = selectApi("3");
  CHECK(!pinned.unresolved.isEmpty() &&
        pinned.unresolved.join(' ').contains("existing"));
  return 0;
}

static int runManagementTests() {
  QTemporaryDir workspace;
  CHECK(workspace.isValid());
  QDir root(workspace.path());
  const QDir a(root.filePath("instances/a")), b(root.filePath("versions/b"));
  CHECK(a.mkpath(".") && b.mkpath("."));
  const QDir active(a.filePath("mods")),
      disabled(a.filePath("zml/disabled-mods"));
  const QDir other(b.filePath("mods"));
  const auto jar = makeZipBytes(
      {{"fabric.mod.json",
        R"({"id":"moon","version":"1","name":"Moon","provides":["moon-api"]})"}});
  const auto file =
      makeJarRelease("release", "1", "moon.jar", {"1.21.1"}, {"fabric"}, jar)
          .files.first();
  const QString input = root.filePath(file.fileName);
  CHECK(writeBytes(input, jar));
  const QString path = active.filePath(file.fileName);
  const QString parked = disabled.filePath(file.fileName);
  const QString hash = file.hashes.value("sha512");
  ModHashIndex hashes;
  hashes.initialize(root, {a.path(), b.path()});
  ModLibrary library(root, hashes);
  const ModRef ref{"modrinth", "project", "release"};
  const auto first = library.install(ref, file, active, input);
  CHECK(first && library.install(ref, file, other));
  const auto entry = first->entryName;
  const auto stored = root.filePath(".modlib/" + entry);
  CHECK(library.referenceCount(entry) == 2);

  {
    InstanceModIndex index;
    index.initialize(a);
    InstanceModManager manager(a, library, index, "fabric");
    CHECK(!disabled.exists());
    const auto rows = manager.list();
    CHECK(rows.size() == 1 &&
          rows.first().storage == ModStorage::LibraryLinked);
    CHECK(rows.first().references == 2);
    auto row = rows.first().record;
    CHECK(row.libraryEntry == entry && row.modIds.size() == 2);
    row.sourceId = ref.sourceId;
    row.projectId = ref.projectId;
    row.releaseId = ref.releaseId;
    CHECK(index.upsert(row));
    InstanceModIndex secondPage;
    secondPage.initialize(a);
    CHECK(manager.setEnabled(row, false));
    CHECK(index.records().isEmpty() && secondPage.modIds().isEmpty());
    CHECK(secondPage.findByModId("moon-api", ModScope::Disabled).size() == 1);
    CHECK(index.findByProject("modrinth", "project", ModScope::All).size() ==
          1);
    CHECK(!QFile::exists(path) && QFile::exists(parked));
    CHECK(hashes.find(hash).disabledFiles == QStringList{parked});
    CHECK(hashes.find(hash).modFiles ==
          QStringList{other.filePath(file.fileName)});
    CHECK(library.referenceCount(entry) == 2 && library.collectUnused() == 0);
    CHECK(isSameFile(QFileInfo(stored).filesystemFilePath(),
                     QFileInfo(parked).filesystemFilePath()) == true);
    CHECK(!manager.uninstall(row)); // 缓存中的启用项已过期。
  }

  // 重启后从磁盘恢复来源、状态和库键，停用文件只出现在 disabledFiles。
  hashes.rebuild();
  CHECK(hashes.find(hash).disabledFiles == QStringList{parked});
  InstanceModIndex index;
  index.initialize(a);
  InstanceModManager manager(a, library, index, "fabric");
  const auto disabledMods = index.records(ModScope::Disabled);
  CHECK(disabledMods.size() == 1);
  const auto saved = disabledMods.first();
  CHECK(saved.releaseId == "release" && saved.libraryEntry == entry &&
        !saved.enabled);
  CHECK(!manager.importLocal(input));
  {
    auto held = InstanceModLock::acquire(a);
    CHECK(held && !InstanceModLock::acquire(a) && InstanceModLock::acquire(b));
    CHECK(!manager.setEnabled(saved, true) && !manager.uninstall(saved));
  }
  CHECK(writeBytes(path, jar));
  CHECK(manager.refresh());
  CHECK(manager.list().size() == 2 &&
        !manager.list().first().warnings.isEmpty());
  CHECK(!manager.setEnabled(saved, true));
  CHECK(manager.uninstall(index.records().first()));
  CHECK(QFile::exists(parked) && index.records(ModScope::All).size() == 1);
  CHECK(manager.setEnabled(saved, true));
  CHECK(index.findByModId("moon").size() == 1);
  CHECK(hashes.find(hash).disabledFiles.isEmpty());
  CHECK(manager.setEnabled(index.records().first(), false));
  CHECK(manager.uninstall(index.records(ModScope::Disabled).first()));
  CHECK(library.referenceCount(entry) == 1);
  CHECK(QFile::exists(other.filePath(file.fileName)));
  CHECK(library.uninstall(entry, other));
  CHECK(!QFile::exists(stored) && hashes.find(hash).disabledFiles.isEmpty());

  CHECK(manager.importLocal(input));
  CHECK(isSameFile(QFileInfo(path).filesystemFilePath(),
                   QFileInfo(input).filesystemFilePath()) == false);
  CHECK(manager.list().first().storage == ModStorage::Local);
  CHECK(hashes.find(hash).modFiles == QStringList{path});
  const auto alias = root.filePath("alias.jar");
  CHECK(writeBytes(alias, jar) && !manager.importLocal(alias));
  CHECK(manager.importWarnings({alias}).join(' ').contains("moon-api"));
  CHECK(writeBytes(root.filePath("broken.jar"), "not a zip"));
  CHECK(!manager.importLocal(root.filePath("broken.jar")));
  CHECK(!manager.importLocal(root.filePath("bad.exe")));
  const auto before = index.records().first();
  CHECK(QFile::rename(path, active.filePath("old.jar")));
  CHECK(writeBytes(path, jar));
  CHECK(!manager.uninstall(before) && !manager.setEnabled(before, false));
  CHECK(QFile::exists(path) && QFile::exists(input));
  CHECK(manager.refresh());
  CHECK(manager.list().size() == 2);
  CHECK(hashes.find(hash).modFiles.contains(active.filePath("old.jar")));
  CHECK(manager.list().first().warnings.join(' ').contains("moon-api"));
  for (const auto &record : index.records())
    CHECK(manager.uninstall(record));
  CHECK(index.records().isEmpty() && hashes.find(hash).modFiles.isEmpty());

  CHECK(library.install(ref, file, active, input));
  CHECK(manager.refresh());
  const auto managed = manager.list().first().record;
  CHECK(managed.libraryEntry == entry);
  auto wrongKey = managed;
  wrongKey.libraryEntry += "x";
  CHECK(!manager.uninstall(wrongKey) && QFile::exists(path));
  auto wrongName = managed;
  wrongName.fileName = "../moon.jar";
  CHECK(!manager.uninstall(wrongName));
  CHECK(QFile::remove(path) && writeBytes(path, jar));
  CHECK(!manager.uninstall(managed) && QFile::exists(path));
  CHECK(manager.refresh());
  CHECK(manager.list().first().storage == ModStorage::Local);
  CHECK(index.records().first().libraryEntry.isEmpty());
  CHECK(writeBytes(path, makeZipBytes({{"anything.txt", "new"}})));
  CHECK(manager.refresh());
  CHECK(!hashes.find(hash).modFiles.contains(path));
  CHECK(!hashes.hashes(path).isEmpty());
  CHECK(index.modIds().isEmpty());
  CHECK(QFile::remove(path) && manager.refresh());
  CHECK(hashes.hashes(path).isEmpty());
  CHECK(manager.importLocal(input));

#ifdef Q_OS_LINUX
  CHECK(a.rmdir("zml/disabled-mods"));
  CHECK(QFile::link(b.path(), disabled.path()));
  CHECK(!manager.setEnabled(index.records().first(), false));
  CHECK(!QFileInfo::exists(b.filePath("moon.jar")));
#endif
  return 0;
}

static int runBatchTests() {
  QTemporaryDir workspace;
  CHECK(workspace.isValid());
  const QDir root(workspace.path());
  const QDir instance(root.filePath("instances/batch"));
  CHECK(instance.mkpath("mods"));
  for (int n = 0; n < 300; ++n)
    CHECK(writeBytes(instance.filePath(QString("mods/file%1.jar").arg(n)),
                     QByteArray::number(n)));
  ModHashIndex hashes;
  hashes.initialize(root, {instance.path()});
  InstanceModIndex index;
  index.initialize(instance);
  InstanceModManager manager(instance, ModLibrary(root, hashes), index);
  const auto rows = manager.list();
  CHECK(rows.size() == 300);
  CHECK(writeBytes(instance.filePath("zml/disabled-mods/file0.jar"),
                   "already here"));
  const auto result = manager.apply(InstanceModManager::Action::Disable, rows);
  CHECK(result.completed == 299 && result.errors.size() == 1);
  CHECK(index.records().size() == 1 &&
        index.records().first().fileName == "file0.jar");
  CHECK(index.records(ModScope::Disabled).size() == 300);
  QFile config(instance.filePath("zml/mods.json"));
  CHECK(config.open(QIODevice::ReadOnly));
  const auto saved = QJsonDocument::fromJson(config.readAll()).array();
  config.close();
  CHECK(saved.size() == 301);
  CHECK(std::ranges::count_if(saved, [](const auto &v) {
          return !v.toObject().value("enabled").toBool();
        }) == 300);

  // 目标冲突不影响同批其他项；持久化目录异常时，刷新报错且不提交文件操作。
  CHECK(QFile::rename(config.fileName(), config.fileName() + ".bak"));
  CHECK(QDir().mkpath(config.fileName()));
  auto rejected =
      manager.apply(InstanceModManager::Action::Uninstall, result.items);
  CHECK(!rejected.completed && !rejected.errors.isEmpty());
  CHECK(instance.exists("mods/file0.jar") &&
        instance.exists("zml/disabled-mods/file1.jar"));
  CHECK(QDir().rmdir(config.fileName()));
  CHECK(QFile::rename(config.fileName() + ".bak", config.fileName()));
  CHECK(manager.refresh());
  auto removed =
      manager.apply(InstanceModManager::Action::Uninstall, manager.list());
  CHECK(removed.completed == 301 && removed.errors.isEmpty() &&
        removed.items.isEmpty());
  return 0;
}

static int runModIdAndReplacementTests() {
  QTemporaryDir workspace;
  CHECK(workspace.isValid());
  const QDir root(workspace.path());

  // 1. 测试 ModMetadata 各种加载器清单解析
  const QByteArray fabricJar = makeZipBytes(
      {{"fabric.mod.json",
        R"({"schemaVersion":1,"id":"Sodium","version":"0.5.11","name":"Sodium","provides":["sodium-api"]})"}});
  const QByteArray neoforgeJar = makeZipBytes(
      {{"META-INF/neoforge.mods.toml",
        "modLoader=\"javafml\"\n"
        "[[mods]]\n"
        "modId=\"ExampleNeo\"\n"
        "version=\"${file.jarVersion}\"\n"
        "displayName=\"Example Neo\"\n"
        "description='''\n"
        "[[mods]]\n"
        "modId=\"fake_inside_description\"\n"
        "'''\n"
        "[[dependencies.exampleneo]]\n"
        "modId=\"minecraft\"\n"
        "[[dependencies.exampleneo]]\n"
        "modId=\"should_not_be_collected\"\n"},
       {"META-INF/MANIFEST.MF", "Implementation-Version: 3.4.5\r\n"}});
  const QByteArray legacyJar = makeZipBytes(
      {{"mcmod.info", R"([{"modid":"LegacyMod","name":"Legacy","version":"1.2"}])"}});

  const QString p1 = root.filePath("tmp/f.jar");
  const QString p2 = root.filePath("tmp/n.jar");
  const QString p3 = root.filePath("tmp/l.jar");
  CHECK(writeBytes(p1, fabricJar));
  CHECK(writeBytes(p2, neoforgeJar));
  CHECK(writeBytes(p3, legacyJar));

  const auto m1 = readModMetadata(p1);
  CHECK(m1 && m1->loader == "fabric" && m1->version == "0.5.11" &&
        m1->modIds == QStringList({"sodium", "sodium-api"}));
  const auto m2 = readModMetadata(p2);
  CHECK(m2 && m2->loader == "neoforge" && m2->version == "3.4.5" &&
        m2->modIds == QStringList({"exampleneo"}));
  const auto m3 = readModMetadata(p3);
  CHECK(m3 && m3->loader == "legacy_forge" && m3->version == "1.2" &&
        m3->modIds == QStringList({"legacymod"}));

  // 2. 构造拓扑解算 + 安装 + 升级 + 删除列表场景
  const QDir instDir(root.filePath("instances/inst1"));
  const QDir modsDir(instDir.filePath("mods"));
  CHECK(root.mkpath("instances/inst1/mods"));

  const QByteArray depOldIncompat = makeZipBytes(
      {{"fabric.mod.json", R"({"id":"dep_lib","version":"0.5.0","name":"DepLib"})"}});
  const QByteArray depCompat = makeZipBytes(
      {{"fabric.mod.json", R"({"id":"dep_lib","version":"1.0.0","name":"DepLib"})"}});
  const QByteArray extraCustom = makeZipBytes(
      {{"fabric.mod.json", R"({"id":"extra_lib","version":"2.0.0","name":"ExtraCustom"})"}});
  const QByteArray extraRemote = makeZipBytes(
      {{"fabric.mod.json", R"({"id":"extra_lib","version":"2.1.0","name":"ExtraRemote"})"}});
  const QByteArray mainV1 = makeZipBytes(
      {{"fabric.mod.json", R"({"id":"main_mod","version":"1.0.0","name":"MainMod"})"}});
  const QByteArray mainV2 = makeZipBytes(
      {{"fabric.mod.json", R"({"id":"main_mod","version":"2.0.0","name":"MainMod"})"}});

  // 先在实例 mods/ 放入：不兼容旧版 dep_lib (0.5.0) 和 手动放入的 extra_lib (2.0.0)
  CHECK(writeBytes(modsDir.filePath("dep-0.5.0.jar"), depOldIncompat));
  CHECK(writeBytes(modsDir.filePath("custom-extra.jar"), extraCustom));

  ModHashIndex hashIndex;
  hashIndex.initialize(root, {instDir.absolutePath()});
  InstanceModIndex instMods;
  instMods.initialize(instDir);
  CHECK(instMods.modIds().contains("dep_lib"));
  CHECK(instMods.modIds().contains("extra_lib"));
  CHECK(QFileInfo::exists(instDir.filePath("zml/mods.json")));

  ModInfo depInfo;
  depInfo.project = {{"test", "dep", {}}, "DepLib", {}, {}, {}};
  depInfo.releases = {
      makeJarRelease("dep-r05", "0.5.0", "dep-0.5.0.jar", {"1.20.1"},
                     {"fabric"}, depOldIncompat),
      makeJarRelease("dep-r10", "1.0.0", "dep-1.0.0.jar", {"1.21.1"},
                     {"fabric"}, depCompat)};

  ModInfo extraInfo;
  extraInfo.project = {{"test", "extra", {}}, "ExtraLib", {}, {}, {}};
  extraInfo.releases = {
      makeJarRelease("extra-r21", "2.1.0", "extra-2.1.0.jar", {"1.21.1"},
                     {"fabric"}, extraRemote)};

  ModInfo mainInfo;
  mainInfo.project = {{"test", "main", {}}, "MainMod", {}, {}, {}};
  const QList<ModDependency> mainDeps{
      {ModDependency::Kind::Required, ModRef{"test", "dep", {}}, {}},
      {ModDependency::Kind::Required, ModRef{"test", "extra", {}}, {}}};
  mainInfo.releases = {
      makeJarRelease("main-r1", "1.0.0", "main-1.0.0.jar", {"1.21.1"},
                     {"fabric"}, mainV1, mainDeps),
      makeJarRelease("main-r2", "2.0.0", "main-2.0.0.jar", {"1.21.1"},
                     {"fabric"}, mainV2, mainDeps)};

  const QHash<QString, ModInfo> catalog{
      {"dep", depInfo}, {"extra", extraInfo}, {"main", mainInfo}};
  auto lookup = [&](ModInfoQuery query) -> std::expected<ModInfo, ModSourceError> {
    return catalog.value(query.ref.projectId);
  };

  Downloads downloads;
  downloads.fixture.insert("https://example.org/dep-1.0.0.jar", depCompat);
  downloads.fixture.insert("https://example.org/extra-2.1.0.jar", extraRemote);
  downloads.fixture.insert("https://example.org/main-1.0.0.jar", mainV1);
  downloads.fixture.insert("https://example.org/main-2.0.0.jar", mainV2);

  ModLibrary library(root, hashIndex);
  auto runInstall = [&](const ModInstallPlan &plan) {
    QEventLoop loop;
    ModInstallOutcome out;
    bool done = false;
    installMods(
        downloads, library, modsDir, plan.files, plan.removals, instMods,
        [](DownloadTaskPtr) {},
        [&](ModInstallOutcome res) {
          out = std::move(res);
          done = true;
          loop.quit();
        });
    QTimer::singleShot(15000, &loop, &QEventLoop::quit);
    if (!done)
      loop.exec();
    return out;
  };

  // 场景 A & B & E：安装 main 1.0.0
  // - dep_lib 已有 0.5.0 但不兼容 1.21.1 -> 升级到 1.0.0，标注已有版本 0.5.0，加入删除列表
  // - extra_lib 本地是手动自定义 JAR（无 projectId 且无缓存）-> 下载后落地前检测到已有 modId extra_lib，跳过不覆盖
  auto plan1 = resolveMods({"test", "main", "main-r1"}, {"1.21.1", "fabric"},
                           modsDir, hashIndex, {}, lookup, instMods);
  CHECK(plan1.unresolved.isEmpty());
  CHECK(plan1.removals.size() == 1 &&
        plan1.removals.first().fileName == "dep-0.5.0.jar");
  bool sawDepUpgrade = false;
  for (const auto &f : plan1.files) {
    if (f.ref.projectId == "dep") {
      sawDepUpgrade = (f.existingVersion == "0.5.0");
    }
  }
  CHECK(sawDepUpgrade);

  auto out1 = runInstall(plan1);
  CHECK(out1.error.isEmpty());
  CHECK(out1.installedCount == 2); // dep-1.0.0 和 main-1.0.0
  CHECK(out1.skippedCount == 1);   // extra-2.1.0 因已有 extra_lib 被落地前跳过
  CHECK(out1.removedCount == 1);   // dep-0.5.0.jar 被移除
  CHECK(!QFileInfo::exists(modsDir.filePath("dep-0.5.0.jar")));
  CHECK(QFileInfo::exists(modsDir.filePath("dep-1.0.0.jar")));
  CHECK(QFileInfo::exists(modsDir.filePath("main-1.0.0.jar")));
  CHECK(QFileInfo::exists(modsDir.filePath("custom-extra.jar")));
  CHECK(!QFileInfo::exists(modsDir.filePath("extra-2.1.0.jar")));
  CHECK(instMods.modIds().contains("main_mod"));

  // 场景 C：再次安装 main 1.0.0（主模组版本相同 + 前置 dep_lib 1.0.0 已可用）
  hashIndex.rebuild();
  auto plan2 = resolveMods({"test", "main", "main-r1"}, {"1.21.1", "fabric"},
                           modsDir, hashIndex, {}, lookup, instMods);
  CHECK(plan2.unresolved.isEmpty());
  CHECK(plan2.removals.isEmpty());
  // main 和 dep 都在解算阶段被剔除跳过
  bool skippedMain = false;
  bool skippedDep = false;
  for (const auto &s : plan2.skipped) {
    if (s.ref.projectId == "main" && s.existingVersion == "1.0.0")
      skippedMain = true;
    if (s.ref.projectId == "dep" && s.existingVersion == "1.0.0")
      skippedDep = true;
  }
  CHECK(skippedMain && skippedDep);

  // 场景 D：升级主模组到 main 2.0.0 -> 主模组版本不同加入下载并维护删除列表，dep_lib 1.0.0 可用则跳过
  auto plan3 = resolveMods({"test", "main", "main-r2"}, {"1.21.1", "fabric"},
                           modsDir, hashIndex, {}, lookup, instMods);
  CHECK(plan3.unresolved.isEmpty());
  CHECK(plan3.removals.size() == 1 &&
        plan3.removals.first().fileName == "main-1.0.0.jar");
  bool plannedMainUpgrade = false;
  for (const auto &f : plan3.files) {
    if (f.ref.projectId == "main" && f.isRoot && f.existingVersion == "1.0.0")
      plannedMainUpgrade = true;
  }
  CHECK(plannedMainUpgrade);

  auto out3 = runInstall(plan3);
  CHECK(out3.error.isEmpty());
  CHECK(out3.installedCount == 1); // main-2.0.0.jar
  CHECK(out3.removedCount == 1);   // main-1.0.0.jar 被卸载
  CHECK(!QFileInfo::exists(modsDir.filePath("main-1.0.0.jar")));
  CHECK(QFileInfo::exists(modsDir.filePath("main-2.0.0.jar")));
  const auto mainRecs = instMods.findByModId("main_mod");
  CHECK(mainRecs.size() == 1 && mainRecs.first().version == "2.0.0" &&
        mainRecs.first().fileName == "main-2.0.0.jar");
  InstanceModManager manager(instDir, library, instMods);
  auto dep = instMods.findByModId("dep_lib").first();
  CHECK(manager.setEnabled(dep, false) &&
        manager.setEnabled(mainRecs.first(), false));
  CHECK(!instMods.modIds().contains("main_mod"));
  auto plan4 = resolveMods({"test", "main", "main-r2"}, {"1.21.1", "fabric"},
                           modsDir, hashIndex, {}, lookup, instMods);
  CHECK(plan4.unresolved.isEmpty() && plan4.removals.isEmpty());
  CHECK(std::ranges::count_if(plan4.files, [](const auto &f) {
          return f.enable.has_value();
        }) == 2);
  const auto requests = downloads.count;
  auto out4 = runInstall(plan4);
  CHECK(out4.error.isEmpty() && out4.enabledCount == 2 &&
        out4.installedCount == 0);
  CHECK(instMods.modIds().contains("main_mod") &&
        instMods.modIds().contains("dep_lib"));
  CHECK(downloads.count ==
        requests + 1); // 仅尚无平台关联的 extra_lib 需要重新确认。
  CHECK(instMods.records(ModScope::Disabled).isEmpty());

  // 同名升级先校验旧文件身份，下载失败保留原链接和索引，成功后回收旧条目。
  auto sameName = mainInfo;
  const auto replacement = makeZipBytes(
      {{"fabric.mod.json",
        R"({"id":"main_mod","version":"3.0.0","name":"MainMod"})"}});
  sameName.releases = {makeJarRelease("main-r3", "3.0.0", "main-2.0.0.jar",
                                      {"1.21.1"}, {"fabric"}, replacement)};
  auto samePlan = resolveMods(
      {"test", "main", "main-r3"}, {"1.21.1", "fabric"}, modsDir, hashIndex, {},
      [&](ModInfoQuery) { return sameName; }, instMods);
  CHECK(samePlan.unresolved.isEmpty() && samePlan.files.size() == 1 &&
        samePlan.removals.size() == 1);
  const auto original = instMods.findByModId("main_mod").first();
  CHECK(!original.libraryEntry.isEmpty());
  auto invalid = runInstall(samePlan); // 下载器仍返回 2.0.0，校验应失败。
  CHECK(!invalid.error.isEmpty() &&
        library.referenceCount(original.libraryEntry) == 1);
  CHECK(manager.verify(original) &&
        instMods.findByModId("main_mod").first() == original);
  downloads.fixture.insert("https://example.org/main-2.0.0.jar", replacement);
  auto upgraded = runInstall(samePlan);
  CHECK(upgraded.error.isEmpty() && upgraded.removedCount == 1);
  CHECK(instMods.findByModId("main_mod").first().version == "3.0.0");
  CHECK(!root.exists(".modlib/" + original.libraryEntry));

  // 同名但来源、哈希和项目都没有关联时，不应拿目标文件的 ID 反推升级关系。
  auto unrelated = sameName;
  unrelated.project.ref.projectId = "other";
  unrelated.releases = {makeJarRelease("different", "4", "main-2.0.0.jar",
                                       {"1.21.1"}, {"fabric"}, fabricJar)};
  auto conflict = resolveMods(
      {"test", "other", "different"}, {"1.21.1", "fabric"}, modsDir, hashIndex,
      {}, [&](ModInfoQuery) { return unrelated; }, instMods);
  CHECK(!conflict.unresolved.isEmpty() && conflict.removals.isEmpty());

  // 下载计划生成后用户替换了文件。卸载失败不得降级为删除同名本地文件。
  auto stale = resolveMods({"test", "main", "main-r1"}, {"1.21.1", "fabric"},
                           modsDir, hashIndex, {}, lookup, instMods);
  CHECK(stale.removals.size() == 1);
  stale.files.clear();
  const auto oldPath = modsDir.filePath("main-2.0.0.jar");
  CHECK(QFile::remove(oldPath) && writeBytes(oldPath, replacement));
  auto refused = runInstall(stale);
  CHECK(!refused.error.isEmpty() && !refused.removedCount &&
        QFileInfo::exists(oldPath));
  return 0;
}

static int runModrinthMirrorTests() {
  // 1. 内置镜像与合法性校验
  const auto builtins = ModrinthSource::builtinMirrors();
  CHECK(builtins.size() >= 2);
  const auto official = ModrinthSource::findMirror("official");
  const auto mcim = ModrinthSource::findMirror("mcim");
  CHECK(official && mcim);
  CHECK(official->apiBase == QUrl("https://api.modrinth.com/v2/"));
  CHECK(mcim->apiBase == QUrl("https://mod.mcimirror.top/modrinth/v2/"));
  CHECK(mcim->cdnBase == QUrl("https://mod.mcimirror.top/"));
  CHECK(!ModrinthSource::findMirror("nonexistent").has_value());
  CHECK(!ModrinthSource::isValidMirror(
      {"bad", "bad", QUrl("http://example.com/v2/"), {}, true}));
  CHECK(!ModrinthSource::isValidMirror(
      {"bad2", "bad2", QUrl("https://api.modrinth.com/v2/"),
       QUrl("http://example.com/"), true}));

  // 2. 全局默认镜像继承
  CHECK(ModrinthSource::setDefaultMirrorById("mcim"));
  {
    ModrinthSource inherited;
    CHECK(inherited.mirror().id == "mcim");
  }
  CHECK(ModrinthSource::setDefaultMirrorById("official"));

  // 3. 本地模拟镜像服务器：验证 API 前缀拼接、icon/file CDN 重写与回退地址
  QTcpServer server;
  CHECK(server.listen(QHostAddress::LocalHost, 0));
  QStringList seenPaths;
  QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
    while (auto *socket = server.nextPendingConnection()) {
      QObject::connect(socket, &QTcpSocket::readyRead, socket,
                       [socket, &seenPaths] {
                         const QByteArray req = socket->readAll();
                         const QString target = QString::fromLatin1(
                             req.split('\n').first().split(' ').value(1));
                         const QString path = target.section('?', 0, 0);
                         seenPaths.append(path);
                         QByteArray body;
                         if (path == "/modrinth/v2/search") {
                           body = R"({"hits":[{"project_id":"AANobbMI","title":"Sodium","description":"Fast renderer","icon_url":"https://cdn.modrinth.com/data/AANobbMI/icon.png"}],"total_hits":1})";
                         } else if (path == "/modrinth/v2/project/AANobbMI") {
                           body = R"({"id":"AANobbMI","title":"Sodium","description":"Fast renderer","body":"Body","icon_url":"https://cdn.modrinth.com/data/AANobbMI/icon.png"})";
                         } else if (path ==
                                    "/modrinth/v2/project/AANobbMI/version") {
                           body = R"([{"id":"v1234","project_id":"AANobbMI","version_number":"0.5.11","game_versions":["1.21.1"],"loaders":["fabric"],"version_type":"release","date_published":"2026-01-01T00:00:00.000Z","files":[{"filename":"sodium.jar","size":123,"primary":true,"url":"https://cdn.modrinth.com/data/AANobbMI/versions/v1234/sodium.jar","hashes":{"sha512":"abcd"}}],"dependencies":[]}])";
                         }
                         const QByteArray resp =
                             "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " +
                             QByteArray::number(body.size()) + "\r\n\r\n" +
                             body;
                         socket->write(resp);
                         socket->flush();
                         QObject::connect(socket, &QTcpSocket::disconnected,
                                          socket, &QObject::deleteLater);
                         socket->disconnectFromHost();
                       });
    }
  });

  const QString base =
      QStringLiteral("http://127.0.0.1:%1/modrinth/v2").arg(server.serverPort());
  ModrinthMirror custom{"custom", "Custom Mirror", QUrl(base),
                        QUrl("https://mod.mcimirror.top"), true};
  ModrinthSource src(custom);
  CHECK(src.mirror().apiBase.toString().endsWith('/'));
  CHECK(src.mirror().cdnBase.toString().endsWith('/'));

  auto page = await(src.search({"sodium", {"1.21.1", "fabric"}, {}}));
  CHECK(page && page->projects.size() == 1);
  CHECK(page->projects.first().iconUrl ==
        QUrl("https://mod.mcimirror.top/data/AANobbMI/icon.png"));

  auto info = await(src.getModInfo(
      {{"modrinth", "AANobbMI", {}}, {"1.21.1", "fabric"}, {}}));
  CHECK(info && info->releases.size() == 1);
  const auto &urls = info->releases.first().files.first().urls;
  CHECK(urls.size() == 2);
  CHECK(urls.at(0) ==
        QUrl("https://mod.mcimirror.top/data/AANobbMI/versions/v1234/sodium.jar"));
  CHECK(urls.at(1) ==
        QUrl("https://cdn.modrinth.com/data/AANobbMI/versions/v1234/sodium.jar"));

  // 关闭 fallbackToOfficial 后只保留镜像地址，并清空缓存重新拉取
  custom.fallbackToOfficial = false;
  CHECK(src.setMirror(custom));
  auto infoNoFallback = await(src.getModInfo(
      {{"modrinth", "AANobbMI", {}}, {"1.21.1", "fabric"}, {}}));
  CHECK(infoNoFallback && infoNoFallback->releases.size() == 1);
  const auto &urls2 = infoNoFallback->releases.first().files.first().urls;
  CHECK(urls2.size() == 1);
  CHECK(urls2.at(0) ==
        QUrl("https://mod.mcimirror.top/data/AANobbMI/versions/v1234/sodium.jar"));

  CHECK(seenPaths.contains("/modrinth/v2/search"));
  CHECK(seenPaths.contains("/modrinth/v2/project/AANobbMI"));
  CHECK(seenPaths.contains("/modrinth/v2/project/AANobbMI/version"));
  return 0;
}

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
#ifdef Q_OS_WIN
  QStandardPaths::setTestModeEnabled(true);
#endif
  if (app.arguments().value(1) == "--cached") {
    app.setApplicationName(app.arguments().at(2));
    ModFile file;
    file.hashes.insert("sha512", app.arguments().at(3));
    auto result = probeMod(file, {}, {});
    CHECK(result && result->size == app.arguments().at(4).toLongLong() &&
          !result->local && result->metadata.version == "2.1" &&
          result->metadata.relations.first().versionRange == "0.6.x");
    return 0;
  }
  QTemporaryDir isolated;
  CHECK(isolated.isValid());
  qputenv("XDG_CACHE_HOME", isolated.path().toUtf8());
  app.setApplicationName("zml-probe-" + QDir(isolated.path()).dirName());
  CHECK(runProbeTests() == 0);
  CHECK(runConstraintTests() == 0);
  if (app.arguments().contains("--constraints"))
    return 0;
  QTemporaryDir workspace;
  CHECK(workspace.isValid());
  const QDir root(workspace.path());
  CHECK(root.mkpath("instances/test"));
  CHECK(root.mkpath("instances/other"));
  const QDir target(root.filePath("instances/test/mods"));
  const QDir second(root.filePath("instances/other/mods"));
  ModHashIndex index;
  index.initialize(root, {root.filePath("instances/test"),
                          root.filePath("instances/other")});
  ModLibrary library(root, index);
  Downloads downloads;

  const auto install = [&](const QDir &destination,
                           const QList<PlannedMod> &files) {
    QEventLoop loop;
    QString outcome = "timeout";
    qsizetype count = -1;
    installMods(
        downloads, library, destination, files, [](DownloadTaskPtr) {},
        [&](qsizetype done, const QString &error) {
          outcome = error;
          count = done;
          loop.quit();
        });
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    if (count < 0)
      loop.exec();
    if (!outcome.isEmpty())
      qCritical() << outcome;
    return outcome.isEmpty() && count == files.size();
  };

  if (app.arguments().contains("--live")) {
    downloads.live = true;
    ModrinthSource source;
    const auto resolver = [&](ModInfoQuery query) {
      return await(source.getModInfo(std::move(query)));
    };
    auto names = await(source.projectNames({"AANobbMI"}));
    CHECK(names && names->value("AANobbMI") == "Sodium");
    auto plan = resolveMods({"modrinth", "YL57xq9U", "bAo1Qhte"},
                            {"1.21.1", "fabric"}, target, index, {}, resolver);
    if (!plan.unresolved.isEmpty())
      qCritical() << plan.unresolved;
    CHECK(plan.unresolved.isEmpty() && plan.files.size() >= 2);
    CHECK(install(target, plan.files));
    const auto count = downloads.count;
    CHECK(count >= 2);
    CHECK(install(second, plan.files));
    CHECK(downloads.count == count);
    for (const auto &file : plan.files) {
      qInfo() << file.title << file.file.fileName;
      const auto a =
          QFileInfo(target.filePath(file.file.fileName)).filesystemFilePath();
      const auto b =
          QFileInfo(second.filePath(file.file.fileName)).filesystemFilePath();
      CHECK(isSameFile(a, b) == true);
    }
    return 0;
  }

  QHash<QString, ModInfo> projects{{"a", project("a", {"b", "c"})},
                                   {"b", project("b", {"d"})},
                                   {"c", project("c", {"d"})},
                                   {"d", project("d", {"a"})}};
  QHash<QString, int> queries;
  auto resolver =
      [&](ModInfoQuery query) -> std::expected<ModInfo, ModSourceError> {
    ++queries[query.ref.projectId];
    return projects.value(query.ref.projectId);
  };
  for (const auto &id : projects.keys())
    downloads.fixture.insert("https://example.org/" + id, id.toUtf8());

  // 改选前置版本后要重新展开依赖，不能只替换下载文件。
  {
    auto root = project("root", {"lib"});
    root.releases.first().dependencies->append(
        {ModDependency::Kind::Optional, ModRef{"test", "lib", {}}, {}});
    auto lib = project("lib");
    auto second = project("lib", {"extra"}).releases.first();
    second.releaseId = "v2";
    lib.releases.append(second);
    auto incompatible = second;
    incompatible.releaseId = "v3";
    incompatible.loaders = {"forge"};
    lib.releases.append(incompatible);
    const auto lookup =
        [&](ModInfoQuery query) -> std::expected<ModInfo, ModSourceError> {
      if (query.ref.projectId == "root")
        return root;
      return query.ref.projectId == "lib" ? lib : project("extra");
    };
    const auto choose = [&](const QString &release) {
      return resolveMods({"test", "root", "v1"}, {"1.21.1", "fabric"}, target,
                         index, {}, lookup, {}, {{"test:lib", release}});
    };
    const auto chosen = choose("v2");
    CHECK(chosen.unresolved.isEmpty() && chosen.files.size() == 3);
    CHECK(chosen.options.value("test:lib").versions.size() == 2);
    CHECK(chosen.optionalProjects.isEmpty());
    CHECK(chosen.files.first().ref.projectId == "extra");
    CHECK(!choose("v3").unresolved.isEmpty());
    root.releases.first().dependencies->first().target->releaseId = "v1";
    CHECK(!choose("v2").unresolved.isEmpty());
  }

  projects["c"].releases.first().dependencies->first().target->releaseId = "v2";
  auto conflict = resolveMods({"test", "a", "v1"}, {"1.21.1", "fabric"}, target,
                              index, {}, resolver);
  CHECK(!conflict.unresolved.isEmpty());
  projects["c"].releases.first().dependencies->first().target->releaseId = "v1";
  queries.clear();
  auto plan = resolveMods({"test", "a", "v1"}, {"1.21.1", "fabric"}, target,
                          index, {}, resolver);
  CHECK(plan.unresolved.isEmpty() && plan.files.size() == 4);
  CHECK(queries.value("a") == 1 && queries.value("d") == 1);
  CHECK(install(target, plan.files));
  CHECK(downloads.count == 4);
  for (auto &file : plan.files)
    file.ref.sourceId = "another-source";
  CHECK(install(second, plan.files));
  CHECK(downloads.count == 4);
  for (const auto &file : plan.files) {
    const auto a =
        QFileInfo(target.filePath(file.file.fileName)).filesystemFilePath();
    const auto b =
        QFileInfo(second.filePath(file.file.fileName)).filesystemFilePath();
    CHECK(isSameFile(a, b) == true);
  }
  if (int rc = runManagementTests(); rc != 0)
    return rc;
  if (int rc = runBatchTests(); rc != 0)
    return rc;
  if (int rc = runModIdAndReplacementTests(); rc != 0)
    return rc;
  return app.arguments().contains("--local-only") ? 0
                                                  : runModrinthMirrorTests();
}
