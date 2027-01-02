#include "Download/DownloadManager.hpp"
#include "VersionAssistantInternal_p.hpp"
#include <algorithm>

namespace zml::agent::detail::versions {
QJsonObject unavailable() {
  return error(QCoreApplication::translate(
      "Agent", "当前实例缺少安装服务或可用版本，请先检查基本设置。"));
}
QJsonObject invalid() {
  return error(QCoreApplication::translate(
      "Agent", "请核对操作所需的参数和版本，不要混用不同操作的字段。"));
}
QJsonObject stale() {
  return error(QCoreApplication::translate(
      "Agent", "实例、运行时或版本信息已失效，请刷新后重新查询。"));
}

namespace {
QJsonObject local(const Scope &scope, const QJsonObject &args,
                  std::stop_token token) {
  if (!scope.valid() || token.stop_requested())
    return stale();
  const auto action = args["action"].toString("java");
  const int offset = args["offset"].toInt();
  if (action == "java")
    return javaOptions(scope, offset, token);
  if (action == "repair") {
    if (args.contains("offset"))
      return invalid();
    if (!scope.current)
      return unavailable();
    auto version = inspectVersion(scope, *scope.current);
    return version ? repairPlan(scope, *version, token) : stale();
  }
  QJsonArray rows;
  QSet<VersionSpec> listed;
  int total = 0;
  for (const auto &item : scope.installed) {
    if (token.stop_requested())
      return stale();
    if (!item.canUseForIndependentInstance() || listed.contains(item.spec))
      continue;
    // initializeInstances
    // 按扫描顺序匹配，不能把同规格的另一份目录当作可选目标。
    listed.insert(item.spec);
    if (total < offset) {
      ++total;
      continue;
    }
    if (rows.size() >= 16) {
      ++total;
      continue;
    }
    QJsonObject row = describe(item.spec);
    const auto version = inspectVersion(scope, item);
    row["verifiedMetadata"] = version.has_value();
    item.javaRequirement().describe(row);
    row["current"] = !scope.asVersion && scope.current &&
                     item.directory.absolutePath() == scope.current->directory.absolutePath() &&
                     sameSpec(item.spec, scope.required);
    if (version && !scope.asVersion && !row["current"].toBool())
      row["versionRef"] = "v" + version->stamp;
    rows.append(row);
    ++total;
  }
  QJsonObject result{{"entries", rows},
                     {"total", total},
                     {"canSwitch", !scope.asVersion},
                     {"verifiedDependencies", false}};
  if (offset + rows.size() < total)
    result["nextOffset"] = offset + rows.size();
  return result;
}

Review makePlan(Bound scope, bool runtime, const QJsonObject &args,
                std::stop_token token) {
  auto settings = readSettings(*scope);
  if (!settings || token.stop_requested())
    return std::unexpected(stale());
  const auto action = args["action"].toString();
  Plan plan{scope, action, std::move(*settings)};
  if (runtime) {
    if (action == "install_java" ||
        (action == "select_java" && args["javaRef"] != "auto")) {
      if (!scope->current)
        return std::unexpected(unavailable());
      plan.dependency = inspectVersion(*scope, *scope->current);
      if (!plan.dependency ||
          !sameSpec(scope->required, plan.dependency->version.spec))
        return std::unexpected(stale());
    }
    const auto prepared = configure(plan, args);
    if (!prepared)
      return std::unexpected(prepared.error());
  } else if (action == "repair" && args.size() == 1) {
    if (!scope->current || !scope->bind)
      return std::unexpected(unavailable());
    plan.dependency = inspectVersion(*scope, *scope->current);
    if (!plan.dependency)
      return std::unexpected(stale());
    const auto check = repairPlan(*scope, *plan.dependency, token);
    if (check.contains("error"))
      return std::unexpected(check);
    if (!check["repairCandidates"].toInteger())
      return std::unexpected(
          QJsonObject{{"status", "unchanged"}, {"changed", false},
                      {"localClientMismatch", check["localClientMismatch"]}});
    if (!check["canRepair"].toBool())
      return std::unexpected(error(QCoreApplication::translate(
          "Agent", "清单中有缺少来源或不支持的依赖，未提交下载。请检查加载器或"
                   "本地备份。")));
    plan.summary = check;
    plan.summary.remove("previewOnly");
    plan.title = QCoreApplication::translate("Agent", "修复当前版本的依赖");
    plan.details = QCoreApplication::translate(
                       "Agent", "%1\n已检查 %2 个文件，%3 个缺失或校验失败。"
                                "仅修复本版本的客户端和共享依赖，同一游戏目录的"
                                "其他实例也可能使用这些缓存。"
                                "不会启动游戏或运行模组。")
                       .arg(label(scope->required),
                            QString::number(check["total"].toInteger()),
                            QString::number(check["missingOrInvalid"].toInteger()));
    if (check["localClientMismatch"].toBool())
      plan.details = QCoreApplication::translate(
          "Agent", "%1\n此版本的本地客户端 JAR 与清单不符，可能经过自定义修改。"
                   "将保留该文件，只修复其余 %2 个依赖。共享依赖可能供其他实例使用。"
                   "不会启动游戏或运行模组。")
                         .arg(label(scope->required),
                              QString::number(check["repairCandidates"].toInteger()));
    if (check["assetIndexMissing"].toBool())
      plan.details += QCoreApplication::translate(
          "Agent", "\n资源索引需要补装，下载后才可确定其余资源的数量。");
    plan.confirm = QCoreApplication::translate("Agent", "确认下载并修复");
  } else if (!scope->asVersion && args.size() == 2 &&
             (action == "switch" || action == "install")) {
    VersionSpec target;
    if (action == "switch" && args.contains("versionRef")) {
      plan.dependency = resolve(*scope, args["versionRef"].toString(), token);
      if (!plan.dependency || token.stop_requested())
        return std::unexpected(stale());
      target = plan.dependency->version.spec;
      if (sameSpec(scope->required, target) && scope->current)
        return std::unexpected(
            QJsonObject{{"status", "unchanged"}, {"changed", false}});
      plan.title = QCoreApplication::translate("Agent", "切换本地托管版本");
      plan.confirm = QCoreApplication::translate("Agent", "确认切换");
    } else if (action == "install" && args.contains("installRef") &&
               scope->bind) {
      plan.install = scope->catalog->lookup(args["installRef"].toString());
      if (!plan.install)
        return std::unexpected(stale());
      target = plan.install->spec;
      plan.title =
          QCoreApplication::translate("Agent", "安装并切换 Minecraft 版本");
      plan.confirm = QCoreApplication::translate("Agent", "确认安装并切换");
    } else {
      return std::unexpected(invalid());
    }
    plan.summary = describe(target, plan.install.has_value());
    plan.details =
        QCoreApplication::translate(
            "Agent", "%1 → %2\n只更改本实例的版本关联。保留模组和世界文件，"
                     "新版本可能与它们不兼容，建议先保存快照。不会启动游戏。")
            .arg(label(scope->required),
                 label(target, plan.install.has_value()));
    if (plan.install) {
      plan.details += QCoreApplication::translate(
          "Agent", "\n将联网复核版本清单，通过下载中心安装托管版本及共享资源。"
                   "失败或中断后，已校验的缓存可能保留。");
      const auto key = plan.install->loader;
      if (key == "forge" || key == "neoforge" || key == "cleanroomloader")
        plan.details += QCoreApplication::translate(
            "Agent", "\n此加载器可能调用 Java "
                     "执行经安装器校验的官方客户端处理器，请只批准可信版本。");
    } else {
      plan.details += QCoreApplication::translate(
          "Agent", "\n仅使用本地版本，不联网。缺少依赖时请另行检查和修复。");
      const int required = plan.dependency->version.requiredJavaMajorVersion();
      plan.dependency->version.javaRequirement().describe(plan.summary);
      if (required > 0)
        plan.details +=
            QCoreApplication::translate(
                "Agent", "\n需要 Java %1。当前 Java 选择保持不变。")
                .arg(plan.dependency->version.javaRequirement().label());
    }
  } else {
    return std::unexpected(invalid());
  }
  if (token.stop_requested() || !scope->valid())
    return std::unexpected(stale());
  // 审批闭包只保留复核用的摘要，不保留配置原文。
  plan.before.config = {};
  plan.before.arguments = {};
  return review(std::move(plan));
}

ToolSpec runtimeTool(Bound scope) {
  QStringList choices{"select_java", "jvm", "native"};
  QList<ToolField> fields{
      {"javaRef", QStringLiteral("select_java 仅接受 javaRef 或 auto 恢复自动"),
       TextField{21}},
      {"initialMiB", QStringLiteral("jvm 初始内存，0 恢复默认"),
       IntegerField{0, 1048576}},
      {"maximumMiB", QStringLiteral("jvm 最大内存，0 恢复默认"),
       IntegerField{0, 1048576}},
      {"collector", QStringLiteral("jvm 回收器"),
       ChoiceField{
           {"default", "G1", "ZGC", "Parallel", "Serial", "Shenandoah"}}},
      {"enabled", QStringLiteral("native 是否启用 GraalVM 原生镜像"),
       ChoiceField{{"yes", "no"}}}};
  if (scope->recommended) {
    choices.append("install_java");
    fields.append(
        {"major",
         QStringLiteral(
             "install_java 仅接受 installableMajors 中的版本，默认推荐版"),
         IntegerField{8, 99}});
  }
  fields.prepend({"action", QStringLiteral("每次只处理一种设置"),
                  ChoiceField{choices}, true});
  return {
      "manage_runtime",
      QCoreApplication::translate("Agent", "管理 Java 和启动设置"),
      QStringLiteral(
          "单独调用，审批后只修改当前实例。先用 check_java 和 version_options。"
          "jvm 只改指定内存或 GC，不接受自由参数。install_java 安装并选用。"
          "native 只切换 GraalVM 偏好。单次 process 或 jni 用 control_run。"),
      QCoreApplication::translate(
          "Agent", "先看看可用的 Java，再帮我调整这个实例的内存。"),
      fields,
      {},
      [scope](const auto &args, auto token) {
        return makePlan(scope, true, args, token);
      }};
}

ToolSpec versionTool(Bound scope) {
  QStringList choices;
  QList<ToolField> fields;
  if (!scope->asVersion) {
    choices.append("switch");
    fields.append(
        {"versionRef",
         QStringLiteral("switch 使用 version_options 的本地 versionRef"),
         TextField{21}});
    if (scope->downloads && scope->bind) {
      choices.append("install");
      fields.append(
          {"installRef",
           QStringLiteral("install 使用本轮 version_catalog 返回的 installRef"),
           TextField{21}});
    }
  }
  if (scope->downloads && scope->bind && scope->current)
    choices.append("repair");
  fields.prepend({"action", QStringLiteral("只做一项操作，repair 不传其他参数"),
                  ChoiceField{choices}, true});
  return {
      "manage_version",
      QCoreApplication::translate("Agent", "管理 Minecraft 与依赖"),
      QStringLiteral(
          "单独调用。审批后切换到本地托管版本、安装并切换到指定版本和单加载器，"
          "或仅修复当前版本的客户端和依赖。不会启动游戏。用 version_options "
          "预览。"),
      QCoreApplication::translate("Agent",
                                  "预览缺失依赖和修复范围，确认后再修复。"),
      fields,
      {},
      [scope](const auto &args, auto token) {
        return makePlan(scope, false, args, token);
      }};
}
} // namespace
} // namespace zml::agent::detail::versions

namespace zml::agent::detail {
QList<ToolSpec> versionTools(const InstanceTarget &target,
                             const DotMinecraft &root, const Instance &instance,
                             const ModServices &downloads,
                             const InstanceServices &services,
                             BindInstallChecks bind, BindJavaCheck bindJava) {
  using namespace versions;
  const auto rootId =
      directoryIdentity(QFileInfo(root.dotMinecraftDirectory.absolutePath())
                            .filesystemFilePath());
  if (!rootId || !target.identity ||
      instance.directory.absolutePath() != target.directory ||
      instance.name() != target.name ||
      instance.config != instance.directory.filePath("zml/config.json"))
    return {};
  auto &context = root.appContext.get();
  const auto &version = instance.usingVersion;
  std::optional<Target> recommended;
  const auto &profile = context.launcherProfileDir;
  const auto profileId =
      directoryIdentity(QFileInfo(profile.absolutePath()).filesystemFilePath());
  if (bindJava && version && downloads.downloads &&
      version->requiredJavaMajorVersion() > 0 && profileId &&
      profile.isAbsolute() && !profile.isRoot() &&
      context.javaConfig == profile.filePath("java.json"))
    if (auto platform =
            java::targetFor(context, version->javaRequirement()))
      recommended = *platform;
  Bound scope = std::make_shared<Scope>(
      Scope{Folder(target),
            root.dotMinecraftDirectory,
            *rootId,
            target.name,
            root.launchMode,
            instance.selectedJvm,
            context.cpuArch,
            instance.versionAsInstance,
            instance.useGraalVM,
            instance.requiredVersion,
            version,
            root.versions,
            context.jvmList,
            instance.jvmArguments,
            recommended,
            &context,
            downloads.downloads,
            downloads.taskAdded,
            services.instancesChanged,
            downloads.downloads ? bind : nullptr,
            bindJava,
            profile,
            profileId ? std::optional(*profileId) : std::nullopt,
            std::make_shared<Catalog>()});
  if (!scope->valid())
    return {};
  QList<ToolSpec> tools{
      {"version_options",
       QCoreApplication::translate("Agent", "检查兼容版本和修复范围"),
       QStringLiteral("只读本机。java 列已登记兼容 Java "
                      "和可安装主版本，installed 列同根托管版本，"
                      "repair 预览平台依赖和缺失情况，不下载。启动配置摘要用 "
                      "check_java。"),
       QCoreApplication::translate(
           "Agent", "查一下当前版本可用的 Java 和本地托管版本。"),
       {{"action", QStringLiteral("默认 java"),
         ChoiceField{{"java", "installed", "repair"}}},
        offsetField()},
       [scope](const auto &args, auto token) {
         return local(*scope, args, token);
       }}};
  if (scope->downloads) {
    tools.append(catalogTool(scope));
    tools.append(statusTool(scope));
  }
  if (scope->folder.reserveFiles) {
    tools.append(runtimeTool(scope));
    if (!scope->asVersion ||
        (scope->downloads && scope->bind && scope->current))
      tools.append(versionTool(scope));
  }
  return tools;
}
} // namespace zml::agent::detail
