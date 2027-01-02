#include "../../src/GameInstance/InstanceOperations_p.hpp"
#include "AppContext/AppContext.hpp"
#include "Gui/InstanceTreeWidget.hpp"
#ifdef ZML_TEST_STORAGE_AUDIT
#include "Storage/StorageAudit.hpp"
#endif
#include <QTemporaryDir>
#include <QAction>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QTreeWidget>
#include <QtTest>

using namespace zml::instances;
namespace lifecycle = zml::lifecycle;
#define CHECK_RESULT(value) do { const auto &r_ = (value); if (!r_) QFAIL(qPrintable(r_.error())); } while (false)

static bool put(const QString &path, const QByteArray &data) {
    QFile file(path);
    return QFileInfo(file).dir().mkpath(".") && file.open(QIODevice::WriteOnly) &&
           file.write(data) == data.size() && file.flush();
}

static QByteArray get(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

static QJsonObject json(const QString &path) { return QJsonDocument::fromJson(get(path)).object(); }
static bool independent(const QDir &game) {
    return put(game.filePath("zml/config.json"), R"({"minecraftVersion":"1.21"})");
}
static bool versionFile(const QDir &game, QJsonObject fields = {}) {
    fields.insert("id", game.dirName());
    if (!fields.contains("inheritsFrom")) fields.insert("mainClass", "Example");
    return put(game.filePath(game.dirName() + ".json"), QJsonDocument(fields).toJson());
}
static Result<Change> proceed(const Result<Preview> &plan) {
    if (!plan) return std::unexpected(plan.error());
    return zml::instances::apply(*plan, Confirmation::Proceed);
}
static Result<Change> removeEntry(const QDir &root, const QString &id, const QString &name) {
    auto plan = previewPurge(root, id);
    if (!plan) return std::unexpected(plan.error());
    return zml::instances::apply(*plan, Confirmation::DeletePermanently, name);
}
static QDir historyDir(const QDir &root, const QString &name) {
    return QDir(root.filePath("zml/snapshots/" + QString::fromLatin1(detail::hash(name.toUtf8()))));
}

static bool chooseAction(QTreeWidget *view, QTreeWidgetItem *row, const QString &id) {
    const auto pos = row ? view->visualItemRect(row).center() : QPoint(10, view->viewport()->height() - 5);
    bool found = false;
    QTimer::singleShot(0, view, [&] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!menu) return;
        for (auto *action : menu->actions()) {
            if (action->objectName() != id || !action->isEnabled()) continue;
            found = true;
            QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(action).center());
            break;
        }
        if (menu->isVisible()) menu->close();
    });
    emit view->customContextMenuRequested(pos);
    return found;
}

static QPushButton *button(QDialog *dialog, const char *name) {
    return dialog->findChild<QPushButton *>(name);
}

static QDialog *dialog(InstanceTreeWidget &widget) {
    return widget.findChild<QDialog *>("instanceOperationsDialog");
}

static void capture(QWidget *widget, const QString &name) {
    if (!qEnvironmentVariableIsSet("ZML_INSTANCE_OPERATIONS_CAPTURE")) return;
    QVERIFY(widget->grab().save(QDir(QCoreApplication::applicationDirPath()).filePath(name + ".png")));
}

class InstanceOperationsTest final : public QObject {
    Q_OBJECT
private slots:
    void cleanup() {
        detail::beforeTreeCommit = {};
        detail::beforePurge = {};
        QThreadPool::globalInstance()->waitForDone();
    }
    void renameIndependent() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        AppContext context(QDir(temp.filePath("profile")));
        const QDir root(temp.filePath("game"));
        const QDir original(root.filePath("instances/Alpha"));
        QVERIFY(put(original.filePath("zml/config.json"), R"({"minecraftVersion":"1.21","custom":true})"));
        auto directory = DotMinecraft::create(root, context);
        context.minecraftDirs.append(directory);
        QVERIFY(directory.selectInstance("Alpha"));
        QVERIFY(directory.setInstanceNodes({{"Group", "Alpha"}}));
        const auto rename = previewRename(original, "新名称");
        CHECK_RESULT(rename);
        QVERIFY(!original.exists("zml/instance-id.json"));
        const auto result = zml::instances::apply(*rename, Confirmation::Proceed);
        CHECK_RESULT(result);
        refreshInstances(directory);
        QCOMPARE(directory.selectedInstance, "新名称");
        QCOMPARE(directory.instanceChildren("Group"), QStringList{"新名称"});
        QCOMPARE(directory.instances.size(), 1);
        QCOMPARE(context.minecraftDirs.first().instances.first().name(), "新名称");
        const auto game = directory.instances.first().directory;
        QCOMPARE(game.dirName(), "新名称");
        const auto id = instanceId(game);
        CHECK_RESULT(id);
        QCOMPARE(*id, result->instanceId);
        QCOMPARE(QUuid::fromRfc4122(QByteArray::fromHex(id->toLatin1())).toString(QUuid::Id128), *id);
        QCOMPARE(get(game.filePath("zml/config.json")), QByteArray(R"({"minecraftVersion":"1.21","custom":true})"));
        QVERIFY(!original.exists());
        const auto again = proceed(previewRename(game, "Omega"));
        CHECK_RESULT(again);
        QCOMPARE(again->instanceId, *id);
        QVERIFY(!proceed(rename));
        auto reopened = DotMinecraft::open(root, context);
        QVERIFY(reopened);
        QCOMPARE(reopened->selectedInstance, "Omega");
        QCOMPARE(reopened->instanceChildren("Group"), QStringList{"Omega"});
    }

    void trashAndRestore() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QDir root(temp.path());
        const QDir game(root.filePath("instances/Alpha"));
        QVERIFY(independent(game));
        QVERIFY(put(game.filePath("saves/Test/level.dat"), "original"));
        QVERIFY(put(game.filePath("zml/cloud-sync/binding.json"), "keep"));
        const auto tree = root.filePath("zml/instanceNodes.json");
        const auto selection = root.filePath("zml/instanceSelection.json");
        QVERIFY(put(tree, R"([{"parent":"试玩","child":"Alpha"}])"));
        QVERIFY(put(selection, R"({"selectedInstance":"Alpha","extra":"keep"})"));
        const auto trashed = proceed(previewTrash(game));
        CHECK_RESULT(trashed);
        QVERIFY(!game.exists());
        QCOMPARE(json(selection)["selectedInstance"].toString(), "");
        QCOMPARE(json(selection)["extra"].toString(), "keep");
        const auto nodes = QJsonDocument::fromJson(get(tree)).array();
        QCOMPARE(nodes.size(), 1);
        QCOMPARE(nodes.first().toObject()["child"].toString(), "试玩");
        const auto listing = trashEntries(root);
        CHECK_RESULT(listing);
        QCOMPARE(listing->size(), 1);
        const auto row = listing->first();
        QVERIFY2(row.error.isEmpty(), qPrintable(row.error));
        QCOMPARE(row.id, trashed->trashId);
        QVERIFY(row.wasSelected);
        QCOMPARE(row.parent, "试玩");
        QCOMPARE(row.instanceId, trashed->instanceId);
        QVERIFY(!previewRestore(root, "../other"));
        QVERIFY(!previewPurge(root, row.instanceId));
        QVERIFY(!previewRestore(root, row.id, "试玩"));
        const auto restored = proceed(previewRestore(root, row.id));
        CHECK_RESULT(restored);
        QCOMPARE(restored->parent, "试玩");
        QCOMPARE(restored->instanceId, row.instanceId);
        QCOMPARE(get(game.filePath("saves/Test/level.dat")), "original");
        QCOMPARE(get(game.filePath("zml/cloud-sync/binding.json")), "keep");
        QCOMPARE(json(selection)["selectedInstance"].toString(), "Alpha");
        const auto empty = trashEntries(root);
        CHECK_RESULT(empty);
        QVERIFY(empty->isEmpty());

        const auto again = proceed(previewTrash(game));
        CHECK_RESULT(again);
        QVERIFY(again->trashId != row.id);
        QCOMPARE(again->instanceId, row.instanceId);
        QVERIFY(!previewRestore(root, row.id));
        QVERIFY(put(tree, "[]"));
        QVERIFY(independent(game));
        QVERIFY(put(game.filePath("saves/Test/level.dat"), "other"));
        QVERIFY(put(selection, R"({"selectedInstance":"Alpha"})"));
        QVERIFY(!previewRestore(root, again->trashId));
        const auto alternate = proceed(previewRestore(root, again->trashId, "New"));
        CHECK_RESULT(alternate);
        QVERIFY(alternate->parent.isEmpty());
        QCOMPARE(alternate->selectedInstance, "Alpha");
        QCOMPARE(json(selection)["selectedInstance"].toString(), "Alpha");
        QCOMPARE(get(game.filePath("saves/Test/level.dat")), "other");
        QCOMPARE(get(root.filePath("instances/New/saves/Test/level.dat")), "original");
    }

    void migrateHistory() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QDir root(temp.path()), game(root.filePath("instances/A"));
        QVERIFY(independent(game));
        QVERIFY(put(game.filePath("saves/Test/level.dat"), "world"));
        for (int i = 1; i <= 18; ++i) {
            QVERIFY(put(game.filePath("config/choice.txt"), QByteArray::number(i)));
            CHECK_RESULT(lifecycle::createConfigurationVersion(game, QString::number(i)));
        }
        const auto full = lifecycle::createSnapshot(game, "full");
        const auto world = lifecycle::createWorldSnapshot(game, "Test", "world");
        CHECK_RESULT(full);
        CHECK_RESULT(world);
        const QDir oldHistory = historyDir(root, "instances/A");
        QVERIFY(oldHistory.exists());
        const auto renamed = proceed(previewRename(game, "B"));
        CHECK_RESULT(renamed);
        QVERIFY(renamed->hadHistory);
        QVERIFY(!oldHistory.exists());
        const QDir renamedGame(root.filePath("instances/B"));
        auto configs = lifecycle::configurationVersions(renamedGame);
        CHECK_RESULT(configs);
        QCOMPARE(configs->size(), 18);
        for (const auto &version : *configs) {
            QVERIFY2(version.error.isEmpty(), qPrintable(version.error));
            QCOMPARE(version.label, QString::number(version.sequence));
            CHECK_RESULT(lifecycle::compareSnapshots(renamedGame, version.path));
        }
        const auto history = lifecycle::snapshots(renamedGame);
        CHECK_RESULT(history);
        QCOMPARE(history->size(), 2);
        for (const auto &snapshot : *history) {
            QVERIFY(snapshot.error.isEmpty());
            if (snapshot.world.isEmpty()) CHECK_RESULT(lifecycle::previewRestore(renamedGame, snapshot.path));
            else CHECK_RESULT(lifecycle::previewWorldRestore(renamedGame, "Copy", snapshot.path));
        }
        CHECK_RESULT(lifecycle::createConfigurationVersion(renamedGame, "19"));
        const auto deleted = proceed(previewTrash(renamedGame));
        CHECK_RESULT(deleted);
        QCOMPARE(deleted->instanceId, renamed->instanceId);
        QVERIFY(!historyDir(root, "instances/B").exists());
        QVERIFY(independent(renamedGame));
        CHECK_RESULT(lifecycle::createConfigurationVersion(renamedGame, "unrelated"));
        const auto restored = proceed(previewRestore(root, deleted->trashId, "C"));
        CHECK_RESULT(restored);
        const QDir final(root.filePath("instances/C"));
        QCOMPARE(restored->instanceId, renamed->instanceId);
        const auto reused = lifecycle::configurationVersions(renamedGame);
        CHECK_RESULT(reused);
        QCOMPARE(reused->size(), 1);
        QCOMPARE(reused->first().label, "unrelated");
        configs = lifecycle::configurationVersions(final);
        CHECK_RESULT(configs);
        QCOMPARE(configs->size(), 19);
        const auto rollback = lifecycle::previewRestore(final, configs->last().path);
        CHECK_RESULT(rollback);
        CHECK_RESULT(lifecycle::restore(*rollback));
        QCOMPARE(get(final.filePath("config/choice.txt")), "1");
        QCOMPARE(get(final.filePath("saves/Test/level.dat")), "world");
        const auto after = lifecycle::configurationVersions(final);
        CHECK_RESULT(after);
        QCOMPARE(after->first().sequence, 20);
        const auto snapshots = lifecycle::snapshots(final);
        CHECK_RESULT(snapshots);
        QCOMPARE(snapshots->size(), 2);
        // 全量恢复会精确移除快照中不存在的世界，所以在全量恢复后再创建单世界副本。
        for (const auto &snapshot : *snapshots) {
            if (!snapshot.world.isEmpty()) continue;
            const auto plan = lifecycle::previewRestore(final, snapshot.path);
            CHECK_RESULT(plan);
            CHECK_RESULT(lifecycle::restore(*plan));
        }
        for (const auto &snapshot : *snapshots) {
            if (snapshot.world.isEmpty()) continue;
            const auto plan = lifecycle::previewWorldRestore(final, "Copy", snapshot.path);
            CHECK_RESULT(plan);
            CHECK_RESULT(lifecycle::restore(*plan));
        }
        QCOMPARE(get(final.filePath("saves/Copy/level.dat")), "world");
        QCOMPARE(get(final.filePath("config/choice.txt")), "18");
        const auto identity = instanceId(final);
        CHECK_RESULT(identity);
        QCOMPARE(*identity, renamed->instanceId);
    }

    void directDeletion() {
        QTemporaryDir temp;
        const QDir root(temp.path()), game(root.filePath("instances/A"));
        QVERIFY(independent(game));
        QVERIFY(independent(QDir(root.filePath("instances/Other"))));
        QVERIFY(put(game.filePath("saves/Test/level.dat"), "world"));
        QVERIFY(put(game.filePath("config/.hidden"), "settings"));
        const auto shared = root.filePath(".modlib/shared.jar");
        QVERIFY(put(shared, "keep"));
        QVERIFY(game.mkdir("mods"));
        QVERIFY(createHardLink(QFileInfo(shared).filesystemFilePath(),
                              QFileInfo(game.filePath("mods/mod.jar")).filesystemFilePath()));
        const auto tree = root.filePath("zml/instanceNodes.json");
        const auto selection = root.filePath("zml/instanceSelection.json");
        QVERIFY(put(tree, R"([{"parent":"组","child":"A"}])"));
        QVERIFY(put(selection, R"({"selectedInstance":"A","extra":true})"));
        CHECK_RESULT(lifecycle::createSnapshot(game, "world"));
        const auto history = historyDir(root, "instances/A");
        const auto digest = QString::fromLatin1(detail::hash("world"));
        const auto object = root.filePath("zml/snapshots/objects/" + digest.left(2) + '/' + digest);
        QCOMPARE(get(object), "world");
        const auto plan = previewDelete(game);
        CHECK_RESULT(plan);
        QVERIFY(plan->change().hadHistory && plan->change().trashId.isEmpty());
        QVERIFY(!game.exists("zml/instance-id.json"));
        QVERIFY(!proceed(plan));
        QVERIFY(!zml::instances::apply(*plan, Confirmation::Cancel));
        {
            const auto busy = InstanceModLock::acquire(game);
            CHECK_RESULT(busy);
            QVERIFY(!zml::instances::apply(*plan, Confirmation::DeletePermanently));
        }
        QVERIFY(put(game.filePath("late.txt"), "new"));
        QVERIFY(!zml::instances::apply(*plan, Confirmation::DeletePermanently));
        QCOMPARE(get(game.filePath("late.txt")), "new");
        QVERIFY(history.exists());
        const auto checked = previewDelete(game);
        CHECK_RESULT(checked);
        const auto result = zml::instances::apply(*checked, Confirmation::DeletePermanently);
        CHECK_RESULT(result);
        QVERIFY2(result->warning.isEmpty(), qPrintable(result->warning));
        QVERIFY(!game.exists() && !history.exists());
        QVERIFY(!root.exists("zml/instance-trash"));
        QVERIFY(QDir(root.filePath("zml")).entryList({".instance-operation-*"}, detail::allEntries).isEmpty());
        QVERIFY(root.exists("instances/Other/zml/config.json"));
        QCOMPARE(get(object), "world");
        QCOMPARE(get(shared), "keep");
        QCOMPARE(json(selection)["selectedInstance"].toString(), "");
        QVERIFY(json(selection)["extra"].toBool());
        const auto nodes = QJsonDocument::fromJson(get(tree)).array();
        QCOMPARE(nodes.size(), 1);
        QCOMPARE(nodes.first().toObject()["child"].toString(), "组");
    }

    void directVersionDeletion() {
        QTemporaryDir temp;
        const QDir root(temp.path()), base(root.filePath("versions/Base")), child(root.filePath("versions/Child"));
        QVERIFY(versionFile(base));
        QVERIFY(versionFile(child, {{"inheritsFrom", "Base"}}));
        QVERIFY(!previewDelete(base));
        const auto plan = previewDelete(child);
        CHECK_RESULT(plan);
        QVERIFY(!root.exists("zml"));
        const auto result = zml::instances::apply(*plan, Confirmation::DeletePermanently);
        CHECK_RESULT(result);
        QVERIFY2(result->warning.isEmpty(), qPrintable(result->warning));
        QVERIFY(!child.exists() && base.exists("Base.json"));
        QVERIFY(!root.exists("zml/instance-trash"));
        QVERIFY(put(base.filePath("zml/version.json"), R"({"managed":true})"));
        QVERIFY(!previewDelete(base));
    }

    void rollbackDirectDeletion() {
        QTemporaryDir temp;
        const QDir root(temp.path()), game(root.filePath("instances/A"));
        QVERIFY(independent(game));
        const auto tree = root.filePath("zml/instanceNodes.json");
        const auto selection = root.filePath("zml/instanceSelection.json");
        QVERIFY(put(tree, R"([{"parent":"组","child":"A"}])"));
        QVERIFY(put(selection, R"({"selectedInstance":"A"})"));
        const auto original = get(tree);
        const auto full = lifecycle::createSnapshot(game, "keep");
        CHECK_RESULT(full);
        const auto plan = previewDelete(game);
        CHECK_RESULT(plan);
        detail::beforeTreeCommit = [&] {
            QVERIFY(!game.exists() && !root.exists("zml/instance-trash"));
            QVERIFY(put(selection, R"({"selectedInstance":"","external":true})"));
        };
        QVERIFY(!zml::instances::apply(*plan, Confirmation::DeletePermanently));
        QVERIFY(game.exists("zml/config.json") && QDir(*full).exists());
        QCOMPARE(get(tree), original);
        QVERIFY(json(selection)["external"].toBool());
        QVERIFY(!root.exists("zml/instance-trash"));
    }

    void unexpectedFileDuringDeletion() {
        QTemporaryDir temp;
        const QDir root(temp.path()), game(root.filePath("instances/A"));
        QVERIFY(independent(game));
        QVERIFY(independent(QDir(root.filePath("instances/Other"))));
        const auto selection = root.filePath("zml/instanceSelection.json");
        QVERIFY(put(selection, R"({"selectedInstance":"Other"})"));
        const auto plan = previewDelete(game);
        CHECK_RESULT(plan);
        QString extra;
        detail::beforeTreeCommit = [&] {
            const QDir zml(root.filePath("zml"));
            const auto pending = zml.entryList({".instance-operation-*"}, detail::allEntries);
            QCOMPARE(pending.size(), 1);
            extra = zml.filePath(pending.first() + "/game/external.txt");
            QVERIFY(put(extra, "keep"));
        };
        const auto result = zml::instances::apply(*plan, Confirmation::DeletePermanently);
        CHECK_RESULT(result);
        QVERIFY(!result->warning.isEmpty());
        QCOMPARE(get(extra), "keep");
        QVERIFY(!game.exists() && !root.exists("zml/instance-trash"));
        QCOMPARE(json(selection)["selectedInstance"].toString(), "Other");
    }

    void permanentDeletion() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QDir root(temp.path()), game(root.filePath("instances/Delete"));
        QVERIFY(independent(game));
        QVERIFY(put(game.filePath("config/a.txt"), "sample"));
        QVERIFY(put(game.filePath("saves/world/.hidden"), "world"));
        const auto library = root.filePath(".modlib/library.jar");
        QVERIFY(put(library, "shared"));
        QVERIFY(game.mkdir("mods"));
        QVERIFY(createHardLink(QFileInfo(library).filesystemFilePath(),
                              QFileInfo(game.filePath("mods/mod.jar")).filesystemFilePath()));
        CHECK_RESULT(lifecycle::createConfigurationVersion(game, "before delete"));
        const auto digest = QString::fromLatin1(detail::hash("sample"));
        const auto object = root.filePath("zml/snapshots/objects/" + digest.left(2) + '/' + digest);
        QCOMPARE(get(object), "sample");
        const auto trashed = proceed(previewTrash(game));
        CHECK_RESULT(trashed);
        const auto id = trashed->trashId;
        const auto plan = previewPurge(root, id);
        CHECK_RESULT(plan);
        QVERIFY(plan->change().files >= 6);
        QVERIFY(!zml::instances::apply(*plan, Confirmation::Cancel));
        QVERIFY(!proceed(plan));
        QVERIFY(!zml::instances::apply(*plan, Confirmation::DeletePermanently, "delete"));
        const QDir trash(root.filePath("zml/instance-trash/" + id));
        QVERIFY(put(trash.filePath("game/late.txt"), "new"));
        QVERIFY(!zml::instances::apply(*plan, Confirmation::DeletePermanently, "Delete"));
        QCOMPARE(get(trash.filePath("game/late.txt")), "new");
        QVERIFY(independent(game));
        CHECK_RESULT(removeEntry(root, id, "Delete"));
        QVERIFY(!trash.exists());
        QVERIFY(game.exists("zml/config.json"));
        QCOMPARE(get(library), "shared");
        QCOMPARE(get(object), "sample");
        QVERIFY(!previewPurge(root, id));
    }

    void versionReferences() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QDir root(temp.path());
        const QDir base(root.filePath("versions/Base")), child(root.filePath("versions/Child"));
        const QDir next(root.filePath("versions/重命名")), other(root.filePath("versions/Other"));
        const QDir indirect(root.filePath("versions/Grandchild"));
        QVERIFY(versionFile(base, {{"jar", "Base"}, {"extra", 42}}));
        QVERIFY(put(base.filePath("Base.jar"), "client"));
        const auto before = regularFileIdentity(QFileInfo(base.filePath("Base.jar")).filesystemFilePath());
        QVERIFY(before);
        const auto bytes = get(base.filePath("Base.json"));
        QVERIFY(put(base.filePath("Base.json.sha1"), QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex()));
        QVERIFY(versionFile(child, {{"inheritsFrom", "Base"}, {"custom", true}}));
        QVERIFY(versionFile(indirect, {{"inheritsFrom", "Child"}}));
        QVERIFY(versionFile(other, {{"jar", "Base"}}));
        QVERIFY(put(root.filePath("zml/instanceSelection.json"), R"({"selectedInstance":"Base"})"));
        QVERIFY(put(root.filePath("zml/instanceNodes.json"), R"([{"parent":"组","child":"Base"}])"));
        QVERIFY(put(base.filePath("options.txt"), "one"));
        CHECK_RESULT(lifecycle::createSnapshot(base, "original"));
        CHECK_RESULT(lifecycle::createConfigurationVersion(child, "child"));
        QVERIFY(!previewTrash(base));
        const auto preview = previewRename(base, "重命名");
        CHECK_RESULT(preview);
        QVERIFY(preview->change().references.contains("Child"));
        QVERIFY(preview->change().references.contains("Other"));
        {
            const auto running = InstanceModLock::acquire(indirect);
            CHECK_RESULT(running);
            QVERIFY(!proceed(preview));
            QVERIFY(base.exists());
        }
        const auto renamed = proceed(preview);
        CHECK_RESULT(renamed);
        QVERIFY(!base.exists());
        QVERIFY(!next.exists("Base.json"));
        QVERIFY(!next.exists("Base.jar"));
        const auto client = json(next.filePath("重命名.json"));
        QCOMPARE(client["id"].toString(), "重命名");
        QCOMPARE(client["jar"].toString(), "重命名");
        QCOMPARE(client["extra"].toInt(), 42);
        const auto after = regularFileIdentity(QFileInfo(next.filePath("重命名.jar")).filesystemFilePath());
        QVERIFY(after && *before == *after);
        QCOMPARE(get(next.filePath("重命名.json.sha1")),
                 QCryptographicHash::hash(get(next.filePath("重命名.json")), QCryptographicHash::Sha1).toHex());
        QCOMPARE(json(child.filePath("Child.json"))["inheritsFrom"].toString(), "重命名");
        QVERIFY(json(child.filePath("Child.json"))["custom"].toBool());
        QCOMPARE(json(other.filePath("Other.json"))["jar"].toString(), "重命名");
        QCOMPARE(json(indirect.filePath("Grandchild.json"))["inheritsFrom"].toString(), "Child");
        AppContext context(QDir(temp.filePath("profile")));
        const auto directory = DotMinecraft::open(root, context);
        QVERIFY(directory);
        QCOMPARE(directory->selectedInstance, "重命名");
        QCOMPARE(directory->instanceChildren("组"), QStringList{"重命名"});
        QCOMPARE(directory->versions.size(), 4);
        for (const auto &version : directory->versions) {
            QVERIFY(version.isLoaded());
            QCOMPARE(version.resolvedJson()["jar"].toString(), "重命名");
            QCOMPARE(version.spec.minecraftVersion, version.id() == "Other" ? "Other" : "Base");
        }
        const auto snapshots = lifecycle::snapshots(next);
        CHECK_RESULT(snapshots);
        QCOMPARE(snapshots->size(), 1);
        const auto restored = lifecycle::previewRestore(next, snapshots->first().path);
        CHECK_RESULT(restored);
        const auto digest = next.filePath("重命名.json.sha1");
        const auto expected = get(digest);
        QVERIFY(!expected.isEmpty());
        QVERIFY(!restored->removed().contains("重命名.json.sha1"));
        CHECK_RESULT(lifecycle::restore(*restored));
        QCOMPARE(get(digest), expected);
        const auto childHistory = lifecycle::configurationVersions(child);
        CHECK_RESULT(childHistory);
        CHECK_RESULT(lifecycle::previewRestore(child, childHistory->first().path));
        QVERIFY(!previewTrash(next));
    }

    void versionTrash() {
        QTemporaryDir temp;
        const QDir root(temp.path());
        const QDir parent(root.filePath("versions/[Managed]1.21")), game(root.filePath("versions/[Managed]User"));
        const QDir child(root.filePath("versions/child"));
        QVERIFY(versionFile(parent));
        QVERIFY(put(parent.filePath("zml/version.json"), R"({"managed":true,"minecraftVersion":"1.21"})"));
        const auto original = get(parent.filePath("[Managed]1.21.json"));
        QVERIFY(!previewTrash(parent));
        QVERIFY(!previewRename(parent, "new"));
        QVERIFY(versionFile(game, {{"inheritsFrom", "[Managed]1.21"}}));
        QVERIFY(put(game.filePath("zml/version.json"), R"({"managed":false,"minecraftVersion":"1.21"})"));
        QVERIFY(versionFile(child, {{"inheritsFrom", "[Managed]User"}}));
        const auto removedChild = proceed(previewTrash(child));
        CHECK_RESULT(removedChild);
        QVERIFY(!previewTrash(game));
        const auto renamed = proceed(previewRename(game, "New"));
        CHECK_RESULT(renamed);
        const auto restoredChild = proceed(previewRestore(root, removedChild->trashId));
        CHECK_RESULT(restoredChild);
        QCOMPARE(json(child.filePath("child.json"))["inheritsFrom"].toString(), "New");
        const auto deletedChild = proceed(previewTrash(child));
        CHECK_RESULT(deletedChild);
        CHECK_RESULT(removeEntry(root, deletedChild->trashId, "child"));
        const auto deleted = proceed(previewTrash(QDir(root.filePath("versions/New"))));
        CHECK_RESULT(deleted);
        const auto restored = proceed(previewRestore(root, deleted->trashId, "Alt"));
        CHECK_RESULT(restored);
        const auto result = json(root.filePath("versions/Alt/Alt.json"));
        QCOMPARE(result["inheritsFrom"].toString(), "[Managed]1.21");
        QCOMPARE(result["id"].toString(), "Alt");
        QCOMPARE(restored->instanceId, renamed->instanceId);
        QCOMPARE(get(parent.filePath("[Managed]1.21.json")), original);
        QVERIFY(versionFile(child, {{"jar", "Alt"}}));
        QVERIFY(put(child.filePath("zml/version.json"), R"({"managed":true})"));
        QVERIFY(!previewRename(QDir(root.filePath("versions/Alt")), "Another"));
        QVERIFY(!previewTrash(QDir(root.filePath("versions/Alt"))));
    }

    void thirdPartyVersionName() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QDir root(temp.path()), game(root.filePath("versions/User label"));
        const QByteArray source = "{\n  \"mainClass\" : \"Example\", \"id\" : \"1.21.4\"\n}\n";
        const auto digest = QCryptographicHash::hash(source, QCryptographicHash::Sha1).toHex().toUpper() + "\n";
        QVERIFY(put(game.filePath("User label.json"), source));
        QVERIFY(put(game.filePath("User label.json.sha1"), digest));
        QVERIFY(put(game.filePath("User label.jar"), "jar"));
        QVERIFY(!previewRename(game, QString(249, 'a')));
        CHECK_RESULT(proceed(previewRename(game, "Renamed")));
        const QDir renamed(root.filePath("versions/Renamed"));
        QCOMPARE(get(renamed.filePath("Renamed.json")), source);
        QCOMPARE(get(renamed.filePath("Renamed.json.sha1")), digest);
        QCOMPARE(get(renamed.filePath("Renamed.jar")), "jar");
        QVERIFY(!renamed.exists("zml/version.json"));
        AppContext context(QDir(temp.filePath("profile")));
        const auto directory = DotMinecraft::open(root, context);
        QVERIFY(directory);
        QCOMPARE(directory->versions.size(), 1);
        QCOMPARE(directory->versions.first().spec.minecraftVersion, "1.21.4");
        QCOMPARE(directory->instances.first().name(), "Renamed");
    }

    void incomingReferencesAfterTrash() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QDir root(temp.path()), source(root.filePath("versions/Base"));
        QVERIFY(versionFile(source));
        const auto entry = proceed(previewTrash(source));
        CHECK_RESULT(entry);
        const QDir child(root.filePath("versions/NewChild"));
        QVERIFY(versionFile(child, {{"inheritsFrom", "Base"}}));
        QVERIFY(!previewPurge(root, entry->trashId));
        QVERIFY(!previewRestore(root, entry->trashId, "Other"));
        CHECK_RESULT(proceed(previewRestore(root, entry->trashId)));
        QCOMPARE(json(child.filePath("NewChild.json"))["inheritsFrom"].toString(), "Base");
        QVERIFY(!previewTrash(source));
    }

    void nameAndDirectoryConflicts() {
        QTemporaryDir temp;
        const QDir root(temp.path()), game(root.filePath("instances/One"));
        QVERIFY(independent(game));
        for (const auto &name : QStringList{"", " ", "../outside", "C:foo", "a/b", "a\\b", ".foo", "...",
                                           "One", "ONE", " One", "b ", "com1.txt", "foo?", "line\nbreak", QString(256, 'a')})
            QVERIFY2(!previewRename(game, name), qPrintable(name));
        QVERIFY(root.mkpath("versions/MiXeD"));
        QVERIFY(!previewRename(game, "mixed"));
        QVERIFY(put(root.filePath("instances/occupied"), "file"));
        QVERIFY(!previewRename(game, "occupied"));
        QVERIFY(put(root.filePath("zml/instanceNodes.json"), R"([{"parent":"组","child":"One"}])"));
        QVERIFY(!previewRename(game, "组"));
        QVERIFY(put(root.filePath("zml/instanceNodes.json"), R"([{"parent":"One","child":"组"}])"));
        QVERIFY(!previewTrash(game));
        QVERIFY(put(root.filePath("zml/instanceNodes.json"), R"([{"parent":"x","child":"x"}])"));
        QVERIFY(!previewTrash(game));
        QVERIFY(put(root.filePath("zml/instanceNodes.json"), "[]"));
        QVERIFY(historyDir(root, "instances/Leftover").mkpath("."));
        QVERIFY(!previewRename(game, "Leftover"));
        QVERIFY(put(root.filePath("zml/instanceSelection.json"), "broken"));
        QVERIFY(!previewTrash(game));
        QVERIFY(QFile::remove(root.filePath("zml/instanceSelection.json")));
        QVERIFY(root.mkpath("zml/instanceSelection.json"));
        QVERIFY(!previewTrash(game));
        QVERIFY(game.exists());
        QVERIFY(!game.exists("zml/instance-id.json"));
        QVERIFY(root.rmdir("zml/instanceSelection.json"));
        const auto ready = previewRename(game, "Two");
        CHECK_RESULT(ready);
        QVERIFY(root.mkpath("versions/Two"));
        QVERIFY(!proceed(ready));
        QVERIFY(root.rmdir("versions/Two"));
        QVERIFY(QDir().rename(game.path(), root.filePath("instances/Replaced")));
        QVERIFY(independent(game));
        QVERIFY(!proceed(ready));
        QVERIFY(!root.exists("instances/Two"));
    }

    void rollbackAfterMove() {
        QTemporaryDir temp;
        const QDir root(temp.path());
        const QDir game(root.filePath("versions/A")), child(root.filePath("versions/Child"));
        QVERIFY(versionFile(game));
        QVERIFY(versionFile(child, {{"inheritsFrom", "A"}}));
        QVERIFY(put(game.filePath("A.jar"), "jar"));
        QVERIFY(put(game.filePath("config/test"), "old"));
        const auto tree = root.filePath("zml/instanceNodes.json");
        const auto selected = root.filePath("zml/instanceSelection.json");
        QVERIFY(put(tree, R"([{"parent":"收藏","child":"A"}])"));
        QVERIFY(put(selected, R"({"selectedInstance":"A"})"));
        const auto version = lifecycle::createConfigurationVersion(game, "before rename");
        CHECK_RESULT(version);
        const auto manifest = QDir(*version).filePath("zml-instance.json");
        const auto before = get(manifest), original = get(tree);
        const auto a = get(game.filePath("A.json")), b = get(child.filePath("Child.json"));
        const auto plan = previewRename(game, "B");
        CHECK_RESULT(plan);
        bool injected = false;
        detail::beforeTreeCommit = [&] {
            injected = root.exists("versions/B/B.jar") && root.exists("versions/B/B.json") &&
                       put(selected, R"({"selectedInstance":"Child"})");
        };
        const auto failed = proceed(plan);
        QVERIFY(injected);
        QVERIFY(!failed);
        QVERIFY2(!failed.error().contains("未能完全还原或清理文件"), qPrintable(failed.error()));
        QCOMPARE(get(manifest), before);
        QCOMPARE(get(tree), original);
        QCOMPARE(json(selected)["selectedInstance"].toString(), "Child");
        QCOMPARE(get(game.filePath("A.json")), a);
        QCOMPARE(get(child.filePath("Child.json")), b);
        QCOMPARE(get(game.filePath("A.jar")), "jar");
        QVERIFY(!game.exists("zml/instance-id.json"));
        QVERIFY(!root.exists("versions/B"));
        QVERIFY(!historyDir(root, "versions/B").exists());
        CHECK_RESULT(lifecycle::previewRestore(game, *version));
        detail::beforeTreeCommit = {};
        CHECK_RESULT(proceed(previewRename(game, "B")));
    }

    void rollbackTrashAndRestore() {
        QTemporaryDir temp;
        const QDir root(temp.path()), game(root.filePath("instances/A"));
        QVERIFY(independent(game));
        const auto full = lifecycle::createSnapshot(game, "keep");
        CHECK_RESULT(full);
        const auto tree = root.filePath("zml/instanceNodes.json");
        const auto selection = root.filePath("zml/instanceSelection.json");
        QVERIFY(put(tree, R"([{"parent":"组","child":"A"}])"));
        QVERIFY(put(selection, R"({"selectedInstance":"A"})"));
        const auto saved = get(tree);
        auto token = std::make_shared<std::atomic_bool>(false);
        detail::beforeTreeCommit = [&] { token->store(true); };
        const auto remove = previewTrash(game);
        CHECK_RESULT(remove);
        QVERIFY(!zml::instances::apply(*remove, Confirmation::Proceed, {}, token));
        QVERIFY(game.exists());
        QVERIFY(QDir(*full).exists());
        QCOMPARE(get(tree), saved);
        QVERIFY(!game.exists("zml/instance-id.json"));
        detail::beforeTreeCommit = {};
        const auto entry = proceed(remove);
        CHECK_RESULT(entry);
        const auto path = root.filePath("zml/instance-trash/" + entry->trashId);
        const auto metadata = get(QDir(path).filePath("entry.json"));
        const auto deletedTree = get(tree);
        detail::beforeTreeCommit = [&] { QVERIFY(put(selection, R"({"selectedInstance":"","new":true})")); };
        QVERIFY(!proceed(previewRestore(root, entry->trashId, "B")));
        QVERIFY(!root.exists("instances/B"));
        QVERIFY(!historyDir(root, "instances/B").exists());
        QCOMPARE(get(tree), deletedTree);
        QCOMPARE(get(QDir(path).filePath("entry.json")), metadata);
        const auto entries = trashEntries(root);
        CHECK_RESULT(entries);
        QCOMPARE(entries->size(), 1);
        QVERIFY(entries->first().error.isEmpty());
        detail::beforeTreeCommit = {};
        CHECK_RESULT(proceed(previewRestore(root, entry->trashId)));
        QVERIFY(QDir(*full).exists());
        CHECK_RESULT(lifecycle::previewRestore(game, *full));
    }

    void blockedRollbackRetainsFiles() {
        QTemporaryDir temp;
        const QDir root(temp.path()), game(root.filePath("instances/A"));
        QVERIFY(independent(game));
        QVERIFY(put(game.filePath("saves/W/level.dat"), "original"));
        const auto cfg = root.filePath("zml/instanceNodes.json");
        QVERIFY(put(cfg, "[]"));
        const auto plan = previewRename(game, "B");
        CHECK_RESULT(plan);
        detail::beforeTreeCommit = [&] {
            QVERIFY(put(cfg, "[ ]"));
            QVERIFY(put(game.filePath("saves/W/level.dat"), "outside"));
        };
        const auto failed = proceed(plan);
        QVERIFY(!failed);
        QVERIFY2(failed.error().contains(".instance-operation-"), qPrintable(failed.error()));
        QCOMPARE(get(game.filePath("saves/W/level.dat")), "outside");
        QCOMPARE(get(root.filePath("instances/B/saves/W/level.dat")), "original");
        const auto journal = QDir(root.filePath("zml")).entryList({".instance-operation-*"}, detail::allEntries);
        QCOMPARE(journal.size(), 1);
        QVERIFY(root.exists("zml/" + journal.first() + "/journal.jsonl"));
        QVERIFY(!previewTrash(QDir(root.filePath("instances/B"))));
    }

    void replacedIdentityIsPreserved() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QDir root(temp.path()), game(root.filePath("instances/A"));
        QVERIFY(independent(game));
        QVERIFY(put(game.filePath("config/file"), "keep"));
        bool modified = false;
        detail::beforeTreeCommit = [&] {
            modified = put(root.filePath("instances/B/zml/instance-id.json"), "external edits");
        };
        const auto result = proceed(previewRename(game, "B"));
        QVERIFY(modified);
        QVERIFY(!result);
        QVERIFY(result.error().contains(".instance-operation-"));
        QCOMPARE(get(game.filePath("config/file")), "keep");
        QCOMPARE(get(game.filePath("zml/instance-id.json")), "external edits");
        QVERIFY(!root.exists("instances/B"));
        QCOMPARE(QDir(root.filePath("zml")).entryList({".instance-operation-*"}, detail::allEntries).size(), 1);
    }

    void corruptHistoryAndIdentity() {
        QTemporaryDir temp;
        const QDir root(temp.path()), game(root.filePath("instances/A"));
        QVERIFY(independent(game));
        const auto snapshot = lifecycle::createSnapshot(game, "original");
        CHECK_RESULT(snapshot);
        const auto file = QDir(*snapshot).filePath("zml-instance.json");
        const auto data = get(file);
        const auto rename = previewRename(game, "B");
        CHECK_RESULT(rename);
        QVERIFY(put(file, data + ' '));
        QVERIFY(!previewRename(game, "B"));
        QVERIFY(!proceed(rename));
        QVERIFY(game.exists());
        QVERIFY(put(file, data));
        const auto trash = proceed(previewTrash(game));
        CHECK_RESULT(trash);
        const auto identity = root.filePath("zml/instance-trash/" + trash->trashId + "/game/zml/instance-id.json");
        const auto original = get(identity);
        QVERIFY(put(identity, "{}"));
        QVERIFY(!previewRestore(root, trash->trashId));
        QVERIFY(!previewPurge(root, trash->trashId));
        const auto entries = trashEntries(root);
        CHECK_RESULT(entries);
        QCOMPARE(entries->size(), 1);
        QVERIFY(!entries->first().error.isEmpty());
        QVERIFY(put(identity, original));
        const auto restored = proceed(previewRestore(root, trash->trashId));
        CHECK_RESULT(restored);
        QVERIFY(independent(QDir(root.filePath("instances/Other"))));
        QVERIFY(put(root.filePath("instances/Other/zml/instance-id.json"), original));
        QVERIFY(!previewTrash(game));
        QVERIFY(!previewRename(game, "B"));
    }

    void interruptedPurge() {
        QTemporaryDir temp;
        const QDir root(temp.path()), game(root.filePath("instances/A"));
        QVERIFY(independent(game));
        QVERIFY(put(game.filePath("a.txt"), "first"));
        QVERIFY(put(game.filePath("b.txt"), "second"));
        const auto deleted = proceed(previewTrash(game));
        CHECK_RESULT(deleted);
        const auto id = deleted->trashId;
        const QDir moved(root.filePath("zml/instance-trash/" + id + "/game"));
        detail::beforePurge = [&] { QVERIFY(put(moved.filePath("b.txt"), "changed")); };
        const auto attempt = removeEntry(root, id, "A");
        QVERIFY(!attempt);
        QVERIFY(!moved.exists("a.txt"));
        QCOMPARE(get(moved.filePath("b.txt")), "changed");
        const auto list = trashEntries(root);
        CHECK_RESULT(list);
        QCOMPARE(list->size(), 1);
        QVERIFY(list->first().purging);
        QVERIFY(!previewRestore(root, id));
        detail::beforePurge = {};
        CHECK_RESULT(removeEntry(root, id, "A"));
        QVERIFY(!moved.exists());
    }

    void busyAndStale() {
        QTemporaryDir temp;
        const QDir root(temp.path()), game(root.filePath("instances/Example"));
        QVERIFY(independent(game));
        const auto plan = previewRename(game, "New");
        CHECK_RESULT(plan);
        const auto cancelled = std::make_shared<std::atomic_bool>(true);
        QVERIFY(!previewRename(game, "New", cancelled));
        QVERIFY(!zml::instances::apply(*plan, Confirmation::Proceed, {}, cancelled));
        QVERIFY(!zml::instances::apply(*plan, Confirmation::Cancel));
        QVERIFY(!game.exists("zml/instance-id.json"));
        for (const auto &dir : {game, QDir(root.filePath("instances/New"))}) {
            const auto task = InstanceModLock::acquire(dir);
            CHECK_RESULT(task);
            QVERIFY(!proceed(plan));
        }
        QVERIFY(put(game.filePath("zml/cloud-sync.lock"), "busy"));
        QVERIFY(!proceed(plan));
        QVERIFY(QFile::remove(game.filePath("zml/cloud-sync.lock")));
        QVERIFY(put(game.filePath("zml/config.json"), R"({"minecraftVersion":"1.20"})"));
        QVERIFY(!proceed(plan));
        QVERIFY(game.exists());
        CHECK_RESULT(proceed(previewRename(game, "New")));
    }

    void crossProcessLocks() {
        QTemporaryDir temp;
        const QDir root(temp.path()), game(root.filePath("instances/Test"));
        QVERIFY(root.mkpath("zml"));
        QVERIFY(independent(game));
        QVERIFY(put(game.filePath("saves/World/session.lock"), "marker"));
        const auto plan = previewRename(game, "New");
        CHECK_RESULT(plan);
        const auto lifeLock = [&](const QString &name) {
            return root.filePath("zml/.lifecycle-" + QString::fromLatin1(detail::hash(("instances/" + name).toUtf8())) + ".lock");
        };
        const auto world = game.filePath("saves/World/session.lock");
        for (const auto &path : {root.filePath("zml/install.lock"), root.filePath("zml/.instance-create.lock"),
                                lifeLock("Test"), lifeLock("New"), game.filePath("zml/cloud-sync.lock"), world}) {
            QProcess other;
            other.start(QString::fromUtf8(ZML_INSTANCE_LOCK_HELPER), {path == world ? "world" : "launcher", path});
            QVERIFY(other.waitForStarted(5000));
            QVERIFY(other.waitForReadyRead(5000));
            QCOMPARE(other.readLine().trimmed(), "ready");
            const auto attempt = proceed(plan);
            other.closeWriteChannel();
            QVERIFY(other.waitForFinished(5000));
            QCOMPARE(other.exitCode(), 0);
            QVERIFY2(!attempt, qPrintable(path));
            QVERIFY(game.exists());
            QVERIFY(!game.exists("zml/instance-id.json"));
        }
        // 陈旧的世界标记不应被当作运行中的世界。
        CHECK_RESULT(proceed(plan));
        QCOMPARE(get(root.filePath("instances/New/saves/World/session.lock")), "marker");
    }

    void competingProcesses() {
        QTemporaryDir temp(QDir::temp().filePath("zml-move-race-XXXXXX"));
        QVERIFY(temp.isValid());
        const QDir root(temp.path()), game(root.filePath("instances/Old"));
        QVERIFY(independent(game));
        QVERIFY(put(game.filePath("saves/World/level.dat"), "important"));
        const auto selection = root.filePath("zml/instanceSelection.json");
        const auto tree = root.filePath("zml/instanceNodes.json");
        QVERIFY(put(selection, R"({"selectedInstance":"Old"})"));
        QVERIFY(put(tree, R"([{"parent":"组","child":"Old"}])"));
        CHECK_RESULT(lifecycle::createSnapshot(game, "keep"));
        QProcess left, right;
        for (auto *child : {&left, &right}) {
            child->start(QString::fromUtf8(ZML_INSTANCE_LOCK_HELPER),
                         {"race", root.path(), child == &left ? "Left" : "Right"});
            QVERIFY(child->waitForStarted(5000));
            QVERIFY(child->waitForReadyRead(5000));
            QCOMPARE(child->readLine().trimmed(), "ready");
        }
        for (auto *child : {&left, &right}) {
            QCOMPARE(child->write("go\n"), 3);
            child->closeWriteChannel();
            QVERIFY(child->waitForBytesWritten(5000));
        }
        QString winner;
        int blocked = 0;
        for (auto *child : {&left, &right}) {
            QVERIFY(child->waitForFinished(10000));
            QCOMPARE(child->exitCode(), 0);
            const auto status = child->readLine().trimmed();
            if (status == "won") winner = child == &left ? "Left" : "Right";
            else if (status == "blocked") ++blocked;
        }
        QCOMPARE(blocked, 1);
        QVERIFY(!winner.isEmpty());
        QVERIFY(!game.exists());
        QCOMPARE(QDir(root.filePath("instances")).entryList(detail::allEntries), QStringList{winner});
        QCOMPARE(json(selection)["selectedInstance"].toString(), winner);
        QCOMPARE(QJsonDocument::fromJson(get(tree)).array().first().toObject()["child"].toString(), winner);
        const QDir moved(root.filePath("instances/" + winner));
        QCOMPARE(get(moved.filePath("saves/World/level.dat")), "important");
        const auto history = lifecycle::snapshots(moved);
        CHECK_RESULT(history);
        QCOMPARE(history->size(), 1);
        CHECK_RESULT(lifecycle::previewRestore(moved, history->first().path));
        CHECK_RESULT(previewTrash(moved));
    }

    void linksAndUnsafePaths() {
#ifdef Q_OS_WIN
        QSKIP("Linux 文件系统链接回归，Windows 需另测重解析点。");
#else
        QTemporaryDir temp;
        const QDir root(temp.filePath("game")), game(root.filePath("instances/A"));
        const QDir outside(temp.filePath("outside"));
        QVERIFY(independent(game));
        QVERIFY(put(outside.filePath("valuable"), "outside"));
        QVERIFY(QFile::link(outside.path(), root.filePath("zml")));
        QVERIFY(!previewTrash(game));
        QVERIFY(QFile::remove(root.filePath("zml")));
        QVERIFY(QFile::link(game.path(), root.filePath("instances/Alias")));
        QVERIFY(!previewTrash(QDir(root.filePath("instances/Alias"))));
        QVERIFY(QFile::remove(root.filePath("instances/Alias")));
        QVERIFY(QFile::link(outside.filePath("absent"), root.filePath("instances/B")));
        QVERIFY(!previewRename(game, "B"));
        QVERIFY(game.mkpath("saves"));
        QVERIFY(QFile::link(outside.path(), game.filePath("saves/bad")));
        QVERIFY(!previewTrash(game));
        QVERIFY(QFile::remove(game.filePath("saves/bad")));
        QVERIFY(QFile::link(outside.path(), game.filePath("other")));
        QVERIFY(!previewDelete(game));
        QVERIFY(QFile::remove(game.filePath("other")));
        const auto trash = proceed(previewTrash(game));
        CHECK_RESULT(trash);
        const QDir entry(root.filePath("zml/instance-trash/" + trash->trashId));
        QVERIFY(QFile::link(outside.path(), entry.filePath("game/bad")));
        QVERIFY(!previewPurge(root, trash->trashId));
        QVERIFY(QFile::remove(entry.filePath("game/bad")));
        QVERIFY(put(entry.filePath("unknown"), "ignore"));
        QVERIFY(!previewPurge(root, trash->trashId));
        QVERIFY(!previewRestore(root, trash->trashId));
        QVERIFY(QFile::remove(entry.filePath("unknown")));
        const auto purge = previewPurge(root, trash->trashId);
        CHECK_RESULT(purge);
        QVERIFY(QDir().rename(entry.filePath("game"), temp.filePath("stashed")));
        QVERIFY(QFile::link(outside.path(), entry.filePath("game")));
        QVERIFY(!zml::instances::apply(*purge, Confirmation::DeletePermanently, "A"));
        QCOMPARE(get(outside.filePath("valuable")), "outside");
        QVERIFY(!outside.exists("instance-id.json"));
#endif
    }

    void directoryMoveFailure() {
#ifdef Q_OS_WIN
        QSKIP("在 Linux 上通过只读父目录模拟移动失败。");
#else
        QTemporaryDir temp;
        const QDir root(temp.path()), game(root.filePath("instances/Locked"));
        QVERIFY(independent(game));
        const auto old = lifecycle::createConfigurationVersion(game, "before");
        CHECK_RESULT(old);
        const auto preview = previewRename(game, "New");
        CHECK_RESULT(preview);
        const auto parent = root.filePath("instances");
        const auto mode = QFileInfo(parent).permissions();
        QVERIFY(QFile::setPermissions(parent, QFile::ReadOwner | QFile::ExeOwner));
        const auto result = proceed(preview);
        QVERIFY(QFile::setPermissions(parent, mode));
        QVERIFY(!result);
        QVERIFY2(!result.error().contains("未能完全还原或清理文件"), qPrintable(result.error()));
        QVERIFY(!game.exists("zml/instance-id.json"));
        QVERIFY(!root.exists("instances/New"));
        CHECK_RESULT(lifecycle::previewRestore(game, *old));
        CHECK_RESULT(proceed(previewRename(game, "New")));
#endif
    }

    void instanceIcons() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        AppContext context(QDir(temp.filePath("profile")));
        QDir root(temp.filePath("game"));
        QVERIFY(independent(QDir(root.filePath("instances/A"))));
        auto directory = DotMinecraft::create(root, context);
        QCOMPARE(directory.instances.size(), 1);
        InstanceTreeWidget widget(directory);
        auto *tree = widget.findChild<QTreeWidget *>("instanceTree");
        QVERIFY(tree);
        auto &instance = directory.instances.first();
        const auto rendered = [&] {
            widget.refresh();
            return tree->topLevelItem(0)->icon(0).pixmap(16, 16).toImage();
        };
        const auto vanilla = rendered();
        QVERIFY(!vanilla.isNull());
        QList<QImage> images{vanilla};
        for (auto field : {&VersionSpec::forgeVersion, &VersionSpec::neoforgeVersion,
                           &VersionSpec::fabricVersion, &VersionSpec::quiltVersion,
                           &VersionSpec::optifineVersion, &VersionSpec::liteloaderVersion,
                           &VersionSpec::riftVersion, &VersionSpec::cleanroomLoaderVersion}) {
            instance.requiredVersion.*field = "1";
            const auto icon = rendered();
            QVERIFY(!icon.isNull());
            QVERIFY(!images.contains(icon));
            images.append(icon);
            (instance.requiredVersion.*field).clear();
        }
        instance.requiredVersion = {};
        QVERIFY(!images.contains(rendered()));
        auto version = std::make_shared<Version>(context);
        version->spec.forgeVersion = "1";
        instance.usingVersion = version;
        QCOMPARE(rendered(), images.at(1));
    }

    void removeEmptyFolder() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        AppContext context(QDir(temp.filePath("profile")));
        QDir root(temp.filePath("game"));
        const QDir game(root.filePath("instances/A"));
        QVERIFY(independent(game));
        auto directory = DotMinecraft::create(root, context);
        QVERIFY(directory.selectInstance("A"));
        QVERIFY(directory.setInstanceNodes({{"组", "空目录"}, {"游戏", "A"}}));
        InstanceTreeWidget widget(directory);
        widget.resize(500, 380);
        widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&widget));
        auto *tree = widget.findChild<QTreeWidget *>("instanceTree");
        QVERIFY(tree);
        tree->expandAll();
        const auto find = [tree](const QString &name) {
            return tree->findItems(name, Qt::MatchExactly | Qt::MatchRecursive).value(0);
        };
        QSignalSpy changed(&widget, &InstanceTreeWidget::treeChanged);
        QSignalSpy failed(&widget, &InstanceTreeWidget::operationFailed);
        const auto saved = get(directory.instanceNodesConfigPath());
        for (const auto &name : QStringList{"", "组", "游戏", "A"}) {
            tree->setCurrentItem(name.isEmpty() ? nullptr : find(name));
            QVERIFY(!widget.removeEmptyFolderAction()->isEnabled());
            QVERIFY(!widget.removeEmptyFolder(name));
        }
        QVERIFY(!widget.removeEmptyFolder("不存在"));
        QCOMPARE(get(directory.instanceNodesConfigPath()), saved);

        auto *empty = find("空目录");
        QVERIFY(empty);
        tree->setCurrentItem(empty);
        QVERIFY(widget.removeEmptyFolderAction()->isEnabled());
        QVERIFY(root.rename("zml", "zml.saved"));
        QVERIFY(put(root.filePath("zml"), "blocked"));
        failed.clear();
        widget.removeEmptyFolderAction()->trigger();
        QCOMPARE(failed.count(), 1);
        QCOMPARE(changed.count(), 0);
        QCOMPARE(tree->currentItem(), empty);
        QCOMPARE(directory.instanceChildren("组"), QStringList{"空目录"});
        QVERIFY(root.remove("zml"));
        QVERIFY(root.rename("zml.saved", "zml"));

        QVERIFY(chooseAction(tree, empty, "removeEmptyFolderAction"));
        QCOMPARE(changed.count(), 1);
        QVERIFY(!find("空目录"));
        QCOMPARE(tree->currentItem(), find("组"));
        QVERIFY(widget.removeEmptyFolderAction()->isEnabled());
        auto reopened = DotMinecraft::open(root, context);
        QVERIFY(reopened);
        QVERIFY(reopened->instanceChildren().contains("组"));
        QVERIFY(reopened->instanceChildren("组").isEmpty());
        widget.removeEmptyFolderAction()->trigger();
        QCOMPARE(changed.count(), 2);
        QCOMPARE(tree->currentItem(), nullptr);
        QVERIFY(!widget.removeEmptyFolderAction()->isEnabled());
        QCOMPARE(directory.instanceFolderNames(), QStringList{"游戏"});
        QCOMPARE(directory.instanceChildren("游戏"), QStringList{"A"});
        QCOMPARE(directory.selectedInstance, "A");
        QVERIFY(game.exists());
    }

    void treeMenu() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        AppContext context(QDir(temp.filePath("profile")));
        const QDir root(temp.filePath("game")), game(root.filePath("instances/A"));
        QVERIFY(independent(game));
        auto directory = DotMinecraft::create(root, context);
        QVERIFY(directory.selectInstance("A"));
        QVERIFY(directory.setInstanceNodes({{"组", "A"}}));
        InstanceTreeWidget widget(directory);
        widget.resize(500, 380);
        widget.enableInstanceOperations();
        widget.enableInstanceOperations();
        widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&widget));
        auto *tree = widget.findChild<QTreeWidget *>("instanceTree");
        QVERIFY(tree);
        tree->expandAll();
        auto *group = tree->topLevelItem(0);
        auto *row = group->child(0);
        QCOMPARE(row->text(0), "A");
        QSignalSpy changed(&widget, &InstanceTreeWidget::instancesChanged);
        QSignalSpy moving(&widget, &InstanceTreeWidget::instanceAboutToMove);
        QSignalSpy failed(&widget, &InstanceTreeWidget::operationFailed);
        QSignalSpy aborted(&widget, &InstanceTreeWidget::instanceMoveAborted);
        auto *rename = widget.findChild<QAction *>("renameInstanceAction");
        auto *remove = widget.findChild<QAction *>("deleteInstanceAction");
        QVERIFY(rename && remove);
        QVERIFY(!widget.findChild<QAction *>("trashInstanceAction"));
        tree->setCurrentItem(group);
        QVERIFY(!rename->isEnabled() && !remove->isEnabled());
        QVERIFY(widget.renameFolderAction()->isEnabled());
        tree->setCurrentItem(nullptr);
        QVERIFY(!rename->isEnabled() && !remove->isEnabled());
        tree->setCurrentItem(row);
        QVERIFY(rename->isEnabled() && remove->isEnabled());
        QVERIFY(!widget.renameFolderAction()->isEnabled());

        QVERIFY(chooseAction(tree, row, "renameInstanceAction"));
        QPointer<QDialog> edit = dialog(widget);
        QVERIFY(edit);
        auto *name = edit->findChild<QLineEdit *>("instanceOperationName");
        QCOMPARE(name->text(), "A");
        name->setText("组");
        button(edit, "previewInstanceOperation")->click();
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(!edit->findChild<QLabel *>("instanceOperationStatus")->text().isEmpty());
        name->setText("B");
        button(edit, "previewInstanceOperation")->click();
        QTRY_VERIFY(button(edit, "confirmInstanceOperation")->isVisible());
        capture(edit, "rename");
        button(edit, "instanceOperationBack")->click();
        QVERIFY(name->isVisible());
        button(edit, "cancelInstanceOperation")->click();
        QTRY_VERIFY(!edit);
        QCOMPARE(changed.count(), 0);
        QCOMPARE(moving.count(), 0);
        QVERIFY(game.exists());

        QVERIFY(chooseAction(tree, row, "renameInstanceAction"));
        edit = dialog(widget);
        QVERIFY(edit);
        edit->findChild<QLineEdit *>("instanceOperationName")->setText("B");
        button(edit, "previewInstanceOperation")->click();
        QTRY_VERIFY(button(edit, "confirmInstanceOperation")->isVisible());
        {
            const auto locked = InstanceModLock::acquire(game);
            CHECK_RESULT(locked);
            button(edit, "confirmInstanceOperation")->click();
            QTRY_COMPARE(failed.size(), 2);
            QCOMPARE(aborted.count(), 1);
            QCOMPARE(changed.count(), 0);
            QCOMPARE(directory.selectedInstance, "A");
            QVERIFY(game.exists());
        }
        button(edit, "previewInstanceOperation")->click();
        QTRY_VERIFY(button(edit, "confirmInstanceOperation")->isVisible());
        button(edit, "confirmInstanceOperation")->click();
        QTRY_COMPARE(changed.size(), 1);
        QTRY_VERIFY(!edit);
        QCOMPARE(moving.count(), 2);
        QCOMPARE(directory.selectedInstance, "B");
        QCOMPARE(directory.instanceChildren("组"), QStringList{"B"});
        QCOMPARE(tree->currentItem()->text(0), "B");
        QVERIFY(widget.findChild<QLabel *>("selectedInstanceLabel")->text().contains("B"));
        QVERIFY(chooseAction(tree, tree->currentItem(), "deleteInstanceAction"));
        edit = dialog(widget);
        QVERIFY(edit);
        QTRY_VERIFY(button(edit, "confirmInstanceOperation")->isVisible());
        QVERIFY(button(edit, "confirmInstanceOperation")->isEnabled());
        QVERIFY(!edit->findChild<QLineEdit *>("instancePurgeName")->isVisible());
        QVERIFY(button(edit, "confirmInstanceOperation")->property("danger").toBool());
        QVERIFY(!button(edit, "previewInstanceOperation")->isVisible());
        const auto message = edit->findChild<QLabel *>("instanceOperationSummary")->text();
        QVERIFY(message.contains("「B」") && message.contains("无法恢复"));
        capture(edit, "delete-instance");
        button(edit, "cancelInstanceOperation")->click();
        QTRY_VERIFY(!edit);
        QVERIFY(root.exists("instances/B"));
        QVERIFY(chooseAction(tree, tree->currentItem(), "deleteInstanceAction"));
        edit = dialog(widget);
        QVERIFY(edit);
        QTRY_VERIFY(button(edit, "confirmInstanceOperation")->isVisible());
        button(edit, "confirmInstanceOperation")->click();
        QTRY_COMPARE(changed.count(), 2);
        QTRY_VERIFY(!edit);
        QVERIFY(directory.instances.isEmpty());
        QVERIFY(directory.selectedInstance.isEmpty());
        QVERIFY(!root.exists("instances/B") && !root.exists("zml/instance-trash"));
        QVERIFY(!chooseAction(tree, nullptr, "legacyInstancesAction"));
    }

    void legacyRestoreMenu() {
        QTemporaryDir temp;
        AppContext context(QDir(temp.filePath("profile")));
        const QDir root(temp.filePath("game")), game(root.filePath("instances/B"));
        QVERIFY(independent(game));
        QVERIFY(put(root.filePath("zml/instanceSelection.json"), R"({"selectedInstance":"B"})"));
        CHECK_RESULT(proceed(previewTrash(game)));
        auto directory = DotMinecraft::create(root, context);
        InstanceTreeWidget widget(directory);
        widget.enableInstanceOperations();
        widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&widget));
        auto *tree = widget.findChild<QTreeWidget *>("instanceTree");
        QSignalSpy changed(&widget, &InstanceTreeWidget::instancesChanged);
        QVERIFY(chooseAction(tree, nullptr, "legacyInstancesAction"));
        QPointer<QDialog> edit = dialog(widget);
        QVERIFY(edit);
        auto *list = edit->findChild<QTreeWidget *>("instanceTrashEntries");
        QTRY_COMPARE(list->topLevelItemCount(), 1);
        QCOMPARE(list->currentItem()->text(0), "B");
        QCOMPARE(list->currentItem()->text(4), list->currentItem()->toolTip(0).left(8));
        capture(edit, "recycle-bin");
        edit->findChild<QLineEdit *>("instanceOperationName")->setText("Restored");
        button(edit, "previewInstanceOperation")->click();
        QTRY_VERIFY(button(edit, "confirmInstanceOperation")->isVisible());
        button(edit, "confirmInstanceOperation")->click();
        QTRY_COMPARE(changed.count(), 1);
        QTRY_VERIFY(!edit);
        QCOMPARE(directory.selectedInstance, "Restored");
        QCOMPARE(tree->currentItem()->text(0), "Restored");
        QVERIFY(root.exists("instances/Restored"));
    }

    void purgeMenu() {
        QTemporaryDir temp;
        AppContext context(QDir(temp.filePath("profile")));
        const QDir root(temp.filePath("game")), game(root.filePath("versions/Test"));
        QVERIFY(versionFile(game));
        CHECK_RESULT(proceed(previewTrash(game)));
        auto directory = DotMinecraft::create(root, context);
        InstanceTreeWidget widget(directory);
        widget.resize(500, 380);
        widget.enableInstanceOperations();
        widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&widget));
        auto *tree = widget.findChild<QTreeWidget *>("instanceTree");
        QVERIFY(chooseAction(tree, nullptr, "legacyInstancesAction"));
        QPointer<QDialog> edit = dialog(widget);
        QVERIFY(edit);
        QTRY_VERIFY(button(edit, "previewInstancePurge")->isEnabled());
        auto *list = edit->findChild<QTreeWidget *>("instanceTrashEntries");
        const auto id = list->currentItem()->toolTip(0);
        button(edit, "previewInstancePurge")->click();
        auto *typed = edit->findChild<QLineEdit *>("instancePurgeName");
        QTRY_VERIFY(typed->isVisible());
        auto *review = edit->findChild<QPlainTextEdit *>("instanceOperationReview");
        QVERIFY(review->toPlainText().contains(id));
        capture(edit, "purge");
        auto *confirm = button(edit, "confirmInstanceOperation");
        QVERIFY(!confirm->isEnabled());
        typed->setText("test");
        QVERIFY(!confirm->isEnabled());
        typed->setText("Test");
        QVERIFY(confirm->isEnabled());
        button(edit, "instanceOperationBack")->click();
        QVERIFY(typed->text().isEmpty());
        button(edit, "previewInstancePurge")->click();
        QTRY_VERIFY(typed->isVisible());
        typed->setText("Test");
        const auto external = root.filePath("zml/instance-trash/" + id + "/game/important.txt");
        QVERIFY(put(external, "late change"));
        QSignalSpy failed(&widget, &InstanceTreeWidget::operationFailed);
        confirm->click();
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(list->isVisible());
        QCOMPARE(list->currentItem()->toolTip(0), id);
        QVERIFY(typed->text().isEmpty());
        QCOMPARE(get(external), "late change");
        QVERIFY(!edit->findChild<QLabel *>("instanceOperationStatus")->text().isEmpty());
        button(edit, "previewInstancePurge")->click();
        QTRY_VERIFY(typed->isVisible());
        typed->setText("Test");
        confirm->click();
        QTRY_VERIFY(!edit);
        const auto empty = trashEntries(root);
        CHECK_RESULT(empty);
        QVERIFY(empty->isEmpty());
        QVERIFY(!chooseAction(tree, nullptr, "legacyInstancesAction"));
    }

#ifdef ZML_TEST_STORAGE_AUDIT
    void storageReferences() {
        namespace storage = zml::storage;
        QTemporaryDir temp;
        const QDir root(temp.path()), game(root.filePath("instances/Owner"));
        const QDir dependency(root.filePath("versions/Base"));
        QVERIFY(versionFile(dependency));
        QVERIFY(put(dependency.filePath("zml/version.json"), R"({"managed":true,"minecraftVersion":"1.21"})"));
        QVERIFY(independent(game));
        QVERIFY(put(game.filePath("config/sample.txt"), "important"));
        CHECK_RESULT(lifecycle::createSnapshot(game, "important"));
        CHECK_RESULT(lifecycle::createConfigurationVersion(game, "config"));
        const auto hash = QString::fromLatin1(detail::hash("important"));
        const auto object = root.filePath("zml/snapshots/objects/" + hash.left(2) + '/' + hash);
        storage::Request request;
        request.roots = {root.absolutePath()};
        auto state = [](const storage::Preview &plan, const QString &path) {
            for (const auto &entry : plan.report().items)
                if (entry.path == path) return entry.state;
            return storage::State::Uncertain;
        };
        const auto renamed = proceed(previewRename(game, "New"));
        CHECK_RESULT(renamed);
        const auto live = storage::preview(request);
        CHECK_RESULT(live);
        QCOMPARE(state(*live, dependency.path()), storage::State::Referenced);
        QCOMPARE(state(*live, object), storage::State::Referenced);
        const auto deleted = proceed(previewTrash(QDir(root.filePath("instances/New"))));
        CHECK_RESULT(deleted);
        const auto kept = storage::preview(request);
        CHECK_RESULT(kept);
        QCOMPARE(state(*kept, dependency.path()), storage::State::Referenced);
        QCOMPARE(state(*kept, object), storage::State::Referenced);
        CHECK_RESULT(removeEntry(root, deleted->trashId, "New"));
        const auto unreferenced = storage::preview(request);
        CHECK_RESULT(unreferenced);
        QCOMPARE(state(*unreferenced, object), storage::State::Eligible);
        QVERIFY(dependency.exists());
        QCOMPARE(get(object), "important");
    }
#endif

    void sameNameVersionIdentity() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QDir root(temp.path()), game(root.filePath("versions/A")), renamed(root.filePath("versions/B"));
        QVERIFY(versionFile(game, {{"jar", "A"}}));
        QVERIFY(put(game.filePath("A.jar"), "first"));
        const auto older = proceed(previewTrash(game));
        CHECK_RESULT(older);
        const QDir retired(root.filePath("zml/instance-trash/" + older->trashId + "/game"));
        QVERIFY(!retired.exists("zml/cloud-sync.lock"));
        QVERIFY(versionFile(game, {{"jar", "A"}}));
        QVERIFY(put(game.filePath("A.jar"), "second"));
        const auto newer = proceed(previewRename(game, "B"));
        CHECK_RESULT(newer);
        QVERIFY(older->instanceId != newer->instanceId);
        QCOMPARE(json(retired.filePath("A.json"))["jar"].toString(), "A");
        QCOMPARE(json(renamed.filePath("B.json"))["jar"].toString(), "B");
        const auto restored = proceed(previewRestore(root, older->trashId));
        CHECK_RESULT(restored);
        QCOMPARE(restored->instanceId, older->instanceId);
        QCOMPARE(get(game.filePath("A.jar")), "first");
        QCOMPARE(get(renamed.filePath("B.jar")), "second");
        CHECK_RESULT(previewTrash(renamed));
    }

    void locksAtCommit() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QDir root(temp.path()), game(root.filePath("instances/A")), target(root.filePath("instances/B"));
        QVERIFY(independent(game));
        QVERIFY(game.mkpath("zml/natives/launch-Test"));
        QVERIFY(!previewTrash(game));
        QVERIFY(game.rmdir("zml/natives/launch-Test"));
        bool targetLocked = false;
        detail::beforeTreeCommit = [&] {
            QLockFile sync(target.filePath("zml/cloud-sync.lock"));
            sync.setStaleLockTime(0);
            targetLocked = !sync.tryLock(0) && !InstanceModLock::acquire(target) && !InstanceModLock::acquire(game);
        };
        CHECK_RESULT(proceed(previewRename(game, "B")));
        QVERIFY(targetLocked);
        QVERIFY(!target.exists("zml/cloud-sync.lock"));
        CHECK_RESULT(InstanceModLock::acquire(target));
    }

    void readOnlySelection() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QDir root(temp.path()), game(root.filePath("instances/A"));
        QVERIFY(independent(game));
        const auto tree = root.filePath("zml/instanceNodes.json");
        const auto selection = root.filePath("zml/instanceSelection.json");
        QVERIFY(put(tree, R"([{"parent":"Group","child":"A"}])"));
        QVERIFY(put(selection, R"({"selectedInstance":"A"})"));
        const auto original = get(tree), selected = get(selection);
        const auto mode = QFile::permissions(selection);
        QVERIFY(QFile::setPermissions(selection, QFile::ReadOwner));
        if (QFileInfo(selection).isWritable()) {
            QVERIFY(QFile::setPermissions(selection, mode));
            QSKIP("Current user can write read-only files");
        }
        const auto changed = proceed(previewRename(game, "B"));
        QVERIFY(QFile::setPermissions(selection, mode));
        QVERIFY(!changed);
        QVERIFY2(!changed.error().contains("未能完全还原或清理文件"), qPrintable(changed.error()));
        QCOMPARE(get(tree), original);
        QCOMPARE(get(selection), selected);
        QVERIFY(!root.exists("instances/B"));
        QVERIFY(game.exists("zml/config.json"));
        QVERIFY(!game.exists("zml/instance-id.json"));
        QVERIFY(!game.exists("zml/cloud-sync.lock"));
        CHECK_RESULT(proceed(previewRename(game, "B")));
    }
};

QTEST_MAIN(InstanceOperationsTest)
#include "InstanceOperationsTest.moc"
