#include "GameRunner/JniProcessGameRunner.hpp"
#include "GameRunner/NativeImageGameRunner.hpp"
#include "AppContext/AppContext.hpp"
#include "Download/AriaManager.hpp"
#include "Gui/ChatPage.hpp"
#include "Gui/DownloadTestPage.hpp"
#include "Gui/GraalVMPage.hpp"
#include "Gui/HomePage.hpp"
#include "Gui/InstanceManagementPage.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include "Gui/InstanceTreeWidget.hpp"
#include "Gui/MainWindow.hpp"
#include "Gui/ResourceDownloadPage.hpp"
#include "Gui/ModDependencyView.hpp"
#include "Gui/TabManager.hpp"
#include <QCoreApplication>
#include <QLabel>
#include <QPointer>
#include <QMessageBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <qapplication.h>
#include <qcoreapplication.h>
namespace {
ModDependencyView *createModDependencyPreview() {
  const QList<ModDependencyRow> samples{
      {"lumen", "Lumen Core", "提供渲染管线与材质加载接口。", {},
       {{"3.2.1", "3.2.1"}, {"3.2.0", "3.2.0"}}, "3.2.1"},
      {"quartz", "Quartz API", "为前置模组提供通用的事件和注册接口。", {},
       {{"1.8.4", "1.8.4"}}, "1.8.4"},
      {"terrain", "Terrain Cache", "缓存区块渲染数据，减少重复构建。", {},
       {{"2.4.0", "2.4.0"}, {"2.3.2", "2.3.2"}}, "2.4.0"},
      {"blueprint", "Blueprint UI", "添加游戏内配置界面和快捷键设置。", {},
       {{"1.6.2", "1.6.2"}, {"1.6.0", "1.6.0"}}, "1.6.2"},
      {"moss", "Moss Particles", "为植被和天气补充可配置的粒子效果。", {},
       {{"0.9.2", "0.9.2"}, {"0.9.1", "0.9.1"}}, "0.9.2"},
      {"atlas", "Atlas Tools", "为地图和坐标标记提供共享组件。", {},
       {{"4.1.0", "4.1.0"}, {"4.0.7", "4.0.7"}}, "4.1.0"},
      {"ember", "Ember Audio", "支持环境音分组与音量控制。", {},
       {{"1.2.3", "1.2.3"}, {"1.2.1", "1.2.1"}}, "1.2.3"},
      {"drift", "Drift Motion", "增加平滑的镜头过渡与移动效果。", {},
       {{"2.0.0", "2.0.0"}, {"1.9.8", "1.9.8"}}, "2.0.0"},
      {"reed", "Reed Input", "提供可重绑定的按键与手柄输入。", {},
       {{"1.4.2", "1.4.2"}, {"1.4.0", "1.4.0"}}, "1.4.2"},
      {"signal", "Signal Events", "统一处理客户端事件与生命周期通知。", {},
       {{"2.1.0", "2.1.0"}, {"2.0.4", "2.0.4"}}, "2.1.0"}};
  return new ModDependencyView(samples);
}
} // namespace

int main(int argc, char *argv[]) {
  if (NativeImageGameRunner::isHost(argc, argv))
    return NativeImageGameRunner::runHost(argc, argv);
  if (JniProcessGameRunner::isHost(argc, argv))
    return JniProcessGameRunner::runHost(argc, argv);
  QApplication app(argc, argv);
  QCoreApplication::setApplicationName("ZML Launcher");
  if (app.arguments().contains(QStringLiteral("--mod-dependency-preview"))) {
    TabManager previewTabs;
    previewTabs.createTab("依赖预览", createModDependencyPreview());
    MainWindow previewWindow(previewTabs);
    previewWindow.show();
    return app.exec();
  }
  AppContext context;
  AriaManager downloads;
  GameInstaller managementInstaller(downloads, nullptr, false);
  // 演示目录与引用对象都比主窗口存活更久；退出后清理预览配置。
  QTemporaryDir previewWorkspace;
  DotMinecraft preview(context);
  // 首页为首个标签，下载预览保留用于检查卡片状态。
  TabManager tabManager;
  auto testPage = new DownloadTestPage;
  auto *home = new HomePage(context, downloads);
  tabManager.createTab("首页", home);
  auto *management = new InstanceManagementPage(context, managementInstaller);
  QObject::connect(management, &InstanceManagementPage::instancesChanged, home, &HomePage::reloadDirectory);
  QObject::connect(management, &InstanceManagementPage::taskAdded, home, &HomePage::addDownloadTask);
  QObject::connect(home, &HomePage::gameDirectorySaved, management, &InstanceManagementPage::selectDirectory);
  tabManager.createTab("实例管理", management);
  auto *graalVM = new GraalVMPage(context);
  QObject::connect(graalVM, &GraalVMPage::settingsChanged, home, &HomePage::refreshLaunchOptions);
  tabManager.createTab("GraalVM", graalVM);
  tabManager.createTab("下载预览", testPage);
  auto *treePage = new QWidget;
  auto *treeLayout = new QVBoxLayout(treePage);
  treeLayout->addWidget(new QLabel("实例树预览", treePage));
  auto *hint = new QLabel("双击实例选择版本；拖动实例或目录到目标目录，拖到空白处移回根目录。本次修改在退出后清除。", treePage);
  hint->setWordWrap(true);
  treeLayout->addWidget(hint);
  if (previewWorkspace.isValid()) {
    preview.dotMinecraftDirectory = QDir(previewWorkspace.path());
    for (const auto &name : {"1.21.1", "1.20.1-Fabric", "1.12.2", "快照测试"}) {
      Instance instance(context);
      instance.versionAsInstance = true;
      instance.versionDirectory = QDir(preview.dotMinecraftDirectory.filePath("versions/" + QString::fromUtf8(name)));
      instance.directory = instance.versionDirectory;
      preview.instances.append(std::move(instance));
    }
    preview.instanceNodes = {{"收藏", "原版"}, {"原版", "1.21.1"},
                             {"收藏", "模组"}, {"模组", "1.20.1-Fabric"},
                             {"", "空目录"}};
    auto *tree = new InstanceTreeWidget(preview, treePage);
    treeLayout->addWidget(tree, 1);
    tree->findChild<QTreeWidget *>("instanceTree")->expandAll();
  } else {
    treeLayout->addWidget(new QLabel("无法创建演示目录。", treePage));
  }
  tabManager.createTab("实例树预览", treePage);
  auto *resourceDownload = new ResourceDownloadPage(
      context, downloads,
      [home = QPointer<HomePage>(home)](DownloadTaskPtr task) {
        if (home)
          home->addDownloadTask(task);
      });
  QObject::connect(management, &InstanceManagementPage::instancesChanged,
                   resourceDownload, &ResourceDownloadPage::reloadInstances);
  QObject::connect(home, &HomePage::gameDirectorySaved, resourceDownload, &ResourceDownloadPage::reloadInstances);
  tabManager.createTab("资源下载", resourceDownload);
  QObject::connect(management, &InstanceManagementPage::downloadModsRequested,
                   resourceDownload, [&tabManager, resourceDownload, management](const QString &dir) {
    if (resourceDownload->selectInstance(dir))
      tabManager.selectTab(resourceDownload);
    else
      QMessageBox::information(management, QObject::tr("下载模组"), QObject::tr("资源下载页正忙或实例不可用，请稍后重试。"));
  });
  QObject::connect(resourceDownload, &ResourceDownloadPage::modsChanged,
                   management, &InstanceManagementPage::refreshMods);
  tabManager.createTab("依赖预览", createModDependencyPreview());
  auto *chat = new ChatPage(context.assistantSettings());
  chat->setInstanceSource([&context] { return zml::agent::instanceTargets(context); });
  QObject::connect(management, &InstanceManagementPage::instancesChanged, chat, &ChatPage::reloadInstances);
  QObject::connect(home, &HomePage::gameDirectorySaved, chat, &ChatPage::reloadInstances);
  tabManager.createTab("助手", chat);
  MainWindow mainWindow(tabManager);
  mainWindow.show();
  if (context.requireInit) QTimer::singleShot(0, home, &HomePage::openLauncherSettings);
  return app.exec();
}
