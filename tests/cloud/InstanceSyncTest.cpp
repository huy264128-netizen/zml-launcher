#include "CloudStorage/InstanceSync.hpp"
#include "CloudStorage/StorageManager.hpp"
#include "../../src/CloudStorage/Sync_p.hpp"
#include "File/HardLink.hpp"
#include "Gui/InstanceSyncDialog.hpp"
#include "ModLibrary/ModLibrary.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>
#include <QTreeWidget>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QSignalSpy>
#include <QSslConfiguration>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <archive.h>
#include <archive_entry.h>

using namespace zml::storage;
namespace wire = zml::storage::sync;
namespace {
const QString level = QStringLiteral("saves/测试世界/level.dat");
const QString region = QStringLiteral("saves/测试世界/region/r.0.0.mca");

bool write(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return QDir().mkpath(QFileInfo(path).absolutePath()) && file.open(QIODevice::WriteOnly) &&
           file.write(bytes) == bytes.size() && file.flush();
}

QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QByteArray zip(const char *name, const QByteArray &bytes) {
    QByteArray data(8192, '\0');
    size_t size = 0;
    auto *out = archive_write_new();
    archive_write_set_format_zip(out);
    archive_write_open_memory(out, data.data(), data.size(), &size);
    auto *entry = archive_entry_new();
    archive_entry_set_pathname(entry, name);
    archive_entry_set_size(entry, bytes.size());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_write_header(out, entry);
    archive_write_data(out, bytes.constData(), bytes.size());
    archive_entry_free(entry);
    archive_write_close(out);
    archive_write_free(out);
    data.resize(size);
    return data;
}

QByteArray jar(const QByteArray &id) {
    return zip("fabric.mod.json", "{\"schemaVersion\":1,\"id\":\"" + id + "\",\"version\":\"1\"}");
}

SyncTarget instance(const QDir &root, const QString &name) {
    SyncTarget target;
    target.root = root;
    target.game = QDir(root.filePath("instances/" + name));
    target.game.mkpath(".");
    if (!write(target.game.filePath("zml/config.json"), "{}")) qFatal("fixture configuration not writable");
    target.version.minecraftVersion = "1.21.5";
    target.version.fabricVersion = "0.16.12";
    target.hashes.initialize(target.root, {target.game.absolutePath()});
    target.mods.initialize(target.game);
    target.mods.ready().waitForFinished();
    return target;
}

SyncConsent accept(const SyncPlan &plan, bool trust = false) {
    return {plan.id(), true, trust};
}

#define REQUIRE_OK(result) do { if (!(result)) QFAIL(qPrintable((result).error())); } while (false)
} // namespace

class InstanceSyncTest final : public QObject {
    Q_OBJECT
    std::unique_ptr<QTemporaryDir> tmp;
    std::unique_ptr<StorageManager> manager;
    SyncTarget a, b;
    SyncBinding binding;
    StorageAccount account;
    QDir remote;
    bool networkFixture = false, s3 = false;
    S3SyncAccess access;

    InstanceSync::Result<SyncPlan> preview(const SyncTarget &target, SyncDirection direction = SyncDirection::Both,
                                          const QString &revision = {}) {
        if (s3 && !access) {
            const auto saved = InstanceSync::binding(target.game);
            if (!saved || !*saved) return std::unexpected(QStringLiteral("Missing fixture binding"));
            const auto proof = InstanceSync::verifyS3(*manager, target.game, **saved, S3Verification::CreateTestObject).result();
            if (!proof) return std::unexpected(proof.error());
            access = *proof;
        }
        return InstanceSync::preview(*manager, target, {direction, revision, access}).result();
    }

    auto syncNow(const SyncPlan &plan, bool trust = false) {
        return InstanceSync::apply(*manager, plan, accept(plan, trust)).result();
    }

    void check() {
        QSignalSpy done(manager.get(), &StorageManager::finished);
        QVERIFY(manager->check(account.uuid, true));
        QTRY_VERIFY_WITH_TIMEOUT(!manager->busy(), 10000);
        QCOMPARE(done.size(), 1);
        QVERIFY2(done.first().last().toString().isEmpty(), qPrintable(done.first().last().toString()));
        QVERIFY(manager->capabilities(account.uuid));
    }

    void link(const SyncTarget &target) {
        const auto result = InstanceSync::bind(target.game, account, binding);
        REQUIRE_OK(result);
    }

private slots:
    void init() {
        tmp = std::make_unique<QTemporaryDir>();
        QVERIFY(tmp->isValid());
        a = instance(QDir(tmp->filePath("first")), "A");
        b = instance(QDir(tmp->filePath("second")), "B");
        manager = std::make_unique<StorageManager>(QDir(tmp->path()));
        account = {};
        account.name = "fixture";
        access.reset();
        s3 = qEnvironmentVariable("ZML_SYNC_TEST_S3") == "isolated";
        networkFixture = s3 || qEnvironmentVariable("ZML_SYNC_TEST_WEBDAV") == "isolated";
        if (networkFixture) {
            const QUrl url(qEnvironmentVariable("ZML_SYNC_TEST_URL"));
            QVERIFY(url.scheme() == "https" && url.host() == "127.0.0.1" && url.path() == (s3 ? "/bucket" : "/dav/"));
            QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
            auto ssl = QSslConfiguration::defaultConfiguration();
            const auto ca = QSslCertificate::fromData(read(qEnvironmentVariable("ZML_SYNC_TEST_CA")));
            QCOMPARE(ca.size(), 1);
            ssl.setCaCertificates(ca);
            QSslConfiguration::setDefaultConfiguration(ssl);
            account.endpoint = url.toString();
            if (s3) {
                account.provider = Provider::S3;
                account.region = "us-east-1";
                account.accessKeyId = "TESTONLY";
                account.secretAccessKey = "only-in-temporary-keychain";
            } else {
                account.provider = Provider::WebDav;
                account.username = "fixture";
                account.password = "only-in-temporary-keychain";
            }
        } else {
            account.provider = Provider::Local;
            account.rootDirectory = tmp->filePath("cloud");
            QVERIFY(QDir().mkpath(account.rootDirectory));
        }
        QSignalSpy saved(manager.get(), &StorageManager::finished);
        QVERIFY(manager->save(account));
        QTRY_COMPARE(saved.size(), 1);
        QVERIFY2(saved.first().last().toString().isEmpty(), qPrintable(saved.first().last().toString()));
        account = manager->accounts().first();
        QVERIFY(account.password.isEmpty() && account.accessKeyId.isEmpty() && account.secretAccessKey.isEmpty());
        binding = {account.uuid, QUuid::createUuid(), true, false, true, {}};
        remote = QDir(tmp->filePath("cloud/zml-sync-v1-" + binding.channel.toString(QUuid::Id128)));
        link(a);
        link(b);
        check();
    }

    void cleanup() {
        QThreadPool::globalInstance()->waitForDone();
        manager.reset();
        tmp.reset();
    }

    void roundTrip() {
        const QByteArray large = QByteArray(wire::blockSize, 'x') + "tail";
        QVERIFY(write(a.game.filePath(level), "old"));
        QVERIFY(write(a.game.filePath(region), large));
        QVERIFY(write(a.game.filePath("saves/测试世界/session.lock"), "lock-not-synced"));
        QVERIFY(write(a.game.filePath("saves/测试世界/empty"), {}));
        QVERIFY(write(a.game.filePath("zml/config.json"), "secret-account-id"));
        QVERIFY(write(a.game.filePath("logs/latest.log"), "secret-log"));
        QVERIFY(write(a.game.filePath("mods/skipped.jar"), "mod-disabled"));
        QVERIFY(write(b.game.filePath("zml/config.json"), "keep-local-settings"));
        b.version.minecraftVersion = "1.21.4";
        auto plan = preview(a);
        REQUIRE_OK(plan);
        QCOMPARE(plan->items().size(), 2);
        QCOMPARE(plan->estimate().uploadBytes, large.size() + 3);
        if (!networkFixture) QVERIFY(!remote.exists());
        QVERIFY(!InstanceSync::apply(*manager, *plan, {}).result());
        QVERIFY(!InstanceSync::apply(*manager, *plan, {QUuid::createUuid(), true}).result());
        if (!networkFixture) QVERIFY(!remote.exists());
        auto sent = syncNow(*plan);
        REQUIRE_OK(sent);
        QCOMPARE(sent->uploadBytes, large.size() + 3);
        if (!networkFixture) {
            QCOMPARE(remote.entryList({"r-*.json"}, QDir::Files).size(), 1);
            for (const auto &file : remote.entryList(QDir::Files)) {
                const auto data = read(remote.filePath(file));
                for (const auto &secret : {"secret-account-id", "secret-log", "session.lock", "mod-disabled", "selectedJvm"})
                    QVERIFY(!data.contains(secret));
                QVERIFY(!data.contains(tmp->path().toUtf8()));
            }
        }
        auto receive = preview(b, SyncDirection::Download);
        REQUIRE_OK(receive);
        QCOMPARE(receive->remoteVersion().value("minecraft").toString(), "1.21.5");
        auto got = syncNow(*receive);
        REQUIRE_OK(got);
        QCOMPARE(got->downloadBytes, sent->uploadBytes);
        QCOMPARE(read(b.game.filePath(level)), "old");
        QCOMPARE(read(b.game.filePath(region)), large);
        QVERIFY(QFileInfo::exists(b.game.filePath("saves/测试世界/empty")));
        QVERIFY(!QFileInfo::exists(b.game.filePath("saves/测试世界/session.lock")));
        QCOMPARE(read(b.game.filePath("zml/config.json")), "keep-local-settings");
        QCOMPARE(QJsonDocument::fromJson(read(got->receivedManifest)).object(), receive->remoteVersion());
        auto same = preview(b);
        REQUIRE_OK(same);
        QVERIFY(same->items().isEmpty());
        QCOMPARE(same->estimate().uploadBytes, 0);
        QCOMPARE(same->estimate().downloadBytes, 0);
        QVERIFY(write(a.game.filePath(level), "new"));
        plan = preview(a);
        REQUIRE_OK(plan);
        QCOMPARE(plan->estimate().uploadBytes, 3);
        QCOMPARE(plan->items().size(), 1);
        sent = syncNow(*plan);
        REQUIRE_OK(sent);
        QCOMPARE(sent->uploadBytes, 3);
        QVERIFY(sent->reusedBlocks >= 2);
        receive = preview(b);
        REQUIRE_OK(receive);
        QCOMPARE(receive->revisions().size(), 2);
        QCOMPARE(receive->revisions().last(), same->revision());
        QCOMPARE(receive->estimate().downloadBytes, 3);
        got = syncNow(*receive);
        REQUIRE_OK(got);
        QCOMPARE(got->downloadBytes, 3);
        QCOMPARE(read(b.game.filePath(level)), "new");
        QCOMPARE(read(QDir(got->preservedDirectory).filePath("local/" + level)), "old");
        QVERIFY(!preview(b, SyncDirection::Upload, same->revision()));
        auto history = preview(b, SyncDirection::Download, same->revision());
        REQUIRE_OK(history);
        auto old = syncNow(*history);
        REQUIRE_OK(old);
        QCOMPARE(read(QDir(old->preservedDirectory).filePath("cloud/" + level)), "old");
        QCOMPARE(read(b.game.filePath(level)), "new");
        QVERIFY(!read(tmp->filePath("storageAccounts.json")).contains("only-in-temporary-keychain"));
        const auto unbound = InstanceSync::unbind(a.game);
        REQUIRE_OK(unbound);
        QVERIFY(!preview(a));
        QVERIFY(preview(b));
    }

    void interruption() {
        binding.manifest = false;
        link(a);
        link(b);
        const QByteArray first = "completed", second = "interrupted";
        const auto control = qEnvironmentVariable("ZML_SYNC_TEST_CONTROL");
        const auto last = "b-" + wire::sha256(second);
        QVERIFY(write(a.game.filePath(level), first));
        QVERIFY(write(a.game.filePath(region), second));
        auto push = preview(a);
        REQUIRE_OK(push);
        if (networkFixture) {
            QVERIFY(write(control, ("PUT " + last).toLatin1()));
            QVERIFY(!syncNow(*push));
            QVERIFY(write(control, {}));
            push = preview(a);
            REQUIRE_OK(push);
            QVERIFY(push->revisions().isEmpty());
            QCOMPARE(push->estimate().uploadBytes, second.size());
        }
        const auto sent = syncNow(*push);
        REQUIRE_OK(sent);
        if (networkFixture) QCOMPARE(sent->uploadBytes, second.size());
        auto pull = preview(b);
        REQUIRE_OK(pull);
        if (networkFixture) QVERIFY(write(control, ("GET " + last).toLatin1()));
        else QVERIFY(write(remote.filePath(last), QByteArray(second.size(), '!')));
        QVERIFY(!syncNow(*pull));
        QVERIFY(!QFileInfo::exists(b.game.filePath(level)));
        if (networkFixture) QVERIFY(write(control, {}));
        else QVERIFY(write(remote.filePath(last), second));
        pull = preview(b);
        REQUIRE_OK(pull);
        QCOMPARE(pull->estimate().downloadBytes, second.size());
        const auto got = syncNow(*pull);
        REQUIRE_OK(got);
        QCOMPARE(got->downloadBytes, second.size());
        QCOMPARE(read(b.game.filePath(level)), first);
        QCOMPARE(read(b.game.filePath(region)), second);
    }

    void cancelTransfer() {
        auto cancelled = std::make_shared<SyncProgress>();
        cancelled->cancelled = true;
        if (!networkFixture) {
            QVERIFY(!InstanceSync::preview(*manager, a, {}, cancelled).result());
            QVERIFY(!remote.exists());
            return;
        }
        const auto control = qEnvironmentVariable("ZML_SYNC_TEST_CONTROL");
        const QByteArray second = "last-part";
        QVERIFY(write(a.game.filePath(level), "first-part"));
        QVERIFY(write(a.game.filePath(region), second));
        const auto push = preview(a);
        REQUIRE_OK(push);
        const auto sent = syncNow(*push);
        REQUIRE_OK(sent);
        InstanceSyncDialog window(*manager, b);
        window.show();
        auto *direction = window.findChild<QComboBox *>("syncDirection");
        auto *inspect = window.findChild<QPushButton *>("previewInstanceSync");
        auto *apply = window.findChild<QPushButton *>("applyInstanceSync");
        auto *cancel = window.findChild<QPushButton *>("closeInstanceSync");
        auto *status = window.findChild<QLabel *>("syncStatus");
        QVERIFY(direction && inspect && apply && cancel && status);
        direction->setCurrentIndex(direction->findData(int(SyncDirection::Download)));
        inspect->click();
        QTRY_VERIFY_WITH_TIMEOUT(inspect->isEnabled(), 10000);
        QVERIFY2(apply->isEnabled(), qPrintable(status->text()));
        QVERIFY(write(control, ("pause GET b-" + wire::sha256(second)).toLatin1()));
        QTimer timer;
        connect(&timer, &QTimer::timeout, this, [] {
            auto *question = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (question && question->objectName() == "confirmInstanceSync")
                question->button(QMessageBox::Yes)->click();
        });
        timer.start(5);
        apply->click();
        timer.stop();
        QTRY_COMPARE_WITH_TIMEOUT(read(control), "waiting", 5000);
        QCOMPARE(cancel->text(), "取消");
        QTest::mouseClick(cancel, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(inspect->isEnabled(), 3000);
        QVERIFY2(status->text().contains("已取消"), qPrintable(status->text()));
        QVERIFY(!b.game.exists(level));
        QVERIFY(write(control, {}));
        const auto saved = InstanceSync::binding(b.game);
        QVERIFY(saved && *saved);
        if (s3) {
            const auto proof = InstanceSync::verifyS3(*manager, b.game, **saved, S3Verification::ReadExisting).result();
            REQUIRE_OK(proof);
            access = *proof;
        }
        const auto retry = preview(b, SyncDirection::Download);
        REQUIRE_OK(retry);
        QCOMPARE(retry->estimate().downloadBytes, second.size());
        const auto got = syncNow(*retry);
        REQUIRE_OK(got);
        QCOMPARE(got->downloadBytes, second.size());
        QCOMPARE(read(b.game.filePath(level)), "first-part");
        QCOMPARE(read(b.game.filePath(region)), second);
    }

    void conflict() {
        QVERIFY(write(a.game.filePath(level), "start"));
        auto push = preview(a);
        REQUIRE_OK(push);
        auto result = syncNow(*push);
        REQUIRE_OK(result);
        auto pull = preview(b);
        REQUIRE_OK(pull);
        result = syncNow(*pull);
        REQUIRE_OK(result);
        QVERIFY(write(a.game.filePath(level), "cloud"));
        QVERIFY(write(b.game.filePath(level), "desktop"));
        push = preview(a);
        REQUIRE_OK(push);
        result = syncNow(*push);
        REQUIRE_OK(result);
        pull = preview(b);
        REQUIRE_OK(pull);
        QCOMPARE(pull->items().size(), 1);
        QCOMPARE(pull->items().first().action, SyncAction::PreserveBoth);
        QVERIFY(pull->items().first().conflict);
        result = syncNow(*pull);
        REQUIRE_OK(result);
        QCOMPARE(read(b.game.filePath(level)), "desktop");
        QCOMPARE(read(QDir(result->preservedDirectory).filePath("cloud/" + level)), "cloud");
        pull = preview(b, SyncDirection::Download);
        REQUIRE_OK(pull);
        result = syncNow(*pull);
        REQUIRE_OK(result);
        QCOMPARE(read(b.game.filePath(level)), "cloud");
        QCOMPARE(read(QDir(result->preservedDirectory).filePath("local/" + level)), "desktop");
    }

    void mods() {
        binding.mods = true;
        binding.worlds = binding.manifest = false;
        link(a);
        link(b);
        const auto enabled = QStringLiteral("mods/abc.jar");
        const auto disabled = QStringLiteral("zml/disabled-mods/xyz.jar");
        const auto first = jar("abc"), second = jar("xyz");
        QVERIFY(write(a.game.filePath(enabled), first));
        QVERIFY(write(a.game.filePath(disabled), second));
        QVERIFY(write(b.game.filePath("mods/notes.txt"), "keep"));
        auto push = preview(a);
        REQUIRE_OK(push);
        auto sent = syncNow(*push);
        REQUIRE_OK(sent);
        auto pull = preview(b);
        REQUIRE_OK(pull);
        QVERIFY(pull->needsModTrust());
        QVERIFY(!syncNow(*pull));
        QVERIFY(!QFileInfo::exists(b.game.filePath(enabled)));
        auto got = syncNow(*pull, true);
        REQUIRE_OK(got);
        QCOMPARE(read(b.game.filePath(enabled)), first);
        QCOMPARE(read(b.game.filePath(disabled)), second);
        QCOMPARE(read(b.game.filePath("mods/notes.txt")), "keep");
        QCOMPARE(b.mods.modIds(), QSet<QString>{"abc"});
        QCOMPARE(b.mods.modIds(ModScope::Disabled), QSet<QString>{"xyz"});
        auto c = instance(b.root, "C");
        link(c);
        pull = preview(c);
        REQUIRE_OK(pull);
        QCOMPARE(pull->estimate().downloadBytes, 0);
        got = syncNow(*pull, true);
        REQUIRE_OK(got);
        QCOMPARE(got->downloadBytes, 0);
        QVERIFY(isSameFile(QFileInfo(b.game.filePath(enabled)).filesystemFilePath(),
                           QFileInfo(c.game.filePath(enabled)).filesystemFilePath()) == true);
        QVERIFY(write(a.game.filePath(enabled), jar("updated")));
        push = preview(a);
        REQUIRE_OK(push);
        sent = syncNow(*push);
        REQUIRE_OK(sent);
        pull = preview(b);
        REQUIRE_OK(pull);
        got = syncNow(*pull, true);
        REQUIRE_OK(got);
        QCOMPARE(read(c.game.filePath(enabled)), first);
        QCOMPARE(read(QDir(got->preservedDirectory).filePath("local/" + enabled)), first);
        QCOMPARE(b.mods.modIds(), QSet<QString>{"updated"});
        QVERIFY(a.game.rename(disabled, "mods/xyz.jar"));
        push = preview(a);
        REQUIRE_OK(push);
        QCOMPARE(push->estimate().uploadBytes, 0);
        sent = syncNow(*push);
        REQUIRE_OK(sent);
        pull = preview(b);
        REQUIRE_OK(pull);
        QCOMPARE(pull->estimate().downloadBytes, 0);
        got = syncNow(*pull, true);
        REQUIRE_OK(got);
        QVERIFY(!b.game.exists(disabled));
        QCOMPARE(read(b.game.filePath("mods/xyz.jar")), second);
        QVERIFY(b.mods.modIds().contains("xyz"));
        QVERIFY(write(a.game.filePath(enabled), "invalid-jar"));
        push = preview(a);
        REQUIRE_OK(push);
        sent = syncNow(*push);
        REQUIRE_OK(sent);
        pull = preview(b);
        REQUIRE_OK(pull);
        QVERIFY(!syncNow(*pull, true));
        QCOMPARE(b.mods.modIds(), QSet<QString>({"updated", "xyz"}));
        QVERIFY(write(a.game.filePath(enabled), second));
        QVERIFY(!preview(a));
    }

    void dialogWithoutAccount() {
        QVERIFY(manager->remove(account.uuid));
        QTRY_VERIFY(manager->accounts().isEmpty());
        InstanceSyncDialog window(*manager, b);
        window.show();
        auto *accounts = window.findChild<QComboBox *>("syncAccount");
        auto *inspect = window.findChild<QPushButton *>("previewInstanceSync");
        QVERIFY(accounts && inspect);
        QCOMPARE(accounts->currentIndex(), -1);
        QCOMPARE(accounts->labelDrawingMode(), QComboBox::LabelDrawingMode::UseStyle);
        QVERIFY(!inspect->isEnabled());
        auto replacement = account;
        replacement.uuid = {};
        QVERIFY(manager->save(replacement));
        QTRY_COMPARE(accounts->count(), 1);
        QCOMPARE(accounts->currentIndex(), -1);
        accounts->setCurrentIndex(0);
        QCOMPARE(accounts->labelDrawingMode(), QComboBox::LabelDrawingMode::UseDelegate);
        QVERIFY(!inspect->isEnabled()); // 新账号不能代替原绑定。
    }

    void dialog() {
        binding.mods = true;
        link(a);
        link(b);
        const auto mod = QStringLiteral("mods/active.jar");
        QVERIFY(write(a.game.filePath(mod), jar("active")));
        QVERIFY(write(a.game.filePath(level), "incoming"));
        auto push = preview(a);
        REQUIRE_OK(push);
        const auto sent = syncNow(*push);
        REQUIRE_OK(sent);
        b.version.minecraftVersion = "1.20.1";
        InstanceSyncDialog window(*manager, b);
        window.show();
        auto *channel = window.findChild<QLineEdit *>("syncChannel");
        auto *inspect = window.findChild<QPushButton *>("previewInstanceSync");
        auto *apply = window.findChild<QPushButton *>("applyInstanceSync");
        auto *trust = window.findChild<QCheckBox *>("trustSyncMods");
        auto *direction = window.findChild<QComboBox *>("syncDirection");
        auto *status = window.findChild<QLabel *>("syncStatus");
        auto *tree = window.findChild<QTreeWidget *>("syncPlan");
        auto *fill = window.findChild<QPushButton *>("useSyncManifest");
        QVERIFY(channel && inspect && apply && trust && direction && status && tree && fill);
        QCOMPARE(QUuid(channel->text()), binding.channel);
        QVERIFY(inspect->isEnabled());
        QVERIFY(!apply->isEnabled() && !trust->isVisible());
        channel->setText("invalid");
        QVERIFY(!inspect->isEnabled());
        channel->setText(binding.channel.toString(QUuid::WithoutBraces));
        direction->setCurrentIndex(direction->findData(int(SyncDirection::Download)));
        QTest::mouseClick(inspect, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(inspect->isEnabled(), 10000);
        QVERIFY2(tree->topLevelItemCount() == 3, qPrintable(status->text()));
        QVERIFY(!apply->isEnabled() && trust->isVisible());
        trust->setChecked(true);
        QVERIFY(apply->isEnabled());
        direction->setCurrentIndex(0);
        QVERIFY(!apply->isEnabled() && !trust->isChecked());
        direction->setCurrentIndex(direction->findData(int(SyncDirection::Download)));
        inspect->click();
        QTRY_VERIFY_WITH_TIMEOUT(inspect->isEnabled(), 10000);
        tree->expandAll();
        trust->setChecked(true);
        if (qEnvironmentVariableIsSet("ZML_SYNC_SCREENSHOT"))
            QVERIFY(window.grab().save(qEnvironmentVariable("ZML_SYNC_SCREENSHOT")));
        int prompts = 0;
        QTimer timer;
        connect(&timer, &QTimer::timeout, this, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (box && box->objectName() == "confirmInstanceSync")
                box->button(++prompts == 1 ? QMessageBox::No : QMessageBox::Yes)->click();
        });
        timer.start(5);
        apply->click();
        QCOMPARE(prompts, 1);
        QVERIFY(!b.game.exists(mod));
        apply->click();
        QCOMPARE(prompts, 2);
        timer.stop();
        QTRY_VERIFY_WITH_TIMEOUT(inspect->isEnabled(), 10000);
        QVERIFY2(status->text().contains("同步完成"), qPrintable(status->text()));
        QCOMPARE(read(b.game.filePath(level)), "incoming");
        QCOMPARE(read(b.game.filePath(mod)), read(a.game.filePath(mod)));
        QVERIFY(fill->isVisible());
        fill->click();
        QVERIFY(window.requestedVersion());
        QCOMPARE(window.requestedVersion()->minecraftVersion, "1.21.5");
        QCOMPARE(window.requestedVersion()->fabricVersion, "0.16.12");
        QCOMPARE(read(b.game.filePath("zml/config.json")), "{}");
    }

    void worldResources() {
        binding.manifest = false;
        link(a);
        link(b);
        const auto world = QStringLiteral("saves/测试世界");
        const auto disabled = "zml/disabled-resources/" + world;
        const auto pack = QStringLiteral("/datapacks/demo.zip");
        const auto bytes = zip("pack.mcmeta", R"({"pack":{"pack_format":1,"description":"fixture"}})");
        const auto digest = wire::sha256(bytes);
        const auto input = tmp->filePath("demo.zip");
        QVERIFY(write(input, bytes));
        QVERIFY(write(a.game.filePath(level), "test"));
        const ModLibrary library(a.root, a.hashes);
        const auto linked = library.install({"local", {}, digest}, {"demo.zip", bytes.size(), {{"sha256", digest}}, {}},
                                            QDir(a.game.filePath(world + "/datapacks")), input);
        REQUIRE_OK(linked);
        QVERIFY(a.game.mkpath("zml/disabled-resources/saves"));
        QVERIFY(a.game.rename(world, disabled));
        auto push = preview(a);
        REQUIRE_OK(push);
        QVERIFY(push->items().first().localDisabled);
        auto sent = syncNow(*push);
        REQUIRE_OK(sent);
        auto pull = preview(b);
        REQUIRE_OK(pull);
        QVERIFY(pull->items().first().remoteDisabled);
        auto got = syncNow(*pull);
        REQUIRE_OK(got);
        QVERIFY(!b.game.exists(world));
        const auto old = b.game.filePath(disabled + pack);
        QCOMPARE(read(old), bytes);
        const ModLibrary restored(b.root, b.hashes);
        const auto entry = restored.linkedEntry(old);
        REQUIRE_OK(entry);
        QVERIFY(!entry->isEmpty());
        QVERIFY(a.game.rename(disabled, world));
        QVERIFY(a.game.mkpath(world + "/zml/disabled-datapacks"));
        const auto off = world + "/zml/disabled-datapacks/demo.zip";
        QVERIFY(a.game.rename(world + pack, off));
        push = preview(a);
        REQUIRE_OK(push);
        sent = syncNow(*push);
        REQUIRE_OK(sent);
        QCOMPARE(sent->uploadBytes, 0);
        pull = preview(b);
        REQUIRE_OK(pull);
        QVERIFY(pull->items().first().localDisabled && !pull->items().first().remoteDisabled);
        got = syncNow(*pull);
        REQUIRE_OK(got);
        QCOMPARE(got->downloadBytes, 0);
        QVERIFY(!b.game.exists(disabled));
        QCOMPARE(read(b.game.filePath(level)), "test");
        QCOMPARE(read(b.game.filePath(off)), bytes);
        const auto preserved = QDir(got->preservedDirectory).filePath("local/" + disabled + pack);
        QVERIFY(isSameFile(QFileInfo(preserved).filesystemFilePath(), QFileInfo(b.game.filePath(off)).filesystemFilePath()) == true);
        QVERIFY(write(b.game.filePath(disabled + "/level.dat"), "duplicate"));
        QVERIFY(!preview(b));
    }

    void s3Permissions() {
        auto saved = InstanceSync::binding(a.game);
        QVERIFY(saved && *saved);
        const auto readOnly = S3Verification::ReadExisting;
        const auto verify = S3Verification::CreateTestObject;
        QVERIFY(!InstanceSync::verifyS3(*manager, a.game, **saved, readOnly).result());
        if (!s3) {
            QVERIFY(!InstanceSync::verifyS3(*manager, a.game, **saved, verify).result());
            return;
        }
        using enum Capability;
        QCOMPARE(manager->capabilities(account.uuid)->support(Upload), Support::Unknown);
        QVERIFY(!InstanceSync::preview(*manager, a).result());
        QVERIFY(write(a.game.filePath(level), "from S3"));
        InstanceSyncDialog window(*manager, a);
        window.show();
        auto *inspect = window.findChild<QPushButton *>("previewInstanceSync");
        auto *apply = window.findChild<QPushButton *>("applyInstanceSync");
        auto *status = window.findChild<QLabel *>("syncStatus");
        QVERIFY(inspect && apply && status && inspect->text().contains("S3"));
        int prompts = 0;
        QTimer timer;
        connect(&timer, &QTimer::timeout, this, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box || box->objectName() != "confirmInstanceSync") return;
            const auto prompt = ++prompts;
            const bool marker = box->text().contains("check-");
            box->button(prompt == 1 ? QMessageBox::No : QMessageBox::Yes)->click();
            QCOMPARE(marker, prompt <= 2);
        });
        timer.start(5);
        inspect->click();
        QCOMPARE(prompts, 1);
        QVERIFY(!apply->isEnabled());
        inspect->click();
        QTRY_VERIFY_WITH_TIMEOUT(inspect->isEnabled(), 10000);
        QCOMPARE(prompts, 2);
        QVERIFY2(apply->isEnabled(), qPrintable(status->text()));
        inspect->click();
        QTRY_VERIFY_WITH_TIMEOUT(inspect->isEnabled(), 10000);
        QCOMPARE(prompts, 2); // 预览不再创建测试对象。
        QCOMPARE(manager->capabilities(account.uuid)->support(Upload), Support::Unknown);
        apply->click();
        QCOMPARE(prompts, 3);
        timer.stop();
        QTRY_VERIFY_WITH_TIMEOUT(inspect->isEnabled(), 10000);
        QVERIFY2(status->text().contains("同步完成"), qPrintable(status->text()));
        window.close();

        const auto verified = InstanceSync::verifyS3(*manager, b.game, **saved, readOnly).result();
        REQUIRE_OK(verified);
        access = *verified;
        auto pull = preview(b, SyncDirection::Download);
        REQUIRE_OK(pull);
        const auto got = syncNow(*pull);
        REQUIRE_OK(got);
        QCOMPARE(read(b.game.filePath(level)), "from S3");
        QVERIFY(write(b.game.filePath(level), "different"));
        QVERIFY(!preview(b, SyncDirection::Upload));
        binding.channel = QUuid::createUuid();
        link(b);
        QVERIFY(!preview(b, SyncDirection::Download));
        check();
        QVERIFY(!preview(a, SyncDirection::Download));
    }

    void versionIdentity() {
        auto independent = instance(a.root, "[Managed] My own instance");
        independent.version.managed = true; // 独立实例可以依赖托管版本。
        link(independent);
        auto plan = preview(independent);
        REQUIRE_OK(plan);
        QVERIFY(!plan->localVersion().contains("managed"));
        QVERIFY(write(independent.game.filePath("zml/config.json"), R"({"minecraftVersion":"changed"})"));
        QVERIFY(!syncNow(*plan));
        QVERIFY(independent.game.rename("zml/config.json", "zml/saved.json"));
        QVERIFY(!preview(independent));

        for (const auto &name : {QStringLiteral("[Managed] named"), QStringLiteral("plain")}) {
            SyncTarget version;
            version.root = a.root;
            version.game = QDir(a.root.filePath("versions/" + name));
            version.version.minecraftVersion = "1.21.5";
            QVERIFY(write(version.game.filePath(name + ".json"), R"({"mainClass":"test"})"));
            QVERIFY(write(version.game.filePath("zml/version.json"), R"({"managed":false})"));
            link(version);
            plan = preview(version);
            REQUIRE_OK(plan);
            QVERIFY(write(version.game.filePath("zml/version.json"), R"({"managed":true})"));
            QVERIFY(!syncNow(*plan));
            QVERIFY(!preview(version));
            QVERIFY(write(version.game.filePath("zml/version.json"), R"({"managed":"false"})"));
            QVERIFY(!preview(version));
            QVERIFY(write(version.game.filePath("zml/version.json"), R"({"managed":false})"));
            version.version.managed = true;
            QVERIFY(!preview(version));
        }
    }

    void successiveManifests() {
        a.version.minecraftVersion = "1.20.2";
        b.version.minecraftVersion = "1.20.1";
        auto push = preview(a);
        REQUIRE_OK(push);
        auto sent = syncNow(*push);
        REQUIRE_OK(sent);
        auto pull = preview(b, SyncDirection::Download);
        REQUIRE_OK(pull);
        auto got = syncNow(*pull);
        REQUIRE_OK(got);
        const auto previous = got->receivedManifest;
        auto same = preview(b);
        REQUIRE_OK(same);
        QVERIFY(!same->canApply());
        QVERIFY(!syncNow(*same));
        a.version.minecraftVersion = "1.20.3";
        push = preview(a);
        REQUIRE_OK(push);
        sent = syncNow(*push);
        REQUIRE_OK(sent);
        pull = preview(b);
        REQUIRE_OK(pull);
        QCOMPARE(pull->items().size(), 1);
        QCOMPARE(pull->items().first().action, SyncAction::Download);
        QVERIFY(!pull->items().first().conflict);
        got = syncNow(*pull);
        REQUIRE_OK(got);
        QCOMPARE(QJsonDocument::fromJson(read(previous)).object().value("minecraft"), "1.20.2");
        QCOMPARE(QJsonDocument::fromJson(read(got->receivedManifest)).object().value("minecraft"), "1.20.3");
        QCOMPARE(b.version.minecraftVersion, "1.20.1");
        b.version.minecraftVersion = "1.20.4";
        pull = preview(b);
        REQUIRE_OK(pull);
        QCOMPARE(pull->items().first().action, SyncAction::Upload);
    }

    void rollbackLocalChanges() {
        binding.manifest = false;
        link(a);
        link(b);
        const auto first = QStringLiteral("saves/A/level.dat");
        const auto last = QStringLiteral("saves/Z/level.dat");
        const auto occupied = QStringLiteral("saves/Z/unrelated.txt");
        QVERIFY(write(a.game.filePath(first), "remote-A"));
        QVERIFY(write(a.game.filePath(last), "remote-Z"));
        QVERIFY(write(b.game.filePath(first), "original"));
        QVERIFY(write(b.game.filePath(occupied), "do not replace"));
        const auto push = preview(a);
        REQUIRE_OK(push);
        const auto sent = syncNow(*push);
        REQUIRE_OK(sent);
        auto pull = preview(b, SyncDirection::Download);
        REQUIRE_OK(pull);
        QCOMPARE(pull->items().size(), 2);
        auto got = syncNow(*pull);
        QVERIFY(!got);
        QCOMPARE(read(b.game.filePath(first)), "original");
        QCOMPARE(read(b.game.filePath(occupied)), "do not replace");
        QVERIFY(!b.game.exists(last));
        pull = preview(b);
        REQUIRE_OK(pull);
        QCOMPARE(pull->items().first().action, SyncAction::PreserveBoth);
        QVERIFY(b.game.rename("saves/Z", "saves/unrelated"));
        pull = preview(b, SyncDirection::Download);
        REQUIRE_OK(pull);
        QCOMPARE(pull->estimate().downloadBytes, 0);
        got = syncNow(*pull);
        REQUIRE_OK(got);
        QCOMPARE(read(b.game.filePath(first)), "remote-A");
        QCOMPARE(read(b.game.filePath(last)), "remote-Z");
        QCOMPARE(read(QDir(got->preservedDirectory).filePath("local/" + first)), "original");
    }

    void failedRecordRollback() {
        const auto world = level.section('/', 0, -2);
        const QDir stage(tmp->filePath("stage"));
        QVERIFY(write(stage.filePath(level), "incoming"));
        QVERIFY(write(a.game.filePath(level), "original"));
        wire::Plan plan;
        plan.target = a;
        plan.cache = QDir(tmp->filePath("cache"));
        plan.local.groups[world] = {};
        plan.remote[world] = {};
        plan.items.append(SyncItem{world, SyncAction::Download, 1, 1, {}});
        SyncStats result;
        bool published = false;
        try {
            wire::publish(plan, stage, result, [&] {
                published = read(a.game.filePath(level)) == "incoming";
                wire::fail("record failed");
            });
            QFAIL("record should fail");
        } catch (const wire::Error &error) {
            QVERIFY(error.message.contains("record failed"));
        }
        QVERIFY(published);
        QCOMPARE(read(a.game.filePath(level)), "original");
        QCOMPARE(read(QDir(result.preservedDirectory).filePath("failed/" + level)), "incoming");
    }

    void multipleHeads() {
        QStringList ids;
        for (const auto &version : {"1.20.1", "1.20.2"}) {
            wire::Groups groups;
            groups["instance"].version = {{"minecraft", version}};
            const auto data = wire::serialize(groups, {}, binding.channel);
            ids.append(wire::sha256(data));
            QVERIFY(write(remote.filePath(wire::revisionName(ids.last(), {})), data));
        }
        auto plan = preview(b);
        REQUIRE_OK(plan);
        QVERIFY(plan->needsRevisionChoice());
        QVERIFY(!plan->canApply() && !syncNow(*plan));
        plan = preview(b, SyncDirection::Download, ids.first());
        REQUIRE_OK(plan);
        QCOMPARE(plan->items().first().action, SyncAction::PreserveBoth);
        auto got = syncNow(*plan);
        REQUIRE_OK(got);
        QCOMPARE(QJsonDocument::fromJson(read(got->receivedManifest)).object().value("minecraft"), "1.20.1");
        QCOMPARE(remote.entryList({"r-*.json"}, QDir::Files).size(), 2);
        plan = preview(b, SyncDirection::Upload, ids.last());
        REQUIRE_OK(plan);
        QVERIFY(plan->mergesBranches());
        got = syncNow(*plan);
        REQUIRE_OK(got);
        plan = preview(b);
        REQUIRE_OK(plan);
        QCOMPARE(plan->heads().size(), 1);
        QCOMPARE(plan->revisions().size(), 3);
        QVERIFY(!plan->canApply());
        ids.sort();
        QVERIFY(remote.exists(wire::revisionName(plan->revision(), ids)));
        InstanceSyncDialog history(*manager, b);
        history.show();
        auto *revision = history.findChild<QComboBox *>("syncRevision");
        auto *direction = history.findChild<QComboBox *>("syncDirection");
        auto *inspect = history.findChild<QPushButton *>("previewInstanceSync");
        QVERIFY(revision && direction && inspect);
        inspect->click();
        QTRY_VERIFY_WITH_TIMEOUT(inspect->isEnabled(), 5000);
        QCOMPARE(revision->count(), 4);
        revision->setCurrentIndex(revision->findData(ids.first()));
        direction->setCurrentIndex(direction->findData(int(SyncDirection::Upload)));
        QVERIFY(!inspect->isEnabled());
        direction->setCurrentIndex(direction->findData(int(SyncDirection::Download)));
        QVERIFY(inspect->isEnabled());
        revision->setCurrentIndex(0);
        direction->setCurrentIndex(direction->findData(int(SyncDirection::Upload)));
        QVERIFY(inspect->isEnabled());
        history.close();
        const auto x = wire::sha256("x"), y = wire::sha256("y");
        QVERIFY(write(remote.filePath(wire::revisionName(x, {y})), "{}"));
        QVERIFY(write(remote.filePath(wire::revisionName(y, {x})), "{}"));
        QVERIFY(!preview(b));
    }

    void staleAndInvalid() {
        QVERIFY(write(a.game.filePath(level), "before"));
        auto plan = preview(a);
        REQUIRE_OK(plan);
        QVERIFY(write(a.game.filePath(level), "after!"));
        QVERIFY(!syncNow(*plan));
        QVERIFY(!remote.exists());
        plan = preview(a);
        REQUIRE_OK(plan);
        check();
        QVERIFY(!syncNow(*plan));
        plan = preview(a);
        REQUIRE_OK(plan);
        QVERIFY(manager->markUnsupported(*manager->capabilities(account.uuid), Capability::Upload));
        QVERIFY(!syncNow(*plan));
        QVERIFY(!preview(a));
        QVERIFY(preview(a, SyncDirection::Download));
        check();
        plan = preview(a);
        REQUIRE_OK(plan);
        auto cancel = std::make_shared<SyncProgress>();
        cancel->cancelled = true;
        QVERIFY(!InstanceSync::apply(*manager, *plan, accept(*plan), cancel).result());
        {
            const auto lock = InstanceModLock::acquire(a.game);
            QVERIFY(lock);
            QVERIFY(!syncNow(*plan));
            QVERIFY(!preview(a));
        }
        {
            QLockFile lock(a.game.filePath("zml/cloud-sync.lock"));
            QVERIFY(lock.tryLock());
            QVERIFY(!InstanceSync::bind(a.game, account, binding));
            QVERIFY(!InstanceSync::unbind(a.game));
            QVERIFY(!syncNow(*plan));
        }
        const auto other = preview(b);
        REQUIRE_OK(other);
        const auto result = syncNow(*other);
        REQUIRE_OK(result);
        QVERIFY(!syncNow(*plan));
        QVERIFY(!QFileInfo::exists(b.game.filePath(level)));
        account.rootDirectory = tmp->filePath("changed");
        QVERIFY(QDir().mkpath(account.rootDirectory));
        QVERIFY(manager->save(account));
        check();
        QVERIFY(!preview(a));
        InstanceSyncDialog window(*manager, a);
        window.show();
        auto *inspect = window.findChild<QPushButton *>("previewInstanceSync");
        auto *save = window.findChild<QPushButton *>("saveSyncBinding");
        QVERIFY(inspect && save && !inspect->isEnabled() && save->isEnabled());
        QTimer timer;
        int confirmations = 0;
        connect(&timer, &QTimer::timeout, this, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (box && box->objectName() == "confirmInstanceSync")
                box->button(++confirmations == 1 ? QMessageBox::No : QMessageBox::Yes)->click();
        });
        timer.start(5);
        save->click();
        QVERIFY(!inspect->isEnabled() && !preview(a));
        save->click();
        timer.stop();
        QCOMPARE(confirmations, 2);
        QVERIFY(inspect->isEnabled());
        window.close();
        QVERIFY(preview(a));
        account.rootDirectory = a.game.filePath("saves");
        QVERIFY(manager->save(account));
        link(a);
        check();
        QVERIFY(!preview(a));
    }

    void corruptRemote() {
        QVERIFY(write(a.game.filePath(level), "original"));
        auto plan = preview(a);
        REQUIRE_OK(plan);
        auto sent = syncNow(*plan);
        REQUIRE_OK(sent);
        const auto key = remote.filePath("b-" + wire::sha256("original"));
        QVERIFY(write(key, "corrupt!"));
        auto download = preview(b);
        REQUIRE_OK(download);
        QVERIFY(!syncNow(*download));
        QVERIFY(!QFileInfo::exists(b.game.filePath(level)));
        QVERIFY(write(key, "original"));
        const auto manifest = remote.filePath(remote.entryList({"r-*.json"}, QDir::Files).first());
        QVERIFY(write(manifest, "{}"));
        QVERIFY(!preview(b));
    }

    void invalidPaths() {
        for (const auto &name : {"", ".", "..", "AUX.txt", "tail.", "a:b", "x\\y", "a/b", "unsafe\n"})
            QVERIFY(!wire::safeName(name));
        for (const auto &path : {"../x.jar", "mods/../x.jar", "mods/x", "mods/NUL.jar", "zml/config.json", "/tmp/x.jar"}) {
            wire::Groups groups;
            const auto hash = wire::sha256("a");
            groups["mods"].files.insert(path, {1, hash, {hash}});
            const auto bytes = wire::serialize(groups, {}, binding.channel);
            QVERIFY_THROWS_EXCEPTION(wire::Error, wire::parse(bytes, {}, binding.channel));
        }
        wire::Groups groups;
        groups["instance"].version = {{"minecraft", "1.21"}, {"selectedJvm", "secret"}};
        const auto bytes = wire::serialize(groups, {}, binding.channel);
        QVERIFY_THROWS_EXCEPTION(wire::Error, wire::parse(bytes, {}, binding.channel));
#ifndef Q_OS_WIN
        QVERIFY(write(tmp->filePath("outside/level.dat"), "private"));
        QVERIFY(a.game.mkpath("saves/reject"));
        const auto alias = a.game.filePath("saves/reject/level.dat");
        QVERIFY(createHardLink(QFileInfo(tmp->filePath("outside/level.dat")).filesystemFilePath(),
                               QFileInfo(alias).filesystemFilePath()));
        QVERIFY(!preview(a));
        QVERIFY(QFile::remove(alias));
        QVERIFY(a.game.mkpath("saves"));
        QVERIFY(QFile::link(tmp->filePath("outside"), a.game.filePath("saves/linked")));
        QVERIFY(!preview(a));
        QVERIFY(!remote.exists());
#endif
    }
};

QTEST_MAIN(InstanceSyncTest)
#include "InstanceSyncTest.moc"
