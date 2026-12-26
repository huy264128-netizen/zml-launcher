#include "Gui/UpdatesSettingsSection.hpp"
#include "AppContext/AppContext.hpp"
#include "Update/LauncherUpdater.hpp"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QFormLayout>
#include <QFrame>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyle>
#include <QTextEdit>
#include <QVBoxLayout>
#include <utility>

namespace {
using Phase = LauncherUpdater::State;

bool checkable(Phase phase) {
  return phase == Phase::Idle || phase == Phase::Current ||
         phase == Phase::Error || phase == Phase::Available;
}

bool cancellable(Phase phase) {
  return phase == Phase::Checking || phase == Phase::Downloading ||
         phase == Phase::Verifying || phase == Phase::Ready;
}

QLabel *textLabel(QWidget *parent, const QString &name,
                  const QString &text = {}, bool heading = false) {
  auto *label = new QLabel(parent);
  label->setObjectName(name);
  label->setTextFormat(Qt::PlainText);
  label->setTextInteractionFlags(Qt::TextSelectableByMouse |
                                 Qt::TextSelectableByKeyboard);
  label->setWordWrap(true);
  label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  if (heading) {
    auto font = label->font();
    font.setWeight(QFont::DemiBold);
    label->setFont(font);
  }
  label->setText(text);
  return label;
}

// QLabel 的按词换行会截断无空格的摘要、路径和长链接。用原样可复制的
// 纯文本字段，随文档高度展开，滚动仍统一交给 SettingsPage。
QTextEdit *wrappedText(QWidget *parent, const QString &name,
                       const QString &description) {
  auto *value = new QTextEdit(parent);
  value->setObjectName(name);
  value->setAccessibleName(description);
  value->setReadOnly(true);
  value->setAcceptRichText(false);
  value->setFrameShape(QFrame::NoFrame);
  value->viewport()->setAutoFillBackground(false);
  value->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  value->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  value->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
  value->document()->setDocumentMargin(0);
  value->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  QObject::connect(value->document()->documentLayout(),
                   &QAbstractTextDocumentLayout::documentSizeChanged, value,
                   [value](const QSizeF &size) {
                     value->setFixedHeight(qCeil(size.height()));
                   });
  return value;
}

void display(QTextEdit *field, const QString &value) {
  if (field->toPlainText() != value)
    field->setPlainText(value);
}
} // namespace

SettingsPage::Page
makeUpdatesSettingsPage(AppContext &context, LauncherUpdater *updater,
                        UpdatesSettingsSection::Bindings bindings) {
  return {"updates", UpdatesSettingsSection::tr("启动器更新"),
          QApplication::style()->standardIcon(QStyle::SP_BrowserReload), 80,
          [&context, service = QPointer(updater),
           bindings = std::move(bindings)](QWidget *parent) {
            return new UpdatesSettingsSection(context, service, bindings,
                                              parent);
          }};
}

UpdatesSettingsSection::UpdatesSettingsSection(AppContext &app,
                                               LauncherUpdater *service,
                                               Bindings wiring, QWidget *parent)
    : SettingsSection(SaveMode::Managed, parent), context(app),
      updater(service), bindings(std::move(wiring)) {
  setObjectName("updatesSettingsSection");
  auto *column = new QVBoxLayout(this);
  column->setContentsMargins(0, 2, 6, 6);
  column->setSpacing(10);
  auto button = [this](const QString &name, const QString &text) {
    auto *result = new QPushButton(text, this);
    result->setObjectName(name);
    result->setAutoDefault(false);
    return result;
  };
  const auto current = LauncherUpdater::installedVersion();
  auto *top = new QHBoxLayout;
  top->addWidget(textLabel(this, "launcherInstalledVersion",
                           tr("当前版本  ZML %1").arg(current), true),
                 1);
  check = button("checkUpdates", tr("检查更新"));
  top->addWidget(check);
  column->addLayout(top);
  column->addWidget(
      textLabel(this, "launcherReleaseSource",
                tr("GitHub 稳定版  ·  %1").arg(LauncherUpdater::repository())));
  if (current == "0.0.0")
    column->addWidget(
        textLabel(this, "launcherDevelopmentWarning",
                  tr("当前为开发版。切换至稳定版可能失去尚未发布的功能。")));

  permission = textLabel(this, "launcherUpdatePermission");
  status = wrappedText(this, "launcherUpdateStatus", tr("更新状态"));
  progress = new QProgressBar(this);
  progress->setObjectName("launcherUpdateProgress");
  progress->setAccessibleName(tr("启动器更新进度"));
  column->addWidget(permission);
  column->addWidget(status);
  column->addWidget(progress);

  details = new QWidget(this);
  auto *release = new QVBoxLayout(details);
  release->setContentsMargins(0, 4, 0, 0);
  release->setSpacing(8);
  version = textLabel(details, "launcherReleaseVersion", {}, true);
  release->addWidget(version);
  auto *form = new QFormLayout;
  form->setRowWrapPolicy(QFormLayout::WrapLongRows);
  form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
  package = textLabel(details, "launcherReleasePackage");
  hash = wrappedText(details, "launcherReleaseHash", "SHA-256");
  target = wrappedText(details, "launcherUpdateTarget", tr("安装位置"));
  form->addRow(tr("发行包"), package);
  form->addRow("SHA-256", hash);
  form->addRow(tr("安装位置"), target);
  release->addLayout(form);
  release->addWidget(
      textLabel(details, "launcherNotesTitle", tr("变更说明"), true));
  notes = wrappedText(details, "launcherReleaseNotes", tr("变更说明"));
  release->addWidget(notes);
  release->addWidget(textLabel(
      details, "launcherUpdateScope",
      tr("安装只替换启动器程序。旧版会备份到同一目录，重启后生效。")));
  column->addWidget(details);

  auto *actions = new QHBoxLayout;
  download = button("downloadLauncherUpdate", tr("下载并校验"));
  install = button("applyLauncherUpdate", tr("安装更新…"));
  cancel = button("cancelLauncherUpdate", tr("放弃本次更新"));
  actions->addWidget(download);
  actions->addWidget(install);
  actions->addWidget(cancel);
  actions->addStretch();
  column->addLayout(actions);

  auto *line = new QFrame(this);
  line->setFixedHeight(1);
  line->setObjectName("settingsDivider");
  line->setAttribute(Qt::WA_StyledBackground);
  column->addWidget(line);
  startup = new QCheckBox(tr("启动时检查稳定版"), this);
  startup->setObjectName("checkLauncherUpdates");
  column->addWidget(startup);
  column->addWidget(textLabel(this, "launcherStartupHelp",
                              tr("保存后从下次启动起生效。启动检查只获取发行信"
                                 "息，下载和安装需分别操作。")));
  preferenceStatus = textLabel(this, "launcherStartupStatus");
  column->addWidget(preferenceStatus);
  auto *preferences = new QHBoxLayout;
  save = button("saveStartupCheck", tr("保存启动偏好"));
  discard = button("discardStartupCheck", tr("取消更改"));
  preferences->addWidget(save);
  preferences->addWidget(discard);
  preferences->addStretch();
  column->addLayout(preferences);
  column->addStretch();

  connect(this, &SettingsSection::refreshRequested, this,
          &UpdatesSettingsSection::refresh);
  if (updater) {
    connect(updater, &LauncherUpdater::stateChanged, this,
            &UpdatesSettingsSection::refresh);
    connect(updater, &QObject::destroyed, this,
            &UpdatesSettingsSection::refresh);
  }
  connect(startup, &QCheckBox::clicked, this, [this](bool checked) {
    if (canWrite() && permitted() && canSavePreference()) {
      draft = checked;
      saveFailed = false;
    }
    refresh();
  });
  connect(save, &QPushButton::clicked, this,
          &UpdatesSettingsSection::savePreference);
  connect(discard, &QPushButton::clicked, this, [this] {
    if (state().busy)
      return;
    draft = baseline = context.settings.checkLauncherUpdates;
    saveFailed = false;
    refresh();
  });
  connect(check, &QPushButton::clicked, this, [this] {
    submit([this] {
      if (checkable(updater->state())) {
        startedHere = true;
        updater->check();
      }
    });
  });
  connect(download, &QPushButton::clicked, this, [this] {
    submit([this] {
      if (updater->state() == Phase::Available) {
        startedHere = true;
        updater->download();
      }
    });
  });
  connect(cancel, &QPushButton::clicked, this, [this] {
    if (updater && !submitting && !confirmation &&
        cancellable(updater->state()) && (startedHere || permitted()))
      updater->cancel();
  });
  connect(install, &QPushButton::clicked, this,
          &UpdatesSettingsSection::confirmInstall);
  if (bindings.observe)
    bindings.observe(*this);
  refresh();
}

bool UpdatesSettingsSection::permitted() const {
  return updater && bindings.canModify && bindings.canModify();
}

bool UpdatesSettingsSection::canSavePreference() const {
  return bindings.saveStartupCheck ||
         (context.settings.initialized && !context.requireInit);
}

void UpdatesSettingsSection::refresh() {
  const bool allowed = permitted();
  const auto phase = updater ? updater->state() : Phase::Idle;
  if (confirmation && (!allowed || phase != Phase::Ready)) {
    confirmation->reject();
    return; // finished 会重新同步。
  }

  // 权限撤回时仍能放弃从本页发起的请求，不允许只读观察者取消其他入口的任务。
  if (!cancellable(phase))
    startedHere = false;
  if (phase != Phase::Ready)
    confirmationExpired = false;
  const bool dirty = draft != baseline;
  if (!dirty && !submitting)
    baseline = draft = context.settings.checkLauncherUpdates;
  {
    const QSignalBlocker block(startup);
    startup->setChecked(draft);
  }
  const bool conflict =
      dirty && !submitting && context.settings.checkLauncherUpdates != baseline;
  const bool working = phase == Phase::Checking ||
                       phase == Phase::Downloading ||
                       phase == Phase::Verifying || phase == Phase::Applying;
  // 仅旁观其他入口的只读任务时，不阻塞退出。替换程序期间始终保护关闭。
  const bool busy = submitting || confirmation || phase == Phase::Applying ||
                    (working && (startedHere || allowed));
  const bool editable = allowed && !busy;
  Error error = Error::None;
  if (!updater)
    error = Error::Load;
  else if (conflict || saveFailed)
    error = Error::Save;
  else if (phase == Phase::Error || confirmationExpired)
    error = Error::Operation;

  QString reason;
  if (!updater)
    reason = tr("更新服务不可用，请重新启动 ZML。");
  else if (!bindings.canModify)
    reason = tr("无法确认更新权限，当前只能查看更新信息。");
  else if (!allowed)
    reason = tr("请等待当前操作结束，再修改设置或启动更新。");
  permission->setText(reason);
  permission->setVisible(!reason.isEmpty());

  QString message;
  if (conflict)
    message = tr(
        "启动检查偏好已在其他位置更改。请取消本页更改，载入最新值后再编辑。");
  else if (saveFailed)
    message =
        tr("启动偏好未能保存。请检查默认设置和配置目录的写入权限后重试。");
  else if (!canSavePreference())
    message = tr("首次设置尚未完成。请先在“常规”中完成设置，再修改启动检查。");
  preferenceStatus->setText(message);
  preferenceStatus->setVisible(!message.isEmpty());
  startup->setEnabled(editable && canSavePreference() && !conflict);
  save->setEnabled(startup->isEnabled() && dirty);
  discard->setEnabled(dirty && !busy);

  auto activity = updater ? updater->message() : QString{};
  if (phase == Phase::Downloading)
    activity += tr(" 取消后可在下载中心查看任务状态。");
  if (confirmationExpired)
    activity =
        tr("安装位置或发行包已变化，确认已失效。请放弃本次更新并重新检查。");
  display(status, activity.isEmpty() ? tr("尚未检查更新。") : activity);
  status->setVisible(bool(updater));
  check->setVisible(checkable(phase));
  check->setEnabled(editable && checkable(phase));
  check->setText(phase == Phase::Error ? tr("重新检查") : tr("检查更新"));
  download->setVisible(phase == Phase::Available);
  download->setEnabled(editable && phase == Phase::Available);
  install->setVisible(phase == Phase::Ready);
  install->setEnabled(editable && phase == Phase::Ready &&
                      !confirmationExpired);
  cancel->setVisible(cancellable(phase));
  cancel->setEnabled((startedHere || allowed) && cancellable(phase) &&
                     !submitting && !confirmation);
  cancel->setText(phase == Phase::Checking      ? tr("取消检查")
                  : phase == Phase::Downloading ? tr("取消下载")
                                                : tr("放弃本次更新"));
  progress->setVisible(working);
  const bool known = phase == Phase::Downloading && updater->progress() >= 0;
  progress->setRange(0, known ? 100 : 0);
  if (known)
    progress->setValue(updater->progress());
  showRelease();
  setState({.writable = allowed, .dirty = dirty, .busy = busy, .error = error});
}

void UpdatesSettingsSection::showRelease() {
  if (!updater || updater->release().version.isEmpty()) {
    details->hide();
    return;
  }
  const auto &release = updater->release();
  version->setText(
      tr("稳定版  %1 → %2")
          .arg(LauncherUpdater::installedVersion(), release.version));
  package->setText(
      tr("%1  ·  %2")
          .arg(release.fileName, QLocale().formattedDataSize(release.size)));
  display(hash, QString::fromLatin1(release.sha256.toHex()));
  display(target, QDir::toNativeSeparators(updater->targetPath()));
  const auto body =
      bindings.releaseNotes
          ? bindings.releaseNotes(release.version, release.sha256).trimmed()
          : QString{};
  display(notes, body.isEmpty() ? tr("此版本暂无可显示的发行说明。") : body);
  details->show();
}

// 在写请求发出前就保护关闭，并复核可能被同步通知改变的权限。
// 后续异步阶段由共享更新器的 stateChanged 持续驱动。
void UpdatesSettingsSection::submit(const std::function<void()> &action) {
  refresh();
  if (!canWrite())
    return;
  submitting = true;
  refresh();
  if (permitted())
    action();
  submitting = false;
  refresh();
}

void UpdatesSettingsSection::savePreference() {
  submit([this] {
    if (baseline == draft ||
        context.settings.checkLauncherUpdates != baseline ||
        !canSavePreference())
      return;
    const bool initialized = context.settings.initialized;
    std::expected<void, QString> result;
    if (bindings.saveStartupCheck) {
      result = bindings.saveStartupCheck(baseline, draft);
    } else {
      // saveLauncherSettings 会完成引导，此分支仅对已完成引导的配置开放。
      auto candidate = context.settings;
      candidate.checkLauncherUpdates = draft;
      result = context.saveLauncherSettings(std::move(candidate));
    }
    saveFailed = !result || context.settings.checkLauncherUpdates != draft ||
                 context.settings.initialized != initialized;
    if (!saveFailed)
      baseline = draft;
  });
}

void UpdatesSettingsSection::confirmInstall() {
  refresh();
  if (!canWrite() || confirmationExpired || updater->state() != Phase::Ready)
    return;
  const auto release = updater->release();
  const auto path = updater->targetPath();
  const auto prompt =
      tr("是否安装来自 GitHub %1 的 ZML %2？\n\n"
         "仅替换 %3，旧版将在同一目录备份。安装后请退出并重新打开启动器。\n\n"
         "SHA-256  %4")
          .arg(LauncherUpdater::repository(), release.version,
               QDir::toNativeSeparators(path),
               QString::fromLatin1(release.sha256.toHex()));
  auto *box = new QMessageBox(QMessageBox::Question, tr("确认安装更新"), prompt,
                              QMessageBox::Yes | QMessageBox::No, this);
  box->setAttribute(Qt::WA_DeleteOnClose);
  box->setTextFormat(Qt::PlainText);
  box->setDefaultButton(QMessageBox::No);
  box->setEscapeButton(QMessageBox::No);
  confirmation = box;
  connect(box, &QMessageBox::finished, this, [this, release, path](int answer) {
    confirmation.clear();
    // 确认期间已处于忙碌状态。交给更新器前不发布短暂的空闲状态。
    if (answer == QMessageBox::Yes && permitted() &&
        updater->state() == Phase::Ready) {
      const auto &active = updater->release();
      confirmationExpired =
          updater->targetPath() != path || active.version != release.version ||
          active.sha256 != release.sha256 ||
          active.fileName != release.fileName || active.size != release.size ||
          active.url != release.url;
      if (!confirmationExpired)
        updater->installConfirmed();
    }
    refresh();
  });
  box->open();
  refresh();
}
