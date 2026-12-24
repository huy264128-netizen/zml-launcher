#include "Gui/ResourceDownloadPage.hpp"
#include "AppContext/AppContext.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>

namespace {
QString releaseChannel(ModRelease::Channel channel) {
  switch (channel) {
  case ModRelease::Channel::Stable:
    return QObject::tr("稳定版");
  case ModRelease::Channel::Beta:
    return QStringLiteral("Beta");
  case ModRelease::Channel::Alpha:
    return QStringLiteral("Alpha");
  case ModRelease::Channel::Unknown:
    return QObject::tr("未知");
  }
  return {};
}
QString loaderDisplayName(const QString &loader) {
  if (loader == "fabric")
    return QStringLiteral("Fabric");
  if (loader == "quilt")
    return QStringLiteral("Quilt");
  if (loader == "neoforge")
    return QStringLiteral("NeoForge");
  if (loader == "forge")
    return QStringLiteral("Forge");
  return QObject::tr("原版");
}
} // namespace

ResourceDownloadPage::ResourceDownloadPage(
    AppContext &context, DownloadManager &downloads,
    std::function<void(DownloadTaskPtr)> taskAdded, QWidget *parent)
    : QWidget(parent), context(context), downloads(downloads),
      taskAdded(std::move(taskAdded)), controls(new QWidget(this)),
      status(new QLabel(this)), instancePicker(new QComboBox),
      instanceSummary(new QLabel(controls)), sourcePicker(new QComboBox),
      keyword(new QLineEdit), projects(new QListWidget),
      versions(new QComboBox), details(new QPlainTextEdit),
      moreProjects(new QPushButton(tr("更多项目"))),
      moreVersions(new QPushButton(tr("更多版本"))),
      installButton(new QPushButton(tr("安装到所选实例"))),
      confirmModDependencies(new QCheckBox(tr("安装前确认模组依赖"))) {
  auto *layout = new QVBoxLayout(this);
  layout->addWidget(controls, 1);
  layout->addWidget(status);
  status->setTextFormat(Qt::PlainText);
  auto *body = new QVBoxLayout(controls);

  auto *targetRow = new QHBoxLayout;
  auto *instanceLabel = new QLabel(tr("目标实例"), controls);
  instanceLabel->setBuddy(instancePicker);
  instancePicker->setObjectName("resourceInstancePicker");
  instancePicker->setAccessibleName(tr("目标实例"));
  auto *refreshInstancesButton = new QPushButton(tr("刷新实例"), controls);
  targetRow->addWidget(instanceLabel);
  targetRow->addWidget(instancePicker, 1);
  targetRow->addWidget(refreshInstancesButton);
  body->addLayout(targetRow);

  instanceSummary->setTextFormat(Qt::PlainText);
  instanceSummary->setWordWrap(true);
  body->addWidget(instanceSummary);

  auto *filters = new QHBoxLayout;
  auto *sourceLabel = new QLabel(tr("来源"), controls);
  sourceLabel->setBuddy(sourcePicker);
  sourcePicker->setObjectName("resourceSourcePicker");
  sourcePicker->setAccessibleName(tr("资源来源"));
  sourcePicker->addItem(QStringLiteral("Modrinth"), QStringLiteral("modrinth"));
  keyword->setPlaceholderText(tr("搜索模组，例如 Sodium"));
  auto *searchButton = new QPushButton(tr("搜索"));
  filters->addWidget(sourceLabel);
  filters->addWidget(sourcePicker);
  filters->addWidget(keyword, 1);
  filters->addWidget(searchButton);
  body->addLayout(filters);

  auto *panes = new QHBoxLayout;
  auto *left = new QVBoxLayout;
  auto *right = new QVBoxLayout;
  left->addWidget(projects, 1);
  left->addWidget(moreProjects);
  right->addWidget(versions);
  details->setReadOnly(true);
  details->setPlaceholderText(tr("选择项目查看版本、文件和直接依赖。"));
  right->addWidget(details, 1);
  right->addWidget(moreVersions);
  panes->addLayout(left, 1);
  panes->addLayout(right, 2);
  body->addLayout(panes, 1);
  auto *actions = new QHBoxLayout;
  actions->addWidget(confirmModDependencies);
  actions->addStretch();
  actions->addWidget(installButton);
  body->addLayout(actions);
  confirmModDependencies->setChecked(
      QSettings().value("mods/confirmModDependencies", true).toBool());
  connect(confirmModDependencies, &QCheckBox::toggled, this, [](bool checked) {
    QSettings().setValue("mods/confirmModDependencies", checked);
  });
  connect(installButton, &QPushButton::clicked, this,
          &ResourceDownloadPage::installSelected);
  connect(refreshInstancesButton, &QPushButton::clicked, this,
          &ResourceDownloadPage::reloadInstances);
  connect(instancePicker, &QComboBox::currentIndexChanged, this,
          [this](int) { onInstanceChanged(); });

  reloadInstances();
  setBusy(false);

  connect(sourcePicker, &QComboBox::currentIndexChanged, this,
          [this](int) { search(false); });
  connect(searchButton, &QPushButton::clicked, this, [this] { search(false); });
  connect(keyword, &QLineEdit::returnPressed, this, [this] { search(false); });
  connect(moreProjects, &QPushButton::clicked, this, [this] { search(true); });
  connect(moreVersions, &QPushButton::clicked, this,
          [this] { loadVersions(true); });
  connect(projects, &QListWidget::currentRowChanged, this, [this](int row) {
    if (row >= 0)
      loadVersions(false);
  });
  connect(versions, &QComboBox::currentIndexChanged, this,
          &ResourceDownloadPage::showVersion);
}

const ResourceDownloadPage::InstanceTarget *
ResourceDownloadPage::selectedInstance() const {
  const int idx = instancePicker->currentIndex();
  if (idx < 0 || idx >= instanceTargets.size())
    return nullptr;
  return &instanceTargets.at(idx);
}

bool ResourceDownloadPage::selectInstance(const QString &gameDirectory) {
  if (!controls->isEnabled())
    return false;
  reloadInstances();
  for (int i = 0; i < instanceTargets.size(); ++i) {
    if (instanceTargets.at(i).gameDir.absolutePath() == gameDirectory) {
      instancePicker->setCurrentIndex(i);
      keyword->setFocus();
      return true;
    }
  }
  return false;
}

void ResourceDownloadPage::reloadInstances() {
  if (!controls->isEnabled()) {
    pendingReload = true;
    return;
  }
  const auto *prev = selectedInstance();
  const QString previousDir = prev ? prev->gameDir.absolutePath() : QString{};
  const ModFilter previousFilter = prev ? prev->filter : ModFilter{};

  const QSignalBlocker blocker(instancePicker);
  instancePicker->clear();
  instanceTargets.clear();

  int preferredIndex = -1;
  int selectedByRootIndex = -1;
  int firstModdedIndex = -1;

  for (const auto &root : std::as_const(context.minecraftDirs)) {
    for (const auto &instance : root.instances) {
      const auto &spec = instance.usingVersion ? instance.usingVersion->spec
                                               : instance.requiredVersion;
      QString loader;
      if (!spec.fabricVersion.isEmpty())
        loader = QStringLiteral("fabric");
      else if (!spec.quiltVersion.isEmpty())
        loader = QStringLiteral("quilt");
      else if (!spec.neoforgeVersion.isEmpty())
        loader = QStringLiteral("neoforge");
      else if (!spec.forgeVersion.isEmpty())
        loader = QStringLiteral("forge");

      const QString mcVersion = spec.minecraftVersion;
      const int idx = static_cast<int>(instanceTargets.size());
      instanceTargets.append({root,
                              instance.directory,
                              instance.name(),
                              {mcVersion, loader},
                              instance.mods});

      const QString versionPart =
          mcVersion.isEmpty() ? tr("未指定版本") : mcVersion;
      instancePicker->addItem(tr("%1 · %2 · %3")
                                  .arg(instance.name(), versionPart,
                                       loaderDisplayName(loader)));

      if (!previousDir.isEmpty() &&
          instance.directory.absolutePath() == previousDir)
        preferredIndex = idx;
      if (selectedByRootIndex < 0 && !root.selectedInstance.isEmpty() &&
          instance.name() == root.selectedInstance)
        selectedByRootIndex = idx;
      if (firstModdedIndex < 0 && !loader.isEmpty())
        firstModdedIndex = idx;
    }
  }

  if (instanceTargets.isEmpty()) {
    instancePicker->addItem(tr("暂无可用实例"));
    instancePicker->setEnabled(false);
  } else {
    instancePicker->setEnabled(true);
    int targetIdx = preferredIndex;
    if (targetIdx < 0)
      targetIdx = selectedByRootIndex;
    if (targetIdx < 0)
      targetIdx = firstModdedIndex;
    if (targetIdx < 0)
      targetIdx = 0;
    instancePicker->setCurrentIndex(targetIdx);
  }

  updateInstanceInfo();
  const auto *current = selectedInstance();
  const bool filterChanged =
      !current || current->filter.minecraftVersion != previousFilter.minecraftVersion ||
      current->filter.loader != previousFilter.loader;
  if (filterChanged && (!projectResults.isEmpty() || !releaseResults.isEmpty())) {
    projectCursor.clear();
    releaseCursor.clear();
    projectResults.clear();
    releaseResults.clear();
    projects->clear();
    versions->clear();
    details->clear();
  }
  setBusy(false);
}

void ResourceDownloadPage::updateInstanceInfo() {
  const auto *target = selectedInstance();
  if (!target) {
    instanceSummary->setText(
        tr("请先在「实例管理」中创建并配置实例，再按实例搜索和安装模组。"));
    return;
  }
  const QString modsPath = target->gameDir.filePath(QStringLiteral("mods"));
  const QString mcVersion = target->filter.minecraftVersion.isEmpty()
                                ? tr("未指定")
                                : target->filter.minecraftVersion;
  if (target->filter.loader.isEmpty()) {
    instanceSummary->setText(
        tr("筛选：Minecraft %1 · 原版（未配置模组加载器，无法安装模组） · 目录：%2")
            .arg(mcVersion, modsPath));
  } else {
    instanceSummary->setText(
        tr("筛选：Minecraft %1 · %2 · 安装目录：%3")
            .arg(mcVersion, loaderDisplayName(target->filter.loader), modsPath));
  }
}

void ResourceDownloadPage::onInstanceChanged() {
  updateInstanceInfo();
  const bool hadResults = !projectResults.isEmpty() || !releaseResults.isEmpty();
  projectCursor.clear();
  releaseCursor.clear();
  projectResults.clear();
  releaseResults.clear();
  projects->clear();
  versions->clear();
  details->clear();
  setBusy(false);
  if (hadResults && selectedInstance())
    search(false);
}

void ResourceDownloadPage::setBusy(bool busy) {
  controls->setEnabled(!busy);
  if (!busy && pendingReload) {
    pendingReload = false;
    reloadInstances();
    return;
  }
  instancePicker->setEnabled(!instanceTargets.isEmpty());
  moreProjects->setEnabled(!projectCursor.isEmpty());
  moreVersions->setEnabled(!releaseCursor.isEmpty());
  const auto *target = selectedInstance();
  installButton->setEnabled(versions->currentIndex() >= 0 && target &&
                            !target->filter.loader.isEmpty());
}

void ResourceDownloadPage::search(bool nextPage) {
  auto *source = sources.value(sourcePicker->currentData().toString());
  if (!source)
    return;
  const auto *target = selectedInstance();
  if (!target) {
    status->setText(tr("请先在「实例管理」中创建实例。"));
    return;
  }
  if (!nextPage) {
    currentSearch = {keyword->text().trimmed(), target->filter, {}};
    projectCursor.clear();
    releaseCursor.clear();
    projectResults.clear();
    releaseResults.clear();
    projects->clear();
    versions->clear();
    details->clear();
  }
  auto request = currentSearch;
  request.cursor = projectCursor;
  setBusy(true);
  status->setText(tr("正在搜索 %1…").arg(sourcePicker->currentText()));
  (void)source->search(std::move(request))
      .then(this, [this](std::expected<ModSearchPage, ModSourceError> result) {
        if (result) {
          for (const auto &project : result->projects) {
            projectResults.append(project);
            auto *item = new QListWidgetItem(project.name, projects);
            item->setToolTip(project.summary);
          }
          projectCursor = result->nextCursor;
          status->setText(
              projectResults.isEmpty()
                  ? tr("没有匹配的模组。")
                  : tr("已加载 %1 个项目").arg(projectResults.size()));
        } else {
          status->setText(result.error().message);
        }
        setBusy(false);
      });
}

void ResourceDownloadPage::loadVersions(bool nextPage) {
  const auto row = projects->currentRow();
  if (row < 0 || row >= projectResults.size())
    return;
  auto *source = sources.value(projectResults.at(row).ref.sourceId);
  if (!source)
    return;
  if (!nextPage) {
    releaseCursor.clear();
    releaseResults.clear();
    versions->clear();
    details->clear();
  }
  setBusy(true);
  status->setText(tr("正在查询版本…"));
  (void)source
      ->getModInfo(
          {projectResults.at(row).ref, currentSearch.filter, releaseCursor})
      .then(this, [this](std::expected<ModInfo, ModSourceError> result) {
        if (result) {
          {
            const QSignalBlocker blocker(versions);
            for (const auto &version : result->releases) {
              releaseResults.append(version);
              versions->addItem(tr("%1 · %2 · %3")
                                    .arg(version.version,
                                         version.loaders.join(", "),
                                         releaseChannel(version.channel)));
            }
          }
          releaseCursor = result->nextCursor;
          showVersion(versions->currentIndex());
          status->setText(
              releaseResults.isEmpty()
                  ? tr("此项目没有符合筛选条件的版本。")
                  : tr("已加载 %1 个版本").arg(releaseResults.size()));
        } else {
          status->setText(result.error().message);
        }
        setBusy(false);
      });
}

void ResourceDownloadPage::showVersion(int row) {
  if (row < 0 || row >= releaseResults.size())
    return;
  const auto &release = releaseResults.at(row);
  const auto *target = selectedInstance();
  installButton->setEnabled(target && !target->filter.loader.isEmpty());
  QStringList lines;
  lines << tr("Minecraft：%1").arg(release.minecraftVersions.join(", "))
        << tr("发布渠道：%1").arg(releaseChannel(release.channel))
        << tr("发布 ID：%1").arg(release.releaseId) << QString{} << tr("文件");
  for (const auto &file : release.files) {
    lines << (file.primary ? tr("%1（主文件）").arg(file.fileName)
                           : file.fileName);
    for (const auto &url : file.urls)
      lines << url.toString();
    if (file.hashes.contains("sha512"))
      lines << QStringLiteral("SHA-512: ") + file.hashes.value("sha512");
  }

  lines << QString{} << tr("直接依赖");
  if (!release.dependencies)
    lines << tr("来源未提供依赖信息。");
  else if (release.dependencies->isEmpty())
    lines << tr("无");
  else {
    for (const auto &dep : *release.dependencies) {
      QString kind;
      switch (dep.kind) {
      case ModDependency::Kind::Required:
        kind = tr("必需");
        break;
      case ModDependency::Kind::Optional:
        kind = tr("可选");
        break;
      case ModDependency::Kind::Incompatible:
        kind = tr("不兼容");
        break;
      case ModDependency::Kind::Embedded:
        kind = tr("内嵌");
        break;
      case ModDependency::Kind::Unknown:
        kind = tr("未知");
        break;
      }
      QString target = dep.fileName;
      if (dep.target) {
        target =
            dependencyNames.value(dep.target->projectId, dep.target->projectId);
        if (!dep.target->releaseId.isEmpty()) {
          if (!target.isEmpty())
            target += QStringLiteral(" / ");
          target += dep.target->releaseId;
        }
      }
      lines << tr("%1 · %2").arg(kind,
                                 target.isEmpty() ? tr("未知目标") : target);
    }
  }
  details->setPlainText(lines.join('\n'));
  requestDependencyNames(release);
}

void ResourceDownloadPage::requestDependencyNames(const ModRelease &release) {
  if (!release.dependencies ||
      sourcePicker->currentData().toString() != "modrinth")
    return;
  QStringList ids;
  for (const auto &dep : *release.dependencies) {
    if (dep.target && !dep.target->projectId.isEmpty() &&
        !requestedNames.contains(dep.target->projectId)) {
      ids.append(dep.target->projectId);
      requestedNames.insert(dep.target->projectId);
    }
  }
  if (ids.isEmpty())
    return;
  (void)modrinth.projectNames(ids).then(
      this,
      [this](std::expected<QHash<QString, QString>, ModSourceError> result) {
        if (result) {
          for (auto it = result->cbegin(); it != result->cend(); ++it)
            dependencyNames.insert(it.key(), it.value());
          showVersion(versions->currentIndex());
        }
      });
}

void ResourceDownloadPage::installSelected() {
  const auto project = projects->currentRow();
  const auto version = versions->currentIndex();
  if (project < 0 || version < 0)
    return;
  const auto *target = selectedInstance();
  if (!target) {
    status->setText(tr("请先选择目标实例。"));
    return;
  }
  if (target->filter.loader.isEmpty()) {
    status->setText(tr("所选实例未配置模组加载器，无法安装模组。"));
    return;
  }
  const auto &release = releaseResults.at(version);
  if ((!target->filter.minecraftVersion.isEmpty() &&
       !release.minecraftVersions.contains(target->filter.minecraftVersion)) ||
      !release.loaders.contains(target->filter.loader)) {
    status->setText(tr("所选版本与当前实例不兼容。"));
    return;
  }
  auto reservation = InstanceModLock::acquire(target->gameDir);
  if (!reservation) {
    status->setText(reservation.error());
    return;
  }
  auto destination = *target;
  auto ref = projectResults.at(project).ref;
  ref.releaseId = release.releaseId;
  destination.root.modHashIndex.rebuild();
  destination.mods.rebuild();
  resolveForInstance(
      ref, destination.filter, QDir(destination.gameDir.filePath("mods")),
      destination.root.modLibrary(), destination.root.modHashIndex,
      destination.mods, std::move(*reservation));
}

void ResourceDownloadPage::resolveForInstance(
    const ModRef &ref, const ModFilter &filter, const QDir &target,
    ModLibrary library, ModHashIndex index, InstanceModIndex instanceMods,
    InstanceModLock::Ptr reservation, QSet<QString> optional, bool confirmed) {
  setBusy(true);
  status->setText(tr("正在解算模组依赖…"));
  (void)QtConcurrent::run([ref, filter, target, index, instanceMods, optional] {
    if (const auto error = instanceMods.error(); !error.isEmpty()) {
      ModInstallPlan plan;
      plan.unresolved.append(error);
      return plan;
    }
    ModrinthSource workerSource;
    const auto lookup = [&workerSource](ModInfoQuery query) {
      using Result = std::expected<ModInfo, ModSourceError>;
      QFutureWatcher<Result> watcher;
      QEventLoop loop;
      QObject::connect(&watcher, &QFutureWatcher<Result>::finished, &loop,
                       &QEventLoop::quit);
      watcher.setFuture(workerSource.getModInfo(std::move(query)));
      if (!watcher.isFinished())
        loop.exec();
      return watcher.result();
    };
    return resolveMods(ref, filter, target, index, optional, lookup,
                       instanceMods);
  })
      .then(this, [this, ref, filter, target, library, index, instanceMods,
                   optional, confirmed, reservation](ModInstallPlan plan) {
        if (!plan.unresolved.isEmpty()) {
          status->setText(tr("模组依赖未解，安装未开始。"));
          details->setPlainText(plan.unresolved.join('\n'));
          setBusy(false);
          return;
        }
        if (plan.files.isEmpty() && plan.optionalProjects.isEmpty()) {
          QStringList notes;
          for (const auto &entry : plan.skipped) {
            notes.append(tr("%1 · %2（已有版本：%3 · %4）")
                             .arg(entry.title, entry.reason,
                                  entry.existingVersion,
                                  entry.existingFileName));
          }
          status->setText(tr("实例中已存在兼容模组，无需下载。"));
          if (!notes.isEmpty())
            details->setPlainText(notes.join('\n'));
          setBusy(false);
          return;
        }
        const bool changesDisabled =
            std::ranges::any_of(plan.files, [](const auto &entry) {
              return entry.enable || !entry.disabledAlternative.isEmpty();
            });
        const bool needsDialog =
            changesDisabled ||
            (!confirmed && confirmModDependencies->isChecked() &&
             (plan.files.size() > 1 || !plan.optionalProjects.isEmpty() ||
              !plan.removals.isEmpty() || !plan.skipped.isEmpty()));
        if (needsDialog) {
          QDialog dialog(this);
          dialog.setWindowTitle(tr("确认模组依赖与变更"));
          dialog.resize(640, 470);
          auto *layout = new QVBoxLayout(&dialog);
          if (!plan.files.isEmpty()) {
            layout->addWidget(new QLabel(tr("将执行以下操作"), &dialog));
            auto *required = new QListWidget(&dialog);
            for (const auto &entry : plan.files) {
              if (entry.enable) {
                required->addItem(
                    tr("启用已有文件 · %1 · %2（无需下载）")
                        .arg(entry.title, entry.enable->fileName));
                continue;
              }
              QString text = tr("安装 · %1").arg(entry.title);
              if (!entry.version.isEmpty())
                text += QStringLiteral(" · ") + entry.version;
              if (!entry.existingVersion.isEmpty())
                text += tr("（已有版本：%1）").arg(entry.existingVersion);
              text += QStringLiteral(" · ") + entry.file.fileName;
              if (!entry.disabledAlternative.isEmpty())
                text +=
                    tr("（保留已禁用文件 %1）").arg(entry.disabledAlternative);
              required->addItem(text);
            }
            layout->addWidget(required);
          }
          if (!plan.removals.isEmpty()) {
            layout->addWidget(new QLabel(tr("将移除旧版本"), &dialog));
            auto *removalsList = new QListWidget(&dialog);
            for (const auto &rem : plan.removals) {
              const QString ver =
                  rem.version.isEmpty() ? rem.fileName : rem.version;
              removalsList->addItem(
                  tr("%1 · 已有版本 %2 · %3").arg(rem.fileName, ver, rem.reason));
            }
            layout->addWidget(removalsList);
          }
          if (!plan.skipped.isEmpty()) {
            layout->addWidget(new QLabel(tr("已跳过（已有可用版本）"), &dialog));
            auto *skippedList = new QListWidget(&dialog);
            for (const auto &entry : plan.skipped) {
              skippedList->addItem(
                  tr("%1 · %2（已有版本：%3 · %4）")
                      .arg(entry.title, entry.reason, entry.existingVersion,
                           entry.existingFileName));
            }
            layout->addWidget(skippedList);
          }
          QListWidget *choices = nullptr;
          if (!confirmed && !plan.optionalProjects.isEmpty()) {
            layout->addWidget(new QLabel(tr("可选依赖"), &dialog));
            choices = new QListWidget(&dialog);
            for (auto it = plan.optionalProjects.cbegin();
                 it != plan.optionalProjects.cend(); ++it) {
              auto *item = new QListWidgetItem(
                  dependencyNames.value(it.value(), it.value()), choices);
              item->setData(Qt::UserRole, it.key());
              item->setCheckState(Qt::Unchecked);
            }
            layout->addWidget(choices);
          }
          auto *buttons = new QDialogButtonBox(
              QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
          layout->addWidget(buttons);
          connect(buttons, &QDialogButtonBox::accepted, &dialog,
                  &QDialog::accept);
          connect(buttons, &QDialogButtonBox::rejected, &dialog,
                  &QDialog::reject);
          if (dialog.exec() != QDialog::Accepted) {
            status->setText(tr("已取消模组安装。"));
            setBusy(false);
            return;
          }
          QSet<QString> picked = optional;
          if (choices)
            for (int i = 0; i < choices->count(); ++i)
              if (choices->item(i)->checkState() == Qt::Checked)
                picked.insert(choices->item(i)->data(Qt::UserRole).toString());
          if (picked != optional) {
            resolveForInstance(ref, filter, target, library, index,
                               instanceMods, reservation, picked, true);
            return;
          }
        }
        runInstall(library, target, std::move(plan.files),
                   std::move(plan.removals), instanceMods,
                   std::move(plan.skipped), reservation);
      });
}

void ResourceDownloadPage::runInstall(ModLibrary library, QDir target,
                                      QList<PlannedMod> files,
                                      QList<ModRemoval> removals,
                                      InstanceModIndex instanceMods,
                                      QList<SkippedMod> preSkipped,
                                      InstanceModLock::Ptr reservation) {
  const auto gameDir = QFileInfo(target.absolutePath()).absolutePath();
  status->setText(tr("正在安装 %1 个模组…").arg(files.size()));
  const QPointer<ResourceDownloadPage> page(this);
  installMods(
      downloads, std::move(library), std::move(target), std::move(files),
      std::move(removals), std::move(instanceMods), taskAdded,
      [page, gameDir,
       preSkipped = std::move(preSkipped)](ModInstallOutcome outcome) {
        if (!page)
          return;
        const qsizetype totalSkipped =
            preSkipped.size() + outcome.skippedCount;
        if (outcome.error.isEmpty()) {
          QString summary =
              tr("模组安装完成：安装 %1 个").arg(outcome.installedCount);
          if (outcome.enabledCount > 0)
            summary += tr("，启用 %1 个").arg(outcome.enabledCount);
          if (outcome.removedCount > 0)
            summary += tr("，移除旧版 %1 个").arg(outcome.removedCount);
          if (totalSkipped > 0)
            summary += tr("，跳过 %1 个").arg(totalSkipped);
          page->status->setText(summary + QStringLiteral("。"));
        } else {
          page->status->setText(
              tr("安装停止，已安装 %1 个文件。").arg(outcome.installedCount));
        }

        QStringList notes;
        if (!outcome.error.isEmpty())
          notes.append(outcome.error);
        for (const auto &removed : outcome.removedFiles)
          notes.append(tr("已移除旧版 · %1").arg(removed));
        for (const auto &entry : preSkipped) {
          notes.append(tr("已跳过 · %1（%2，已有版本：%3 · %4）")
                           .arg(entry.title, entry.reason,
                                entry.existingVersion, entry.existingFileName));
        }
        for (const auto &note : outcome.skippedNotes)
          notes.append(tr("已跳过 · %1").arg(note));
        if (!notes.isEmpty())
          page->details->setPlainText(notes.join('\n'));
        page->setBusy(false);
        emit page->modsChanged(gameDir);
      },
      std::move(reservation));
}
