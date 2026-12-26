#include "Gui/AssistantTranscript.hpp"
#include "AssistantToolFeed_p.hpp"
#include "Gui/AssistantApprovalMenu.hpp"
#include <QClipboard>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QScopeGuard>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextEdit>
#include <QTextTable>
#include <QTreeWidget>
#include <QtTest>
#if __has_include(<QtTest/qtestwheel.h>)
#include <QtTest/qtestwheel.h>
#endif

using View = AssistantTranscript;
using Role = View::Speaker;
using State = View::ToolState;

namespace {
QFrame *findCall(View &view, const QUuid &batch, const QString &call) {
  for (auto *group : view.findChildren<QFrame *>("toolHistory")) {
    if (group->property("toolMessageId").toUuid() != batch)
      continue;
    for (auto *row : group->findChildren<QFrame *>("toolCall"))
      if (row->property("toolCallId").toString() == call)
        return row;
  }
  return nullptr;
}

State stateOf(const QFrame *row) {
  return State(row->property("toolState").toInt());
}
} // namespace

class AssistantTranscriptTest final : public QObject {
  Q_OBJECT
private slots:
  void initTestCase() {
    QCOMPARE(QGuiApplication::platformName(), "offscreen");
  }

  void stream() {
    View view;
    view.resize(500, 300);
    view.show();
    QVERIFY(view.isEmpty());
    view.appendMessage(Role::User, "**keep**");
    view.appendDelta("par");
    view.appendDelta("tial");
    QTRY_COMPARE(view.toPlainText(), "**keep**\n\npartial");
    view.finishMessage("**final**");
    QCOMPARE(view.toPlainText(), "**keep**\n\nfinal");
    QCOMPARE(view.findChildren<QTextEdit *>().size(), 2);
    view.appendDelta("next");
    view.interruptReply("stopped", true);
    QCOMPARE(view.toPlainText(), "**keep**\n\nfinal\n\nnext\n\nstopped");
    view.appendDelta("stale");
    view.clear();
    QVERIFY(view.isEmpty());
    QTest::qWait(60);
    QVERIFY(view.toPlainText().isEmpty());
  }

  void safeMarkdownAndCopy() {
    int fetched = 0;
    auto original = QTextDocument::defaultResourceProvider();
    const auto restore = qScopeGuard(
        [&] { QTextDocument::setDefaultResourceProvider(original); });
    QTextDocument::setDefaultResourceProvider([&](const QUrl &) {
      ++fetched;
      return QVariant{};
    });
    const QString source =
        "# 标题\n\n**强调** [只读](https://example.invalid/ \"tip\") "
        "[link](javascript:fake) ![占位](https://example.invalid/image.png) "
        "![local](file:///zml-synthetic/missing.png) "
        "![inline](data:image/png,AA)\n\n"
        "<img src='qrc:/missing'> <script>alert('literal')</script>\n\n"
        "```cpp\nif (a < b) return 42;\n```\n\n"
        "| 项目 | 值 |\n| --- | --- |\n| 游戏 | 1.21 |";
    View view;
    view.resize(420, 460);
    view.show();
    view.appendMessage(Role::Assistant, source);
    auto *body = view.findChild<QTextEdit *>("assistantMessageBody");
    QVERIFY(body && body->isReadOnly() && !body->acceptDrops());
    QTRY_VERIFY(body->isVisible());
    QVERIFY(!(body->textInteractionFlags() & Qt::LinksAccessibleByMouse));
    QVERIFY(!(body->textInteractionFlags() & Qt::LinksAccessibleByKeyboard));
    const auto plain = view.toPlainText();
    QVERIFY2(plain.contains("if (a < b) return 42;"), qPrintable(plain));
    QVERIFY(plain.contains("标题") && plain.contains("强调"));
    QVERIFY(!plain.contains("example.invalid") &&
            !plain.contains("javascript:"));
    QVERIFY(plain.contains("占位") && plain.contains("local"));
    QVERIFY(plain.contains("<script>") && plain.contains("qrc:/missing"));
    auto *doc = body->document();
    QVERIFY(doc->find("强调").charFormat().fontWeight() >= QFont::DemiBold);
    auto *table = doc->find("游戏").currentTable();
    QVERIFY(table && table->rows() == 2 && table->columns() == 2);
    for (auto block = doc->begin(); block.isValid(); block = block.next()) {
      for (auto frag = block.begin(); !frag.atEnd(); ++frag) {
        const auto fmt = frag.fragment().charFormat();
        QVERIFY(!fmt.isImageFormat() && !fmt.isAnchor());
        QVERIFY(fmt.anchorHref().isEmpty() && fmt.toolTip().isEmpty());
      }
    }
    QVERIFY(!view.grab().isNull());
    QCOMPARE(fetched, 0);
    body->setTextCursor(doc->find("只读"));
    body->copy();
    auto *clipboard = QGuiApplication::clipboard();
    QCOMPARE(clipboard->text(), "只读");
    QVERIFY(!clipboard->mimeData()->hasHtml());
    auto *button = view.findChild<QToolButton *>("copyChatMessage");
    QVERIFY(button);
    button->click();
    QCOMPARE(clipboard->text(), source);
    QVERIFY(!clipboard->mimeData()->hasHtml());
    QCOMPARE(fetched, 0);
  }

  void followAndSelection() {
    View view;
    view.resize(390, 215);
    view.show();
    auto *bar = view.verticalScrollBar();
    for (int i = 0; i < 18; ++i)
      view.appendMessage(Role::User, QString("line %1").arg(i));
    QTRY_VERIFY(bar->maximum() > 400);
    QTRY_COMPARE(bar->value(), bar->maximum());
    view.appendDelta("stable");
    QTRY_VERIFY(view.toPlainText().endsWith("stable"));
    auto *body = view.findChildren<QTextEdit *>().last();
#if __has_include(<QtTest/qtestwheel.h>)
    QTRY_COMPARE(bar->value(), bar->maximum());
    auto *viewport = body->viewport();
    const auto point = viewport->mapTo(&view, viewport->rect().center());
    QVERIFY(view.rect().contains(point));
    QTest::wheelEvent(view.windowHandle(), point, {0, 120});
    QTRY_VERIFY(bar->value() < bar->maximum());
#endif
    body->setTextCursor(body->document()->find("stable"));
    bar->setValue(67);
    const int oldMax = bar->maximum();
    view.appendDelta(QString("\n\nmore words here").repeated(40));
    QTRY_VERIFY(bar->maximum() > oldMax + 100);
    QCOMPARE(bar->value(), 67);
    QCOMPARE(body->textCursor().selectedText(), "stable");
    view.finishMessage("stable\n\nfinal paragraph");
    QTRY_VERIFY(view.toPlainText().endsWith("final paragraph"));
    QCOMPARE(body->textCursor().selectedText(), "stable");
    QCOMPARE(bar->value(), 67);
    auto *jump = view.findChild<QToolButton *>("chatJumpToLatest");
    QVERIFY(jump && jump->isVisible());
    jump->click();
    QVERIFY(!jump->isVisible());
    view.appendMessage(Role::User, "following again");
    QTRY_COMPARE(bar->value(), bar->maximum());
    QVERIFY(view.horizontalScrollBar()->maximum() == 0);
  }

  void longLinesAndFallback() {
    View view;
    view.resize(320, 250);
    view.show();
    const auto text = QString("abc123").repeated(300);
    view.appendMessage(Role::User, text);
    auto *body = view.findChild<QTextEdit *>();
    QTRY_VERIFY(body && body->height() > 200);
    QTRY_COMPARE(body->verticalScrollBar()->maximum(), 0);
    const int before = body->height();
    view.resize(660, 250);
    QTRY_VERIFY(body->height() < before);
    QCOMPARE(view.toPlainText(), text);
    const auto large = QString("**literal** | ").repeated(1025);
    view.finishMessage(large);
    QVERIFY(view.toPlainText().endsWith(large));
    QCOMPARE(view.horizontalScrollBar()->maximum(), 0);
  }

  void expandingResultKeepsPosition() {
    View view;
    view.resize(540, 320);
    view.show();
    for (int i = 0; i < 8; ++i)
      view.appendMessage(Role::User, "earlier");
    auto *bar = view.verticalScrollBar();
    const auto id = QUuid::createUuid();
    view.beginTools(id, {}, {{"1", "inspect"}});
    view.finishTool(id, "1", R"({"value":{"data":[1,2,3]}})");
    view.finishMessage("end");
    QTRY_VERIFY(bar->maximum() > 0);
    QTRY_COMPARE(bar->value(), bar->maximum());
    auto *row = findCall(view, id, "1");
    QVERIFY(row);
    auto *toggle = row->findChild<QToolButton *>("toggleToolResult");
    QVERIFY(toggle && toggle->isVisible());
    const int before = bar->value();
    toggle->click();
    QTRY_VERIFY(bar->maximum() > before);
    QCOMPARE(bar->value(), before);
    QVERIFY(view.findChild<QToolButton *>("chatJumpToLatest")->isVisible());
  }

  void identityAndHistory() {
    View view;
    view.resize(560, 460);
    view.show();
    const auto first = QUuid::createUuid(), second = QUuid::createUuid();
    view.beginTools(first, "bad", {{"same", "A"}, {"same", "B"}});
    QVERIFY(view.isEmpty());
    view.beginTools(first, "prefix", {{"a", "inspect"}, {"b", "inspect"}});
    view.beginTools(first, "duplicate", {{"c", "other"}});
    auto *a = findCall(view, first, "a");
    auto *b = findCall(view, first, "b");
    QVERIFY(a && b && a != b && !findCall(view, first, "c"));
    QCOMPARE(stateOf(a), State::Queued);
    view.setToolState(first, "a", State::AwaitingApproval);
    view.setToolState(first, "b", State::Running);
    view.finishTool(first, "b", R"({"rows":[{"text":"<img>"}],"total":1})");
    QCOMPARE(stateOf(a), State::AwaitingApproval);
    QCOMPARE(stateOf(b), State::Succeeded);
    view.finishTool(first, "a", R"({"status":"declined"})");
    view.finishTool(first, "b", R"({"error":"late"})");
    view.setToolState(first, "a", State::Running);
    QCOMPARE(stateOf(a), State::Declined);
    QCOMPARE(stateOf(b), State::Succeeded);
    view.beginTools(second, {}, {{"a", "inspect"}});
    auto *other = findCall(view, second, "a");
    QVERIFY(other && other != a);
    view.finishTool(second, "a", R"({"error":"no such tool"})");
    QCOMPARE(stateOf(other), State::Failed);
    QCOMPARE(stateOf(a), State::Declined);
    QCOMPARE(view.toPlainText(), "prefix");
    auto *toggle = b->findChild<QToolButton *>("toggleToolResult");
    QVERIFY(toggle && toggle->isEnabled() && !b->findChild<QTreeWidget *>());
    toggle->click();
    auto *tree = b->findChild<QTreeWidget *>("toolResult");
    QVERIFY(tree);
    QTRY_VERIFY(tree->isVisible());
    QCOMPARE(tree->topLevelItemCount(), 2);
    QCOMPARE(tree->topLevelItem(0)->child(0)->child(0)->text(1), "\"<img>\"");
    auto *history =
        view.findChildren<QToolButton *>("toggleToolHistory").first();
    history->click();
    QVERIFY(!tree->isVisible());
    history->click();
    QVERIFY(tree->isVisible());
    toggle->click();
    QVERIFY(!tree->isVisible());
    view.clear();
    view.finishTool(first, "a", R"({"error":"stale"})");
    QVERIFY(view.isEmpty());
  }

  void projection() {
    using zml::agent::History;
    using zml::agent::Message;
    using R = zml::agent::Role;
    History history;
    QVERIFY(history.append({R::System, "never displayed"}));
    QVERIFY(history.append({R::User, "question"}));
    View view;
    AssistantToolFeed feed(view, 0);
    feed.titles.insert("inspect", "检查");
    view.appendDelta("interim");
    Message batch{
        R::Assistant,
        "plan",
        {{"x", "inspect", "private-arguments"}, {"y", "inspect", "{}"}}};
    QVERIFY(history.append(batch));
    feed.sync(history);
    QCOMPARE(view.toPlainText(), "plan");
    auto *x = findCall(view, batch.id, "x");
    auto *y = findCall(view, batch.id, "y");
    QVERIFY(x && y);
    feed.progress(batch.id, "x", "inspect", "authorizing", {});
    QCOMPARE(stateOf(x), State::AwaitingApproval);
    feed.decided(true);
    QCOMPARE(stateOf(x), State::Queued);
    feed.progress(batch.id, "x", "inspect", "running", {});
    feed.progress(batch.id, "y", "inspect", "review", {});
    QCOMPARE(stateOf(y), State::AwaitingApproval);
    feed.progress(batch.id, "y", "inspect", "applying", {});
    QCOMPARE(stateOf(y), State::Running);
    QVERIFY(history.append(
        {R::Tool, R"({"status":"submitted","completed":false})", {}, "y"}));
    QVERIFY(history.append({R::Tool, R"({"status":"skipped"})", {}, "x"}));
    feed.sync(history);
    feed.sync(history);
    QCOMPARE(stateOf(y), State::Submitted);
    QCOMPARE(stateOf(x), State::Skipped);
    QCOMPARE(view.findChildren<QFrame *>("toolCall").size(), 2);
    QCOMPARE(view.toPlainText(), "plan");
  }

  void backgroundIdentityAndCancel() {
    View view;
    const auto id = QUuid::createUuid();
    view.beginTools(id, {}, {{"q", "query"}, {"b", "task"}, {"a", "ask"}});
    AssistantToolFeed feed(view, 0);
    auto *q = findCall(view, id, "q");
    auto *b = findCall(view, id, "b");
    auto *a = findCall(view, id, "a");
    QVERIFY(q && b && a);
    feed.progress(id, "b", "query_async", "submitted", "T");
    feed.progress(id, "b", "query_async", "completed", "other");
    QCOMPARE(stateOf(b), State::Submitted);
    feed.progress(id, "b", "query_async", "completed", "T");
    view.finishTool(id, "b", R"({"status":"submitted","completed":false})");
    QCOMPARE(stateOf(b), State::Succeeded);
    feed.progress(id, "a", "ask_user", "running", {});
    QCOMPARE(stateOf(a), State::AwaitingAnswer);
    feed.progress(id, "q", "wait", "waiting", {});
    QCOMPARE(stateOf(q), State::Waiting);
    view.interruptReply("停止", true);
    QCOMPARE(stateOf(a), State::Canceled);
    QCOMPARE(stateOf(q), State::Canceled);
    QCOMPARE(stateOf(b), State::Succeeded);
    view.finishTool(id, "q", R"({"error":"unknown outcome"})");
    QCOMPARE(stateOf(q), State::Canceled);
  }

  void revokeOnly() {
    AssistantApprovalMenu menu;
    QSignalSpy revoked(&menu, &AssistantApprovalMenu::revokeRequested);
    menu.setCategories({{1, "read", true}, {2, "write", false}});
    QVERIFY(!menu.isHidden());
    auto *previous = menu.menu();
    auto *yes = previous->actions().at(1);
    auto *no = previous->actions().at(2);
    QVERIFY(yes->isEnabled() && !no->isEnabled());
    no->trigger();
    QVERIFY(revoked.isEmpty());
    yes->trigger();
    QCOMPARE(revoked.size(), 1);
    QCOMPARE(revoked.first().first().toInt(), 1);
    menu.setCategories({{1, "read", false}, {2, "write", true}});
    yes->trigger();
    QCOMPARE(revoked.size(), 1);
    menu.setCategories({});
    QVERIFY(menu.isHidden());
  }

  void expansionCreatesFirstScrollBar() {
    View view;
    view.resize(490, 210);
    view.show();
    const auto id = QUuid::createUuid();
    view.beginTools(id, {}, {{"1", "inspect"}});
    view.finishTool(id, "1", R"([1,2,3,4,5,6,7,8])");
    auto *bar = view.verticalScrollBar();
    auto *history = view.findChild<QToolButton *>("toggleToolHistory");
    auto *summary = view.findChild<QLabel *>("toolHistorySummary");
    auto *toggle = view.findChild<QToolButton *>("toggleToolResult");
    QVERIFY(history && summary && toggle);
    QTRY_VERIFY(toggle->isVisible());
    QVERIFY(!summary->isVisible());
    history->click();
    QVERIFY(summary->isVisible() && !summary->text().isEmpty());
    history->click();
    QVERIFY(!summary->isVisible());
    QCOMPARE(bar->maximum(), 0);
    toggle->click();
    QTRY_VERIFY(bar->maximum() > 0);
    QCOMPARE(bar->value(), 0);
    toggle->click();
    QTRY_COMPARE(bar->maximum(), 0);
    view.appendDelta(QString("new reply\n").repeated(20));
    QTRY_VERIFY(bar->maximum() > 0);
    QTRY_COMPARE(bar->value(), bar->maximum());
  }

  void boundedResultsAndLiteralHistory() {
    View view;
    view.resize(450, 480);
    view.show();
    const auto id = QUuid::createUuid();
    const auto literal =
        QStringLiteral("**saved** ![alt](file:///zml-synthetic)");
    view.appendMessage(Role::Assistant, literal, View::Format::Plain);
    QCOMPARE(view.toPlainText(), literal);
    view.beginTools(id, {},
                    {{"a", "inspect"},
                     {"b", "inspect"},
                     {"c", "inspect"},
                     {"d", "inspect"},
                     {"e", "inspect"}});
    QJsonValue deep(true);
    for (int i = 0; i < 20; ++i)
      deep = QJsonArray{deep};
    const QJsonDocument data(
        QJsonObject{{"a", deep}, {"b\nc", "x\u202ey"}, {"z", "last"}});
    view.finishTool(id, "a", QString::fromUtf8(data.toJson()));
    auto *a = findCall(view, id, "a");
    QVERIFY(a);
    a->findChild<QToolButton *>("toggleToolResult")->click();
    auto *tree = a->findChild<QTreeWidget *>("toolResult");
    QVERIFY(tree);
    QCOMPARE(tree->topLevelItemCount(), 4);
    auto *leaf = tree->topLevelItem(0);
    int depth = 1;
    while (leaf->childCount()) {
      ++depth;
      leaf = leaf->child(0);
    }
    QCOMPARE(depth, 8);
    QCOMPARE(tree->topLevelItem(1)->text(0), R"(b\u000ac)");
    QCOMPARE(tree->topLevelItem(1)->text(1), R"("x\u202ey")");
    QCOMPARE(tree->topLevelItem(2)->text(0), "z");
    a->findChild<QToolButton *>("copyToolResult")->click();
    QCOMPARE(
        QJsonDocument::fromJson(QGuiApplication::clipboard()->text().toUtf8()),
        data);
    QJsonArray array;
    for (int i = 0; i < 256; ++i)
      array.append(i);
    for (const auto &key : QStringList{"b", "c"}) {
      const QJsonDocument doc(array);
      view.finishTool(id, key, QString::fromUtf8(doc.toJson()));
      auto *row = findCall(view, id, key);
      QVERIFY(row);
      row->findChild<QToolButton *>("toggleToolResult")->click();
      auto *result = row->findChild<QTreeWidget *>("toolResult");
      QVERIFY(result);
      QCOMPARE(result->topLevelItemCount(), key == "b" ? 256 : 257);
      QCOMPARE(result->topLevelItem(255)->text(1), "255");
      row->findChild<QToolButton *>("copyToolResult")->click();
      QCOMPARE(QJsonDocument::fromJson(
                   QGuiApplication::clipboard()->text().toUtf8()),
               doc);
      for (int i = 256; i < 300; ++i)
        array.append(i);
    }
    view.finishTool(id, "d", "{broken");
    view.finishTool(id, "e", QString(65537, 'x'));
    QCOMPARE(stateOf(findCall(view, id, "d")), State::Failed);
    QCOMPARE(stateOf(findCall(view, id, "e")), State::Failed);
    QCOMPARE(view.toPlainText(), literal);
  }

  void longStreamingReply() {
    View view;
    view.resize(520, 320);
    view.show();
    const auto large =
        QString("**literal**\n") + QString("0123456789abcdef\n").repeated(3900);
    QVERIFY(large.size() > 65536);
    view.appendDelta(large);
    QTRY_COMPARE(view.toPlainText(), large);
    auto *body = view.findChild<QTextEdit *>();
    QVERIFY(body);
    auto *doc = body->document();
    body->setTextCursor(doc->find("literal"));
    QSignalSpy edits(doc, &QTextDocument::contentsChange);
    view.appendDelta("tail");
    QTRY_COMPARE(view.toPlainText(), large + "tail");
    QCOMPARE(body->textCursor().selectedText(), "literal");
    QVERIFY(!edits.isEmpty());
    for (const auto &edit : edits)
      QCOMPARE(edit[1].toInt(), 0);
    edits.clear();
    view.finishMessage(large + "tail");
    QVERIFY(edits.isEmpty());
    view.appendDelta(large + "line\r");
    QTRY_VERIFY(view.toPlainText().endsWith("line\n"));
    view.appendDelta("\nend");
    QTRY_VERIFY(view.toPlainText().endsWith("line\nend"));
    QVERIFY(!view.toPlainText().endsWith("line\n\nend"));
    view.finishMessage("**short**");
    QVERIFY(view.toPlainText().endsWith("\n\nshort"));
  }
};

QTEST_MAIN(AssistantTranscriptTest)
#include "AssistantTranscriptTest.moc"
