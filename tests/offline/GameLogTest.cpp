#include "Gui/GameLogWidget.hpp"

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QtTest>

namespace {
using Level = GameLogParser::Level;

struct Console {
    GameLogWidget widget;
    QPlainTextEdit *view = widget.findChild<QPlainTextEdit *>("gameLog");
    QComboBox *levels = widget.findChild<QComboBox *>("gameLogLevelFilter");
    QLineEdit *filter = widget.findChild<QLineEdit *>("gameLogFilter");

    QString text() const { return view->toPlainText(); }
    QTextCharFormat format(const QString &what) const {
        return view->document()->find(what).charFormat();
    }
    void select(int mask) { levels->setCurrentIndex(levels->findData(mask)); }
};
} // namespace

class GameLogTest : public QObject {
    Q_OBJECT
private slots:
    void levelsAndFiltering() {
        Console c;
        QVERIFY(c.view && c.levels && c.filter);
        QVERIFY(c.view->isReadOnly());
        const QByteArray info = "[12:00:00] [Render thread/INFO]: ERROR count = 0\n";
        const QByteArray warn = "[12:00:01.248] [main/WARN] [loader/SCAN]: Missing config\n";
        const QByteArray error = "[12:00:02] [main/ERROR]: Missing file\n"
                                 "java.lang.IllegalStateException: No resources\n"
                                 "\tat example.Loader.load(Loader.java:31)\n"
                                 "Caused by: java.io.IOException\n";
        const QByteArray fatal = "[FATAL] Cannot continue\n";
        const QByteArray rest = "DEBUG more information\n[TRACE] details\nunstructured output\n";
        const auto all = info + warn + error + fatal + rest;
        c.widget.appendLog(all);
        QCOMPARE(c.text(), QString::fromUtf8(all));
        const auto blue = c.format("INFO").foreground().color();
        const auto orange = c.format("WARN").foreground().color();
        const auto red = c.format("main/ERROR").foreground().color();
        QVERIFY(blue.blue() > blue.red());
        QVERIFY(orange.red() > orange.green() && orange.green() > orange.blue());
        QVERIFY(red.red() > red.green());
        QVERIFY(orange != red);
        QVERIFY(c.format("INFO").fontWeight() >= QFont::DemiBold);
        QCOMPARE(c.format("config").foreground().color(), orange);
        QCOMPARE(c.format("Loader.java").foreground().color(), red);
        QVERIFY(c.format("FATAL").foreground().color() != red);
        QVERIFY(c.format("DEBUG").foreground().color() != c.format("TRACE").foreground().color());

        c.select(Level::Warn | Level::Error | Level::Fatal);
        QCOMPARE(c.text(), QString::fromUtf8(warn + error + fatal));
        c.filter->setText("miSSing");
        QCOMPARE(c.text(), QString::fromUtf8(warn + error.split('\n').first() + '\n'));
        QVERIFY(c.format("Missing").background().style() != Qt::NoBrush);
        c.widget.appendLog("[INFO] Missing skipped\n[ERROR] Missing again\n");
        QVERIFY(c.text().endsWith("[ERROR] Missing again\n"));
        QVERIFY(!c.text().contains("skipped"));
        c.filter->clear();
        c.select(Level::Other);
        QCOMPARE(c.text(), QStringLiteral("unstructured output\n"));
        c.select(-1);
        QCOMPARE(c.text(), QString::fromUtf8(all + "[INFO] Missing skipped\n[ERROR] Missing again\n"));
        QVERIFY(c.format("Missing").background().style() == Qt::NoBrush);
    }

    void chunksAndInlineColors() {
        Console c;
        c.select(Level::Warn);
        c.widget.appendLog("[main/WA");
        QVERIFY(c.text().isEmpty());
        c.widget.appendLog("RN]: \x1b[3");
        QCOMPARE(c.text(), QStringLiteral("[main/WARN]: "));
        const QByteArray input = "1mred\x1b[0m §a§l绿色😀§r normal <b>plain</b>\r\n";
        for (const auto byte : input) c.widget.appendLog(QByteArray(1, byte));
        QCOMPARE(c.text(), QStringLiteral("[main/WARN]: red 绿色😀 normal <b>plain</b>\n"));
        const auto green = c.format("绿色");
        QVERIFY(green.foreground().color().green() > green.foreground().color().red());
        QVERIFY(green.fontWeight() >= QFont::Bold);
        QVERIFY(c.format("red").foreground() != green.foreground());
        QCOMPARE(c.format("normal").foreground(), c.format("WARN").foreground());
        QVERIFY(c.format("plain").fontWeight() < QFont::Bold);
        c.filter->setText("red 绿色");
        QVERIFY(c.text().contains("绿色"));
        c.widget.appendLog("[WARN] red ");
        QVERIFY(!c.text().contains("[WARN] red"));
        c.widget.appendLog("绿色");
        QVERIFY(c.text().endsWith("[WARN] red 绿色"));
        c.widget.appendLog("\r");
        c.widget.appendLog("\n");
        c.select(-1);
        c.filter->clear();
        QCOMPARE(c.view->blockCount(), 3);
    }

    void xmlEvents() {
        Console c;
        const QByteArray xml =
            "  <log4j:Event logger=\"game.Loader\" timestamp=\"1730000000000\" level=\"ERROR\" thread=\"main\">\r\n"
            "    <log4j:Message><![CDATA[资源加载失败 <item> & <b>]]></log4j:Message>\r\n"
            "    <log4j:Throwable><![CDATA[java.lang.Exception: invalid\n\tat Demo.init(Demo.java:1)\n]]></log4j:Throwable>\r\n"
            "  </log4j:Event>";
        for (qsizetype i = 0; i < xml.size(); i += 7)
            c.widget.appendLog(xml.mid(i, 7));
        QVERIFY2(c.text().contains("[main/ERROR] [game.Loader]: 资源加载失败 <item> & <b>"), qPrintable(c.text()));
        QVERIFY(!c.text().contains("log4j:"));
        QCOMPARE(c.format("资源").foreground(), c.format("Demo.java").foreground());
        c.widget.appendLog("\r\n<log4j:Event level=\"INFO\"><log4j:Message>A &amp; B</log4j:Message>"
                           "</log4j:Event>\n[WARN] unrelated\n");
        QCOMPARE(c.view->blockCount(), 6);
        c.select(Level::Info);
        QCOMPARE(c.text(), QStringLiteral("[INFO]: A & B\n"));
        c.select(Level::Error);
        QVERIFY(c.text().contains("Demo.java"));
        QVERIFY(!c.text().contains("unrelated"));
        c.filter->setText("game.Loader");
        QCOMPARE(c.view->blockCount(), 2);
        c.filter->clear();
        c.select(Level::Warn);
        c.widget.appendLog("<log4j:Event level=\"WARN\"><log4j:Message><![CDATA["
                           "\x1b[32mgreen\x1b[0m]]></log4j:Message></log4j:Event>\n"
                           "2026-01-02 05:06:07,012 main WARN StatusConsoleListener\n");
        QCOMPARE(c.text(), QStringLiteral("[WARN] unrelated\n[WARN]: green\n"
                                          "2026-01-02 05:06:07,012 main WARN StatusConsoleListener\n"));
        const auto color = c.format("green").foreground().color();
        QVERIFY(color.green() > color.red());
    }

    void clearAndFinish() {
        Console c;
        c.widget.appendLog("old\n<log4j:Event level=\"WARN\">\n<log4j:Message>unfinished");
        QCOMPARE(c.text(), QStringLiteral("old\n"));
        c.widget.finish();
        QVERIFY(c.text().contains("unfinished"));
        c.widget.appendLog(QByteArray::fromHex("e4b8"));
        c.filter->setText("absent");
        QVERIFY(c.text().isEmpty());
        QTest::mouseClick(c.widget.findChild<QPushButton *>("clearGameLog"), Qt::LeftButton);
        c.filter->clear();
        c.widget.appendLog("fresh");
        c.widget.finish();
        QCOMPARE(c.text(), QStringLiteral("fresh"));
        c.widget.clear();
        c.widget.appendLog("plain output: FATAL errors = 0\n[INFO] ERROR in message\n");
        c.select(Level::Error | Level::Fatal);
        QVERIFY(c.text().isEmpty());
        c.select(Level::Info);
        QCOMPARE(c.text(), QStringLiteral("[INFO] ERROR in message\n"));
    }

    void paletteAndFind() {
        Console c;
        c.widget.resize(640, 360);
        c.widget.show();
        QCoreApplication::processEvents();
        auto palette = c.view->palette();
        palette.setColor(QPalette::Base, Qt::white);
        c.view->setPalette(palette);
        c.widget.appendLog("[13:24:05 INFO]: First message\n[13:24:06] [main/ERROR]: Second message\n");
        auto light = c.format("ERROR").foreground().color();
        c.view->setTextCursor(c.view->document()->find("Second"));
        palette.setColor(QPalette::Base, QColor("#1e232b"));
        palette.setColor(QPalette::Text, Qt::white);
        c.view->setPalette(palette);
        const auto dark = c.format("ERROR").foreground().color();
        QVERIFY(dark.lightness() > light.lightness());
        QCOMPARE(c.view->textCursor().selectedText(), QStringLiteral("Second"));
        c.widget.appendLog("[ERROR] New message\n");
        QCOMPARE(c.format("New").foreground().color(), dark);
        c.view->setFocus();
        QTest::keySequence(c.view, QKeySequence::Find);
        QVERIFY(c.filter->hasFocus());
        QTest::keyClicks(c.filter, "first");
        QCOMPARE(c.text(), QStringLiteral("[13:24:05 INFO]: First message\n"));
        QCOMPARE(c.widget.findChild<QLabel *>("gameLogCount")->text(), QStringLiteral("显示 1 / 3 行"));
        c.select(Level::Info);
        c.filter->clear();
        QCOMPARE(c.text(), QStringLiteral("[13:24:05 INFO]: First message\n"));
    }

    void retentionAndScroll() {
        Console c;
        c.widget.resize(650, 280);
        c.widget.show();
        QCoreApplication::processEvents();
        c.select(Level::Error);
        c.widget.appendLog("[ERROR] oldest\n[INFO] hidden\n");
        c.widget.appendLog(QByteArray("[INFO] line\n").repeated(9998));
        QVERIFY(c.text().isEmpty());
        c.widget.appendLog("[ERROR] newest\n");
        QCOMPARE(c.text(), QStringLiteral("[ERROR] newest\n"));
        c.select(-1);
        QCOMPARE(c.view->blockCount(), 10000);
        QVERIFY(!c.text().contains("oldest"));
        auto *bar = c.view->verticalScrollBar();
        QVERIFY(bar->maximum() > 0);
        QCOMPARE(bar->value(), bar->maximum());
        bar->setValue(10);
        c.widget.appendLog("[DEBUG] last\n");
        QCOMPARE(bar->value(), 9);
        c.view->setTextCursor(c.view->document()->find("newest"));
        c.widget.appendLog("[INFO] still running\n");
        QCOMPARE(c.view->textCursor().selectedText(), QStringLiteral("newest"));
        c.widget.clear();
        c.widget.appendLog("first\nsecond");
        c.view->selectAll();
        const auto selected = c.view->textCursor().selectedText();
        c.widget.appendLog(" completed\nthird\n");
        QCOMPARE(c.view->textCursor().selectedText(), selected);
    }
};

QTEST_MAIN(GameLogTest)
#include "GameLogTest.moc"
