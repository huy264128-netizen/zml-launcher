#include "../settings-general/ThemeFixture.hpp"
#include "Gui/AssistantTranscript.hpp"
#include "Gui/ChatSessionList.hpp"
#include "Gui/GameLogWidget.hpp"
#include "Gui/GeneralSettingsSection.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/ThemePage.hpp"
#include "Gui/TopBar.hpp"
#include "PagePaintChecks.hpp"
#include <QColorDialog>
#include <QSlider>
#include <QPlainTextEdit>
#include <QSignalSpy>
#include <QTreeWidget>
#include <QWindow>
#include <qt6keychain/keychain.h>

class ThemeEntryTest final : public QObject {
  Q_OBJECT
  const QString home = qEnvironmentVariable("ZML_THEME_TEST_HOME");
  const QString captures = qEnvironmentVariable("ZML_THEME_SCREENSHOTS");
  const bool english = qEnvironmentVariable("ZML_THEME_TEST_UI") == "en";
  const QString title = english ? "Test theme" : "测试主题";
  const QString key = "package:zml.fixture";

  bool keepReview() const {
    return !english || qEnvironmentVariable("QT_SCALE_FACTOR") == "1";
  }

  void capture(QWidget *widget, const QString &name) {
    QCoreApplication::processEvents();
    QVERIFY(widget->isVisible());
    if (!captures.isEmpty())
      ZML_VISUAL(widget->grab().save(QDir(captures).filePath(name + ".png")));
  }

  static void darkPalette() {
    auto dark = QApplication::palette();
    for (const auto role : {QPalette::Window, QPalette::Button, QPalette::Base})
      dark.setColor(role, QColor("#20242c"));
    for (const auto role :
         {QPalette::Text, QPalette::WindowText, QPalette::ButtonText})
      dark.setColor(role, QColor("#f5f7fb"));
    QApplication::setPalette(dark);
  }

  static bool containsColor(const QImage &image, QColor color) {
    return ThemeReview::contains(image, color);
  }

  static QColor translucent(QColor color, int alpha) {
    color.setAlpha(alpha);
    return color;
  }

  // Render without the parent wallpaper so the fill alpha can be checked directly.
  static bool hasFill(QWidget *widget, QColor color, int alpha) {
    QImage image(widget->size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    widget->render(&image, {}, {}, {});
    return image.pixel(10, image.height() / 2) == qPremultiply(translucent(color, alpha).rgba());
  }

  QString reviewPath(const QString &name) const {
    return captures.isEmpty() || !keepReview() ? QString{}
             : QDir(captures).filePath(name + ".png");
  }

  void inspectWindow(MainWindow *window) {
    auto *bar = window->findChild<TopBar *>();
    auto *minimize = window->findChild<QToolButton *>("windowMinimizeButton");
    auto *maximize = window->findChild<QToolButton *>("windowMaximizeButton");
    QVERIFY(bar && minimize && maximize);
    QTRY_VERIFY(window->isActiveWindow());
    auto *handle = window->windowHandle();
    QTest::keyClick(handle, Qt::Key_0, Qt::ControlModifier);
    QTRY_VERIFY_WITH_TIMEOUT(ThemeFixture::page(), 1000);
    QCoreApplication::processEvents();
    QCOMPARE(QApplication::focusWidget(),
             ThemeFixture::page()->findChild<QListWidget *>("themeLibrary"));
    QTest::keyClick(handle, Qt::Key_Escape);
    QTRY_VERIFY_WITH_TIMEOUT(!ThemeFixture::page(), 1000);
    const QPoint start(bar->width() / 2, bar->height() / 2);
    QVERIFY(!bar->childAt(start));
    const auto before = window->pos();
    QTest::mousePress(handle, Qt::LeftButton, {}, start);
    QTest::mouseMove(handle, start + QPoint(24, 16));
    QTest::mouseRelease(handle, Qt::LeftButton, {}, start);
    QTRY_VERIFY((window->pos() - before - QPoint(24, 16)).manhattanLength() <=
                2);
    QTest::mouseClick(maximize, Qt::LeftButton);
    QTRY_VERIFY(window->isMaximized());
    QTest::mouseClick(maximize, Qt::LeftButton);
    QTRY_VERIFY(!window->isMaximized());
    QTest::mouseClick(minimize, Qt::LeftButton);
    QTRY_VERIFY(window->isMinimized());
    window->showNormal();
    window->activateWindow();
    QTRY_VERIFY(window->isVisible() && !window->isMinimized());
  }

  void inspectColors(MainWindow *window, const ThemeColors &colors) {
    QCoreApplication::processEvents();
    QVERIFY(ThemeColors::current() && *ThemeColors::current() == colors);
    const auto palette = window->palette();
    QCOMPARE(palette.window().color(), colors.canvas);
    QCOMPARE(palette.text().color(), colors.ink);
    QCOMPARE(palette.highlight().color(), colors.highlight);
    QCOMPARE(palette.placeholderText().color(), colors.placeholder);
    QCOMPARE(QToolTip::palette().toolTipBase().color(), colors.tooltip);
    auto *close = window->findChild<QToolButton *>("windowCloseButton");
    QVERIFY(close);
    ZML_VISUAL(containsColor(close->icon().pixmap(32, QIcon::Normal).toImage(),
                          colors.icon));
    ZML_VISUAL(containsColor(close->icon().pixmap(32, QIcon::Active).toImage(),
                          colors.onDanger));
    const auto clear = window->style()->standardIcon(QStyle::SP_LineEditClearButton);
    ZML_VISUAL(containsColor(clear.pixmap(32).toImage(), colors.icon));
    const auto warning = window->style()->standardIcon(QStyle::SP_MessageBoxWarning);
    ZML_VISUAL(containsColor(warning.pixmap(32).toImage(), colors.warningText));
    QDialog probe(window);
    auto *column = new QVBoxLayout(&probe);
    auto *field = new QLineEdit;
    field->setPlaceholderText(QStringLiteral("ZML"));
    auto *button = new QPushButton(QStringLiteral("ZML"));
    button->setProperty("danger", true);
    column->addWidget(field);
    column->addWidget(button);
    probe.show();
    QCoreApplication::processEvents();
    QVERIFY(probe.testAttribute(Qt::WA_TranslucentBackground));
    QCOMPARE(probe.grab().toImage().pixelColor(3, 3).alpha(), 226);
    QCOMPARE(field->palette().base().color(), translucent(colors.input, 156));
    QCOMPARE(field->palette().text().color(), colors.ink);
    QCOMPARE(field->palette().placeholderText().color(), colors.placeholder);
    ZML_VISUAL(hasFill(button, colors.danger, 204));
    QCOMPARE(button->palette().buttonText().color(), colors.onDanger);
    probe.close();
    window->activateWindow();
  }

  // Inspect the real home view, not just the icon engine. A wide item border
  // can sit behind a correctly transparent icon and destroy its contrast.
  void inspectTree(MainWindow *window, const QString &name,
                   const ThemeColors *colors) {
    QCoreApplication::processEvents();
    auto *tree = window->findChild<QTreeWidget *>("instanceTree");
    QVERIFY(tree && tree->isVisible());
    QCOMPARE(tree->topLevelItemCount(), 6);
    auto *first = tree->topLevelItem(0);
    auto *second = tree->topLevelItem(1);
    auto *third = tree->topLevelItem(2);
    auto *view = tree->viewport();
    tree->setCurrentItem(third);
    tree->scrollToTop();
    QTest::mouseMove(window, QPoint(5, 5));
    QCoreApplication::processEvents();
    const bool keep = keepReview();
    if (keep)
      capture(window, name + "-home");
    const auto rowImage = [tree, view](QTreeWidgetItem *item) {
      QCoreApplication::processEvents();
      // 单独绘制视口，未选中的行应透出侧栏，而非采样合成后的壁纸。
      const auto rect = tree->visualItemRect(item);
      const auto dpr = view->devicePixelRatioF();
      QImage image(rect.size() * dpr, QImage::Format_ARGB32_Premultiplied);
      image.setDevicePixelRatio(dpr);
      image.fill(Qt::transparent);
      view->render(&image, {}, QRegion(rect), QWidget::DrawChildren);
      return image;
    };
    const auto checkRow = [&](QTreeWidgetItem *item, const QColor &background,
                              const QColor &icon) {
      const auto image = rowImage(item);
      ZML_VISUAL(!image.isNull());
      if (image.isNull())
        return;
      const auto dpr = view->devicePixelRatioF();
      const int y = image.height() / 2;
      ZML_VISUAL(image.pixelColor(qRound(4 * dpr), y) == background);
      ZML_VISUAL(image.pixelColor(qRound(16 * dpr), y - qRound(10 * dpr)) == background);
      ZML_VISUAL(image.pixelColor(image.width() - qRound(8 * dpr), y) == background);
      ZML_VISUAL(containsColor(image.copy(0, 0, qRound(29 * dpr), image.height()),
                            icon));
    };
    if (colors) {
      checkRow(third, colors->instanceSelected, colors->iconSelected);
      checkRow(first, Qt::transparent, colors->icon);
      checkRow(second, Qt::transparent, colors->icon);
      QTest::mouseMove(view, tree->visualItemRect(second).center());
      checkRow(second, colors->instanceHover, colors->icon);
    }
    // 壁纸本身可能包含焦点色。比较聚焦前后的边缘，检查焦点框是否越界。
    tree->clearFocus();
    const auto unfocused = colors ? window->grab().toImage() : QImage{};
    QTest::mouseClick(view, Qt::LeftButton, {},
                      tree->visualItemRect(first).center());
    QTRY_COMPARE(tree->currentItem(), first);
    QTest::keyClick(tree, Qt::Key_Down);
    QTRY_COMPARE(tree->currentItem(), second);
    QTest::mouseMove(window, QPoint(5, 5));
    QTRY_VERIFY(tree->hasFocus());
    if (colors) {
      checkRow(third, Qt::transparent, colors->icon);
      checkRow(first, Qt::transparent, colors->icon);
      checkRow(second, colors->instanceSelected, colors->iconSelected);
      ZML_VISUAL(containsColor(rowImage(second), colors->selectionText));
      ZML_VISUAL(containsColor(tree->grab().toImage(), colors->focus));
      const auto frame = window->grab().toImage();
      for (const auto &edge :
           {QRect(0, 0, frame.width(), 1),
            QRect(0, frame.height() - 1, frame.width(), 1),
            QRect(0, 0, 1, frame.height()),
            QRect(frame.width() - 1, 0, 1, frame.height())}) {
        ZML_VISUAL(frame.copy(edge) == unfocused.copy(edge));
      }
    }
    if (keep)
      capture(window, name + "-tree");
    ThemeReview::menu(tree, colors, reviewPath(name + "-menu"));
    window->activateWindow();
    tree->setCurrentItem(third);
  }

  void inspectPage(ThemePage *page, const ThemeColors &colors, bool selected,
                   const QString &name = {}) {
    QCoreApplication::processEvents();
    auto *list = page->findChild<QListWidget *>("themeLibrary");
    auto *apply = page->findChild<QPushButton *>("applyTheme");
    auto *back = page->findChild<QPushButton *>("cancelTheme");
    auto *restore = page->findChild<QPushButton *>("restoreDefaultTheme");
    auto *add = page->findChild<QPushButton *>("importTheme");
    QVERIFY(list && apply && back && restore && add);
    // A non-native file picker may leave the offscreen platform without an
    // active window. Restore the real input target before checking its ring.
    page->window()->activateWindow();
    QTRY_VERIFY_WITH_TIMEOUT(page->window()->isActiveWindow(), 1500);
    list->setFocus();
    QTRY_VERIFY_WITH_TIMEOUT(list->hasFocus(), 1500);
    list->scrollToItem(list->currentItem());
    QCoreApplication::processEvents();
    const auto image = list->viewport()->grab().toImage();
    ZML_VISUAL(containsColor(image, colors.selection));
    ZML_VISUAL(containsColor(image, colors.selectionText));
    ZML_VISUAL(containsColor(image, colors.focus));
    ZML_VISUAL(containsColor(image, colors.accent));
    for (auto *button : {add, restore, back}) {
      QVERIFY(button->isEnabled());
      ZML_VISUAL(hasFill(button, colors.button, 148) ||
                 hasFill(button, colors.buttonHover, 184));
      QCOMPARE(button->palette().buttonText().color(), colors.buttonText);
    }
    QCOMPARE(apply->isEnabled(), !selected);
    if (selected) {
      QCOMPARE(apply->palette().buttonText().color(), colors.disabledInk);
      ZML_VISUAL(hasFill(apply, colors.buttonDisabled, 108));
    } else {
      QCOMPARE(apply->palette().buttonText().color(), colors.onAccent);
    }
    auto *host = page->window();
    auto *handle = host->windowHandle();
    const auto target = back->mapTo(host, back->rect().center());
    QCOMPARE(host->childAt(target), back);
    QTest::mouseMove(handle, target);
    QTRY_VERIFY(back->underMouse());
    ZML_VISUAL(hasFill(back, colors.buttonHover, 184));
    if (!english && !name.isEmpty())
      capture(host, name + "-hover");
    QTest::mousePress(handle, Qt::LeftButton, {}, target);
    ZML_VISUAL(hasFill(back, colors.buttonPressed, 218));
    if (!english && !name.isEmpty())
      capture(host, name + "-pressed");
    QTest::mouseRelease(handle, Qt::LeftButton, {},
                        back->mapTo(host, QPoint(-5, -5)));
    QVERIFY(page->isVisible());
    QTest::mouseMove(list->viewport(), QPoint(2, 2));
    list->setFocus();
  }

  void switchInPlace(MainWindow *window, ThemePage *page, QToolButton *top) {
    if (qEnvironmentVariable("ZML_THEME_PALETTE") == "dark")
      darkPalette();
    QCoreApplication::processEvents();
    const auto initial = MainWindow::composedStyle();
    QTRY_COMPARE(window->styleSheet(), initial);
    const auto defaultPalette = window->palette();
    const auto prefix =
        qEnvironmentVariable("ZML_THEME_PALETTE") + "-sequence-";
    inspectTree(window, prefix + "00-default", nullptr);
    QTest::mouseClick(top, Qt::LeftButton);
    QTRY_COMPARE(ThemeFixture::page(), page);
    auto *list = page->findChild<QListWidget *>("themeLibrary");
    auto *apply = page->findChild<QPushButton *>("applyTheme");
    auto *area = page->findChild<QScrollArea *>("themePreview");
    QVERIFY(list && apply && area && page->current().key.isEmpty());
    capture(window, prefix + "01-default");
    const auto *first = list->item(0);
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::ControlModifier,
                      list->visualItemRect(first).center());
    QVERIFY(first->isSelected());
    for (const QString id : {"zml.sakura-notes", "zml.midnight-oled"}) {
      const auto before = page->current();
      ThemeFixture::select(list, "builtin:" + id);
      QCOMPARE(page->current(), before);
      if (before.colors)
        inspectPage(page, *before.colors, false);
      capture(window, prefix + (before.colors ? "04-oled-preview"
                                              : "02-sakura-preview"));
      QTest::mouseClick(apply, Qt::LeftButton);
      QCOMPARE(page->current().key, "builtin:" + id);
      QVERIFY(page->isVisible() && page->current().colors);
      const auto &c = *page->current().colors;
      capture(window, prefix + (before.colors ? "05-oled" : "03-sakura"));
      inspectPage(page, c, true);
      auto *sample = area->findChild<QTabBar *>("launcherTabs");
      QVERIFY(sample);
      sample->setCurrentIndex(2);
      auto *remove = area->findChild<QPushButton *>("previewDanger");
      QVERIFY(remove && remove->isVisible());
      ZML_VISUAL(hasFill(remove, c.danger, 204));
      auto *notice = area->findChild<QLabel *>("toolCallState");
      QVERIFY(notice);
      QCOMPARE(notice->palette().windowText().color(), c.warningText);
      QTest::mouseClick(remove, Qt::LeftButton);
      QCOMPARE(notice->palette().windowText().color(), c.successText);
      QTest::mouseClick(remove, Qt::LeftButton);
      sample->setCurrentIndex(0);
      window->resize(720, 480);
      verifyLayout(page, true);
      capture(window,
              prefix + (before.colors ? "05-oled-narrow" : "03-sakura-narrow"));
      window->resize(1200, 800);
      verifyLayout(page, false);
    }
    QTest::mouseClick(page->findChild<QPushButton *>("restoreDefaultTheme"),
                      Qt::LeftButton);
    QVERIFY(page->isVisible() && page->current().key.isEmpty());
    QCOMPARE(window->styleSheet(), initial);
    QCOMPARE(window->palette(), defaultPalette);
    QVERIFY(!ThemeColors::current());
    capture(window, prefix + "06-default-restored");
    page->findChild<QPushButton *>("cancelTheme")->click();
    QTRY_VERIFY(!page->isVisible());
    inspectTree(window, prefix + "07-restored", nullptr);
  }

  // Populate the launcher's own local history. Keep the active conversation
  // empty so the real empty page and the history picker can both be exercised.
  void seedConversation() {
    using namespace zml::agent;
    ChatSessions sessions;
    QVERIFY(sessions.open(QDir(home + "/config/ZML Launcher")));
    if (sessions.search("1.20.4").isEmpty()) {
      const Model model;
      QVERIFY(sessions.configure({7, false}));
      QVERIFY(sessions.create(model, nullptr));
      History history;
      const QString question =
          english ? "Which version is the Adventure instance using?"
                  : "Adventure 实例用的是哪个版本？";
      const QString answer = english
                                 ? "The local example uses Minecraft 1.20.4."
                                 : "本地示例使用 Minecraft 1.20.4。";
      QVERIFY(history.append({Role::User, question}));
      QVERIFY(sessions.begin(sessions.selectedId(), history.messages().last(),
                             model));
      QVERIFY(history.append({Role::Assistant, answer}));
      QVERIFY(sessions.finish(sessions.selectedId(), history, model));
    }
    QVERIFY(sessions.select({}));
    QCOMPARE(sessions.search("1.20.4").size(), 1);
  }

  void inspectConversation(MainWindow *window, const QString &name,
                           const ThemeColors *colors) {
    auto *transcript = window->findChild<AssistantTranscript *>("chatMessages");
    auto *history = window->findChild<QPushButton *>("chatSessions");
    QVERIFY(transcript && history && history->isVisible());
    QVERIFY(transcript->isEmpty() && !transcript->isVisible());
    QTest::mouseClick(history, Qt::LeftButton);
    auto *dialog = window->findChild<ChatSessionList *>();
    QTRY_VERIFY(dialog && dialog->isVisible());
    auto *search = dialog->findChild<QLineEdit *>("chatSessionSearch");
    auto *open = dialog->findChild<QPushButton *>("chatSessionOpen");
    QVERIFY(search && open);
    // "Adventure" is also the instance name of the active blank session.
    QTest::keyClicks(search, "1.20.4");
    auto *rows = dialog->findChild<QListWidget *>("chatSessionRows");
    QVERIFY(rows);
    QCOMPARE(rows->count(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(open->isEnabled(), 1500);
    QTest::mouseClick(open, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(transcript->isVisible(), 1500);
    QVERIFY(transcript->toPlainText().contains("Adventure"));
    QVERIFY(transcript->toPlainText().contains("1.20.4"));
    window->activateWindow();
    QCoreApplication::processEvents();
    if (colors) {
      for (const auto &[card, color] :
           {std::pair{"chatUserMessage", colors->chatUser},
            std::pair{"chatAssistantMessage", colors->chatAssistant}}) {
        auto *frame = transcript->findChild<QFrame *>(card);
        QVERIFY(frame && frame->isVisible());
        ZML_VISUAL(hasFill(frame, color, 183));
      }
    }
    if (keepReview())
      capture(window, name + "-messages");

    // Synthetic presentation events only. Do not start an agent or execute
    // tools.
    using State = AssistantTranscript::ToolState;
    const auto batch = QUuid::createUuid();
    transcript->beginTools(
        batch, {},
        {{"instance", english ? "Instance summary" : "实例概览"},
         {"resources", english ? "Resource list" : "资源列表"},
         {"progress", english ? "Local status" : "本地状态"}});
    transcript->setToolState(batch, "instance", State::Succeeded);
    transcript->setToolState(batch, "resources", State::Failed);
    transcript->setToolState(batch, "progress", State::Running);
    QCoreApplication::processEvents();
    transcript->scrollToLatest();
    auto *tools = transcript->findChild<QFrame *>("toolHistory");
    QVERIFY(tools && tools->isVisible());
    const auto badges = tools->findChildren<QLabel *>("toolCallState");
    QCOMPARE(badges.size(), 3);
    QSet<QString> seen;
    for (auto *badge : badges) {
      const auto tone = badge->property("tone").toString();
      seen.insert(tone);
      QVERIFY(badge->isVisible());
      if (!colors)
        continue;
      const auto bg = tone == "failure"   ? colors->dangerTint
                      : tone == "success" ? colors->successTint
                                          : colors->tint;
      const auto fg = tone == "failure"   ? colors->dangerText
                      : tone == "success" ? colors->successText
                                          : colors->accentText;
      QCOMPARE(badge->palette().windowText().color(), fg);
      ZML_VISUAL(containsColor(badge->grab().toImage(), bg));
    }
    QCOMPARE(seen, QSet<QString>({"success", "failure", "active"}));
    if (keepReview())
      capture(window, name + "-tools");
  }

  void inspectNavigation(MainWindow *window, QTabBar *tabs, const QString &name,
                         const ThemeColors *colors) {
    const QStringList suffixes = {"-home", "-instances", "-runtime", "-local-resources", "-downloads", "-resources", "-chat",
                                  "-settings"};
    seedConversation();
    const auto dock = window->findChildren<QToolButton *>("dockButton");
    for (int index = 1; index < suffixes.size(); ++index) {
      QTest::mouseClick(index == 7 ? window->findChild<QToolButton *>("settingsButton") : dock.at(index), Qt::LeftButton);
      QTRY_COMPARE(tabs->currentIndex(), index);
      if (keepReview())
        capture(window, name + suffixes.at(index));
      if (index == 1 && colors) {
        auto *management = window->findChild<QTabWidget *>("managementTabs");
        QVERIFY(management);
        auto *tree = window->findChild<QTreeWidget *>("instanceTree");
        QVERIFY(tree && tree->topLevelItem(0));
        tree->setCurrentItem(tree->topLevelItem(0));
        QTest::keyClick(tree, Qt::Key_Return);
        window->setVisualEffect(VisualEffect::Off);
        auto *jvm = management->findChild<QWidget *>("jvmArgumentsPage");
        QVERIFY(jvm);
        management->setCurrentWidget(jvm);
        QCoreApplication::processEvents();
        QVERIFY(jvm->isVisible());
        ZML_VISUAL(hasFill(jvm, colors->surface, 183));
        auto *common = jvm->findChild<QScrollArea *>();
        QVERIFY(common && common->widget() && !common->widget()->autoFillBackground());
        QVERIFY(!common->viewport()->autoFillBackground());
        if (keepReview()) capture(window, name + "-jvm");
        for (const char *id : {"launchSettingsScroll", "manageInstanceLifecycle", "packMigration"}) {
          auto *area = management->findChild<QScrollArea *>(id);
          QVERIFY(area);
          management->setCurrentWidget(area);
          QCoreApplication::processEvents();
          QVERIFY(area->isVisible());
          ZML_VISUAL(hasFill(area->viewport(), colors->surface, 183));
          QVERIFY(area->widget());
          QVERIFY(!area->widget()->autoFillBackground());
          if (keepReview()) capture(window, name + "-" + id);
        }
        management->setCurrentIndex(0);
        window->setVisualEffect(VisualEffect::Frosted);
      }
      // 日志和筛选框都位于运行管理页，切换到该页后再检查实际显示和高亮。
      if (index == 2 && colors) {
        auto *log = window->findChild<QPlainTextEdit *>("gameLog");
        QVERIFY(log && log->isVisible());
        const auto foreground = [log](const QString &text) {
          return log->document()->find(text).charFormat().foreground().color();
        };
        QCOMPARE(foreground("INFO"), colors->logInfo);
        QCOMPARE(foreground("WARN"), colors->logWarn);
        QCOMPARE(foreground("ERROR"), colors->logError);
        QCOMPARE(foreground("Ready"), colors->ansiGreen);
        ZML_VISUAL(hasFill(log, colors->input, 156));
        QCOMPARE(log->palette().text().color(), colors->ink);
        auto *filter = window->findChild<QLineEdit *>("gameLogFilter");
        QVERIFY(filter && filter->isVisible());
        QCOMPARE(filter->palette().placeholderText().color(),
                 colors->placeholder);
        filter->setText("theme");
        const auto match = log->document()->find("theme");
        QCOMPARE(match.charFormat().background().color(), colors->logMatch);
        QCOMPARE(match.charFormat().foreground().color(), colors->logMatchText);
        filter->clear();
      }
      if (index == 5)
        ThemeReview::resources(window, colors, reviewPath(name + "-rows"), english);
      if (index == 6)
        inspectConversation(window, name, colors);
    }

    // 分类图标在启动时就已注册。应用新配色后复用同一批 QIcon，且没有重样。
    auto *nav = window->findChild<SettingsPage *>("settingsPage")->findChild<QListWidget *>("settingsNavigation");
    QVERIFY(nav && nav->isVisible());
    QCOMPARE(nav->count(), 8);
    if (colors) ZML_VISUAL(hasFill(nav, colors->input, 156));
    QList<QImage> shapes;
    const auto dpr = nav->devicePixelRatioF();
    for (int row = 0; row < nav->count(); ++row) {
      const auto icon = nav->item(row)->icon();
      const auto normal = icon.pixmap({32, 32}, dpr);
      QVERIFY(!normal.isNull());
      ZML_VISUAL(normal.size() == QSize(32, 32) * dpr);
      const auto shape = normal.toImage().convertToFormat(QImage::Format_Alpha8);
      ZML_VISUAL(!shapes.contains(shape));
      shapes.append(shape);
      if (colors) {
        ZML_VISUAL(containsColor(normal.toImage(), colors->icon));
        ZML_VISUAL(containsColor(icon.pixmap(32, QIcon::Selected).toImage(),
                              colors->iconSelected));
        ZML_VISUAL(containsColor(icon.pixmap(32, QIcon::Disabled).toImage(),
                              colors->iconDisabled));
      }
    }
  }

  void verifyNative(MainWindow *window) {
    QCoreApplication::processEvents();
    QVERIFY(!ThemeColors::current());
    QCOMPARE(window->palette().window(), QApplication::palette().window());
    QVERIFY(window->styleSheet().isEmpty());
    QCOMPARE(window->style(), QApplication::style());
    auto *bar = window->findChild<TopBar *>("launcherBar");
    QVERIFY(bar);
    QCOMPARE(bar->style(), QApplication::style());
    for (auto *button : bar->findChildren<QToolButton *>())
      QCOMPARE(button->style(), QApplication::style());
    for (auto *widget : window->findChildren<QWidget *>())
      QVERIFY2(widget->styleSheet().isEmpty(), qPrintable(widget->objectName()));
  }

  void builtIn(MainWindow *window, ThemePage *center, QToolButton *top,
               QTabBar *tabs) {
    const auto previous = qEnvironmentVariable("ZML_THEME_PREVIOUS");
    const auto desired = qEnvironmentVariable("ZML_THEME_NEXT");
    const auto palette = qEnvironmentVariable("ZML_THEME_PALETTE");
    QCOMPARE(LauncherTheme::builtIn().size(), 10);
    QCOMPARE(center->current().key, previous);
    QVERIFY(center->notice().isEmpty());
    if (palette == "dark") {
      darkPalette();
      QCoreApplication::processEvents();
    }
    QTRY_COMPARE(window->styleSheet(), MainWindow::composedStyle(center->current()));
    if (previous.startsWith("default:")) {
      QCOMPARE(window->palette().window(), center->current().palette().window());
      QCOMPARE(window->palette().text(), center->current().palette().text());
    }
    if (previous == "builtin:zml.native") {
      verifyNative(window);
      inspectWindow(window);
    }
    if (center->current().colors)
      inspectColors(window, *center->current().colors);
    const auto initial = window->styleSheet();
    const auto neutral = MainWindow::composedStyle();
    QTest::mouseClick(top, Qt::LeftButton);
    QTRY_VERIFY(ThemeFixture::page());
    auto *page = ThemeFixture::page();
    auto *list = page->findChild<QListWidget *>("themeLibrary");
    QVERIFY(list && list->count() == 14); // 三种默认配色、内置分组标题和 10 张主题卡
    QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), previous);
    QCOMPARE(list->item(0)->text(), english ? "Default theme" : "默认主题");
    if (desired.isEmpty()) {
      QTest::mouseClick(page->findChild<QPushButton *>("restoreDefaultTheme"),
                        Qt::LeftButton);
      QTRY_COMPARE(ThemeFixture::page(), page);
      if (keepReview())
        capture(window, palette + "-default-center");
      QTest::mouseClick(page->findChild<QPushButton *>("cancelTheme"),
                        Qt::LeftButton);
      QTRY_VERIFY(!ThemeFixture::page());
      QCOMPARE(window->styleSheet(), neutral);
      QVERIFY(center->current().key.isEmpty());
      QVERIFY(!ThemeColors::current());
      QCOMPARE(window->palette().text().color(),
               QApplication::palette().text().color());
      inspectTree(window, palette + "-default", nullptr);
      inspectNavigation(window, tabs, palette + "-default", nullptr);
      return;
    }
    auto *tree = window->findChild<QTreeWidget *>("instanceTree");
    QVERIFY(tree && tree->topLevelItem(0));
    const auto liveIcon = tree->topLevelItem(0)->icon(0);
    const auto before = liveIcon.pixmap(32).toImage();
    auto *area = page->findChild<QScrollArea *>("themePreview");
    QVERIFY(area);
    auto *launch = area->findChild<QPushButton *>("launchGame");
    QVERIFY(launch);
    ThemeFixture::select(list, desired);
    const auto theme = LauncherTheme::load(QDir(home), desired);
    QVERIFY(theme);
    if (desired.startsWith("default:")) {
      QCOMPARE(theme->source, LauncherTheme::Source::Default);
      QCOMPARE(window->styleSheet(), initial);
      const auto system = QApplication::palette();
      const auto fixed = theme->palette();
      QCOMPARE(fixed.base().color().lightness() < fixed.text().color().lightness(),
               desired == "default:dark");
      QCOMPARE(area->widget()->palette().text(), fixed.text());
      QVERIFY(containsColor(area->widget()->grab().toImage(), fixed.window().color()));
      capture(window, palette + "-preview-" + desired.sliced(8));
      QTest::mouseClick(page->findChild<QPushButton *>("applyTheme"), Qt::LeftButton);
      QCOMPARE(center->current().key, desired);
      QCOMPARE(window->palette().text(), fixed.text());
      QCOMPARE(page->findChild<QLabel *>("themePreviewTitle")->palette().windowText(),
               fixed.windowText());
      QCOMPARE(QApplication::palette(), system);
      QCOMPARE(QToolTip::palette().toolTipBase(), fixed.toolTipBase());
      capture(window, palette + '-' + desired.sliced(8));
      return;
    }
    QCOMPARE(theme->source, LauncherTheme::Source::BuiltIn);
    QCOMPARE(theme->key, "builtin:" + theme->id);
    if (desired == "builtin:zml.native") {
      QCOMPARE(theme->name, english ? "System Native" : "系统原生");
      QVERIFY(theme->sheet.isEmpty() && !theme->colors);
      QCOMPARE(window->styleSheet(), initial);
      QCOMPARE(page->styleSheet(), initial);
      QCOMPARE(launch->style(), QApplication::style());
      QCOMPARE(launch->palette().buttonText(), QApplication::palette().buttonText());
      capture(window, palette + "-native-preview");
      // 通过真实视口点击，验证脱离父级 QSS 后示例仍能交互。
      const auto point = window->mapFromGlobal(launch->mapToGlobal(launch->rect().center()));
      QSignalSpy clicked(launch, &QPushButton::clicked);
      QTest::mouseClick(window->windowHandle(), Qt::LeftButton, {}, point);
      QCOMPARE(clicked.size(), 1);
      QTest::mouseClick(page->findChild<QPushButton *>("applyTheme"), Qt::LeftButton);
      QCOMPARE(center->current().key, desired);
      QCOMPARE(area->findChild<QPushButton *>("launchGame"), launch);
      verifyNative(window);
      verifyLayout(page, false);
      capture(window, palette + "-native-center");
      page->findChild<QPushButton *>("cancelTheme")->click();
      QTRY_VERIFY(!page->isVisible());
      capture(window, palette + "-native-home");
      QTest::mouseClick(window->findChild<QToolButton *>("settingsButton"), Qt::LeftButton);
      QCOMPARE(tabs->currentIndex(), 7);
      verifyNative(window);
      return;
    }
    QCOMPARE(theme->version, "1.1.0");
    QVERIFY(theme->colors);
    QCOMPARE(theme->logo.size(), QSize(256, 256));
    QVERIFY(!theme->sheet.isEmpty());
    QVERIFY(!list->currentItem()->icon().isNull());
    QCOMPARE(list->currentItem()->text(), theme->name);
    QCOMPARE(
        list->currentItem()->data(Qt::AccessibleDescriptionRole).toString(),
        theme->description);
    QCOMPARE(window->styleSheet(), initial);
    QCOMPARE(page->styleSheet(), initial);
    QCOMPARE(area->widget()->styleSheet(),
             MainWindow::composedStyle(theme->sheet, theme->colors));
    auto *instances = area->findChild<QListWidget *>("previewInstances");
    QVERIFY(instances && instances->count() > 0);
    QTRY_COMPARE(instances->verticalScrollBar()->maximum(), 0);
    const auto sample = instances->item(0)->icon();
    QVERIFY(!sample.isNull());
    ZML_VISUAL(containsColor(sample.pixmap(32).toImage(), theme->colors->icon));
    ZML_VISUAL(containsColor(sample.pixmap(32, QIcon::Selected).toImage(),
                          theme->colors->iconSelected));
    QVERIFY(!liveIcon.isNull());
    ZML_VISUAL(liveIcon.pixmap(32).toImage() == before);
    verifyLayout(page, false);
    auto *field = area->findChild<QLineEdit *>();
    QVERIFY(field);
    QCOMPARE(field->palette().base().color(), translucent(theme->colors->input, 156));
    QCOMPARE(field->palette().text().color(), theme->colors->ink);
    QCOMPARE(field->palette().placeholderText().color(),
             theme->colors->placeholder);
    const auto name = palette + '-' + theme->id;
    if (keepReview())
      capture(window, name + "-preview");
    QTest::mouseClick(page->findChild<QPushButton *>("applyTheme"),
                      Qt::LeftButton);
    QTRY_COMPARE(ThemeFixture::page(), page);
    QCOMPARE(center->current().key, desired);
    ZML_VISUAL(liveIcon.pixmap(32).toImage() == sample.pixmap(32).toImage());
    if (keepReview())
      capture(window, name + "-center");
    inspectPage(page, *theme->colors, true, name);
    QTest::mouseClick(page->findChild<QPushButton *>("cancelTheme"),
                      Qt::LeftButton);
    QTRY_VERIFY(!ThemeFixture::page());
    QCOMPARE(window->styleSheet(),
             MainWindow::composedStyle(theme->sheet, theme->colors));
    QCOMPARE(tabs->currentIndex(), 0);
    inspectColors(window, *theme->colors);
    QVERIFY(top->accessibleName().contains(theme->name));
    QVERIFY(!top->icon().isNull());
    inspectTree(window, name, &*theme->colors);
    inspectNavigation(window, tabs, name, &*theme->colors);
    auto *entry = window->findChild<QPushButton *>("openThemeCenter");
    QVERIFY(entry && entry->isVisible() && entry->isEnabled());
    QVERIFY(entry->accessibleDescription().contains(theme->name));
    window->resize(720, 480);
    QTRY_COMPARE(top->toolButtonStyle(), Qt::ToolButtonIconOnly);
    QCOMPARE(window->size(), QSize(720, 480));
    auto *bar = window->findChild<TopBar *>();
    QVERIFY(bar && bar->rect().contains(top->geometry()));
    for (const auto &control : {"windowMinimizeButton", "windowMaximizeButton",
                                "windowCloseButton"}) {
      const auto *button = bar->findChild<QToolButton *>(control);
      QVERIFY(button && button->isVisible() &&
              bar->rect().contains(button->geometry()));
      QVERIFY(!button->geometry().intersects(top->geometry()));
    }
    if (theme->id == "zml.midnight-oled" || theme->id == "zml.apricot-paper")
      capture(window, name + "-narrow");
    QTest::mouseClick(entry, Qt::LeftButton);
    QTRY_VERIFY(ThemeFixture::page());
    page = ThemeFixture::page();
    QCOMPARE(page->styleSheet(), window->styleSheet());
    verifyLayout(page, true);
    auto *library = page->findChild<QListWidget *>("themeLibrary");
    QCOMPARE(library->currentItem()->text(), theme->name);
    if (keepReview() || theme->id == "zml.arctic-frost")
      capture(window, name + "-narrow-center");
    QTest::keyClick(library, Qt::Key_Escape);
    QTRY_VERIFY(!ThemeFixture::page());
    QCOMPARE(tabs->currentIndex(), 7);
    QCOMPARE(window->styleSheet(),
             MainWindow::composedStyle(theme->sheet, theme->colors));

    // Each preset must be able to return directly to the platform theme.
    window->resize(1200, 800);
    QTest::mouseClick(window->findChild<QToolButton *>("dockButton"), Qt::LeftButton);
    QCOMPARE(tabs->currentIndex(), 0);
    QTest::mouseClick(top, Qt::LeftButton);
    QTRY_COMPARE(ThemeFixture::page(), page);
    QTest::mouseClick(page->findChild<QPushButton *>("restoreDefaultTheme"),
                      Qt::LeftButton);
    QVERIFY(center->current().key.isEmpty() && !ThemeColors::current());
    QCOMPARE(window->styleSheet(), neutral);
    QTest::mouseClick(page->findChild<QPushButton *>("cancelTheme"),
                      Qt::LeftButton);
    QTRY_VERIFY(!ThemeFixture::page());
    QCOMPARE(tabs->currentIndex(), 0);
    if (keepReview())
      capture(window, name + "-restored");
    // Leave the preset selected for a new process to verify real startup.
    QTest::mouseClick(top, Qt::LeftButton);
    QTRY_COMPARE(ThemeFixture::page(), page);
    ThemeFixture::select(list, desired);
    QTest::mouseClick(page->findChild<QPushButton *>("applyTheme"),
                      Qt::LeftButton);
    QCOMPARE(center->current().key, desired);
  }

  void verifyLayout(ThemePage *page, bool narrow) {
    QVERIFY(!page->isWindow());
    QVERIFY(!QApplication::activeModalWidget());
    QCoreApplication::processEvents();
    auto *list = page->findChild<QListWidget *>("themeLibrary");
    auto *area = page->findChild<QScrollArea *>("themePreview");
    QVERIFY(list && area);
    QTRY_COMPARE(list->horizontalScrollBar()->maximum(), 0);
    QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
    QTRY_VERIFY(narrow ? area->mapTo(page, QPoint()).y() >
                             list->mapTo(page, list->rect().bottomLeft()).y()
                       : area->mapTo(page, QPoint()).x() >
                             list->mapTo(page, list->rect().topRight()).x());
    for (const auto &name :
         {"importTheme", "cancelTheme", "applyTheme", "restoreDefaultTheme"}) {
      auto *button = page->findChild<QPushButton *>(name);
      QVERIFY(button && button->isVisible());
      QVERIFY(page->rect().contains(
          QRect(button->mapTo(page, QPoint()), button->size())));
    }
  }

private slots:
  void userEntry() {
    MainWindow *window = nullptr;
    for (auto *widget : QApplication::topLevelWidgets())
      if (widget->objectName() == "launcherWindow")
        window = dynamic_cast<MainWindow *>(widget);
    QVERIFY(window && window->isVisible());
    window->resize(1200, 800);
    window->activateWindow();
    QTRY_COMPARE(window->devicePixelRatioF(),
                 qEnvironmentVariable("QT_SCALE_FACTOR").toDouble());
    auto *top = window->findChild<QToolButton *>("themeButton");
    auto *center = window->findChild<ThemePage *>();
    auto *tabs = window->findChild<QTabBar *>("launcherTabs");
    QVERIFY(top && center && tabs && top->isVisible());
    QVERIFY(
        top->accessibleName().contains(english ? "Appearance settings" : "外观设置"));
    const auto initial = MainWindow::composedStyle();
    const auto phase = qEnvironmentVariable("ZML_THEME_PHASE");
    if (phase.startsWith("wallpaper-")) {
      top->click();
      QTRY_VERIFY(center->isVisible());
      auto *preview = center->findChild<QLabel *>("wallpaperPreview");
      QVERIFY(preview && !preview->pixmap().isNull());
      QCOMPARE(center->notice().isEmpty(), phase == "wallpaper-loaded");
      QCOMPARE(preview->pixmap().toImage().pixelColor(10, 10) == QColor(Qt::red),
               phase == "wallpaper-loaded");
      return;
    }
    if (phase.startsWith("glass-")) {
      window->resize(720, 480);
      top->click();
      QTRY_VERIFY(center->isVisible());
      auto *nav = center->findChild<QTabBar *>("appearanceTabs");
      QVERIFY(nav);
      QTRY_VERIFY(nav->isVisible());
      QCOMPARE(nav->currentIndex(), 0);
      auto *list = center->findChild<QListWidget *>("themeLibrary");
      ThemeFixture::select(list, "builtin:zml.cloud-white");
      capture(window, phase + "-themes");
      QTest::mouseClick(nav, Qt::LeftButton, {}, nav->tabRect(1).center());
      auto *glass = center->findChild<QComboBox *>("visualEffect");
      QVERIFY(glass && glass->isVisible());
      QVERIFY(!list->isVisible());
      QVERIFY(!center->findChild<QPushButton *>("applyTheme")->isVisible());
      auto *wallpaper = center->findChild<QComboBox *>("wallpaperChoice");
      auto *preview = center->findChild<QLabel *>("wallpaperPreview");
      QVERIFY(wallpaper && preview && !preview->pixmap().isNull());
      QCOMPARE(wallpaper->count(), LauncherTheme::builtIn().size() + 2);
      QCOMPARE(wallpaper->currentData().toString(), phase == "glass-off" ? QString{} : QString("builtin:zml.sakura-notes"));
      const auto before = preview->pixmap().toImage();
      if (phase != "glass-liquid") {
        QTest::keyClick(wallpaper, phase == "glass-off" ? Qt::Key_End : Qt::Key_Home);
        QVERIFY(before != preview->pixmap().toImage());
      }
      auto *slider = center->findChild<QSlider *>("wallpaperTransparency");
      QVERIFY(slider && slider->isVisible());
      QCOMPARE(slider->value(), phase == "glass-off" ? 0 : 40);
      slider->setValue(40);
      QCoreApplication::processEvents();
      const auto frame = window->grab().toImage();
      QVERIFY(qAbs(frame.pixelColor(1, frame.height() / 2).alpha() - 153) <= 1);
      if (phase == "glass-on") {
        auto *color = center->findChild<QPushButton *>("chooseSolidColor");
        QVERIFY(color);
        color->click();
        QTRY_VERIFY(qobject_cast<QColorDialog *>(QApplication::activeModalWidget()));
        auto *picker = qobject_cast<QColorDialog *>(QApplication::activeModalWidget());
        picker->setCurrentColor(QColor("#214365"));
        picker->accept();
        QTRY_COMPARE(wallpaper->currentData().toString(), "#214365");
        QCOMPARE(preview->pixmap().toImage().pixelColor(10, 10), QColor("#214365"));
        const auto path = QDir(home).filePath("custom.png");
        QImage picture(120, 80, QImage::Format_RGB32);
        picture.fill(Qt::red);
        QVERIFY(picture.save(path));
        auto *choose = center->findChild<QPushButton *>("chooseWallpaper");
        QVERIFY(choose);
        choose->click();
        QTRY_VERIFY(qobject_cast<QFileDialog *>(QApplication::activeModalWidget()));
        auto *file = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        file->setDirectory(home);
        file->selectFile("custom.png");
        QVERIFY(QMetaObject::invokeMethod(file, "accept"));
        QTRY_COMPARE(wallpaper->currentData().toString(), path);
        QCOMPARE(preview->pixmap().toImage().pixelColor(10, 10), QColor(Qt::red));
      }
      QCOMPARE(glass->count(), 3);
      QCOMPARE(glass->currentIndex(), phase == "glass-off" ? 1 : phase == "glass-liquid" ? 0 : 2);
      QTest::keyClick(glass, phase == "glass-off" ? Qt::Key_Home :
                             phase == "glass-liquid" ? Qt::Key_End : Qt::Key_Up);
      QCOMPARE(glass->currentIndex(), phase == "glass-off" ? 0 : phase == "glass-liquid" ? 2 : 1);
      capture(window, phase + "-options");
      QTest::keyClick(nav, Qt::Key_Left);
      QVERIFY(list->isVisible());
      QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), "builtin:zml.cloud-white");
      QVERIFY(center->current().key.isEmpty());
      return;
    }
    if (phase == "sequence" || phase == "builtin") {
      // Supply harmless local log entries before recoloring the existing
      // document.
      auto *log = window->findChild<GameLogWidget *>("homeGameLog");
      QVERIFY(log && !log->isVisible());
      log->appendLog("[10:03:00] [Preview/INFO] Local theme sample\n"
                     "[10:03:01] [Preview/WARN] Example warning\n"
                     "[10:03:02] [Preview/ERROR] Example error\n"
                     "[10:03:03] [Preview/INFO] \x1b[32mReady\x1b[0m\n");
    }
    if (phase == "sequence") {
      switchInPlace(window, center, top);
    } else if (phase == "builtin") {
      builtIn(window, center, top, tabs);
    } else if (phase == "apply") {
      QCOMPARE(window->styleSheet(), initial);
      capture(window, "01-home-default");
      QTest::mouseClick(top, Qt::LeftButton);
      QTRY_VERIFY(ThemeFixture::page());
      auto *page = ThemeFixture::page();
      QCOMPARE(page->windowTitle(), english ? "Appearance Settings" : "外观设置中心");
      verifyLayout(page, false);
      auto *list = page->findChild<QListWidget *>("themeLibrary");
      QCOMPARE(list->currentItem()->text(),
               english ? "Default theme" : "默认主题");
      capture(window, "02-center-default");
      ThemeFixture::select(list, "builtin:zml.cloud-white");
      QVERIFY(page->findChild<QScrollArea *>("themePreview")
                  ->widget()
                  ->styleSheet() != initial);
      const auto path = QDir(home).filePath("sample.zip");
      QVERIFY(ThemeFixture::package(path));
      ThemeFixture::importFile(page, path);
      QCOMPARE(list->currentItem()->text(), title);
      QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), key);
      QCOMPARE(window->styleSheet(), initial);
      QCOMPARE(page->styleSheet(), initial);
      verifyLayout(page, false);
      capture(window, "03-center-import");
      auto *sample = page->findChild<QTabBar *>("launcherTabs");
      QVERIFY(sample);
      QTest::mouseClick(sample, Qt::LeftButton, {},
                        sample->tabRect(1).center());
      QCOMPARE(sample->currentIndex(), 1);
      capture(window, "04-center-chat");
      QTest::mouseClick(sample, Qt::LeftButton, {},
                        sample->tabRect(2).center());
      QCOMPARE(sample->currentIndex(), 2);
      capture(window, "05-center-settings");
      QTest::mouseClick(page->findChild<QPushButton *>("applyTheme"),
                        Qt::LeftButton);
      QTRY_COMPARE(ThemeFixture::page(), page);
      QTest::mouseClick(page->findChild<QPushButton *>("cancelTheme"),
                        Qt::LeftButton);
      QTRY_VERIFY(!ThemeFixture::page());
      QCOMPARE(center->current().key, key);
      QCOMPARE(window->styleSheet(), MainWindow::composedStyle(ThemeFixture::sheet));
      QVERIFY(window->styleSheet().contains(ThemeFixture::sheet));
      capture(window, "06-home-applied");
    } else if (phase == "reopen") {
      QCOMPARE(center->current().key, key);
      QCOMPARE(window->styleSheet(), MainWindow::composedStyle(ThemeFixture::sheet));
      QVERIFY(top->accessibleName().contains(title));
      QTest::mouseClick(window->findChild<QToolButton *>("settingsButton"), Qt::LeftButton);
      auto *settings = window->findChild<SettingsPage *>("settingsPage");
      QTRY_VERIFY(settings && settings->isVisible());
      auto *entry = settings->findChild<QPushButton *>("openThemeCenter");
      QVERIFY(entry && entry->isVisible() && entry->isEnabled());
      QVERIFY(entry->accessibleDescription().contains(title));
      capture(window, "07-settings-reopened");
      window->resize(720, 480);
      QTRY_COMPARE(top->toolButtonStyle(), Qt::ToolButtonIconOnly);
      QCOMPARE(window->size(), QSize(720, 480));
      capture(window, "08-settings-narrow");
      QTest::mouseClick(entry, Qt::LeftButton);
      QTRY_VERIFY(ThemeFixture::page());
      auto *page = ThemeFixture::page();
      verifyLayout(page, true);
      auto *list = page->findChild<QListWidget *>("themeLibrary");
      QCOMPARE(list->currentItem()->text(), title);
      capture(window, "09-center-narrow");
      QTest::keyClick(list, Qt::Key_Home);
      QTRY_COMPARE(list->currentRow(), 0);
      QTest::mouseClick(page->findChild<QPushButton *>("cancelTheme"),
                        Qt::LeftButton);
      QCOMPARE(center->current().key, key);
      QCOMPARE(window->styleSheet(), MainWindow::composedStyle(ThemeFixture::sheet));
      // 系统配色改变后仍保留已应用的主题，预览及操作栏使用各自的样式。
      darkPalette();
      QTRY_COMPARE(window->styleSheet(),
                   MainWindow::composedStyle(ThemeFixture::sheet));
      window->resize(1200, 800);
      top->click();
      QTRY_VERIFY(ThemeFixture::page());
      page = ThemeFixture::page();
      ThemeFixture::select(page->findChild<QListWidget *>("themeLibrary"), {});
      capture(window, "10-center-dark");
      page->findChild<QPushButton *>("cancelTheme")->click();
    } else if (phase == "rescue") {
      QVERIFY(QCoreApplication::arguments().contains("--no-theme"));
      QCOMPARE(window->styleSheet(), initial);
      QVERIFY(!center->notice().isEmpty());
      QTest::mouseClick(top, Qt::LeftButton);
      QTRY_VERIFY(ThemeFixture::page());
      auto *page = ThemeFixture::page();
      capture(window, "11-center-rescue");
      auto *restore = page->findChild<QPushButton *>("restoreDefaultTheme");
      QVERIFY(restore->isEnabled());
      QTest::mouseClick(restore, Qt::LeftButton);
      QTRY_COMPARE(ThemeFixture::page(), page);
      QTest::mouseClick(page->findChild<QPushButton *>("cancelTheme"),
                        Qt::LeftButton);
      QTRY_VERIFY(!ThemeFixture::page());
      QCOMPARE(window->styleSheet(), initial);
      QVERIFY(center->notice().isEmpty());
    } else if (phase == "complete" || phase == "complete-reopened") {
      const auto preset =
          LauncherTheme::load(QDir(home), "builtin:zml.sakura-notes");
      QVERIFY(preset && preset->colors);
      if (phase == "complete") {
        auto metadata = ThemeFixture::manifest();
        metadata["formatVersion"] = 2;
        metadata["id"] = "studio.complete";
        QJsonObject colors{{"version", 1}};
        for (const auto &[name, field] : ThemeColors::fields())
          colors.insert(QLatin1String(name), ((*preset->colors).*field).name());
        metadata["colors"] = colors;
        auto files = ThemeFixture::files(metadata);
        files["theme.qss"] =
            "QFrame#chatUserMessage { background: theme(chatUser); }";
        const auto path = QDir(home).filePath("complete.zip");
        QVERIFY(ThemeFixture::package(path, files));
        QTest::mouseClick(top, Qt::LeftButton);
        QTRY_VERIFY(ThemeFixture::page());
        ThemeFixture::importFile(center, path);
        QVERIFY(!ThemeColors::current());
        QCOMPARE(window->styleSheet(), initial);
        QTest::mouseClick(center->findChild<QPushButton *>("applyTheme"),
                          Qt::LeftButton);
        inspectPage(center, *preset->colors, true);
        QTest::mouseClick(center->findChild<QPushButton *>("cancelTheme"),
                          Qt::LeftButton);
      }
      QCOMPARE(center->current().key, "package:studio.complete");
      QCOMPARE(center->current().colors, preset->colors);
      inspectColors(window, *preset->colors);
      if (phase == "complete-reopened") {
        QTest::mouseClick(top, Qt::LeftButton);
        QTRY_VERIFY(ThemeFixture::page());
        QTest::mouseClick(
            center->findChild<QPushButton *>("restoreDefaultTheme"),
            Qt::LeftButton);
        QCOMPARE(window->styleSheet(), initial);
        QVERIFY(!ThemeColors::current());
      }
    } else if (phase == "legacy") {
      QTest::mouseClick(top, Qt::LeftButton);
      QTRY_VERIFY(ThemeFixture::page());
      for (const QString name : {"Simple.qss", "Archive.zip"}) {
        const auto file = QDir(home).filePath(name);
        if (name.endsWith(".qss"))
          QVERIFY(ThemeFixture::write(file, ThemeFixture::sheet));
        else
          QVERIFY(ThemeFixture::package(file,
                                        {{"theme.qss", ThemeFixture::sheet}}));
        ThemeFixture::importFile(center, file);
        QTest::mouseClick(center->findChild<QPushButton *>("applyTheme"),
                          Qt::LeftButton);
        QCOMPARE(center->current().key, QFileInfo(file).completeBaseName());
        QVERIFY(!ThemeColors::current());
        QCOMPARE(window->styleSheet(), MainWindow::composedStyle(ThemeFixture::sheet));
      }
      QTest::mouseClick(center->findChild<QPushButton *>("restoreDefaultTheme"),
                        Qt::LeftButton);
      QCOMPARE(window->styleSheet(), initial);
    } else {
      QCOMPARE(phase, "default");
      QVERIFY(center->current().key.isEmpty() && center->notice().isEmpty());
      QCOMPARE(window->styleSheet(), initial);
      capture(window, "12-home-restored");
      inspectWindow(window);
      // 同 ID 的外部副本只能写入导入命名空间。
      const auto original =
          LauncherTheme::load(QDir(home), "builtin:zml.cloud-white");
      QVERIFY(original);
      auto metadata = ThemeFixture::manifest();
      metadata["id"] = "zml.cloud-white";
      const auto path = QDir(home).filePath("copy.zip");
      QVERIFY(ThemeFixture::package(path, ThemeFixture::files(metadata)));
      top->click();
      QTRY_VERIFY(ThemeFixture::page());
      auto *page = ThemeFixture::page();
      ThemeFixture::importFile(page, path);
      const auto *list = page->findChild<QListWidget *>("themeLibrary");
      QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(),
               "package:zml.cloud-white");
      page->findChild<QPushButton *>("cancelTheme")->click();
      QCOMPARE(*LauncherTheme::load(QDir(home), "builtin:zml.cloud-white"),
               *original);
    }
    QCOMPARE(QKeychain::fixture.reads, 0);
    QCOMPARE(QKeychain::fixture.writes, 0);
    QCOMPARE(QKeychain::fixture.deletions, 0);
    auto *close = window->findChild<QToolButton *>("windowCloseButton");
    QVERIFY(close && close->isVisible());
    QTest::mouseClick(close, Qt::LeftButton);
    QTRY_VERIFY(!window->isVisible());
  }
};

static void runThemeEntry() {
  const auto root = qEnvironmentVariable("ZML_THEME_TEST_HOME");
  if (root.isEmpty() || root != QDir::homePath() ||
      root + "/config" != qEnvironmentVariable("XDG_CONFIG_HOME") ||
      !QFileInfo::exists(root + "/.theme-entry-test"))
    qFatal("Run with the disposable theme entry test profile");
  QTimer::singleShot(0, QCoreApplication::instance(), [] {
    QApplication::setQuitOnLastWindowClosed(false);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    ThemeEntryTest test;
    QCoreApplication::exit(QTest::qExec(&test, QStringList{"theme-entry"}));
  });
}
Q_COREAPP_STARTUP_FUNCTION(runThemeEntry)

#include "ThemeEntryTest.moc"
