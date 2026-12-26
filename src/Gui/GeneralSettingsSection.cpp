#include "Gui/GeneralSettingsSection.hpp"
#include "AppContext/AppContext.hpp"
#include "Gui/LaunchModeSelector.hpp"
#include "Gui/LauncherTheme.hpp"
#include "Gui/MainWindow.hpp"
#include <QApplication>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>
#include <optional>
#include <stdexcept>
#include <utility>

namespace {
// 新目录本身没有 canonicalFilePath。先解析最近的已存在父级，避免选择后
// 父级链接改指，导致保存时在另一个位置创建游戏目录。
QString resolvedTarget(QString path) {
  QStringList suffix;
  while (!path.isEmpty()) {
    const QFileInfo entry(path);
    const auto canonical = entry.canonicalFilePath();
    if (!canonical.isEmpty())
      return suffix.isEmpty() ? canonical
                              : QDir(canonical).filePath(suffix.join('/'));
    const auto parent = entry.absolutePath();
    if (parent == path)
      break;
    suffix.prepend(entry.fileName());
    path = parent;
  }
  return {};
}

// 与 DotMinecraft::open 一样按真实路径匹配。目录暂时离线时保留其登记身份。
std::optional<QString> registeredMode(const AppContext &context,
                                      const QString &path) {
  if (path.isEmpty())
    return {};
  const auto identity = QDir(path).canonicalPath();
  for (const auto &root : context.minecraftDirs) {
    const auto &dir = root.dotMinecraftDirectory;
    if ((!identity.isEmpty() && dir.canonicalPath() == identity) ||
        dir.absolutePath() == path)
      return root.launchMode;
  }
  return {};
}

QLabel *label(const QString &text, QWidget *parent, QWidget *field = nullptr) {
  auto *result = new QLabel(text, parent);
  result->setTextFormat(Qt::PlainText);
  result->setWordWrap(true);
  if (field) {
    result->setBuddy(field);
    field->setAccessibleName(text);
    auto font = result->font();
    font.setWeight(QFont::DemiBold);
    result->setFont(font);
  }
  return result;
}
} // namespace

SettingsPage::Page
makeGeneralSettingsPage(AppContext &context,
                        GeneralSettingsSection::Services services) {
  return {"general", GeneralSettingsSection::tr("常规"),
          QApplication::style()->standardIcon(QStyle::SP_DirHomeIcon), 10,
          [&context, services = std::move(services)](QWidget *parent) {
            return new GeneralSettingsSection(context, services, parent);
          }};
}

GeneralSettingsSection::GeneralSettingsSection(AppContext &context,
                                               Services services,
                                               QWidget *parent)
    : SettingsSection(
          context.requireInit ? SaveMode::Managed : SaveMode::Explicit, parent),
      context(context), services(std::move(services)) {
  setObjectName("generalSettingsSection");
  auto *form = new QVBoxLayout(this);
  form->setContentsMargins(2, 0, 6, 0);
  form->setSpacing(6);
  welcome = label(tr("1 / 4　欢迎使用 ZML！先选游戏目录，再回到首页创建实例、登录并启动游戏。"), this);
  welcome->setObjectName("firstSetupWelcome");
  form->addWidget(welcome);

  directory = new QComboBox(this);
  directory->setObjectName("defaultGameDirectory");
  directory->setEditable(true);
  directory->setInsertPolicy(QComboBox::NoInsert);
  directory->setCompleter(nullptr);
  directory->setSizeAdjustPolicy(
      QComboBox::AdjustToMinimumContentsLengthWithIcon);
  directory->setMinimumContentsLength(10);
  directory->lineEdit()->setPlaceholderText(
      tr("选择已有目录或输入完整路径"));
  directory->lineEdit()->setClearButtonEnabled(true);
  auto *paths = new QHBoxLayout;
  paths->addWidget(label(tr("默认游戏目录"), this, directory));
  paths->addStretch();
  addExisting = new QPushButton(tr("添加已有目录…"), this);
  addExisting->setObjectName("addGameDirectory");
  newDirectory = new QPushButton(tr("新建目录…"), this);
  newDirectory->setObjectName("createGameDirectory");
  newDirectory->setToolTip(
      tr("选择存放位置后，可在路径框中编辑新目录的名称。"));
  paths->addWidget(addExisting);
  paths->addWidget(newDirectory);
  form->addLayout(paths);
  form->addWidget(directory);
  directoryInfo = label({}, this);
  directoryInfo->setObjectName("gameDirectoryInfo");
  message = label({}, this);
  message->setObjectName("generalSettingsStatus");
  auto emphasis = message->font();
  emphasis.setWeight(QFont::DemiBold);
  message->setFont(emphasis);
  retry = new QPushButton(tr("重新检查"), this);
  retry->setObjectName("recheckGeneralSettings");
  auto *notice = new QHBoxLayout;
  notice->addWidget(directoryInfo, 1);
  notice->addWidget(message, 1);
  notice->addWidget(retry);
  form->addLayout(notice);

  // 首次只需确认游戏目录。展开时使用日常设置的同一组控件和草稿。
  setupOptions = new QToolButton(this);
  setupOptions->setObjectName("setupOptions");
  setupOptions->setText(tr("运行方式、语言与主题（可选）"));
  setupOptions->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  setupOptions->setCheckable(true);
  setupOptions->setArrowType(Qt::RightArrow);
  form->addWidget(setupOptions, 0, Qt::AlignLeft);
  preferencesPanel = new QWidget(this);
  auto *options = new QVBoxLayout(preferencesPanel);
  options->setContentsMargins(0, 0, 0, 0);
  options->setSpacing(form->spacing());
  form->addWidget(preferencesPanel);
  connect(setupOptions, &QToolButton::toggled, this, [this](bool expanded) {
    setupOptions->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
    preferencesPanel->setVisible(!firstSetup || expanded);
  });

  launchMode = new QComboBox(preferencesPanel);
  launchMode->setObjectName("defaultLaunchMode");
  populateLaunchModes(launchMode);
  launchMode->setItemData(launchMode->findData("process"), tr("适合日常游玩，可查看 CPU 和内存占用。"), Qt::ToolTipRole);
  launchMode->setItemData(launchMode->findData("jni"), tr("ZML Host 可监控 Java 堆内存和线程，便于排查卡顿。需关闭 GraalVM。"), Qt::ToolTipRole);
  language = new QComboBox(preferencesPanel);
  language->setObjectName("launcherLanguage");
  language->addItem(tr("跟随系统"), "system");
  language->addItem(QStringLiteral("简体中文"), "zh_CN");
  language->addItem(QStringLiteral("English"), "en");
  auto *preferences = new QGridLayout;
  preferences->setHorizontalSpacing(16);
  preferences->setVerticalSpacing(4);
  preferences->setColumnStretch(0, 3);
  preferences->setColumnStretch(1, 2);
  preferences->addWidget(label(tr("新游戏目录的默认运行方式"), preferencesPanel, launchMode), 0, 0);
  preferences->addWidget(label(tr("界面语言（重启生效）"), preferencesPanel, language), 0, 1);
  preferences->addWidget(launchMode, 1, 0);
  preferences->addWidget(language, 1, 1);
  launchMode->setToolTip(tr("只对新添加的目录生效。已有目录请在「首页 → 启动与运行 → 启动设置」中更改。"));
  launchModeHint = label({}, preferencesPanel);
  launchModeHint->setObjectName("defaultLaunchModeHint");
  preferences->addWidget(launchModeHint, 2, 0, 1, 2);
  options->addLayout(preferences);

  auto *appearance = new QHBoxLayout;
  theme = new QComboBox(preferencesPanel);
  theme->setObjectName("launcherTheme");
  theme->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  theme->setMinimumContentsLength(5);
  importTheme = new QPushButton(tr("导入主题…"), preferencesPanel);
  importTheme->setObjectName("importTheme");
  importTheme->setToolTip(tr("仅导入可信的 QSS 文件或含 theme.qss 的 ZIP 包。保存设置后切换主题，取消更改会保留已导入的文件。"));
  appearance->addWidget(label(tr("界面主题"), preferencesPanel, theme));
  appearance->addWidget(theme, 1);
  appearance->addWidget(importTheme);
  options->addLayout(appearance);
  themeInfo = label({}, preferencesPanel);
  themeInfo->hide();
  options->addWidget(themeInfo);
  connect(importTheme, &QPushButton::clicked, this,
          &GeneralSettingsSection::browseTheme);

  auto *actions = new QHBoxLayout;
  deferHint = label(tr("稍后设置会放弃更改，下次启动再提醒。"), this);
  deferHint->setObjectName("setupDeferHint");
  actions->addWidget(deferHint, 1);
  actions->addStretch();
  discardButton = new QPushButton(this);
  discardButton->setObjectName("deferLauncherSettings");
  submit = new QPushButton(this);
  submit->setObjectName("saveLauncherSettings");
  actions->addWidget(discardButton);
  actions->addWidget(submit);
  form->addLayout(actions);
  form->addStretch();

  connect(this, &SettingsSection::stateChanged, this,
          &GeneralSettingsSection::syncControls);
  syncControls();
  connect(this, &SettingsSection::refreshRequested, this,
          &GeneralSettingsSection::contextChanged);
  connect(this, &SettingsSection::applyRequested, this, [this] {
    if (saveMode() == SaveMode::Explicit)
      save(false);
  });
  connect(this, &SettingsSection::discardRequested, this, [this] {
    if (saveMode() == SaveMode::Explicit)
      discard(false);
  });
  connect(retry, &QPushButton::clicked, this,
          &GeneralSettingsSection::contextChanged);
  connect(submit, &QPushButton::clicked, this, [this] { save(firstSetup); });
  connect(discardButton, &QPushButton::clicked, this,
          [this] { discard(firstSetup); });
  connect(addExisting, &QPushButton::clicked, this, [this] { browse(false); });
  connect(newDirectory, &QPushButton::clicked, this, [this] { browse(true); });
  connect(directory, &QComboBox::currentTextChanged, this,
          [this] { directoryEdited(false); });
  connect(directory, &QComboBox::activated, this,
          [this] { directoryEdited(true); });
  const auto selectionChanged = [this] {
    if (!state().busy) {
      saveError.clear();
      updateForm();
    }
  };
  connect(launchMode, &QComboBox::currentIndexChanged, this, selectionChanged);
  connect(language, &QComboBox::currentIndexChanged, this, selectionChanged);
  connect(theme, &QComboBox::currentIndexChanged, this, [this, selectionChanged] {
    themeInfo->hide();
    selectionChanged();
  });
  if (this->services.connectChanges)
    this->services.connectChanges(*this);
}

void GeneralSettingsSection::syncControls() {
  const auto current = state();
  directory->setEnabled(canWrite());
  launchMode->setEnabled(canWrite());
  language->setEnabled(canWrite());
  theme->setEnabled(canWrite());
  importTheme->setEnabled(canWrite());
  addExisting->setEnabled(canWrite());
  newDirectory->setEnabled(canWrite());
  retry->setEnabled(!current.busy);
  submit->setEnabled(canWrite() && (firstSetup || current.dirty) &&
                     current.error != Error::Validation);
  discardButton->setEnabled(!current.busy && (firstSetup || current.dirty));
}

void GeneralSettingsSection::showEvent(QShowEvent *event) {
  SettingsSection::showEvent(event);
  // 容器不会向有草稿的页面发送 refreshRequested。
  if (state().dirty)
    contextChanged();
}

void GeneralSettingsSection::contextChanged() {
  if (state().busy)
    return;
  if (!state().dirty)
    return load();
  updateDirectories(directory->currentText());
  updateForm();
}

void GeneralSettingsSection::load() {
  savedDirectory = context.settings.defaultDirectory;
  savedMode = context.settings.defaultLaunchMode;
  savedLanguage = context.settings.language;
  savedTheme = context.settings.theme;
  loadThemes(savedTheme);
  firstSetup = context.requireInit;
  explicitlySelected = false;
  initialText = QDir::toNativeSeparators(context.initialGameDirectory());
  saveError.clear();
  updateDirectories(initialText);
  {
    const QSignalBlocker block(launchMode);
    launchMode->setCurrentIndex(launchMode->findData(savedMode));
    const QSignalBlocker blockLanguage(language);
    language->setCurrentIndex(language->findData(savedLanguage));
  }
  rememberTarget();
  welcome->setVisible(firstSetup);
  deferHint->setVisible(firstSetup);
  setupOptions->setVisible(firstSetup);
  preferencesPanel->setVisible(!firstSetup || setupOptions->isChecked());
  // SaveMode 在构造时确定。首次完成后缓存的 Managed 页继续提供应用和取消。
  const bool ownActions = firstSetup || saveMode() == SaveMode::Managed;
  submit->setVisible(ownActions);
  discardButton->setVisible(ownActions);
  submit->setText(firstSetup ? tr("完成设置") : tr("应用"));
  discardButton->setText(firstSetup ? tr("稍后设置") : tr("取消更改"));
  updateForm();
  syncControls();
}

void GeneralSettingsSection::updateDirectories(const QString &text) {
  auto *edit = directory->lineEdit();
  const QSignalBlocker block(directory);
  const QSignalBlocker blockEdit(edit);
  const bool keepCursor = text == edit->text();
  const int cursor = edit->cursorPosition();
  const int start = edit->selectionStart();
  const int length = edit->selectionLength();
  QSet<QString> seen;
  QStringList paths;
  for (const auto &root : std::as_const(context.minecraftDirs)) {
    const auto &dir = root.dotMinecraftDirectory;
    const auto path = dir.absolutePath();
    const auto key = dir.canonicalPath();
    if (!dir.isAbsolute() || !dir.exists() || key.isEmpty() ||
        seen.contains(key))
      continue;
    seen.insert(key);
    paths.append(path);
  }
  // 权限通知可能比目录变动频繁。未改动的列表无需重置编辑框的撤销记录。
  bool changed = paths.size() != directory->count();
  for (int i = 0; !changed && i < paths.size(); ++i)
    changed = directory->itemData(i).toString() != paths.at(i);
  if (changed) {
    directory->clear();
    for (const auto &path : std::as_const(paths))
      directory->addItem(QDir::toNativeSeparators(path), path);
  }
  if (!changed && keepCursor)
    return;
  directory->setCurrentIndex(directory->findText(text));
  directory->setEditText(text);
  if (keepCursor) {
    if (start >= 0)
      edit->setSelection(start, length);
    else
      edit->setCursorPosition(cursor);
  }
}

QString GeneralSettingsSection::directoryPath() const {
  const auto path =
      QDir::fromNativeSeparators(directory->currentText().trimmed());
  if (path.isEmpty() || !QDir::isAbsolutePath(path) || path.startsWith(':') ||
      path.contains(QChar::Null))
    return {};
  return QDir(path).absolutePath();
}

void GeneralSettingsSection::rememberTarget() {
  const auto path = directoryPath();
  targetIdentity = resolvedTarget(path);
  targetExisted = !path.isEmpty() && QFileInfo(path).isDir();
  targetRegistered = registeredMode(context, path).has_value();
}

void GeneralSettingsSection::directoryEdited(bool selected) {
  if (state().busy)
    return;
  explicitlySelected = selected;
  saveError.clear();
  rememberTarget();
  updateForm();
}

QString GeneralSettingsSection::validationError() const {
  if (context.settings.defaultDirectory != savedDirectory ||
      context.settings.language != savedLanguage ||
      context.settings.theme != savedTheme ||
      context.settings.defaultLaunchMode != savedMode ||
      firstSetup != context.requireInit ||
      (directory->currentText() == initialText &&
       QDir::toNativeSeparators(context.initialGameDirectory()) != initialText))
    return tr(
        "常规设置已在其他位置更改。请先放弃本页改动，再根据最新设置重新编辑。");
  const auto path = directoryPath();
  if (path.isEmpty())
    return tr("请填写游戏目录的完整路径。");
  const QFileInfo info(path);
  if ((info.exists() || info.isSymLink()) && !info.isDir())
    return tr("该路径无法用作游戏目录。请选择其他文件夹，或输入新目录的完整路径。");
  if ((!targetIdentity.isEmpty() && targetIdentity != resolvedTarget(path)) ||
      (targetExisted && !info.isDir()) ||
      (targetRegistered && (!info.isDir() || !registeredMode(context, path))))
    return tr("所选游戏目录已移除或指向其他位置。请检查目录后重新选择。");
  if (!LaunchModes::parse(launchMode->currentData().toString()))
    return tr("请选择新目录的运行方式。");
  return {};
}

bool GeneralSettingsSection::permitted() const {
  return services.refreshHome && services.canSave && services.canSave() &&
         context.requireInit == !context.settings.initialized;
}

void GeneralSettingsSection::updateForm() {
  const auto modeHint = launchMode->currentData(Qt::ToolTipRole).toString();
  launchModeHint->setText(modeHint);
  launchModeHint->setVisible(!modeHint.isEmpty());
  launchMode->setAccessibleDescription(modeHint);
  const auto path = directoryPath();
  const auto known = registeredMode(context, path);
  if (known) {
    const auto index = launchMode->findData(*known);
    directoryInfo->setText(index < 0 ? tr("可在首页的「启动设置」中更改此目录的运行方式。")
                                     : tr("此目录使用「%1」。要更改，请在首页打开「启动设置」。")
                                           .arg(launchMode->itemText(index)));
  } else if (firstSetup && directory->currentText() == initialText) {
    directoryInfo->setText(tr("可以保留默认位置，也可以选择已有的 .minecraft。保存时会创建缺少的目录。"));
  } else if (!path.isEmpty() && QDir(path).exists()) {
    directoryInfo->setText(tr("保存后将此目录设为默认游戏目录。"));
  } else {
    directoryInfo->setText(
        tr("保存时将创建此目录。"));
  }
  // 已有配置可能只保存了默认路径。主动添加同一路径也要允许登记。
  const bool dirty =
      directory->currentText() != initialText ||
      launchMode->currentData().toString() != savedMode ||
      language->currentData().toString() != savedLanguage ||
      theme->currentData().toString() != savedTheme ||
      (explicitlySelected && (!known || path != savedDirectory)) ||
      !saveError.isEmpty();
  State next{.writable = permitted(), .dirty = dirty};
  QStringList hints;
  if (context.requireInit == context.settings.initialized) {
    next.error = Error::Load;
    hints << tr("首次设置的完成状态已更改。请重新打开启动器，确认是否还需设置。");
  } else {
    if (!services.refreshHome || !services.canSave)
      hints << tr("常规设置暂时只读，请重新检查。");
    else if (!next.writable)
      hints << tr(
          "暂时不能保存。请等待游戏、安装、账号操作或修复结束后重新检查。");
    if (const auto error = validationError(); !error.isEmpty()) {
      next.error = Error::Validation;
      hints << error;
    } else if (!saveError.isEmpty()) {
      next.error = Error::Save;
      hints << saveError;
    }
  }
  message->setText(hints.join('\n'));
  directoryInfo->setVisible(hints.isEmpty());
  message->setVisible(!hints.isEmpty());
  retry->setVisible(!next.writable ||
                    (next.error == Error::Validation && !path.isEmpty() &&
                     launchMode->currentIndex() >= 0));
  setState(next);
}

void GeneralSettingsSection::loadThemes(const QString &selection) {
  const QSignalBlocker block(theme);
  theme->clear();
  theme->addItem(tr("默认主题"), QString{});
  for (const auto &name : LauncherTheme::installed(context.launcherProfileDir))
    theme->addItem(name, name);
  if (theme->findData(selection) < 0)
    theme->addItem(tr("不可用的主题"), selection);
  theme->setCurrentIndex(theme->findData(selection));
  themeInfo->setText(tr("无法加载所选主题，当前使用默认主题。请选择其他主题或保存默认主题。"));
  themeInfo->setVisible(!LauncherTheme::style(context.launcherProfileDir, selection));
}

void GeneralSettingsSection::browseTheme() {
  if (!canWrite() || !permitted())
    return updateForm();
  auto *picker = new QFileDialog(this, tr("导入主题"), {},
                                 tr("主题文件 (*.qss *.zip)"));
  picker->setFileMode(QFileDialog::ExistingFile);
  picker->setAttribute(Qt::WA_DeleteOnClose);
  connect(picker, &QFileDialog::fileSelected, this, [this](const QString &path) {
    if (!canWrite() || !permitted())
      return updateForm();
    auto result = LauncherTheme::install(context.launcherProfileDir, path);
    if (!result) {
      themeInfo->setText(result.error());
      themeInfo->show();
      return;
    }
    loadThemes(*result);
    saveError.clear();
    updateForm();
  });
  picker->open();
}

void GeneralSettingsSection::browse(bool create) {
  if (!canWrite())
    return;
  if (!permitted())
    return updateForm();
  const auto path = directoryPath();
  auto *picker = new QFileDialog(
      this, create ? tr("选择新游戏目录的存放位置") : tr("选择已有游戏目录"),
      !path.isEmpty() && QDir(path).exists() ? path : QDir::homePath());
  picker->setFileMode(QFileDialog::Directory);
  picker->setOption(QFileDialog::ShowDirsOnly);
  picker->setAttribute(Qt::WA_DeleteOnClose);
  connect(picker, &QFileDialog::fileSelected, this,
          [this, create](const QString &selected) {
            if (selected.isEmpty() || !canWrite())
              return;
            if (!permitted())
              return updateForm();
            const auto name = QStringLiteral(".minecraft");
            const auto path = create ? QDir(selected).filePath(name) : selected;
            {
              const QSignalBlocker block(directory);
              directory->setEditText(QDir::toNativeSeparators(path));
            }
            directoryEdited(true);
            directory->setFocus();
            if (create)
              directory->lineEdit()->setSelection(path.size() - name.size(),
                                                  name.size());
          });
  picker->open();
}

void GeneralSettingsSection::save(bool finishSetup) {
  if (!canWrite() || firstSetup != finishSetup ||
      (!finishSetup && !state().dirty))
    return;
  updateForm();
  if (!canWrite() || state().error == Error::Validation)
    return;
  setState({.writable = true, .dirty = true, .busy = true});
  // stateChanged 可同步触发权限、目录或共享配置变动。
  if (!permitted() || !validationError().isEmpty())
    return updateForm();
  const auto path = directoryPath();
  const auto mode = launchMode->currentData().toString();
  const auto selectedTheme = theme->currentData().toString();
  const auto style = LauncherTheme::style(context.launcherProfileDir, selectedTheme);
  if (!style && selectedTheme != savedTheme) {
    saveError = style.error();
    return updateForm();
  }
  try {
    auto root = DotMinecraft::create(QDir(path), context);
    if (!permitted() || !validationError().isEmpty())
      return updateForm();
    // 保存失败时，重试也需确认刚创建的目标没有被替换。
    targetIdentity = root.dotMinecraftDirectory.canonicalPath();
    targetExisted = true;
    // 只合并本页拥有的字段。目录自身的运行方式优先于新目录默认值。
    auto candidate = context.settings;
    candidate.defaultDirectory = path;
    candidate.theme = selectedTheme;
    candidate.language = language->currentData().toString();
    candidate.defaultLaunchMode = mode;
    root.launchMode = registeredMode(context, path).value_or(mode);
    if (auto result = context.saveLauncherSetup(std::move(candidate),
                                                context.jvmList, root);
        !result) {
      saveError =
          result.error().contains(ConfigWriteBatch::restoreFailurePrefix())
              ? tr("保存失败，部分原配置未能恢复。请先检查启动器配置文件。")
              : tr("启动器设置保存失败。请检查配置文件和写入权限后重试。已创建"
                   "的游戏目录会保留。");
      return updateForm();
    }
  } catch (const std::exception &) {
    saveError = tr("无法创建游戏目录。请检查路径、子目录和写入权限后重试。");
    return updateForm();
  }
  if (selectedTheme != savedTheme) {
    if (auto *host = dynamic_cast<MainWindow *>(window()))
      host->setThemeStyle(*style);
  }
  load();
  services.refreshHome();
  if (finishSetup && services.setupCompleted)
    services.setupCompleted();
}

void GeneralSettingsSection::discard(bool deferSetup) {
  if (state().busy)
    return;
  load();
  if (deferSetup && firstSetup && services.setupDeferred)
    services.setupDeferred();
}
