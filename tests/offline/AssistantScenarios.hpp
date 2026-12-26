#pragma once
#include "../agent/Server.hpp"
#include "Agent/InstanceTools.hpp"
#include "Gui/HomePage.hpp"
#include "Gui/InstanceManagementPage.hpp"
#include <QEventLoop>
#include <QScopeGuard>
#include <QtTest>

// OfflineTest 使用临时目录、模拟认证、内存下载器和实际 JNI 子进程。
namespace AssistantScenarios {
using namespace zml::agent;

inline QMap<QString, ToolSpec> tools(AppContext &context, const InstanceServices &services,
                                     const QString &name = "child") {
    QMap<QString, ToolSpec> result;
    for (const auto &target : instanceTargets(context, {}, services))
        if (target.name == name)
            for (const auto &tool : instanceTools(target))
                result.insert(tool.name, tool);
    return result;
}

inline QJsonObject applyPlan(const ToolReview &plan, std::stop_token token = {}) {
    QEventLoop loop;
    QJsonObject result;
    plan.apply(&loop, token, [&](QJsonObject data) {
        result = std::move(data);
        loop.quit();
    });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    if (result.isEmpty()) loop.exec();
    return result;
}

inline QJsonObject query(const ToolSpec &tool, const QJsonObject &args = {}) {
    QEventLoop loop;
    QJsonObject result;
    tool.invokeAsync(&loop, args, {}, [&](QJsonObject data) {
        result = std::move(data);
        loop.quit();
    });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    if (result.isEmpty()) loop.exec();
    return result;
}

inline void lifecycle(AppContext &context, LaunchDownloads &downloads, const QDir &game) {
    HomePage home(context, downloads);
    GameInstaller installer(downloads, nullptr, false);
    installer.completedManifests.set();
    InstanceManagementPage management(context, installer);
    auto *versions = home.findChild<QComboBox *>("versionSelector");
    QVERIFY(versions);
    versions->setCurrentIndex(versions->findData("base"));
    auto *draft = management.findChild<QLineEdit *>("managementInstanceName");
    QVERIFY(draft);
    management.newInstance();
    draft->setText("another draft");
    int refreshes = 0;
    const InstanceServices services{&home.runSessions(), {}, [&](const QString &root, const QString &restored) {
                                        ++refreshes;
                                        auto &directory = context.minecraftDirs.first();
                                        QCOMPARE(root, directory.dotMinecraftDirectory.absolutePath());
                                        context.initializeInstances(directory);
                                        home.refreshInstances(directory, restored);
                                        management.refreshInstances(directory, restored);
                                    }};
    const auto files = tools(context, services);
    QVERIFY(files.contains("manage_instance") && files.contains("control_run"));
    const auto edit = files.value("edit_config");
    const auto create = edit.preview({{"action", "create"}, {"path", "notes/test.txt"}, {"after", "note"}});
    QVERIFY(create);
    const auto note = game.filePath("notes/test.txt");
    const QDir root = context.minecraftDirs.first().dotMinecraftDirectory;
    const auto hash =
        QCryptographicHash::hash(root.relativeFilePath(game.absolutePath()).toUtf8(), QCryptographicHash::Sha256)
            .toHex();
    QVERIFY(root.mkpath("zml") && game.mkpath("zml"));
    for (const auto &lockFile : {game.filePath("zml/cloud-sync.lock"),
                                 root.filePath("zml/.lifecycle-" + QString::fromLatin1(hash) + ".lock")}) {
        QLockFile other(lockFile);
        QVERIFY(other.tryLock(0));
        QCOMPARE(applyPlan(*create)["status"].toString(), "failed");
        QVERIFY(!QFileInfo::exists(note) && other.isLocked());
    }
    QCOMPARE(applyPlan(*create)["status"].toString(), "applied");
    QCOMPARE(read(note), "note");
    const auto undo = edit.preview({{"action", "undo"}, {"path", "notes/test.txt"}});
    QVERIFY(undo);
    QCOMPARE(applyPlan(*undo)["status"].toString(), "applied");
    QVERIFY(!QFileInfo::exists(note));
    const auto available = tools(context, services);
    const auto manage = available.value("manage_instance");
    const auto history = available.value("instance_history");
    QVERIFY(manage.prepare && history.run);
    for (const auto &args : QList<QJsonObject>{{{"action", "purge"}},
                                               {{"action", "copy"}},
                                               {{"action", "restore"}, {"from", "../other"}},
                                               {{"action", "restore"}, {"path", game.absolutePath()}},
                                               {{"action", "copy"}, {"newName", "../escape"}},
                                               {{"action", "copy"}, {"newName", "base"}},
                                               {{"action", "snapshot"}, {"from", "unused"}},
                                               {{"action", "configuration"}, {"newName", "demo"}}})
        QVERIFY(!manage.preview(args));
    const auto options = game.filePath("options.txt");
    const auto world = game.filePath("saves/Demo/level.dat");
    QVERIFY(write(options, "gamma:0.6\n"));
    QVERIFY(write(world, "world data"));
    const QJsonObject saveConfig{{"action", "configuration"}};
    QVERIFY(manage.invoke(saveConfig).contains("error"));
    auto plan = manage.preview(saveConfig);
    QVERIFY(plan);
    QCOMPARE(history.invoke({})["total"].toInt(-1), 0);
    {
        auto lock = InstanceModLock::acquire(game);
        QVERIFY(lock && !manage.preview(saveConfig));
        QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
    }
    std::stop_source stop;
    stop.request_stop();
    QCOMPARE(applyPlan(*plan, stop.get_token())["status"].toString(), "failed");
    QCOMPARE(history.invoke({})["total"].toInt(-1), 0);
    const auto config = applyPlan(*plan);
    QCOMPARE(config["status"].toString(), "applied");
    const auto ref = config["ref"].toString();
    QCOMPARE(ref, history.invoke({})["items"].toArray().first().toObject()["ref"].toString());
    QVERIFY(!QJsonDocument(config).toJson().contains(game.path().toUtf8()));
    const QJsonObject restore{{"action", "restore"}, {"from", ref}};
    QVERIFY(!manage.preview(restore)); // 没有差异
    QVERIFY(!tools(context, services, "base").value("manage_instance").preview(restore));
    QVERIFY(write(options, "gamma:0.4\n"));
    QVERIFY(write(world, "changed world"));
    plan = manage.preview(restore);
    QVERIFY(plan && plan->details.contains("options.txt") && !plan->details.contains("level.dat"));
    QVERIFY(write(options, "gamma:0.8\n"));
    QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
    QCOMPARE(refreshes, 0);
    QCOMPARE(read(options), "gamma:0.8\n");
    plan = manage.preview(restore);
    QVERIFY(plan);
    const auto result = applyPlan(*plan);
    QCOMPARE(result["status"].toString(), "applied");
    QVERIFY(result["previousRef"].toString().startsWith('v'));
    QCOMPARE(refreshes, 1);
    QCOMPARE(read(options), "gamma:0.6\n");
    QCOMPARE(read(world), "changed world");
    plan = manage.preview({{"action", "snapshot"}});
    QVERIFY(plan);
    const auto full = applyPlan(*plan);
    QCOMPARE(full["status"].toString(), "applied");
    QVERIFY(write(world, "second change"));
    plan = manage.preview({{"action", "restore"}, {"from", full["ref"]}});
    QVERIFY(plan && plan->details.contains("saves/Demo/level.dat"));
    const auto fullResult = applyPlan(*plan);
    QCOMPARE(fullResult["status"].toString(), "applied");
    QVERIFY(fullResult["previousRef"].toString().startsWith('s'));
    QCOMPARE(read(world), "changed world");
    QVERIFY(!QJsonDocument(fullResult).toJson().contains("level.dat"));
    const QJsonObject copy{{"action", "copy"}, {"newName", "游戏副本"}};
    plan = manage.preview(copy);
    QVERIFY(plan && plan->details.contains("游戏副本"));
    const QDir dest(context.minecraftDirs.first().dotMinecraftDirectory.filePath("instances/游戏副本"));
    QVERIFY(!dest.exists());
    QVERIFY(write(options, "gamma:0.3\n"));
    QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
    QVERIFY(!dest.exists());
    plan = manage.preview(copy);
    QVERIFY(plan);
    QCOMPARE(applyPlan(*plan)["status"].toString(), "applied");
    QCOMPARE(read(dest.filePath("options.txt")), "gamma:0.3\n");
    QCOMPARE(read(dest.filePath("saves/Demo/level.dat")), "changed world");
    QVERIFY(!manage.preview(copy));
    QCOMPARE(refreshes, 3);
    QCOMPARE(versions->currentData().toString(), "base");
    QVERIFY(versions->findData("游戏副本") >= 0);
    QCOMPARE(draft->text(), "another draft");
    QVERIFY(!tools(context, services, "游戏副本").isEmpty());
    QVERIFY(!management.findChild<QTreeWidget *>("instanceTree")
                 ->findItems("游戏副本", Qt::MatchContains | Qt::MatchRecursive)
                 .isEmpty());
    QVERIFY(downloads.requests.isEmpty());
}

inline void runtime(AppContext &context, LaunchDownloads &downloads, const QDir &game) {
    HomePage home(context, downloads);
    auto &runs = home.runSessions();
    const auto cleanup = qScopeGuard([&] {
        runs.stopAll();
        QTest::qWaitFor([&] { return runs.activeCount() == 0; }, 5000);
    });
    const InstanceServices services{&runs, [&] { return home.canStartSession(); }, {}};
    QTRY_VERIFY(home.canStartSession());
    const auto available = tools(context, services);
    QVERIFY(available.contains("run_status") && !available.value("run_status").gate);
    QVERIFY(available.value("jni_threads").gate && available.value("jni_metrics").gate);
    const auto status = available.value("run_status");
    const auto metrics = available.value("jni_metrics");
    const auto threads = available.value("jni_threads");
    const auto control = available.value("control_run");
    QVERIFY(status.query && metrics.query && threads.query && control.prepare);
    QCOMPARE(query(status)["phase"].toString(), "None");
    QVERIFY(query(metrics).contains("error"));
    QVERIFY(query(threads).contains("error"));
    const QJsonObject start{{"action", "start"}, {"mode", "jni"}};
    const QJsonObject stop{{"action", "stop"}};
    QVERIFY(!control.preview(stop));
    QVERIFY(!control.preview({{"action", "start"}, {"account", "other"}}));
    QVERIFY(!control.preview({{"action", "start"}, {"mode", "shell"}}));
    QVERIFY(!control.preview({{"action", "start"}, {"args", "-Dtest"}}));
    const auto plan = control.preview(start);
    QVERIFY2(plan, plan ? "" : qPrintable(plan.error()["error"].toString()));
    QVERIFY(plan->details.contains("ZML Host") && !plan->details.contains(context.settings.defaultAccount));
    const auto account = context.settings.defaultAccount;
    context.settings.defaultAccount.clear();
    QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
    QVERIFY(!tools(context, services).value("control_run").preview(start));
    context.settings.defaultAccount = account;
    std::stop_source cancelled;
    cancelled.request_stop();
    QCOMPARE(applyPlan(*plan, cancelled.get_token())["status"].toString(), "failed");
    {
        auto lock = InstanceModLock::acquire(game);
        QVERIFY(lock);
        QCOMPARE(applyPlan(*plan)["status"].toString(), "failed");
    }
    QVERIFY(!runs.activeCount());
    const auto submitted = applyPlan(*plan);
    QCOMPARE(submitted["status"].toString(), "applied");
    QVERIFY(submitted["requestSubmitted"].toBool());
    QCOMPARE(context.minecraftDirs.first().launchMode, "process");
    auto *session = runs.find(game);
    QVERIFY(session);
    const auto firstId = session->id();
    QSignalSpy samples(&session->controller(), &OfflineLaunchController::metricsUpdated);
    QSignalSpy snapshots(&session->controller(), &OfflineLaunchController::threadSnapshotReady);
    QTRY_VERIFY_WITH_TIMEOUT(!samples.isEmpty(), 10000);
    const auto running = query(status);
    QCOMPARE(running["phase"].toString(), "Running");
    QCOMPARE(running["mode"].toString(), "jni");
    QVERIFY(running["active"].toBool() && running["jniMonitorActive"].toBool());
    QVERIFY(!running.contains("pid") && !running.contains("processId"));
    QVERIFY(!available.value("manage_instance").preview({{"action", "configuration"}}));
    QVERIFY(query(metrics, {{"seconds", 11}}).contains("error"));
    const auto observation = query(metrics, {{"seconds", 1}});
    QVERIFY(observation["samples"].toInt() >= 2);
    QVERIFY(observation["windowMs"].toInteger() >= 1000);
    const auto latest = observation["latest"].toObject();
    QVERIFY2(latest["jvmti"].toBool(), QJsonDocument(latest).toJson().constData());
    // 小型测试类在首次分配区刷新前，MemoryMXBean 可能报告已用堆为零。
    QVERIFY2(latest["heapUsed"].toInteger(-1) >= 0 && latest["heapCommitted"].toInteger() > 0 &&
                 latest["threads"].toInteger() > 0,
             QJsonDocument(latest).toJson().constData());
    QVERIFY(observation["peakHeapUsed"].toInteger() >= latest["heapUsed"].toInteger());
    QVERIFY(observation["delta"].toObject().contains("threads"));
    const auto other = tools(context, services, "base");
    QVERIFY(!query(other.value("run_status"))["active"].toBool());
    QVERIFY(query(other.value("jni_metrics")).contains("error"));
    QVERIFY(query(other.value("jni_threads")).contains("error"));
    QVERIFY(!other.value("control_run").preview(stop));
    QVERIFY(query(threads, {{"depth", 13}}).contains("error"));
    QVERIFY(snapshots.isEmpty());
    const auto captured = query(threads, {{"query", "OfflineFixture.main"}, {"depth", 12}});
    QCOMPARE(captured["matches"].toInt(), 1);
    const auto row = captured["threads"].toArray().first().toObject();
    QCOMPARE(row["name"].toString(), "ZML game main");
    QVERIFY(row["frames"].toArray().contains("OfflineFixture.main"));
    const auto state = row["state"].toString();
    const auto filtered = query(threads, {{"query", "ZML game main"}, {"state", state}, {"depth", 0}});
    QCOMPARE(filtered["matches"].toInt(), 1);
    QVERIFY(filtered["threads"].toArray().first().toObject()["frames"].toArray().isEmpty());
    QVERIFY(query(threads, {{"query", "ZML game main"}, {"offset", 1}})["threads"].toArray().isEmpty());
    QCOMPARE(snapshots.size(), 1);
    const auto raw = QJsonDocument(snapshots.first().first().toJsonObject()).toJson();
    QVERIFY(raw.contains("fixture-private-name"));
    const auto masked = query(threads, {{"query", "OfflineFixture$Probe.run"}});
    QCOMPARE(masked["matches"].toInt(), 1);
    QCOMPARE(masked["threads"].toArray().first().toObject()["name"].toString(), "[已隐藏]");
    QCOMPARE(snapshots.size(), 1);
    for (const auto &result : {submitted, running, observation, captured, filtered}) {
        const auto data = QJsonDocument(result).toJson();
        QVERIFY(!data.contains(account.toUtf8()) && !data.contains("mc-jwt-token"));
        QVERIFY(!data.contains("Notch") && !data.contains(game.path().toUtf8()));
        QVERIFY(!data.contains(firstId.toString(QUuid::Id128).toUtf8()));
    }

    // 再发起一条真实工具续轮，检查模拟模型实际接收到的字段和调用顺序。
    QVERIFY(write(game.filePath("logs/latest.log"),
        "[main/ERROR] java.lang.OutOfMemoryError: Java heap space\n"
        "ERROR --accessToken FIXTURE_LOG_SECRET\n"));
    Server model;
    QVERIFY(model.listen(QHostAddress::LocalHost));
    model.replies = {
        R"({"status":"completed","output":[
          {"type":"function_call","call_id":"1","name":"jni_metrics","arguments":"{}"},
          {"type":"function_call","call_id":"2","name":"jni_threads","arguments":"{\"query\":\"OfflineFixture\"}"},
          {"type":"function_call","call_id":"3","name":"run_status","arguments":"{}"}]})",
        R"({"status":"completed","output":[{"type":"function_call","call_id":"4","name":"diagnose_crash","arguments":"{}"}]})",
        R"({"status":"completed","output":[{"type":"message","content":[{"type":"output_text","text":"OK"}]}]})"};
    Agent agent(model.model());
    const auto serviceTools = tools(context, services);
    for (const auto &tool : serviceTools)
        QVERIFY(tool.install(agent));
    History history;
    QVERIFY(history.append({Role::User, "检查当前实例的 JVM 内存与线程状态"}));
    QSignalSpy finished(&agent, &Agent::finished), failed(&agent, &Agent::failed);
    QStringList approvals;
    QVERIFY(agent.start(history, {.context = {.window = 65536},
        .authorize = [&](const QString &name, const QJsonObject &args, ApprovalReply reply) {
            approvals.append(name);
            const auto approval = queryApproval(name, args);
            reply(approval == InstanceApproval::Runtime ||
                  (name == "diagnose_crash" && approval == InstanceApproval::Logs));
        }}));
    QTRY_VERIFY_WITH_TIMEOUT(!finished.isEmpty() || !failed.isEmpty(), 6000);
    QVERIFY(failed.isEmpty());
    QCOMPARE(model.requests.size(), 3);
    QCOMPARE(approvals, QStringList({"jni_metrics", "jni_threads", "diagnose_crash"}));
    QCOMPARE(snapshots.size(), 2);
    const auto input = model.requests.at(1)["input"].toArray();
    QCOMPARE(input.size(), 7);
    for (int i = 1; i <= 3; ++i)
        QCOMPARE(input.at(i + 3).toObject()["call_id"].toString(), QString::number(i));
    const auto wire = QJsonDocument(input).toJson();
    QVERIFY(wire.contains("OfflineFixture$Probe.run") && wire.contains("OfflineFixture.main"));
    QVERIFY(wire.contains("heapUsed") && wire.contains("jniMonitorActive") && wire.contains("[已隐藏]"));
    QVERIFY(!wire.contains("fixture-private-name") && !wire.contains("mc-jwt-token"));
    QVERIFY(!wire.contains("Notch") && !wire.contains(account.toUtf8()) && !wire.contains(game.path().toUtf8()));

    // 同一轮中，批准读取的诊断可以复用刚才的采样，且只关联本次 JNI 运行。
    const auto report = model.requests.last()["input"].toArray().last().toObject();
    QCOMPARE(report["call_id"].toString(), "4");
    const auto payload = report["output"].toString().toUtf8();
    const auto diagnosis = QJsonDocument::fromJson(payload).object();
    QCOMPARE(diagnosis["sources"].toObject()["correlation"].toString(), "processWindow");
    QCOMPARE(diagnosis["run_status"].toObject()["mode"].toString(), "jni");
    QVERIFY(!diagnosis["run_status"].toObject()["nativeImageExecuted"].toBool(true));
    QVERIFY(diagnosis["findings"].toObject().contains("outOfMemory"));
    const auto sample = QJsonDocument::fromJson(input.at(4).toObject()["output"].toString().toUtf8()).object();
    const auto reused = diagnosis["jni_metrics"].toObject();
    QVERIFY(reused["samples"].toInt() > 0);
    QCOMPARE(reused["latest"].toObject()["uptimeMs"], sample["latest"].toObject()["uptimeMs"]);
    QVERIFY(!payload.contains("FIXTURE_LOG_SECRET") && !payload.contains(game.path().toUtf8()));
    QVERIFY(!payload.contains(firstId.toString(QUuid::WithoutBraces).toUtf8()) && !payload.contains(account.toUtf8()));
    QVERIFY(!query(serviceTools.value("diagnose_crash")).contains("jni_metrics"));

    const auto active = serviceTools.value("control_run");
    QVERIFY(!active.preview(start));
    QVERIFY(!active.preview({{"action", "stop"}, {"mode", "jni"}}));
    const auto stopJni = active.preview(stop);
    QVERIFY(stopJni);
    QJsonObject interrupted;
    QObject lifetime;
    metrics.invokeAsync(&lifetime, {{"seconds", 10}}, {}, [&](QJsonObject data) { interrupted = data; });
    QCOMPARE(applyPlan(*stopJni)["status"].toString(), "applied");
    QTRY_VERIFY_WITH_TIMEOUT(!runs.isActive(game), 5000);
    QVERIFY(interrupted.contains("error"));
    QVERIFY(!query(status)["active"].toBool());
    QVERIFY(query(threads).contains("error"));
    const auto next = tools(context, services).value("control_run").preview({{"action", "start"}});
    QVERIFY(next);
    QCOMPARE(applyPlan(*next)["status"].toString(), "applied");
    QTRY_COMPARE_WITH_TIMEOUT(query(status)["phase"].toString(), "Running", 5000);
    QCOMPARE(query(status)["mode"].toString(), "process");
    QVERIFY(runs.find(game)->id() != firstId);
    const auto newReport = query(available.value("diagnose_crash"));
    QCOMPARE(newReport["run_status"].toObject()["mode"].toString(), "process");
    QVERIFY(!newReport.contains("jni_metrics"));
    QVERIFY(query(threads).contains("error"));
    QVERIFY(query(metrics).contains("error"));
    QCOMPARE(applyPlan(*stopJni)["status"].toString(), "failed");
    QVERIFY(runs.isActive(game));
    const auto stopProcess = tools(context, services).value("control_run").preview(stop);
    QVERIFY(stopProcess);
    QCOMPARE(applyPlan(*stopProcess)["status"].toString(), "applied");
    QTRY_VERIFY_WITH_TIMEOUT(!runs.isActive(game), 5000);
    QVERIFY(downloads.requests.isEmpty());
}
} // namespace AssistantScenarios
