#include "../FieldFill.hpp"
#include "AppContext/AppContext.hpp"
#include "Gui/GeneralSettingsSection.hpp"
#include "Gui/LauncherTranslations.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/TabManager.hpp"
#include "Gui/LauncherTheme.hpp"
#include "Gui/ThemePage.hpp"
#include "ThemeFixture.hpp"
#include <archive.h>
#include <archive_entry.h>
#include <QSignalSpy>
#include <QTest>
#include <QXmlStreamReader>

namespace {
using Error = SettingsSection::Error;
using Mode = SettingsSection::SaveMode;

struct Fixture {
  QTemporaryDir work;
  AppContext context{QDir(work.filePath("config"))};
  bool allowed = true;
  int saved = 0, deferred = 0, completed = 0, bound = 0;
  QAction permission;
  SettingsPage page;
  QPointer<GeneralSettingsSection> section;

  GeneralSettingsSection::Services services() {
    return {.canSave = [this] { return allowed; },
            .refreshHome = [this] { ++saved; },
            .setupDeferred = [this] { ++deferred; },
            .setupCompleted = [this] { ++completed; },
            .connectChanges =
                [this](GeneralSettingsSection &created) {
                  ++bound;
                  section = &created;
                  QObject::connect(&permission, &QAction::changed, &created,
                                   &GeneralSettingsSection::contextChanged);
                }};
  }

  bool open() {
    if (!work.isValid() ||
        !page.registerPage(makeGeneralSettingsPage(context, services())))
      return false;
    page.resize(850, 560);
    page.show();
    return section && section->isVisible();
  }

  QComboBox *directory() const {
    return page.findChild<QComboBox *>("defaultGameDirectory");
  }
  QComboBox *mode() const {
    return page.findChild<QComboBox *>("defaultLaunchMode");
  }
  QPushButton *button(const char *name) const {
    return page.findChild<QPushButton *>(name);
  }
  QLabel *message() const {
    return page.findChild<QLabel *>("generalSettingsStatus");
  }
};

bool initialize(Fixture &f) {
  const auto path = f.work.filePath("first");
  auto settings = f.context.settings;
  settings.defaultDirectory = path;
  const auto first = DotMinecraft::create(QDir(path), f.context);
  return f.context.saveLauncherSetup(settings, {}, first).has_value();
}

QByteArray readFile(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    return {};
  return file.readAll();
}

bool makeFile(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
         file.write("fixture") == 7;
}

QString entered(const Fixture &f) {
  return QDir::fromNativeSeparators(f.directory()->currentText());
}
} // namespace

class GeneralSettingsTest final : public QObject {
  Q_OBJECT
private slots:
  void lazyFactoryAndDiscard();
  void firstUse();
  void themePreference();
  void versionedThemePackage();
  void themeRecovery();
  void completeThemeColors();
  void themePackage();
  void languagePreference();
#ifdef ZML_TEST_TRANSLATIONS
  void compiledTranslations();
  void languageRestart();
  void translatedFileDialog();
  void translatedWidgets();
#endif
  void firstUseRetry();
  void readOnlyAndRetry();
  void permissionsDuringSave();
  void mergeLatest();
  void conflictsAndRefresh();
  void changedTargets();
  void validation();
  void saveFailure_data();
  void saveFailure();
  void registerSamePath();
  void directoryPickers();
  void hostLayoutAndClose_data();
  void hostLayoutAndClose();
};

void GeneralSettingsTest::themePreference() {
  Fixture f;
  QVERIFY(initialize(f));
  TabManager tabs;
  auto *settings = new SettingsPage;
  tabs.createTab("设置", settings);
  QVERIFY(settings->registerPage(makeGeneralSettingsPage(f.context, f.services())));
  auto *center = new ThemePage(tabs, f.context,
                     {.canSave = [&] { return f.allowed; },
                      .notifyChanged = [&] { f.section->contextChanged(); }});
  MainWindow host(tabs);
  center->attach(host);
  host.resize(1100, 700);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  const auto initial = host.styleSheet();
  const auto json = readFile(f.context.launcherConfig);
  const auto appIcon = QApplication::windowIcon().cacheKey();
  auto *top = host.findChild<QToolButton *>("themeButton");
  auto *entry = settings->findChild<QPushButton *>("openThemeCenter");
  auto *language = settings->findChild<QComboBox *>("launcherLanguage");
  auto *directory = settings->findChild<QComboBox *>("defaultGameDirectory");
  QVERIFY(top && entry && language && directory);
  QVERIFY(!settings->findChild<QComboBox *>("launcherTheme"));
  QVERIFY(entry->isEnabled() && top->isVisible() && !top->icon().isNull());
  QVERIFY(top->accessibleName().contains("默认主题"));
  QCOMPARE(top->toolButtonStyle(), Qt::ToolButtonIconOnly);
  const auto draft = f.work.filePath("draft-directory");
  directory->setEditText(draft);
  language->setCurrentIndex(language->findData("en"));
  QVERIFY(f.section->state().dirty);
  const auto path = f.work.filePath("Example.zip");
  QVERIFY(ThemeFixture::package(path));

  QTest::mouseClick(top, Qt::LeftButton);
  QTRY_VERIFY(ThemeFixture::page());
  auto *page = ThemeFixture::page();
  auto *list = page->findChild<QListWidget *>("themeLibrary");
  auto *apply = page->findChild<QPushButton *>("applyTheme");
  auto *area = page->findChild<QScrollArea *>("themePreview");
  QVERIFY(list && apply && area);
  QTRY_VERIFY(area->widget()->isVisible());
  QVERIFY(!apply->isEnabled());
  QCOMPARE(list->currentRow(), 0);
  QCOMPARE(list->currentItem()->text(), "默认主题");
  const auto neutral = page->styleSheet();
  ThemeFixture::importFile(page, {});
  QCOMPARE(list->count(), 5); // 此目标未链接配色包，仍有三种默认配色、内置分组和系统原生。
  ThemeFixture::importFile(page, path);
  QCOMPARE(list->currentItem()->text(), "测试主题");
  QCOMPARE(list->currentItem()->data(Qt::AccessibleDescriptionRole).toString(),
           "用于本地预览的示例配色。");
  QVERIFY(!list->currentItem()->icon().isNull());
  QVERIFY(list->currentItem()->toolTip().contains("1.0.0"));
  QVERIFY(list->currentItem()->data(Qt::AccessibleTextRole).toString()
              .contains("ZML Theme Collection"));
  const QString key = "package:zml.fixture";
  QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), key);
  QCOMPARE(host.styleSheet(), initial);
  QCOMPARE(page->styleSheet(), neutral);
  QCOMPARE(area->widget()->styleSheet(), MainWindow::composedStyle(ThemeFixture::sheet));
  QCOMPARE(readFile(f.context.launcherConfig), json);
  auto *launcher = area->findChild<QPushButton *>("launchGame");
  auto *progress = area->findChild<QProgressBar *>();
  auto *navigation = area->findChild<QTabBar *>("launcherTabs");
  QVERIFY(launcher && progress && navigation);
  QCOMPARE(progress->value(), 65);
  QTest::mouseClick(launcher, Qt::LeftButton);
  QCOMPARE(progress->value(), 100);
  navigation->setCurrentIndex(1);
  QTRY_VERIFY(area->findChild<QFrame *>("chatAssistantMessage")->isVisible());
  navigation->setCurrentIndex(2);
  QTRY_VERIFY(area->findChild<QLabel *>("toolCallState")->isVisible());
  ThemeFixture::importFile(page, path);
  QVERIFY(page->findChild<QLabel *>("themeStatus")->text().contains("已存在"));
  QCOMPARE(LauncherTheme::installed(f.context.launcherProfileDir), QStringList{key});
  // 普通切页保留待预览项，明确返回才取消预览。
  tabs.selectTab(settings);
  QTRY_VERIFY(settings->isVisible());
  QTest::mouseClick(entry, Qt::LeftButton);
  QTRY_COMPARE(ThemeFixture::page(), page);
  QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), key);
  QTest::keyClick(list, Qt::Key_Escape);
  QTRY_VERIFY(!ThemeFixture::page());
  QVERIFY(settings->isVisible() && f.section->state().dirty);
  QCOMPARE(host.styleSheet(), initial);
  QCOMPARE(readFile(f.context.launcherConfig), json);

  QTest::mouseClick(entry, Qt::LeftButton);
  QTRY_VERIFY(ThemeFixture::page());
  page = ThemeFixture::page();
  list = page->findChild<QListWidget *>("themeLibrary");
  QCOMPARE(list->currentRow(), 0);
  for (const auto *choice : {"default:light", "default:dark", "builtin:zml.native"}) {
    QTest::keyClick(list, Qt::Key_Down);
    QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), QString::fromLatin1(choice));
  }
  QCOMPARE(list->currentItem()->text(), "系统原生");
  QCOMPARE(host.styleSheet(), initial);
  QTest::keyClick(list, Qt::Key_Down);
  QTRY_COMPARE(list->currentItem()->data(Qt::UserRole).toString(), key);
  apply = page->findChild<QPushButton *>("applyTheme");
  QSignalSpy committed(center, &ThemePage::currentChanged);
  f.allowed = false;
  QTest::mouseClick(apply, Qt::LeftButton);
  QVERIFY(!committed.count());
  QCOMPARE(host.styleSheet(), initial);
  QCOMPARE(readFile(f.context.launcherConfig), json);
  QVERIFY(page->findChild<QLabel *>("themeStatus")->text().contains("暂时无法"));
  f.allowed = true;
  const auto file = f.context.launcherConfig;
  f.context.launcherConfig = f.work.path(); // 配置目标被目录占用
  QTest::mouseClick(apply, Qt::LeftButton);
  QVERIFY(!committed.count());
  QCOMPARE(center->current().key, QString{});
  QCOMPARE(host.styleSheet(), initial);
  QCOMPARE(readFile(file), json);
  QVERIFY(page->findChild<QLabel *>("themeStatus")->text().contains("无法保存"));
  QVERIFY(ThemeFixture::page() && apply->isEnabled());
  f.context.launcherConfig = file;
  QTest::mouseClick(apply, Qt::LeftButton);
  QTRY_COMPARE(ThemeFixture::page(), page);
  QVERIFY(!apply->isEnabled());
  QTest::mouseClick(page->findChild<QPushButton *>("cancelTheme"), Qt::LeftButton);
  QTRY_VERIFY(!ThemeFixture::page());
  QCOMPARE(committed.size(), 1);
  QCOMPARE(center->current().key, key);
  QCOMPARE(f.context.settings.theme, key);
  QCOMPARE(host.styleSheet(), MainWindow::composedStyle(ThemeFixture::sheet));
  QCOMPARE(settings->findChild<QLabel *>("settingsTitle")->palette().windowText().color(),
           QColor("#128674"));
  QVERIFY(top->accessibleName().contains("测试主题"));
  QVERIFY(settings->findChild<QLabel *>("currentLauncherTheme")->text().contains("测试主题"));
  QCOMPARE(QApplication::windowIcon().cacheKey(), appIcon);
  QCOMPARE(f.context.settings.language, "system");
  QCOMPARE(language->currentData().toString(), "en");
  QCOMPARE(directory->currentText(), draft);
  QVERIFY(!QFileInfo::exists(draft));
  QVERIFY(f.section->state().dirty);
  QCOMPARE(f.section->state().error, Error::None);
  QCOMPARE(f.saved, 0);
  AppContext restored(f.context.launcherProfileDir);
  QCOMPARE(restored.settings.theme, key);
  QVERIFY(LauncherTheme::style(restored.launcherProfileDir, key));
  settings->findChild<QPushButton *>("settingsApply")->click();
  QCOMPARE(f.saved, 1);
  QCOMPARE(f.context.settings.theme, key);
  QCOMPARE(f.context.settings.language, "en");
  QCOMPARE(f.context.settings.defaultDirectory, draft);

  host.resize(720, 480);
  QTRY_COMPARE(top->toolButtonStyle(), Qt::ToolButtonIconOnly);
  QVERIFY(top->accessibleName().contains("测试主题"));
  QTest::keyClick(top, Qt::Key_Space);
  QTRY_VERIFY(ThemeFixture::page());
  page = ThemeFixture::page();
  list = page->findChild<QListWidget *>("themeLibrary");
  area = page->findChild<QScrollArea *>("themePreview");
  QTRY_VERIFY(list->mapTo(page, list->rect().bottomLeft()).y() <
              area->mapTo(page, QPoint()).y());
  QCOMPARE(list->horizontalScrollBar()->maximum(), 0);
  QCOMPARE(area->horizontalScrollBar()->maximum(), 0);
  QCOMPARE(page->styleSheet(), neutral);
  QTest::mouseClick(page->findChild<QPushButton *>("restoreDefaultTheme"), Qt::LeftButton);
  QTRY_COMPARE(host.styleSheet(), initial);
  QCOMPARE(committed.size(), 2);
  QVERIFY(f.context.settings.theme.isEmpty());
  QVERIFY(AppContext(f.context.launcherProfileDir).settings.theme.isEmpty());

  page->findChild<QPushButton *>("cancelTheme")->click();
  QVERIFY(settings->isVisible());
  // 单独 QSS 仍用文件名。导入后删除源文件，主题库中的副本应可独立工作。
  const auto legacy = f.work.filePath("海 风.qss");
  QVERIFY(ThemeFixture::write(legacy, ThemeFixture::sheet));
  top->click();
  QTRY_VERIFY(ThemeFixture::page());
  page = ThemeFixture::page();
  ThemeFixture::importFile(page, legacy);
  QVERIFY(QFile::remove(legacy));
  page->findChild<QPushButton *>("applyTheme")->click();
  QCOMPARE(f.context.settings.theme, "海 风");
  QCOMPARE(AppContext(f.context.launcherProfileDir).settings.theme, "海 风");
  QCOMPARE(host.styleSheet(), MainWindow::composedStyle(ThemeFixture::sheet));
  ThemeFixture::select(list, "builtin:zml.native");
  QCOMPARE(host.styleSheet(), MainWindow::composedStyle(ThemeFixture::sheet));
  apply->click();
  QCOMPARE(AppContext(f.context.launcherProfileDir).settings.theme, "builtin:zml.native");
  QVERIFY(host.styleSheet().isEmpty());
  QVERIFY(page->styleSheet().isEmpty());
  QVERIFY(area->widget()->styleSheet().isEmpty());
  ThemeFixture::select(list, "海 风");
  QCOMPARE(area->widget()->styleSheet(), MainWindow::composedStyle(ThemeFixture::sheet));
  QVERIFY(host.styleSheet().isEmpty());
  page->findChild<QPushButton *>("cancelTheme")->click();
  QVERIFY(area->widget()->styleSheet().isEmpty());
}

void GeneralSettingsTest::versionedThemePackage() {
  QTemporaryDir work;
  QVERIFY(work.isValid());
  const QDir profile(work.filePath("profile"));
  const auto source = work.filePath("different-filename.zip");
  auto manifest = ThemeFixture::manifest();
  QVERIFY(ThemeFixture::package(source, ThemeFixture::files(manifest, 256)));
  const auto installed = LauncherTheme::install(profile, source);
  QVERIFY(installed);
  QCOMPARE(*installed, "package:zml.fixture");
  const auto theme = LauncherTheme::load(profile, *installed);
  QVERIFY(theme);
  QCOMPARE(theme->name, "测试主题");
  QCOMPARE(theme->id, "zml.fixture");
  QCOMPARE(theme->version, "1.0.0");
  QCOMPARE(theme->logo.size(), QSize(256, 256));
  QCOMPARE(theme->logo.pixelColor(128, 128), QColor("#126957"));
  QCOMPARE(theme->source, LauncherTheme::Source::Imported);
  const QDir folder(profile.filePath("themes/.packages/zml.fixture"));
  QCOMPARE(folder.entryList(QDir::Files, QDir::Name),
           QStringList({"logo.png", "theme.json", "theme.qss"}));
  QVERIFY(!LauncherTheme::install(profile, source));
#ifdef ZML_TEST_TRANSLATIONS
  {
    LauncherTranslations translations;
    translations.install("en");
    auto english = LauncherTheme::load(profile, *installed);
    QVERIFY(english);
    QCOMPARE(english->name, "Test theme");
    QCOMPARE(english->description, "Sample colors for the local preview.");
  }
#endif
  manifest.remove("author");
  manifest.remove("nameZh");
  manifest.remove("descriptionZh");
  manifest["id"] = "studio.example-1";
  manifest["notes"] = "optional extension";
  auto files = ThemeFixture::files(manifest);
  files["theme.qss"] = "QLabel { image: url('logo.png'); }";
  QVERIFY(ThemeFixture::package(source, files));
  const auto other = LauncherTheme::install(profile, source);
  QVERIFY(other);
  auto localized = LauncherTheme::load(profile, *other);
  QVERIFY(localized);
  QCOMPARE(localized->name, "Test theme");
  QCOMPARE(localized->logo.size(), QSize(128, 128));
  QVERIFY(localized->sheet.contains("themes/.packages/studio.example-1/logo.png"));

  manifest["id"] = "studio.invalid";
  auto rejected = [&](ThemeFixture::Files records) {
    QVERIFY(ThemeFixture::package(source, records));
    QVERIFY(!LauncherTheme::install(profile, source));
    QCOMPARE(LauncherTheme::installed(profile).size(), 2);
  };
  for (const auto *field : {"formatVersion", "id", "name", "description", "version"}) {
    auto incomplete = manifest;
    incomplete.remove(field);
    rejected(ThemeFixture::files(incomplete));
  }
  auto extras = ThemeFixture::files(manifest);
  extras["extra.png"] = ThemeFixture::logo();
  rejected(extras);
  extras.remove("extra.png");
  extras["notes/"] = QByteArray{};
  rejected(extras);
  auto wrong = manifest;
  wrong["formatVersion"] = 2;
  rejected(ThemeFixture::files(wrong));
  wrong = manifest;
  wrong["id"] = "Mixed Case";
  rejected(ThemeFixture::files(wrong));
  rejected(ThemeFixture::files(manifest, 64));
  auto missing = ThemeFixture::files(manifest);
  missing.remove("logo.png");
  rejected(missing);
  auto oversized = ThemeFixture::files(manifest);
  oversized["theme.json"].append(QByteArray(16384, ' '));
  rejected(oversized);
  auto encoding = ThemeFixture::files(manifest);
  encoding["theme.json"] = QByteArray(1, char(0xff));
  rejected(encoding);
  QVERIFY(QFile::remove(folder.filePath("theme.json")));
  QVERIFY(!LauncherTheme::style(profile, *installed));
  QVERIFY(ThemeFixture::package(source, {{"theme.qss", "QLabel { image: url('icons/a.png'); }"},
                                       {"icons/a.png", ThemeFixture::logo()}}));
  const auto old = LauncherTheme::install(profile, source);
  QVERIFY(old);
  QCOMPARE(*old, "different-filename");
  const auto oldSheet = LauncherTheme::style(profile, *old);
  QVERIFY(oldSheet && oldSheet->contains("themes/different-filename/icons/a.png"));
  QCOMPARE(*LauncherTheme::install(profile, source), "different-filename (2)");
}

void GeneralSettingsTest::completeThemeColors() {
  QTemporaryDir work;
  QVERIFY(work.isValid());
  const auto source = work.filePath("complete.zip");
  const QDir profile(work.filePath("profile"));
  auto manifest = ThemeFixture::manifest();
  manifest["formatVersion"] = 2;
  manifest["iconStyle"] = "angular";
  QJsonObject colors{{"version", 1}};
  for (const auto &[name, field] : ThemeColors::fields())
    colors.insert(QLatin1String(name), QStringLiteral("#213948"));
  colors["dangerText"] = "#B21F3A";
  colors["accent"] = "#126957";
  colors["input"] = "#FAFDFB";
  colors["ink"] = "#122321";
  const auto prepare = [&](const QJsonObject &palette, const QByteArray &sheet) {
    manifest["colors"] = palette;
    auto files = ThemeFixture::files(manifest);
    files["theme.qss"] = sheet;
    return ThemeFixture::package(source, files);
  };
  constexpr auto sample = "QLabel { color: theme(dangerText); }";
  for (const auto &[name, field] : ThemeColors::fields()) {
    auto partial = colors;
    partial.remove(QLatin1String(name));
    QVERIFY(prepare(partial, sample));
    const auto result = LauncherTheme::install(profile, source);
    QVERIFY(!result && result.error().contains(QLatin1String(name)));
  }
  auto wrong = colors;
  wrong["version"] = 8;
  QVERIFY(prepare(wrong, sample));
  QVERIFY(!LauncherTheme::install(profile, source));
  wrong = colors;
  wrong["dangerText"] = "red";
  QVERIFY(prepare(wrong, sample));
  QVERIFY(!LauncherTheme::install(profile, source));
  QVERIFY(prepare(colors, "QLabel { color: theme(unknown); }"));
  QVERIFY(!LauncherTheme::install(profile, source));
  QVERIFY(LauncherTheme::installed(profile).isEmpty());
  QVERIFY(prepare(colors, sample));
  const auto key = LauncherTheme::install(profile, source);
  QVERIFY(key);
  const auto theme = LauncherTheme::load(profile, *key);
  QVERIFY(theme && theme->colors);
  QCOMPARE(theme->sheet, "QLabel { color: #b21f3a; }");
  const auto &values = *theme->colors;
  QCOMPARE(values.iconStyle, ThemeColors::IconStyle::Angular);
  for (const auto &[name, field] : ThemeColors::fields())
    QCOMPARE((values.*field).name(), colors.value(QLatin1String(name)).toString().toLower());
  const auto palette = values.palette();
  for (const auto group : {QPalette::Active, QPalette::Inactive, QPalette::Disabled})
    for (int role = 0; role < QPalette::NColorRoles; ++role)
      if (role != QPalette::NoRole)
        QVERIFY(palette.isBrushSet(group, QPalette::ColorRole(role)));
}

void GeneralSettingsTest::themeRecovery() {
  Fixture f;
  QVERIFY(f.context.requireInit);
  const auto source = f.work.filePath("fixture.zip");
  QVERIFY(ThemeFixture::package(source));
  const auto key = LauncherTheme::install(f.context.launcherProfileDir, source);
  QVERIFY(key);
  const auto original = MainWindow::composedStyle();
  const auto createPage = [&](TabManager &tabs) {
    tabs.createTab("首页", new QWidget);
    return new ThemePage(tabs, f.context, {.canSave = [] { return true; }});
  };
  {
    TabManager tabs;
    auto *page = createPage(tabs);
    MainWindow host(tabs);
    page->attach(host);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    page->open();
    QTRY_COMPARE(ThemeFixture::page(), page);
    ThemeFixture::select(page->findChild<QListWidget *>("themeLibrary"), *key);
    page->findChild<QPushButton *>("applyTheme")->click();
    QCOMPARE(f.context.settings.theme, *key);
    QVERIFY(f.context.requireInit && !f.context.settings.initialized);
    QVERIFY(AppContext(f.context.launcherProfileDir).requireInit);
  }
  const auto persisted = readFile(f.context.launcherConfig);
  {
    TabManager tabs;
    auto *page = createPage(tabs);
    MainWindow host(tabs);
    page->attach(host, true);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    QVERIFY(!page->notice().isEmpty());
    QCOMPARE(host.styleSheet(), original);
    QCOMPARE(readFile(f.context.launcherConfig), persisted);
    page->open();
    QTRY_COMPARE(ThemeFixture::page(), page);
    QVERIFY(page->findChild<QPushButton *>("restoreDefaultTheme")->isEnabled());
    ThemeFixture::select(page->findChild<QListWidget *>("themeLibrary"), *key);
    QVERIFY(QFile::remove(f.context.launcherProfileDir.filePath("themes/.packages/zml.fixture/logo.png")));
    page->findChild<QPushButton *>("applyTheme")->click();
    QVERIFY(page->isVisible());
    QCOMPARE(readFile(f.context.launcherConfig), persisted);
    QCOMPARE(host.styleSheet(), original);
    page->findChild<QPushButton *>("cancelTheme")->click();
  }
  TabManager tabs;
  auto *page = createPage(tabs);
  MainWindow host(tabs);
  page->attach(host);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  QVERIFY(!page->notice().isEmpty());
  QCOMPARE(host.styleSheet(), original);
  QCOMPARE(readFile(f.context.launcherConfig), persisted);
  page->open();
  QTRY_COMPARE(ThemeFixture::page(), page);
  page->findChild<QPushButton *>("restoreDefaultTheme")->click();
  QVERIFY(f.context.settings.theme.isEmpty());
  QVERIFY(f.context.requireInit);
  QCOMPARE(host.styleSheet(), original);
}

void GeneralSettingsTest::themePackage() {
  QTemporaryDir work;
  QDir root(work.path());
  auto package = [&](const QByteArray &asset, const QByteArray &sheet) {
    QByteArray buffer(65536, Qt::Uninitialized);
    size_t size = 0;
    auto *zip = archive_write_new();
    QCOMPARE(archive_write_set_format_zip(zip), ARCHIVE_OK);
    QCOMPARE(
        archive_write_open_memory(zip, buffer.data(), buffer.size(), &size),
        ARCHIVE_OK);
    auto add = [&](const QByteArray &name, const QByteArray &data) {
      auto *entry = archive_entry_new();
      archive_entry_set_pathname(entry, name.constData());
      archive_entry_set_filetype(entry, AE_IFREG);
      archive_entry_set_size(entry, data.size());
      QCOMPARE(archive_write_header(zip, entry), ARCHIVE_OK);
      QCOMPARE(archive_write_data(zip, data.data(), data.size()), data.size());
      archive_entry_free(entry);
    };
    add("theme.qss", sheet);
    add(asset, "fixture");
    QCOMPARE(archive_write_close(zip), ARCHIVE_OK);
    archive_write_free(zip);
    QFile file(work.filePath("Mint.zip"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(buffer.constData(), size), qint64(size));
  };
  const auto path = work.filePath("Mint.zip");
  package("icons/a.png", "QLabel { image: url('icons/a.png'); }");
  QVERIFY(LauncherTheme::install(root, path));
  QVERIFY(LauncherTheme::install(root, path));
  auto style = LauncherTheme::style(root, "Mint");
  QVERIFY(style);
  QVERIFY(style->contains(root.filePath("themes/Mint/icons/a.png")));
  QVERIFY(!LauncherTheme::style(root, "../Mint"));
  package("../a.png", "QLabel { color: red; }");
  QVERIFY(!LauncherTheme::install(root, path));
  package("a.png", "QLabel { image: url(../a.png); }");
  QVERIFY(!LauncherTheme::install(root, path));
  package("a.png", "QLabel { image: url('bad(path).png'); }");
  QVERIFY(!LauncherTheme::install(root, path));
  package("a.png", "broken");
  QVERIFY(!LauncherTheme::install(root, path));
  QCOMPARE(LauncherTheme::installed(root).size(), 2);
}

void GeneralSettingsTest::languagePreference() {
  Fixture f;
  QVERIFY(initialize(f));
  QVERIFY(f.open());
  auto *language = f.page.findChild<QComboBox *>("launcherLanguage");
  QVERIFY(language);
  QCOMPARE(language->currentData().toString(), "system");
  language->setCurrentIndex(language->findData("en"));
  QVERIFY(f.section->state().dirty);
  f.button("settingsDiscard")->click();
  QCOMPARE(language->currentData().toString(), "system");
  language->setCurrentIndex(language->findData("en"));
  f.button("settingsApply")->click();
  QCOMPARE(f.context.settings.language, "en");
  AppContext restored(f.context.launcherProfileDir);
  QCOMPARE(restored.settings.language, "en");
  language->setCurrentIndex(language->findData("zh_CN"));
  f.context.settings.language = "system";
  f.section->contextChanged();
  QCOMPARE(f.section->state().error, Error::Validation);
  QVERIFY(!f.button("settingsApply")->isEnabled());
  auto invalid = restored.settings;
  invalid.language = "unknown";
  QVERIFY(!restored.saveLauncherSettings(invalid));
  QCOMPARE(restored.settings.language, "en");
}

#ifdef ZML_TEST_TRANSLATIONS
void GeneralSettingsTest::compiledTranslations() {
  // 直接查 QM，避免应用回退到源文时把品牌名、格式串等同文键误判为命中。
  QTranslator qm;
  QVERIFY(qm.load(":/i18n/zml_en.qm"));
  QFile catalog(QFINDTESTDATA("../../translations/zml_en.ts"));
  QVERIFY(catalog.open(QIODevice::ReadOnly));
  QXmlStreamReader xml(&catalog);
  QByteArray context;
  int checked = 0;
  while (!xml.atEnd()) {
    xml.readNext();
    if (!xml.isStartElement())
      continue;
    if (xml.name() == u"name") {
      context = xml.readElementText().toUtf8();
    } else if (xml.name() == u"message") {
      const bool plural = xml.attributes().value("numerus") == u"yes";
      QByteArray source, comment;
      QStringList forms;
      while (xml.readNextStartElement()) {
        if (xml.name() == u"source")
          source = xml.readElementText().toUtf8();
        else if (xml.name() == u"comment")
          comment = xml.readElementText().toUtf8();
        else if (xml.name() == u"translation") {
          QVERIFY(!xml.attributes().hasAttribute("type"));
          if (plural) {
            while (xml.readNextStartElement())
              forms.append(xml.readElementText());
          } else {
            forms.append(xml.readElementText());
          }
        } else {
          xml.skipCurrentElement();
        }
      }
      QVERIFY(!context.isEmpty() && !source.isEmpty());
      QCOMPARE(forms.size(), plural ? 2 : 1);
      for (int i = 0; i < forms.size(); ++i) {
        const auto value = qm.translate(context.constData(), source.constData(),
                                        comment.isEmpty() ? nullptr : comment.constData(),
                                        plural ? i + 1 : -1);
        QVERIFY2(!value.trimmed().isEmpty(), (context + " / " + source).constData());
        QCOMPARE(value, forms.at(i));
      }
      ++checked;
    }
  }
  QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
  QVERIFY(checked > 0);
}

void GeneralSettingsTest::languageRestart() {
  Fixture profile;
  QVERIFY(initialize(profile));

  // 每次从同一临时目录重新创建上下文、翻译器和页面，保持与 main() 相同的顺序。
  const auto reopen = [&](const char *saved, const char *system, bool english,
                          const char *next = nullptr) {
    LauncherTranslations translations;
    AppContext context(profile.context.launcherProfileDir);
    QCOMPARE(context.settings.language, saved);
    translations.install(context.settings.language, QLocale(system));
    SettingsPage page;
    QVERIFY(page.registerPage(makeGeneralSettingsPage(context, profile.services())));
    page.resize(850, 560);
    page.show();
    auto *language = page.findChild<QComboBox *>("launcherLanguage");
    QVERIFY(language && language->isVisible());
    QCOMPARE(language->currentData().toString(), saved);
    QCOMPARE(language->accessibleName(),
             english ? "Language (restart required)" : "界面语言（重启生效）");
    const auto home = QObject::tr("首页");
    QCOMPARE(home, english ? "Home" : "首页");
    if (!next)
      return;

    language->setCurrentIndex(language->findData(next));
    auto *apply = page.findChild<QPushButton *>("settingsApply");
    QVERIFY(apply && apply->isEnabled());
    QTest::mouseClick(apply, Qt::LeftButton);
    QCOMPARE(context.settings.language, next);
    QCOMPARE(QObject::tr("首页"), home);
  };

  reopen("system", "zh_CN", false, "en");
  reopen("en", "zh_CN", true, "zh_CN");
  reopen("zh_CN", "en_US", false, "system");
  reopen("system", "en_GB", true);
  reopen("system", "zh_CN", false);
}

void GeneralSettingsTest::translatedFileDialog() {
  QTranslator base;
  if (!base.load("qtbase_zh_CN", QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
    QSKIP("The optional Qt Base Chinese translation is not installed.");

  for (const auto *language : {"zh_CN", "en"}) {
    LauncherTranslations translations;
    translations.install(language);
    QFileDialog picker(nullptr, {}, QDir::homePath());
    picker.setOption(QFileDialog::DontUseNativeDialog);
    const auto check = [&](QFileDialog::DialogLabel role, const char *source,
                           const char *legacy, const char *mnemonic) {
      const auto label = picker.labelText(role);
      if (qstrcmp(language, "en") == 0) {
        QCOMPARE(QString(label).remove(u'&'), QString::fromLatin1(legacy));
        return;
      }
      const auto current = QCoreApplication::translate("QFileDialog", source);
      const auto direct = base.translate("QFileDialog", source);
      const auto old = base.translate("QFileDialog", legacy);
      if (!direct.isEmpty()) {
        QCOMPARE(current, direct);
      } else {
        QVERIFY(!old.isEmpty());
        if (old.contains(u'&')) {
          QCOMPARE(current, old);
        } else {
          QVERIFY(current.contains(QLatin1StringView(mnemonic)));
          QCOMPARE(QString(current).remove(QLatin1StringView(mnemonic)), old);
        }
      }
      // 旧版控件自身也可能仍请求不带助记键的文本。
      QVERIFY(!label.isEmpty() && (label == current || label == old));
    };
    check(QFileDialog::LookIn, "&Look in:", "Look in:", "(&L)");
    check(QFileDialog::FileType, "Files of &type:", "Files of type:", "(&T)");
  }
}

void GeneralSettingsTest::translatedWidgets() {
  for (const auto &language : {"system", "zh_CN", "en"}) {
    const bool english = QString(language) != "zh_CN";
    LauncherTranslations translations;
    translations.install(language, QLocale(QString(language) == "en" ? "zh_CN" : "en_GB"));
    Fixture f;
    QVERIFY(f.open());
    QCOMPARE(makeGeneralSettingsPage(f.context, {}).title, english ? "General" : "常规");
    QCOMPARE(f.button("saveLauncherSettings")->text(), english ? "Complete setup" : "完成设置");
    QCOMPARE(f.mode()->itemText(0), english ? "Standard" : "标准启动");
    auto *modeHint = f.page.findChild<QLabel *>("defaultLaunchModeHint");
    QVERIFY(modeHint && !modeHint->isHidden() && modeHint->text().contains("CPU"));
    f.mode()->setCurrentIndex(f.mode()->findData("jni"));
    QVERIFY(modeHint->text().contains(english ? "Java heap" : "Java 堆内存"));
    QVERIFY(modeHint->text().contains("GraalVM"));
    QCOMPARE(f.mode()->accessibleDescription(), modeHint->text());
    f.button("deferLauncherSettings")->click();
    QVERIFY(modeHint->text().contains("CPU"));
    QCOMPARE(QObject::tr("首页"), english ? "Home" : "首页");
    QCOMPARE(TopBar::tr("关闭"), english ? "Close" : "关闭");
    QVERIFY(MainWindow::tr("ZML Launcher  ·  非官方 Minecraft 启动器，未经 "
                           "Mojang 或 Microsoft 批准，与两家公司无关联。")
                .contains("非官方") == !english);
  }
  QCOMPARE(QObject::tr("首页"), "首页");
}
#endif

void GeneralSettingsTest::lazyFactoryAndDiscard() {
  Fixture f;
  auto factory = makeGeneralSettingsPage(f.context, f.services());
  QCOMPARE(factory.key, "general");
  QCOMPARE(factory.order, 10);
  QCOMPARE(factory.title, "常规");
  QVERIFY(!factory.icon.isNull());
  QVERIFY(f.page.registerPage({"other", "其他", {}, 20, [](QWidget *parent) {
                                 return new SettingsSection(Mode::Immediate,
                                                            parent);
                               }}));
  QVERIFY(f.page.registerPage(std::move(factory)));
  QCOMPARE(f.page.pageKeys(), QStringList({"general", "other"}));
  QCOMPARE(f.bound, 0);
  // 模式和表单均以真正激活时的上下文为准。
  QVERIFY(initialize(f));
  QVERIFY(f.page.selectPage("other"));
  f.page.show();
  QVERIFY(!f.section);
  QVERIFY(f.page.selectPage("general"));
  QVERIFY(f.section && f.section->canWrite());
  QCOMPARE(f.section->saveMode(), Mode::Explicit);
  QVERIFY(f.section->findChildren<QDialog *>().isEmpty());
  QVERIFY(f.section->findChildren<QTabWidget *>().isEmpty());
  QVERIFY(f.section->findChildren<QScrollArea *>().isEmpty());
  auto *apply = f.button("settingsApply");
  auto *cancel = f.button("settingsDiscard");
  QVERIFY(apply->isVisible() && cancel->isVisible() && !apply->isEnabled());
  QVERIFY(f.button("saveLauncherSettings")->isHidden());
  const auto initial = f.context.settings.defaultDirectory;
  const auto original = readFile(f.context.launcherConfig);
  const auto draft = f.work.filePath("unsaved");
  f.directory()->setEditText(draft);
  QVERIFY(apply->isEnabled());
  QCOMPARE(f.page.pendingPageKeys(), QStringList({"general"}));
  QVERIFY(f.page.selectPage("other"));
  QVERIFY(!f.page.close());
  QCOMPARE(f.page.currentPageKey(), "general");
  f.page.refreshCurrentPage();
  QCOMPARE(entered(f), draft);
  QCOMPARE(f.bound, 1);
  f.allowed = false;
  f.permission.setEnabled(false);
  QVERIFY(!apply->isEnabled() && cancel->isEnabled());
  QSignalSpy changed(f.directory(), &QComboBox::currentTextChanged);
  cancel->click();
  QCOMPARE(changed.size(), 0);
  QCOMPARE(entered(f), initial);
  QCOMPARE(f.saved, 0);
  QVERIFY(f.page.pendingPageKeys().isEmpty());
  QVERIFY(!QFileInfo::exists(draft));
  QCOMPARE(readFile(f.context.launcherConfig), original);
  QVERIFY(f.page.close());
}

void GeneralSettingsTest::firstUse() {
  Fixture f;
  const auto initial = f.context.initialGameDirectory();
  QCOMPARE(initial, QDir(qEnvironmentVariable("HOME")).filePath(".minecraft"));
  QVERIFY(!QFileInfo::exists(initial));
  QVERIFY(f.open());
  QCOMPARE(f.section->saveMode(), Mode::Managed);
  QVERIFY(f.button("settingsApply")->isHidden());
  QVERIFY(f.button("settingsDiscard")->isHidden());
  auto *finish = f.button("saveLauncherSettings");
  auto *later = f.button("deferLauncherSettings");
  auto *options = f.page.findChild<QToolButton *>("setupOptions");
  QVERIFY(options && options->isVisible() && !f.mode()->isVisible());
  options->click();
  QVERIFY(f.mode()->isVisible() && !f.section->state().dirty);
  QCOMPARE(finish->text(), "完成设置");
  QCOMPARE(later->text(), "稍后设置");
  QVERIFY(finish->isEnabled() && later->isEnabled());
  QVERIFY(f.page.pendingPageKeys().isEmpty());
  const auto draft = f.work.filePath("later");
  f.directory()->setEditText(draft);
  f.mode()->setCurrentIndex(f.mode()->findData("jni"));
  options->click();
  QVERIFY(!f.mode()->isVisible());
  QCOMPARE(f.mode()->currentData().toString(), "jni");
  emit f.section->applyRequested();
  QVERIFY(!QFileInfo::exists(draft));
  QVERIFY(!f.page.close());
  later->click();
  QCOMPARE(f.deferred, 1);
  QCOMPARE(f.completed, 0);
  QCOMPARE(f.saved, 0);
  QCOMPARE(entered(f), initial);
  QCOMPARE(f.mode()->currentData().toString(), "process");
  QVERIFY(!f.section->state().dirty);
  QVERIFY(f.context.requireInit && !f.context.settings.initialized);
  QVERIFY(!QFileInfo::exists(f.context.launcherConfig));
  QVERIFY(!QFileInfo::exists(initial));
  QVERIFY(!QFileInfo::exists(draft));
  // 其他入口的独立偏好写入不能代替首次完成。
  QVERIFY(f.context.saveCheckLauncherUpdates(false, true));
  QVERIFY(f.context.requireInit);
  f.context.jvmList.append({QDir(f.work.filePath("java")), "21", "fixture"});
  finish->click();
  QCOMPARE(f.saved, 1);
  QCOMPARE(f.completed, 1);
  QVERIFY(!f.context.requireInit && f.context.settings.initialized);
  QVERIFY(f.context.settings.checkLauncherUpdates);
  QVERIFY(f.page.pendingPageKeys().isEmpty());
  for (const auto *name : {"zml", "instances", "versions"})
    QVERIFY(QDir(initial).exists(name));
  AppContext restored(f.context.launcherProfileDir);
  QCOMPARE(restored.initialGameDirectory(), initial);
  QVERIFY(!restored.requireInit && restored.settings.checkLauncherUpdates);
  QCOMPARE(restored.jvmList.size(), 1);
  QCOMPARE(restored.jvmList.front().name, "fixture");
  // 首次结束后仍使用同一缓存页，不能再次触发“稍后设置”。
  QCOMPARE(finish->text(), "应用");
  QCOMPARE(later->text(), "取消更改");
  QVERIFY(!options->isVisible() && f.mode()->isVisible());
  QVERIFY(!finish->isEnabled() && !later->isEnabled());
  f.mode()->setCurrentIndex(f.mode()->findData("jni"));
  later->click();
  QCOMPARE(f.deferred, 1);
  QCOMPARE(f.mode()->currentData().toString(), "process");
  f.mode()->setCurrentIndex(f.mode()->findData("jni"));
  finish->click();
  QCOMPARE(f.saved, 2);
  QCOMPARE(f.completed, 1);
  QCOMPARE(f.context.settings.defaultLaunchMode, "jni");
  QCOMPARE(f.context.minecraftDirs.front().launchMode, "process");
  QVERIFY(!f.context.requireInit);
}

void GeneralSettingsTest::firstUseRetry() {
  Fixture f;
  const auto path = f.work.filePath("existing setup");
  auto known = DotMinecraft::create(QDir(path), f.context);
  known.launchMode = "jni";
  QVERIFY(f.context.rememberGameDirectory(known));
  const auto original = readFile(f.context.dotMinecraftConfig);
  QVERIFY(f.open());
  QCOMPARE(entered(f), path);
  QVERIFY(!f.section->state().dirty);
  QVERIFY(QDir().mkpath(f.context.javaConfig));
  auto *finish = f.button("saveLauncherSettings");
  finish->click();
  QVERIFY(f.context.requireInit && !f.context.settings.initialized);
  QVERIFY(f.section->state().dirty && !f.section->state().busy);
  QCOMPARE(f.section->state().error, Error::Save);
  QCOMPARE(readFile(f.context.dotMinecraftConfig), original);
  QCOMPARE(f.saved, 0);
  QCOMPARE(f.completed, 0);
  QVERIFY(!f.page.close());
  QVERIFY(QDir().rmdir(f.context.javaConfig));
  finish->click();
  QCOMPARE(f.saved, 1);
  QCOMPARE(f.completed, 1);
  QVERIFY(!f.context.requireInit);
  QCOMPARE(f.context.settings.defaultDirectory, path);
  QCOMPARE(f.context.minecraftDirs.front().launchMode, "jni");
  QCOMPARE(f.context.settings.defaultLaunchMode, "process");
}

void GeneralSettingsTest::readOnlyAndRetry() {
  Fixture f;
  f.allowed = false;
  QVERIFY(f.open());
  QVERIFY(!f.section->canWrite() && !f.directory()->isEnabled());
  QVERIFY(!f.mode()->isEnabled() && !f.button("addGameDirectory")->isEnabled());
  QVERIFY(!f.button("createGameDirectory")->isEnabled());
  QVERIFY(!f.button("saveLauncherSettings")->isEnabled());
  auto *later = f.button("deferLauncherSettings");
  QVERIFY(later->isEnabled());
  later->click();
  QCOMPARE(f.deferred, 1);
  QVERIFY(f.context.requireInit);
  f.allowed = true;
  f.button("recheckGeneralSettings")->click();
  QVERIFY(f.section->canWrite() && f.directory()->isEnabled());
  f.context.settings.initialized = true;
  f.section->contextChanged();
  QCOMPARE(f.section->state().error, Error::Load);
  QVERIFY(!f.section->canWrite());
  f.context.settings.initialized = false;
  f.button("recheckGeneralSettings")->click();
  QVERIFY(f.section->canWrite());
  for (int i = 0; i < 2; ++i) {
    SettingsPage page;
    auto dependencies = f.services();
    if (i == 0)
      dependencies.canSave = {};
    else
      dependencies.refreshHome = {};
    QVERIFY(page.registerPage(
        makeGeneralSettingsPage(f.context, std::move(dependencies))));
    page.show();
    auto *section = page.findChild<GeneralSettingsSection *>();
    QVERIFY(section && !section->canWrite());
    auto *status = page.findChild<QLabel *>("generalSettingsStatus");
    QVERIFY(status->isVisible() && status->text().contains("常规设置暂时只读"));
    QCOMPARE(status->textFormat(), Qt::PlainText);
    QVERIFY(
        !page.findChild<QPushButton *>("saveLauncherSettings")->isEnabled());
  }
  QVERIFY(!QFileInfo::exists(f.context.launcherConfig));
}

void GeneralSettingsTest::permissionsDuringSave() {
  Fixture f;
  QVERIFY(initialize(f));
  QVERIFY(f.open());
  const auto draft = f.work.filePath("blocked");
  f.directory()->setEditText(draft);
  auto *apply = f.button("settingsApply");
  f.allowed = false; // 未收到通知也必须在提交时复核。
  apply->click();
  QVERIFY(!f.section->canWrite());
  QVERIFY(f.section->state().dirty && !f.section->state().busy);
  QVERIFY(!QFileInfo::exists(draft));
  f.allowed = true;
  f.button("recheckGeneralSettings")->click();
  QVERIFY(apply->isEnabled());
  bool busySeen = false;
  auto gate = connect(f.section, &SettingsSection::stateChanged, this, [&] {
    if (!f.section->state().busy)
      return;
    busySeen = true;
    QVERIFY(f.section->state().dirty && !f.section->canWrite());
    QVERIFY(!f.directory()->isEnabled() && !apply->isEnabled());
    QVERIFY(!f.page.close());
    f.allowed = false;
    f.section->contextChanged();
    emit f.section->discardRequested();
    emit f.section->applyRequested();
  });
  apply->click();
  QVERIFY(busySeen);
  disconnect(gate);
  QVERIFY(!f.section->canWrite());
  QVERIFY(!f.section->state().busy && f.section->state().dirty);
  QCOMPARE(entered(f), draft);
  QVERIFY(!QFileInfo::exists(draft));
  QCOMPARE(f.saved, 0);
  f.allowed = true;
  f.section->contextChanged();
  apply->click();
  QCOMPARE(f.saved, 1);
  QCOMPARE(f.context.settings.defaultDirectory, draft);
}

void GeneralSettingsTest::mergeLatest() {
  Fixture f;
  QVERIFY(initialize(f));
  const auto first = f.context.settings.defaultDirectory;
  const auto second = f.work.filePath("already known");
  auto known = DotMinecraft::create(QDir(second), f.context);
  known.launchMode = "jni";
  QVERIFY(f.context.rememberGameDirectory(known));
  QVERIFY(f.open());
  QCOMPARE(f.directory()->count(), 2);
  f.directory()->setCurrentIndex(f.directory()->findData(second));
  QVERIFY(f.section->state().dirty);
  const auto third = f.work.filePath("from management");
  auto added = DotMinecraft::create(QDir(third), f.context);
  QVERIFY(f.context.rememberGameDirectory(added));
  auto shared = f.context.settings;
  shared.defaultAccount = QUuid::createUuid().toString(QUuid::Id128);
  shared.preferredJava = f.work.filePath("jdk");
  shared.autoInstallJava = true;
  shared.autoUpdateJava = true;
  shared.scanJavaOnStartup = false;
  shared.checkLauncherUpdates = true;
  QVERIFY(f.context.saveLauncherSettings(shared));
  f.context.jvmList = {{QDir(shared.preferredJava), "21", "new java"}};
  auto *editor = f.directory()->lineEdit();
  editor->setSelection(2, 5);
  const auto selected = editor->selectedText();
  QSignalSpy textChanges(editor, &QLineEdit::textChanged);
  f.section->contextChanged();
  QCOMPARE(textChanges.size(), 0);
  QCOMPARE(editor->selectedText(), selected);
  QCOMPARE(f.directory()->count(), 3);
  QCOMPARE(entered(f), second);
  QCOMPARE(f.section->state().error, Error::None);
  QVERIFY(
      f.page.findChild<QLabel *>("gameDirectoryInfo")->text().contains("ZML Host"));
  f.button("settingsApply")->click();
  QCOMPARE(f.saved, 1);
  QVERIFY(!f.section->state().dirty && !f.section->state().busy);
  AppContext restored(f.context.launcherProfileDir);
  QCOMPARE(restored.settings.defaultDirectory, second);
  QCOMPARE(restored.settings.defaultLaunchMode, "process");
  QCOMPARE(restored.minecraftDirs.size(), 3);
  QCOMPARE(restored.minecraftDirs.front().launchMode, "jni");
  QCOMPARE(restored.minecraftDirs.front().dotMinecraftDirectory.absolutePath(),
           second);
  QCOMPARE(restored.settings.preferredJava, shared.preferredJava);
  QCOMPARE(restored.settings.defaultAccount, shared.defaultAccount);
  QVERIFY(restored.settings.autoInstallJava &&
          restored.settings.autoUpdateJava);
  QVERIFY(restored.settings.checkLauncherUpdates &&
          !restored.settings.scanJavaOnStartup);
  QVERIFY(restored.settings.initialized);
  QCOMPARE(restored.jvmList.size(), 1);
  QCOMPARE(restored.jvmList.front().path.absolutePath(), shared.preferredJava);
  QVERIFY(!QFileInfo::exists(
      f.context.launcherProfileDir.filePath("onlineProfiles.json")));
  QVERIFY(!QFileInfo::exists(
      f.context.launcherProfileDir.filePath("offlineProfiles.json")));

  // 目标在编辑后由别处登记，采用它自己的运行方式，不能重复登记。
  const auto fourth = f.work.filePath("now registered");
  f.directory()->setEditText(fourth);
  f.mode()->setCurrentIndex(f.mode()->findData("jni"));
  auto other = DotMinecraft::create(QDir(fourth), f.context);
  other.launchMode = "process";
  QVERIFY(f.context.rememberGameDirectory(other));
  f.button("settingsApply")->click();
  QCOMPARE(f.saved, 2);
  QCOMPARE(f.context.minecraftDirs.size(), 4);
  QCOMPARE(f.context.minecraftDirs.front().launchMode, "process");
  QCOMPARE(f.context.settings.defaultLaunchMode, "jni");
  QVERIFY(f.directory()->findData(first) >= 0);
  const auto fresh = f.work.filePath("new game 中文");
  f.directory()->setEditText("  " + fresh + "/.  ");
  f.button("settingsApply")->click();
  QCOMPARE(f.saved, 3);
  QCOMPARE(f.context.settings.defaultDirectory, fresh);
  QCOMPARE(f.context.minecraftDirs.front().launchMode, "jni");
  QCOMPARE(f.context.minecraftDirs.size(), 5);
  QVERIFY(QDir(fresh).exists("versions"));
}

void GeneralSettingsTest::conflictsAndRefresh() {
  Fixture f;
  QVERIFY(initialize(f));
  QVERIFY(f.open());
  const auto root = f.work.filePath("external");
  QSignalSpy pathChanges(f.directory(), &QComboBox::currentTextChanged);
  QSignalSpy modeChanges(f.mode(), &QComboBox::currentIndexChanged);
  auto external = f.context.settings;
  external.defaultDirectory = root;
  external.defaultLaunchMode = "jni";
  QVERIFY(f.context.saveLauncherSetup(
      external, {}, DotMinecraft::create(QDir(root), f.context)));
  f.page.refreshCurrentPage();
  QCOMPARE(pathChanges.size(), 0);
  QCOMPARE(modeChanges.size(), 0);
  QCOMPARE(entered(f), root);
  QCOMPARE(f.mode()->currentData().toString(), "jni");
  QCOMPARE(f.saved, 0);
  const auto draft = f.work.filePath("draft");
  f.directory()->setEditText(draft);
  external.defaultLaunchMode = "process";
  QVERIFY(f.context.saveLauncherSettings(external));
  // 未通知的外部更改在点击应用时发现。
  f.button("settingsApply")->click();
  QCOMPARE(f.section->state().error, Error::Validation);
  QVERIFY(f.section->state().dirty && f.message()->text().contains("其他位置"));
  QVERIFY(!QFileInfo::exists(draft));
  QCOMPARE(entered(f), draft);
  f.page.refreshCurrentPage();
  f.button("recheckGeneralSettings")->click();
  QCOMPARE(entered(f), draft);
  QVERIFY(!f.button("settingsApply")->isEnabled());
  f.button("settingsDiscard")->click();
  QCOMPARE(entered(f), root);
  QCOMPARE(f.mode()->currentData().toString(), "process");
  QCOMPARE(f.section->state().error, Error::None);
  QVERIFY(!f.section->state().dirty);

  f.directory()->setEditText(draft);
  auto duringSave =
      connect(f.section, &SettingsSection::stateChanged, this, [&] {
        if (!f.section->state().busy)
          return;
        external.defaultLaunchMode = "jni";
        QVERIFY(f.context.saveLauncherSettings(external));
      });
  f.button("settingsApply")->click();
  disconnect(duringSave);
  QCOMPARE(f.section->state().error, Error::Validation);
  QVERIFY(!f.section->state().busy && f.section->state().dirty);
  QVERIFY(!QFileInfo::exists(draft));
  f.button("settingsDiscard")->click();
  QCOMPARE(f.mode()->currentData().toString(), "jni");

  f.directory()->setEditText(draft);
  f.page.hide();
  external.defaultDirectory = f.work.filePath("first");
  QVERIFY(f.context.saveLauncherSettings(external));
  f.page.show();
  QCOMPARE(f.section->state().error, Error::Validation);
  QCOMPARE(entered(f), draft);
  f.button("settingsDiscard")->click();
  QCOMPARE(entered(f), external.defaultDirectory);
  QCOMPARE(f.saved, 0);
  QVERIFY(!QFileInfo::exists(draft));
}

void GeneralSettingsTest::changedTargets() {
  Fixture f;
  QVERIFY(initialize(f));
  const auto target = f.work.filePath("appended");
  auto known = DotMinecraft::create(QDir(target), f.context);
  known.launchMode = "jni";
  QVERIFY(f.context.rememberGameDirectory(known));
  QVERIFY(f.open());
  f.directory()->setCurrentIndex(f.directory()->findData(target));
  const auto moved = f.work.filePath("moved");
  QVERIFY(QDir().rename(target, moved));
  f.button("settingsApply")->click();
  QCOMPARE(f.section->state().error, Error::Validation);
  QVERIFY(!QDir(target).exists());
  QCOMPARE(f.saved, 0);
  QVERIFY(QDir().rename(moved, target));
  f.section->contextChanged();
  QVERIFY(f.button("settingsApply")->isEnabled());
  f.context.minecraftDirs.removeFirst();
  QVERIFY(f.context.saveGameDirectories());
  f.section->contextChanged();
  QCOMPARE(entered(f), target);
  QCOMPARE(f.section->state().error, Error::Validation);
  QVERIFY(f.section->state().dirty);
  QCOMPARE(f.directory()->count(), 1);
  f.button("settingsDiscard")->click();
  QVERIFY(!f.section->state().dirty);
  QVERIFY(QDir(target).exists());
#ifdef Q_OS_UNIX
  QVERIFY(f.context.rememberGameDirectory(known));
  const auto alias = f.work.filePath("alias");
  QVERIFY(QFile::link(target, alias));
  f.directory()->setEditText(QDir(alias).filePath("new/game"));
  QVERIFY(QFile::remove(alias));
  QVERIFY(QFile::link(f.context.settings.defaultDirectory, alias));
  f.button("settingsApply")->click();
  QCOMPARE(f.section->state().error, Error::Validation);
  QVERIFY(!QDir(target).exists("new"));
  QVERIFY(!QDir(f.context.settings.defaultDirectory).exists("new"));
  QCOMPARE(f.saved, 0);
  f.button("settingsDiscard")->click();
  QVERIFY(QFile::remove(alias));
  QVERIFY(QFile::link(target, alias));
  f.directory()->setEditText(alias);
  QVERIFY(QFile::remove(alias));
  QVERIFY(QFile::link(f.context.settings.defaultDirectory, alias));
  f.button("settingsApply")->click();
  QCOMPARE(f.section->state().error, Error::Validation);
  QCOMPARE(f.saved, 0);
  f.button("settingsDiscard")->click();
  QVERIFY(QFile::remove(alias));
  QVERIFY(QFile::link(target, alias));
  f.directory()->setEditText(alias);
  f.button("settingsApply")->click();
  QCOMPARE(f.saved, 1);
  QCOMPARE(f.context.minecraftDirs.size(), 2);
  QCOMPARE(f.context.minecraftDirs.front().launchMode, "jni");
  QCOMPARE(f.context.settings.defaultDirectory, alias);
#endif
}

void GeneralSettingsTest::validation() {
  Fixture f;
  QVERIFY(initialize(f));
  QVERIFY(f.open());
  const auto file = f.work.filePath("not a directory");
  QVERIFY(makeFile(file));
  QString withNull = f.work.filePath("invalid");
  withNull += QChar::Null;
  withNull += "x";
  auto *apply = f.button("settingsApply");
  for (const auto &invalid : QStringList{"", "   ", "some/relative/path",
                                         ":/example", file, withNull}) {
    f.directory()->setEditText(invalid);
    QVERIFY(f.section->state().dirty);
    QCOMPARE(f.section->state().error, Error::Validation);
    QVERIFY(!apply->isEnabled() && f.message()->isVisible());
    emit f.section->applyRequested();
    QCOMPARE(f.saved, 0);
  }
  f.directory()->setEditText(f.work.filePath("valid"));
  f.mode()->setCurrentIndex(-1);
  QVERIFY(!apply->isEnabled());
  QCOMPARE(f.section->state().error, Error::Validation);
  f.mode()->setCurrentIndex(0);
  QVERIFY(apply->isEnabled());
  f.directory()->setEditText(file + "/child");
  apply->click();
  QVERIFY(f.section->state().dirty && !f.section->state().busy);
  QCOMPARE(f.section->state().error, Error::Save);
  QCOMPARE(readFile(file), "fixture");
  QCOMPARE(f.saved, 0);
  f.button("settingsDiscard")->click();
  QVERIFY(!f.section->state().dirty);
}

void GeneralSettingsTest::saveFailure_data() {
  QTest::addColumn<QString>("target");
  QTest::newRow("launcher") << QString("launcher.json");
  QTest::newRow("java") << QString("java.json");
  QTest::newRow("directories") << QString("dotMinecraft.json");
}

void GeneralSettingsTest::saveFailure() {
  QFETCH(QString, target);
  Fixture f;
  QVERIFY(f.open());
  auto *finish = f.button("saveLauncherSettings");
  const auto draft = f.work.filePath("new");
  const auto blocked = f.context.launcherProfileDir.filePath(target);
  QVERIFY(QDir().mkpath(blocked));
  f.directory()->setEditText(draft);
  f.mode()->setCurrentIndex(f.mode()->findData("jni"));
  finish->click();
  QCOMPARE(f.saved, 0);
  QCOMPARE(f.section->state().error, Error::Save);
  QCOMPARE(entered(f), draft);
  QVERIFY(f.section->state().dirty && !f.section->state().busy &&
          finish->isEnabled());
  QVERIFY(f.context.requireInit && !f.context.settings.initialized);
  QCOMPARE(f.context.settings.defaultLaunchMode, "process");
  QVERIFY(f.context.minecraftDirs.isEmpty());
  QVERIFY(QDir(draft).exists("instances"));
  QVERIFY(f.message()->isVisible());
  QVERIFY(f.message()->text().contains("保存失败"));
  QVERIFY(!f.message()->text().contains(f.work.path()));
  QVERIFY(QDir().rmdir(blocked));
  for (const auto &path : {f.context.launcherConfig, f.context.javaConfig,
                           f.context.dotMinecraftConfig})
    QVERIFY(!QFileInfo::exists(path));
  // 重试时再次取得 Java 列表。
  f.context.jvmList.append({QDir(f.work.filePath("jdk")), "17", "test"});
  finish->click();
  QCOMPARE(f.saved, 1);
  QVERIFY(!f.context.requireInit && !f.section->state().dirty);
  QCOMPARE(f.section->state().error, Error::None);
  AppContext restored(f.context.launcherProfileDir);
  QCOMPARE(restored.initialGameDirectory(), draft);
  QCOMPARE(restored.minecraftDirs.front().launchMode, "jni");
  QCOMPARE(restored.jvmList.size(), 1);
}

void GeneralSettingsTest::registerSamePath() {
  Fixture f;
  const auto path = f.work.filePath("existing");
  QVERIFY(QDir().mkpath(path));
  auto preferences = f.context.settings;
  preferences.defaultDirectory = path;
  QVERIFY(f.context.saveLauncherSettings(preferences));
  QVERIFY(f.context.minecraftDirs.isEmpty());
  QVERIFY(f.open());
  QCOMPARE(entered(f), path);
  QVERIFY(!f.section->state().dirty);
  f.button("addGameDirectory")->click();
  auto *picker = f.section->findChild<QFileDialog *>();
  QVERIFY(picker);
  picker->setDirectory(path);
  QVERIFY(QMetaObject::invokeMethod(picker, "accept"));
  QTRY_VERIFY(f.section->state().dirty);
  QCOMPARE(entered(f), path);
  QVERIFY(!QDir(path).exists("versions"));
  f.button("settingsApply")->click();
  QCOMPARE(f.saved, 1);
  QVERIFY(!f.section->state().dirty);
  QCOMPARE(f.directory()->count(), 1);
  QCOMPARE(f.context.minecraftDirs.front().dotMinecraftDirectory.absolutePath(),
           path);
  QVERIFY(QDir(path).exists("versions"));
}

void GeneralSettingsTest::directoryPickers() {
  Fixture f;
  QVERIFY(initialize(f));
  QVERIFY(f.open());
  auto choose = [&](const char *button, const QString &folder, bool accept) {
    f.button(button)->click();
    auto *picker = f.section->findChild<QFileDialog *>();
    QVERIFY(picker);
    QTRY_VERIFY(picker->isVisible());
    QPointer<QFileDialog> guard = picker;
    picker->setDirectory(folder);
    if (accept)
      QVERIFY(QMetaObject::invokeMethod(picker, "accept"));
    else
      picker->reject();
    QTRY_VERIFY(!guard);
  };
  const auto existing = f.work.filePath("external");
  QVERIFY(QDir().mkpath(existing));
  choose("addGameDirectory", existing, false);
  QVERIFY(!f.section->state().dirty);
  QCOMPARE(entered(f), f.context.settings.defaultDirectory);
  choose("addGameDirectory", existing, true);
  QCOMPARE(entered(f), existing);
  QVERIFY(f.section->state().dirty);
  QVERIFY(!QDir(existing).exists("versions"));
  f.button("settingsApply")->click();
  QCOMPARE(f.context.settings.defaultDirectory, existing);
  QCOMPARE(f.directory()->count(), 2);
  QVERIFY(QDir(existing).exists("versions"));
  choose("createGameDirectory", f.work.path(), true);
  const auto suggestion = f.work.filePath(".minecraft");
  QCOMPARE(entered(f), suggestion);
  QVERIFY(!QFileInfo::exists(suggestion));
  f.button("settingsDiscard")->click();
  QCOMPARE(entered(f), existing);
  QVERIFY(!QFileInfo::exists(suggestion));
  // 系统选目录期间权限被撤回，回传值不能写入表单。
  f.button("addGameDirectory")->click();
  auto *picker = f.section->findChild<QFileDialog *>();
  QVERIFY(picker);
  f.allowed = false;
  picker->setDirectory(f.work.path());
  QVERIFY(QMetaObject::invokeMethod(picker, "accept"));
  QTRY_VERIFY(!f.section->canWrite());
  QCOMPARE(entered(f), existing);
  QVERIFY(!f.section->state().dirty);
  QCOMPARE(f.saved, 1);
}

void GeneralSettingsTest::hostLayoutAndClose_data() {
  QTest::addColumn<bool>("firstUse");
  QTest::addColumn<bool>("english");
  QTest::newRow("daily") << false << false;
  QTest::newRow("setup") << true << false;
#ifdef ZML_TEST_TRANSLATIONS
  QTest::newRow("english-setup") << true << true;
#endif
}

void GeneralSettingsTest::hostLayoutAndClose() {
  QFETCH(bool, firstUse);
  QFETCH(bool, english);
  LauncherTranslations translations;
  if (english)
    translations.install("en");
  Fixture f;
  if (!firstUse)
    QVERIFY(initialize(f));
  TabManager tabs;
  auto *home = new QWidget;
  auto *settings = new SettingsPage;
  tabs.createTab(QObject::tr("首页"), home);
  tabs.createTab(QObject::tr("设置"), settings);
  QVERIFY(
      settings->registerPage(makeGeneralSettingsPage(f.context, f.services())));
  connect(settings, &SettingsPage::closeBlocked, settings,
          [&] { tabs.selectTab(settings); });
  MainWindow host(tabs);
  host.resize(1200, 800);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  QVERIFY(!f.section);
  QTest::keyClick(&host, Qt::Key_2, Qt::ControlModifier);
  QTRY_VERIFY(f.section && f.section->isVisible());
  auto *directory = f.section->findChild<QComboBox *>("defaultGameDirectory");
  QVERIFY(directory);
  const auto draft = f.work.filePath(
      firstUse ? QString("游戏/我的存档/.minecraft") : QString(220, 'x'));
  directory->setEditText(draft);
  auto *stack = settings->findChild<QStackedWidget *>("settingsContent");
  auto *area = qobject_cast<QScrollArea *>(stack->currentWidget());
  QVERIFY(area);
  auto *outer = host.findChild<QScrollArea *>("workspace");
  QVERIFY(outer);
  const auto checkLayout = [&] {
    QTRY_COMPARE(outer->horizontalScrollBar()->maximum(), 0);
    QTRY_COMPARE(outer->verticalScrollBar()->maximum(), 0);
    QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
    QVERIFY(f.section->rect().contains(directory->geometry()));
    QCOMPARE(directory->currentText(), draft);
  };
  auto preview = [&](const QString &name) {
    QCoreApplication::processEvents();
    if (qEnvironmentVariableIsSet("ZML_SETTINGS_PREVIEW"))
      QVERIFY(host.grab().save(name + (english ? "-en.png" : firstUse ? "-setup.png" : ".png")));
  };
  checkLayout();
  preview("general-wide");
  host.resize(720, 480);
  checkLayout();
  preview("general-narrow");
  // The top category bar leaves less height. Only the section should scroll.
  const auto reveal = [area](QWidget *field) {
    QVERIFY(field);
    area->ensureWidgetVisible(field, 0, 4);
    QTRY_VERIFY(area->viewport()->rect().contains(
        QRect(field->mapTo(area->viewport(), QPoint{}), field->size())));
  };
  reveal(directory);
  directory->setEditText("relative");
  QTRY_COMPARE(f.section->state().error, Error::Validation);
  QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
  reveal(f.section->findChild<QLabel *>("generalSettingsStatus"));
  preview("general-error");
  QVERIFY(!f.section->findChild<QLabel *>("gameDirectoryInfo")->isVisible());
  QVERIFY(f.section->findChild<QLabel *>("generalSettingsStatus")->isVisible());
  directory->setEditText(draft);
  const auto initial = QApplication::palette();
  const auto restore = qScopeGuard([&] { QApplication::setPalette(initial); });
  QPalette dark = initial;
  dark.setColor(QPalette::Window, QColor("#25272b"));
  dark.setColor(QPalette::Button, QColor("#25272b"));
  dark.setColor(QPalette::Base, QColor("#191b1e"));
  for (const auto role :
       {QPalette::Text, QPalette::WindowText, QPalette::ButtonText})
    dark.setColor(role, QColor("#f1f3f7"));
  const auto style = host.styleSheet();
  QApplication::setPalette(dark);
  QTRY_VERIFY(host.styleSheet() != style);
  QTRY_VERIFY(zml::test::hasFieldFill(directory, dark));
  checkLayout();
  preview("general-dark");
  auto *top = host.findChild<TopBar *>();
  QVERIFY(top);
  if (QApplication::platformName() == "offscreen") {
    const auto previous = host.pos();
    const auto start = top->rect().center();
    QTest::mousePress(top, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(top, start + QPoint(24, 8));
    QTest::mouseRelease(top, Qt::LeftButton, Qt::NoModifier, start);
    QVERIFY(host.pos() != previous);
  }
  QToolButton *minimize = nullptr, *close = nullptr;
  for (auto *button : top->findChildren<QToolButton *>()) {
    if (button->accessibleName() == TopBar::tr("最小化"))
      minimize = button;
    if (button->accessibleName() == TopBar::tr("关闭"))
      close = button;
  }
  QVERIFY(minimize && close);
  QTest::mouseClick(minimize, Qt::LeftButton);
  QTRY_VERIFY(host.isMinimized());
  host.showNormal();
  QTRY_VERIFY(!host.isMinimized());
  tabs.selectTab(home);
  QVERIFY(!settings->isVisible());
  QSignalSpy blocked(settings, &SettingsPage::closeBlocked);
  QTest::mouseClick(close, Qt::LeftButton);
  QTRY_COMPARE(blocked.size(), 1);
  QVERIFY(settings->isVisible() && host.isVisible());
  QCOMPARE(directory->currentText(), draft);
  settings
      ->findChild<QPushButton *>(firstUse ? "deferLauncherSettings"
                                          : "settingsDiscard")
      ->click();
  QCOMPARE(f.deferred, firstUse ? 1 : 0);
  QCOMPARE(f.context.requireInit, firstUse);
  QTest::mouseClick(close, Qt::LeftButton);
  QVERIFY(!host.isVisible());
  QCOMPARE(f.saved, 0);
}

int main(int argc, char **argv) {
  QTemporaryDir home;
  if (!home.isValid())
    return 1;
  for (const auto *key : {"HOME", "APPDATA", "USERPROFILE", "XDG_CONFIG_HOME",
                          "XDG_CACHE_HOME", "XDG_DATA_HOME", "XDG_RUNTIME_DIR"})
    qputenv(key, home.path().toUtf8());
  QStandardPaths::setTestModeEnabled(true);
  QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  QApplication app(argc, argv);
  app.setQuitOnLastWindowClosed(false);
  GeneralSettingsTest test;
  const int result = QTest::qExec(&test, argc, argv);
  QThreadPool::globalInstance()->waitForDone();
  return result;
}

#include "GeneralSettingsTest.moc"
