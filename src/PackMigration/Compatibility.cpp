#include "InstallVersion/GameInstaller.hpp"
#include "Migration_p.hpp"
#include "ModLibrary/ModMetadata.hpp"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QVersionNumber>

namespace PackMigration {
namespace {
// 只检查能明确判定的数字比较、通配后缀和单区间。不展开传递依赖或猜测预发布排序。
std::optional<bool> matches(const QString &version, const QString &range) {
  if (range.isEmpty() || range == "*")
    return true;
  if (version.isEmpty() || range.size() >= 96)
    return {};
  const auto number = [](const QString &text) {
    qsizetype end = 0;
    const auto value = QVersionNumber::fromString(text, &end);
    if (value.isNull() || end != text.size())
      return QVersionNumber{};
    const auto normalized = value.normalized();
    return normalized.isNull() ? QVersionNumber(0) : normalized;
  };
  const auto actual = number(version);
  if (actual.isNull())
    return {};
  if (range.contains('|')) {
    bool unknown = false;
    for (const auto &option : range.split('|')) {
      if (option.trimmed().isEmpty())
        return {};
      const auto ok = matches(version, option.trimmed());
      if (ok.value_or(false))
        return true;
      unknown |= !ok.has_value();
    }
    return unknown ? std::optional<bool>() : std::optional<bool>(false);
  }
  if ((range.startsWith('[') || range.startsWith('(')) &&
      (range.endsWith(']') || range.endsWith(')'))) {
    const auto bounds = range.mid(1, range.size() - 2).split(',');
    if (bounds.size() == 1 && range.startsWith('[') && range.endsWith(']') &&
        !number(bounds.first()).isNull())
      return actual == number(bounds.first());
    if (bounds.size() != 2)
      return {};
    for (int i = 0; i < 2; ++i) {
      const auto limit = bounds[i].trimmed();
      if (limit.isEmpty())
        continue;
      const auto bound = number(limit);
      if (bound.isNull())
        return {};
      if (!i ? (range.startsWith('[') ? actual < bound : actual <= bound)
             : (range.endsWith(']') ? actual > bound : actual >= bound))
        return false;
    }
    return true;
  }
  static const QRegularExpression comparator(
      QStringLiteral(R"(\A(>=|<=|>|<|=)?(\d+(?:\.\d+)*)(\.[*xX])?\z)"));
  const auto terms = range.simplified().split(' ');
  for (const auto &term : terms) {
    const auto parsed = comparator.match(term);
    if (!parsed.hasMatch())
      return {};
    const auto op = parsed.captured(1);
    const auto digits = parsed.captured(2);
    if (!parsed.captured(3).isEmpty()) {
      if (!op.isEmpty() && op != "=")
        return {};
      if (version != digits && !version.startsWith(digits + '.'))
        return false;
      continue;
    }
    const auto bound = number(digits);
    if (bound.isNull())
      return {};
    if ((op == ">" && actual <= bound) || (op == ">=" && actual < bound) ||
        (op == "<" && actual >= bound) || (op == "<=" && actual > bound) ||
        ((op.isEmpty() || op == "=") && actual != bound))
      return false;
  }
  return true;
}
} // namespace

void checkJars(const VersionSpec &target, const QMap<QString, QString> &jars,
               QStringList &blockers, QStringList &warnings,
               const Cancellation &cancel) {
  const auto wanted = loader(target);
  QMap<QString, QString> versions{{"minecraft", target.minecraftVersion}};
  const QMap<QString, QString> loaders{{"fabricloader", target.fabricVersion},
                                       {"quilt_loader", target.quiltVersion},
                                       {"forge", target.forgeVersion},
                                       {"neoforge", target.neoforgeVersion}};
  for (auto it = loaders.begin(); it != loaders.end(); ++it)
    if (!it.value().isEmpty())
      versions.insert(it.key(), it.value());

  QMap<QString, ModMetadata> inspected;
  for (auto it = jars.begin(); it != jars.end(); ++it) {
    checkCancel(cancel);
    const auto metadata = readModMetadata(it.value(), true);
    if (!metadata) {
      blockers << QCoreApplication::translate("PackMigration", "无法读取模组 JAR：%1").arg(it.key());
      continue;
    }
    auto family = metadata->loader;
    if (family == "legacy_forge")
      family = "forge";
    if (family.isEmpty())
      warnings << QCoreApplication::translate("PackMigration", "未识别模组加载器：%1").arg(it.key());
    else if (family != wanted)
      blockers << QCoreApplication::translate("PackMigration", "%1 声明 %2，与目标 %3 不符。")
                      .arg(it.key(), family, wanted);
    for (const auto &id : metadata->modIds) {
      if (versions.contains(id))
        blockers << QCoreApplication::translate("PackMigration", "重复的模组 ID：%1").arg(id);
      // 多 ID JAR 只为首项提供可靠的版本号。
      versions.insert(id, id == metadata->modIds.first() ? metadata->version
                                                         : QString{});
    }
    inspected.insert(it.key(), *metadata);
  }
  int uncertain = 0;
  for (auto it = inspected.cbegin(); it != inspected.cend(); ++it) {
    for (const auto &relation : it->relations) {
      const bool required = relation.kind == "required";
      if (!required && relation.kind != "incompatible")
        continue;
      const auto &id = relation.id;
      if (!versions.contains(id)) {
        if (required && loaders.contains(id))
          blockers << it.key() + QCoreApplication::translate("PackMigration", " 要求其他加载器：%1").arg(id);
        else if (required)
          ++uncertain;
        continue;
      }
      const auto ok =
          matches(versions.value(id), relation.versionRange.trimmed());
      if (!ok)
        ++uncertain;
      else if (*ok != required)
        blockers << QCoreApplication::translate("PackMigration", "%1 与 %2 %3 冲突（%4 %5）。")
                        .arg(it.key(), id, versions.value(id),
                             required ? QCoreApplication::translate("PackMigration", "需要") : QCoreApplication::translate("PackMigration", "排斥"), relation.versionRange);
    }
  }
  if (uncertain)
    warnings << QCoreApplication::translate("PackMigration",
                    "%1 条依赖无法从顶层清单判定，可能涉及内嵌模组、Java "
                    "或复杂版本范围。")
                    .arg(uncertain);
}

void verifyRuntimeMetadata(const QDir &root, Version version,
                           VersionSpec target) {
  const auto folder = version.directory;
  require(QFileInfo(folder.absolutePath()).dir().absolutePath() ==
              root.absoluteFilePath("versions"),
          QCoreApplication::translate("PackMigration", "托管环境不在本游戏目录内。"));
  fs::checkDirectory(QDir(root.filePath("versions")));
  fs::checkDirectory(folder);
  fs::checkParents(folder, "zml/version.json");
  require(!fs::link(QFileInfo(folder.filePath("zml/version.json"))) &&
              !fs::link(QFileInfo(folder.filePath(folder.dirName() + ".json"))),
          QCoreApplication::translate("PackMigration", "托管版本路径包含链接。"));
  target.managed = true;
  const auto expected = version.resolvedJson();
  const auto loaded = version.loadJson();
  require(loaded && version.canUseForIndependentInstance() &&
              version.spec == target && version.resolvedJson() == expected,
          QCoreApplication::translate("PackMigration", "托管环境已变化或与目标清单不匹配，请重新检查。"));
}

void verifyRuntime(const QDir &root, const Version &version,
                   const VersionSpec &target, const Cancellation &cancel) {
  checkCancel(cancel);
  verifyRuntimeMetadata(root, version, target);
  const auto report =
      checked(GameInstaller::checkInstallation(root, version, cancel));
  require(
      report.invalid == 0,
      QCoreApplication::translate("PackMigration", "托管版本有 %1 个文件缺失或校验失败，请先从首页修复。%2")
          .arg(report.invalid)
          .arg(report.examples.join(", ")));
}
} // namespace PackMigration
