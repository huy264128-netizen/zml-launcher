#include "TaskScenario.hpp"
#include <QtTest>

namespace {
History question() {
  History history;
  if (!history.append({Role::User, "sample local instance"}))
    qFatal("Invalid test input");
  return history;
}

bool install(Agent &agent, Scheduler &scheduler, bool gate = false) {
  ToolSpec spec{"jni_metrics",
                "sample",
                "sample",
                "",
                {{"seconds", "", IntegerField{0, 10}}},
                {},
                {},
                scheduler.sample()};
  if (gate)
    spec.gate = [](const auto &) { return true; };
  return spec.install(agent) && agent.addTaskAlias("jni_metrics");
}

} // namespace

class AgentTaskTest final : public QObject {
  Q_OBJECT
private slots:
  void initTestCase() {
    QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
  }

  void discoveryAndGate() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Scheduler scheduler;
    Agent agent(server.model());
    QSignalSpy finished(&agent, &Agent::finished);
    QVERIFY(
        agent.addAsyncTool({"ask_user", "", "{}"}, scheduler.sample(), true));
    QVERIFY(
        agent.addReviewedTool({"manage_instance", "", "{}"},
                              [](const auto &, auto) { return ToolReview{}; }));
    QVERIFY(agent.addTool({"read", "", "{}"},
                          [](const auto &, auto) { return "ok"; }));
    for (const auto &name : {"ask_user", "manage_instance", "unknown", "read"})
      QVERIFY(!agent.addTaskAlias(name));
    for (const auto &name : {"monitor", "wait", "yield"})
      QVERIFY(!agent.addAsyncTool({name, "", "{}"}, scheduler.sample()));
    server.replies = {batch({call("yield", "bad")}), answer};
    QVERIFY(agent.start(question()));
    QTRY_COMPARE(finished.size(), 1);
    QCOMPARE(server.requests.first()["tools"].toArray().size(), 3);
    QVERIFY(output(server, "bad").contains("error"));

    QVERIFY(install(agent, scheduler, true));
    QVERIFY(!agent.addTaskAlias("jni_metrics"));
    QVERIFY(!agent.addTaskAlias("jni_metrics_async"));
    const auto start = call("jni_metrics_async", "a", {{"seconds", 2}});
    server.replies = {batch({start}), answer};
    QVERIFY(agent.start(question()));
    QTRY_COMPARE(finished.size(), 2);
    QVERIFY(scheduler.pending.isEmpty());
    QVERIFY(output(server, "a").contains("error"));
    const auto tools = server.requests.last()["tools"].toArray();
    QCOMPARE(tools.size(), 8);
    QCOMPARE(tools.at(3).toObject()["parameters"],
             tools.at(4).toObject()["parameters"]);

    QList<ApprovalReply> prompts;
    RunOptions opts;
    opts.authorize = [&](const QString &name, const QJsonObject &args,
                         ApprovalReply reply) {
      QCOMPARE(name, "jni_metrics");
      QCOMPARE(args, QJsonObject({{"seconds", 2}}));
      prompts.append(std::move(reply));
    };
    server.replies = {
        batch({start, call("jni_metrics_async", "b", {{"seconds", 2}}),
               call("yield", "y")}),
        answer};
    QVERIFY(agent.start(question(), opts));
    QTRY_COMPARE(prompts.size(), 1);
    QCOMPARE(agent.state(), Agent::State::Authorizing);
    const auto first = prompts.first();
    first(true);
    first(false);
    QCOMPARE(prompts.size(), 2);
    QVERIFY(scheduler.pending.isEmpty());
    prompts.last()(false);
    QCOMPARE(scheduler.pending.size(), 1);
    scheduler.pending.first().done({{"sample", 7}});
    QTRY_COMPARE(finished.size(), 3);
    QCOMPARE(output(server, "b").value("status"), "declined");
    QCOMPARE(output(server, "y").value("results").toArray().size(), 1);
    server.replies = {batch({call("jni_metrics_async", "bad",
                                  {{"seconds", 2}, {"approved", true}}),
                             call("yield", "y")}),
                      answer};
    QVERIFY(agent.start(question(), opts));
    QTRY_COMPARE(finished.size(), 4);
    QCOMPARE(prompts.size(), 2);
    QCOMPARE(scheduler.pending.size(), 1);
    const auto result =
        output(server, "y").value("results").toArray().first().toObject();
    QCOMPARE(result.value("status"), "failed");
    QVERIFY(result.value("result").toObject().contains("error"));
  }

  void monitorWaitAndRetire() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Scheduler scheduler;
    Agent agent(server.model());
    QVERIFY(install(agent, scheduler));
    QSignalSpy finished(&agent, &Agent::finished);
    QSignalSpy events(&agent, &Agent::toolCallChanged);
    QString handle;
    connect(&agent, &Agent::toolCallChanged, this,
            [&](QUuid, QString, QString, QString state, QString id) {
              if (state != "submitted")
                return;
              handle = id;
              const QJsonObject args{{"id", id}};
              server.replies.append(
                  batch({call("monitor", "m", args), call("wait", "w", args)}));
              server.replies.append(
                  batch({call("wait", "again", args), call("yield", "empty")}));
              server.replies.append(answer);
            });
    server.replies = {batch({call("jni_metrics_async", "original")})};
    QVERIFY(agent.start(question(), {{.requiredTool = "jni_metrics_async"}}));
    QTRY_COMPARE(agent.state(), Agent::State::Yielding);
    QCOMPARE(server.requests.size(), 2);
    QVERIFY(!handle.isEmpty());
    QVERIFY(server.requests.first().contains("tool_choice"));
    QVERIFY(!server.requests.last().contains("tool_choice"));
    const auto receipt = output(server, "original");
    QCOMPARE(receipt.value("task_id"), handle);
    QCOMPARE(receipt.value("status"), "submitted");
    QCOMPARE(receipt.value("completed"), false);
    const auto done = scheduler.pending.first().done;
    done({{"sample", 42}});
    done({{"sample", "duplicate"}});
    QTRY_COMPARE(finished.size(), 1);
    QCOMPARE(agent.state(), Agent::State::Idle);
    QCOMPARE(server.requests.size(), 4);
    QCOMPARE(output(server, "m").value("status"), "running");
    QVERIFY(!output(server, "m").contains("result"));
    auto items = output(server, "w").value("results").toArray();
    QCOMPARE(items.size(), 1);
    const auto row = items.first().toObject();
    QCOMPARE(row.value("task_id"), handle);
    QCOMPARE(row.value("call_id"), "original");
    QCOMPARE(row.value("result").toObject().value("sample"), 42);
    QCOMPARE(output(server, "again").value("error"), "unknown_task");
    QCOMPARE(output(server, "empty").value("status"), "no_pending_tasks");
    QCOMPARE(events.first().at(0).toUuid(),
             agent.history().messages().at(1).id);
    QCOMPARE(events.first().at(3).toString(), "declared");
    QVERIFY(agent.history().buildContext());
    QTRY_VERIFY(scheduler.pending.first().owner.isNull());
  }

  void yieldAndMixedForeground() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Scheduler scheduler;
    Agent agent(server.model());
    QVERIFY(install(agent, scheduler));
    QSignalSpy finished(&agent, &Agent::finished);
    server.replies = {
        batch({call("yield", "all"), call("jni_metrics_async", "a"),
               call("jni_metrics_async", "b"), call("jni_metrics", "front")}),
        answer};
    QVERIFY(agent.start(question()));
    QTRY_COMPARE(scheduler.pending.size(), 3);
    QCOMPARE(agent.state(), Agent::State::WaitingTools);
    QCOMPARE(server.requests.size(), 1);
    scheduler.pending.at(2).done({{"front", 9}});
    QCOMPARE(agent.state(), Agent::State::Yielding);
    scheduler.pending.at(1).done({{"error", "synthetic"}});
    scheduler.pending.at(0).done({{"sample", 123}});
    QTRY_COMPARE(finished.size(), 1);
    auto results = output(server, "all").value("results").toArray();
    QCOMPARE(results.size(), 2);
    QCOMPARE(results.at(0).toObject().value("call_id"), "b");
    QCOMPARE(results.at(0).toObject().value("status"), "failed");
    QCOMPARE(results.at(1).toObject().value("call_id"), "a");
    QCOMPARE(results.at(1).toObject().value("status"), "completed");
    QCOMPARE(output(server, "front"), QJsonObject({{"front", 9}}));
    const auto &history = agent.history().messages();
    QCOMPARE(history.size(), 7);
    for (qsizetype i = 0; i < 4; ++i)
      QCOMPARE(history.at(i + 2).resultFor, history.at(1).calls.at(i).id);
  }

  void cancellationAndStaleHandles() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Scheduler scheduler;
    Agent agent(server.model());
    QVERIFY(install(agent, scheduler));
    QSignalSpy finished(&agent, &Agent::finished),
        canceled(&agent, &Agent::canceled);
    const auto request =
        batch({call("jni_metrics_async", "same"), call("yield", "collect")});
    const auto session = QUuid::createUuid();
    RunOptions opts{.sessionId = session};
    server.replies = {request};
    QVERIFY(agent.start(question(), opts));
    QTRY_COMPARE(agent.state(), Agent::State::Yielding);
    const auto view =
        TaskResultStore::restoreView(agent.taskSnapshot(), session);
    QVERIFY(view && view->size() == 1);
    const auto oldId = view->first().toObject().value("task_id").toString();
    const auto oldRun =
        QJsonDocument::fromJson(agent.taskSnapshot()).object().value("run_id");
    const auto old = scheduler.pending.first();
    agent.cancel();
    QCOMPARE(canceled.size(), 1);
    QVERIFY(old.token.stop_requested());
    QVERIFY(agent.history().buildContext());
    QVERIFY(!agent.start(agent.history(), opts));
    QVERIFY(TaskResultStore::restoreView(agent.taskSnapshot(), session)
                ->first()
                .toObject()
                .value("status") == "canceled");
    server.replies = {request, batch({call("monitor", "old", {{"id", oldId}})}),
                      answer};
    QVERIFY(agent.start(question(), opts));
    QTRY_COMPARE(agent.state(), Agent::State::Yielding);
    const auto recent = QJsonDocument::fromJson(agent.taskSnapshot()).object();
    QVERIFY(recent.value("run_id") != oldRun);
    const auto id = recent.value("tasks")
                        .toArray()
                        .first()
                        .toObject()
                        .value("task_id")
                        .toString();
    QVERIFY(!agent.cancelTask(oldId));
    old.done({{"error", "stale"}});
    QVERIFY(agent.cancelTask(id));
    QVERIFY(!agent.cancelTask(id));
    QVERIFY(scheduler.pending.last().token.stop_requested());
    scheduler.pending.last().done({{"error", "stale"}});
    QTRY_COMPARE(finished.size(), 1);
    QCOMPARE(output(server, "old").value("error"), "unknown_task");
    QCOMPARE(output(server, "collect")
                 .value("results")
                 .toArray()
                 .first()
                 .toObject()
                 .value("status"),
             "canceled");
    QVERIFY(!QJsonDocument(server.requests.last()).toJson().contains("stale"));
    QTRY_VERIFY(scheduler.pending.last().owner.isNull());
  }

  void timeoutAndEarlyFinish() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Scheduler scheduler;
    Agent agent(server.model());
    QVERIFY(install(agent, scheduler));
    QSignalSpy finished(&agent, &Agent::finished),
        failed(&agent, &Agent::failed);
    const auto start = call("jni_metrics_async", "a");
    server.replies = {batch({start, call("yield", "y")}), answer};
    QVERIFY(agent.start(question(), {.timeoutMs = 400}));
    QTRY_COMPARE(finished.size(), 1);
    const auto row =
        output(server, "y").value("results").toArray().first().toObject();
    QCOMPARE(row.value("status"), "failed");
    QCOMPARE(row.value("result").toObject().value("error"), "task_timeout");
    QVERIFY(scheduler.pending.first().token.stop_requested());
    server.replies = {batch({start}), answer};
    QVERIFY(agent.start(question()));
    QTRY_COMPARE(finished.size(), 2);
    QVERIFY(scheduler.pending.last().token.stop_requested());
    scheduler.pending.last().done({{"late", 4}});
    QCOMPARE(server.requests.size(), 4);
    const auto view = QJsonDocument::fromJson(agent.taskSnapshot())
                          .object()
                          .value("tasks")
                          .toArray();
    QCOMPARE(view.first().toObject().value("status"), "interrupted");
    server.replies = {batch({start}), batch({call("yield", "over")})};
    QVERIFY(agent.start(question(), {.maxToolRounds = 1}));
    QTRY_COMPARE(failed.size(), 1);
    QVERIFY(agent.history().buildContext());
    QCOMPARE(server.requests.size(), 6);
    QVERIFY(scheduler.pending.last().token.stop_requested());
  }

  void selectionChangedOrDestroyed() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Scheduler scheduler;
    auto agent = std::make_unique<Agent>(server.model());
    QVERIFY(install(*agent, scheduler));
    QSignalSpy canceled(agent.get(), &Agent::canceled);
    const auto request =
        batch({call("jni_metrics_async", "sample"), call("yield", "y")});
    server.replies = {request, request};
    bool current = true;
    QVERIFY(
        agent->start(question(), {.stillSelected = [&] { return current; }}));
    QTRY_COMPARE(agent->state(), Agent::State::Yielding);
    current = false;
    scheduler.pending.first().done({{"result", "stale"}});
    QCOMPARE(canceled.size(), 1);
    QCOMPARE(server.requests.size(), 1);
    QVERIFY(agent->history().buildContext());
    QVERIFY(!agent->taskSnapshot().contains("stale"));
    QVERIFY(agent->start(question()));
    QTRY_COMPARE(agent->state(), Agent::State::Yielding);
    agent.reset();
    QVERIFY(scheduler.pending.last().owner.isNull());
    QVERIFY(scheduler.pending.last().token.stop_requested());
    scheduler.pending.last().done({{"error", "late"}});
    QCOMPARE(server.requests.size(), 2);
  }

  void synchronousAndFailedDispatch() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Agent agent(server.model());
    int requests = 0;
    QVERIFY(agent.addAsyncTool({"jni_metrics", "", "{}"},
                               [&](QObject *owner, const QJsonObject &,
                                   std::stop_token, ToolCompletion done) {
                                 if (++requests == 1)
                                   throw 1;
                                 if (requests == 2) {
                                   owner->deleteLater();
                                   return;
                                 }
                                 done({{"value", requests}});
                                 throw 2;
                               }));
    QVERIFY(agent.addTaskAlias("jni_metrics"));
    QSignalSpy finished(&agent, &Agent::finished);
    server.replies = {
        batch({call("yield", "all"), call("jni_metrics_async", "a"),
               call("jni_metrics_async", "b"), call("jni_metrics_async", "c")}),
        batch({call("yield", "last")}), answer};
    QVERIFY(agent.start(question()));
    QTRY_COMPARE(finished.size(), 1);
    const auto results = output(server, "all").value("results").toArray();
    QCOMPARE(results.size(), 2);
    QCOMPARE(results.at(0).toObject().value("result").toObject().value("error"),
             "task_failed");
    QCOMPARE(results.at(1).toObject().value("result").toObject().value("value"),
             3);
    const auto last = output(server, "last").value("results").toArray();
    QCOMPARE(last.size(), 1);
    QCOMPARE(last.first().toObject().value("result").toObject().value("error"),
             "task_owner_gone");
  }

  void reviewedSubmissionIsNotCompletion() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Agent agent(server.model());
    int writes = 0;
    QVERIFY(agent.addReviewedTool(
        {"control_run", "", "{}"}, [&](const auto &, auto) {
          return ToolReview{"local", "private preview", "ok",
                            [&](QObject *, auto, ToolCompletion done) {
                              ++writes;
                              done({{"kind", "run"},
                                    {"action", "start"},
                                    {"status", "applied"},
                                    {"requestSubmitted", true}});
                              done({{"status", "applied"}, {"changed", true}});
                            }};
        }));
    QVERIFY(agent.addAsyncTool(
        {"run_status", "", "{}"},
        [](QObject *, const auto &, auto, ToolCompletion done) {
          done({{"phase", "Starting"}});
        }));
    connect(&agent, &Agent::reviewRequested, this,
            [&] { agent.reviewReply()(true); });
    QSignalSpy finished(&agent, &Agent::finished),
        receipts(&agent, &Agent::reviewFinished);
    const auto start = call("control_run", "s", {{"action", "start"}});
    server.replies = {
        batch({start}), batch({call("run_status", "check")}),
        batch({call("control_run", "other", {{"action", "stop"}})}), answer};
    const auto input = question();
    QVERIFY(agent.start(input));
    QTRY_COMPARE(finished.size(), 1);
    QCOMPARE(writes, 1);
    QCOMPARE(receipts.size(), 1);
    QCOMPARE(receipts.first().first().toJsonObject().value("status"),
             "applied");
    QCOMPARE(output(server, "s").value("status"), "submitted");
    QCOMPARE(output(server, "s").value("completed"), false);
    QCOMPARE(output(server, "check").value("phase"), "Starting");
    QVERIFY(output(server, "other").contains("error"));
    QVERIFY(!QJsonDocument(server.requests.last())
                 .toJson()
                 .contains("private preview"));
    QVERIFY(!agent.start(input));
    const auto snapshot = TaskResultStore::restoreView(
        agent.taskSnapshot(), input.messages().first().id);
    QVERIFY(snapshot && snapshot->size() == 1);
    QCOMPARE(snapshot->first().toObject().value("status"), "submitted");
  }

  void approvalIsScopedAndMutationCannotReplay() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Agent agent(server.model());
    QList<ApprovalReply> approvals;
    QList<ToolCompletion> changes;
    QVERIFY(agent.addReviewedTool(
        {"manage_instance", "", "{}"}, [&](const auto &, auto) {
          return ToolReview{"preview", "only here", "ok",
                            [&](QObject *, auto, ToolCompletion done) {
                              changes.append(std::move(done));
                            }};
        }));
    connect(&agent, &Agent::reviewRequested, this,
            [&] { approvals.append(agent.reviewReply()); });
    QSignalSpy finished(&agent, &Agent::finished);
    const auto first =
        call("manage_instance", "first", {{"action", "configuration"}});
    // 另一条助手消息可以复用调用 ID，仍须独立批准。
    const auto second =
        call("manage_instance", "first", {{"action", "snapshot"}});
    auto retry = first;
    retry["call_id"] = "retry";
    retry["arguments"] = R"({  "action" : "configuration"  })";
    const auto h = question();
    server.replies = {batch({first}), batch({second}), batch({retry}), answer};
    QVERIFY(agent.start(h));
    QTRY_COMPARE(approvals.size(), 1);
    QCOMPARE(agent.state(), Agent::State::WaitingReview);
    const auto old = approvals.first();
    old(true);
    QCOMPARE(agent.state(), Agent::State::Applying);
    QCOMPARE(changes.size(), 1);
    const auto committed = changes.first();
    committed({{"status", "applied"}});
    QTRY_COMPARE(approvals.size(), 2);
    old(true);
    old(false);
    committed({{"status", "failed"}});
    QCOMPARE(changes.size(), 1);
    QCOMPARE(agent.state(), Agent::State::WaitingReview);
    approvals.last()(true);
    QCOMPARE(changes.size(), 2);
    changes.last()({{"status", "applied"}});
    QTRY_COMPARE(finished.size(), 1);
    QCOMPARE(approvals.size(), 2);
    QVERIFY(output(server, "retry").contains("error"));
    QVERIFY(!agent.start(h));
    QVERIFY(!agent.reviewReply());

    auto next = agent.history();
    QVERIFY(next.append({Role::User, "new explicit request"}));
    server.replies = {batch({first}), answer};
    QVERIFY(agent.start(next));
    QTRY_COMPARE(approvals.size(), 3);
    old(true);
    QCOMPARE(changes.size(), 2);
    approvals.last()(false);
    QTRY_COMPARE(finished.size(), 2);
    QCOMPARE(output(server, "first").value("status"), "declined");
  }

  void interruptedMutationIsUnknown() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Agent agent(server.model());
    ToolCompletion pending;
    QVERIFY(agent.addReviewedTool(
        {"manage_instance", "", "{}"}, [&](const auto &, auto) {
          return ToolReview{"preview", "", "",
                            [&](QObject *, auto, ToolCompletion done) {
                              pending = std::move(done);
                            }};
        }));
    connect(&agent, &Agent::reviewRequested, this,
            [&] { agent.reviewReply()(true); });
    QSignalSpy receipts(&agent, &Agent::reviewFinished);
    const auto h = question();
    server.replies = {batch({call("manage_instance", "do")})};
    QVERIFY(agent.start(h));
    QTRY_COMPARE(agent.state(), Agent::State::Applying);
    agent.cancel();
    QVERIFY(agent.history().buildContext());
    const auto unknown =
        QJsonDocument::fromJson(agent.history().messages().last().text.toUtf8())
            .object();
    QCOMPARE(unknown.value("status"), "interrupted");
    QCOMPARE(unknown.value("completed"), false);
    QVERIFY(!unknown.contains("changed"));
    QVERIFY(!agent.start(h));
    QVERIFY(!agent.start(agent.history()));
    pending({{"status", "applied"}});
    QCOMPARE(receipts.size(), 0);
    QCOMPARE(server.requests.size(), 1);
    auto view = TaskResultStore::restoreView(agent.taskSnapshot(),
                                             h.messages().first().id);
    QVERIFY(view && view->size() == 1);
    QCOMPARE(view->first().toObject().value("status"), "interrupted");
  }

  void pendingTasksKeepExclusiveToolsOut() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Scheduler scheduler;
    Agent agent(server.model());
    QVERIFY(install(agent, scheduler));
    QVERIFY(agent.addReviewedTool(
        {"manage_instance", "", "{}"}, [](const auto &, auto) {
          return ToolReview{"preview", "", "",
                            [](QObject *, auto, ToolCompletion done) {
                              done({{"status", "applied"}});
                            }};
        }));
    QVERIFY(
        agent.addAsyncTool({"ask_user", "", "{}"}, scheduler.sample(), true));
    QSignalSpy approved(&agent, &Agent::reviewRequested),
        finished(&agent, &Agent::finished);
    server.replies = {batch({call("jni_metrics_async", "a")}),
                      batch({call("ask_user", "q")}),
                      batch({call("manage_instance", "blocked")}),
                      batch({call("yield", "y")}),
                      batch({call("manage_instance", "ok")}),
                      answer};
    QVERIFY(agent.start(question()));
    QTRY_COMPARE(agent.state(), Agent::State::Yielding);
    QCOMPARE(scheduler.pending.size(), 1);
    QCOMPARE(approved.size(), 0);
    QVERIFY(output(server, "q").contains("error"));
    QVERIFY(output(server, "blocked").contains("error"));
    scheduler.pending.first().done({{"sample", 42}});
    QTRY_COMPARE(approved.size(), 1);
    agent.reviewReply()(true);
    QTRY_COMPARE(finished.size(), 1);
    QCOMPARE(output(server, "ok").value("status"), "applied");
  }

  void reentrantForegroundCompletion() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Scheduler scheduler;
    Agent agent(server.model());
    QVERIFY(install(agent, scheduler));
    connect(&agent, &Agent::toolCallChanged, this,
            [&](QUuid, QString callId, QString, QString state, QString) {
              if (callId == "first" && state == "completed")
                scheduler.pending.last().done({{"sample", 2}});
            });
    server.replies = {
        batch({call("jni_metrics", "first"), call("jni_metrics", "second")})};
    QVERIFY(agent.start(question()));
    QTRY_COMPARE(scheduler.pending.size(), 2);
    scheduler.pending.first().done({{"sample", 1}});
    QTRY_VERIFY(server.requests.size() >= 2);
    QCOMPARE(server.requests.size(), 2);
    QCOMPARE(output(server, "first").value("sample"), 1);
    QCOMPARE(output(server, "second").value("sample"), 2);
    agent.cancel();
  }

  void geminiLocalIdsStayLocal() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Scheduler scheduler;
    Agent agent(server.model(Protocol::Gemini));
    QVERIFY(install(agent, scheduler));
    server.replies = {
        R"({"candidates":[{"finishReason":"STOP","content":{"parts":[{"functionCall":{"name":"jni_metrics_async","args":{}},"thoughtSignature":"opaque"},{"functionCall":{"name":"yield","args":{},"id":"collect"}}]}}]})",
        R"({"candidates":[{"finishReason":"STOP","content":{"parts":[{"text":"done"}]}}]})"};
    QSignalSpy finished(&agent, &Agent::finished);
    QVERIFY(agent.start(question()));
    QTRY_COMPARE(agent.state(), Agent::State::Yielding);
    const auto local = agent.history().messages().last().calls.first();
    QVERIFY(local.localId && !local.id.isEmpty());
    scheduler.pending.first().done({{"sample", 6}});
    QTRY_COMPARE(finished.size(), 1);
    const auto payload = QJsonDocument(server.requests.last()).toJson();
    QVERIFY(!payload.contains(local.id.toUtf8()));
    QVERIFY(payload.contains("opaque"));
    const auto parts = server.requests.last()
                           .value("contents")
                           .toArray()
                           .last()
                           .toObject()
                           .value("parts")
                           .toArray();
    QCOMPARE(parts.size(), 2);
    const auto submit =
        parts.first().toObject().value("functionResponse").toObject();
    const auto collect =
        parts.last().toObject().value("functionResponse").toObject();
    QVERIFY(!submit.contains("id"));
    QCOMPARE(collect.value("id"), "collect");
    const auto parse = [](QJsonObject item) {
      return QJsonDocument::fromJson(item.value("response")
                                         .toObject()
                                         .value("output")
                                         .toString()
                                         .toUtf8())
          .object();
    };
    const auto receipt = parse(submit);
    const auto result =
        parse(collect).value("results").toArray().first().toObject();
    QCOMPARE(receipt.value("status"), "submitted");
    QCOMPARE(result.value("task_id"), receipt.value("task_id"));
    QCOMPARE(result.value("result").toObject().value("sample"), 6);
  }

  void fullQueueRejectsBeforeDispatch() {
    Server server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    Scheduler scheduler;
    Agent agent(server.model());
    QVERIFY(install(agent, scheduler));
    QSignalSpy finished(&agent, &Agent::finished);
    QJsonArray items;
    for (int i = 0; i < TaskResultStore::maxPending; ++i)
      items.append(call("jni_metrics_async", QString::number(i)));
    server.replies = {batch(items),
                      batch({call("jni_metrics_async", "overflow"),
                             call("yield", "malformed", {{"extra", 1}})}),
                      batch({call("yield", "all")}), answer};
    QVERIFY(agent.start(question()));
    QTRY_COMPARE(agent.state(), Agent::State::Yielding);
    QCOMPARE(scheduler.pending.size(), TaskResultStore::maxPending);
    QVERIFY(output(server, "overflow").contains("error"));
    QCOMPARE(output(server, "malformed").value("error"), "invalid_arguments");
    for (int i = scheduler.pending.size() - 1; i >= 0; --i)
      scheduler.pending.at(i).done({{"sample", i}});
    QTRY_COMPARE(finished.size(), 1);
    QCOMPARE(server.requests.size(), 4);
    const auto results = output(server, "all").value("results").toArray();
    QCOMPARE(results.size(), TaskResultStore::maxPending);
    for (qsizetype i = 0; i < results.size(); ++i)
      QCOMPARE(results.at(i).toObject().value("call_id"),
               QString::number(results.size() - i - 1));
  }
};

QTEST_GUILESS_MAIN(AgentTaskTest)
#include "AgentTaskTest.moc"
