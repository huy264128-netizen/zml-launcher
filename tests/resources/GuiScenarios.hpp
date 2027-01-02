#pragma once

#include "Gui/InstanceResourcesWidget.hpp"
#include "Gui/LauncherPages.hpp"
#include "Gui/MirrorSettingsSection.hpp"
#include "InstallVersion/PackImport.hpp"
#include "MockApi.hpp"
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QScopeGuard>
#include <QTableWidget>

// OfflineTest 提供隔离的游戏目录、临时 Java 客户端、已验证的模拟资料和内存下载器。
namespace ResourceScenarios {
inline QJsonObject manifest() {
    return {{"manifestType", "minecraftModpack"},
            {"manifestVersion", 1},
            {"minecraft", QJsonObject{{"version", "base"}, {"modLoaders", QJsonArray{}}}},
            {"name", "Test pack"},
            {"version", "1.0"},
            {"overrides", "custom"},
            {"files", QJsonArray{QJsonObject{{"projectID", 81}, {"fileID", 93}, {"required", true}},
                                 QJsonObject{{"projectID", 82}, {"fileID", 94}, {"required", false}}}}};
}

inline QByteArray demoJar() {
    return archiveFiles(
        {{"quilt.mod.json", R"({"quilt_loader":{"id":"demo","version":"1.0","metadata":{"name":"Demo"}}})"}});
}

inline void quiltInstall(AppContext &context, const QDir &game, QJsonObject metadata,
                         const MicrosoftOnlineProfile &profile, const QString &javaHome) {
    LaunchDownloads downloads;
    const auto client = read(game.filePath("versions/base/base.jar"));
    auto clientInfo = descriptor(client);
    clientInfo.insert("url", "https://fixture.test/client");
    metadata.insert("downloads", QJsonObject{{"client", clientInfo}});
    const auto data = QJsonDocument(metadata).toJson();
    downloads.responses["https://fixture.test/base.json"] = data;
    downloads.responses["https://fixture.test/client"] = client;
    const auto loader = demoJar();
    const QString artifact =
        "https://maven.quiltmc.org/repository/release/org/quiltmc/quilt-loader/0.28.1/quilt-loader-0.28.1.jar";
    downloads.responses[artifact] = loader;
    const auto library = QJsonObject{{"name", "org.quiltmc:quilt-loader:0.28.1"},
                                     {"url", "https://maven.quiltmc.org/repository/release/"},
                                     {"sha1", descriptor(loader)["sha1"]},
                                     {"size", loader.size()}};
    const QJsonObject launch{{"id", "quilt-loader-0.28.1-base"},
                             {"inheritsFrom", "base"},
                             {"mainClass", "org.quiltmc.loader.impl.launch.knot.KnotClient"},
                             {"libraries", QJsonArray{library}}};
    downloads.responses["https://meta.quiltmc.org/v3/versions/loader/base/0.28.1/profile/json"] =
        QJsonDocument(launch).toJson();
    GameInstaller installer(downloads, nullptr, false);
    installer.completedManifests.set();
    installer.release = {
        {"base", "release", QUrl("https://fixture.test/base.json"), descriptor(data)["sha1"].toString(), {}}};
    installer.quilt = {{"base", {"0.28.1"}}};
    installer.fabric = {{"base", {"0.16.0"}}};
    InstanceManagementPage page(context, installer);
    page.resize(1100, 720);
    page.show();
    auto *quilt = page.findChild<QComboBox *>("managementQuilt");
    auto *fabric = page.findChild<QComboBox *>("managementFabric");
    QVERIFY(quilt && quilt->isEnabled() && fabric);
    fabric->setCurrentIndex(1);
    quilt->setCurrentIndex(1);
    QCOMPARE(fabric->currentIndex(), 0);
    page.findChild<QLineEdit *>("managementInstanceName")->setText("Quilt");
    auto *apply = page.findChild<QPushButton *>("applyInstanceManagement");
    QSignalSpy changed(&page, &InstanceManagementPage::instancesChanged);
    QTest::mouseClick(apply, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(changed.count() == 1 || apply->isEnabled(), 15000);
    QVERIFY2(changed.count() == 1, qPrintable(page.findChild<QLabel *>("instanceManagementStatus")->text()));
    QVERIFY(downloads.requests.contains(artifact));
    auto reopened = DotMinecraft::open(game, context);
    QVERIFY(reopened);
    QCOMPARE(reopened->selectedInstance, "Quilt");
    QCOMPARE(quilt->currentData().toString(), "0.28.1");
    for (auto &instance : reopened->instances) {
        if (instance.name() != "Quilt")
            continue;
        QVERIFY(instance.usingVersion);
        QCOMPARE(instance.requiredVersion.quiltVersion, "0.28.1");
        QCOMPARE(instance.usingVersion->spec.quiltVersion, "0.28.1");
        QVERIFY(instance.usingVersion->spec.fabricVersion.isEmpty());
        QCOMPARE(instance.usingVersion->directory.dirName(), "[Managed]base-Quilt-0.28.1");
        instance.selectedJvm = javaHome;
        QVERIFY(instance.saveConfig());
        instance.readConfig();
        QCOMPARE(instance.requiredVersion.quiltVersion, "0.28.1");
        auto plan = instance.generateBootArg(profile);
        QVERIFY2(plan, qPrintable(plan ? "" : plan.error().message));
        QCOMPARE(plan->mainClass, launch["mainClass"].toString());
        QVERIFY(plan->jvmArguments.join(' ').contains("quilt-loader-0.28.1.jar"));
        return;
    }
    QFAIL("Quilt instance missing");
}

inline QByteArray packZip(ResourceKind type) {
    if (type == ResourceKind::World)
        return archiveFiles({{"Notes.txt", "unused"}, {"示例/level.dat", "initial"}, {"示例/region/r.mca", "region"}});
    if (type == ResourceKind::ShaderPack)
        return archiveFiles({{"shaders/composite.fsh", "fixture"}});
    const auto name = type == ResourceKind::DataPack ? "data/example/function/test.mcfunction" : "assets/demo/file";
    return archiveFiles({{"pack.mcmeta", R"({"pack":{"pack_format":16,"description":"Demo"}})"}, {name, "fixture"}});
}

inline void chooseFile(QWidget &owner, const QString &path) {
    QTimer::singleShot(0, &owner, [path] {
        if (auto *picker = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
            picker->selectFile(path);
            static_cast<QDialog *>(picker)->accept();
        }
    });
}

inline void cursePackImport(AppContext &context, const QDir &game, const QDir &temp, const QJsonObject &metadata) {
    const QDir base(game.filePath("versions/custom-base"));
    QVERIFY(write(base.filePath("custom-base.json"), QJsonDocument(metadata).toJson()));
    QVERIFY(write(base.filePath("custom-base.jar"), read(game.filePath("versions/base/base.jar"))));
    QVERIFY(write(base.filePath("zml/version.json"), R"({"managed":true,"minecraftVersion":"base"})"));
    const auto zip = temp.filePath("test.zip");
    const auto plain = temp.filePath("manifest.json");
    auto data = manifest();
    const auto manifestBytes = QJsonDocument(data).toJson();
    for (const QString path : {"custom/../other", "custom/ZML/config.json", "custom/x/./bad", "custom/COM1.ini",
                               "custom/C:/bad", "modrinth.index.json"}) {
        QVERIFY(write(zip, archiveFiles({{"manifest.json", manifestBytes}, {path, "bad"}})));
        QVERIFY(!PackImport::open(zip, game));
    }
    for (const auto &loader :
         {"quilt-0.28.1", "fabric-0.16.0", "forge-47.1.0", "neoforge-21.1.0", "quilt-../bad", "dummy-1"}) {
        data["minecraft"] = QJsonObject{{"version", "base"},
                                        {"modLoaders", QJsonArray{QJsonObject{{"id", loader}, {"primary", true}}}}};
        QVERIFY(write(plain, QJsonDocument(data).toJson()));
        auto result = PackImport::open(plain, game);
        QCOMPARE(bool(result), !QString(loader).contains('/') && !QString(loader).startsWith("dummy"));
        if (QString(loader).startsWith("quilt") && result)
            QCOMPARE(result->pack->spec.quiltVersion, "0.28.1");
    }
    data = manifest();
    data["files"] =
        QJsonArray{QJsonObject{{"projectID", 81}, {"fileID", 93}}, QJsonObject{{"projectID", 81}, {"fileID", 93}}};
    QVERIFY(write(plain, QJsonDocument(data).toJson()));
    QVERIFY(!PackImport::open(plain, game));
    QVERIFY(write(plain, manifestBytes));
#ifdef Q_OS_UNIX
    const auto linkPath = temp.filePath("linked.json");
    QVERIFY(QFile::link(plain, linkPath));
    QVERIFY(!PackImport::open(linkPath, game));
#endif
    QVERIFY(write(zip, archiveFiles({{"custom/config/test.txt", "custom"},
                                     {"overrides/ignored", "other"},
                                     {"manifest.json", manifestBytes}})));
    auto opened = PackImport::open(zip, game);
    QVERIFY(opened && opened->isCurseForge());
    QCOMPARE(opened->optionalCount(), 1);
    QVERIFY(read(opened->pack->game.filePath("config/test.txt")) == "custom");
    QVERIFY(!opened->pack->game.exists("ignored"));

    MockApi api;
    QVERIFY(api.listen(QHostAddress::LocalHost));
    CurseForgeSource::setFixturePort(api.serverPort());
    CurseForgeSource::setSessionKey({});
    auto reset = qScopeGuard([] {
        CurseForgeSource::setSessionKey({});
        CurseForgeSource::setFixturePort(0);
    });
    LaunchDownloads downloads;
    GameInstaller service(downloads, nullptr, false);
    service.completedManifests.set();
    InstanceManagementPage page(context, service);
    page.resize(1100, 720);
    page.show();
    auto *button = page.findChild<QPushButton *>("importModpack");
    auto *status = page.findChild<QLabel *>("instanceManagementStatus");
    QSignalSpy changed(&page, &InstanceManagementPage::instancesChanged);
    QSignalSpy tasks(&page, &InstanceManagementPage::taskAdded);
    page.importModpack(zip, "NoKey");
    QTRY_VERIFY(button->isEnabled());
    QVERIFY(status->text().contains("API Key"));
    QVERIFY(!game.exists("instances/NoKey"));
    QVERIFY(api.received.isEmpty());
    QVERIFY(CurseForgeSource::setSessionKey("mock-token"));
    const auto jar = demoJar();
    auto project = MockApi::project();
    auto file = MockApi::file("demo.jar", jar, "base");
    const auto url = file["downloadUrl"].toString();
    api.respond = [&](const MockApi::Request &req) { return MockApi::curse(req, project, file); };
    project["allowModDistribution"] = false;
    page.importModpack(zip, "Blocked");
    QTRY_VERIFY(button->isEnabled());
    QVERIFY(status->text().contains("分发"));
    QVERIFY(!game.exists("instances/Blocked"));
    QVERIFY(downloads.requests.isEmpty());
    project["allowModDistribution"] = true;
    file["downloadUrl"] = QJsonValue::Null;
    page.importModpack(zip, "NoUrl");
    QTRY_VERIFY(button->isEnabled());
    QVERIFY(!game.exists("instances/NoUrl"));
    QVERIFY(downloads.requests.isEmpty());
    file["downloadUrl"] = url;
    downloads.responses[url] = QByteArray(jar.size(), 'x');
    page.importModpack(zip, "InvalidHash");
    QTRY_VERIFY(button->isEnabled());
    QCOMPARE(changed.count(), 0);
    QCOMPARE(tasks.count(), 1);
    QVERIFY(!game.exists("instances/InvalidHash"));
    downloads.responses[url] = jar;
    page.importModpack(zip, "FullPack");
    QTRY_VERIFY(button->isEnabled());
    QVERIFY2(changed.count() == 1, qPrintable(status->text()));
    QCOMPARE(tasks.count(), 2);
    const QDir instance(game.filePath("instances/FullPack"));
    QCOMPARE(read(instance.filePath("mods/demo.jar")), jar);
    QCOMPARE(read(instance.filePath("config/test.txt")), "custom");
    QVERIFY(!instance.exists("ignored"));
    QVERIFY(!instance.exists("zml/modpack.json"));
    const auto index = QJsonDocument::fromJson(read(instance.filePath("zml/mods.json"))).array();
    QCOMPARE(index.size(), 1);
    QCOMPARE(index.first().toObject()["sourceId"].toString(), "curseforge");
    QCOMPARE(index.first().toObject()["projectId"].toString(), "81");
    QCOMPARE(index.first().toObject()["releaseId"].toString(), "93");
    QVERIFY(!read(instance.filePath("zml/mods.json")).contains("mock-token"));
    page.importModpack(plain, "JustManifest");
    QTRY_VERIFY(button->isEnabled());
    QVERIFY2(changed.count() == 2, qPrintable(status->text()));
    QCOMPARE(tasks.count(), 2);
    const QDir other(game.filePath("instances/JustManifest"));
    QVERIFY(!other.exists("config/test.txt"));
    QVERIFY(isSameFile(QFileInfo(instance.filePath("mods/demo.jar")).filesystemFilePath(),
                       QFileInfo(other.filePath("mods/demo.jar")).filesystemFilePath()) == true);
    for (const auto &req : api.received) {
        QVERIFY(req.keyMatches);
        if (req.url.path() == "/v1/mods/files")
            QCOMPARE(req.body["fileIds"].toArray(), QJsonArray{93});
    }
    // 分发限制优先于本地库命中。
    project["allowModDistribution"] = false;
    page.importModpack(plain, "BlockedAgain");
    QTRY_VERIFY(button->isEnabled());
    QVERIFY(!game.exists("instances/BlockedAgain"));
    QCOMPARE(changed.count(), 2);

    // 从真实文件选择框进入，允许可选资源，批量响应顺序与清单相反。
    project["allowModDistribution"] = true;
    auto textureProject = MockApi::project(12);
    textureProject["id"] = 82;
    const auto texture = packZip(ResourceKind::ResourcePack);
    auto optionalFile = MockApi::file("optional.zip", texture, "base");
    optionalFile["modId"] = 82;
    optionalFile["id"] = 94;
    downloads.responses[optionalFile["downloadUrl"].toString()] = texture;
    api.respond = [&](const MockApi::Request &req) {
        const auto records =
            req.url.path() == "/v1/mods/files" ? QJsonArray{optionalFile, file} : QJsonArray{textureProject, project};
        return QJsonDocument(QJsonObject{{"data", records}});
    };
    CurseForgeSource::setSessionKey({});
    QTimer answer;
    bool optionalOff = false, askedForKey = false;
    QObject::connect(&answer, &QTimer::timeout, &page, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog || qobject_cast<QFileDialog *>(dialog))
            return;
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        if (!buttons)
            return dialog->reject();
        if (auto *input = dialog->findChild<QLineEdit *>("importPackInstanceName")) {
            auto *check = dialog->findChild<QCheckBox *>();
            if (!check)
                return dialog->reject();
            optionalOff = !check->isChecked() && check->isVisible() && input->text() == "Test pack";
            input->setText("WithOptional");
            check->setChecked(true);
        } else if (auto *input = dialog->findChild<QLineEdit *>("curseForgeSessionKey")) {
            askedForKey = true;
            input->setText("mock-token");
        } else
            return dialog->reject();
        buttons->button(QDialogButtonBox::Ok)->click();
    });
    answer.start(10);
    chooseFile(page, zip);
    QTest::mouseClick(button, Qt::LeftButton);
    QTRY_VERIFY(button->isEnabled());
    answer.stop();
    QVERIFY(optionalOff && askedForKey);
    QVERIFY2(changed.count() == 3, qPrintable(status->text()));
    QCOMPARE(tasks.count(), 3);
    const QDir withOptional(game.filePath("instances/WithOptional"));
    QCOMPARE(read(withOptional.filePath("resourcepacks/optional.zip")), texture);
    QCOMPARE(read(withOptional.filePath("mods/demo.jar")), jar);
    QCOMPARE(read(withOptional.filePath("config/test.txt")), "custom");
    QCOMPARE(api.received.at(api.received.size() - 2).body["fileIds"].toArray(), (QJsonArray{93, 94}));
    QCOMPARE(api.received.last().body["modIds"].toArray(), (QJsonArray{81, 82}));
    QVERIFY(!read(withOptional.filePath("zml/config.json")).contains("mock-token"));
    QVERIFY(!withOptional.exists("zml/modpack.json"));
}

inline void resourceStorage(const DotMinecraft &root, const QDir &temp) {
    using Kind = ResourceKind;
    using Action = InstanceResources::Action;
    const auto &base = root.dotMinecraftDirectory;
    const QDir a(base.filePath("instances/one")), b(base.filePath("instances/two"));
    QVERIFY(a.mkpath(".") && b.mkpath("."));
    const auto lib = root.modLibrary();
    const InstanceResources one(a, lib), two(b, lib);
    const ResourceTarget pack{Kind::ResourcePack}, shader{Kind::ShaderPack}, data{Kind::DataPack, "地图"},
        map{Kind::World, "地图"};
    const auto zip = temp.filePath("resource.zip");
    QVERIFY(write(zip, packZip(Kind::ResourcePack)));
    QVERIFY(!one.importLocal(data, zip));
    QVERIFY(!one.importLocal(shader, zip));
    QVERIFY(!one.importLocal(map, zip));
    QVERIFY(!one.importLocal({Kind::Mod}, zip));
    QVERIFY(!one.importLocal({Kind::World, "../world"}, zip));
    QVERIFY(!one.importLocal({Kind::World, "CON"}, zip));
    QVERIFY(!one.importLocal({Kind::DataPack, ".."}, zip));
    QVERIFY(QDir(base.filePath(".modlib")).entryList({"*.zip"}, QDir::Files).isEmpty());
    {
        auto lease = InstanceModLock::acquire(a);
        QVERIFY(lease);
        QVERIFY(!one.importLocal(pack, zip));
    }
    auto local = one.importLocal(pack, zip);
    QVERIFY2(local, qPrintable(local ? "" : local.error()));
    QCOMPARE(local->path, a.filePath("resourcepacks/resource.zip"));
    QVERIFY(!one.importLocal(pack, zip));
    auto list = one.list(pack);
    QVERIFY(list && list->size() == 1);
    const auto row = list->first();
    QVERIFY(row.enabled && !row.directory && !row.libraryEntry.isEmpty());
    QVERIFY(lib.referenceCount(row.libraryEntry) == 1);
    // 相同文件由另一个来源给出，先校验哈希并复用同一库条目。
    const auto bytes = read(zip);
    const ModRef ref{"modrinth", "resource", "v1"};
    ModFile file{"resource.zip",
                 bytes.size(),
                 {{"sha1", descriptor(bytes)["sha1"].toString()}},
                 {QUrl("https://cdn.modrinth.com/data/fixture/resource.zip")},
                 true};
    auto cached = two.install(pack, ref, file);
    QVERIFY(cached && !cached->needsDownload);
    QVERIFY(isSameFile(QFileInfo(local->path).filesystemFilePath(), QFileInfo(cached->path).filesystemFilePath()) ==
            true);
    QVERIFY(lib.referenceCount(row.libraryEntry) == 2);
    QVERIFY(write(zip, "user changes"));
    QCOMPARE(read(cached->path), bytes);
    QVERIFY(one.change(row, Action::Toggle));
    QVERIFY(!one.change(row, Action::Remove));
    QVERIFY(!a.exists("resourcepacks/resource.zip"));
    QVERIFY(a.exists("zml/disabled-resources/resourcepacks/resource.zip"));
    list = one.list(pack);
    QVERIFY(list && list->size() == 1 && !list->first().enabled);
    QVERIFY(!one.install(pack, ref, file));
    QVERIFY(one.change(list->first(), Action::Remove));
    QVERIFY(lib.referenceCount(row.libraryEntry) == 1);
    QCOMPARE(read(cached->path), bytes);
    QVERIFY(two.change(two.list(pack)->first(), Action::Remove));
    QVERIFY(!base.exists(".modlib/" + row.libraryEntry));
    file.hashes["sha1"] = QString(40, '0');
    QVERIFY(write(zip, bytes));
    QVERIFY(!one.install(pack, ref, file, zip));
    file.urls.clear();
    QVERIFY(!one.install(pack, ref, file));
    QVERIFY(one.list(pack)->isEmpty());
    for (const auto &bad :
         {archiveFiles({{"../level.dat", "bad"}}), archiveFiles({{"level.dat", "bad"}, {"LEVEL.DAT", "other"}}),
          archiveFiles({{"level.dat", ""}}),
          archiveFiles({{"first/level.dat", "world"}, {"second/level.dat", "world"}}),
          archiveFiles({{"level.dat", "world"}, {"region/aux.dat", "bad"}}), QByteArray("not zip")}) {
        QVERIFY(!bad.isEmpty());
        QVERIFY(write(zip, bad));
        QVERIFY(!one.importLocal(map, zip));
        QVERIFY(!a.exists("saves/地图"));
        QVERIFY(!a.exists("level.dat"));
        QVERIFY(!a.exists("zml/map-archives/地图/resource.zip"));
    }
    QVERIFY(write(zip, packZip(Kind::World)));
    QVERIFY(one.importLocal(map, zip));
    QVERIFY(two.importLocal(map, zip));
    QVERIFY(!one.importLocal(map, zip));
    QCOMPARE(InstanceResources::worlds(a), QStringList{"地图"});
    QCOMPARE(read(a.filePath("saves/地图/region/r.mca")), "region");
    QVERIFY(!a.exists("saves/地图/Notes.txt"));
    QVERIFY(write(a.filePath("saves/地图/level.dat"), "new progress"));
    QCOMPARE(read(b.filePath("saves/地图/level.dat")), "initial");
    const auto save = one.list(map)->first();
    QCOMPARE(save.archive, "resource.zip");
    QVERIFY(lib.referenceCount(save.libraryEntry) == 2);
    QVERIFY(one.change(save, Action::Remove));
    QCOMPARE(read(a.filePath("saves/地图/level.dat")), "new progress");
    QVERIFY(lib.referenceCount(save.libraryEntry) == 1);
    QVERIFY(!one.change(one.list(map)->first(), Action::Remove));
    QVERIFY(QDir().rename(b.filePath("saves/地图"), b.filePath("saves/改名")));
    const auto moved = two.list(map);
    QVERIFY(moved && moved->size() == 2);
    const auto leftover = moved->last();
    QVERIFY(leftover.cacheOnly() && leftover.name == "地图");
    QVERIFY(!two.change(leftover, Action::Toggle));
    QVERIFY(two.change(leftover, Action::Remove));
    QVERIFY(!two.change(leftover, Action::Remove));
    QCOMPARE(read(b.filePath("saves/改名/level.dat")), "initial");
    QVERIFY(!base.exists(".modlib/" + save.libraryEntry));
    QVERIFY(two.importLocal(map, zip));
    QCOMPARE(read(b.filePath("saves/地图/level.dat")), "initial");
    QVERIFY(write(zip, packZip(Kind::DataPack)));
    QVERIFY(!one.importLocal({Kind::DataPack}, zip));
    QVERIFY(one.importLocal(data, zip));
    QVERIFY(a.exists("saves/地图/datapacks/resource.zip"));
    QVERIFY(one.change(one.list(data)->first(), Action::Toggle));
    QVERIFY(one.change(one.list(map)->first(), Action::Toggle));
    QVERIFY(InstanceResources::worlds(a).isEmpty());
    QVERIFY(!one.importLocal(data, zip));
    QVERIFY(!one.importLocal(map, zip));
    QVERIFY(a.exists("zml/disabled-resources/saves/地图/zml/disabled-datapacks/resource.zip"));
    QVERIFY(one.change(one.list(map)->first(), Action::Toggle));
    QVERIFY(one.change(one.list(data)->first(), Action::Toggle));
    QVERIFY(a.exists("saves/地图/datapacks/resource.zip"));
    QVERIFY(write(zip, packZip(Kind::ShaderPack)));
    QVERIFY(one.importLocal(shader, zip));
    QCOMPARE(read(a.filePath("shaderpacks/resource.zip")), packZip(Kind::ShaderPack));
    QVERIFY(write(a.filePath("resourcepacks/Folder/pack.mcmeta"), "{}"));
    const auto folder = one.list(pack)->first();
    QVERIFY(folder.directory && !one.change(folder, Action::Remove));
    QVERIFY(one.change(folder, Action::Toggle));
    QVERIFY(a.exists("zml/disabled-resources/resourcepacks/Folder/pack.mcmeta"));
    QVERIFY(write(a.filePath("resourcepacks/old.zip"), "old"));
    const auto old = one.list(pack)->first();
    QCOMPARE(old.name, "old.zip");
    QVERIFY(write(old.path, "changed"));
    QVERIFY(!one.change(old, Action::Remove));
    QCOMPARE(read(old.path), "changed");
#ifdef Q_OS_UNIX
    const QDir outside(temp.filePath("outside"));
    QVERIFY(outside.mkpath("."));
    QVERIFY(QFile::link(outside.path(), b.filePath("shaderpacks")));
    QVERIFY(!two.importLocal(shader, zip));
    QVERIFY(outside.isEmpty());
    QVERIFY(QFile::link(outside.path(), a.filePath("saves/Link")));
    QVERIFY(!one.importLocal({Kind::DataPack, "Link"}, zip));
    QVERIFY(!InstanceResources::worlds(a).contains("Link"));
#endif
}

inline bool capture(QWidget &widget, const QString &name) {
    const auto dir = qEnvironmentVariable("ZML_RESOURCE_SCREENSHOTS");
    return dir.isEmpty() || widget.grab().save(QDir(dir).filePath(name + ".png"));
}

inline InstanceResourcesWidget *resourceTab(QTabWidget *tabs, ResourceKind kind) {
    for (int i = 0; tabs && i < tabs->count(); ++i)
        if (auto *page = qobject_cast<InstanceResourcesWidget *>(tabs->widget(i));
            page && page->resourceKind() == kind)
            return page;
    return nullptr;
}

inline void resourceCards(AppContext &context, DotMinecraft &root, const QDir &temp) {
    using Kind = ResourceKind;
    QDir game(root.dotMinecraftDirectory.filePath("versions/child"));
    QVERIFY(root.selectInstance("child"));
    auto icon = [](QColor sky, QColor ground) {
        QImage image(64, 64, QImage::Format_ARGB32);
        image.fill(sky);
        QPainter p(&image);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#fff1ac"));
        p.drawEllipse(QPoint(46, 16), 8, 8);
        p.setBrush(ground.lighter(145));
        p.drawPolygon(QPolygon{{0, 42}, {17, 19}, {54, 57}, {0, 64}});
        p.setBrush(ground);
        p.drawPolygon(QPolygon{{0, 55}, {43, 29}, {64, 44}, {64, 64}, {0, 64}});
        p.end();
        QBuffer buffer;
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
        return buffer.data();
    };
    const auto day = icon(QColor("#87d2ef"), QColor("#246856"));
    const auto dusk = icon(QColor("#ffb16c"), QColor("#4c355e"));
    const auto pack = QByteArray(R"({"pack":{"pack_format":16,"description":"Demo"}})");
    const auto folder = game.filePath("resourcepacks/山间暮色");
    QVERIFY(write(folder + "/pack.mcmeta", pack));
    QVERIFY(write(folder + "/pack.png", dusk));
    QVERIFY(write(game.filePath("resourcepacks/Alpine.zip"),
                  archiveFiles({{"pack.mcmeta", pack}, {"pack.png", day}, {"assets/test/file", "sample"}})));
    QVERIFY(write(game.filePath("resourcepacks/Canvas.zip"), packZip(Kind::ResourcePack)));
    QVERIFY(write(game.filePath("zml/disabled-resources/resourcepacks/自定义字体.zip"),
                  archiveFiles({{"pack.mcmeta", pack}, {"pack.png", "broken"}})));

    LaunchDownloads downloads;
    GameInstaller service(downloads, nullptr, false);
    service.completedManifests.set();
    TabManager tabs;
    context.settings.checkLauncherUpdates = false;
    registerLauncherPages(tabs, context, downloads, service);
    MainWindow window(tabs);
    window.resize(1200, 800);
    window.show();
    auto *sub = window.findChild<QTabWidget *>("resourceManagementTabs");
    tabs.selectTab(sub);
    auto *widget = resourceTab(sub, Kind::ResourcePack);
    QVERIFY(widget && sub);
    sub->setCurrentWidget(widget);
    auto *view = widget->findChild<QTableWidget *>("instanceResourcesTable");
    auto *search = widget->findChild<QLineEdit *>("instanceResourceSearch");
    auto *order = widget->findChild<QToolButton *>("instanceResourceOrder");
    auto *refresh = widget->findChild<QPushButton *>("instanceResourceRefresh");
    QVERIFY(view && search && order && refresh);
    QTRY_COMPARE(view->rowCount(), 4);
    QVERIFY(view->horizontalHeader()->isHidden() && view->isColumnHidden(1));
    auto colorAt = [&](const QString &name) {
        const auto items = view->findItems(name, Qt::MatchExactly);
        if (items.isEmpty()) return QColor();
        view->scrollToItem(items.first());
        const auto row = view->visualItemRect(items.first());
        const auto grab = view->viewport()->grab();
        return grab.toImage().pixelColor(QPoint(row.left() + 35, row.center().y() + 12) * grab.devicePixelRatio());
    };
    QTRY_COMPARE(colorAt("Alpine.zip"), QColor("#246856"));
    QTRY_COMPARE(colorAt("山间暮色"), QColor("#4c355e"));
    QVERIFY(capture(window, "resource-cards"));
    QVERIFY(write(folder + "/pack.png", day));
    refresh->click();
    QTRY_VERIFY(refresh->isEnabled());
    QTRY_COMPARE(colorAt("山间暮色"), QColor("#246856"));
    order->click();
    search->setText("canvas");
    QCOMPARE(view->rowCount(), 1);
    const auto rect = view->visualItemRect(view->item(0, 0));
    QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, {rect.right() - 32, rect.center().y() - 9});
    QTRY_VERIFY(refresh->isEnabled());
    QVERIFY(game.exists("zml/disabled-resources/resourcepacks/Canvas.zip"));
    QVERIFY(game.exists("resourcepacks/Alpine.zip"));
    search->clear();

    const InstanceResources manager(game, root.modLibrary());
    QVERIFY(write(game.filePath("shaderpacks/Clouds/shaders/icon.png"), dusk));
    const auto shaders = manager.list({Kind::ShaderPack});
    QVERIFY(shaders && shaders->size() == 1);
    QCOMPARE(manager.icons(shaders->first()), QList<QByteArray>{dusk});
    const auto zip = temp.filePath("demo.zip");
    QVERIFY(write(zip, archiveFiles({{"Demo/icon.png", day}, {"Demo/level.dat", "world"}})));
    QVERIFY(manager.importLocal({Kind::World, "Demo"}, zip));
    QVERIFY(write(game.filePath("saves/Demo/icon.png"), dusk));
    QVERIFY(write(game.filePath("saves/Demo/datapacks/Test/pack.mcmeta"), pack));
    QVERIFY(write(game.filePath("saves/Demo/datapacks/Test/pack.png"), day));
    const auto data = manager.list({Kind::DataPack, "Demo"});
    QVERIFY(data && data->size() == 1);
    QCOMPARE(manager.icons(data->first()), QList<QByteArray>{day});
    auto worlds = manager.list({Kind::World});
    QVERIFY(worlds && worlds->size() == 1);
    QCOMPARE(manager.icons(worlds->first()), QList<QByteArray>{dusk});
    QVERIFY(game.rename("saves/Demo", "moved"));
    worlds = manager.list({Kind::World});
    QVERIFY(worlds && worlds->size() == 1 && worlds->first().cacheOnly());
    QCOMPARE(manager.icons(worlds->first()), QList<QByteArray>{day});
    widget = resourceTab(sub, Kind::World);
    QVERIFY(widget);
    sub->setCurrentWidget(widget);
    refresh = widget->findChild<QPushButton *>("instanceResourceRefresh");
    view = widget->findChild<QTableWidget *>("instanceResourcesTable");
    QVERIFY(refresh && view);
    QTRY_VERIFY(refresh->isEnabled());
    QCOMPARE(view->rowCount(), 1);
    QTRY_COMPARE(colorAt("Demo"), QColor("#246856"));
    QVERIFY(!view->item(0, 1)->data(Qt::CheckStateRole).isValid());
    view->selectRow(0);
    QVERIFY(!widget->findChild<QPushButton *>("instanceResourceToggle")->isEnabled());
    QVERIFY(widget->findChild<QPushButton *>("instanceResourceRemove")->isEnabled());
    auto *backup = widget->findChild<QPushButton *>("instanceResourceBackup");
    QVERIFY(backup && backup->isVisible() && !backup->isEnabled());
    QVERIFY(game.rename("moved", "saves/Demo"));
    refresh->click();
    QTRY_VERIFY(refresh->isEnabled());
    view->selectRow(0);
    QVERIFY(backup->isEnabled());
    QTest::mouseClick(backup, Qt::LeftButton);
    QVERIFY(!backup->isEnabled());
    QTRY_VERIFY(refresh->isEnabled());
    QCOMPARE(view->rowCount(), 2);
    const auto copies = view->findItems("Demo_", Qt::MatchStartsWith);
    QCOMPARE(copies.size(), 1);
    const auto copy = copies.first()->text();
    const auto row = copies.first()->row();
    QCOMPARE(view->item(row, 1)->checkState(), Qt::Unchecked);
    QCOMPARE(read(game.filePath("zml/disabled-resources/saves/" + copy + "/datapacks/Test/pack.mcmeta")), pack);
    QVERIFY(!game.exists("saves/" + copy));
    QVERIFY(!game.exists("zml/map-archives/" + copy));
    QCOMPARE(read(game.filePath("saves/Demo/level.dat")), "world");
    QVERIFY(capture(window, "world-backup"));
    view->selectRow(row);
    widget->findChild<QPushButton *>("instanceResourceToggle")->click();
    QTRY_VERIFY(refresh->isEnabled());
    QCOMPARE(read(game.filePath("saves/" + copy + "/level.dat")), "world");
    QVERIFY(game.exists("saves/Demo/level.dat"));
}

inline void modpackSearch(AppContext &context, const QDir &game, const QJsonObject &metadata) {
    MockApi api;
    QVERIFY(api.listen(QHostAddress::LocalHost));
    ModrinthSource::setFixturePort(api.serverPort());
    CurseForgeSource::setFixturePort(api.serverPort());
    QVERIFY(CurseForgeSource::setSessionKey("mock-token"));
    auto reset = qScopeGuard([] {
        ModrinthSource::setFixturePort(0);
        CurseForgeSource::setFixturePort(0);
        CurseForgeSource::setSessionKey({});
    });
    const QDir base(game.filePath("versions/[Managed]base"));
    QVERIFY(write(base.filePath("[Managed]base.json"), QJsonDocument(metadata).toJson()));
    QVERIFY(write(base.filePath("[Managed]base.jar"), read(game.filePath("versions/base/base.jar"))));
    QVERIFY(write(base.filePath("zml/version.json"), R"({"managed":true,"minecraftVersion":"base"})"));
    // 归档文件名可以合法，清单中的包名仍可能包含不能用于实例目录的字符。
    const auto pack = archiveFiles({
        {"modrinth.index.json", R"({"formatVersion":1,"game":"minecraft","name":"ATM : All Tech Mods 3.0.2","versionId":"3.0.2","dependencies":{"minecraft":"base"},"files":[]})"},
        {"overrides/config/sky.txt", "clouds"}});
    const QString suggested = "ATM - All Tech Mods 3.0.2";
    QVERIFY(write(game.filePath("zml/instanceNodes.json"), R"([{"parent":"","child":"_NUL.txt"}])"));
    const QString url = "https://cdn.modrinth.com/data/sky/versions/r1/sky.mrpack";
    auto curseProject = MockApi::project(4471);
    auto curseManifest = manifest();
    curseManifest["name"] = "NUL.txt";
    curseManifest["files"] = QJsonArray{};
    const auto zip = archiveFiles({{"manifest.json", QJsonDocument(curseManifest).toJson()}});
    auto curseFile = MockApi::file("sky.zip", zip, "1.21.1");
    api.respond = [&](const MockApi::Request &req) {
        const auto path = req.url.path();
        if (path.startsWith("/v1/"))
            return MockApi::curse(req, curseProject, curseFile);
        const QJsonObject project{{"project_id", "sky"}, {"id", "sky"}, {"project_type", "modpack"},
                                  {"title", "Sky Islands"}, {"description", "Explore floating islands."}};
        if (path.endsWith("/search"))
            return QJsonDocument(QJsonObject{{"hits", QJsonArray{project}}, {"total_hits", 1}});
        if (!path.endsWith("/version"))
            return QJsonDocument(project);
        QJsonObject file{{"filename", "sky.mrpack"}, {"url", url}, {"size", pack.size()},
                         {"hashes", descriptor(pack)}};
        auto extra = file;
        extra["filename"] = "server.zip";
        extra["primary"] = true;
        auto unsafe = file;
        unsafe["filename"] = "../escape.mrpack";
        QJsonObject release{{"id", "r1"}, {"project_id", "sky"}, {"version_number", "1.0"},
                            {"version_type", "release"}, {"game_versions", QJsonArray{"base"}},
                            {"files", QJsonArray{extra, unsafe, file}}};
        auto beta = release;
        beta["id"] = "r2";
        beta["version_type"] = "beta";
        beta["version_number"] = "2.0";
        beta["files"] = QJsonArray{extra};
        return QJsonDocument(QJsonArray{release, beta});
    };

    // 资源页首次打开时尚无可用实例，首页已加载游戏目录。
    context.minecraftDirs.first().instances.clear();
    context.settings.checkLauncherUpdates = false;
    LaunchDownloads downloads;
    GameInstaller installer(downloads, nullptr, false);
    installer.completedManifests.set();
    TabManager tabs;
    auto *home = registerLauncherPages(tabs, context, downloads, installer);
    MainWindow window(tabs);
    window.resize(1100, 720);
    window.show();
    auto *store = window.findChild<ResourceDownloadPage *>();
    auto *manager = home->instancePanel();
    QVERIFY(store && manager);
    tabs.selectTab(store);
    auto *kind = store->findChild<QComboBox *>("resourceKindPicker");
    auto *source = store->findChild<QComboBox *>("resourceSourcePicker");
    auto *picker = store->findChild<QComboBox *>("resourceInstancePicker");
    auto *keyword = store->findChild<QLineEdit *>("resourceKeyword");
    auto *version = store->findChild<QLineEdit *>("modpackMinecraftVersion");
    auto *loader = store->findChild<QComboBox *>("modpackLoader");
    auto *search = store->findChild<QPushButton *>("resourceSearch");
    auto *projects = store->findChild<QListWidget *>("resourceProjects");
    auto *versions = store->findChild<QListWidget *>("resourceVersions");
    auto *files = store->findChild<QComboBox *>("resourceFiles");
    auto *install = store->findChild<QPushButton *>("installResource");
    auto *status = store->findChild<QLabel *>("resourceStatus");
    QVERIFY(kind && source && picker && keyword && version && loader && search && projects && versions && files && install && status);
    QVERIFY(!picker->isEnabled());
    kind->setCurrentIndex(kind->findData(int(ResourceKind::Modpack)));
    QVERIFY(!picker->isVisible() && version->isVisible() && loader->isVisible());
    QVERIFY(!store->findChild<QCheckBox *>("confirmModDependencies")->isVisible());
    QVERIFY(!install->isEnabled() && install->text().contains("导入"));
    keyword->setText("sky");
    QTest::keyClick(keyword, Qt::Key_Return);
    QTRY_COMPARE(projects->count(), 1);
    const QUrlQuery query(api.received.last().url);
    QCOMPARE(query.queryItemValue("query"), "sky");
    QCOMPARE(query.queryItemValue("facets", QUrl::FullyDecoded), R"([["project_type:modpack"]])");
    projects->setCurrentRow(0);
    QTRY_COMPARE(versions->count(), 2);
    QCOMPARE(files->count(), 1);
    QCOMPARE(files->currentText(), "sky.mrpack");
    QVERIFY(install->isEnabled());
    QVERIFY(store->findChild<QPlainTextEdit *>("resourceDetails")->toPlainText().contains("modrinth.com/modpack/sky"));
    QVERIFY(capture(window, "modpack"));
    versions->setCurrentRow(1);
    QVERIFY(!install->isEnabled() && !files->count());
    versions->setCurrentRow(0);
    QSignalSpy changed(manager, &InstanceManagementPage::instancesChanged);
    auto *progress = manager->findChild<QLabel *>("instanceManagementStatus");
    const QDir target(game.filePath("instances/" + suggested));
    downloads.responses[url] = QByteArray(pack.size(), 'x');
    install->click();
    QTRY_VERIFY(manager->isVisible() && !manager->hasActiveWork());
    QVERIFY(progress->text().contains("校验") && !target.exists());
    QCOMPARE(downloads.requests, QStringList{url});
    QCOMPARE(downloads.tasks().first()->category(), DownloadTask::Category::Resource);
    QTRY_VERIFY(!QDir(downloads.tasks().first()->directory()).exists());

    QTimer answer;
    QStringList confirmations;
    QObject::connect(&answer, &QTimer::timeout, &window, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto *input = dialog->findChild<QLineEdit *>("importPackInstanceName");
        if (!input) return dialog->reject();
        const auto close = qScopeGuard([dialog] { if (dialog->isVisible()) dialog->reject(); });
        confirmations << input->text();
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        auto *error = dialog->findChild<QLabel *>("importPackNameError");
        QVERIFY(buttons && error);
        QVERIFY(!dialog->findChild<QCheckBox *>());
        auto *confirm = buttons->button(QDialogButtonBox::Ok);
        QVERIFY(confirm);
        if (confirmations.size() == 2) {
            // CurseForge 建议名称与已有分组冲突，首次显示时就要提示。
            QCOMPARE(input->text(), "_NUL.txt");
            QVERIFY(!confirm->isEnabled() && error->isVisible() && error->text().contains("分组"));
            return;
        }
        QCOMPARE(input->text(), suggested);
        QVERIFY(confirm->isEnabled() && !error->isVisible());
        for (const auto &invalid : QStringList{"   ", ".", "..", ".hidden", "end.", "CON.txt",
                                              "a/b", "a\\b", "x:y", "a*?", "a\"<>|", QString(86, u'界'),
                                              "child", "[Managed]base", "_NUL.txt"}) {
            input->setText(invalid);
            QVERIFY2(!confirm->isEnabled() && error->isVisible() && !error->text().isEmpty(), qPrintable(invalid));
        }
        QTest::keyClick(input, Qt::Key_Return);
        QVERIFY(dialog->isVisible());
        input->setText("新实例");
        QVERIFY(confirm->isEnabled() && !error->isVisible());
        QVERIFY(game.mkpath("instances/新实例"));
        confirm->click();
        QVERIFY(dialog->isVisible() && !confirm->isEnabled() && error->isVisible());
        input->setText(suggested);
        QVERIFY(confirm->isEnabled() && error->text().isEmpty());
        confirm->click();
    });
    answer.start(10);
    downloads.responses[url] = pack;
    tabs.selectTab(store);
    install->click();
    QTRY_VERIFY(!manager->hasActiveWork());
    QCOMPARE(confirmations, QStringList{suggested});
    QVERIFY2(changed.size() == 1, qPrintable(progress->text()));
    QCOMPARE(read(target.filePath("config/sky.txt")), "clouds");
    const auto saved = QJsonDocument::fromJson(read(target.filePath("zml/modpack.json"))).object();
    QCOMPARE(saved["name"].toString(), "ATM : All Tech Mods 3.0.2");
    QCOMPARE(DotMinecraft::open(game, context)->selectedInstance, suggested);
    QVERIFY(!game.exists("versions/child/config/sky.txt"));
    tabs.selectTab(store);
    QCOMPARE(versions->count(), 2);
    version->setText("1.21.1");
    QCOMPARE(projects->count(), 0);
    loader->setCurrentIndex(loader->findData("quilt"));
    source->setCurrentIndex(source->findData("curseforge"));
    search->click();
    QTRY_COMPARE(projects->count(), 1);
    const QUrlQuery params(api.received.last().url);
    QCOMPARE(params.queryItemValue("classId"), "4471");
    QCOMPARE(params.queryItemValue("gameVersion"), "1.21.1");
    QCOMPARE(params.queryItemValue("modLoaderType"), "5");
    projects->setCurrentRow(0);
    QTRY_VERIFY(install->isEnabled());
    QCOMPARE(files->currentText(), "sky.zip");
    curseProject["allowModDistribution"] = false;
    install->click();
    QTRY_VERIFY(!store->hasActiveWork());
    QVERIFY(status->text().contains("分发") && store->isVisible());
    QCOMPARE(downloads.requests.size(), 2);
    curseProject["allowModDistribution"] = true;
    downloads.responses[curseFile["downloadUrl"].toString()] = zip;
    install->click();
    QTRY_COMPARE(confirmations.size(), 2);
    QCOMPARE(confirmations.last(), "_NUL.txt");
    QTRY_VERIFY(!manager->hasActiveWork());
    QCOMPARE(changed.size(), 1);
    QVERIFY(!game.exists("instances/_NUL.txt"));
    tabs.selectTab(store);
    kind->setCurrentIndex(kind->findData(int(ResourceKind::Mod)));
    QVERIFY(picker->isVisible() && !version->isVisible() && !loader->isVisible());
    QVERIFY(!projects->count() && !install->isEnabled());
}

inline void resourcePage(AppContext &context, DotMinecraft &root, const QDir &temp) {
    using Kind = ResourceKind;
    const QDir game(root.dotMinecraftDirectory.filePath("versions/child"));
    QVERIFY(root.selectInstance("child"));
    QVERIFY(write(game.filePath("saves/World/level.dat"), "test"));
    QVERIFY(write(game.filePath("saves/Other/level.dat"), "other"));
    MockApi api;
    QVERIFY(api.listen(QHostAddress::LocalHost));
    CurseForgeSource::setFixturePort(api.serverPort());
    CurseForgeSource::setSessionKey({});
    const auto original = ModrinthSource::defaultMirror();
    auto reset = qScopeGuard([&] {
        CurseForgeSource::setSessionKey({});
        CurseForgeSource::setFixturePort(0);
        ModrinthSource::setDefaultMirror(original);
    });
    const QUrl mirror(QString("http://127.0.0.1:%1/v2/").arg(api.serverPort()));
    QVERIFY(ModrinthSource::setDefaultMirror({"fixture", "fixture", mirror, {}, false}));
    LaunchDownloads downloads;
    QJsonObject project = MockApi::project(17);
    const auto world = packZip(Kind::World);
    auto artifact = MockApi::file("map.zip", world, "base");
    const auto worldUrl = artifact["downloadUrl"].toString();
    const auto pack = packZip(Kind::DataPack);
    const QString packUrl = "https://cdn.modrinth.com/data/fixture/files/pack.zip";
    downloads.responses[packUrl] = pack;
    downloads.responses[worldUrl] = world;
    api.respond = [&](const MockApi::Request &request) {
        const auto path = request.url.path();
        if (path.startsWith("/v1/"))
            return MockApi::curse(request, project, artifact);
        if (path.endsWith("/search"))
            return QJsonDocument(QJsonObject{
                {"hits",
                 QJsonArray{QJsonObject{{"project_id", "proj"}, {"title", "世界扩展"}, {"description", "Demo"}}}},
                {"total_hits", 1}});
        if (!path.endsWith("/version"))
            return QJsonDocument(QJsonObject{{"id", "proj"}, {"title", "世界扩展"}});
        const QJsonObject file{{"filename", "pack.zip"},
                               {"url", packUrl},
                               {"size", pack.size()},
                               {"hashes", descriptor(pack)},
                               {"primary", true}};
        auto jar = file;
        jar["filename"] = "unwanted.jar";
        return QJsonDocument(QJsonArray{QJsonObject{{"id", "v1"},
                                                    {"project_id", "proj"},
                                                    {"version_number", "1.0"},
                                                    {"version_type", "release"},
                                                    {"game_versions", QJsonArray{"base"}},
                                                    {"loaders", QJsonArray{"datapack"}},
                                                    {"files", QJsonArray{jar, file}},
                                                    {"dependencies", QJsonArray{}}}});
    };
    GameInstaller service(downloads, nullptr, false);
    service.completedManifests.set();
    TabManager tabs;
    tabs.createTab("首页", new QWidget);
    auto *page = new InstanceManagementPage(context, service);
    tabs.createTab("实例管理", page);
    int tasks = 0;
    auto *store = new ResourceDownloadPage(context, downloads, [&](DownloadTaskPtr) { ++tasks; });
    tabs.createTab("资源下载", store);
    QObject::connect(page, &InstanceManagementPage::downloadResourcesRequested, store,
                     [&](const QString &dir, Kind kind, const QString &name) {
                         if (store->selectResource(dir, kind, name))
                             tabs.selectTab(store);
                     });
    QObject::connect(store, &ResourceDownloadPage::resourcesChanged, page, &InstanceManagementPage::refreshResources);
    QSignalSpy installed(store, &ResourceDownloadPage::resourcesChanged);
    MainWindow window(tabs);
    window.show();
    tabs.selectTab(page);
    auto *sub = page->findChild<QTabWidget *>("managementTabs");
    auto *widget = resourceTab(sub, Kind::ResourcePack);
    QVERIFY(widget);
    auto *list = widget->findChild<QTableWidget *>("instanceResourcesTable");
    auto *toggle = widget->findChild<QPushButton *>("instanceResourceToggle");
    auto *remove = widget->findChild<QPushButton *>("instanceResourceRemove");
    auto *reload = widget->findChild<QPushButton *>("instanceResourceRefresh");
    QVERIFY(sub && widget && list && toggle && remove && reload);
    QTest::mouseClick(sub->tabBar(), Qt::LeftButton, {}, sub->tabBar()->tabRect(sub->indexOf(widget)).center());
    QTRY_VERIFY(widget->isVisible() && reload->isEnabled());
    const auto local = temp.filePath("local.zip");
    QVERIFY(write(local, packZip(Kind::ResourcePack)));
    auto *importButton = widget->findChild<QPushButton *>("instanceResourceImport");
    QVERIFY(importButton && importButton->isEnabled());
    chooseFile(*widget, local);
    QTest::mouseClick(importButton, Qt::LeftButton);
    QTRY_COMPARE(list->rowCount(), 1);
    QCOMPARE(list->item(0, 0)->text(), "local.zip");
    QCOMPARE(list->item(0, 2)->text(), "共享资源库中的 ZIP");
    list->selectRow(0);
    QVERIFY(toggle->isEnabled());
    QTest::mouseClick(toggle, Qt::LeftButton);
    QTRY_VERIFY(reload->isEnabled());
    QCOMPARE(list->item(0, 1)->text(), "已禁用");
    QVERIFY(game.exists("zml/disabled-resources/resourcepacks/local.zip"));
    list->selectRow(0);
    QTest::mouseClick(toggle, Qt::LeftButton);
    QTRY_VERIFY(reload->isEnabled());
    QCOMPARE(list->item(0, 1)->text(), "已启用");
    QVERIFY(game.exists("resourcepacks/local.zip"));
    auto answer = [](QMessageBox::StandardButton choice) {
        QTimer::singleShot(0, [choice] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                box->button(choice)->click();
        });
    };
    list->selectRow(0);
    answer(QMessageBox::Cancel);
    QTest::mouseClick(remove, Qt::LeftButton);
    QVERIFY(game.exists("resourcepacks/local.zip"));
    answer(QMessageBox::Yes);
    QTest::mouseClick(remove, Qt::LeftButton);
    QTRY_COMPARE(list->rowCount(), 0);
    QVERIFY(!game.exists("resourcepacks/local.zip"));
    widget = resourceTab(sub, Kind::DataPack);
    QVERIFY(widget);
    sub->setCurrentWidget(widget);
    auto *managerWorld = widget->findChild<QComboBox *>("instanceResourceWorld");
    auto *download = widget->findChild<QPushButton *>("instanceResourceDownload");
    list = widget->findChild<QTableWidget *>("instanceResourcesTable");
    QVERIFY(managerWorld && managerWorld->isVisible() && download && list);
    QCOMPARE(managerWorld->currentIndex(), -1);
    QVERIFY(!download->isEnabled());
    managerWorld->setCurrentText("World");
    QTRY_VERIFY(download->isEnabled());
    QTest::mouseClick(download, Qt::LeftButton);
    QTRY_VERIFY(store->isVisible());
    auto *picker = store->findChild<QComboBox *>("resourceInstancePicker");
    auto *source = store->findChild<QComboBox *>("resourceSourcePicker");
    auto *kind = store->findChild<QComboBox *>("resourceKindPicker");
    auto *target = store->findChild<QComboBox *>("resourceWorldPicker");
    auto *files = store->findChild<QComboBox *>("resourceFiles");
    auto *queries = store->findChild<QListWidget *>("resourceProjects");
    auto *search = store->findChild<QPushButton *>("resourceSearch");
    auto *install = store->findChild<QPushButton *>("installResource");
    auto *status = store->findChild<QLabel *>("resourceStatus");
    QVERIFY(picker && source && kind && target && files && queries && search && install && status);
    QVERIFY(picker->currentText().startsWith("child"));
    QCOMPARE(kind->currentData().toInt(), int(Kind::DataPack));
    QCOMPARE(target->currentText(), "World");
    QCOMPARE(source->currentData().toString(), "modrinth");
    auto query = [&] {
        QTest::mouseClick(search, Qt::LeftButton);
        QTRY_VERIFY(search->isEnabled());
        QVERIFY2(queries->count() == 1, qPrintable(status->text()));
        QTest::mouseClick(queries->viewport(), Qt::LeftButton, {}, queries->visualItemRect(queries->item(0)).center());
        QTRY_VERIFY(search->isEnabled());
    };
    query();
    QVERIFY2(install->isEnabled(), qPrintable(status->text()));
    QCOMPARE(files->count(), 1);
    QCOMPARE(files->currentText(), "pack.zip");
    QVERIFY(!store->findChild<QPlainTextEdit *>("resourceDetails")->toPlainText().contains("unwanted.jar"));
    QVERIFY(capture(window, "download"));
    target->setCurrentIndex(-1);
    QVERIFY(!install->isEnabled());
    target->setCurrentText("World");
    downloads.delay = 150;
    QTest::mouseClick(install, Qt::LeftButton);
    QTRY_VERIFY(tasks == 1);
    QVERIFY(!InstanceModLock::acquire(game));
    QVERIFY(!store->selectInstance(game.path()));
    QTRY_VERIFY(search->isEnabled());
    QVERIFY2(installed.size() == 1, qPrintable(status->text()));
    QCOMPARE(installed.first().first().toString(), game.absolutePath());
    QCOMPARE(read(game.filePath("saves/World/datapacks/pack.zip")), pack);
    QVERIFY(!game.exists("saves/Other/datapacks/pack.zip"));
    tabs.selectTab(page);
    QTRY_COMPARE(list->rowCount(), 1);
    QCOMPARE(list->item(0, 0)->text(), "pack.zip");
    list->selectRow(0);
    QVERIFY(capture(window, "manage"));

    widget = resourceTab(sub, Kind::World);
    QVERIFY(widget);
    sub->setCurrentWidget(widget);
    list = widget->findChild<QTableWidget *>("instanceResourcesTable");
    download = widget->findChild<QPushButton *>("instanceResourceDownload");
    remove = widget->findChild<QPushButton *>("instanceResourceRemove");
    reload = widget->findChild<QPushButton *>("instanceResourceRefresh");
    QVERIFY(list && download && remove && reload);
    QTRY_VERIFY(download->isEnabled());
    QTest::mouseClick(download, Qt::LeftButton);
    QTRY_VERIFY(store->isVisible());
    QCOMPARE(source->currentData().toString(), "curseforge");
    QVERIFY(!source->isEnabled());
    QVERIFY(status->text().contains("镜像源") && status->text().contains("API 密钥"));
    auto *settings = store->findChild<QPushButton *>("openMirrorSettings");
    QVERIFY(settings);
    SettingsPage mirrors;
    QVERIFY(mirrors.registerPage(MirrorSettingsSection::page(context.launcherProfileDir, [] { return true; })));
    QSignalSpy requested(store, &ResourceDownloadPage::mirrorSettingsRequested);
    QTest::mouseClick(settings, Qt::LeftButton);
    QCOMPARE(requested.size(), 1);
    QCOMPARE(requested.first().first().toString(), "curseforge");
    mirrors.show();
    auto *section = mirrors.findChild<MirrorSettingsSection *>();
    QVERIFY(section);
    section->selectService(requested.first().first().toString());
    QObject::connect(section, &MirrorSettingsSection::sourceChanged, store, &ResourceDownloadPage::sourceChanged);
    auto *key = section->findChild<QLineEdit *>("downloadsSessionKey");
    QVERIFY(key && key->isVisible() && key->echoMode() == QLineEdit::Password && key->text().isEmpty());
    key->setText("mock-token");
    section->findChild<QPushButton *>("downloadsUseKey")->click();
    mirrors.hide();
    QVERIFY(CurseForgeSource::configured());
    project["allowModDistribution"] = false;
    query();
    QVERIFY(!install->isEnabled());
    QVERIFY2(status->text().contains("分发"), qPrintable(status->text()));
    project["allowModDistribution"] = true;
    query();
    QVERIFY2(install->isEnabled(), qPrintable(status->text()));
    QCOMPARE(files->currentText(), "map.zip");
    QVERIFY(capture(window, "world"));
    auto nameWorld = [](QString name) {
        QTimer::singleShot(0, [name] {
            if (auto *dlg = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
                dlg->setTextValue(name);
                dlg->accept();
            }
        });
    };
    project["allowModDistribution"] = false;
    nameWorld("Restricted");
    QTest::mouseClick(install, Qt::LeftButton);
    QTRY_VERIFY(search->isEnabled());
    QVERIFY2(status->text().contains("分发"), qPrintable(status->text()));
    QCOMPARE(tasks, 1);
    QVERIFY(!game.exists("saves/Restricted"));
    project["allowModDistribution"] = true;
    nameWorld("Other");
    QTest::mouseClick(install, Qt::LeftButton);
    QTRY_VERIFY(search->isEnabled());
    QCOMPARE(read(game.filePath("saves/Other/level.dat")), "other");
    QCOMPARE(tasks, 1);
    downloads.delay = 0;
    downloads.responses[worldUrl] = "wrong data";
    nameWorld("NewWorld");
    QTest::mouseClick(install, Qt::LeftButton);
    QTRY_VERIFY(search->isEnabled());
    QCOMPARE(tasks, 2);
    QCOMPARE(installed.size(), 1);
    QVERIFY(!game.exists("saves/NewWorld"));
    downloads.responses[worldUrl] = world;
    nameWorld("NewWorld");
    QTest::mouseClick(install, Qt::LeftButton);
    QTRY_VERIFY(search->isEnabled());
    QVERIFY2(installed.size() == 2, qPrintable(status->text()));
    QCOMPARE(tasks, 3);
    QCOMPARE(read(game.filePath("saves/NewWorld/level.dat")), "initial");
    QCOMPARE(read(game.filePath("zml/map-archives/NewWorld/map.zip")), world);
    tabs.selectTab(page);
    QTRY_COMPARE(list->rowCount(), 3);
    auto rows = list->findItems("NewWorld", Qt::MatchExactly);
    QCOMPARE(rows.size(), 1);
    list->selectRow(rows.first()->row());
    QVERIFY(remove->isEnabled());
    answer(QMessageBox::Yes);
    QTest::mouseClick(remove, Qt::LeftButton);
    QTRY_VERIFY(reload->isEnabled());
    QVERIFY(!game.exists("zml/map-archives/NewWorld/map.zip"));
    QCOMPARE(read(game.filePath("saves/NewWorld/level.dat")), "initial");
    tabs.selectTab(store);
    kind->setCurrentIndex(kind->findData(int(Kind::ShaderPack)));
    QVERIFY(source->isEnabled());
    project = MockApi::project(6552);
    const auto shader = packZip(Kind::ShaderPack);
    artifact = MockApi::file("shader.zip", shader, "base");
    const auto shaderUrl = artifact["downloadUrl"].toString();
    query();
    QVERIFY2(install->isEnabled(), qPrintable(status->text()));
    QTest::mouseClick(install, Qt::LeftButton);
    QTRY_VERIFY(search->isEnabled());
    QCOMPARE(tasks, 4);
    QVERIFY(!game.exists("shaderpacks/shader.zip"));
    QVERIFY(status->text().contains("下载失败"));
    downloads.responses[shaderUrl] = shader;
    QTest::mouseClick(install, Qt::LeftButton);
    QTRY_VERIFY(search->isEnabled());
    QCOMPARE(tasks, 5);
    QVERIFY2(installed.size() == 3, qPrintable(status->text()));
    QCOMPARE(read(game.filePath("shaderpacks/shader.zip")), shader);
    project = MockApi::project(12);
    const auto texture = packZip(Kind::ResourcePack);
    artifact = MockApi::file("texture.zip", texture, "base");
    downloads.responses[artifact["downloadUrl"].toString()] = texture;
    kind->setCurrentIndex(kind->findData(int(Kind::ResourcePack)));
    query();
    QVERIFY2(install->isEnabled(), qPrintable(status->text()));
    QTest::mouseClick(install, Qt::LeftButton);
    QTRY_VERIFY(search->isEnabled());
    QCOMPARE(tasks, 6);
    QVERIFY2(installed.size() == 4, qPrintable(status->text()));
    QCOMPARE(read(game.filePath("resourcepacks/texture.zip")), texture);
    const QDir offline(temp.filePath("other-instance"));
    QVERIFY(offline.mkpath("."));
    const auto secondZip = temp.filePath("texture.zip");
    QVERIFY(write(secondZip, texture));
    const InstanceResources manager(offline, root.modLibrary());
    QVERIFY(manager.importLocal({Kind::ResourcePack}, secondZip));
    QVERIFY(isSameFile(QFileInfo(game.filePath("resourcepacks/texture.zip")).filesystemFilePath(),
                       QFileInfo(offline.filePath("resourcepacks/texture.zip")).filesystemFilePath()) == true);
    QVERIFY(store->selectResource(root.dotMinecraftDirectory.filePath("versions/base"), Kind::ResourcePack));
    query();
    QTest::mouseClick(install, Qt::LeftButton);
    QTRY_VERIFY(search->isEnabled());
    QVERIFY2(installed.size() == 5, qPrintable(status->text()));
    QCOMPARE(tasks, 6);
    QCOMPARE(read(root.dotMinecraftDirectory.filePath("versions/base/resourcepacks/texture.zip")), texture);
    for (const auto &req : api.received)
        QCOMPARE(req.keyMatches, req.url.path().startsWith("/v1/"));
    for (const auto &url : downloads.requests)
        QVERIFY(!url.contains("mock-token"));
    section->findChild<QPushButton *>("downloadsClearKey")->click();
    QVERIFY(!CurseForgeSource::configured());
    QVERIFY(!install->isEnabled());
}

inline void curseModPage(AppContext &context, DotMinecraft &root) {
    const QDir game(root.dotMinecraftDirectory.filePath("versions/child"));
    QVERIFY(write(game.filePath("zml/version.json"), R"({"minecraftVersion":"base","quiltVersion":"0.28.1"})"));
    context.initializeInstances(root);
    context.minecraftDirs[0] = root;
    MockApi api;
    QVERIFY(api.listen(QHostAddress::LocalHost));
    CurseForgeSource::setFixturePort(api.serverPort());
    QVERIFY(CurseForgeSource::setSessionKey("mock-token"));
    auto reset = qScopeGuard([] {
        CurseForgeSource::setSessionKey({});
        CurseForgeSource::setFixturePort(0);
    });
    const auto jar = demoJar();
    auto project = MockApi::project();
    auto file = MockApi::file("demo.jar", jar, "base");
    api.respond = [&](const MockApi::Request &req) { return MockApi::curse(req, project, file); };
    LaunchDownloads downloads;
    downloads.responses[file["downloadUrl"].toString()] = jar;
    int tasks = 0;
    ResourceDownloadPage store(context, downloads, [&](DownloadTaskPtr) { ++tasks; });
    store.resize(1150, 700);
    store.show();
    QVERIFY(store.selectInstance(game.absolutePath()));
    auto *picker = store.findChild<QComboBox *>("resourceInstancePicker");
    QVERIFY2(picker->currentText().contains("Quilt"), qPrintable(picker->currentText()));
    auto *source = store.findChild<QComboBox *>("resourceSourcePicker");
    source->setCurrentIndex(source->findData("curseforge"));
    auto *search = store.findChild<QPushButton *>("resourceSearch");
    auto *install = store.findChild<QPushButton *>("installResource");
    auto *list = store.findChild<QListWidget *>("resourceProjects");
    auto *status = store.findChild<QLabel *>("resourceStatus");
    QSignalSpy changed(&store, &ResourceDownloadPage::modsChanged);
    QTest::mouseClick(search, Qt::LeftButton);
    QTRY_COMPARE(list->count(), 1);
    QCOMPARE(QUrlQuery(api.received.first().url).queryItemValue("modLoaderType"), "5");
    list->setCurrentRow(0);
    QTRY_VERIFY(search->isEnabled());
    QVERIFY2(install->isEnabled(), qPrintable(status->text()));
    QTest::mouseClick(install, Qt::LeftButton);
    QTRY_VERIFY(search->isEnabled());
    const auto details = store.findChild<QPlainTextEdit *>("resourceDetails")->toPlainText();
    QVERIFY2(changed.count() == 1, qPrintable(status->text() + details));
    QCOMPARE(tasks, 1);
    QCOMPARE(read(game.filePath("mods/demo.jar")), jar);
    const auto entries = QJsonDocument::fromJson(read(game.filePath("zml/mods.json"))).array();
    QCOMPARE(entries.size(), 1);
    QCOMPARE(entries.first().toObject()["sourceId"].toString(), "curseforge");
    QCOMPARE(entries.first().toObject()["projectId"].toString(), "81");
    QCOMPARE(entries.first().toObject()["releaseId"].toString(), "93");
    QVERIFY(!read(game.filePath("zml/mods.json")).contains("mock-token"));
}

} // namespace ResourceScenarios
