#include "Gui/LauncherPages.hpp"
#include "LauncherIcon_p.hpp"
#include <QListWidget>
#include "../Agent/DownloadAssistant_p.hpp"
#include "Account/SkinService.hpp"
#include "Automation/InstanceAutomation.hpp"
#include "AppContext/AppContext.hpp"
#include "Download/DownloadManager.hpp"
#include "Gui/AccountsSettingsSection.hpp"
#include "Gui/AssistantSettingsSection.hpp"
#include "Gui/ChatPage.hpp"
#include "../Agent/HistoryAssistant_p.hpp"
#include "Gui/CloudSettingsSection.hpp"
#include "Gui/CurseForgeSettings.hpp"
#include "Gui/DownloadCenterWidget.hpp"
#include "Gui/DownloadsSettingsSection.hpp"
#include "Gui/MirrorSettingsSection.hpp"
#include "Gui/GeneralSettingsSection.hpp"
#include "Gui/HomePage.hpp"
#include "Gui/InstanceManagementPage.hpp"
#include "Gui/JavaSettingsSection.hpp"
#include "Gui/ResourceDownloadPage.hpp"
#include "Gui/SettingsPage.hpp"
#include "Gui/StorageSettingsSection.hpp"
#include "Gui/TabManager.hpp"
#include "Gui/UpdatesSettingsSection.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include "Update/LauncherUpdater.hpp"
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPointer>
#include <expected>
#include <memory>
#include <mutex>

namespace {
namespace st = zml::storage;

std::expected<QStringList, QString> readConfiguredRootsFromDisk(const QString &dotMinecraftConfig) {
  QStringList roots;
  const QFileInfo config(dotMinecraftConfig);
  if (!config.exists() && !config.isSymLink() && !config.isJunction())
    return roots;
  QFile file(config.absoluteFilePath());
  if (!config.isFile() || config.isSymLink() || config.isJunction() ||
      !file.open(QIODevice::ReadOnly) || file.size() > 16 * 1024 * 1024)
    return std::unexpected(QObject::tr("无法完整核对游戏目录配置。"));
  const auto doc = QJsonDocument::fromJson(file.readAll());
  if (file.error() != QFile::NoError || !doc.isArray())
    return std::unexpected(QObject::tr("游戏目录配置无效。"));
  for (const auto &entry : doc.array()) {
    const auto path = entry.toObject().value("path").toString();
    if (!QDir::isAbsolutePath(path))
      return std::unexpected(QObject::tr("游戏目录配置包含无效路径。"));
    roots << QDir::cleanPath(path);
  }
  return roots;
}

std::expected<QString, QString> readDefaultDirectoryFromDisk(const QString &launcherConfig) {
  const QFileInfo config(launcherConfig);
  if (!config.exists() && !config.isSymLink() && !config.isJunction())
    return QString{};
  QFile file(config.absoluteFilePath());
  if (!config.isFile() || config.isSymLink() || config.isJunction() ||
      !file.open(QIODevice::ReadOnly) || file.size() > 16 * 1024 * 1024)
    return std::unexpected(QObject::tr("无法核对启动器默认目录配置。"));
  const auto doc = QJsonDocument::fromJson(file.readAll());
  if (file.error() != QFile::NoError || !doc.isObject())
    return std::unexpected(QObject::tr("启动器配置无效。"));
  const auto preferred = doc.object().value("defaultDirectory").toString();
  if (!preferred.isEmpty() && !QDir::isAbsolutePath(preferred))
    return std::unexpected(QObject::tr("启动器默认目录无效。"));
  return preferred.isEmpty() ? QString{} : QDir::cleanPath(preferred);
}

std::expected<QStringList, QString> collectAllStorageRoots(const AppContext &context,
                                                           const HomePage *home) {
  auto disk = readConfiguredRootsFromDisk(context.dotMinecraftConfig);
  if (!disk)
    return std::unexpected(disk.error());
  QStringList roots = std::move(*disk);
  for (const auto &root : context.minecraftDirs)
    roots << QDir::cleanPath(root.dotMinecraftDirectory.path());
  if (!context.settings.defaultDirectory.isEmpty() &&
      QDir::isAbsolutePath(context.settings.defaultDirectory))
    roots << QDir::cleanPath(context.settings.defaultDirectory);
  if (home) {
    const auto dir = home->currentMinecraftDirectory();
    if (!dir.isEmpty() && QDir::isAbsolutePath(dir))
      roots << QDir::cleanPath(dir);
  }
  roots.removeDuplicates();
  roots.sort();
  return roots;
}

QString resolveKnownInstance(const AppContext &context, const QString &candidate) {
  if (candidate.isEmpty() || !QDir::isAbsolutePath(candidate))
    return {};
  const auto cleaned = QDir::cleanPath(candidate);
  for (const auto &mc : context.minecraftDirs) {
    const auto root = mc.dotMinecraftDirectory.path();
    for (const auto &entry : mc.instances) {
      const auto expected =
          root + (entry.versionAsInstance ? "/versions/" : "/instances/") + entry.name();
      if (entry.directory.path() == cleaned && expected == cleaned &&
          entry.minecraftDirectory.path() == root)
        return cleaned;
    }
  }
  return {};
}

struct StorageGateState {
  std::mutex mutex;
  bool alive = true;
  quint64 revision = 1;
  bool hostPermitted = false;
  QStringList roots;
  QString dotMinecraftConfig;
  QString launcherConfig;
  std::weak_ptr<const void> activeLease;
  std::function<std::shared_ptr<const void>()> reserveDownloads;
};

struct StorageCoordinator {
  AppContext &context;
  DownloadManager &downloads;
  QPointer<HomePage> home;
  QPointer<InstanceManagementPage> management;
  QPointer<ResourceDownloadPage> resources;
  QPointer<StorageSettingsSection> section;
  std::shared_ptr<StorageGateState> gate;
  QString trackedSelectedGame;
  bool initialized = false;

  StorageCoordinator(AppContext &ctx, DownloadManager &dl, HomePage *h,
                     InstanceManagementPage *m, ResourceDownloadPage *r)
      : context(ctx), downloads(dl), home(h), management(m), resources(r),
        gate(std::make_shared<StorageGateState>()) {
    gate->dotMinecraftConfig = ctx.dotMinecraftConfig;
    gate->launcherConfig = ctx.launcherConfig;
    gate->reserveDownloads = dl.storageReserver();
  }

  bool canReclaimNow() const {
    return home && management && home->canModifyGlobalSettings() &&
           (!resources || !resources->hasActiveWork()) &&
           !downloads.summary().unfinished();
  }

  QString currentSelectedGame() const {
    if (const auto tracked = resolveKnownInstance(context, trackedSelectedGame);
        !tracked.isEmpty())
      return tracked;
    if (home) {
      if (const auto fromHome =
              resolveKnownInstance(context, home->selectedInstanceDirectory());
          !fromHome.isEmpty())
        return fromHome;
    }
    if (management) {
      if (const auto fromManage =
              resolveKnownInstance(context, management->selectedInstanceDirectory());
          !fromManage.isEmpty())
        return fromManage;
    }
    return {};
  }

  void setSelectedGame(const QString &gameDirectory) {
    const auto next = QDir::cleanPath(gameDirectory);
    if (trackedSelectedGame == next)
      return;
    trackedSelectedGame = next;
    sync(true);
  }

  void sync(bool forceInvalidate) {
    const auto roots = collectAllStorageRoots(context, home.data());
    const bool permitted = roots.has_value() && canReclaimNow();
    const QStringList nextRoots = roots.value_or(QStringList{});
    bool changed = forceInvalidate;
    {
      std::scoped_lock lock(gate->mutex);
      if (!initialized || gate->hostPermitted != permitted || gate->roots != nextRoots) {
        initialized = true;
        gate->hostPermitted = permitted;
        gate->roots = nextRoots;
        changed = true;
      }
      if (changed)
        ++gate->revision;
    }
    if (changed && section)
      section->invalidate();
  }

  std::optional<StorageSettingsSection::Snapshot> snapshot() {
    if (!home || !management || !gate)
      return std::nullopt;
    auto roots = collectAllStorageRoots(context, home.data());
    if (!roots)
      return std::nullopt;
    const bool permitted = canReclaimNow();
    quint64 revision = 0;
    {
      std::scoped_lock lock(gate->mutex);
      if (!initialized || gate->hostPermitted != permitted || gate->roots != *roots) {
        initialized = true;
        gate->hostPermitted = permitted;
        gate->roots = *roots;
        ++gate->revision;
      }
      revision = gate->revision;
    }

    StorageSettingsSection::Snapshot result;
    result.revision = revision;
    result.allowReclaim = permitted;
    result.request.roots = *roots;
    const auto expectedRoots = *roots;
    const auto sharedGate = gate;

    result.request.readReferences =
        [sharedGate, revision, expectedRoots](const QString &root) -> st::Result<st::References> {
      QString dotConfig;
      QString launcherConfig;
      {
        std::scoped_lock lock(sharedGate->mutex);
        if (!sharedGate->alive || sharedGate->revision != revision ||
            sharedGate->roots != expectedRoots || !expectedRoots.contains(root))
          return std::unexpected(QObject::tr("存储配置或任务状态已变化。"));
        dotConfig = sharedGate->dotMinecraftConfig;
        launcherConfig = sharedGate->launcherConfig;
      }
      const auto diskRoots = readConfiguredRootsFromDisk(dotConfig);
      if (!diskRoots)
        return std::unexpected(diskRoots.error());
      for (const auto &entry : *diskRoots)
        if (!expectedRoots.contains(entry))
          return std::unexpected(QObject::tr("游戏目录配置已新增或变更。"));
      const auto diskDefault = readDefaultDirectoryFromDisk(launcherConfig);
      if (!diskDefault)
        return std::unexpected(diskDefault.error());
      if (!diskDefault->isEmpty() && !expectedRoots.contains(*diskDefault))
        return std::unexpected(QObject::tr("默认游戏目录配置已变更。"));
      return st::References{};
    };

    result.request.reserve =
        [sharedGate, revision, expectedRoots](const QStringList &reqRoots)
            -> st::Result<st::Request::Lease> {
      std::scoped_lock lock(sharedGate->mutex);
      if (!sharedGate->alive || sharedGate->revision != revision ||
          !sharedGate->hostPermitted || sharedGate->roots != expectedRoots ||
          reqRoots != expectedRoots || !sharedGate->activeLease.expired() ||
          !sharedGate->reserveDownloads)
        return std::unexpected(QObject::tr("无法锁定游戏目录，请稍后重试。"));
      auto lease = sharedGate->reserveDownloads();
      if (!lease)
        return std::unexpected(QObject::tr("请等下载和存储清理完成后再试。"));
      sharedGate->activeLease = lease;
      return lease;
    };

    result.selectedGame = currentSelectedGame();
    result.allowLifecycle = !result.selectedGame.isEmpty() && permitted;
    result.allowAutomation = !result.selectedGame.isEmpty() && permitted;
    return result;
  }
};
} // namespace

HomePage *registerLauncherPages(TabManager &tabManager, AppContext &context, DownloadManager &downloads,
                                GameInstaller &managementInstaller) {
  zml::agent::detail::observeDownloads(downloads);
  auto *home = new HomePage(context, downloads, nullptr, &managementInstaller, &tabManager);
  auto *management = home->instancePanel();
  auto &policies = management->automation();
  const auto protection = policies.changeGuards();
  QObject::connect(&home->runSessions(), &RunSessionManager::gameStarted,
                   &policies, &zml::automation::InstanceAutomation::gameStarted);
  QObject::connect(&home->runSessions(), &RunSessionManager::gameExited,
                   &policies, &zml::automation::InstanceAutomation::gameExited);
  auto *downloadCenter = new DownloadCenterWidget(downloads);
  tabManager.createTab(QObject::tr("下载中心"), downloadCenter, TabManager::Entry::Tab, LauncherIcon::make(LauncherIcon::Downloads));
  auto *resourceDownload = new ResourceDownloadPage(context, downloads, {});
  resourceDownload->setChangeGuards(protection);
  QObject::connect(home, &HomePage::selectedInstanceChanged, resourceDownload, &ResourceDownloadPage::followInstance);
  resourceDownload->followInstance(home->selectedInstanceDirectory());
  home->setCloseGuard([resources = QPointer<ResourceDownloadPage>(resourceDownload)] {
    return resources && resources->hasActiveWork();
  });
  QObject::connect(resourceDownload, &ResourceDownloadPage::busyChanged,
                   home, &HomePage::notifySettingsAccessChanged);
  QObject::connect(management, &InstanceManagementPage::rootsRefreshed,
                   resourceDownload, &ResourceDownloadPage::reloadInstances);
  QObject::connect(management, &InstanceManagementPage::instancesChanged,
                   resourceDownload, &ResourceDownloadPage::reloadInstances);
  QObject::connect(home, &HomePage::gameDirectorySaved, resourceDownload, &ResourceDownloadPage::reloadInstances);
  tabManager.createTab(QObject::tr("资源下载"), resourceDownload, TabManager::Entry::Tab, LauncherIcon::make(LauncherIcon::Explore));
  QObject::connect(resourceDownload, &ResourceDownloadPage::modpackImportRequested,
                   management, [&tabManager, home, management, resourceDownload](
                       const QString &sourceId, const ModFile &file) {
    if (management->hasActiveWork() || management->currentMinecraftDirectory().isEmpty()) {
      QMessageBox::information(resourceDownload, QObject::tr("导入整合包"),
          management->currentMinecraftDirectory().isEmpty()
              ? QObject::tr("请先在首页选择或新建游戏目录，再导入整合包。")
              : QObject::tr("实例管理正忙，请稍后再导入整合包。"));
      return;
    }
    tabManager.selectTab(management);
    management->importOnlineModpack(sourceId, file);
  });
  QObject::connect(management, &InstanceManagementPage::downloadModsRequested,
                   resourceDownload, [&tabManager, resourceDownload, management](const QString &dir) {
    if (resourceDownload->selectInstance(dir))
      tabManager.selectTab(resourceDownload);
    else
      QMessageBox::information(management, QObject::tr("下载模组"), QObject::tr("「资源下载」正忙或所选实例不可用，请稍后重试。"));
  });
  QObject::connect(management, &InstanceManagementPage::downloadResourcesRequested,
                   resourceDownload, [&tabManager, resourceDownload, management](
                       const QString &dir, ResourceKind kind, const QString &world) {
    if (resourceDownload->selectResource(dir, kind, world))
      tabManager.selectTab(resourceDownload);
    else
      QMessageBox::information(management, QObject::tr("下载资源"), QObject::tr("「资源下载」正忙或所选实例不可用，请稍后重试。"));
  });
  QObject::connect(resourceDownload, &ResourceDownloadPage::resourcesChanged,
                   management, &InstanceManagementPage::refreshResources);
  QObject::connect(resourceDownload, &ResourceDownloadPage::modsChanged,
                   management, &InstanceManagementPage::refreshMods);
  auto storageCoordinator = std::make_shared<StorageCoordinator>(
      context, downloads, home, management, resourceDownload);
  auto *chat = new ChatPage(context.assistantSettings());
  chat->setNavigationHandler(
      [&tabManager, chat, home = QPointer<HomePage>(home),
       center = QPointer<DownloadCenterWidget>(downloadCenter)](
          AssistantTranscript::Destination destination, const zml::agent::InstanceTarget &target) {
        using enum AssistantTranscript::Destination;
        if (!home || home->isClosing() || !target.identity || !target.current()) return false;
        if (destination == Downloads && center) {
          tabManager.selectTab(center);
          return true;
        }
        const auto game = target.directory;
        const auto root = QFileInfo(QFileInfo(game).dir().absolutePath()).dir().absolutePath();
        if (destination == Snapshots)
          return home->instancePanel()->openLifecycleFor(root, game, *target.identity, chat, true);
        if (destination != Instance) return false;
        const auto visit = [&tabManager, home, root, game, id = *target.identity] {
          if (!home || home->isClosing() || !home->openInstanceSettingsFor(root, game, id))
            return false;
          return true;
        };
        if (home->selectedInstanceDirectory() == game) return visit();
        auto *question = new QMessageBox(
            QMessageBox::Question, QObject::tr("切换首页实例？"),
            QObject::tr("将首页启动目标切换到下列实例并保存选择。未保存的启动设置可能丢失。不会启动游戏。\n%1")
                .arg(QDir::toNativeSeparators(game)),
            QMessageBox::Yes | QMessageBox::Cancel, chat);
        question->setTextFormat(Qt::PlainText);
        question->setObjectName("assistantSwitchInstance");
        question->setDefaultButton(QMessageBox::Cancel);
        question->setAttribute(Qt::WA_DeleteOnClose);
        QObject::connect(question, &QDialog::finished, chat, [visit, chat](int result) {
          if (result == QMessageBox::Yes && !visit())
            QMessageBox::information(chat, QObject::tr("查看实例"),
                                     QObject::tr("实例已变化或正在使用，无法切换。"));
        });
        question->open();
        return true;
      });
  chat->setPreferredInstance([home = QPointer<HomePage>(home)] {
    return home ? home->selectedInstanceDirectory() : QString{};
  });
  chat->setInstanceSource([&context, &downloads, protection, storageCoordinator,
                           home = QPointer<HomePage>(home),
                           management = QPointer<InstanceManagementPage>(management),
                           resources = QPointer<ResourceDownloadPage>(resourceDownload),
                           maintenance = zml::agent::detail::maintenance::workspace(
                               context, management->automation(),
                               [page = QPointer<HomePage>(home),
                                resources = QPointer<ResourceDownloadPage>(resourceDownload)] {
                                 return page && page->canModifyGlobalSettings() &&
                                        (!resources || !resources->hasActiveWork());
                               }),
                           chat = QPointer<ChatPage>(chat)] {
    zml::agent::ModServices mods{&downloads, {}, protection};
    zml::agent::InstanceServices services;
    services.maintenance = maintenance;
    if (home) services.sessions = &home->runSessions();
    services.launchReady = [home] { return home && home->canStartSession(); };
    services.instancesChanged = [&context, home, management, resources, chat](
                                     const QString &root, const QString &restored) {
      for (auto &directory : context.minecraftDirs) {
        if (directory.dotMinecraftDirectory != QDir(root)) continue;
        context.initializeInstances(directory);
        if (home) home->refreshInstances(directory, restored);
      }
      if (management) management->syncWatchers();
      if (resources) resources->reloadInstances();
      if (chat) chat->reloadInstances();
    };
    auto targets = zml::agent::instanceTargets(context, std::move(mods), std::move(services));
    const auto audit = [storageCoordinator]() -> std::optional<zml::agent::detail::StorageInput> {
      auto input = storageCoordinator->snapshot();
      if (!input)
        return {};
      return zml::agent::detail::StorageInput{std::move(input->request), input->revision,
                                              input->allowReclaim};
    };
    for (auto &target : targets)
      target.downloadExtensions.append(zml::agent::detail::storagePreview(target, audit));
    return targets;
  });
  chat->setSessionDirectory(context.launcherProfileDir);
  QObject::connect(home, &HomePage::selectedInstanceChanged, chat, &ChatPage::followInstance);
  QObject::connect(chat, &ChatPage::instanceResourcesChanged, management, &InstanceManagementPage::refreshResources);
  QObject::connect(chat, &ChatPage::instanceResourcesChanged, resourceDownload, &ResourceDownloadPage::reloadInstances);
  QObject::connect(chat, &ChatPage::instanceModsChanged, management, &InstanceManagementPage::refreshMods);
  QObject::connect(chat, &ChatPage::instanceModsChanged, resourceDownload, &ResourceDownloadPage::reloadInstances);
  QObject::connect(management, &InstanceManagementPage::rootsRefreshed, chat, &ChatPage::reloadInstances);
  QObject::connect(management, &InstanceManagementPage::instancesChanged, chat, &ChatPage::reloadInstances);
  QObject::connect(home, &HomePage::gameDirectorySaved, chat, &ChatPage::reloadInstances);
  tabManager.createTab(QObject::tr("助手"), chat, TabManager::Entry::Tab, LauncherIcon::make(LauncherIcon::Assistant));

  tabManager.sidebarPages << resourceDownload << chat;
  auto *settings = new SettingsPage;
  const QPointer<HomePage> homeRef(home);
  const QPointer<InstanceManagementPage> managementRef(management);
  const QPointer<SettingsPage> settingsRef(settings);

  auto registerSection = [settings](SettingsPage::Page page) {
    const auto key = page.key;
    if (!settings->registerPage(std::move(page)))
      qWarning() << "Failed to register settings page:" << key;
  };

  // 10 general 常规
  GeneralSettingsSection::Services generalServices;
  generalServices.canSave = [homeRef] {
    return homeRef && homeRef->canModifyGlobalSettings();
  };
  generalServices.refreshHome = [homeRef] {
    if (homeRef)
      homeRef->applyGeneralSettingsChange();
  };
  generalServices.setupDeferred = [&tabManager, homeRef] {
    if (homeRef)
      tabManager.selectTab(homeRef);
  };
  generalServices.setupCompleted = [&tabManager, homeRef] {
    if (homeRef) {
      homeRef->showGettingStarted();
      tabManager.selectTab(homeRef);
    }
  };
  generalServices.connectChanges = [homeRef, managementRef](GeneralSettingsSection &section) {
    if (homeRef) {
      QObject::connect(homeRef, &HomePage::settingsAccessChanged,
                       &section, &GeneralSettingsSection::contextChanged);
      QObject::connect(homeRef, &HomePage::launcherSettingsChanged,
                       &section, &GeneralSettingsSection::contextChanged);
      QObject::connect(homeRef, &HomePage::gameDirectorySaved,
                       &section, &GeneralSettingsSection::contextChanged);
    }
    if (managementRef) {
      QObject::connect(managementRef, &InstanceManagementPage::instancesChanged,
                       &section, &GeneralSettingsSection::contextChanged);
      QObject::connect(managementRef, &InstanceManagementPage::rootsRefreshed,
                       &section, &GeneralSettingsSection::contextChanged);
    }
  };
  registerSection(makeGeneralSettingsPage(context, std::move(generalServices)));

  // 20 java Java 运行时
  JavaSettingsSection::Bindings javaBindings;
  javaBindings.writable = [homeRef] {
    return homeRef && homeRef->canModifyGlobalSettings();
  };
  javaBindings.saveJava = [&context, homeRef](LauncherSettings latest, QList<jvmInfo> runtimes)
      -> std::expected<void, QString> {
    if (!homeRef || !homeRef->canModifyGlobalSettings())
      return std::unexpected(QObject::tr("当前无法保存全局 Java 设置。"));
    return context.saveJavaSettings(latest, std::move(runtimes));
  };
  javaBindings.connectSection = [homeRef](JavaSettingsSection &section) {
    if (!homeRef)
      return;
    QObject::connect(&section, &JavaSettingsSection::javaChanged,
                     homeRef, &HomePage::applyJavaSettingsChange);
    QObject::connect(homeRef, &HomePage::settingsAccessChanged,
                     &section, &JavaSettingsSection::contextChanged);
    QObject::connect(homeRef, &HomePage::launcherSettingsChanged,
                     &section, &JavaSettingsSection::contextChanged);
    QObject::connect(homeRef, &HomePage::javaRuntimeAdded,
                     &section, &JavaSettingsSection::runtimeAdded);
  };
  registerSection(makeJavaSettingsPage(context, downloads, std::move(javaBindings)));

  // 30 accounts 游戏账号
  AccountsSettingsSection::Services accountServices;
  accountServices.owner = homeRef;
  accountServices.skinChanged = [homeRef](QUuid player, const QImage &skin) {
    if (homeRef) homeRef->setPlayerSkin(player, skin);
  };
  accountServices.skins = home->settingsSkinService();
  accountServices.access = [homeRef] {
    return homeRef ? homeRef->accountsSettingsAccess() : AccountsSettingsSection::Access{};
  };
  accountServices.observe = [homeRef](QObject *receiver, std::function<void()> notify) {
    if (!homeRef || !receiver || !notify)
      return;
    QObject::connect(homeRef, &HomePage::settingsAccessChanged, receiver, notify);
    QObject::connect(homeRef, &HomePage::accountsStateChanged, receiver, notify);
    QObject::connect(homeRef, &HomePage::launcherSettingsChanged, receiver, notify);
  };
  accountServices.authenticate = [homeRef](QUuid request, QUuid target,
                                           AccountsSettingsSection::AuthDone done) {
    return homeRef && homeRef->startSettingsAuth(request, target, std::move(done));
  };
  accountServices.cancel = [homeRef](QUuid request) {
    return homeRef && homeRef->cancelSettingsAuth(request);
  };
  accountServices.remove = [homeRef](QUuid target, std::function<void(bool)> done) {
    return homeRef && homeRef->removeSettingsAccount(target, std::move(done));
  };
  accountServices.retryLoad = [homeRef] {
    return homeRef && homeRef->retryOnlineProfilesLoad();
  };
  accountServices.saveDefault = [&context, homeRef](QString baseline, QString desired) {
    if (!homeRef || !homeRef->accountsSettingsAccess().writable)
      return false;
    const auto saved = context.saveDefaultAccount(baseline, desired);
    if (!saved)
      return false;
    homeRef->applyDefaultAccountChange();
    return true;
  };
  auto *accounts = new SettingsPage;
  accounts->setObjectName("accountCenter");
  accounts->setAccessibleName(QObject::tr("账户中心"));
  accounts->findChild<QListWidget *>("settingsNavigation")->hide();
  auto accountPage = makeAccountsSettingsPage(context, std::move(accountServices));
  accountPage.title = accounts->accessibleName();
  if (!accounts->registerPage(std::move(accountPage))) qWarning() << "Failed to register account center";
  QObject::connect(accounts, &SettingsPage::closeBlocked, accounts, [&tabManager, accounts] {
    tabManager.selectTab(accounts);
  });

  // 40 downloads 下载与网络
  registerSection(DownloadsSettingsSection::page(
      downloads,
      [homeRef] { return homeRef && !homeRef->isClosing(); },
      [homeRef](DownloadsSettingsSection &section) {
        if (homeRef) {
          QObject::connect(homeRef, &HomePage::settingsAccessChanged,
                           &section, &DownloadsSettingsSection::refreshAvailability);
        }
      }));

  // 45 mirrors 镜像源
  registerSection(MirrorSettingsSection::page(
      context.launcherProfileDir,
      [homeRef] { return homeRef && !homeRef->isClosing(); },
      [homeRef, resources = QPointer<ResourceDownloadPage>(resourceDownload)](MirrorSettingsSection &section) {
        if (homeRef)
          QObject::connect(homeRef, &HomePage::settingsAccessChanged,
                           &section, &MirrorSettingsSection::refreshAvailability);
        if (resources)
          QObject::connect(&section, &MirrorSettingsSection::sourceChanged,
                           resources, &ResourceDownloadPage::sourceChanged);
        onExternalCurseForgeKeyChanged(&section, [&section] {
          section.externalSessionKeyChanged();
        });
      }));

  onExternalCurseForgeKeyChanged(resourceDownload, [resourceDownload] {
    resourceDownload->sourceChanged("curseforge");
  });
  QObject::connect(resourceDownload, &ResourceDownloadPage::mirrorSettingsRequested, settings,
                   [&tabManager, settingsRef](const QString &service) {
    if (!settingsRef || !settingsRef->selectPage("mirrors"))
      return;
    tabManager.selectTab(settingsRef);
    if (auto *section = settingsRef->findChild<MirrorSettingsSection *>())
      section->selectService(service);
  });

  // 50 assistant AI 助手
  registerSection(makeAssistantSettingsPage(
      context,
      [homeRef] { return homeRef && !homeRef->isClosing(); },
      [homeRef](AssistantSettingsSection &section) {
        if (homeRef) {
          QObject::connect(homeRef, &HomePage::settingsAccessChanged,
                           &section, &AssistantSettingsSection::refreshAccess);
        }
      }));

  // 60 cloud 云存储
  CloudSettingsSection::Access cloudAccess;
  cloudAccess.canManage = [homeRef] {
    return homeRef && homeRef->canModifyGlobalSettings();
  };
  cloudAccess.canAuthorize = cloudAccess.canManage;
  cloudAccess.watch = [homeRef](CloudSettingsSection &section) {
    if (homeRef) {
      QObject::connect(homeRef, &HomePage::settingsAccessChanged,
                       &section, &CloudSettingsSection::refreshAccess);
    }
  };
  registerSection(CloudSettingsSection::makePage(context, std::move(cloudAccess)));

  // 70 storage 存储与备份
  home->setStorageLeaseGuard([gate = storageCoordinator->gate] {
    std::scoped_lock lock(gate->mutex);
    return !gate->activeLease.expired();
  });
  QObject::connect(home, &QObject::destroyed, home, [gate = storageCoordinator->gate] {
    std::scoped_lock lock(gate->mutex);
    gate->alive = false;
  });
  QObject::connect(home, &HomePage::selectedInstanceChanged, home,
                   [storageCoordinator](const QString &game) {
                     storageCoordinator->setSelectedGame(game);
                   });
  QObject::connect(management, &InstanceManagementPage::selectedInstanceChanged, management,
                   [storageCoordinator](const QString &game) {
                     storageCoordinator->setSelectedGame(game);
                   });
  QObject::connect(home, &HomePage::settingsAccessChanged, home,
                   [storageCoordinator] { storageCoordinator->sync(false); });
  QObject::connect(home, &HomePage::gameDirectorySaved, home,
                   [storageCoordinator] { storageCoordinator->sync(true); });
  QObject::connect(home, &HomePage::launcherSettingsChanged, home,
                   [storageCoordinator] { storageCoordinator->sync(false); });
  QObject::connect(management, &InstanceManagementPage::instancesChanged, management,
                   [storageCoordinator] { storageCoordinator->sync(true); });
  QObject::connect(management, &InstanceManagementPage::rootsRefreshed, management,
                   [storageCoordinator] { storageCoordinator->sync(true); });
  QObject::connect(management, &InstanceManagementPage::storageContextChanged, management,
                   [storageCoordinator] { storageCoordinator->sync(true); });
  QObject::connect(&downloads, &DownloadManager::taskAdded, home,
                   [storageCoordinator] { storageCoordinator->sync(false); });
  QObject::connect(&downloads, &DownloadManager::taskChanged, home,
                   [storageCoordinator] { storageCoordinator->sync(false); });
  QObject::connect(&downloads, &DownloadManager::taskForgotten, home,
                   [storageCoordinator] { storageCoordinator->sync(false); });

  StorageSettingsSection::Services storageServices;
  storageServices.snapshot = [storageCoordinator] {
    return storageCoordinator->snapshot();
  };
  storageServices.afterReclaim = [managementRef, storageCoordinator](const QStringList &roots) {
    if (managementRef)
      managementRef->rescanRootsForStorage(roots);
    storageCoordinator->sync(true);
  };
  storageServices.openLifecycle =
      [managementRef](const StorageSettingsSection::Target &target, QWidget *parent) {
        return managementRef &&
               managementRef->openLifecycleFor(target.root, target.game, target.identity, parent);
      };
  storageServices.openAutomation =
      [managementRef](const StorageSettingsSection::Target &target, QWidget *parent) {
        return managementRef &&
               managementRef->openAutomationFor(target.root, target.game, target.identity, parent);
      };
  storageServices.observe = [storageCoordinator](StorageSettingsSection &section) {
    storageCoordinator->section = &section;
  };
  registerSection(makeStorageSettingsPage(context, std::move(storageServices)));

  // 80 updates 启动器更新
  const QPointer<LauncherUpdater> updaterRef(home->launcherUpdater());
  UpdatesSettingsSection::Bindings updateBindings;
  updateBindings.canModify = [homeRef] {
    return homeRef && homeRef->canModifyGlobalSettings();
  };
  updateBindings.saveStartupCheck = [&context, homeRef](bool baseline, bool enabled)
      -> std::expected<void, QString> {
    if (!homeRef || !homeRef->canModifyGlobalSettings())
      return std::unexpected(QObject::tr("暂时无法保存启动时检查更新的设置。"));
    auto saved = context.saveCheckLauncherUpdates(baseline, enabled);
    if (saved)
      homeRef->notifyLauncherSettingsChanged();
    return saved;
  };
  updateBindings.releaseNotes = [updaterRef](const QString &version, const QByteArray &sha256) {
    if (!updaterRef)
      return QString{};
    const auto &release = updaterRef->release();
    if (release.version == version && !sha256.isEmpty() && release.sha256 == sha256)
      return release.notes;
    return QString{};
  };
  updateBindings.observe = [homeRef](UpdatesSettingsSection &section) {
    if (!homeRef)
      return;
    QObject::connect(homeRef, &HomePage::settingsAccessChanged,
                     &section, &UpdatesSettingsSection::refresh);
    QObject::connect(homeRef, &HomePage::launcherSettingsChanged,
                     &section, &UpdatesSettingsSection::refresh);
  };
  registerSection(makeUpdatesSettingsPage(context, updaterRef.data(), std::move(updateBindings)));

  QObject::connect(settings, &SettingsPage::closeBlocked, settings,
                   [&tabManager, settingsRef](const QString &) {
                     if (settingsRef)
                       tabManager.selectTab(settingsRef);
                   });
  tabManager.createTab(QObject::tr("设置"), settings, TabManager::Entry::Settings, LauncherIcon::make(LauncherIcon::General));
  tabManager.createTab(QObject::tr("账户中心"), accounts, TabManager::Entry::Account, LauncherIcon::make(LauncherIcon::Accounts));


  QObject::connect(home, &HomePage::settingsRequested, settings,
                   [&tabManager, settingsRef, accounts](const QString &key) {
                     if (key == "accounts") {
                       tabManager.selectTab(accounts);
                       return;
                     }
                     if (settingsRef && settingsRef->selectPage(key))
                       tabManager.selectTab(settingsRef);
                   });
  chat->setSettingsHandler([&tabManager, settingsRef] {
    if (!settingsRef || !settingsRef->selectPage(QStringLiteral("assistant")))
      return false;
    tabManager.selectTab(settingsRef);
    return true;
  });
  if (updaterRef) {
    QObject::connect(updaterRef, &LauncherUpdater::stateChanged, settings,
                     [&tabManager, settingsRef, updaterRef] {
                       if (!settingsRef || !updaterRef)
                         return;
                       using State = LauncherUpdater::State;
                       const auto phase = updaterRef->state();
                       const bool available = phase == State::Available || phase == State::Ready;
                       tabManager.setTabTitle(
                           settingsRef,
                           available ? QObject::tr("设置 · 有更新") : QObject::tr("设置"));
                     });
  }
  return home;
}
