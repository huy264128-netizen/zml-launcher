#include "AppContext/JvmScanner.hpp"
#include "VersionAssistant_p.hpp"
#include "GameRunner/RunSessionManager.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include "InstanceModTools_p.hpp"
#include "ResourceAssistant_p.hpp"
#include "../PackMigration/Migration_p.hpp"
#include "InstanceTools_p.hpp"
#include "DownloadAssistant_p.hpp"
#include "../Download/InstanceTaskObserver_p.hpp"
#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <stdexcept>

namespace zml::agent {

namespace {
QString loaderName(const VersionSpec &spec) {
  if (!spec.fabricVersion.isEmpty())
    return "fabric";
  if (!spec.quiltVersion.isEmpty())
    return "quilt";
  if (!spec.neoforgeVersion.isEmpty())
    return "neoforge";
  if (!spec.forgeVersion.isEmpty() || !spec.cleanroomLoaderVersion.isEmpty())
    return "forge";
  return {};
}

QJsonObject arguments(const Instance &instance) {
  QJsonObject result;
  QJsonArray notices;
  QStringList args;
  try {
    args = instance.getJvmArgs().toArgs();
  } catch (const std::invalid_argument &) {
    return detail::error(QCoreApplication::translate("Agent", "JVM 参数缺少值，请检查启动设置。"));
  }
  static const QRegularExpression heap(R"(\A-Xm([sx])(\d+)([kKmMgGtT]?)\z)");
  int collectorCount = 0, minCount = 0, maxCount = 0;
  for (const auto &group : instance.jvmArguments)
    for (const auto &value : group.arguments) {
      if (value.startsWith("-Xms"))
        ++minCount;
      if (value.startsWith("-Xmx"))
        ++maxCount;
      for (const auto &gc : jvmCollectors)
        if (value == QLatin1StringView(gc.option))
          ++collectorCount;
    }
  if (minCount > 1 || maxCount > 1 || collectorCount > 1)
    notices.append(QCoreApplication::translate("Agent", "内存大小或垃圾回收器有重复设置，启动器会忽略其中一部分。"));
  for (const auto &arg : args) {
    if (arg.startsWith("-Xmx") || arg.startsWith("-Xms")) {
      const auto match = heap.match(arg);
      const auto unit = match.captured(3).toLower();
      const auto scale = unit == "t"   ? 1048576.0
                         : unit == "g" ? 1024.0
                         : unit == "m" ? 1.0
                         : unit == "k" ? 1.0 / 1024
                                       : 1.0 / 1048576;
      const auto value = match.captured(2).toLongLong() * scale;
      if (value <= 0 || value > 8796093022207.0)
        notices.append(QCoreApplication::translate("Agent", "内存大小格式或范围异常。"));
      else
        result[match.captured(1) == "x" ? "maximumMiB" : "initialMiB"] = value;
    }
    for (const auto &gc : jvmCollectors)
      if (arg == QLatin1StringView(gc.option))
        result["gc"] = gc.label ? gc.label : "legacyOrExperimental";
  }
  if (result.contains("maximumMiB") &&
      result.value("initialMiB").toDouble() >
          result.value("maximumMiB").toDouble())
    notices.append(QCoreApplication::translate("Agent", "初始内存大于最大内存。"));
  result["warnings"] = notices;
  result["effectiveArgumentCount"] = args.size();
  return result;
}
} // namespace

QList<InstanceTarget> instanceTargets(const AppContext &context,
                                      ModServices sharedMods,
                                      InstanceServices services) {
  QList<InstanceTarget> result;
  for (const auto &root : context.minecraftDirs) {
    for (const auto &instance : root.instances) {
      const auto game = instance.directory;
      const auto parent = QFileInfo(game.absolutePath()).dir();
      const auto identity = directoryIdentity(
          QFileInfo(game.absolutePath()).filesystemFilePath());
      if (!identity || !game.isAbsolute() ||
          parent.dirName() !=
              (instance.versionAsInstance ? "versions" : "instances") ||
          !directoryIdentity(
              QFileInfo(parent.absolutePath()).filesystemFilePath()) ||
          QFileInfo(parent.absolutePath()).dir().canonicalPath() !=
              root.dotMinecraftDirectory.canonicalPath())
        continue;
      const auto version = instance.usingVersion;
      const auto &spec = version ? version->spec : instance.requiredVersion;
      QJsonObject loaders;
      auto add = [&](QString name, const QString &value) {
        if (!value.isEmpty())
          loaders[name] = detail::publicLabel(value);
      };
      add("Forge", spec.forgeVersion);
      add("NeoForge", spec.neoforgeVersion);
      add("Fabric", spec.fabricVersion);
      add("Quilt", spec.quiltVersion);
      add("OptiFine", spec.optifineVersion);
      add("LiteLoader", spec.liteloaderVersion);
      add("Rift", spec.riftVersion);
      add("Cleanroom", spec.cleanroomLoaderVersion);
      const int required = version ? version->requiredJavaMajorVersion() : 0;
      InstanceTarget target;
      target.identity = *identity;
      target.directory = instance.directory.absolutePath();
      target.name = instance.name();
      target.minecraft = spec.minecraftVersion;
      target.info = {{"name", detail::publicLabel(target.name)},
                     {"minecraft", detail::publicLabel(target.minecraft)},
                     {"loaders", loaders},
                     {"versionLoaded", version && version->isLoaded()},
                     {"versionAsInstance", instance.versionAsInstance},
                     {"launchMode", detail::publicLabel(root.launchMode)},
                     {"nativeImageRequested", instance.useGraalVM},
                     {"managed", version && version->IsManaged},
                     {"versionError", instance.versionError.has_value()},
                     {"customJvmArgumentGroups", instance.jvmArguments.size()}};
      target.java = [required, requirement = version ? version->javaRequirement() : JavaRequirement{},
                     selected = instance.selectedJvm,
                     preferred = context.settings.preferredJava,
                     runtimes = context.jvmList, arch = context.cpuArch,
                     mode = detail::publicLabel(root.launchMode),
                     native = instance.useGraalVM,
                     autoInstall = context.settings.autoInstallJava,
                     custom = arguments(instance)] {
        QJsonObject report{{"automatic", selected.isEmpty()},
                           {"architecture", detail::publicLabel(arch)},
                           {"jvmOptions", custom},
                           {"backend", mode},
                           {"nativeImageRequested", native},
                           {"autoInstallJava", autoInstall}};
        if (required <= 0) {
          report["status"] = QCoreApplication::translate("Agent", "暂时无法确定所需的 Java 版本，请先检查实例关联的游戏版本");
          return report;
        }
        requirement.describe(report);
        const auto path = selected.isEmpty() ? preferred : selected;
        std::optional<jvmInfo> match;
        if (!path.isEmpty())
          match =
              JvmScanner::selectBest({{QDir(path), {}, {}}}, requirement, arch);
        if (!match && selected.isEmpty())
          match = JvmScanner::selectBest(runtimes, requirement, arch);
        report["compatibleRuntimeFound"] = bool(match);
        if (match) {
          report["matchedMajor"] =
              JvmScanner::parseMajorVersion(match->version);
          if (native)
            report["matchedRuntimeHasNativeBuilder"] =
                !JvmScanner::nativeImageBuilder(match->path).isEmpty();
        } else if (!selected.isEmpty()) {
          if (auto runtime = JvmScanner::inspect(QDir(selected)))
            report["selectedMajor"] =
                JvmScanner::parseMajorVersion(runtime->version);
        }
        return report;
      };
      target.installation = [version, libraryRoot = root.dotMinecraftDirectory,
                             asVersion = instance.versionAsInstance,
                             requiredSpec = instance.requiredVersion](
                                const QJsonObject &,
                                std::stop_token token) -> QJsonObject {
        if (!version || !version->isLoaded())
          return detail::error(
              QCoreApplication::translate("Agent", "此实例没有可用的关联版本。请检查版本配置文件（JSON）、父版本和托管版本。"));
        auto actual = version->spec, expected = requiredSpec;
        actual.managed = expected.managed = false;
        if (!asVersion &&
            (!version->canUseForIndependentInstance() || !(actual == expected)))
          return detail::error(
              QCoreApplication::translate("Agent", "关联版本与实例要求不匹配，请在首页「基本设置」中重新核对。"));
        auto flag = std::make_shared<std::atomic_bool>(false);
        std::stop_callback stop(token, [flag] { flag->store(true); });
        const auto check =
            GameInstaller::checkInstallation(libraryRoot, *version, flag);
        if (!check)
          return detail::error(QCoreApplication::translate("Agent", "校验中断或版本清单不可用，请打开启动诊断。"));
        QJsonArray examples;
        for (const auto &file : check->examples)
          if (!file.startsWith("assets/objects/"))
            examples.append(detail::publicLabel(QFileInfo(file).fileName()));
        QJsonObject result{{"total", check->total},
                           {"missingOrInvalid", check->invalid},
                           {"localClientMismatch", check->localClientMismatch},
                           {"repairCandidates", check->repairCandidates()},
                           {"assetIndexMissing", check->assetIndexMissing},
                           {"unavailable", check->unavailable},
                           {"examples", examples},
                           {"downloaded", false}};
        if (check->invalid)
          result["nextStep"] =
              check->unavailable
                  ? QCoreApplication::translate("Agent", "存在没有下载来源的文件，请核对加载器或本地备份。")
                  : QCoreApplication::translate("Agent", "在首页选中该实例，打开「运行管理 → 启动诊断」检查并修复缺失的文件。");
        if (check->localClientMismatch)
          result["nextStep"] = QCoreApplication::translate(
              "Agent", "本地客户端 JAR 与清单不符。修复会保留该文件，请自行核对定制版本来源和备份。");
        return result;
      };
      auto mods = sharedMods;
      if (mods.downloads) {
        target.downloadExtensions = detail::downloadTools(target, *mods.downloads);
        mods.taskAdded = downloads::forInstance(*mods.downloads, game, mods.taskAdded);
      }
      target.reserveFiles = [directory = root.dotMinecraftDirectory, game] {
        return RunSessionManager::reserve(directory, game).value_or(nullptr);
      };
      target.versionExtensions = detail::versionTools(
          target, root, instance, mods, services,
          [](GameInstaller &installer, std::function<bool(const Version &)> repair,
             std::function<bool(const QUrl &)> source) {
            installer.approveRepair = std::move(repair);
            installer.approveSource = std::move(source);
          },
          [](java::JavaRuntimeInstaller &installer, std::function<bool()> check) {
            installer.approveRegistration = std::move(check);
          });
      detail::attachInventory(target, root.modLibrary());
      detail::attachInstanceActions(target, services);
      if (services.sessions)
        detail::attachRuntime(target, context, instance, services);
      const ModUpdate::Target snapshot{
          root.dotMinecraftDirectory, game, root.modHashIndex, instance.mods,
          spec, loaderName(spec), instance.versionAsInstance, target.identity};
      detail::attachModTools(target, snapshot, mods, PackMigration::checkJars);
      target.resourceExtensions = detail::resources::tools(
          snapshot, mods, [game, library = root.modLibrary()](detail::resources::Guard guard) {
            return InstanceResources(game, library, std::move(guard));
          });
      result.append(std::move(target));
    }
  }
  return result;
}
} // namespace zml::agent
