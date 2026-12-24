#include "Agent/Context.hpp"
#include <QtTest>

using namespace zml::agent;

class ContextTest : public QObject {
  Q_OBJECT
private slots:
  void identityAndInjection() {
    History h;
    Message user{Role::User, "hello"};
    user.id = {};
    QVERIFY(h.append({Role::System, "rules"}));
    QVERIFY(h.append(user));
    QVERIFY(h.append(h.messages().last()));
    QVERIFY(!h.messages()[1].id.isNull());
    QVERIFY(h.messages()[1].id != h.messages()[2].id);
    auto r = h.buildContext({.foreground = "instance"});
    QVERIFY(r);
    QCOMPARE(r->messages[1].role, Role::Developer);
    QCOMPARE(r->messages[2].id, h.messages()[1].id);
    QCOMPARE(h.messages().size(), 3);
  }

  void parallelCalls() {
    History h;
    ContextOptions opts{.tools = {{"inspect", "read", "{}"}},
                        .requiredTool = "inspect"};
    QVERIFY(h.append({Role::User, "check"}));
    QCOMPARE(h.buildContext(opts)->requiredTool, "inspect");
    ToolCall a{"a", "inspect", "{}"}, b{"b", "inspect", "{}"};
    QVERIFY(!h.append({Role::Assistant, {}, {a, a}}));
    QVERIFY(h.append({Role::Assistant, {}, {a, b}}));
    QVERIFY(!h.append({Role::User, "next"}));
    QVERIFY(h.append({Role::Tool, "ok", {}, "b"}));
    QVERIFY(!h.append({Role::Tool, "ok", {}, "b"}));
    QCOMPARE(h.buildContext(opts).error(), ContextError::PendingTools);
    QVERIFY(h.append({Role::Tool, "ok", {}, "a"}));
    QVERIFY(h.buildContext(opts)->requiredTool.isEmpty());
    QVERIFY(h.append({Role::User, "again"}));
    opts.tools.clear();
    QCOMPARE(h.buildContext(opts).error(), ContextError::UnknownTool);
  }

  void budget() {
    History h;
    QVERIFY(h.append({Role::System, "rules"}));
    QVERIFY(h.append({Role::User, "old"}));
    QVERIFY(h.append({Role::Assistant, {}, {{"1", "inspect", "{}"}}}));
    QVERIFY(h.append({Role::Tool, QString(500, 'x'), {}, "1"}));
    QVERIFY(h.append({Role::Developer, "keep"}));
    QVERIFY(h.append({Role::User, "当前"}));
    auto r = h.buildContext({.window = 128});
    QVERIFY(r);
    QCOMPARE(r->omittedMessages, 3);
    QCOMPARE(r->messages.size(), 3);
    QCOMPARE(r->messages[1].text, "keep");
    QCOMPARE(r->messages.last().text, "当前");
    QCOMPARE(h.messages().size(), 6);
    QVERIFY(h.buildContext({.window = r->estimated + 1, .reserve = 1}));
    QCOMPARE(h.buildContext({.window = r->estimated, .reserve = 1}).error(),
             ContextError::TooLarge);
    QCOMPARE(h.buildContext({.window = 10, .reserve = 11}).error(),
             ContextError::TooLarge);
  }
};

QTEST_APPLESS_MAIN(ContextTest)
#include "ContextTest.moc"
