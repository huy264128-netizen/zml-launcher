#include "LauncherSpacing_p.hpp"
#include "Gui/JavaSettingsSection.hpp"
#include "AppContext/JvmScanner.hpp"
#include "Download/DownloadManager.hpp"
#include "JavaRuntime/JavaRuntimeInstaller.hpp"
#include "LauncherIcon_p.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTextDocument>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <algorithm>
#include <utility>

namespace {
using zml::java::JavaRuntimeInstaller;

QLabel *label(QWidget *parent, const QString &text = {}) {
  auto *line = new QLabel(text, parent);
  line->setTextFormat(Qt::PlainText);
  line->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  line->setWordWrap(true);
  line->setTextInteractionFlags(Qt::TextSelectableByMouse);
  return line;
}

void showText(QLabel *line, const QString &text) {
  line->setText(text);
  line->setVisible(!text.isEmpty());
}

QLineEdit *pathField(QWidget *parent, const QString &name) {
  auto *field = new QLineEdit(parent);
  field->setAccessibleName(name);
  field->setReadOnly(true);
  return field;
}

QString displayName(const jvmInfo &runtime, const QFontMetrics &metrics) {
  // release 中的厂商名称可能很长，先显示版本并为目录留出空间。
  const auto version = runtime.version.simplified();
  auto vendor = runtime.name.simplified();
  if (!version.isEmpty() && vendor.endsWith(" " + version))
    vendor.chop(version.size() + 1);
  QString text = "Java";
  if (!version.isEmpty())
    text += " " + metrics.elidedText(version, Qt::ElideRight,
                                     metrics.averageCharWidth() * 16);
  if (!vendor.isEmpty() && vendor != version &&
      vendor != runtime.path.dirName())
    text += " · " + metrics.elidedText(vendor, Qt::ElideRight,
                                       metrics.averageCharWidth() * 24);
  return text;
}

QString runtimeDescription(const jvmInfo &runtime, const QString &home) {
  QString name = runtime.name;
  if (!name.contains(runtime.version)) {
    if (!name.isEmpty())
      name += " · ";
    name += runtime.version;
  }
  if (!name.isEmpty())
    name += '\n';
  return name + QDir::toNativeSeparators(home);
}

// release 文件中的厂商名和路径均为外部文本，不作为富文本解析。
QString plainTip(const QString &text) {
  return Qt::mightBeRichText(text) ? Qt::convertFromPlainText(text) : text;
}

bool sameHome(const jvmInfo &entry, const QString &path) {
  return !path.isEmpty() && entry.path == QDir(path);
}

QString conflictMessage() {
  return JavaSettingsSection::tr(
      "Java 设置或列表已在其他位置更改。已保留本页更改，点击「取消更改」可查看最新设置。");
}
} // namespace

SettingsPage::Page
makeJavaSettingsPage(AppContext &context, DownloadManager &downloads,
                     JavaSettingsSection::Bindings bindings) {
  return {"java", JavaSettingsSection::tr("Java 运行时"),
          LauncherIcon::make(LauncherIcon::Java), 20,
          [&context, manager = QPointer<DownloadManager>(&downloads),
           bindings = std::move(bindings)](QWidget *parent) {
            return new JavaSettingsSection(context, manager.data(), bindings,
                                           parent);
          }};
}

JavaSettingsSection::JavaSettingsSection(AppContext &context,
                                         DownloadManager *downloads,
                                         Bindings bindings, QWidget *parent)
    : SettingsSection(SaveMode::Explicit, parent), context(context),
      downloads(downloads), bindings(std::move(bindings)) {
  setObjectName("javaSettingsSection");
  auto *column = new QVBoxLayout(this);
  column->setContentsMargins(0, 0, 6, 6);
  column->setSpacing(LauncherSpacing::gap);

  const auto heading = [this, column](const QString &text) {
    auto *title = label(this, text);
    auto font = title->font();
    font.setWeight(QFont::DemiBold);
    if (font.pointSizeF() > 0)
      font.setPointSizeF(font.pointSizeF() + 1);
    title->setFont(font);
    column->addWidget(title);
    return title;
  };
  const auto button = [this](const char *name, const QString &text) {
    auto *action = new QPushButton(text, this);
    action->setObjectName(name);
    return action;
  };
  const auto combo = [this](const char *name, const QString &description) {
    auto *box = new QComboBox(this);
    box->setObjectName(name);
    box->setAccessibleName(description);
    box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    box->setMinimumContentsLength(8);
    return box;
  };
  const auto check = [this, column](const char *name, const QString &text) {
    auto *box = new QCheckBox(text, this);
    box->setObjectName(name);
    column->addWidget(box, 0, Qt::AlignLeft);
    return box;
  };

  access = label(this);
  access->setObjectName("javaAccess");
  column->addWidget(access);
  retryAccess = button("retryJavaAccess", tr("重新检查权限"));
  column->addWidget(retryAccess, 0, Qt::AlignLeft);
  message = label(this);
  message->setObjectName("javaSettingsStatus");
  message->hide();
  column->addWidget(message);

  auto *title = heading(tr("全局首选 Java"));
  preferred = combo("defaultJavaSelector", tr("首选 Java"));
  title->setBuddy(preferred);
  column->addWidget(preferred);

  auto *actions = new QHBoxLayout;
  scanButton = button("rescanRuntimes", tr("扫描本机"));
  addButton = button("addRuntime", tr("添加 Java…"));
  removeButton = button("removeRuntime", tr("移出列表"));
  removeButton->setToolTip(tr("从列表移除，不会卸载 Java。再次扫描可能会重新找到它。"));
  for (auto *action : {scanButton, addButton, removeButton})
    actions->addWidget(action);
  actions->addStretch();
  column->addLayout(actions);

  runtimes = new QListWidget(this);
  runtimes->setObjectName("javaCandidates");
  runtimes->setAccessibleName(tr("可用的 Java 版本"));
  runtimes->setAccessibleDescription(tr("单击查看安装路径和架构，双击设为首选 Java。"));
  runtimes->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  runtimes->setTextElideMode(Qt::ElideMiddle);
  runtimes->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  column->addWidget(runtimes);
  details = label(this);
  details->setObjectName("runtimeDetails");
  column->addWidget(details);
  path = pathField(this, tr("所选 Java 目录"));
  path->setObjectName("runtimePath");
  column->addWidget(path);

  column->addSpacing(6);
  heading(tr("自动查找与安装"));
  scanOnStartup =
      check("scanJavaOnStartup", tr("打开启动器时扫描常用 Java 安装目录"));
  autoInstall = check("autoInstallJava", tr("缺少兼容的 Java 时自动安装"));
  autoUpdate = check("autoUpdateJava", tr("自动更新由 ZML 安装的 Java"));
  autoUpdate->setToolTip(tr("只更新同一主版本的补丁，例如将 Java 21 更新到最新的 Java 21 补丁版。"));

  column->addSpacing(6);
  heading(tr("安装或更新 Eclipse Temurin JRE"));
  auto *location = pathField(this, tr("ZML 安装的 Java 所在目录"));
  location->setObjectName("runtimeLocation");
  location->setText(
      QDir::toNativeSeparators(zml::java::runtimeRoot(context).absolutePath()));
  auto *destination = new QHBoxLayout;
  auto *caption = new QLabel(tr("安装位置"), this);
  caption->setBuddy(location);
  destination->addWidget(caption);
  destination->addWidget(location, 1);
  column->addLayout(destination);
  auto *installRow = new QHBoxLayout;
  versions = combo("runtimeMajor", tr("Java 主版本、系统和架构"));
  installButton = button("startRuntimeInstall", tr("安装或更新"));
  cancelButton = button("cancelRuntimeInstall", tr("取消安装"));
  installRow->addWidget(versions, 1);
  installRow->addWidget(installButton);
  installRow->addWidget(cancelButton);
  column->addLayout(installRow);
  downloadHint = label(this);
  downloadHint->setObjectName("javaDownloadHint");
  column->addWidget(downloadHint);
  progress = new QProgressBar(this);
  progress->setObjectName("runtimeProgress");
  progress->setAccessibleName(tr("Java 安装进度"));
  column->addWidget(progress);
  installStatus = label(this);
  installStatus->setObjectName("runtimeInstallStatus");
  installStatus->hide();
  column->addWidget(installStatus);

  column->addStretch();

  connect(this, &SettingsSection::refreshRequested, this, [this] {
    if (!state().dirty && activity == Activity::Idle)
      load();
  });
  connect(this, &SettingsSection::applyRequested, this,
          &JavaSettingsSection::apply);
  connect(this, &SettingsSection::discardRequested, this, [this] {
    if (state().dirty && activity == Activity::Idle)
      load();
  });
  connect(retryAccess, &QPushButton::clicked, this,
          &JavaSettingsSection::contextChanged);
  connect(preferred, &QComboBox::currentIndexChanged, this, [this](int index) {
    if (index < 0 || !allowEdit())
      return;
    draft.preferred = preferred->currentData().toString();
    if (index > 0 && index <= draft.candidates.size())
      runtimes->setCurrentRow(index - 1);
    report(Error::None, {});
  });
  connect(runtimes, &QListWidget::currentRowChanged, this,
          &JavaSettingsSection::showDetails);
  connect(runtimes, &QListWidget::itemActivated, this,
          [this](QListWidgetItem *item) {
            if (preferred->isEnabled())
              preferred->setCurrentIndex(runtimes->row(item) + 1);
          });
  connect(scanButton, &QPushButton::clicked, this, [this] {
    if (activity == Activity::Scanning)
      cancel();
    else
      scan();
  });
  connect(addButton, &QPushButton::clicked, this, &JavaSettingsSection::add);
  connect(removeButton, &QPushButton::clicked, this,
          &JavaSettingsSection::remove);
  for (auto *box : {scanOnStartup, autoInstall, autoUpdate}) {
    connect(box, &QCheckBox::clicked, this, [this] {
      if (!allowEdit())
        return;
      draft.scan = scanOnStartup->isChecked();
      draft.autoInstall = autoInstall->isChecked();
      draft.autoUpdate = autoUpdate->isChecked();
      report(Error::None, {});
    });
  }
  connect(versions, &QComboBox::currentIndexChanged, this, [this] {
    const bool clearFailure = retryInstall && error == Error::Operation;
    retryInstall = false;
    showText(installStatus, {});
    if (clearFailure)
      report(Error::None, {});
    else
      updateControls();
  });
  connect(installButton, &QPushButton::clicked, this,
          &JavaSettingsSection::install);
  connect(cancelButton, &QPushButton::clicked, this,
          &JavaSettingsSection::cancel);
  if (downloads)
    connect(downloads, &QObject::destroyed, this,
            &JavaSettingsSection::contextChanged);
  updateControls();
  if (auto wire = std::move(this->bindings.connectSection))
    wire(*this);
}

bool JavaSettingsSection::Data::operator==(const Data &other) const {
  return preferred == other.preferred && scan == other.scan &&
         autoInstall == other.autoInstall && autoUpdate == other.autoUpdate &&
         std::ranges::equal(candidates, other.candidates,
                            [](const jvmInfo &left, const jvmInfo &right) {
                              return left.path.path() == right.path.path() &&
                                     left.version == right.version &&
                                     left.name == right.name;
                            });
}

JavaSettingsSection::Data JavaSettingsSection::currentData() const {
  const auto &settings = context.settings;
  Data data{settings.preferredJava,
            settings.scanJavaOnStartup,
            settings.autoInstallJava,
            settings.autoUpdateJava,
            {}};
  JvmScanner::merge(data.candidates, context.jvmList);
  return data;
}

bool JavaSettingsSection::authorized() const {
  return loaded && bindings.writable && bindings.writable();
}

bool JavaSettingsSection::allowEdit() {
  if (canWrite() && authorized() && bindings.saveJava)
    return true;
  if (loaded)
    render();
  updateControls();
  return false;
}

void JavaSettingsSection::load() {
  baseline = currentData();
  draft = baseline;
  loaded = true;
  render();
  const QSignalBlocker blocker(versions);
  // 手动安装是独立操作。重新进入分类或取消偏好草稿不应改变重试目标。
  const int previousMajor = versions->currentData().toInt();
  versions->clear();
  int minimum = 21;
  for (const auto &item : std::as_const(draft.candidates)) {
    if (sameHome(item, draft.preferred)) {
      const int major = JvmScanner::parseMajorVersion(item.version);
      if (major > 0 && major <= 99)
        minimum = major;
      break;
    }
  }
  if (auto target = zml::java::targetFor(context, minimum)) {
    QList<int> choices{8, 11, 17, 21, 25};
    if (!choices.contains(target->major))
      choices.append(target->major);
    if (previousMajor > 0 && !choices.contains(previousMajor))
      choices.append(previousMajor);
    for (const int major : std::as_const(choices)) {
      const auto option = zml::java::targetFor(context, major);
      if (option && option->major == major)
        versions->addItem(
            tr("Java %1 · %2 / %3").arg(major).arg(option->os, option->arch),
            major);
    }
    const int previous = versions->findData(previousMajor);
    versions->setCurrentIndex(
        previous >= 0 ? previous : versions->findData(target->major));
  }
  if (versions->currentData().toInt() != previousMajor) {
    retryInstall = false;
    showText(installStatus, {});
  }
  report(retryInstall ? Error::Operation : Error::None, {});
}

void JavaSettingsSection::render(const QString &selected) {
  const QSignalBlocker preferenceBlock(preferred), listBlock(runtimes),
      scanBlock(scanOnStartup), installBlock(autoInstall),
      updateBlock(autoUpdate);
  preferred->clear();
  preferred->addItem(tr("自动按版本匹配"), QString{});
  const auto addPreferred = [this](const QString &text, const QString &home,
                                   const QString &description) {
    preferred->addItem(text, home);
    const int index = preferred->count() - 1;
    preferred->setItemData(index, plainTip(description), Qt::ToolTipRole);
    preferred->setItemData(index, description, Qt::AccessibleTextRole);
  };
  runtimes->clear();
  const QString selection = selected.isEmpty() ? draft.preferred : selected;
  const auto metrics = preferred->fontMetrics();
  int row = -1;
  for (const auto &item : std::as_const(draft.candidates)) {
    // 候选按真实路径匹配，首选可继续使用用户原来的 default 等目录别名。
    const QString home = sameHome(item, draft.preferred)
                             ? draft.preferred
                             : item.path.absolutePath();
    const QString name = displayName(item, metrics);
    const QString folder = metrics.elidedText(
        item.path.dirName(), Qt::ElideMiddle, metrics.averageCharWidth() * 25);
    addPreferred(name + " · " + folder, home, runtimeDescription(item, home));
    if (sameHome(item, selection))
      row = runtimes->count();
    auto *entry = new QListWidgetItem(
        name + "  ·  " + QDir::toNativeSeparators(item.path.absolutePath()),
        runtimes);
    entry->setData(Qt::UserRole, item.path.absolutePath());
    const auto full = runtimeDescription(item, item.path.absolutePath());
    entry->setToolTip(plainTip(full));
    entry->setData(Qt::AccessibleTextRole, full);
  }
  // 独立保存过的首选路径可以不在候选列表里，展示它但不隐式登记。
  if (!draft.preferred.isEmpty() && preferred->findData(draft.preferred) < 0) {
    const auto text =
        tr("不在列表中 · %1").arg(QDir::toNativeSeparators(draft.preferred));
    addPreferred(text, draft.preferred, text);
  }
  preferred->setCurrentIndex(preferred->findData(draft.preferred));
  if (runtimes->count() > 0) {
    runtimes->ensurePolished();
    runtimes->setFixedHeight(runtimes->sizeHintForRow(0) * qMin(runtimes->count(), 3) +
                             2 * runtimes->frameWidth());
  }
  runtimes->setVisible(runtimes->count() > 0);
  runtimes->setCurrentRow(row < 0 && runtimes->count() ? 0 : row);
  scanOnStartup->setChecked(draft.scan);
  autoInstall->setChecked(draft.autoInstall);
  autoUpdate->setChecked(draft.autoUpdate);
  showDetails();
}

void JavaSettingsSection::showDetails() {
  const auto row = runtimes->currentRow();
  const bool selected = row >= 0 && row < draft.candidates.size();
  removeButton->setEnabled(selected && canWrite() && bool(bindings.saveJava));
  path->setVisible(selected);
  if (!selected) {
    details->setText(
        runtimes->count()
            ? tr("选择 Java 版本查看安装目录和架构。")
            : tr("未找到已添加的 Java。可扫描本机、手动添加或在下方安装。"));
    return;
  }
  const auto &item = draft.candidates.at(row);
  path->setText(QDir::toNativeSeparators(item.path.absolutePath()));
  path->setCursorPosition(0);
  const auto runtime = JvmScanner::inspect(item.path);
  if (!runtime) {
    details->setText(tr("此版本已不可用。移出列表不会删除文件。"));
    return;
  }
  const auto arch = JvmScanner::readOsArch(runtime->path);
  details->setText(
      tr("共 %1 项 · Java %2 · %3")
          .arg(runtimes->count())
          .arg(runtime->version, arch.isEmpty() ? tr("未知架构") : arch));
}

void JavaSettingsSection::report(Error next, const QString &text) {
  error = next;
  showText(message, text);
  updateControls();
}

void JavaSettingsSection::updateControls() {
  const bool writable = authorized();
  const bool idle = activity == Activity::Idle;
  const bool edit = writable && idle && bindings.saveJava;
  QString reason;
  if (!bindings.writable)
    reason = tr("无法确认修改权限，Java 设置暂时只读。");
  else if (loaded && !writable)
    reason = tr(
        "当前无法更改全局 Java 设置。请等待游戏、安装、认证或修复结束后重试。");
  else if (!bindings.saveJava)
    reason = tr("暂时无法保存 Java 列表和自动管理设置，只能查看。");
  showText(access, reason);
  retryAccess->setVisible(loaded && bindings.writable && !writable && idle);
  const auto target = zml::java::targetFor(context, 21);
  const bool canDownload = downloads && target && versions->currentIndex() >= 0;
  showText(downloadHint, !downloads
                             ? tr("下载服务不可用，暂时无法安装或更新 Java。")
                         : !target ? target.error()
                                   : QString{});
  auto hint = tr("实例选择「自动按版本匹配」时，会优先使用兼容的首选 Java。"
                 "手动为实例指定的 Java 优先级更高。");
  const auto selection =
      preferred->currentData(Qt::AccessibleTextRole).toString();
  if (!selection.isEmpty())
    hint = selection + "\n\n" + hint;
  preferred->setToolTip(plainTip(hint));
  preferred->setAccessibleDescription(hint);
  preferred->setEnabled(edit);
  const bool scanning = activity == Activity::Scanning;
  scanButton->setEnabled(edit || scanning);
  scanButton->setText(scanning ? tr("取消扫描") : tr("扫描本机"));
  addButton->setEnabled(edit);
  removeButton->setEnabled(edit && runtimes->currentRow() >= 0);
  scanOnStartup->setEnabled(edit);
  autoInstall->setEnabled(edit && canDownload);
  autoUpdate->setEnabled(edit && canDownload);
  versions->setEnabled(writable && idle && canDownload);
  const bool installing = activity == Activity::Installing;
  installButton->setText(retryInstall ? tr("重试安装") : tr("安装或更新"));
  installButton->setVisible(!installing);
  installButton->setEnabled(writable && idle && canDownload);
  cancelButton->setVisible(installing);
  progress->setVisible(installing);
  setState({.writable = writable,
            .dirty = draft != baseline,
            .busy = !idle,
            .error = error});
}

void JavaSettingsSection::contextChanged() {
  if (!loaded)
    return;
  if ((activity == Activity::Installing && !downloads) ||
      ((activity == Activity::Scanning || activity == Activity::Installing) &&
       !authorized())) {
    cancel();
    return;
  }
  if (activity == Activity::Idle && currentData() != baseline) {
    if (draft == baseline)
      load();
    else
      report(Error::Save, conflictMessage());
    return;
  }
  updateControls();
}

void JavaSettingsSection::apply() {
  if (!state().dirty || activity != Activity::Idle ||
      error == Error::Validation || !allowEdit())
    return;
  activity = Activity::Saving;
  updateControls();
  // stateChanged 可同步触发其他业务。以提交前最后一次检查为准。
  if (!authorized()) {
    activity = Activity::Idle;
    updateControls();
    return;
  }
  if (currentData() != baseline) {
    activity = Activity::Idle;
    report(Error::Save, conflictMessage());
    return;
  }
  if (!draft.preferred.isEmpty() && draft.preferred != baseline.preferred &&
      !JvmScanner::inspect(QDir(draft.preferred))) {
    activity = Activity::Idle;
    report(Error::Validation,
           tr("所选 Java 已不可用。请重新扫描或选择「自动按版本匹配」。"));
    return;
  }
  auto latest = context.settings;
  latest.preferredJava = draft.preferred;
  latest.scanJavaOnStartup = draft.scan;
  latest.autoInstallJava = draft.autoInstall;
  latest.autoUpdateJava = draft.autoUpdate;
  const auto result = bindings.saveJava(std::move(latest), draft.candidates);
  activity = Activity::Idle;
  if (!result || currentData() != draft) {
    report(
        Error::Save,
        tr("未能保存 Java 设置。草稿已保留，请检查配置目录和写入权限后重试。"));
    return;
  }
  baseline = draft;
  report(Error::None, tr("已应用 Java 设置。"));
  emit javaChanged();
}

void JavaSettingsSection::scan() {
  if (!allowEdit())
    return;
  activity = Activity::Scanning;
  report(Error::None, tr("正在扫描常用 Java 目录…"));
  if (activity != Activity::Scanning)
    return;
  auto *watcher = new QFutureWatcher<QList<jvmInfo>>(this);
  scanner = watcher;
  connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
    if (watcher != scanner)
      return;
    scanner = nullptr;
    watcher->deleteLater();
    activity = Activity::Idle;
    if (!authorized()) {
      report(Error::None, tr("当前无法修改 Java 设置，扫描结果未加入列表。"));
      return;
    }
    // 扫描期间若有外部保存，仅在没有草稿时合并到最新候选。
    const auto latest = currentData();
    if (latest != baseline) {
      if (draft != baseline) {
        report(Error::Save, conflictMessage());
        return;
      }
      baseline = draft = latest;
    }
    const auto found = watcher->result();
    JvmScanner::merge(draft.candidates, found);
    render();
    report(
        Error::None,
        tr("找到 %1 个 Java 安装目录。原有列表项会保留。").arg(found.size()));
  });
  auto paths = bindings.searchPaths.value_or(JvmScanner::defaultSearchPaths());
  watcher->setFuture(QtConcurrent::run(
      [paths = std::move(paths)] { return JvmScanner::scan(paths); }));
}

void JavaSettingsSection::add() {
  if (!allowEdit())
    return;
  const QPointer<JavaSettingsSection> guard(this);
  const auto home = bindings.chooseHome
                        ? bindings.chooseHome(this)
                        : QFileDialog::getExistingDirectory(
                              this, tr("选择 Java 安装目录（含 bin 文件夹和 release 文件）"));
  if (!guard || home.isEmpty() || !allowEdit())
    return;
  const auto runtime = QDir::isAbsolutePath(home)
                           ? JvmScanner::inspect(QDir(home))
                           : std::nullopt;
  if (!runtime) {
    report(Error::Operation, tr("找不到 Java 程序或无法读取版本信息。请选择包含 bin 文件夹和 "
                                "release 文件的安装目录。"));
    return;
  }
  JvmScanner::merge(draft.candidates, {*runtime});
  if (!sameHome(*runtime, draft.preferred))
    draft.preferred = runtime->path.absolutePath();
  render();
  report(Error::None, tr("已选作首选 Java，应用后生效。"));
}

void JavaSettingsSection::remove() {
  const int row = runtimes->currentRow();
  if (row < 0 || row >= draft.candidates.size() || !allowEdit())
    return;
  if (sameHome(draft.candidates.at(row), draft.preferred))
    draft.preferred.clear();
  draft.candidates.removeAt(row);
  render();
  report(Error::None, tr("应用更改后将从列表移除，不会卸载 Java。"));
}

void JavaSettingsSection::install() {
  if (!canWrite() || !authorized() || !downloads ||
      versions->currentIndex() < 0) {
    updateControls();
    return;
  }
  const int major = versions->currentData().toInt();
  const auto target = zml::java::targetFor(context, major);
  if (!target || target->major != major) {
    report(Error::Operation, tr("所选版本不适用于当前系统和架构。"));
    return;
  }
  if (!installer) {
    installer = new JavaRuntimeInstaller(context, *downloads, this);
    connect(installer, &JavaRuntimeInstaller::taskAdded, this,
            &JavaSettingsSection::taskAdded);
    connect(installer, &JavaRuntimeInstaller::progress, this,
            [this](const QString &text, qint64 done, qint64 total) {
              if (!authorized()) {
                cancel();
                return;
              }
              showText(installStatus, text);
              progress->setRange(0, total > 0 ? 100 : 0);
              if (total > 0)
                progress->setValue(
                    int(std::clamp(done, 0LL, total) * 100.0 / total));
            });
    connect(installer, &JavaRuntimeInstaller::failed, this,
            [this](const QString &reason) {
              activity = Activity::Idle;
              retryInstall = true;
              showText(installStatus, reason);
              report(Error::Operation, tr("Java 安装失败。请检查下方提示，再点击「重试安装」。"));
            });
    connect(installer, &JavaRuntimeInstaller::installed, this,
            [this](const QString &home, bool reused) {
              activity = Activity::Idle;
              showText(installStatus, reused
                                          ? tr("已安装此版本，检查通过。")
                                          : tr("安装成功，已添加到 Java 列表。"));
              runtimeAdded(home);
              emit javaChanged();
            });
  }
  activity = Activity::Installing;
  retryInstall = false;
  progress->setRange(0, 0);
  showText(installStatus, tr("正在准备下载…"));
  report(Error::None, {});
  if (activity != Activity::Installing)
    return;
  if (!authorized() || !downloads) {
    cancel();
    return;
  }
  installer->install(major);
}

void JavaSettingsSection::runtimeAdded(const QString &home) {
  if (!loaded || !QDir::isAbsolutePath(home))
    return;
  // 只接收已成功登记的记录，不以未知来源的路径替换草稿或全量移动基线。
  const auto registered = std::ranges::find_if(
      std::as_const(context.jvmList),
      [&](const auto &entry) { return sameHome(entry, home); });
  if (registered == context.jvmList.cend())
    return;
  const auto match = [&](const jvmInfo &entry) {
    return sameHome(entry, home);
  };
  const bool removed = std::ranges::any_of(baseline.candidates, match) &&
                       std::ranges::none_of(draft.candidates, match);
  const auto promote = [&](QList<jvmInfo> &list) {
    list.removeIf(match);
    list.prepend(*registered);
  };
  promote(baseline.candidates);
  if (!removed)
    promote(draft.candidates);
  render(home);
  const bool externalChange = currentData() != baseline;
  if (externalChange && draft != baseline)
    report(Error::Save, conflictMessage());
  else if (externalChange && activity == Activity::Idle)
    load();
  else
    report(Error::None,
           removed ? tr("Java 已安装。你之前选择了移出列表，点击「应用」仍会移除此项，已安装的文件会保留。")
                   : tr("已添加 Java。"));
}

void JavaSettingsSection::cancel() {
  if (activity == Activity::Scanning) {
    // JvmScanner 不可中断。后台只持有路径快照，取消后丢弃结果。
    if (scanner) {
      scanner->disconnect(this);
      scanner->deleteLater();
      scanner = nullptr;
    }
    activity = Activity::Idle;
    report(Error::None, tr("已取消扫描。"));
  } else if (activity == Activity::Installing) {
    // cancel() 解除发布和登记，不会发出 failed。已提交的下载由共享管理器收尾。
    installer->cancel();
    activity = Activity::Idle;
    showText(installStatus,
             tr("安装已取消，正在下载的文件可能仍会下载完毕。"));
    report(Error::None, {});
  }
}
