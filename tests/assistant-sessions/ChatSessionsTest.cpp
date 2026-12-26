#include "Fixture.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QtTest>
using namespace session_fixture;

class ChatSessionsTest final : public QObject {
  Q_OBJECT
private slots:
  void memoryByDefault() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ChatSessions store;
    QVERIFY(!store.configure({7, true}));
    QVERIFY(store.open(QDir(dir.path())));
    QCOMPARE(store.retention().days, 0);
    QVERIFY(!store.configure({0, true}));
    QVERIFY(!store.configure({-1, false}));
    QVERIFY(!store.configure({365, true}));
    QVERIFY(store.create(model(), nullptr));
    const auto id = store.selectedId();
    QVERIFY(!id.isNull());
    QVERIFY(store.setDraft(id, "未完成的提问", model()));
    QVERIFY(turn(store, "聊天问题", "普通回复"));
    QCOMPARE(store.selected()->title, "聊天问题");
    QVERIFY(store.selected()->draft.isEmpty());
    QVERIFY(!QFile::exists(path(dir)));
    QVERIFY(store.select({}));
    QVERIFY(!store.selected());
    QVERIFY(store.select(id));
    QVERIFY(!store.remove(QUuid::createUuid()));
    QVERIFY(store.remove(id));
    QVERIFY(!store.selected() && store.search().isEmpty());
    QVERIFY(!QFile::exists(path(dir)));
  }

  void blankPagesDoNotEvictHistory() {
    ChatSessions store;
    QVERIFY(store.create(model(), nullptr));
    const auto original = store.selectedId();
    QVERIFY(turn(store, "retain this", "ok"));
    for (int i = 0; i <= ChatSessions::maxSessions; ++i) {
      QVERIFY(store.select({}));
      QVERIFY(store.create(model(), nullptr));
    }
    QCOMPARE(store.search().size(), 2);
    QVERIFY(store.find(original));
    const auto draft = store.selectedId();
    QVERIFY(store.setDraft(draft, "in progress", model()));
    QVERIFY(store.select(original));
    QVERIFY(store.find(draft));
    QCOMPARE(store.find(draft)->draft, "in progress");
    QVERIFY(store.create(model(), nullptr));
    const auto title = store.selectedId();
    QVERIFY(store.rename(title, "planned task", model()));
    QVERIFY(store.select(original));
    QVERIFY(store.find(title));
    QCOMPARE(store.search().size(), 3);
  }

  void roundTripAndBindings() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir profile(dir.path());
    QVERIFY(profile.mkpath("one/demo") && profile.mkpath("two/demo"));
    const auto first = instance(QDir(dir.filePath("one/demo")));
    const auto second = instance(QDir(dir.filePath("two/demo")));
    ChatSessions store;
    QVERIFY(store.open(profile));
    QVERIFY(store.configure({30, true}));
    QVERIFY(store.create(model(), &first));
    const auto a = store.selectedId();
    QVERIFY(turn(store, "如何调整内存", "Java 堆大小"));
    QVERIFY(store.setDraft(a, "待发第一条", model()));
    QVERIFY(store.rename(a, "渲染距离", model()));
    QVERIFY(store.create(model(), &second));
    const auto b = store.selectedId();
    QVERIFY(b != a);
    QVERIFY(store.setDraft(b, "待发第二条", model()));
    QVERIFY(store.select(a));
    const auto data = read(dir);
    QVERIFY(!data.isEmpty());
    QVERIFY(!data.contains(dir.path().toUtf8()) &&
            !data.contains("model.invalid"));
#ifndef Q_OS_WIN
    QVERIFY(!(QFile::permissions(path(dir)) &
              (QFileDevice::ReadGroup | QFileDevice::ReadOther)));
#endif
    ChatSessions restored;
    QVERIFY(restored.open(profile));
    QCOMPARE(restored.selectedId(), a);
    QCOMPARE(restored.search("JAVA"), QList<QUuid>{a});
    QCOMPARE(restored.search("渲染"), QList<QUuid>{a});
    QCOMPARE(restored.search("demo").size(), 2);
    QCOMPARE(restored.search("第二"), QList<QUuid>{b});
    QCOMPARE(restored.selected()->draft, "待发第一条");
    QCOMPARE(restored.find(b)->draft, "待发第二条");
    auto scope = restored.selected()->scope;
    QVERIFY(scope.matches(model(), &first));
    QVERIFY(!scope.matches(model(), &second));
    QVERIFY(!scope.matches(model(), nullptr));
    auto other = model();
    other.baseUrl = QUrl("https://other.invalid/v1");
    QVERIFY(!scope.matches(other, &first));
    other = model();
    other.name = "different";
    QVERIFY(!scope.matches(other, &first));
    other = model();
    other.protocol = Protocol::Gemini;
    QVERIFY(!scope.matches(other, &first));
    QVERIFY(profile.rename("one/demo", "one/moved"));
    QVERIFY(profile.mkpath("one/demo"));
    const auto replacement = instance(QDir(dir.filePath("one/demo")));
    QVERIFY(!scope.matches(model(), &first));
    QVERIFY(!scope.matches(model(), &replacement));
    QVERIFY(restored.remove(a));
    QVERIFY(!restored.selected() && restored.find(b));
    QVERIFY(!read(dir).contains(QStringLiteral("渲染").toUtf8()));
    QVERIFY(restored.open(profile));
    QVERIFY(!restored.selected() && !restored.find(a) && restored.find(b));
  }

  void turnIsolationAndInterruption() {
    QTemporaryDir dir;
    QDir profile(dir.path());
    ChatSessions live;
    QVERIFY(live.open(profile));
    QVERIFY(live.configure({7, true}));
    QVERIFY(live.create(model(), nullptr));
    const auto id = live.selectedId();
    History history;
    QVERIFY(history.append({Role::User, "first question"}));
    QVERIFY(live.begin(id, history.messages().last(), model()));
    QVERIFY(!live.begin(id, history.messages().last(), model()));
    QVERIFY(live.selected()->turns.last().interrupted);
    ChatSessions reopened;
    QVERIFY(reopened.open(profile));
    QVERIFY(reopened.selected()->turns.last().interrupted);
    QVERIFY(history.append({Role::Assistant, "old answer"}));
    QVERIFY(!reopened.finish(id, history, model()));
    QVERIFY(live.create(model(), nullptr));
    const auto next = live.selectedId();
    QVERIFY(!live.finish(id, history, model()));
    QVERIFY(!live.setDraft(id, "late draft", model()));
    QVERIFY(live.selected()->turns.isEmpty());
    QVERIFY(live.select(id));
    QVERIFY(!live.finish(id, history, model()));
    History fresh;
    QVERIFY(fresh.append({Role::User, "second question"}));
    QVERIFY(live.begin(id, fresh.messages().last(), model()));
    QVERIFY(!live.finish(id, history, model()));
    QVERIFY(!live.finish(id, fresh, model()));
    QVERIFY(fresh.append({Role::Assistant, "right answer"}));
    QVERIFY(!live.finish(next, fresh, model()));
    QVERIFY(live.finish(id, fresh, model()));
    QVERIFY(!live.finish(id, fresh, model()));
    QCOMPARE(live.selected()->turns.size(), 2);
    QVERIFY(!live.selected()->turns.last().interrupted);
    QVERIFY(!read(dir).contains("old answer"));
    QVERIFY(read(dir).contains("right answer"));
  }

  void privateFieldsAndTools() {
    QTemporaryDir dir;
    QDir profile(dir.path());
    QVERIFY(profile.mkpath("synth"));
    auto target = instance(QDir(dir.filePath("synth")));
    target.name = "fake-member";
    ChatSessions store;
    QVERIFY(store.open(profile));
    QVERIFY(store.configure({7, true}));
    QVERIFY(store.create(model(), &target));
    const auto id = store.selectedId();
    QVERIFY(store.selected()->scope.instanceName.isEmpty());
    QVERIFY(!store.rename(id, "not-a-real-k", model()));
    for (const auto &s :
         QStringList{"short-refresh",
                     "fake-label",
                     "fake-member",
                     "not-a-real-k",
                     "access_token=ABCD",
                     "Bearer abc",
                     "x@fake.invalid",
                     "[12:29:00] [Render thread/INFO] [CHAT] private",
                     "ERROR example",
                     "C:\\Users\\Test\\private",
                     "/home/example/doc",
                     "Cookie: m=demo",
                     "sk-unit-demo-0123456",
                     "thoughtSignature",
                     "密钥内容",
                     "2026-12-24 09:48:45 [Server thread/INFO]: private",
                     "server [main/WARN] private",
                     "04:20:55 private message",
                     "thought_signature: hidden",
                     "replay_scope: hidden",
                     "验证码 123456",
                     QString(17000, u'字')}) {
      QVERIFY(store.setDraft(id, "earlier", model()));
      QVERIFY(store.setDraft(id, s, model()));
      QVERIFY(store.selected()->draft.isEmpty());
      QVERIFY(!read(dir).contains(s.toUtf8()));
    }
    QVERIFY(turn(store, "short-refresh", "copied output"));
    QVERIFY(store.selected()->turns.last().question.isEmpty());
    QVERIFY(store.selected()->turns.last().answer.isEmpty());
    QVERIFY(turn(store, "正常提问", "not-a-real-k"));
    QVERIFY(store.selected()->turns.last().answer.isEmpty());
    History history;
    QVERIFY(history.append({Role::System, "hidden instructions"}));
    QVERIFY(history.append({Role::Developer, "hidden developer"}));
    QVERIFY(history.append({Role::User, "查看错误摘要"}));
    QVERIFY(store.begin(id, history.messages().last(), model()));
    Message call{Role::Assistant,
                 "invisible text",
                 {{"tool-marker", "read_log_errors", "hidden args"}}};
    call.replay = "hidden replay";
    call.replayScope = "hidden service";
    QVERIFY(history.append(call));
    QVERIFY(history.append({Role::Tool, "private result", {}, "tool-marker"}));
    Message response{Role::Assistant, "echoed log"};
    response.replay = "hidden signature";
    QVERIFY(history.append(response));
    QVERIFY(store.finish(id, history, model()));
    QVERIFY(history.append({Role::User, "然后呢"}));
    QVERIFY(store.begin(id, history.messages().last(), model()));
    QVERIFY(history.append({Role::Assistant, "echoed again"}));
    QVERIFY(store.finish(id, history, model()));
    const auto data = read(dir);
    for (auto forbidden :
         {"not-a-real-k", "fake-member", "fake-label", "short-refresh",
          "hidden", "invisible", "tool-marker", "private result", "echoed",
          "copied output", "read_log_errors", "approval", "replay", "account"})
      QVERIFY2(!data.contains(forbidden), forbidden);
    QVERIFY(data.contains(QStringLiteral("然后呢").toUtf8()));
  }

  void privacyAndRetention() {
    QTemporaryDir dir;
    QDir profile(dir.path());
    ChatSessions store;
    QVERIFY(store.open(profile));
    QVERIFY(store.configure({90, false}));
    QVERIFY(store.create(model(), nullptr));
    const auto id = store.selectedId();
    QVERIFY(turn(store, "retained", "retained response"));
    QVERIFY(store.setDraft(id, "draft marker", model()));
    QVERIFY(!read(dir).contains("draft marker"));
    QVERIFY(store.configure({90, true}));
    QVERIFY(read(dir).contains("draft marker"));
    QVERIFY(store.configure({30, false}));
    QVERIFY(!read(dir).contains("draft marker"));
    QCOMPARE(store.selected()->draft, "draft marker");
    auto root = QJsonDocument::fromJson(read(dir)).object();
    auto row = root["sessions"].toArray().first().toObject();
    row["updatedMs"] = QDateTime::currentMSecsSinceEpoch() - 8 * 86400000LL;
    root["sessions"] = QJsonArray{row};
    QVERIFY(write(dir, QJsonDocument(root).toJson()));
    QVERIFY(store.open(profile));
    QVERIFY(store.selected()->draft.isEmpty());
    QVERIFY(store.configure({7, false}));
    QVERIFY(store.search().isEmpty() && !store.selected());
    QVERIFY(!read(dir).contains("retained"));
    QVERIFY(store.create(model(), nullptr));
    QVERIFY(turn(store, "persisted", "another answer"));
    QVERIFY(store.configure({0, false}));
    QVERIFY(!read(dir).contains("persisted"));
    QVERIFY(store.selected());
    QVERIFY(store.open(profile));
    QVERIFY(!store.selected() && store.search().isEmpty());
    QCOMPARE(store.retention().days, 0);
  }

  void independentProfiles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto current = model();
    ChatModelRef primary(current, QUuid::createUuid());
    ChatModelRef secondary(current, QUuid::createUuid());
    ChatSessions store;
    QVERIFY(store.open(QDir(dir.path())));
    QVERIFY(store.configure({7, true}));
    QVERIFY(store.create(primary, nullptr));
    const auto id = store.selectedId();
    QVERIFY(store.setDraft(id, "first profile", primary));
    QVERIFY(!store.setDraft(id, "second profile", secondary));
    QVERIFY(!store.begin(id, {Role::User, "incorrect profile"}, secondary));
    QVERIFY(store.open(QDir(dir.path())));
    QVERIFY(store.selected()->scope.matches(primary, nullptr));
    QVERIFY(!store.selected()->scope.matches(secondary, nullptr));
    QVERIFY(!store.selected()->scope.matches(current, nullptr));
    QVERIFY(!read(dir).contains(
        primary.profileId.toString(QUuid::WithoutBraces).toUtf8()));
  }

  void migration() {
    QTemporaryDir dir;
    QDir profile(dir.path());
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QJsonArray messages{
        QJsonObject{{"role", "user"}, {"text", "legacy question"}},
        QJsonObject{{"role", "assistant"},
                    {"text", "legacy answer"},
                    {"replay", "omit"}},
        QJsonObject{{"role", "user"}, {"text", "legacy pending"}},
        QJsonObject{{"role", "tool"}, {"text", "omit tool"}}};
    QJsonObject row{{"id", id},
                    {"title", "old title"},
                    {"draft", "old draft"},
                    {"messages", messages},
                    {"approved", true},
                    {"path", "omit path"},
                    {"updatedMs", QDateTime::currentMSecsSinceEpoch()}};
    QJsonObject root{{"version", 1},
                     {"days", 30},
                     {"drafts", false},
                     {"selected", id},
                     {"sessions", QJsonArray{row}}};
    auto broken = root;
    auto malformed = row;
    malformed["messages"] =
        QJsonArray{QJsonObject{{"role", "user"}, {"text", 123}}};
    broken["sessions"] = QJsonArray{malformed};
    const auto original = QJsonDocument(broken).toJson();
    QVERIFY(write(dir, original));
    ChatSessions store;
    QVERIFY(!store.open(profile));
    QCOMPARE(read(dir), original);
    QVERIFY(write(dir, QJsonDocument(root).toJson()));
    QVERIFY(store.open(profile));
    QCOMPARE(store.selectedId(), QUuid(id));
    QCOMPARE(store.selected()->turns.size(), 2);
    QCOMPARE(store.selected()->turns.first().answer, "legacy answer");
    QVERIFY(store.selected()->turns.last().interrupted);
    QVERIFY(!store.selected()->scope.matches(model(), nullptr));
    const auto data = read(dir);
    QCOMPARE(QJsonDocument::fromJson(data).object()["version"].toInt(), 2);
    QVERIFY(!data.contains("omit") && !data.contains("approved") &&
            !data.contains("old draft") && !data.contains("replay"));
    QVERIFY(store.open(profile));
    QCOMPARE(read(dir), data);
  }

  void noClobber() {
    QTemporaryDir dir;
    QDir profile(dir.path());
    ChatSessions first, second;
    QVERIFY(first.open(profile));
    QVERIFY(first.configure({30, true}));
    QVERIFY(first.create(model(), nullptr));
    const auto id = first.selectedId();
    QVERIFY(second.open(profile));
    auto before = read(dir);
    QLockFile lock(path(dir) + ".lock");
    QVERIFY(lock.tryLock(0));
    QVERIFY(!first.rename(id, "blocked", model()));
    QVERIFY(first.selected()->title.isEmpty());
    QCOMPARE(read(dir), before);
    lock.unlock();
    QVERIFY(first.rename(id, "winner", model()));
    before = read(dir);
    QVERIFY(!second.remove(id));
    QVERIFY(second.selected());
    QCOMPARE(read(dir), before);
    const auto old = QJsonDocument::fromJson(before).object();
    auto duplicate = old;
    auto items = duplicate["sessions"].toArray();
    items.append(items.first());
    duplicate["sessions"] = items;
    for (const auto &broken : QList<QByteArray>{
             QByteArray("{"), QByteArray("{}"), QByteArray(R"({"version":99})"),
             QJsonDocument(duplicate).toJson(),
             QByteArray(4 * 1024 * 1024 + 1, 'x')}) {
      QVERIFY(write(dir, broken));
      QVERIFY(!first.open(profile));
      QCOMPARE(first.selected()->title, "winner");
      QVERIFY(!first.remove(id));
      QCOMPARE(read(dir), broken);
    }
  }

  void linksAndReplacement() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir root(dir.path());
    QVERIFY(root.mkpath("cfg"));
    const QDir cfg(root.filePath("cfg"));
    const auto file = cfg.filePath("assistant-sessions.json");
    ChatSessions store;
    QVERIFY(store.open(cfg));
    QVERIFY(store.configure({7, false}));
    const auto link = root.filePath("second-link");
    QVERIFY(createHardLink(QFileInfo(file).filesystemFilePath(),
                           QFileInfo(link).filesystemFilePath()));
    QVERIFY(!store.open(cfg));
    QVERIFY(!store.create(model(), nullptr));
    QVERIFY(root.rename("cfg", "old") && root.mkpath("cfg"));
    QVERIFY(!store.create(model(), nullptr));
    QVERIFY(!QFile::exists(file));
#ifndef Q_OS_WIN
    QVERIFY(QFile::link(link, file));
    ChatSessions linked;
    QVERIFY(!linked.open(cfg));
    QVERIFY(!linked.hasProfile());
#endif
  }

  void bounded() {
    ChatSessions store;
    QVERIFY(store.create(model(), nullptr));
    auto first = store.selectedId();
    for (int i = 0; i < ChatSessions::maxTurns + 1; ++i)
      QVERIFY(turn(store, QString::number(i), "done"));
    QCOMPARE(store.selected()->turns.size(), ChatSessions::maxTurns);
    QCOMPARE(store.selected()->turns.first().question, "1");
    for (int i = 0; i < ChatSessions::maxSessions; ++i) {
      QVERIFY(store.create(model(), nullptr));
      QVERIFY(store.rename(store.selectedId(), QString::number(i), model()));
    }
    QCOMPARE(store.search().size(), ChatSessions::maxSessions);
    QVERIFY(!store.find(first));
  }
};

QTEST_GUILESS_MAIN(ChatSessionsTest)
#include "ChatSessionsTest.moc"
