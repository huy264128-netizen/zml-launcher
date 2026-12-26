#include "File/HardLink.hpp"
#include "GameInstance/InstanceLifecycle.hpp"
#include "ModLibrary/InstanceMods.hpp"
#include "ModLibrary/ModLibrary.hpp"
#ifdef ZML_STORAGE_WITH_INSTANCE_OPERATIONS
#include "GameInstance/InstanceOperations.hpp"
#endif
#include "Storage/StorageAudit.hpp"
#include "../../src/Storage/StorageAudit_p.hpp"
#include "../../src/Gui/LauncherStyle_p.hpp"
#include <QCheckBox>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLockFile>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QProcess>
#include <QSemaphore>
#include <QTableView>
#include <QTemporaryDir>
#include <QTimer>
#include <QtConcurrentRun>
#include <QtTest>
#ifdef Q_OS_LINUX
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#endif

namespace lc = zml::lifecycle;
using namespace zml::storage;
namespace {
constexpr auto confirm = Confirmation::DeletePermanently;
const QSet<Kind> all{Kind::ManagedVersion, Kind::ModLibrary, Kind::SnapshotObject, Kind::Download};
const QString a = QStringLiteral("1.20.1");
const QString b = QStringLiteral("1.21.1");
const QString c = QStringLiteral("1.18.2");

bool put(const QString &path, const QByteArray &data) {
  QFile file(path);
  return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly) &&
         file.write(data) == data.size() && file.flush();
}

bool json(const QString &path, const QJsonObject &obj) {
  return put(path, QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

QByteArray read(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QByteArray digest(const QByteArray &bytes) {
  return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

QString hash(const QByteArray &data) { return QString::fromLatin1(digest(data)); }
QString uuid() { return QUuid::createUuid().toString(QUuid::Id128); }

QString modKey(const QString &name) { return "modrinth--" + hash(name.toUtf8()) + "--" + name; }

bool linkFile(const QString &from, const QString &to) {
  return QDir().mkpath(QFileInfo(to).absolutePath()) &&
         createHardLink(QFileInfo(from).filesystemFilePath(), QFileInfo(to).filesystemFilePath()).has_value();
}

bool version(const QString &root, const QString &name, const QString &mc, bool managed = true,
             const QString &fabric = {}, QJsonObject doc = {}) {
  const auto dir = root + "/versions/" + name;
  QJsonObject config{{"minecraftVersion", mc}, {"managed", managed}, {"fabricVersion", fabric}};
  if (doc.isEmpty()) {
    const QByteArray body = "client:" + name.toUtf8();
    if (!put(dir + '/' + name + ".jar", body))
      return false;
    const QJsonObject download{
        {"size", body.size()},
        {"sha1", QString::fromLatin1(QCryptographicHash::hash(body, QCryptographicHash::Sha1).toHex())}};
    doc = {{"id", mc}, {"mainClass", "mock.Client"}, {"downloads", QJsonObject{{"client", download}}}};
  }
  return json(dir + '/' + name + ".json", doc) && json(dir + "/zml/version.json", config);
}

bool game(const QString &dir, const QString &mc, const QString &fabric = {}) {
  return json(dir + "/zml/config.json", {{"minecraftVersion", mc}, {"fabricVersion", fabric}});
}

bool index(const QString &file, const QString &library) {
  QJsonArray records{
      QJsonObject{{"fileName", "disabled.jar"}, {"enabled", false}, {"libraryEntry", library}}};
  return put(file, QJsonDocument(records).toJson());
}

bool found(const Preview &plan, const QString &file, State status) {
  for (const auto &item : plan.report().items)
    if (item.path == file && item.state == status)
      return true;
  return false;
}

QStringList stages(const QString &dir) {
  return QDir(dir).entryList({".zml-storage-*"}, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot);
}

Result<Request::Lease> reserve(const QStringList &) { return std::make_shared<const int>(1); }
} // namespace

#define CHECK_RESULT(expression)                                                                             \
  do {                                                                                                       \
    const auto &outcome = (expression);                                                                      \
    if (!outcome)                                                                                            \
      QFAIL(qPrintable(outcome.error()));                                                                    \
  } while (false)
#define CHECK_CLEAN(plan)                                                                                    \
  do {                                                                                                       \
    CHECK_RESULT(plan);                                                                                      \
    QVERIFY2((plan)->report().warnings.isEmpty(), qPrintable((plan)->report().warnings.join('\n')));         \
  } while (false)

class StorageTest final : public QObject {
  Q_OBJECT
  std::unique_ptr<QTemporaryDir> temp;
  QString root;
  QString instance;
  Request request;

  QString library(const QString &name) const { return root + "/.modlib/" + modKey(name); }
  QString object(const QByteArray &bytes) const {
    const auto id = hash(bytes);
    return root + "/zml/snapshots/objects/" + id.left(2) + '/' + id;
  }

private slots:
  void init() {
    temp = std::make_unique<QTemporaryDir>();
    QVERIFY(temp->isValid());
    root = temp->filePath("根目录");
    instance = root + "/instances/玩家";
    QVERIFY(QDir().mkpath(root + "/zml"));
    request = {};
    request.roots << root;
  }

  void usageAcrossRoots() {
    const auto second = temp->filePath("另一个目录");
    QVERIFY(QDir().mkpath(second + "/zml"));
    request.roots << second << root;
    const auto lib = library("shared.jar");
    QVERIFY(put(lib, "jar"));
    QFile sparse(lib);
    QVERIFY(sparse.open(QIODevice::ReadWrite));
    QVERIFY(sparse.resize(2 * 1024 * 1024));
    sparse.close();
    QVERIFY(linkFile(lib, root + "/shared-copy.jar"));
    QVERIFY(linkFile(lib, second + "/.modlib/" + modKey("shared.jar")));
    QVERIFY(linkFile(lib, temp->filePath("external.jar")));
    auto plan = preview(request);
    CHECK_CLEAN(plan);
    const auto &report = plan->report();
    QCOMPARE(report.byRoot.size(), 2);
    QCOMPARE(report.total.paths, 3);
    QCOMPARE(report.total.uniqueFiles, 1);
    QCOMPARE(report.total.logicalBytes, sparse.size());
    QCOMPARE(report.total.pathBytes, 3 * sparse.size());
    QCOMPARE(report.total.reusableObjects, 1);
    QCOMPARE(report.total.reusableBytes, sparse.size());
    QCOMPARE(report.byRoot[root].uniqueFiles, 1);
    QCOMPARE(report.byRoot[second].uniqueFiles, 1);
#ifdef Q_OS_LINUX
    struct stat info{};
    QCOMPARE(::stat(QFile::encodeName(lib).constData(), &info), 0);
    QCOMPARE(report.total.allocatedBytes, qint64(info.st_blocks) * 512);
#endif
    QCOMPARE(report.total.hardLinkSavings, 2 * report.total.allocatedBytes);
    QCOMPARE(report.estimate(all).items, 0);
    QVERIFY(!reclaim(*plan, all, confirm));
    QVERIFY(QFileInfo::exists(lib));
    QVERIFY(QFile::remove(second + "/.modlib/" + modKey("shared.jar")));
    QVERIFY(QFile::remove(root + "/shared-copy.jar"));
    plan = preview(request);
    CHECK_CLEAN(plan);
    QVERIFY(found(*plan, lib, State::Referenced)); // 扫描范围外的链接仍有效
    QCOMPARE(plan->report().total.hardLinkSavings, 0);
  }

  void skipGameRootJavaRuntime() {
    const auto runtime = root + "/runtime/java-runtime-epsilon/linux/java-runtime-epsilon";
    const auto license = runtime + "/legal/java.base/LICENSE";
    QVERIFY(put(license, "license"));
#ifdef Q_OS_LINUX
    QVERIFY(QDir().mkpath(runtime + "/legal/jdk.zipfs"));
    QVERIFY(QFile::link("../java.base/LICENSE", runtime + "/legal/jdk.zipfs/LICENSE"));
#endif
    const auto nested = root + "/libraries/runtime/keep.jar";
    const auto unused = library("unused.jar");
    QVERIFY(put(nested, "keep"));
    QVERIFY(put(unused, "unused"));
    const auto plan = preview(request);
    CHECK_CLEAN(plan);
    QCOMPARE(plan->report().total.paths, 2);
    QCOMPARE(plan->report().byRoot[root].logicalBytes, 10);
    QVERIFY(found(*plan, unused, State::Eligible));

    QVERIFY(put(runtime + "/bin/java", "new runtime"));
    CHECK_RESULT(reclaim(*plan, {Kind::ModLibrary}, confirm));
    QVERIFY(!QFileInfo::exists(unused));
    QCOMPARE(read(license), "license");
    QCOMPARE(read(runtime + "/bin/java"), "new runtime");
    QCOMPARE(read(nested), "keep");
  }

  void managedAndCategories() {
    QVERIFY(game(instance, a, "0.16.0"));
    QVERIFY(version(root, "独立实例依赖", a, true, "0.16.0"));
    QVERIFY(version(root, "重复匹配", a, true, "0.16.0"));
    QVERIFY(version(root, "无前缀", a));
    QVERIFY(version(root, "[Managed]玩家修改版", b, false));
    QVERIFY(version(root, "父版本", c));
    QVERIFY(version(root, "客户端来源", "1.16"));
    QVERIFY(version(root, "普通入口", "1.17", false, {},
                    {{"id", "普通入口"}, {"inheritsFrom", "父版本"}, {"jar", "客户端来源"}}));
    QVERIFY(version(root, "有存档", "1.10"));
    const auto save = root + "/versions/有存档/saves/世界/level.dat";
    QVERIFY(put(save, "world"));
    QVERIFY(version(root, "改过客户端", "1.11"));
    QVERIFY(put(root + "/versions/改过客户端/改过客户端.jar", "user patch"));
    const auto free = library("free.zip");
    const auto stale = library("stale.jar");
    const auto rollback = library("rollback.jar");
    QVERIFY(put(free, "library zip"));
    QVERIFY(put(stale, "linked via index"));
    QVERIFY(put(rollback, "linked via undo"));
    QVERIFY(put(root + "/.modlib/mine.jar", "mine"));
    QVERIFY(index(instance + "/zml/mods.json", modKey("stale.jar")));
    const QJsonObject before{{"libraryEntry", modKey("rollback.jar")}};
    const QJsonObject files{{"mods/a.jar", QJsonObject{{"before", before}}}};
    QVERIFY(json(instance + "/zml/last-mod-update.json", {{"schema", 1}, {"files", files}}));
    QVERIFY(put(root + "/libraries/shared/keep.jar", "dependency"));
    QVERIFY(put(root + "/assets/objects/keep", "asset"));
    auto plan = preview(request);
    CHECK_CLEAN(plan);
    QCOMPARE(plan->report().estimate(all).items, 2);
    const auto versionPath = root + "/versions/无前缀";
    QVERIFY(found(*plan, versionPath, State::Eligible));
    QVERIFY(found(*plan, root + "/versions/父版本", State::Referenced));
    QVERIFY(found(*plan, root + "/versions/客户端来源", State::Referenced));
    QVERIFY(found(*plan, root + "/versions/改过客户端", State::Uncertain));
    QVERIFY(found(*plan, root + "/versions/有存档", State::Uncertain));
    QVERIFY(found(*plan, rollback, State::Referenced));
    QVERIFY(found(*plan, stale, State::Referenced));
    QVERIFY(!reclaim(*plan, all, Confirmation::Cancel));
    QVERIFY(!reclaim(*plan, {}, confirm));
    QVERIFY(!reclaim(*plan, {Kind::CloudHistory, Kind::ManagedVersion}, confirm));
    QVERIFY(QFileInfo::exists(versionPath));
    const auto done = reclaim(*plan, {Kind::ManagedVersion}, confirm);
    CHECK_RESULT(done);
    QCOMPARE(done->items, 1);
    QCOMPARE(done->files, 3);
    QVERIFY(!QFileInfo::exists(versionPath));
    QVERIFY(QFileInfo::exists(free));
    QVERIFY(!reclaim(*plan, {Kind::ModLibrary}, confirm)); // 旧预览失效
    plan = preview(request);
    CHECK_CLEAN(plan);
    CHECK_RESULT(reclaim(*plan, {Kind::ModLibrary}, confirm));
    QVERIFY(!QFileInfo::exists(free));
    QCOMPARE(read(save), "world");
    QCOMPARE(read(root + "/versions/改过客户端/改过客户端.jar"), "user patch");
    QCOMPARE(read(root + "/.modlib/mine.jar"), "mine");
    QCOMPARE(read(root + "/assets/objects/keep"), "asset");
    QCOMPARE(read(root + "/libraries/shared/keep.jar"), "dependency");
    QVERIFY(QFileInfo::exists(root + "/versions/[Managed]玩家修改版/[Managed]玩家修改版.jar"));
    QVERIFY(QFileInfo::exists(rollback));
    QVERIFY(QFileInfo::exists(stale));
  }

  void realBaselinesDeltasAndRestore() {
    QVERIFY(game(instance, a));
    QVERIFY(version(root, "仅基线", a));
    QVERIFY(version(root, "仅差量", b));
    const QDir dir(instance);
    const auto settings = instance + "/config/test.toml";
    const auto save = instance + "/saves/家/level.dat";
    QVERIFY(put(settings, "v1"));
    QVERIFY(put(save, "world"));
    QVERIFY(put(instance + "/config/stable.txt", "persistent"));
    QVERIFY(put(library("historic.jar"), "jar"));
    QVERIFY(index(instance + "/zml/mods.json", modKey("historic.jar")));
    const auto v1 = lc::createConfigurationVersion(dir, "基线");
    CHECK_RESULT(v1);
    QVERIFY(game(instance, b));
    QVERIFY(put(settings, "v2"));
    QVERIFY(put(instance + "/zml/mods.json", "[]"));
    const auto v2 = lc::createConfigurationVersion(dir, "恢复前", lc::SnapshotSource::BeforeRestore);
    CHECK_RESULT(v2);
    QVERIFY(game(instance, c));
    QVERIFY(QFile::remove(settings));
    for (int i = 3; i <= 17; ++i)
      CHECK_RESULT(lc::createConfigurationVersion(dir, QString::number(i)));
    auto history = lc::configurationVersions(dir);
    CHECK_RESULT(history);
    QCOMPARE(history->size(), 17);
    QVERIFY(history->first().baseline);
    QVERIFY(!history->at(15).baseline);
    const auto full = lc::createSnapshot(dir, "全量");
    CHECK_RESULT(full);
    const auto world = lc::createWorldSnapshot(dir, "家", "世界");
    CHECK_RESULT(world);
    const auto orphan = object("unused");
    QVERIFY(put(orphan, "unused"));
    QVERIFY(put(object("wrong"), "invalid hash"));
    const auto plan = preview(request);
    CHECK_CLEAN(plan);
    QCOMPARE(plan->report().estimate(all).items, 1);
    QVERIFY(plan->report().total.snapshotReuseBytes >= 16 * qint64(QByteArray("persistent").size()));
    QVERIFY(found(*plan, object("v1"), State::Referenced));
    QVERIFY(found(*plan, object("v2"), State::Referenced));
    QVERIFY(found(*plan, object("world"), State::Referenced));
    QVERIFY(found(*plan, object("wrong"), State::Uncertain));
    QVERIFY(found(*plan, library("historic.jar"), State::Referenced));
    QVERIFY(found(*plan, root + "/versions/仅基线", State::Referenced));
    QVERIFY(found(*plan, root + "/versions/仅差量", State::Referenced));
    CHECK_RESULT(reclaim(*plan, all, confirm));
    QVERIFY(!QFileInfo::exists(orphan));
    QCOMPARE(read(save), "world");
    CHECK_RESULT(lc::compareSnapshots(dir, *v1, *v2));
    CHECK_RESULT(lc::previewRestore(dir, *full));
    CHECK_RESULT(lc::previewWorldRestore(dir, "家", *world));
    const auto restore = lc::previewRestore(dir, *v2);
    CHECK_RESULT(restore);
    CHECK_RESULT(lc::restore(*restore));
    QCOMPARE(read(settings), "v2");
    QCOMPARE(read(save), "world");
  }

  void damagedHistoryBlocksCleanup() {
    QVERIFY(game(instance, a));
    QVERIFY(put(instance + "/options.txt", "first"));
    const QDir dir(instance);
    const auto first = lc::createConfigurationVersion(dir, "first");
    CHECK_RESULT(first);
    QVERIFY(put(instance + "/options.txt", "second"));
    const auto delta = lc::createConfigurationVersion(dir, "second");
    CHECK_RESULT(delta);
    QVERIFY(put(object("orphan"), "orphan"));
    auto plan = preview(request);
    CHECK_CLEAN(plan);
    const auto file = *delta + "/zml-instance.json";
    auto header = QJsonDocument::fromJson(read(file)).object();
    header["parent"] = "../../bad";
    QVERIFY(json(file, header));
    QVERIFY(!reclaim(*plan, all, confirm));
    // 即使目录名摘要同步更新，也不能接受恶意父标识。
    const auto invalid = delta->chopped(64) + hash(read(file));
    QVERIFY(QDir().rename(*delta, invalid));
    plan = preview(request);
    CHECK_RESULT(plan);
    QVERIFY(!plan->report().warnings.isEmpty());
    QCOMPARE(plan->report().estimate(all).items, 0);
    QVERIFY(!reclaim(*plan, all, confirm));
    QCOMPARE(read(object("orphan")), "orphan");
    QCOMPARE(read(object("first")), "first");
  }

  void trashAndMigrationRecoveryPoints() {
    QVERIFY(game(instance, a));
    QVERIFY(put(instance + "/options.txt", "trash history"));
    const auto revision = lc::createConfigurationVersion(QDir(instance), "保留");
    CHECK_RESULT(revision);
    QVERIFY(game(instance, b));
    const auto id = uuid(), instanceId = uuid();
    const auto trash = root + "/zml/instance-trash/" + id;
    QVERIFY(json(instance + "/zml/instance-id.json",
                 {{"format", "zml-instance-identity"}, {"version", 1}, {"id", instanceId}}));
    const QJsonObject entry{{"format", "zml-instance-trash"},
                            {"version", 1},
                            {"id", id},
                            {"instanceId", instanceId},
                            {"name", "玩家"},
                            {"versionAsInstance", false},
                            {"parent", ""},
                            {"wasSelected", false},
                            {"hadHistory", true},
                            {"purging", false},
                            {"deleted", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
    QVERIFY(json(trash + "/entry.json", entry));
    QVERIFY(QDir().rename(instance, trash + "/game"));
    const auto historyPath = root + "/zml/snapshots/" + hash(QStringLiteral("instances/玩家").toUtf8());
    QVERIFY(QDir().rename(historyPath, trash + "/history"));
    const auto migration = root + "/zml/pack-migrations/" +
                           QUuid::createUuid().toString(QUuid::WithoutBraces) + "/instances/旧包";
    QVERIFY(game(migration, c));
    QVERIFY(put(library("pack.jar"), "protected"));
    QVERIFY(index(migration + "/zml/mods.json", modKey("pack.jar")));
    QVERIFY(version(root, "历史", a));
    QVERIFY(version(root, "回收站", b));
    QVERIFY(version(root, "撤销迁移", c));
    QVERIFY(put(object("orphan"), "orphan"));
    auto plan = preview(request);
    CHECK_CLEAN(plan);
    QCOMPARE(plan->report().estimate(all).items, 1);
    QVERIFY(found(*plan, object("trash history"), State::Referenced));
    QVERIFY(found(*plan, library("pack.jar"), State::Referenced));
    QVERIFY(found(*plan, root + "/versions/撤销迁移", State::Referenced));
    QVERIFY(found(*plan, root + "/versions/回收站", State::Referenced));
    QVERIFY(found(*plan, root + "/versions/历史", State::Referenced));
    CHECK_RESULT(reclaim(*plan, all, confirm));
    QCOMPARE(read(object("trash history")), "trash history");
    QVERIFY(put(object("orphan"), "orphan"));
    QVERIFY(put(trash + "/entry.json", "{}"));
    plan = preview(request);
    CHECK_RESULT(plan);
    QVERIFY(!plan->report().warnings.isEmpty());
    QCOMPARE(plan->report().estimate(all).items, 0);
    QVERIFY(json(trash + "/entry.json", entry));
    QVERIFY(put(root + "/zml/.instance-operation-test/journal", "in progress"));
    plan = preview(request);
    CHECK_RESULT(plan);
    QCOMPARE(plan->report().estimate(all).items, 0);
  }

  void retentionAndCloudAreProtected() {
    QVERIFY(game(instance, c));
    const auto cloud = instance + "/zml/cloud-sync/channel";
    QVERIFY(json(cloud + "/received-synthetic.json", {{"minecraft", a}}));
    QVERIFY(put(cloud + "/parts/" + hash("data"), "data"));
    QVERIFY(version(root, "云副本", a));
    QVERIFY(version(root, "保留", b));
    QVERIFY(put(object("pinned"), "pinned"));
    QVERIFY(put(library("hold.jar"), "hold"));
    QVERIFY(put(library("extra.jar"), "extra"));
    QVERIFY(put(root + "/zml/retention.json", "{}"));
    auto plan = preview(request);
    CHECK_RESULT(plan);
    QCOMPARE(plan->report().estimate(all).items, 0);
    References refs;
    refs.coveredMetadata << "zml/retention.json";
    refs.versionRequirements << QJsonObject{{"minecraftVersion", b}};
    refs.snapshotHashes << hash("pinned");
    refs.retainedPaths << ".modlib/" + modKey("hold.jar");
    request.readReferences = [&](const QString &) -> Result<References> { return refs; };
    request.reserve = reserve;
    plan = preview(request);
    CHECK_CLEAN(plan);
    QCOMPARE(plan->report().estimate(all).items, 1);
    QVERIFY(found(*plan, instance + "/zml/cloud-sync", State::ReportOnly));
    QVERIFY(found(*plan, root + "/versions/云副本", State::Referenced));
    QVERIFY(!reclaim(*plan, {Kind::CloudHistory}, confirm));
    refs.libraryEntries << modKey("extra.jar");
    QVERIFY(!reclaim(*plan, all, confirm));
    QVERIFY(QFileInfo::exists(library("extra.jar")));
    refs.libraryEntries.clear();
    plan = preview(request);
    CHECK_CLEAN(plan);
    CHECK_RESULT(reclaim(*plan, all, confirm));
    QCOMPARE(read(cloud + "/parts/" + hash("data")), "data");
    QCOMPARE(read(object("pinned")), "pinned");
    QCOMPARE(read(library("hold.jar")), "hold");
    QVERIFY(!QFileInfo::exists(library("extra.jar")));
  }

  void stagingRequiresReleaseAndExclusiveLease() {
    const auto work = temp->filePath("zml-install-Abc123");
    const auto payload = work + "/requests/0/client.jar";
    const auto inFlight = work + "/requests/1/core.jar";
    const auto user = work + "/requests/2/level.dat";
    const auto uncertain = work + "/requests/3/pending.jar";
    const auto other = temp->filePath("zml-install-Unseen/requests/0/other.jar");
    const auto part = root + "/zml/downloads/" + uuid() + "/payload.part";
    const auto partialMod = library("resumable.jar");
    const auto partialObject = object("in transfer");
    QVERIFY(put(partialMod, "unfinished"));
    QVERIFY(put(partialMod + ".aria2", "resume"));
    QVERIFY(put(partialObject, "in transfer"));
    QVERIFY(put(partialObject + ".aria2", "resume"));
    QVERIFY(put(payload, "client"));
    QVERIFY(put(part, "fragment"));
    QVERIFY(put(inFlight, "half"));
    QVERIFY(put(inFlight + ".aria2", "resume"));
    QVERIFY(put(user, "world"));
    QVERIFY(put(uncertain, "wrong-hash"));
    QVERIFY(put(other, "other"));
    request.installerWorkspaces.insert(work, root);
    auto plan = preview(request);
    CHECK_CLEAN(plan);
    QCOMPARE(plan->report().estimate(all).items, 0);
    QVERIFY(found(*plan, payload, State::Uncertain));
    QVERIFY(found(*plan, partialMod, State::Uncertain));
    QVERIFY(found(*plan, partialObject, State::Uncertain));
    References refs;
    refs.releasedDownloads = {{payload, digest("client")}, {inFlight, digest("half")},
                              {user, digest("world")},     {other, digest("other")},
                              {part, digest("fragment")},  {uncertain, digest("wrong")}};
    request.readReferences = [&](const QString &) -> Result<References> { return refs; };
    plan = preview(request);
    CHECK_CLEAN(plan);
    QCOMPARE(plan->report().estimate(all).items, 0);
    bool downloading = true;
    std::weak_ptr<const void> held;
    request.reserve = [&](const QStringList &) -> Result<Request::Lease> {
      if (downloading)
        return std::unexpected(QStringLiteral("仍有下载租约"));
      auto lease = std::make_shared<const int>(42);
      held = lease;
      return lease;
    };
    plan = preview(request);
    CHECK_CLEAN(plan);
    QCOMPARE(plan->report().estimate(all).items, 2);
    QVERIFY(!reclaim(*plan, all, confirm));
    QCOMPARE(read(payload), "client");
    downloading = false;
    refs.releasedDownloads.remove(payload);
    QVERIFY(!reclaim(*plan, all, confirm));
    QVERIFY(held.expired());
    refs.releasedDownloads.insert(payload, digest("client"));
    plan = preview(request);
    CHECK_CLEAN(plan);
    CHECK_RESULT(reclaim(*plan, {Kind::Download}, confirm));
    QVERIFY(held.expired());
    QVERIFY(!QFileInfo::exists(payload));
    QVERIFY(!QFileInfo::exists(part));
    QCOMPARE(read(partialMod), "unfinished");
    QCOMPARE(read(partialObject), "in transfer");
    QCOMPARE(read(inFlight), "half");
    QCOMPARE(read(inFlight + ".aria2"), "resume");
    QCOMPARE(read(user), "world");
    QCOMPARE(read(uncertain), "wrong-hash");
    QCOMPARE(read(other), "other");
  }

  void stalePreviewsNeverApply() {
    const auto orphan = library("free.jar");
    QVERIFY(put(orphan, "original"));
    QVERIFY(version(root, "old", a));
    QVERIFY(game(instance, b));
    auto plan = preview(request);
    CHECK_CLEAN(plan);
    QCOMPARE(plan->report().estimate(all).items, 2);
    QVERIFY(game(instance, a)); // 新增同规格引用
    QVERIFY(!reclaim(*plan, all, confirm));
    QVERIFY(QFileInfo::exists(root + "/versions/old/old.jar"));
    QCOMPARE(read(orphan), "original");
    plan = preview(request);
    CHECK_CLEAN(plan);
    QVERIFY(linkFile(orphan, temp->filePath("outside")));
    QVERIFY(!reclaim(*plan, all, confirm));
    QVERIFY(QFile::remove(temp->filePath("outside")));
    plan = preview(request);
    CHECK_CLEAN(plan);
    auto modified = QFileInfo(orphan).lastModified();
    QVERIFY(put(orphan, "mutated!"));
    QFile same(orphan);
    QVERIFY(same.open(QIODevice::ReadWrite));
    QVERIFY(same.setFileTime(modified, QFileDevice::FileModificationTime));
    same.close();
    QVERIFY(!reclaim(*plan, all, confirm));
    QCOMPARE(read(orphan), "mutated!");
    plan = preview(request);
    CHECK_CLEAN(plan);
    const auto folder = root + "/.modlib";
    const auto backup = temp->filePath("moved-library");
    QVERIFY(QDir().rename(folder, backup));
    QVERIFY(put(orphan, "mutated!"));
    QVERIFY(!reclaim(*plan, all, confirm));
    QCOMPARE(read(orphan), "mutated!");
    QCOMPARE(read(backup + '/' + modKey("free.jar")), "mutated!");
    plan = preview(request);
    CHECK_CLEAN(plan);
    QVERIFY(index(instance + "/zml/mods.json", modKey("free.jar")));
    QVERIFY(!reclaim(*plan, all, confirm));
    QCOMPARE(read(orphan), "mutated!");
  }

  void locksAndWorldSession() {
    QVERIFY(game(instance, a));
    const auto mod = library("one.jar");
    QVERIFY(put(mod, "one"));
    const auto world = instance + "/saves/Home/session.lock";
    QVERIFY(put(world, "session"));
    const auto plan = preview(request);
    CHECK_CLEAN(plan);
    const QStringList locks{root + "/zml/install.lock",
                            root + "/.modlib/.lock",
                            root + "/zml/.instance-create.lock",
                            root + "/zml/.storage-management.lock",
                            root + "/zml/.lifecycle-" + hash(QStringLiteral("instances/玩家").toUtf8()) +
                                ".lock",
                            instance + "/zml/cloud-sync.lock"};
    for (const auto &path : locks) {
      QLockFile lock(path);
      lock.setStaleLockTime(0);
      QVERIFY(lock.tryLock(0));
      QVERIFY(!reclaim(*plan, all, confirm));
      QVERIFY(lock.isLocked());
      const auto busy = preview(request);
      CHECK_RESULT(busy);
      QVERIFY(!busy->report().warnings.isEmpty());
      QCOMPARE(busy->report().estimate(all).items, 0);
    }
    {
      const auto lease = InstanceModLock::acquire(QDir(instance));
      CHECK_RESULT(lease);
#ifdef Q_OS_LINUX
      // 同进程 JNI 的进程锁不能因为预览打开、关闭 session.lock 而丢失。
      QFile posix(world);
      QVERIFY(posix.open(QIODevice::ReadWrite));
      struct flock gameLock{};
      gameLock.l_type = F_WRLCK;
      gameLock.l_whence = SEEK_SET;
      QCOMPARE(::fcntl(posix.handle(), F_SETLK, &gameLock), 0);
#endif
      QVERIFY(!reclaim(*plan, all, confirm));
      const auto busy = preview(request);
      CHECK_RESULT(busy);
      QCOMPARE(busy->report().estimate(all).items, 0);
#ifdef Q_OS_LINUX
      QCOMPARE(::fcntl(posix.handle(), F_OFD_GETLK, &gameLock), 0);
      QCOMPARE(gameLock.l_type, F_WRLCK);
#endif
    }
#ifdef Q_OS_LINUX
    {
      QFile worldLock(world);
      QVERIFY(worldLock.open(QIODevice::ReadWrite));
      struct flock lock{};
      lock.l_type = F_WRLCK;
      lock.l_whence = SEEK_SET;
      QCOMPARE(::fcntl(worldLock.handle(), F_OFD_SETLK, &lock), 0);
      QVERIFY(!reclaim(*plan, all, confirm));
      const auto busy = preview(request);
      CHECK_RESULT(busy);
      QCOMPARE(busy->report().estimate(all).items, 0);
    }
    {
      QFile worldLock(world);
      QVERIFY(worldLock.open(QIODevice::ReadWrite));
      QCOMPARE(::flock(worldLock.handle(), LOCK_EX | LOCK_NB), 0);
      QVERIFY(!reclaim(*plan, all, confirm));
      const auto busy = preview(request);
      CHECK_RESULT(busy);
      QCOMPARE(busy->report().estimate(all).items, 0);
    }
#endif
    QCOMPARE(read(mod), "one");
    CHECK_RESULT(reclaim(*plan, all, confirm));
    QCOMPARE(read(world), "session");
    QVERIFY(!QFileInfo::exists(mod));
    for (const auto &path : locks)
      QVERIFY(!QFileInfo::exists(path));
  }

  void twoConcurrentCollectors() {
    QVERIFY(put(library("one.jar"), "one"));
    QSemaphore locked;
    QSemaphore resume;
    std::atomic_int visits{0};
    request.readReferences = [&](const QString &) -> Result<References> {
      if (++visits == 2) {
        locked.release();
        if (!resume.tryAcquire(1, 5000))
          return std::unexpected(QStringLiteral("同步超时"));
      }
      return References{};
    };
    const auto plan = preview(request);
    CHECK_CLEAN(plan);
    auto first = QtConcurrent::run([plan] { return reclaim(*plan, all, confirm); });
    const bool started = locked.tryAcquire(1, 5000);
    auto second = reclaim(*plan, all, confirm);
    resume.release();
    first.waitForFinished();
    QVERIFY(started);
    QVERIFY(!second);
    CHECK_RESULT(first.result());
    QVERIFY(!QFileInfo::exists(library("one.jar")));
    QVERIFY(stages(root + "/.modlib").isEmpty());
  }

  void lateFailureRollbackAndCancel() {
    const auto source = library("one.jar");
    const auto other = object("also");
    QVERIFY(put(source, "original"));
    QVERIFY(put(other, "also"));
    auto cancel = std::make_shared<std::atomic_bool>(true);
    QVERIFY(!preview(request, cancel));
    cancel->store(false);
    enum class Event { Cancel, Reference, Error, NewFile, Collision };
    for (const auto event :
         {Event::Cancel, Event::Reference, Event::Error, Event::NewFile, Event::Collision}) {
      int checks = 0;
      bool isolated = false;
      request.readReferences = [&](const QString &) -> Result<References> {
        References refs;
        if (++checks == 3) {
          isolated = !QFileInfo::exists(source) && !QFileInfo::exists(other);
          switch (event) {
          case Event::Cancel:
            cancel->store(true);
            break;
          case Event::Reference:
            refs.libraryEntries << modKey("one.jar");
            break;
          case Event::Error:
            return std::unexpected(QStringLiteral("模拟引用服务失败"));
          case Event::NewFile:
            if (!game(instance, a))
              return std::unexpected(QStringLiteral("写入测试引用失败"));
            break;
          case Event::Collision:
            if (!put(source, "replacement"))
              return std::unexpected(QStringLiteral("写入测试文件失败"));
            break;
          }
        }
        return refs;
      };
      cancel->store(false);
      const auto plan = preview(request);
      CHECK_CLEAN(plan);
      const auto result = reclaim(*plan, all, confirm, cancel);
      QVERIFY(!result);
      QVERIFY(isolated);
      QCOMPARE(read(other), "also");
      const auto interrupted = stages(root + "/.modlib");
      if (event != Event::Collision) {
        QCOMPARE(read(source), "original");
        QVERIFY(interrupted.isEmpty());
      } else {
        QCOMPARE(read(source), "replacement");
        QCOMPARE(interrupted.size(), 1);
        const auto saved = root + "/.modlib/" + interrupted.first() + '/' + modKey("one.jar");
        QCOMPARE(read(saved), "original");
        QVERIFY(result.error().contains(saved));
        request.readReferences = {};
        const auto again = preview(request);
        CHECK_RESULT(again);
        QVERIFY(!again->report().warnings.isEmpty());
        QCOMPARE(again->report().estimate(all).items, 0);
      }
    }
  }

  void maliciousPathsAndUncertainReferences() {
    const auto outside = temp->filePath("external");
    const auto file = library("target.jar");
    QVERIFY(put(file, "keep"));
    QVERIFY(put(outside, "user"));
    auto invalid = request;
    invalid.roots << root + "/.modlib";
    QVERIFY(!preview(invalid));
    invalid.roots = QStringList{"."};
    QVERIFY(!preview(invalid));
    invalid.roots = QStringList{root + "/../根目录"};
    QVERIFY(!preview(invalid));
    invalid = request;
    invalid.readReferences = [](const QString &) -> Result<References> {
      References refs;
      refs.retainedPaths << "../external";
      return refs;
    };
    auto plan = preview(invalid);
    CHECK_RESULT(plan);
    QCOMPARE(plan->report().estimate(all).items, 0);
    QVERIFY(version(root, "evil", a, false, {}, {{"id", "evil"}, {"inheritsFrom", "../external"}}));
    plan = preview(request);
    CHECK_RESULT(plan);
    QCOMPARE(plan->report().estimate(all).items, 0);
    QVERIFY(version(root, "evil", a, false));
    QVERIFY(game(instance, a));
    QVERIFY(index(instance + "/zml/mods.json", "../escaped"));
    plan = preview(request);
    CHECK_RESULT(plan);
    QVERIFY(!reclaim(*plan, all, confirm));
    QVERIFY(put(instance + "/zml/mods.json", "[]"));
#ifdef Q_OS_LINUX
    plan = preview(request);
    CHECK_CLEAN(plan);
    const auto folder = root + "/.modlib";
    const auto swapped = temp->filePath("real");
    QVERIFY(QDir().rename(folder, swapped));
    QVERIFY(QFile::link(swapped, folder));
    QVERIFY(!reclaim(*plan, all, confirm));
    plan = preview(request);
    CHECK_RESULT(plan);
    QCOMPARE(plan->report().estimate(all).items, 0);
    QVERIFY(QFile::remove(folder));
    QVERIFY(QDir().rename(swapped, folder));
    plan = preview(request);
    CHECK_CLEAN(plan);
    QVERIFY(QFile::link(outside, root + "/zml/install.lock"));
    QVERIFY(!reclaim(*plan, all, confirm));
    QCOMPARE(read(outside), "user");
    QVERIFY(QFile::remove(root + "/zml/install.lock"));
    QVERIFY(QFile::link(outside, library("malicious.jar")));
    plan = preview(request);
    CHECK_RESULT(plan);
    QCOMPARE(plan->report().estimate(all).items, 0);
#endif
    QCOMPARE(read(outside), "user");
    QCOMPARE(read(file), "keep");
  }

  void realModLibraryInstallation() {
    QVERIFY(game(instance, a));
    const auto download = temp->filePath("payload.jar");
    const QByteArray bytes = "verified mock jar";
    QVERIFY(put(download, bytes));
    const ModRef ref{"modrinth", "project", "release"};
    ModFile file;
    file.fileName = "original.jar";
    file.urls = {QUrl("https://mock.invalid/original.jar")};
    file.size = bytes.size();
    file.hashes.insert("sha256", hash(bytes));
    const ModLibrary lib{QDir(root)};
    const QDir directory(instance + "/mods");
    const auto installed = lib.install(ref, file, directory, download);
    CHECK_RESULT(installed);
    const auto stored = root + "/.modlib/" + installed->entryName;
    const auto linked = directory.filePath(file.fileName);
    QVERIFY(isSameFile(QFileInfo(linked).filesystemFilePath(), QFileInfo(stored).filesystemFilePath()) ==
            true);
    auto plan = preview(request);
    CHECK_CLEAN(plan);
    QVERIFY(found(*plan, stored, State::Referenced));
    QCOMPARE(plan->report().estimate(all).items, 0);
    QVERIFY(QFile::remove(linked)); // 模拟用户已在外部卸载
    plan = preview(request);
    CHECK_CLEAN(plan);
    QVERIFY(found(*plan, stored, State::Eligible));
    CHECK_RESULT(reclaim(*plan, all, confirm));
    QVERIFY(!QFileInfo::exists(stored));
    QCOMPARE(read(download), bytes);
  }

#ifdef ZML_STORAGE_WITH_INSTANCE_OPERATIONS
  void independentProcessLeases() {
    QVERIFY(game(instance, a));
    const auto world = instance + "/saves/world/session.lock";
    const auto file = library("free.jar");
    QVERIFY(put(world, "session"));
    QVERIFY(put(file, "free"));
    auto plan = preview(request);
    CHECK_CLEAN(plan);
    const QStringList paths{world, root + "/zml/install.lock", root + "/.modlib/.lock",
                            root + "/zml/.lifecycle-" + hash(QStringLiteral("instances/玩家").toUtf8()) +
                                ".lock"};
    for (const auto &path : paths) {
      QProcess child;
      child.start(QStringLiteral(ZML_STORAGE_LOCK_HELPER), {path == world ? "world" : "launcher", path});
      QVERIFY(child.waitForReadyRead(5000));
      QCOMPARE(child.readLine().trimmed(), QByteArray("ready"));
      const auto attempt = reclaim(*plan, all, confirm);
      child.closeWriteChannel();
      QVERIFY(child.waitForFinished(5000));
      QCOMPARE(child.exitCode(), 0);
      QVERIFY(!attempt);
      QCOMPARE(read(file), "free");
    }
    // 反方向验证。由本模块持锁时，另一个 Qt 进程也必须无法获取同一路径。
    bool blocked = false;
    request.readReferences = [&](const QString &) -> Result<References> {
      if (!QFileInfo::exists(file)) {
        QProcess child;
        child.start(QStringLiteral(ZML_STORAGE_LOCK_HELPER), {"launcher", root + "/zml/install.lock"});
        child.closeWriteChannel();
        blocked = child.waitForFinished(5000) && child.exitStatus() == QProcess::NormalExit &&
                  child.exitCode() == 5;
        if (!blocked)
          return std::unexpected(QStringLiteral("其他进程取得了安装锁"));
      }
      return References{};
    };
    plan = preview(request);
    CHECK_CLEAN(plan);
    CHECK_RESULT(reclaim(*plan, all, confirm));
    QVERIFY(blocked);
    QCOMPARE(read(world), "session");
  }

  void realTrashRestoreAndPurge() {
    namespace ops = zml::instances;
    QVERIFY(game(instance, a));
    QVERIFY(version(root, "依赖", a));
    QVERIFY(put(instance + "/config/settings.toml", "retained"));
    const auto original = lc::createConfigurationVersion(QDir(instance), "before trash");
    CHECK_RESULT(original);
    QVERIFY(put(object("unused"), "unused"));

    const auto trashPlan = ops::previewTrash(QDir(instance));
    CHECK_RESULT(trashPlan);
    const auto deleted = ops::apply(*trashPlan, ops::Confirmation::Proceed);
    CHECK_RESULT(deleted);
    QVERIFY(!QFileInfo::exists(instance));
    auto plan = preview(request);
    CHECK_CLEAN(plan);
    QVERIFY(found(*plan, object("retained"), State::Referenced));
    QVERIFY(found(*plan, root + "/versions/依赖", State::Referenced));
    QCOMPARE(plan->report().estimate(all).items, 1);
    CHECK_RESULT(reclaim(*plan, all, confirm));
    const auto restore = ops::previewRestore(QDir(root), deleted->trashId);
    CHECK_RESULT(restore);
    CHECK_RESULT(ops::apply(*restore, ops::Confirmation::Proceed));
    QCOMPARE(read(instance + "/config/settings.toml"), "retained");
    CHECK_RESULT(lc::previewRestore(QDir(instance), *original));

    const auto next = ops::previewTrash(QDir(instance));
    CHECK_RESULT(next);
    const auto removed = ops::apply(*next, ops::Confirmation::Proceed);
    CHECK_RESULT(removed);
    const auto purge = ops::previewPurge(QDir(root), removed->trashId);
    CHECK_RESULT(purge);
    CHECK_RESULT(ops::apply(*purge, ops::Confirmation::DeletePermanently, removed->name));
    plan = preview(request);
    CHECK_CLEAN(plan);
    QVERIFY(found(*plan, object("retained"), State::Eligible));
    QVERIFY(found(*plan, root + "/versions/依赖", State::Eligible));
    CHECK_RESULT(reclaim(*plan, all, confirm));
    QVERIFY(!QFileInfo::exists(object("retained")));
  }
#endif

  void allRootsValidateBeforeCommit() {
    const auto otherRoot = temp->filePath("另一个根");
    const auto first = library("one.jar");
    const auto second = otherRoot + "/.modlib/" + modKey("two.jar");
    QVERIFY(QDir().mkpath(otherRoot + "/zml"));
    QVERIFY(put(first, "one"));
    QVERIFY(put(second, "two"));
    request.roots << otherRoot;
    auto plan = preview(request);
    CHECK_CLEAN(plan);
    QCOMPARE(plan->report().estimate(all).items, 2);
    QLockFile lock(otherRoot + "/zml/install.lock");
    QVERIFY(lock.tryLock(0));
    QVERIFY(!reclaim(*plan, all, confirm));
    lock.unlock();
    QCOMPARE(read(first), "one");
    QCOMPARE(read(second), "two");

    bool isolated = false;
    request.readReferences = [&](const QString &where) -> Result<References> {
      References refs;
      if (where == otherRoot && !QFileInfo::exists(second)) {
        isolated = !QFileInfo::exists(first);
        refs.libraryEntries << modKey("two.jar");
      }
      return refs;
    };
    plan = preview(request);
    CHECK_CLEAN(plan);
    QVERIFY(!reclaim(*plan, all, confirm));
    QVERIFY(isolated);
    QCOMPARE(read(first), "one");
    QCOMPARE(read(second), "two");
    QVERIFY(stages(root + "/.modlib").isEmpty());
    QVERIFY(stages(otherRoot + "/.modlib").isEmpty());

    request.readReferences = {};
    plan = preview(request);
    CHECK_CLEAN(plan);
    const auto result = reclaim(*plan, all, confirm);
    CHECK_RESULT(result);
    QCOMPARE(result->items, 2);
    QCOMPARE(result->files, 2);
    QCOMPARE(result->logicalBytes, 6);
    QVERIFY(!QFileInfo::exists(first));
    QVERIFY(!QFileInfo::exists(second));
  }

  void ambiguousMetadataAndPendingSnapshots() {
    QVERIFY(game(instance, a));
    const auto file = library("unreferenced.jar");
    QVERIFY(put(file, "keep until resolved"));
    QVERIFY(version(root, "changed", b, true, {}, {{"id", c}, {"mainClass", "user.Client"}}));
    auto plan = preview(request);
    CHECK_CLEAN(plan);
    QVERIFY(found(*plan, root + "/versions/changed", State::Uncertain));
    QCOMPARE(plan->report().estimate(all).items, 1);
    const auto alias = temp->filePath("shared-config.json");
    QVERIFY(linkFile(instance + "/zml/config.json", alias));
    plan = preview(request);
    CHECK_RESULT(plan);
    QVERIFY(!plan->report().warnings.isEmpty());
    QCOMPARE(plan->report().estimate(all).items, 0);
    QVERIFY(QFile::remove(alias));
    const auto history = lc::createConfigurationVersion(QDir(instance), "合法基线");
    CHECK_RESULT(history);
    QVERIFY(put(*history + "/unfinished.json", "{}"));
    plan = preview(request);
    CHECK_RESULT(plan);
    QVERIFY(!plan->report().warnings.isEmpty());
    QVERIFY(!reclaim(*plan, all, confirm));
    QVERIFY(QFile::remove(*history + "/unfinished.json"));
    const auto staging = QFileInfo(*history).absolutePath() + "/.pending-new";
    QVERIFY(QDir().rename(*history, staging));
    plan = preview(request);
    CHECK_RESULT(plan);
    QVERIFY(!plan->report().warnings.isEmpty());
    QCOMPARE(plan->report().estimate(all).items, 0);
    QCOMPARE(read(file), "keep until resolved");
  }

  void unexpectedFileInStageAbortsBeforeDeletingAnything() {
    const auto first = library("orphan.jar");
    const auto second = object("other");
    QVERIFY(put(first, "keep me"));
    QVERIFY(put(second, "other"));
    QString foreign;
    request.readReferences = [&](const QString &) -> Result<References> {
      const auto folder = root + "/.modlib";
      const auto pending = stages(folder);
      if (!pending.isEmpty()) {
        foreign = folder + '/' + pending.first() + "/user.txt";
        if (!put(foreign, "unrelated"))
          return std::unexpected(QStringLiteral("无法写入测试文件"));
      }
      return References{};
    };
    const auto plan = preview(request);
    CHECK_CLEAN(plan);
    const auto result = reclaim(*plan, all, confirm);
    QVERIFY(!result);
    QVERIFY(!foreign.isEmpty());
    QCOMPARE(read(first), "keep me");
    QCOMPARE(read(second), "other");
    QCOMPARE(read(foreign), "unrelated");
    QVERIFY(result.error().contains(QFileInfo(foreign).absolutePath()));
  }

#ifdef Q_OS_LINUX
  void recheckMountIdentityBeforeWriting() {
    const auto candidate = library("guarded.jar");
    QVERIFY(put(candidate, "protected"));
    const auto folder = root + "/.modlib";
    auto original = zml::storage::detail::inspect(folder);
    QVERIFY(original.mountId != 0);
    QCOMPARE(zml::storage::detail::inspect(candidate).mountId, original.mountId);
    zml::storage::detail::Catalog catalog{{folder, original}};
    zml::storage::detail::verifyParents(catalog, candidate);
    // 仅改变保存的挂载标识，模拟同一设备、同一 inode 在另一挂载中出现。
    ++catalog[folder].mountId;
    QVERIFY_THROWS_EXCEPTION(zml::storage::detail::Failure,
                             zml::storage::detail::verifyParents(catalog, candidate));
    QCOMPARE(read(candidate), "protected");
  }

  void replacedLockNeverDeletesReplacement() {
    const auto candidate = library("one.jar");
    const auto lock = root + "/zml/install.lock";
    const auto saved = temp->filePath("moved-lock");
    QVERIFY(put(candidate, "candidate"));
    bool replaced = false;
    bool recognized = false;
    request.readReferences = [&](const QString &) -> Result<References> {
      if (!QFileInfo::exists(candidate) && !replaced) {
        QLockFile probe(lock);
        probe.setStaleLockTime(0);
        qint64 pid = 0;
        QString host, app;
        recognized = probe.getLockInfo(&pid, &host, &app) && pid == QCoreApplication::applicationPid() &&
                     !host.isEmpty() && !app.isEmpty() && !probe.tryLock(0);
        replaced = QFile::rename(lock, saved) && put(lock, "foreign");
        if (!replaced)
          return std::unexpected(QStringLiteral("未能模拟锁替换"));
      }
      return References{};
    };
    const auto plan = preview(request);
    CHECK_CLEAN(plan);
    QVERIFY(!reclaim(*plan, all, confirm));
    QVERIFY(recognized);
    QVERIFY(replaced);
    QCOMPARE(read(candidate), "candidate");
    QCOMPARE(read(lock), "foreign");
    QVERIFY(QFileInfo::exists(saved));
  }
#endif
};

QTEST_MAIN(StorageTest)
#include "StorageTest.moc"
