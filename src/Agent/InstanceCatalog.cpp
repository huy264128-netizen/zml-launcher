#include "Agent/InstanceTools.hpp"
#include "AppContext/JvmScanner.hpp"

namespace zml::agent {
QList<InstanceTarget> instanceTargets(const AppContext &context) {
  QList<InstanceTarget> result;
  for (const auto &root : context.minecraftDirs) {
    for (const auto &instance : root.instances) {
      const auto version = instance.usingVersion;
      const auto &spec = version ? version->spec : instance.requiredVersion;
      QJsonObject loaders;
      auto add = [&](QString name, const QString &value) {
        if (!value.isEmpty())
          loaders[name] = value;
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
      target.directory = instance.directory.absolutePath();
      target.name = instance.name();
      target.minecraft = spec.minecraftVersion;
      target.info = {{"name", target.name},
                     {"minecraft", target.minecraft},
                     {"loaders", loaders},
                     {"versionLoaded", version && version->isLoaded()},
                     {"versionAsInstance", instance.versionAsInstance},
                     {"launchMode", root.launchMode},
                     {"customJvmArgumentGroups", instance.jvmArguments.size()}};
      target.java = [required, selected = instance.selectedJvm,
                     preferred = context.settings.preferredJava,
                     runtimes = context.jvmList, arch = context.cpuArch] {
        QJsonObject report{{"automatic", selected.isEmpty()},
                           {"architecture", arch}};
        if (required <= 0) {
          report["status"] = "未知 Java 要求，请先检查版本关联";
          return report;
        }
        report["requiredMajor"] = required;
        const auto path = selected.isEmpty() ? preferred : selected;
        std::optional<jvmInfo> match;
        if (!path.isEmpty())
          match =
              JvmScanner::selectBest({{QDir(path), {}, {}}}, required, arch);
        if (!match && selected.isEmpty())
          match = JvmScanner::selectBest(runtimes, required, arch);
        report["compatibleRuntimeFound"] = bool(match);
        if (match)
          report["matchedMajor"] =
              JvmScanner::parseMajorVersion(match->version);
        else if (!selected.isEmpty()) {
          if (auto runtime = JvmScanner::inspect(QDir(selected)))
            report["selectedMajor"] =
                JvmScanner::parseMajorVersion(runtime->version);
        }
        return report;
      };
      if (instance.mods.isInitialized())
        target.mods = [index = instance.mods] { return index.records(); };
      result.append(std::move(target));
    }
  }
  return result;
}
} // namespace zml::agent
