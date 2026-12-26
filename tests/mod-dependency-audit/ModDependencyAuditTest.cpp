#include "ModLibrary/ModDependencyAudit.hpp"
#include "Gui/InstalledModsModel.hpp"
#include "Gui/InstalledModsWidget.hpp"
#include "ModLibrary/ModMetadata.hpp"

#include <QApplication>
#include <QBuffer>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QHeaderView>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalSpy>
#include <QTableView>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QTimer>
#include <QToolButton>
#include <archive.h>
#include <archive_entry.h>

using namespace ModDependencyAudit;

namespace {
QByteArray bytes(const QString &path) {
  QFile input(path);
  return input.open(QIODevice::ReadOnly) ? input.readAll() : QByteArray{};
}

QByteArray png(QColor color, int width = 64) {
  QImage image(width, 64, QImage::Format_ARGB32);
  image.fill(color);
  QBuffer buffer;
  buffer.open(QIODevice::WriteOnly);
  image.save(&buffer, "PNG");
  return buffer.data();
}

bool jarEntries(const QString &path,
                const QList<QPair<QByteArray, QByteArray>> &entries) {
  std::unique_ptr<archive, decltype(&archive_write_free)> out(
      archive_write_new(), &archive_write_free);
  if (!out || archive_write_set_format_zip(out.get()) != ARCHIVE_OK ||
      archive_write_open_filename(
          out.get(), QFile::encodeName(path).constData()) != ARCHIVE_OK)
    return false;
  for (const auto &[name, payload] : entries) {
    std::unique_ptr<archive_entry, decltype(&archive_entry_free)> entry(
        archive_entry_new(), &archive_entry_free);
    archive_entry_set_pathname(entry.get(), name.constData());
    archive_entry_set_size(entry.get(), payload.size());
    archive_entry_set_filetype(entry.get(), AE_IFREG);
    archive_entry_set_perm(entry.get(), 0644);
    if (archive_write_header(out.get(), entry.get()) != ARCHIVE_OK ||
        archive_write_data(out.get(), payload.constData(), payload.size()) !=
            payload.size())
      return false;
  }
  return archive_write_close(out.get()) == ARCHIVE_OK;
}

bool jar(const QString &path, const QByteArray &name,
         const QByteArray &payload) {
  return jarEntries(path, {{name, payload}});
}

struct Fixture {
  QTemporaryDir root;
  QDir game{root.filePath("instance")};
  InstanceModIndex index;
  Fixture() {
    if (!root.isValid() || !game.mkpath("mods") ||
        !game.mkpath("zml/disabled-mods"))
      qFatal("Cannot create temporary instance");
  }
  ~Fixture() { QThreadPool::globalInstance()->waitForDone(); }
  QString path(const QString &name, bool enabled = true) const {
    return instanceModDirectory(game, enabled).filePath(name + ".jar");
  }
  bool mod(const QString &name, QJsonObject extra = {}, bool enabled = true) {
    if (!extra.contains("id"))
      extra["id"] = name;
    if (!extra.contains("version"))
      extra["version"] = "1.2.0";
    return jar(path(name, enabled), "fabric.mod.json",
               QJsonDocument(extra).toJson());
  }
  bool needs(const QString &name, const QString &id, bool enabled = true) {
    return mod(name, {{"depends", QJsonObject{{id, "*"}}}}, enabled);
  }
  InstanceModManager manager() {
    if (!index.isInitialized())
      index.initialize(game);
    return {game, ModLibrary(QDir(root.path())), index, "fabric"};
  }
  InstalledModInfo row(const QString &name, bool enabled = true) {
    for (const auto &item : manager().list())
      if (item.record.fileName == name + ".jar" &&
          item.record.enabled == enabled)
        return item;
    qFatal("Fixture row not found");
  }
  bool platform(const QString &name, const QString &project,
                const QString &release, const QString &source = "modrinth") {
    auto rec = row(name).record;
    rec.sourceId = source;
    rec.projectId = project;
    rec.releaseId = release;
    return index.upsert(rec).has_value();
  }
  void show(InstalledModsWidget &widget) {
    (void)manager();
    widget.setInstance(game, ModLibrary(QDir(root.path())), index, "fabric");
    widget.resize(920, 500);
    widget.show();
  }
};

bool has(const QList<Finding> &issues, const QString &name, Kind kind,
         Issue issue) {
  return std::ranges::any_of(issues, [&](const auto &entry) {
    return entry.fileName == name + ".jar" && entry.kind == kind &&
           entry.issue == issue;
  });
}

QTableView *table(InstalledModsWidget &w) {
  return w.findChild<QTableView *>("installedModsTable");
}

QPushButton *button(InstalledModsWidget &w, const QString &name) {
  return w.findChild<QPushButton *>(name);
}

QDialog *preview(InstalledModsWidget &w) {
  for (auto *dialog : w.findChildren<QDialog *>("modDependencyPreview"))
    if (dialog->isVisible())
      return dialog;
  return nullptr;
}

QString details(InstalledModsWidget &w) {
  return preview(w)
      ->findChild<QPlainTextEdit *>("modDependencyDetails")
      ->toPlainText();
}

QString status(InstalledModsWidget &w) {
  return w.findChild<QLabel *>("installedModsStatus")->text();
}

void select(InstalledModsWidget &w, const QString &name) {
  w.findChild<QLineEdit *>("installedModsSearch")->setText(name);
  table(w)->selectAll();
}

void answer(QMessageBox::StandardButton button) {
  QTimer::singleShot(0, [button] {
    auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
    if (box && box->button(button))
      box->button(button)->click();
  });
}
} // namespace

class ModDependencyAuditTest : public QObject {
  Q_OBJECT
private slots:
  void idsAndChains() {
    Fixture f;
    QVERIFY(jar(f.path("base"), "META-INF/mods.toml", R"(
      [[mods]]
      modId = "primary"
      version = "2"
      [[mods]]
      modId = "SECONDARY"
    )"));
    QVERIFY(f.mod("middle", {{"provides", QJsonArray{"other", "alias"}},
                             {"depends", QJsonObject{{"Secondary", "*"},
                                                     {"java", ">=17"},
                                                     {"fabricloader", "*"}}}}));
    QVERIFY(f.needs("child", "Alias"));
    QVERIFY(f.needs("asleep", "secondary", false));
    QVERIFY(f.mod("extra", {{"recommends", QJsonObject{{"other", "*"}}}}));
    QVERIFY(f.needs("optional-child", "extra"));
    const auto report = inspect(f.manager(), Action::Disable, {f.row("base")});
    QVERIFY(report);
    QCOMPARE(report->changes.size(), 3);
    QVERIFY(report->existing.isEmpty());
    QVERIFY(has(report->changes, "middle", Kind::Required, Issue::Missing));
    QVERIFY(has(report->changes, "child", Kind::Required, Issue::Indirect));
    QVERIFY(has(report->changes, "extra", Kind::Optional, Issue::Indirect));
    for (const auto &entry : report->changes) {
      if (entry.fileName == "child.jar")
        QCOMPARE(entry.chain,
                 QStringList({"child.jar", "middle.jar", "base.jar"}));
    }
    QVERIFY(QFileInfo::exists(f.path("base")));
  }

  void cyclesAndDuplicates() {
    Fixture f;
    QVERIFY(f.mod("first", {{"provides", QJsonArray{"common"}}}));
    QVERIFY(f.mod("second", {{"id", "common"}}));
    QVERIFY(f.needs("a", "common"));
    QVERIFY(f.mod("b", {{"depends", QJsonObject{{"a", "*"}, {"c", "*"}}}}));
    QVERIFY(f.needs("c", "b"));
    QVERIFY(f.needs("d", "c"));
    auto result = inspect(f.manager(), Action::Disable, {f.row("first")});
    QVERIFY(result && result->changes.isEmpty());
    result = inspect(f.manager(), Action::Uninstall,
                     {f.row("first"), f.row("second")});
    QVERIFY(result);
    QCOMPARE(result->changes.size(), 4);
    QVERIFY(has(result->changes, "a", Kind::Required, Issue::Missing));
    for (const auto &name : {"b", "c", "d"})
      QVERIFY(has(result->changes, name, Kind::Required, Issue::Indirect));
    const auto chain = result->changes.first().chain.join(" ");
    QVERIFY(chain.contains("first.jar") && chain.contains("second.jar"));
  }

  void batchProjection() {
    Fixture f;
    QVERIFY(f.mod("active", {{"id", "common"}}));
    QVERIFY(f.mod("spare", {{"id", "common"}}, false));
    QVERIFY(f.needs("dependent", "common"));
    QVERIFY(f.needs("child", "dependent"));
    QVERIFY(f.needs("asleep", "common", false));
    auto result = inspect(f.manager(), Action::Toggle,
                          {f.row("active"), f.row("spare", false)});
    QVERIFY(result && result->changes.isEmpty());
    result = inspect(f.manager(), Action::Disable,
                     {f.row("active"), f.row("dependent")});
    QVERIFY(result);
    QCOMPARE(result->changes.size(), 1);
    QVERIFY(has(result->changes, "child", Kind::Required, Issue::Missing));
    result = inspect(f.manager(), Action::Uninstall, {f.row("spare", false)});
    QVERIFY(result && result->changes.isEmpty() && result->existing.isEmpty());
    result = inspect(f.manager(), Action::Toggle,
                     {f.row("active"), f.row("asleep", false)});
    QVERIFY(result);
    QVERIFY(has(result->changes, "asleep", Kind::Required, Issue::Disabled));
    QVERIFY(has(result->changes, "dependent", Kind::Required, Issue::Disabled));
  }

  void unknownMetadata() {
    Fixture f;
    QVERIFY(f.mod("base"));
    QVERIFY(jar(f.path("broken"), "fabric.mod.json", "{"));
    QVERIFY(jar(f.path("disabled", false), "only.txt", "no metadata"));
    QVERIFY(f.needs("missing", "not-installed"));
    QVERIFY(f.needs("runtime", "minecraft"));
    QVERIFY(jar(f.path("clue"), "META-INF/neoforge.mods.toml", R"(
      [[mods]]
      modId = "clue"
      [[dependencies.clue]]
      modId = "base"
    )"));
    QVERIFY(jar(f.path("quilt"), "quilt.mod.json", R"(
      {"quilt_loader":{"id":"quilt","provides":[{"id":"alt"}],
                       "depends":[{"id":"base","optional":true}]}}
    )"));
    QVERIFY(f.needs("q-child", "alt"));
    const auto result = inspect(f.manager(), Action::Disable, {f.row("base")});
    QVERIFY(result);
    QCOMPARE(result->changes.size(), 3);
    QVERIFY(has(result->changes, "broken", Kind::Unknown, Issue::Unknown));
    QVERIFY(has(result->changes, "clue", Kind::Unknown, Issue::Unknown));
    QVERIFY(has(result->changes, "quilt", Kind::Optional, Issue::Missing));
    QCOMPARE(result->existing.size(), 1);
    QVERIFY(has(result->existing, "missing", Kind::Required, Issue::Missing));
    auto disabled =
        inspect(f.manager(), Action::Uninstall, {f.row("disabled", false)});
    QVERIFY(disabled && disabled->changes.isEmpty());
  }

  void versionsAndConflicts() {
    Fixture f;
    QVERIFY(f.mod("new", {{"id", "api"}, {"version", "2.2"}}));
    QVERIFY(f.mod("old", {{"id", "api"}, {"version", "1.0"}}));
    QVERIFY(f.mod("needs-new", {{"depends", QJsonObject{{"api", ">=2.1"}}}}));
    QVERIFY(f.mod("needs-range", {{"depends", QJsonObject{{"api", "[2,3)"}}}}));
    QVERIFY(f.mod("needs-any", {{"depends", QJsonObject{{"api", ">=1"}}}}));
    QVERIFY(f.mod("unsupported", {{"depends", QJsonObject{{"api", "^2.0"}}}}));
    QVERIFY(f.mod("forbids-new", {{"breaks", QJsonObject{{"api", ">=2"}}}}));
    QVERIFY(f.mod("forbids-any", {{"conflicts", QJsonObject{{"api", "*"}}}}));
    QVERIFY(
        f.mod("to-enable", {{"breaks", QJsonObject{{"api", ">=2"}}}}, false));
    auto result = inspect(f.manager(), Action::Disable, {f.row("new")});
    QVERIFY(result);
    QCOMPARE(result->changes.size(), 3);
    QVERIFY(has(result->changes, "needs-new", Kind::Required,
                Issue::VersionMismatch));
    QVERIFY(has(result->changes, "needs-range", Kind::Required,
                Issue::VersionMismatch));
    QVERIFY(
        has(result->changes, "unsupported", Kind::Required, Issue::Unknown));
    QCOMPARE(result->existing.size(), 1);
    QVERIFY(has(result->existing, "forbids-any", Kind::Incompatible,
                Issue::Conflict));
    QCOMPARE(result->resolved.size(), 1);
    QVERIFY(has(result->resolved, "forbids-new", Kind::Incompatible,
                Issue::Conflict));
    result = inspect(f.manager(), Action::Enable, {f.row("to-enable", false)});
    QVERIFY(result && has(result->changes, "to-enable", Kind::Incompatible,
                          Issue::Conflict));
  }

  void platformRecords() {
    Fixture f;
    QVERIFY(f.mod("owner"));
    QVERIFY(f.mod("provider"));
    QVERIFY(f.mod("other-source"));
    QVERIFY(f.mod("wrong-project"));
    QVERIFY(f.mod("wrong-release"));
    QVERIFY(f.mod("local", {{"id", "p"}}));
    QVERIFY(f.platform("owner", "Owner", "Release"));
    QVERIFY(f.platform("provider", "P", "V1"));
    QVERIFY(f.platform("other-source", "P", "V1", "curseforge"));
    QVERIFY(f.platform("wrong-project", "p", "V5"));
    QVERIFY(f.platform("wrong-release", "P", "V2"));

    ModInfo info;
    info.project.ref = {"modrinth", "Owner", {}};
    ModRelease release;
    release.releaseId = "Release";
    const auto data = bytes(f.path("owner"));
    const auto digest =
        QCryptographicHash::hash(data, QCryptographicHash::Sha512).toHex();
    release.files.append(
        {"platform.jar", data.size(), {{"sha512", digest}}, {}, true});
    release.dependencies = QList<ModDependency>{
        {Kind::Required, ModRef{"modrinth", "P", "V1"}, {}},
        {Kind::Required, ModRef{"modrinth", "P", {}}, {}},
        {Kind::Optional, ModRef{"modrinth", {}, "V1"}, {}},
        {Kind::Embedded, ModRef{"modrinth", "P", "V1"}, {}},
        {Kind::Required, std::nullopt, "provider.jar"}};
    info.releases.append(release);
    const auto check = [&] {
      return inspect(f.manager(), Action::Disable, {f.row("provider")}, {info});
    };
    auto result = check();
    QVERIFY(result);
    QCOMPARE(result->verifiedReleases, 1);
    QCOMPARE(result->changes.size(), 3);
    QVERIFY(
        has(result->changes, "owner", Kind::Required, Issue::VersionMismatch));
    QVERIFY(has(result->changes, "owner", Kind::Optional, Issue::Missing));
    QVERIFY(has(result->changes, "owner", Kind::Unknown, Issue::Unknown));
    info.releases[0].releaseId = "release";
    result = check();
    QVERIFY(result && !result->verifiedReleases && result->changes.isEmpty());
    info.releases[0].releaseId = "Release";
    info.releases[0].files[0].hashes["sha512"] = QString(128, '0');
    result = check();
    QVERIFY(result && !result->verifiedReleases);
    QCOMPARE(result->changes.size(), 1);
    QVERIFY(has(result->changes, "owner", Kind::Unknown, Issue::Unknown));
  }

  void staleAndCancelled() {
    Fixture f;
    QVERIFY(f.mod("base"));
    const auto manager = f.manager();
    const auto rows = manager.list();
    std::stop_source stop;
    stop.request_stop();
    auto report = inspect(manager, Action::Disable, rows, {}, stop.get_token());
    QVERIFY(!report && report.error().contains("取消"));
    {
      const auto held = InstanceModLock::acquire(f.game);
      QVERIFY(held);
      report = inspect(manager, Action::Disable, rows);
      QVERIFY(!report && report.error().contains("运行"));
    }
    QVERIFY(f.game.rename("mods/base.jar", "backup.jar"));
    QVERIFY(f.mod("base", {{"id", "replaced"}}));
    report = inspect(manager, Action::Disable, rows);
    QVERIFY(!report && report.error().contains("刷新"));
    QVERIFY(QFileInfo::exists(f.path("base")));
  }

  void widgetBatch() {
    Fixture f;
    QVERIFY(f.mod("base-a"));
    QVERIFY(f.mod("base-b"));
    QVERIFY(f.needs("middle", "base-a"));
    QVERIFY(f.needs("child", "middle"));
    QVERIFY(f.mod("extra", {{"suggests", QJsonObject{{"base-b", "*"}}}}));
    InstalledModsWidget w;
    f.show(w);
    QTRY_COMPARE(table(w)->model()->rowCount(), 5);
    const auto config = f.game.filePath("zml/mods.json");
    const auto before = bytes(config);
    QVERIFY(!before.isEmpty());
    select(w, "base-");
    QCOMPARE(table(w)->selectionModel()->selectedRows().size(), 2);
    QTest::mouseClick(button(w, "previewModDependencies"), Qt::LeftButton);
    QTRY_VERIFY(preview(w));
    QVERIFY(
        !preview(w)->findChild<QPushButton *>("confirmModDependencyPreview"));
    QVERIFY(details(w).contains("child.jar → middle.jar → base-a.jar"));
    QVERIFY(details(w).contains("可选") && details(w).contains("extra.jar"));
    QTest::keyClick(preview(w), Qt::Key_Escape);
    QTRY_VERIFY(table(w)->isEnabled());
    QCOMPARE(bytes(config), before);

    button(w, "disableMods")->click();
    QTRY_VERIFY(preview(w));
    if (const auto path =
            qEnvironmentVariable("ZML_DEPENDENCY_AUDIT_SCREENSHOT");
        !path.isEmpty())
      QVERIFY(preview(w)->grab().save(path));
    auto *cancel =
        preview(w)->findChild<QPushButton *>("cancelModDependencyPreview");
    QVERIFY(cancel && cancel->isDefault());
    QTest::mouseClick(cancel, Qt::LeftButton);
    QTRY_VERIFY(table(w)->isEnabled());
    QCOMPARE(bytes(config), before);
    QVERIFY(QFileInfo::exists(f.path("base-a")) &&
            QFileInfo::exists(f.path("base-b")));

    button(w, "disableMods")->click();
    QTRY_VERIFY(preview(w));
    preview(w)
        ->findChild<QPushButton *>("confirmModDependencyPreview")
        ->click();
    QTRY_VERIFY(table(w)->isEnabled());
    QVERIFY(QFileInfo::exists(f.path("base-a", false)) &&
            QFileInfo::exists(f.path("base-b", false)));
    QCOMPARE(f.index.records().size(), 3);
    for (const auto &name : {"child", "middle", "extra"})
      QVERIFY(QFileInfo::exists(f.path(name)));
    QCOMPARE(status(w), QStringLiteral("已禁用 2 个模组。"));
  }

  void widgetUninstall() {
    Fixture f;
    QVERIFY(f.mod("base"));
    QVERIFY(f.needs("child", "base"));
    QVERIFY(f.mod("off", {}, false));
    InstalledModsWidget w;
    f.show(w);
    QTRY_COMPARE(table(w)->model()->rowCount(), 3);
    select(w, "base");
    answer(QMessageBox::Cancel);
    button(w, "uninstallMods")->click();
    QVERIFY(QFileInfo::exists(f.path("base")) && !preview(w));
    answer(QMessageBox::Ok);
    button(w, "uninstallMods")->click();
    QTRY_VERIFY(preview(w));
    QVERIFY(details(w).contains("child.jar → base.jar") &&
            details(w).contains("卸载"));
    preview(w)->reject();
    QTRY_VERIFY(table(w)->isEnabled());
    QVERIFY(QFileInfo::exists(f.path("base")));
    w.activateWindow();
    QTRY_VERIFY(w.isActiveWindow());
    table(w)->setFocus();
    QTRY_VERIFY(table(w)->hasFocus());
    QVERIFY(button(w, "uninstallMods")->isEnabled());
    answer(QMessageBox::Ok);
    QTest::keyClick(table(w), Qt::Key_Delete);
    QTRY_VERIFY(preview(w));
    preview(w)
        ->findChild<QPushButton *>("confirmModDependencyPreview")
        ->click();
    QTRY_VERIFY(table(w)->isEnabled());
    QVERIFY(!QFileInfo::exists(f.path("base")) &&
            QFileInfo::exists(f.path("child")));
    select(w, "off");
    answer(QMessageBox::Ok);
    button(w, "uninstallMods")->click();
    QTRY_VERIFY(table(w)->isEnabled());
    QVERIFY(!QFileInfo::exists(f.path("off", false)) && !preview(w));
    QVERIFY(QFileInfo::exists(f.path("child")));
  }

  void iconManifests() {
    Fixture f;
    const auto file = f.path("sample");
    const auto blue = png(Qt::blue);
    const auto red = png(Qt::red);
    // 图标可以在清单之前，尺寸表按目标尺寸选择，与 ZIP 条目顺序无关。
    QVERIFY(jarEntries(
        file,
        {{"small.png", red},
         {"large.png", blue},
         {"fabric.mod.json",
          R"({"id":"test","icon":{"32":"small.png","128":"large.png"}})"}}));
    QCOMPARE(readModIcons(file), QList<QByteArray>({blue, red}));
    QVERIFY(jarEntries(
        file,
        {{"quilt.mod.json",
          R"({"quilt_loader":{"id":"test","metadata":{"icon":"ui/icon.png"}}})"},
         {"ui/icon.png", blue}}));
    QCOMPARE(readModIcons(file), QList<QByteArray>{blue});
    for (const auto &toml :
         {"META-INF/mods.toml", "META-INF/neoforge.mods.toml"}) {
      QVERIFY(jarEntries(
          file, {{toml, "[[mods]]\nmodId='test'\nlogoFile='logo.png' # logo\n"},
                 {"logo.png", red}}));
      QCOMPARE(readModIcons(file), QList<QByteArray>{red});
    }
    QVERIFY(jarEntries(
        file, {{"mcmod.info", R"([{"modid":"test","logoFile":"/old.png"}])"},
               {"old.png", blue}}));
    QCOMPARE(readModIcons(file), QList<QByteArray>{blue});
    QVERIFY(jarEntries(file, {{"fabric.mod.json", R"({"id":"test"})"},
                              {"assets/test/icon.png", red}}));
    QCOMPARE(readModIcons(file), QList<QByteArray>{red});
    QVERIFY(jarEntries(
        file, {{"fabric.mod.json", R"({"id":"test","icon":"../outside.png"})"},
               {"../outside.png", blue},
               {"random.png", red}}));
    QVERIFY(readModIcons(file).isEmpty());
    QVERIFY(jarEntries(
        file, {{"fabric.mod.json", R"({"id":"test","icon":"large.png"})"},
               {"large.png", QByteArray(2 * 1024 * 1024 + 1, 'x')}}));
    QVERIFY(readModIcons(file).isEmpty());
  }

  void widgetJarIcons() {
    Fixture f;
    QVERIFY(jarEntries(
        f.path("first"),
        {{"fabric.mod.json",
          R"({"id":"first","icon":{"128":"bad.png","64":"valid.png"}})"},
         {"bad.png", "invalid"},
         {"valid.png", png(Qt::red)}}));
    QVERIFY(jarEntries(
        f.path("second", false),
        {{"fabric.mod.json", R"({"id":"second","icon":"valid.png"})"},
         {"valid.png", png(Qt::blue)}}));
    QVERIFY(f.mod("third"));
    QVERIFY(
        jarEntries(f.path("broken"),
                   {{"fabric.mod.json", R"({"id":"broken","icon":"bad.png"})"},
                    {"bad.png", "invalid"}}));
    QVERIFY(jarEntries(f.path("huge"), {{"fabric.mod.json",
                                         R"({"id":"huge","icon":"large.png"})"},
                                        {"large.png", png(Qt::green, 2049)}}));
    auto service = f.manager();
    QVERIFY(service.refresh());
    InstalledModsModel model;
    QSignalSpy changed(&model, &InstalledModsModel::dataChanged);
    model.replace({f.row("first"), f.row("second", false), f.row("third"),
                   f.row("broken"), f.row("huge")});
    auto icon = [&](int row) {
      return model.index(row, InstalledModsModel::Name)
          .data(Qt::DecorationRole)
          .value<QImage>();
    };
    for (int i = 0; i < model.rowCount(); ++i)
      (void)icon(i);
    QTRY_COMPARE(changed.size(), 5);
    QCOMPARE(icon(0).pixelColor(0, 0), QColor(Qt::red));
    QCOMPARE(icon(1).pixelColor(0, 0), QColor(Qt::blue));
    QVERIFY(icon(2).isNull() && icon(3).isNull() && icon(4).isNull());

    // 重置后的第 0 行属于另一份快照，旧任务不得覆盖新图标。
    model.replace({});
    model.replace({f.row("first")});
    (void)icon(0);
    model.replace({f.row("second", false)});
    QTRY_VERIFY(!icon(0).isNull());
    QCOMPARE(icon(0).pixelColor(0, 0), QColor(Qt::blue));
    QVERIFY(jarEntries(
        f.path("second", false),
        {{"fabric.mod.json", R"({"id":"second","icon":"replacement.png"})"},
         {"replacement.png", png(Qt::yellow)}}));
    QVERIFY(service.refresh());
    model.replace({f.row("second", false)});
    QTRY_VERIFY(!icon(0).isNull());
    QCOMPARE(icon(0).pixelColor(0, 0), QColor(Qt::yellow));
  }

  void widgetCards() {
    Fixture f;
    QVERIFY(f.mod("first", {{"name", "World Tools"}}));
    QVERIFY(f.mod("second", {{"name", QString(120, 'A')}}));
    InstalledModsWidget w;
    f.show(w);
    w.resize(440, 500);
    auto *view = table(w);
    auto *sort = w.findChild<QComboBox *>("installedModsSort");
    auto *order = w.findChild<QToolButton *>("installedModsOrder");
    QVERIFY(view && sort && order);
    QTRY_COMPARE(view->model()->rowCount(), 2);
    QVERIFY(view->horizontalHeader()->isHidden());
    QCOMPARE(view->horizontalScrollBar()->maximum(), 0);
    auto firstCard = [&] {
      return view->model()->index(0, InstalledModsModel::Name);
    };
    QCOMPARE(firstCard().data(InstalledModsModel::BadgeRole).toString(), "1.2.0");
    QVERIFY(firstCard().data(Qt::AccessibleTextRole).toString().contains("second.jar"));
    QTest::keyClick(sort, Qt::Key_End);
    QCOMPARE(sort->currentIndex(), int(InstalledModsModel::File));
    QCOMPARE(firstCard().data(), "World Tools");
    QTest::mouseClick(order, Qt::LeftButton);
    QVERIFY(firstCard().data(InstalledModsModel::SummaryRole).toString().contains("second.jar"));

    view->setFocus();
    QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
    QCOMPARE(view->selectionModel()->selectedRows().size(), 2);
    QVERIFY(button(w, "disableMods")->isVisible());
    const auto rect = view->visualRect(firstCard());
    const QPoint toggle(rect.right() - 32, rect.center().y() - 10);
    QTest::mousePress(view->viewport(), Qt::LeftButton, {}, toggle);
    QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, rect.center());
    QVERIFY(!w.hasActiveWork());
    QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, toggle);
    QTRY_VERIFY(!w.hasActiveWork());
    QVERIFY(QFileInfo::exists(f.path("second", false)));
    QVERIFY(QFileInfo::exists(f.path("first")));
    QVERIFY(!button(w, "disableMods")->isVisible());
  }

  void widgetCheckBox() {
    Fixture f;
    QVERIFY(f.mod("base"));
    QVERIFY(f.needs("child", "base"));
    InstalledModsWidget w;
    f.show(w);
    QTRY_COMPARE(table(w)->model()->rowCount(), 2);
    select(w, "base");
    auto *model = table(w)->model();
    const auto row = model->index(0, InstalledModsModel::State);
    QVERIFY(model->setData(row, Qt::Unchecked, Qt::CheckStateRole));
    button(w, "cancelModDependencyCheck")->click();
    QTRY_VERIFY(table(w)->isEnabled());
    QVERIFY(!preview(w));
    QVERIFY(status(w).contains("取消"));
    QCOMPARE(row.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
    QVERIFY(model->setData(row, Qt::Unchecked, Qt::CheckStateRole));
    QTRY_VERIFY(preview(w));
    QCOMPARE(row.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
    QTest::keyClick(preview(w), Qt::Key_Escape);
    QTRY_VERIFY(table(w)->isEnabled());
    QVERIFY(QFileInfo::exists(f.path("base")));
    QCOMPARE(row.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
  }

  void widgetStale() {
    Fixture f;
    QVERIFY(f.mod("base"));
    QVERIFY(f.needs("child", "base"));
    InstalledModsWidget w;
    f.show(w);
    QTRY_COMPARE(table(w)->model()->rowCount(), 2);
    select(w, "base");
    button(w, "disableMods")->click();
    QTRY_VERIFY(preview(w));
    QVERIFY(f.needs("another-child", "base"));
    preview(w)
        ->findChild<QPushButton *>("confirmModDependencyPreview")
        ->click();
    QTRY_VERIFY(table(w)->isEnabled());
    QVERIFY(status(w).contains("已变化"));
    QVERIFY(QFileInfo::exists(f.path("base")) &&
            !QFileInfo::exists(f.path("base", false)));
    QCOMPARE(f.index.records().size(), 3);
  }

  void widgetLocks() {
    Fixture f;
    QVERIFY(f.mod("base"));
    QVERIFY(f.needs("child", "base"));
    InstalledModsWidget w;
    f.show(w);
    QTRY_COMPARE(table(w)->model()->rowCount(), 2);
    select(w, "base");
    {
      const auto lock = InstanceModLock::acquire(f.game);
      QVERIFY(lock);
      button(w, "disableMods")->click();
      QTRY_VERIFY(table(w)->isEnabled());
      QVERIFY(status(w).contains("运行") && !preview(w));
    }
    button(w, "disableMods")->click();
    QTRY_VERIFY(preview(w));
    const auto lock = InstanceModLock::acquire(f.game);
    QVERIFY(lock);
    preview(w)
        ->findChild<QPushButton *>("confirmModDependencyPreview")
        ->click();
    QTRY_VERIFY(table(w)->isEnabled());
    QVERIFY(status(w).contains("运行") && QFileInfo::exists(f.path("base")));
  }

  void widgetToggle() {
    Fixture f;
    QVERIFY(f.mod("pair-a"));
    QVERIFY(f.mod("pair-b", {}, false));
    QVERIFY(f.needs("keep", "pair-a"));
    InstalledModsWidget w;
    f.show(w);
    QTRY_COMPARE(table(w)->model()->rowCount(), 3);
    select(w, "pair-");
    table(w)->setFocus();
    QTest::keyClick(table(w), Qt::Key_Space);
    QTRY_VERIFY(preview(w));
    QVERIFY(details(w).contains("keep.jar → pair-a.jar"));
    QVERIFY(details(w).contains("启用") && details(w).contains("禁用"));
    preview(w)
        ->findChild<QPushButton *>("confirmModDependencyPreview")
        ->click();
    QTRY_VERIFY(table(w)->isEnabled());
    QVERIFY(QFileInfo::exists(f.path("pair-a", false)));
    QVERIFY(QFileInfo::exists(f.path("pair-b")));
    QVERIFY(QFileInfo::exists(f.path("keep")));
  }

  void widgetSwitch() {
    Fixture f, other;
    QVERIFY(f.mod("base"));
    QVERIFY(f.needs("child", "base"));
    QVERIFY(other.mod("different"));
    InstalledModsWidget w;
    f.show(w);
    QTRY_COMPARE(table(w)->model()->rowCount(), 2);
    select(w, "base");
    button(w, "disableMods")->click();
    QTRY_VERIFY(preview(w));
    other.show(w);
    QTRY_VERIFY(table(w)->isEnabled() && !preview(w));
    QCOMPARE(table(w)->model()->rowCount(), 1);
    QCOMPARE(
        table(w)->model()->index(0, InstalledModsModel::File).data().toString(),
        "different.jar");
    QVERIFY(QFileInfo::exists(f.path("base")) &&
            QFileInfo::exists(other.path("different")));
    button(w, "previewModDependencies")->setFocus();
    table(w)->selectAll();
    button(w, "previewModDependencies")->click();
    QTRY_VERIFY(preview(w));
    QVERIFY(details(w).contains("未发现本次操作会引入新问题"));
    w.refreshIfCurrent(other.game.absolutePath());
    QTRY_VERIFY(table(w)->isEnabled() && !preview(w));
  }

  void widgetPartialFailure() {
    Fixture f;
    QVERIFY(f.mod("same", {{"id", "active"}}));
    QVERIFY(f.mod("same", {{"id", "inactive"}}, false));
    QVERIFY(f.mod("good"));
    const auto before = bytes(f.path("same", false));
    InstalledModsWidget w;
    f.show(w);
    QTRY_COMPARE(table(w)->model()->rowCount(), 3);
    w.findChild<QComboBox *>("installedModsFilter")->setCurrentIndex(1);
    table(w)->selectAll();
    button(w, "disableMods")->click();
    QTRY_VERIFY(table(w)->isEnabled());
    QVERIFY(status(w).contains("已完成 1 项") && status(w).contains("同名"));
    QVERIFY(QFileInfo::exists(f.path("same")) &&
            QFileInfo::exists(f.path("good", false)));
    QCOMPARE(bytes(f.path("same", false)), before);
    QCOMPARE(f.index.records().size(), 1);
  }

  void widgetPlatform() {
    Fixture f;
    QVERIFY(f.mod("owner", {{"name", "已记录依赖的模组"}}));
    QVERIFY(f.mod("base"));
    QVERIFY(f.platform("owner", "777", "345", "curseforge"));
    QVERIFY(f.platform("base", "123", "456", "curseforge"));
    ModInfo info;
    info.project.ref = {"curseforge", "777", {}};
    ModRelease release;
    release.releaseId = "345";
    const auto data = bytes(f.path("owner"));
    const auto digest =
        QCryptographicHash::hash(data, QCryptographicHash::Sha1).toHex();
    release.files.append(
        {"owner.jar", data.size(), {{"sha1", digest}}, {}, true});
    release.dependencies = QList<ModDependency>{
        {Kind::Required, ModRef{"curseforge", "123", {}}, {}}};
    info.releases.append(release);

    InstalledModsWidget w;
    f.show(w);
    QTRY_COMPARE(table(w)->model()->rowCount(), 2);
    w.setTrustedModReleases(f.game, {info});
    w.setTrustedModReleases(QDir(f.root.path()), {});
    select(w, "base");
    button(w, "disableMods")->click();
    QTRY_VERIFY(preview(w));
    QVERIFY(details(w).contains("owner.jar → base.jar"));
    QVERIFY(details(w).contains("curseforge / 123"));
    auto *search = preview(w)->findChild<QLineEdit *>();
    search->setFocus();
    search->setText("owner.jar");
    QTest::keyClick(search, Qt::Key_Return);
    QVERIFY(preview(w));
    const auto cursor = preview(w)->findChild<QPlainTextEdit *>()->textCursor();
    QCOMPARE(cursor.selectedText(), "owner.jar");
    preview(w)->reject();
    QTRY_VERIFY(table(w)->isEnabled());
    QVERIFY(QFileInfo::exists(f.path("base")));
  }

  void widgetSharedLink() {
    Fixture f;
    QVERIFY(f.needs("child", "base"));
    const auto staged = f.root.filePath("staged.jar");
    QVERIFY(jar(staged, "fabric.mod.json", R"({"id":"base","version":"1"})"));
    const auto payload = bytes(staged);
    const ModRef ref{"modrinth", "Project", "V1"};
    const auto sha =
        QCryptographicHash::hash(payload, QCryptographicHash::Sha512).toHex();
    const ModFile file{"base.jar",
                       payload.size(),
                       {{"sha512", sha}},
                       {QUrl("https://example.invalid/base.jar")},
                       true};
    const ModLibrary library(QDir(f.root.path()));
    const auto installed =
        library.install(ref, file, instanceModDirectory(f.game, true), staged);
    QVERIFY(installed);
    const QDir other(f.root.filePath("other/mods"));
    QVERIFY(library.install(ref, file, other));
    QCOMPARE(library.referenceCount(installed->entryName).value_or(0), 2u);

    InstalledModsWidget w;
    f.show(w);
    QTRY_COMPARE(table(w)->model()->rowCount(), 2);
    select(w, "base");
    answer(QMessageBox::Ok);
    button(w, "uninstallMods")->click();
    QTRY_VERIFY(preview(w));
    preview(w)->reject();
    QTRY_VERIFY(table(w)->isEnabled());
    QCOMPARE(library.referenceCount(installed->entryName).value_or(0), 2u);
    answer(QMessageBox::Ok);
    button(w, "uninstallMods")->click();
    QTRY_VERIFY(preview(w));
    preview(w)
        ->findChild<QPushButton *>("confirmModDependencyPreview")
        ->click();
    QTRY_VERIFY(table(w)->isEnabled());
    QVERIFY(!QFileInfo::exists(f.path("base")) &&
            QFileInfo::exists(f.path("child")));
    QCOMPARE(bytes(other.filePath("base.jar")), payload);
    QCOMPARE(library.referenceCount(installed->entryName).value_or(0), 1u);
  }

  void widgetContextMenu() {
    Fixture f;
    QVERIFY(f.mod("base"));
    QVERIFY(f.needs("child", "base"));
    InstalledModsWidget w;
    f.show(w);
    QTRY_COMPARE(table(w)->model()->rowCount(), 2);
    auto *view = table(w);
    const auto pos =
        view->visualRect(view->model()->index(0, InstalledModsModel::Name))
            .center();
    bool clicked = false;
    QTimer::singleShot(0, &w, [&] {
      auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
      if (!menu)
        return;
      for (auto *item : menu->actions())
        if (item->text() == button(w, "disableMods")->text()) {
          clicked = true;
          QTest::mouseClick(menu, Qt::LeftButton, {},
                            menu->actionGeometry(item).center());
          return;
        }
      menu->close();
    });
    QContextMenuEvent event(QContextMenuEvent::Mouse, pos,
                            view->viewport()->mapToGlobal(pos));
    QApplication::sendEvent(view->viewport(), &event);
    QVERIFY(clicked);
    QTRY_VERIFY(preview(w));
    QVERIFY(details(w).contains("child.jar → base.jar"));
    preview(w)->reject();
    QTRY_VERIFY(table(w)->isEnabled());
    QVERIFY(QFileInfo::exists(f.path("base")));
  }

  void branchedProviders() {
    Fixture f;
    QVERIFY(f.mod("root"));
    for (const auto &name : {"left", "right"})
      QVERIFY(f.mod(
          name, {{"id", "common"}, {"depends", QJsonObject{{"root", "*"}}}}));
    QVERIFY(f.needs("consumer", "common"));
    QVERIFY(f.mod("known",
                  {{"id", "api"}, {"depends", QJsonObject{{"root", "*"}}}}));
    QVERIFY(f.mod("unverifiable", {{"id", "api"}, {"version", "snapshot"}}));
    QVERIFY(f.mod("uncertain", {{"depends", QJsonObject{{"api", ">=1"}}}}));
    QVERIFY(f.mod("incompatible", {{"depends", QJsonObject{{"root", ">3"}}}}));
    const auto result = inspect(f.manager(), Action::Disable, {f.row("root")});
    QVERIFY(result);
    QStringList paths;
    for (const auto &issue : result->changes)
      if (issue.fileName == "consumer.jar")
        paths.append(issue.chain.join(" → "));
    QCOMPARE(paths.size(), 2);
    QVERIFY(paths.contains("consumer.jar → left.jar → root.jar"));
    QVERIFY(paths.contains("consumer.jar → right.jar → root.jar"));
    QVERIFY(has(result->changes, "uncertain", Kind::Required, Issue::Unknown));
    QVERIFY(
        has(result->existing, "incompatible", Kind::Required, Issue::Missing));
    QVERIFY(
        !has(result->changes, "incompatible", Kind::Required, Issue::Missing));
  }

  void longChain() {
    Fixture f;
    QVERIFY(f.mod("m0"));
    for (int i = 1; i <= 64; ++i)
      QVERIFY(f.needs("m" + QString::number(i), "m" + QString::number(i - 1)));
    const auto result = inspect(f.manager(), Action::Disable, {f.row("m0")});
    QVERIFY(result);
    QCOMPARE(result->changes.size(), 64);
    QVERIFY(has(result->changes, "m64", Kind::Required, Issue::Indirect));
    for (const auto &entry : result->changes)
      QVERIFY(entry.chain.size() <= 12 && entry.chain.size() >= 2);
  }

  void widgetReadOnlyActions() {
    Fixture f;
    QVERIFY(f.mod("main"));
    QVERIFY(f.needs("visible", "main"));
    QVERIFY(f.needs("asleep", "main", false));
    InstalledModsWidget w;
    f.show(w);
    QTRY_COMPARE(table(w)->model()->rowCount(), 3);
    auto *view = table(w);
    auto choose = [&](const QString &action) {
      const auto pos =
          view->visualRect(view->model()->index(0, InstalledModsModel::Name))
              .center();
      bool triggered = false;
      QTimer::singleShot(0, &w, [&] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!menu)
          return;
        auto *submenu = menu->findChild<QMenu *>("modDependencyPreviewMenu");
        if (submenu)
          for (auto *item : submenu->actions())
            if (item->text() == action && item->isEnabled()) {
              triggered = true;
              item->trigger();
              break;
            }
        menu->close();
      });
      QContextMenuEvent event(QContextMenuEvent::Mouse, pos,
                              view->viewport()->mapToGlobal(pos));
      QApplication::sendEvent(view->viewport(), &event);
      return triggered;
    };
    select(w, "asleep");
    QVERIFY(choose("卸载所选"));
    QTRY_VERIFY(preview(w));
    QVERIFY(
        !preview(w)->findChild<QPushButton *>("confirmModDependencyPreview"));
    QVERIFY(details(w).contains("未发现本次操作会引入新问题"));
    preview(w)->accept();
    QTRY_VERIFY(view->isEnabled());
    QVERIFY(QFileInfo::exists(f.path("asleep", false)));

    select(w, "main");
    QVERIFY(choose("禁用所选"));
    QTRY_VERIFY(preview(w));
    QVERIFY(details(w).contains("visible.jar → main.jar"));
    QVERIFY(!details(w).contains("asleep.jar"));
    preview(w)->accept();
    QTRY_VERIFY(view->isEnabled());
    QVERIFY(QFileInfo::exists(f.path("main")));
  }
  void definiteBeforeUnknown() {
    Fixture f;
    QVERIFY(f.mod("known", {{"id", "api"}}));
    QVERIFY(f.mod("candidate", {{"id", "api"}, {"version", "opaque"}}));
    QVERIFY(f.mod("lost"));
    QVERIFY(f.needs("bridge", "lost"));
    QVERIFY(f.mod("middle",
                  {{"depends", QJsonObject{{"api", ">=1"}, {"bridge", "*"}}}}));
    QVERIFY(f.needs("child", "middle"));
    const auto result =
        inspect(f.manager(), Action::Disable, {f.row("known"), f.row("lost")});
    QVERIFY(result);
    QVERIFY(has(result->changes, "middle", Kind::Required, Issue::Unknown));
    QVERIFY(has(result->changes, "middle", Kind::Required, Issue::Indirect));
    QVERIFY(has(result->changes, "child", Kind::Required, Issue::Indirect));
    QVERIFY(!has(result->changes, "child", Kind::Required, Issue::Unknown));
  }
};
QTEST_MAIN(ModDependencyAuditTest)
#include "ModDependencyAuditTest.moc"
