#include "Gui/CurseForgeSettings.hpp"
#include "Scene.hpp"
#include <QComboBox>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>

using namespace cfTest;

class ModTests : public QObject {
  Q_OBJECT
private slots:
  void sourceAndSettings() {
    Scene f;
    f.addFile(11, 101, "old.jar");
    QVERIFY(f.installFile(101));
    QVERIFY(!sourceFor("unknown"));
    QVERIFY(CurseForgeSource::setSessionKey({}));
    const auto blocked = f.check();
    QVERIFY(blocked.errors.join(" ").contains("API Key"));
    QVERIFY(f.api.received.isEmpty());

    bool masked = false;
    QTimer::singleShot(0, [&] {
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog)
        return;
      auto *input = dialog->findChild<QLineEdit *>("curseForgeSessionKey");
      auto *buttons = dialog->findChild<QDialogButtonBox *>();
      if (!input || !buttons) {
        dialog->reject();
        return;
      }
      masked =
          input->echoMode() == QLineEdit::Password && input->text().isEmpty();
      input->setText("mock-token");
      QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
    });
    configureCurseForge(nullptr);
    QVERIFY(masked && CurseForgeSource::configured());
    auto flag = std::make_shared<std::atomic_bool>(false);
    auto source = sourceFor("curseforge", flag);
    QVERIFY(source && !source->archive);
    QVERIFY(!source->lookup({{"curseforge", "", "101"}, {}, {}}));
    QVERIFY(!source->lookup({{"curseforge", "0011", "101"}, {}, {}}));
    QVERIFY(f.api.received.isEmpty());
    auto exact = source->lookup({{"curseforge", "11", "101"}, {}, {}});
    QVERIFY(exact && exact->releases.first().releaseId == "101");
    QCOMPARE(f.api.received.size(), 2);
    flag->store(true);
    QVERIFY(!source->lookup({{"curseforge", "11", {}}, {}, {}}));
    QCOMPARE(f.api.received.size(), 2);
    f.api.status = 429;
    auto retry = curseForge();
    for (int i = 0; i < 2; ++i) {
      const auto result = retry.lookup({{"curseforge", "11", {}}, {}, {}});
      QVERIFY(!result);
      QCOMPARE(result.error().code, ModSourceError::Code::RateLimited);
    }
    QCOMPARE(f.api.received.size(), 3);
    f.api.status = 200;
    QVERIFY(f.check().errors.isEmpty());
    for (const auto &request : std::as_const(f.api.received)) {
      QVERIFY(request.keyMatches);
      QVERIFY(!request.url.toString().contains("mock-token"));
      QVERIFY(request.url.path().startsWith("/v1/mods/"));
    }
    QVERIFY(!f.read("zml/mods.json").contains("mock-token"));
  }

  void candidates() {
    Scene f;
    f.pageSize = 2;
    f.addFile(11, 100, "older.jar");
    f.addFile(11, 101, "old.jar");
    f.addFile(11, 102, "new.jar");
    f.addFile(11, 103, "beta.jar");
    f.addFile(11, 104, "alpha.jar");
    f.addFile(11, 105, "wrong-mc.jar");
    f.addFile(11, 106, "wrong-loader.jar");
    f.addFile(11, 107, "server.jar");
    f.addFile(11, 108, "nodate.jar");
    f.addFile(11, 109, "../invalid.jar");
    f.addFile(11, 110, "missing.jar");
    f.files[103]["releaseType"] = 2;
    f.files[104]["releaseType"] = 3;
    f.files[105]["gameVersions"] = QJsonArray{"1.22", "Fabric"};
    f.files[106]["gameVersions"] = QJsonArray{"1.21", "Forge"};
    f.files[107]["isServerPack"] = true;
    f.files[108].remove("fileDate");
    f.files[110]["downloadUrl"] = QJsonValue::Null;
    QVERIFY(f.installFile(101));
    QVERIFY(fixture::write(f.path("mods/untracked.jar"),
                           fixture::jar("untracked", "1")));
    QVERIFY(fixture::write(f.path("zml/disabled-mods/disabled.jar"),
                           fixture::jar("disabled", "1")));
    const auto stable = f.check();
    QVERIFY(stable.target.directoryId.has_value());
    QVERIFY2(stable.errors.isEmpty(), qPrintable(stable.errors.join("\n")));
    QCOMPARE(stable.projects.size(), 1);
    QCOMPARE(stable.projects.first().upgrades.size(), 1);
    QCOMPARE(stable.projects.first().upgrades.first().releaseId, "102");
    QVERIFY(stable.notes.join(" ").contains("直链"));
    QVERIFY(stable.notes.join(" ").contains("禁用"));
    QCOMPARE(f.api.received.size(), 12);
    for (const auto &req : std::as_const(f.api.received)) {
      if (!req.url.path().endsWith("/files"))
        continue;
      const QUrlQuery query(req.url);
      QCOMPARE(query.queryItemValue("modLoaderType"), "4");
      QCOMPARE(query.queryItemValue("gameVersion"), "1.21");
    }
    const auto count = f.api.received.size();
    QVERIFY(!f.plan(stable, {{"old.jar", "103"}}).executable());
    QVERIFY(!f.plan(stable, {{"untracked.jar", "102"}}).executable());
    QCOMPARE(f.api.received.size(), count);
    const auto beta = f.check(Channel::Beta, IndexMode::Snapshot);
    QCOMPARE(beta.projects.first().upgrades.size(), 2);
    QCOMPARE(beta.projects.first().upgrades.first().releaseId, "103");
    const auto alpha = f.check(Channel::Alpha);
    QCOMPARE(alpha.projects.first().upgrades.size(), 3);
    QCOMPARE(alpha.projects.first().upgrades.first().releaseId, "104");
    QVERIFY(f.downloads.requests.isEmpty());
    f.files[101]["hashes"] =
        QJsonArray{QJsonObject{{"algo", 1}, {"value", QString(40, '0')}}};
    QVERIFY(f.check().errors.join(" ").contains("本地文件"));
  }

  void dependencyTransactionAndUndoDialog() {
    Scene f;
    f.addFile(11, 101, "old.jar");
    f.addFile(11, 102, "next.jar", {dep(12), dep(14, 2), dep(15, 1)});
    f.addFile(12, 201, "helper.jar", {dep(13)});
    f.addFile(13, 301, "leaf.jar", {dep(11)});
    QVERIFY(f.installFile(101, true));
    const auto plan = f.plan(f.check(), {{"old.jar", "102"}});
    QVERIFY2(plan.executable(), qPrintable(plan.preview()));
    QVERIFY(plan.preview().contains("helper.jar") &&
            plan.preview().contains("leaf.jar"));
    QVERIFY(plan.preview().contains("可选") &&
            !plan.preview().contains("mock-token"));
    QCOMPARE(plan.instance(), f.t.instance);
    QVERIFY(f.downloads.requests.isEmpty());
    QVERIFY(!f.t.instance.exists("mods/next.jar"));
    // 限时授权地址刷新，确认后只能使用新 API 返回值。
    const auto prior = f.url(102);
    f.files[102]["downloadUrl"] = prior + "?test=renewed";
    f.downloads.payloads.insert(f.url(102), f.downloads.payloads.take(prior));
    QCOMPARE(f.applyPlan(plan), QString{});
    QCOMPARE(f.tasks, 3);
    QCOMPARE(f.callbacks, 1);
    QVERIFY(!f.wrongThread && !f.downloads.wrongThread);
    QVERIFY(f.downloads.requests.contains(f.url(102)));
    QCOMPARE(f.read("mods/next.jar"), f.bytes.value(102));
    QCOMPARE(f.read("mods/leaf.jar"), f.bytes.value(301));
    QCOMPARE(fixture::read(f.peer.filePath("mods/old.jar")),
             f.bytes.value(101));
    QCOMPARE(f.t.index.findByProject("curseforge", "11").first().releaseId,
             "102");
    QCOMPARE(f.t.index.findByProject("curseforge", "12").first().releaseId,
             "201");
    QVERIFY(!f.read("zml/mods.json").contains("https://"));
    QVERIFY(!f.read("zml/last-mod-update.json").contains("mock-token"));

    // 原对话框的离线撤销入口可以直接消费 CurseForge 事务写出的回执。
    QVERIFY(CurseForgeSource::setSessionKey({}));
    const auto requests = f.api.received.size();
    ModUpdatesDialog dialog(f.downloads, f.t, {}, {});
    QSignalSpy changed(&dialog, &ModUpdatesDialog::updated);
    dialog.show();
    auto *mode = dialog.findChild<QComboBox *>("updateMode");
    auto *check = dialog.findChild<QPushButton *>("checkUpdates");
    auto *apply = dialog.findChild<QPushButton *>("applyUpdates");
    auto *preview = dialog.findChild<QPlainTextEdit *>("updateChanges");
    QVERIFY(mode && check && apply && preview);
    mode->setCurrentIndex(mode->findText("撤销上次更新"));
    QTest::mouseClick(check, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(apply->isEnabled(), 5000);
    QVERIFY(preview->toPlainText().contains("old.jar"));
    QTest::mouseClick(apply, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(changed.count(), 1, 5000);
    QCOMPARE(f.read("mods/old.jar"), f.bytes.value(101));
    QVERIFY(!f.t.instance.exists("mods/next.jar"));
    QVERIFY(!f.t.instance.exists("mods/helper.jar"));
    QCOMPARE(f.t.index.findByProject("curseforge", "11").first().releaseId,
             "101");
    QCOMPARE(f.api.received.size(), requests);
    QVERIFY(!executable(planUndo(f.t)));
  }

  void automaticManifestSelection() {
    Scene f;
    f.addFile(11, 101, "old.jar");
    f.addFile(11, 102, "compatible.jar");
    f.addFile(11, 103, "latest.jar");
    QVERIFY(f.installFile(101));
    // 另一实例已有两份候选。当前实例中的未知来源模组限制目标版本。
    for (const int id : {102, 103})
      QVERIFY(fixture::write(
          f.peer.filePath("mods/" + QString::number(id) + ".jar"),
          f.bytes.value(id)));
    const auto retained = fixture::zip(
        {{"fabric.mod.json",
          R"({"id":"other","version":"1","depends":{"test11":"<103"}})"}});
    QVERIFY(fixture::write(f.path("mods/other.jar"), retained));
    f.t.hashes.rebuild();
    const auto catalog = f.check();
    const auto manual = f.plan(catalog, {{"old.jar", "103"}});
    QVERIFY(!manual.executable());
    QVERIFY2(manual.preview().contains("<103"), qPrintable(manual.preview()));
    const auto plan = f.plan(catalog, {{"old.jar", {}}});
    QVERIFY2(plan.executable(), qPrintable(plan.preview()));
    QVERIFY(plan.preview().contains("compatible.jar"));
    QVERIFY(!plan.preview().contains("latest.jar"));
    f.mods[11]["allowModDistribution"] = false;
    QVERIFY(f.applyPlan(plan).contains("分发"));
    QVERIFY(f.downloads.requests.isEmpty());
    f.mods[11]["allowModDistribution"] = true;
    QCOMPARE(f.applyPlan(plan), QString{});
    QCOMPARE(f.read("mods/compatible.jar"), f.bytes.value(102));
    QCOMPARE(f.read("mods/other.jar"), retained);
    QVERIFY(!f.t.instance.exists("mods/latest.jar"));
  }

  void restrictionsAndStaleMetadata() {
    Scene f;
    f.addFile(11, 101, "same.jar");
    f.addFile(11, 102, "same.jar");
    QVERIFY(f.installFile(101));
    f.mods[11]["allowModDistribution"] = false;
    QVERIFY(f.check().errors.join(" ").contains("分发"));
    f.mods[11]["allowModDistribution"] = true;
    const auto approved = f.files.value(102);
    const auto catalog = f.check();
    const auto plan = f.plan(catalog, {{"same.jar", "102"}});
    QVERIFY2(plan.executable(), qPrintable(plan.preview()));
    const auto original = f.read("zml/mods.json");
    f.mods[11]["allowModDistribution"] = false;
    QVERIFY(f.applyPlan(plan).contains("分发"));
    f.mods[11]["allowModDistribution"] = true;
    for (const auto &url : {"", "https://spoof-forgecdn.net/file",
                            "http://edge.forgecdn.net/file"}) {
      f.files[102]["downloadUrl"] = url;
      QVERIFY(f.check().projects.first().upgrades.isEmpty());
      QVERIFY(!f.plan(catalog, {{"same.jar", "102"}}).executable());
      QVERIFY(f.applyPlan(plan).contains("直链"));
    }
    f.files[102] = approved;
    f.files[102]["fileStatus"] = 8;
    QVERIFY(!f.applyPlan(plan).isEmpty());
    f.files[102] = approved;
    f.files[102]["dependencies"] = QJsonArray{dep(88)};
    QVERIFY(f.applyPlan(plan).contains("变化"));
    f.files[102] = approved;
    f.files[102]["modId"] = 999;
    QVERIFY(!f.applyPlan(plan).isEmpty());
    f.files[102] = approved;
    f.files[102]["gameVersions"] = QJsonArray{"1.22", "Fabric"};
    QVERIFY(!f.applyPlan(plan).isEmpty());
    f.files[102] = approved;
    f.files[102]["hashes"] = QJsonArray{};
    QVERIFY(!f.applyPlan(plan).isEmpty());
    f.files[102] = approved;
    QVERIFY(CurseForgeSource::setSessionKey({}));
    QVERIFY(f.applyPlan(plan).contains("API Key"));
    QVERIFY(f.downloads.requests.isEmpty());
    QCOMPARE(f.read("mods/same.jar"), f.bytes.value(101));
    QCOMPARE(f.read("zml/mods.json"), original);
  }

  void dependenciesAndLocalReuse() {
    Scene f;
    f.addFile(11, 101, "old.jar");
    f.addFile(11, 102, "new.jar", {dep(12)});
    f.addFile(12, 201, "helper.jar");
    QVERIFY(f.installFile(101));
    const auto disabled = f.path("zml/disabled-mods/different.jar");
    QVERIFY(fixture::write(disabled, f.bytes.value(201)));
    const QMap<QString, QString> picks{{"old.jar", "102"}};
    auto held = f.plan(f.check(), picks);
    QVERIFY(!held.executable() && held.preview().contains("禁用"));
    QVERIFY(QFile::rename(disabled, f.path("mods/different.jar")));
    const auto reuse = f.plan(f.check(), picks);
    QVERIFY2(reuse.executable(), qPrintable(reuse.preview()));
    QVERIFY(reuse.preview().contains("复用本地"));
    f.files[102]["dependencies"] = QJsonArray{dep(12, 5)};
    const auto blocked = f.plan(f.check(), picks);
    QVERIFY(!blocked.executable() && blocked.preview().contains("不兼容"));
    f.files[102]["dependencies"] = QJsonArray{dep(12, 4)};
    QVERIFY(!f.plan(f.check(), picks).executable());
    f.files[102]["dependencies"] = QJsonArray{dep(12)};
    f.files[201]["downloadUrl"] = QJsonValue::Null;
    QVERIFY(!f.plan(f.check(), picks).executable());
    QVERIFY(f.applyPlan(reuse).contains("直链"));
    QVERIFY(f.downloads.requests.isEmpty());
  }

  void cancelOutstandingRequest() {
    Scene f;
    f.addFile(11, 101, "old.jar");
    QVERIFY(f.installFile(101));
    QTcpServer waiting;
    QVERIFY(waiting.listen(QHostAddress::LocalHost));
    CurseForgeSource::setFixturePort(waiting.serverPort());
    auto flag = std::make_shared<std::atomic_bool>(false);
    auto future = QtConcurrent::run([target = f.t, flag] {
      return checkSourceMods(target, curseForge(flag), Channel::Stable);
    });
    QTRY_VERIFY_WITH_TIMEOUT(waiting.hasPendingConnections(), 5000);
    auto *socket = waiting.nextPendingConnection();
    QTRY_VERIFY_WITH_TIMEOUT(socket->bytesAvailable() > 0, 5000);
    flag->store(true);
    // 服务器不回包，取消仍应及时返回，且不能再请求文件列表。
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), 3000);
    QVERIFY(future.result().errors.join(" ").contains("取消"));
    QVERIFY(!waiting.hasPendingConnections());
    QVERIFY(f.downloads.requests.isEmpty());
    QVERIFY(InstanceModLock::acquire(f.t.instance));
  }

  void confirmationAndSourceIsolation() {
    Scene f;
    f.addFile(11, 101, "old.jar");
    f.addFile(11, 102, "new.jar");
    QVERIFY(f.installFile(101));
    const auto catalog = f.check();
    const QMap<QString, QString> picks{{"old.jar", "102"}};
    const auto plan = f.plan(catalog, picks);
    QVERIFY2(plan.executable(), qPrintable(plan.preview()));
    const auto raw = planMods(catalog, picks, curseForge());
    QVERIFY(executable(raw));
    const SourcePlan unverified = raw;
    QVERIFY(!unverified.executable() && unverified.preview().contains("复核"));
    QVERIFY(!f.applyPlan(unverified).isEmpty());
    const auto previous = f.api.received.size();
    QVERIFY(fixture::write(f.path("zml/modpack.json"), "{}"));
    QVERIFY(f.applyPlan(plan).contains("来源已变化"));
    QCOMPARE(f.api.received.size(), previous);
    QVERIFY(QFile::remove(f.path("zml/modpack.json")));

    QTcpServer paused;
    QVERIFY(paused.listen(QHostAddress::LocalHost));
    CurseForgeSource::setFixturePort(paused.serverPort());
    const auto flag = std::make_shared<std::atomic_bool>(false);
    std::optional<Result<void>> result;
    int completed = 0;
    plan.apply(
        f.downloads, {},
        [&](auto status) {
          ++completed;
          result = std::move(status);
        },
        flag);
    QTRY_VERIFY_WITH_TIMEOUT(paused.hasPendingConnections(), 5000);
    flag->store(true);
    QTRY_VERIFY_WITH_TIMEOUT(result.has_value(), 3000);
    QVERIFY(!*result && result->error().contains("取消"));
    QCOMPARE(completed, 1);
    QVERIFY(f.downloads.requests.isEmpty());
    QCOMPARE(f.read("mods/old.jar"), f.bytes.value(101));
    QVERIFY(!f.t.instance.exists("mods/new.jar"));
    QVERIFY(!executable(planUndo(f.t)));
  }

  void disabledConflictAndTargetIdentity() {
    Scene f;
    f.addFile(11, 101, "old.jar");
    f.addFile(11, 102, "new.jar");
    QVERIFY(f.installFile(101));
    const QMap<QString, QString> picks{{"old.jar", "102"}};
    auto catalog = f.check();
    auto plan = f.plan(catalog, picks);
    QVERIFY2(plan.executable(), qPrintable(plan.preview()));
    const auto disabled = f.path("zml/disabled-mods/new.jar");
    QVERIFY(fixture::write(disabled, fixture::jar("another", "1")));
    QVERIFY(f.applyPlan(plan).contains("禁用"));
    QVERIFY(!f.plan(f.check(), picks).executable());
    QVERIFY(QFile::remove(disabled));
    catalog = f.check();
    plan = f.plan(catalog, picks);
    QVERIFY(plan.executable());
    const auto config = f.read("zml/config.json");
    const auto original = f.temp.filePath("original");
    QVERIFY(QDir().rename(f.t.instance.absolutePath(), original));
    QVERIFY(fixture::write(f.path("zml/config.json"), config));
    const auto requests = f.api.received.size();
    QVERIFY(f.applyPlan(plan).contains("替换"));
    QVERIFY(!f.plan(catalog, picks).executable());
    QCOMPARE(f.api.received.size(), requests);
    QVERIFY(f.downloads.requests.isEmpty());
    QVERIFY(!f.t.instance.exists("mods/new.jar"));
  }

  void dependencyOnlyAndRetainedConflict() {
    Scene f;
    f.addFile(11, 101, "old.jar", {dep(12)});
    f.addFile(12, 201, "helper.jar");
    f.addFile(12, 202, "beta.jar");
    f.files[202]["releaseType"] = 2;
    f.addFile(13, 301, "kept.jar", {dep(12, 5)});
    QVERIFY(f.installFile(101));
    const auto repair = f.plan(f.check(), {});
    QVERIFY2(repair.executable(), qPrintable(repair.preview()));
    QVERIFY(repair.preview().contains("helper.jar") &&
            !repair.preview().contains("beta.jar"));
    QCOMPARE(f.applyPlan(repair), QString{});
    QCOMPARE(f.read("mods/old.jar"), f.bytes.value(101));
    QCOMPARE(f.read("mods/helper.jar"), f.bytes.value(201));
    QCOMPARE(f.applyPlan(planUndo(f.t)), QString{});
    QVERIFY(f.installFile(301));
    const auto conflict = f.plan(f.check(), {});
    QVERIFY(!conflict.executable() && conflict.preview().contains("不兼容"));
    QCOMPARE(f.downloads.requests.size(), 1);
  }

  void rollbackAndCancellation() {
    Scene f(true);
    f.addFile(11, 101, "same.jar");
    f.addFile(11, 102, "same.jar", {dep(12)});
    f.addFile(12, 201, "helper.jar");
    QVERIFY(f.installFile(101, true));
    const auto plan = f.plan(f.check(), {{"same.jar", "102"}});
    QVERIFY2(plan.executable(), qPrintable(plan.preview()));
    const auto old = f.t.index.records();
    const auto index = f.path("zml/custom.json");
    const auto original = fixture::read(index);
    const auto unchanged = [&] {
      return f.t.index.records() == old &&
             f.read("mods/same.jar") == f.bytes.value(101) &&
             !f.t.instance.exists("mods/helper.jar") &&
             !executable(planUndo(f.t));
    };
    auto cancel = std::make_shared<std::atomic_bool>(true);
    QVERIFY(f.applyPlan(plan, cancel).contains("取消"));
    QVERIFY(f.downloads.requests.isEmpty());
    cancel->store(false);
    f.downloads.during = [&] { cancel->store(true); };
    QVERIFY(f.applyPlan(plan, cancel).contains("取消"));
    f.downloads.during = {};
    QVERIFY(unchanged());
    f.downloads.payloads[f.url(102)] =
        QByteArray(f.bytes.value(102).size(), 'x');
    QVERIFY(!f.applyPlan(plan).isEmpty());
    QVERIFY(unchanged());
    QCOMPARE(fixture::read(index), original);
    // 已验证的 helper 已在共享库。确认前撤销分发许可仍必须失败。
    f.mods[12]["allowModDistribution"] = false;
    f.downloads.requests.clear();
    QVERIFY(f.applyPlan(plan).contains("分发"));
    QVERIFY(f.downloads.requests.isEmpty());
    f.mods[12]["allowModDistribution"] = true;
    f.downloads.payloads[f.url(102)] = f.bytes.value(102);
    QVERIFY(QFile::rename(index, index + ".before"));
    QVERIFY(QDir().mkdir(index));
    const auto message = f.applyPlan(plan);
    QVERIFY2(message.contains("索引"), qPrintable(message));
    QVERIFY(unchanged());
    QVERIFY(isSameFile(QFileInfo(f.path("mods/same.jar")).filesystemFilePath(),
                       QFileInfo(f.peer.filePath("mods/same.jar"))
                           .filesystemFilePath()) == true);
    QVERIFY(f.t.index.error().isEmpty());
  }

  void modrinthParity() {
    fixture::Fixture f;
    f.add("one", 1, "one.jar");
    f.add("one", 2, "two.jar");
    QVERIFY(f.install("one"));
    const auto catalog = checkSourceMods(f.t, f.source(), Channel::Stable);
    const auto plan =
        planSourceMods(catalog, {{"one.jar", "one2"}}, f.source());
    QVERIFY2(plan.executable(), qPrintable(plan.preview()));
    const auto original = planMods(catalog, {{"one.jar", "one2"}}, f.source());
    QCOMPARE(plan.preview(), preview(original));
    QVERIFY(sourceFor("modrinth")->archive);
    std::optional<Result<void>> result;
    plan.apply(f.downloads, {},
               [&](auto status) { result = std::move(status); });
    QTRY_VERIFY_WITH_TIMEOUT(result.has_value(), 5000);
    QVERIFY(*result);
    QCOMPARE(f.t.index.findByProject("modrinth", "one").first().releaseId,
             "one2");
    QCOMPARE(f.run(planUndo(f.t)), QString{});
  }
};

QTEST_MAIN(ModTests)
#include "ModTests.moc"
