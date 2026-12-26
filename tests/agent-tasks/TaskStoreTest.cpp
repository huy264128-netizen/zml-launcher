#include "Agent/TaskResultStore.hpp"
#include <QtTest>

using namespace zml::agent;

class TaskStoreTest final : public QObject {
  Q_OBJECT
private slots:
  void identityAndExactlyOnce() {
    TaskResultStore store;
    const auto message = QUuid::createUuid();
    const auto a = store.begin(message, "x", "jni_metrics_async");
    const auto b = store.begin(QUuid::createUuid(), "x", "jni_metrics_async");
    QVERIFY(a && b);
    QVERIFY(a->taskId != b->taskId);
    QVERIFY(!store.begin(message, "x", "other"));
    QVERIFY(!store.begin(message, QString(257, 'a'), "other"));
    QVERIFY(!store.begin(message, "y", "../file"));
    for (int i = 0; i < 7; ++i) {
      auto foreign = *a;
      switch (i) {
      case 0:
        foreign.sessionId = QUuid::createUuid();
        break;
      case 1:
        foreign.runId = QUuid::createUuid();
        break;
      case 2:
        foreign.messageId = b->messageId;
        break;
      case 3:
        foreign.callId = "bad";
        break;
      case 4:
        foreign.tool = "other";
        break;
      case 5:
        foreign.localId = true;
        break;
      default:
        foreign.taskId = b->taskId;
      }
      QVERIFY(store.finish(foreign, {{"wrong", true}}).isEmpty());
    }
    const QJsonObject args{{"id", a->taskId}};
    QVERIFY(!store.resolve("wait", args));
    QVERIFY(!store.resolve("yield", {}));
    QCOMPARE(store.resolve("monitor", args)->value("status"), "running");
    QCOMPARE(store.finish(*b, {{"error", "synthetic"}}), "failed");
    QVERIFY(!store.resolve("wait", args)); // 另一项就绪不能唤醒指定等待。
    QCOMPARE(store.finish(*a, {{"sample", 12}}), "completed");
    QVERIFY(store.finish(*a, {{"duplicate", true}}).isEmpty());
    for (int i = 0; i < 2; ++i) {
      const auto view = store.resolve("monitor", args);
      QVERIFY(view);
      QCOMPARE(view->value("status"), "completed");
      QVERIFY(!view->contains("result"));
    }
    for (auto bad : QList<QJsonObject>{{},
                                       {{"id", 123}},
                                       {{"id", ""}},
                                       {{"id", a->taskId}, {"other", true}}})
      QCOMPARE(store.resolve("wait", bad)->value("error"), "invalid_arguments");
    QCOMPARE(store.resolve("yield", args)->value("error"), "invalid_arguments");
    QCOMPARE(store.resolve("other", args)->value("error"), "invalid_arguments");
    const auto batch = store.resolve("yield", {})->value("results").toArray();
    QCOMPARE(batch.size(), 2);
    QCOMPARE(batch[0].toObject().value("task_id"), b->taskId);
    QCOMPARE(batch[0].toObject().value("status"), "failed");
    QCOMPARE(batch[1].toObject().value("task_id"), a->taskId);
    QCOMPARE(batch[1].toObject().value("result").toObject().value("sample"),
             12);
    QCOMPARE(store.resolve("wait", args)->value("error"), "unknown_task");
    QCOMPARE(store.resolve("monitor", args)->value("error"), "unknown_task");
    QCOMPARE(store.resolve("yield", {})->value("status"), "no_pending_tasks");
    QVERIFY(!store.hasPending());
  }

  void boundsAndReclamation() {
    TaskResultStore store;
    const auto msg = QUuid::createUuid();
    QList<TaskIdentity> keys;
    for (int i = 0; i < TaskResultStore::maxPending; ++i) {
      auto key = store.begin(msg, QString::number(i), "sample");
      QVERIFY(key);
      keys.append(*key);
    }
    QVERIFY(!store.begin(msg, "overflow", "sample"));
    for (int i = 0; i < keys.size(); ++i) {
      const int size = i == 0 ? 25000 : 22000;
      const auto status = store.finish(keys[i], {{"data", QString(size, 'x')}});
      QCOMPARE(status, i == 1 || i == 2 ? "completed" : "failed");
    }
    QVERIFY(!store.begin(msg, "still_full", "sample"));
    auto batch = store.resolve("yield", {})->value("results").toArray();
    QCOMPARE(batch.size(), TaskResultStore::maxPending);
    QCOMPARE(batch.first().toObject().value("result").toObject().value("error"),
             "task_result_too_large");
    QVERIFY(QJsonDocument(batch).toJson(QJsonDocument::Compact).size() <
            TaskResultStore::maxBufferedBytes);
    const auto pin = store.begin(msg, "pin", "sample");
    QVERIFY(pin);
    QCOMPARE(store.finish(*pin, {{"result", 1}}), "completed");
    for (int i = 0; i < 3 * TaskResultStore::maxRecords; ++i) {
      auto key = store.begin(QUuid::createUuid(), "reuse", "sample");
      QVERIFY(key);
      QCOMPARE(store.finish(*key, {{"data", QString(23000, 'x')}}),
               "completed");
      const auto result = store.resolve("wait", {{"id", key->taskId}});
      QVERIFY(result);
      QCOMPARE(result->value("results").toArray().size(), 1);
    }
    const auto left = store.resolve("yield", {})->value("results").toArray();
    QCOMPARE(left.size(), 1);
    QCOMPARE(left.first().toObject().value("call_id"), "pin");
    QCOMPARE(QJsonDocument::fromJson(store.snapshot())
                 .object()
                 .value("tasks")
                 .toArray()
                 .size(),
             TaskResultStore::maxRecords);
  }

  void snapshotsAreViewOnly() {
    QCOMPARE(
        TaskResultStore::outcome({{"status", "applied"}, {"completed", false}}),
        "submitted");
    QCOMPARE(TaskResultStore::outcome({{"status", "applied"}, {"ok", false}}),
             "failed");
    const auto session = QUuid::createUuid();
    TaskResultStore store(session);
    const auto msg = QUuid::createUuid();
    auto a = store.begin(msg, "private-call", "sample");
    auto b = store.begin(msg, "p", "sample");
    const auto change =
        store.begin(msg, "m", "control_run", TaskResultStore::Kind::Change);
    QVERIFY(a && b && change);
    QCOMPARE(store.finish(*a, {{"data", "private-output"}}), "completed");
    QVERIFY(store.finish(*change, {{"status", "applied"}}).isEmpty());
    QVERIFY(store.applying(*change));
    QVERIFY(!store.applying(*change));
    QCOMPARE(store.resolve("monitor", {{"id", change->taskId}})->value("error"),
             "unknown_task");
    const auto bytes = store.snapshot();
    QVERIFY(!bytes.contains("private"));
    QVERIFY(!TaskResultStore::restoreView(bytes, QUuid::createUuid()));
    QVERIFY(!TaskResultStore::restoreView("{}", session));
    QVERIFY(!TaskResultStore::restoreView(QByteArray(20000, 'x'), session));
    const auto view = TaskResultStore::restoreView(bytes, session);
    QVERIFY(view);
    QCOMPARE(view->size(), 3);
    QCOMPARE(view->at(0).toObject().value("status"), "completed");
    QCOMPARE(view->at(1).toObject().value("status"), "interrupted");
    QCOMPARE(view->at(2).toObject().value("status"), "interrupted");
    auto forged = QJsonDocument::fromJson(bytes).object();
    auto row = view->first().toObject();
    forged["tasks"] = QJsonArray{row, row};
    QVERIFY(
        !TaskResultStore::restoreView(QJsonDocument(forged).toJson(), session));
    row["apply"] = true;
    forged["tasks"] = QJsonArray{row};
    QVERIFY(
        !TaskResultStore::restoreView(QJsonDocument(forged).toJson(), session));
    QCOMPARE(store.finish(*change,
                          {{"status", "applied"}, {"requestSubmitted", true}}),
             "submitted");
    store.close(true);
    QVERIFY(!store.hasPending());
    QVERIFY(!store.begin(msg, "after", "sample"));
    QVERIFY(store.finish(*b, {{"late", true}}).isEmpty());
    QCOMPARE(store.resolve("wait", {{"id", a->taskId}})->value("error"),
             "unknown_task");
    const auto closed = TaskResultStore::restoreView(store.snapshot(), session);
    QVERIFY(closed);
    QCOMPARE(closed->at(1).toObject().value("status"), "canceled");
    QCOMPARE(closed->at(2).toObject().value("status"), "submitted");
    TaskResultStore fresh(session);
    QCOMPARE(fresh.resolve("monitor", {{"id", a->taskId}})->value("error"),
             "unknown_task");
    QVERIFY(fresh.finish(*a, {}).isEmpty());
  }
};

QTEST_GUILESS_MAIN(TaskStoreTest)
#include "TaskStoreTest.moc"
