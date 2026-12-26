#include "../packmigration/Fixtures.hpp"
#include "Gui/PackMigrationDialog.hpp"
#include "Scene.hpp"

#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>

// 测试上下文不初始化任何用户配置或账号。
AppContext::AppContext() {}

using namespace cfTest;

class MigrationBridge : public QObject {
  Q_OBJECT
private slots:
  void roundTrip() {
    Scene f;
    f.addFile(11, 101, "before.jar");
    f.addFile(11, 102, "after.jar", {dep(12)});
    f.addFile(11, 103, "latest.jar", {dep(12)});
    f.addFile(12, 201, "helper.jar");
    for (const int id : {102, 103, 201})
      f.files[id]["gameVersions"] = QJsonArray{"1.21.1", "Fabric"};

    const auto original = f.archive(manifest("1.0", {pin(11, 101)}),
                                    {{"config/pack.toml", "first"}});
    QVERIFY(f.importOriginal(original));
    QCOMPARE(f.applyPlan(f.packPlan(original, true)), QString{});
    const auto baseline = f.read("zml/modpack.json");
    const auto archive = [&](int id, const QString &version,
                             const QByteArray &contents) {
      auto data = manifest(version, {pin(11, id), pin(12, 201)});
      const QJsonObject loader{{"id", "fabric-0.16.0"}, {"primary", true}};
      data["minecraft"] = QJsonObject{{"version", "1.21.1"},
                                      {"modLoaders", QJsonArray{loader}}};
      return f.archive(data, {{"config/pack.toml", contents}});
    };
    const auto second = archive(102, "2.0", "second");
    QVERIFY(f.packPlan(second).preview().contains("迁移"));
    const auto linked = f.linkedPack(second);
    QVERIFY(linked);
    const auto pins =
        worker([linked] { return verifiedCurseForgeReleases(*linked); });
    QVERIFY2(pins && pins->size() == 2,
             qPrintable(pins ? QString{} : pins.error()));

    fixtures::Fixture client;
    client.root = f.t.root;
    client.source = f.t.instance;
    client.current = f.t.spec;
    client.target = QDir(client.root.filePath("instances/migrated"));
    client.minecraft.dotMinecraftDirectory = client.root;
    client.minecraft.modHashIndex = f.t.hashes;
    QVERIFY(client.root.mkpath("zml"));
    client.cache();
    const PackMigration::ResolvedPack resolved{linked, *pins};
    const auto plan = worker([request = client.request(), resolved] {
      return PackMigration::planResolved(request, resolved);
    });
    QVERIFY2(plan, qPrintable(plan ? QString{} : plan.error()));
    QVERIFY2(PackMigration::executable(*plan),
             qPrintable(PackMigration::preview(*plan).blockers.join("\n")));
    {
      Instance instance(client.context);
      instance.directory = client.source;
      instance.requiredVersion = client.current;
      PackMigrationDialog dialog(client.downloads, client.minecraft, instance);
      dialog.setResolvedPack(resolved);
      dialog.show();
      auto *path = dialog.findChild<QLineEdit *>("migrationArchive");
      auto *name = dialog.findChild<QLineEdit *>("migrationName");
      auto *preview = dialog.findChild<QPushButton *>("migrationPreview");
      auto *apply = dialog.findChild<QPushButton *>("migrationApply");
      auto *summary = dialog.findChild<QPlainTextEdit *>("migrationSummary");
      QVERIFY(path && name && preview && apply && summary);
      QVERIFY(path->isReadOnly() && path->text().contains("CurseForge"));
      name->setText(client.target.dirName());
      QVERIFY(preview->isEnabled() && !apply->isEnabled());
      QTest::mouseClick(preview, Qt::LeftButton);
      QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled(), 5000);
      QVERIFY2(apply->isEnabled(), qPrintable(summary->toPlainText()));
      QVERIFY(summary->toPlainText().contains("1.21.1"));
      dialog.reject();
      QVERIFY(!client.target.exists());
    }

    const auto migrated = client.run(*plan);
    QVERIFY2(migrated, qPrintable(migrated ? QString{} : migrated.error()));
    QVERIFY(client.downloads.requested.isEmpty());
    QCOMPARE(fixture::read(client.target.filePath("mods/after.jar")),
             f.bytes.value(102));
    QCOMPARE(fixture::read(client.target.filePath("config/pack.toml")),
             QByteArray("second"));
    const auto metadata =
        fixture::read(client.target.filePath("zml/modpack.json"));
    QVERIFY(!metadata.contains("https://") && !metadata.contains("mock-token"));
    InstanceModIndex index;
    index.initialize(client.target);
    QVERIFY(index.error().isEmpty());
    QCOMPARE(index.findByProject("curseforge", "11").size(), 1);
    const Target target{client.root, client.target, f.t.hashes,
                        index,       linked->spec,  "fabric"};
    const auto third = archive(103, "2.1", "third");
    const auto update =
        worker([=] { return planCurseForgePack(target, third); });
    QVERIFY2(update.executable(), qPrintable(update.preview()));
    QCOMPARE(f.applyPlan(update), QString{});
    QCOMPARE(fixture::read(client.target.filePath("mods/latest.jar")),
             f.bytes.value(103));
    QCOMPARE(fixture::read(client.target.filePath("config/pack.toml")),
             QByteArray("third"));
    QCOMPARE(f.applyPlan(planUndo(target)), QString{});
    QCOMPARE(fixture::read(client.target.filePath("mods/after.jar")),
             f.bytes.value(102));
    QCOMPARE(fixture::read(client.target.filePath("zml/modpack.json")),
             metadata);
    QCOMPARE(f.read("mods/before.jar"), f.bytes.value(101));
    QCOMPARE(f.read("zml/modpack.json"), baseline);
    QCOMPARE(f.downloads.requests.size(), 1);
  }
};

QTEST_MAIN(MigrationBridge)
#include "MigrationBridge.moc"
