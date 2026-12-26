#include "Gui/MirrorSettingsSection.hpp"
#include "AppContext/ConfigManager.hpp"
#include "Download/MirrorRanker.hpp"
#include "ModSource/CurseForgeSource.hpp"
#include <QApplication>
#include <QBoxLayout>
#include <QCheckBox>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyle>
#include <QTabBar>

using namespace zml::sources;

namespace {
struct Preference {
  QString service;
  QStringList order;
  QStringList enabled;
  static void configureConfig(ArrayConfigManager<Preference> &manager) {
    manager.requireObjectEntries();
    manager.bind("service", &Preference::service);
    manager.bind("order", &Preference::order);
    manager.bind("enabled", &Preference::enabled);
  }
};

QLabel *label(QWidget *parent, const QString &text = {}, bool heading = false) {
  auto *result = new QLabel(text, parent);
  result->setTextFormat(Qt::PlainText);
  result->setWordWrap(true);
  if (heading) {
    auto font = result->font();
    font.setWeight(QFont::DemiBold);
    result->setFont(font);
  }
  return result;
}
} // namespace

struct MirrorSettingsSection::Preferences {
  QString path;
  QString policyPath;
  bool automatic = true;
  QList<Preference> entries;
  MirrorRanker ranker;

  explicit Preferences(const QDir &profile)
      : path(profile.filePath("mirrorSources.json")),
        policyPath(profile.filePath("mirrorPolicy.json")) {
    KVConfigManager policy(policyPath);
    policy.bind("autoRankOnStartup", automatic);
    policy.read();
    QList<Preference> saved;
    ArrayConfigManager<Preference> manager(path, saved);
    const bool hasConfig = QFile::exists(path);
    if (hasConfig)
      manager.read();
    for (const auto &service : services) {
      Preference entry{service.id, {"official", service.mirror}, {"official"}};
      if (!hasConfig)
        entry.enabled = entry.order;
      for (const auto &item : std::as_const(saved)) {
        if (item.service != entry.service || item.order.size() != 2 ||
            !item.order.contains("official") ||
            !item.order.contains(service.mirror))
          continue;
        QStringList enabled;
        for (const auto &id : item.order)
          if (item.enabled.contains(id))
            enabled.append(id);
        if (!enabled.isEmpty())
          entry = {service.id, item.order, enabled};
        break;
      }
      Routes::setEnabled(service.platform, entry.enabled);
      entries.append(entry);
    }
    if (automatic)
      ranker.start();
  }

  bool saveAutoRank(bool enabled) {
    KVConfigManager policy(policyPath);
    policy.bind("autoRankOnStartup", enabled);
    ConfigWriteBatch batch;
    if (!policy.stage(batch) || !batch.commit())
      return false;
    automatic = enabled;
    if (automatic)
      ranker.start();
    else
      ranker.reset();
    return true;
  }

  bool save(int index, Preference entry) {
    auto candidate = entries;
    candidate[index] = entry;
    ArrayConfigManager<Preference> manager(path, candidate);
    ConfigWriteBatch batch;
    if (!manager.stage(batch) || !batch.commit())
      return false;
    entries = std::move(candidate);
    ranker.discard(services[index].platform);
    Routes::setEnabled(services[index].platform, entry.enabled);
    return true;
  }
};

SettingsPage::Page MirrorSettingsSection::page(const QDir &profile,
                                               WriteAccess access, Bind bind) {
  return {
      "mirrors", tr("镜像源"),
      QApplication::style()->standardIcon(QStyle::SP_FileDialogDetailedView),
      45,
      [prefs = std::make_shared<Preferences>(profile),
       access = std::move(access), bind = std::move(bind)](QWidget *parent) {
        auto *section = new MirrorSettingsSection(prefs, access, parent);
        if (bind)
          bind(*section);
        return section;
      }};
}

MirrorSettingsSection::MirrorSettingsSection(std::shared_ptr<Preferences> prefs,
                                             WriteAccess access,
                                             QWidget *parent)
    : SettingsSection(SaveMode::Managed, parent), preferences(std::move(prefs)),
      mayWrite(std::move(access)) {
  setObjectName("mirrorSettingsSection");
  auto *column = new QVBoxLayout(this);
  column->setContentsMargins(2, 4, 6, 4);
  column->setSpacing(10);
  autoRank = new QCheckBox(tr("启动时按延迟自动排序"), this);
  autoRank->setObjectName("mirrorAutoRank");
  autoRank->setChecked(preferences->automatic);
  column->addWidget(autoRank);
  column->addWidget(label(this, tr("每个服务优先使用延迟较低的已勾选源。关闭后恢复手动顺序。")));
  tabs = new QTabBar(this);
  tabs->setObjectName("mirrorServices");
  tabs->setAccessibleName(tr("下载服务"));
  tabs->setStyleSheet(
      "QTabBar#mirrorServices::tab { padding: 8px; margin-right: 1px; }");
  tabs->setExpanding(false);
  tabs->setUsesScrollButtons(true);
  tabs->setElideMode(Qt::ElideNone);
  tabs->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  for (const auto &service : services) {
    QString title;
    switch (service.platform) {
    case Platform::Minecraft:
      title = "Minecraft";
      break;
    case Platform::Assets:
      title = tr("游戏资源");
      break;
    case Platform::Libraries:
      title = tr("依赖库");
      break;
    case Platform::Forge:
      title = "Forge";
      break;
    case Platform::NeoForge:
      title = "NeoForge";
      break;
    case Platform::Fabric:
      title = "Fabric";
      break;
    case Platform::Quilt:
      title = "Quilt";
      break;
    case Platform::Modrinth:
      title = "Modrinth";
      break;
    case Platform::CurseForge:
      title = "CurseForge";
      break;
    }
    tabs->setTabData(tabs->addTab(title), service.id);
  }
  column->addWidget(tabs);
  scope = label(this, {}, true);
  column->addWidget(scope);
  column->addWidget(label(
      this,
      tr("按列表顺序尝试已勾选的源。手动调整会自动保存，本次运行以调整后的顺序为准。")));
  sources = new QListWidget(this);
  sources->setObjectName("mirrorPriority");
  sources->setAccessibleName(tr("下载源优先顺序"));
  sources->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  column->addWidget(sources);
  auto *actions = new QHBoxLayout;
  up = new QPushButton(tr("上移"), this);
  up->setObjectName("mirrorUp");
  down = new QPushButton(tr("下移"), this);
  down->setObjectName("mirrorDown");
  actions->addWidget(up);
  actions->addWidget(down);
  actions->addStretch();
  column->addLayout(actions);
  notice = label(this);
  notice->setObjectName("mirrorNotice");
  column->addWidget(notice);
  keyForm = new QWidget(this);
  auto *form = new QVBoxLayout(keyForm);
  form->setContentsMargins(0, 6, 0, 0);
  addKeyForm(form);
  column->addWidget(keyForm);
  column->addStretch();

  connect(autoRank, &QCheckBox::toggled, this, &MirrorSettingsSection::setAutoRank);
  connect(&preferences->ranker, &MirrorRanker::ranked, this, [this](Platform platform) {
    if (services[tabs->currentIndex()].platform == platform)
      refreshSources(sources->currentIndex().data(Qt::UserRole).toString());
  });
  connect(tabs, &QTabBar::currentChanged, this, [this] { showService(); });
  connect(up, &QPushButton::clicked, this, [this] { moveSource(-1); });
  connect(down, &QPushButton::clicked, this, [this] { moveSource(1); });
  connect(sources, &QListWidget::currentRowChanged, this,
          &MirrorSettingsSection::updateControls);
  connect(sources, &QListWidget::itemChanged, this,
          [this](QListWidgetItem *item) {
            sources->setCurrentItem(item);
            saveOrder(false);
          });
  connect(this, &SettingsSection::refreshRequested, this,
          &MirrorSettingsSection::refreshAvailability);
  connect(this, &SettingsSection::stateChanged, this,
          &MirrorSettingsSection::updateControls);
  showService();
}

void MirrorSettingsSection::selectService(const QString &id) {
  for (int i = 0; i < tabs->count(); ++i)
    if (tabs->tabData(i).toString() == id)
      tabs->setCurrentIndex(i);
}

void MirrorSettingsSection::showService(const QString &selection) {
  const auto index = tabs->currentIndex();
  const auto platform = services[index].platform;
  QString description;
  switch (platform) {
  case Platform::Minecraft:
    description = tr("版本清单、版本文件、客户端与资源索引");
    break;
  case Platform::Assets:
    description = tr("游戏音效、语言等资源文件");
    break;
  case Platform::Libraries:
    description = tr("Minecraft 官方依赖库");
    break;
  case Platform::Forge:
    description = tr("Forge 安装包和依赖，版本列表来自官网");
    break;
  case Platform::NeoForge:
    description = tr("NeoForge 版本列表、安装包和依赖");
    break;
  case Platform::Fabric:
  case Platform::Quilt:
    description =
        tr("%1 版本列表、加载器和依赖").arg(tabs->tabText(index));
    break;
  case Platform::Modrinth:
    description = tr("Modrinth 查询、图标与文件下载");
    break;
  case Platform::CurseForge:
    description = tr("CurseForge 搜索和下载");
    break;
  }
  scope->setText(description);
  refreshSources(selection);
  notice->setText(
      platform == Platform::CurseForge
          ? tr("查询 CurseForge 官方源需要 API 密钥。使用 MCIM 无需密钥。")
          : tr("请只启用可信的镜像源。"));
  refreshAvailability();
}

void MirrorSettingsSection::refreshSources(const QString &selection) {
  const auto index = tabs->currentIndex();
  const auto &entry = preferences->entries.at(index);
  const auto platform = services[index].platform;
  const auto &ranker = preferences->ranker;
  const auto order = ranker.tracks(platform) ? Routes::enabled(platform) : entry.order;
  const QSignalBlocker blocker(sources);
  int position = 0;
  for (const auto &id : order) {
    auto name =
        id == "official" ? tr("官方源")
        : id == "mcim"
            ? QStringLiteral("MCIM   ·   ") + mcimHost
            : QStringLiteral("BMCLAPI   ·   ") + bmclHost;
    if (ranker.tracks(platform)) {
      const auto ms = ranker.latency(platform, id);
      const auto latency = !ms ? tr("测速中…") : *ms < 0 ? tr("测速失败") : tr("%1 ms").arg(*ms);
      name += QStringLiteral("   ·   ") + latency;
    }
    auto *item = sources->item(position++);
    if (!item)
      item = new QListWidgetItem(sources);
    item->setText(name);
    item->setToolTip(name);
    item->setData(Qt::UserRole, id);
    item->setCheckState(entry.enabled.contains(id) ? Qt::Checked
                                                   : Qt::Unchecked);
    item->setSizeHint({0, fontMetrics().height() + 22});
  }
  sources->ensurePolished();
  sources->setFixedHeight(sources->count() * sources->sizeHintForRow(0) +
                          2 * sources->frameWidth());
  sources->setCurrentRow(qMax(0, order.indexOf(selection)));
  updateControls();
}

void MirrorSettingsSection::setAutoRank(bool enabled) {
  if (!canWrite() || !mayWrite || !mayWrite() || !preferences->saveAutoRank(enabled)) {
    const QSignalBlocker block(autoRank);
    autoRank->setChecked(preferences->automatic);
    notice->setText(tr("无法保存自动排序设置，已恢复原设置。"));
    return;
  }
  showService(sources->currentIndex().data(Qt::UserRole).toString());
}

void MirrorSettingsSection::moveSource(int offset) {
  const int row = sources->currentRow();
  if (row < 0 || row + offset < 0 || row + offset >= sources->count())
    return;
  {
    const QSignalBlocker block(sources);
    sources->insertItem(row + offset, sources->takeItem(row));
    sources->setCurrentRow(row + offset);
  }
  saveOrder(true);
}

void MirrorSettingsSection::saveOrder(bool moved) {
  const int index = tabs->currentIndex();
  const auto selection = sources->currentIndex().data(Qt::UserRole).toString();
  Preference entry{services[index].id, {}, {}};
  for (int i = 0; i < sources->count(); ++i) {
    auto *item = sources->item(i);
    const auto id = item->data(Qt::UserRole).toString();
    entry.order.append(id);
    if (item->checkState() == Qt::Checked)
      entry.enabled.append(id);
  }
  // 仅勾选来源时，不能顺带把本轮测速顺序保存为手动顺序。
  if (!moved)
    entry.order = preferences->entries.at(index).order;
  if (entry.enabled.isEmpty() || !canWrite() || !mayWrite || !mayWrite() ||
      !preferences->save(index, entry)) {
    showService(selection);
    notice->setText(entry.enabled.isEmpty()
                        ? tr("请至少勾选一个下载源。")
                        : tr("保存失败，已恢复上次保存的顺序和启用状态。"));
    return;
  }
  showService(selection);
  emit sourceChanged(entry.service);
}

void MirrorSettingsSection::addKeyForm(QVBoxLayout *column) {
  auto *keyHeading = new QHBoxLayout;
  auto *keyLabel = label(keyForm, tr("CurseForge API 密钥"), true);
  keyHeading->addWidget(keyLabel, 1);
  clearKey = new QPushButton(tr("清除密钥"), keyForm);
  clearKey->setObjectName("downloadsClearKey");
  clearKey->setAccessibleName(tr("清除本次运行的 CurseForge 密钥"));
  keyHeading->addWidget(clearKey);
  column->addLayout(keyHeading);
  column->addWidget(label(keyForm, tr("请使用获授权的密钥。密钥仅本次运行有效，"
                                      "只发送给 api.curseforge.com。")));
  keyInput = new QLineEdit(keyForm);
  keyInput->setObjectName("downloadsSessionKey");
  keyInput->setAccessibleName(keyLabel->text());
  keyInput->setEchoMode(QLineEdit::Password);
  keyInput->setInputMethodHints(Qt::ImhHiddenText | Qt::ImhSensitiveData |
                                Qt::ImhNoPredictiveText |
                                Qt::ImhNoAutoUppercase);
  keyLabel->setBuddy(keyInput);
  column->addWidget(keyInput);
  auto *actions = new QHBoxLayout;
  useKey = new QPushButton(tr("仅本次使用"), keyForm);
  useKey->setObjectName("downloadsUseKey");
  discard = new QPushButton(tr("放弃输入"), keyForm);
  discard->setObjectName("downloadsDiscardKey");
  actions->addWidget(useKey);
  actions->addWidget(discard);
  actions->addStretch();
  column->addLayout(actions);
  keyStatus = label(keyForm);
  keyStatus->setObjectName("downloadsKeyStatus");
  column->addWidget(keyStatus);
  connect(keyInput, &QLineEdit::textChanged, this, [this] {
    keyError = Error::None;
    refreshAvailability();
  });
  connect(useKey, &QPushButton::clicked, this, [this] { submitKey(false); });
  connect(clearKey, &QPushButton::clicked, this, [this] { submitKey(true); });
  connect(discard, &QPushButton::clicked, this,
          &MirrorSettingsSection::discardKey);
}

void MirrorSettingsSection::showEvent(QShowEvent *event) {
  SettingsSection::showEvent(event);
  if (state().dirty)
    refreshAvailability();
}

void MirrorSettingsSection::externalSessionKeyChanged() {
  if (!keyInput->text().isEmpty())
    keyConflict = true;
  refreshAvailability();
}

void MirrorSettingsSection::refreshAvailability() {
  if (state().busy)
    return;
  const bool writable = mayWrite && mayWrite();
  const bool dirty = !keyInput->text().isEmpty();
  const bool configured = CurseForgeSource::configured();
  if (!dirty) {
    keyConfigured = configured;
    keyConflict = false;
  } else if (configured != keyConfigured) {
    keyConflict = true;
  }

  keyInput->setPlaceholderText(configured ? tr("输入新密钥可替换当前密钥")
                                          : tr("输入本次运行的密钥"));
  Error error = keyError;
  if (keyConflict) {
    keyStatus->setText(tr("本次使用的密钥已在其他位置更改。请点击「放弃输入」后重新填写。"));
    error = Error::Save;
  } else if (keyError == Error::Validation) {
    keyStatus->setText(
        tr("密钥长度应为 1–1024 个字符，只能包含英文字母、数字和半角标点符号，不能有空格或换行。"));
  } else if (keyError == Error::Save) {
    keyStatus->setText(tr("清除密钥失败，请重试。"));
  } else if (dirty) {
    keyStatus->setText(configured ? tr("点击「仅本次使用」将替换当前密钥。退出启动器后不保留密钥。")
                                  : tr("点击「仅本次使用」后，输入的密钥才会生效。"));
  } else {
    keyStatus->setText(configured ? tr("本次运行已设置密钥。")
                                  : tr("本次运行未设置密钥。"));
  }
  // 离开当前标签后仍允许用户处理未提交的密钥草稿。
  keyForm->setVisible(tabs->tabData(tabs->currentIndex()) == "curseforge" ||
                      dirty);
  setState({.writable = writable, .dirty = dirty, .error = error});
  updateControls();
}

void MirrorSettingsSection::updateControls() {
  const bool writable = canWrite();
  const bool dirty = state().dirty;
  autoRank->setEnabled(writable);
  sources->setEnabled(writable);
  const auto row = sources->currentRow();
  up->setEnabled(writable && row > 0);
  down->setEnabled(writable && row >= 0 && row + 1 < sources->count());
  keyInput->setEnabled(writable);
  useKey->setEnabled(writable && dirty && !keyConflict &&
                     keyError != Error::Validation);
  clearKey->setEnabled(writable && keyConfigured && !dirty);
  discard->setEnabled(dirty && !state().busy);
}

void MirrorSettingsSection::submitKey(bool clear) {
  if (!canWrite() || !mayWrite || !mayWrite() || keyConflict ||
      keyConfigured != CurseForgeSource::configured()) {
    refreshAvailability();
    return;
  }
  // 空输入不能隐式清除之前的会话密钥。只有显式清除才向服务传空值。
  if (clear) {
    if (!keyConfigured || !keyInput->text().isEmpty())
      return;
    if (!CurseForgeSource::setSessionKey({})) {
      keyError = Error::Save;
      refreshAvailability();
      return;
    }
  } else {
    if (keyInput->text().isEmpty())
      return;
    if (!CurseForgeSource::setSessionKey(keyInput->text().toUtf8())) {
      keyError = Error::Validation;
      refreshAvailability();
      return;
    }
  }
  discardKey();
  emit sourceChanged("curseforge");
}

void MirrorSettingsSection::discardKey() {
  if (state().busy)
    return;
  {
    const QSignalBlocker block(keyInput);
    keyInput->setText({}); // 同时清空撤销历史。
  }
  keyError = Error::None;
  refreshAvailability();
}
