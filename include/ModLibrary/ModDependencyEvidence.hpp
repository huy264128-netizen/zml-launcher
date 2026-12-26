#pragma once

#include "ModLibrary/InstanceModManager.hpp"
#include "ModLibrary/ModMetadata.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QVersionNumber>
#include <stop_token>

namespace ModDependencyAudit {
using Kind = ModDependency::Kind;

namespace detail {
// 空 sourceId 只用于清单 ID。平台 ID 区分大小写，不能与清单 ID 互认。
struct Relation {
  Kind kind;
  ModRef target;
  QString range;
};

struct File {
  InstalledModRecord record;
  QStringList provides;
  QString version;
  QList<Relation> relations;
  QStringList unknown;
  bool after = false;
};

enum class Match { No, Unknown, Yes };

// 只核对单一数字版本、比较符和简单 Maven 区间。其余表达式保留原文。
inline Match versionMatch(const QString &version, const QString &constraint) {
  const auto range = constraint.trimmed();
  if (range.isEmpty() || range == "*")
    return Match::Yes;
  const auto number = [](const QString &text) {
    qsizetype end = 0;
    const auto value = QVersionNumber::fromString(text, &end);
    return end == text.size() ? value : QVersionNumber{};
  };
  const auto actual = number(version);
  if (actual.isNull())
    return Match::Unknown;
  const auto compare = [&](QString text, const QString &op) {
    const auto required = number(text.trimmed());
    if (required.isNull())
      return Match::Unknown;
    const auto order =
        QVersionNumber::compare(actual.normalized(), required.normalized());
    const bool matches = op == ">="   ? order >= 0
                         : op == "<=" ? order <= 0
                         : op == ">"  ? order > 0
                         : op == "<"  ? order < 0
                                      : order == 0;
    return matches ? Match::Yes : Match::No;
  };
  if ((range.startsWith('[') || range.startsWith('(')) &&
      (range.endsWith(']') || range.endsWith(')'))) {
    const auto ends = range.mid(1, range.size() - 2).split(',');
    if (ends.size() == 1 && range.startsWith('[') && range.endsWith(']'))
      return compare(ends.front(), "=");
    if (ends.size() != 2)
      return Match::Unknown;
    const auto lower =
        ends[0].trimmed().isEmpty()
            ? Match::Yes
            : compare(ends[0], range.front() == '[' ? ">=" : ">");
    const auto upper = ends[1].trimmed().isEmpty()
                           ? Match::Yes
                           : compare(ends[1], range.back() == ']' ? "<=" : "<");
    if (lower == Match::Unknown || upper == Match::Unknown)
      return Match::Unknown;
    return lower == Match::Yes && upper == Match::Yes ? Match::Yes : Match::No;
  }
  for (const QString op : {">=", "<=", ">", "<", "="})
    if (range.startsWith(op))
      return compare(range.mid(op.size()), op);
  return compare(range, "=");
}

inline Match matches(const File &provider, const Relation &relation) {
  const auto &ref = relation.target;
  if (!ref.sourceId.isEmpty()) {
    if (ref.releaseId.isEmpty() || ref.releaseId == provider.record.releaseId)
      return Match::Yes;
    return provider.record.releaseId.isEmpty() ? Match::Unknown : Match::No;
  }
  // 多 ID JAR 的清单只返回一个版本。不能把首项版本当作所有别名的版本。
  const auto version = provider.provides.value(0) == ref.projectId
                           ? provider.version
                           : QString{};
  return versionMatch(version, relation.range);
}

inline bool matchesFile(const InstalledModInfo &item, const ModRelease &release,
                        std::stop_token stop) {
  QHash<QString, QString> hashes;
  for (const auto &file : release.files) {
    if (file.size >= 0 && file.size != item.record.fileSize)
      continue;
    bool checked = false, valid = true;
    for (const QString algorithm : {"sha512", "sha256", "sha1"}) {
      if (!file.hashes.contains(algorithm))
        continue;
      if (!hashes.contains(algorithm)) {
        QFile jar(item.absolutePath);
        if (!jar.open(QIODevice::ReadOnly))
          return false;
        QCryptographicHash hash(
            algorithm == "sha512"   ? QCryptographicHash::Sha512
            : algorithm == "sha256" ? QCryptographicHash::Sha256
                                    : QCryptographicHash::Sha1);
        while (!jar.atEnd()) {
          if (stop.stop_requested())
            return false;
          const auto block = jar.read(256 * 1024);
          if (block.isEmpty())
            return false;
          hash.addData(block);
        }
        if (jar.error() != QFileDevice::NoError ||
            jar.pos() != item.record.fileSize)
          return false;
        hashes.insert(algorithm, QString::fromLatin1(hash.result().toHex()));
      }
      checked = true;
      if (hashes.value(algorithm) != file.hashes.value(algorithm).toLower()) {
        valid = false;
        break;
      }
    }
    if (valid && checked)
      return true;
  }
  return false;
}

// 仅消费调用方已取得的可信平台记录。没有精确发布和文件摘要时不推断关系。
inline bool addPlatform(File &file, const InstalledModInfo &item,
                        const QList<ModInfo> &trusted, std::stop_token stop) {
  const auto &rec = item.record;
  if ((rec.sourceId != "modrinth" && rec.sourceId != "curseforge") ||
      rec.projectId.isEmpty() || rec.releaseId.isEmpty())
    return false;
  for (const auto &info : trusted) {
    const auto &owner = info.project.ref;
    if (owner.sourceId != rec.sourceId || owner.projectId != rec.projectId ||
        info.project.kind != ResourceKind::Mod)
      continue;
    for (const auto &release : info.releases) {
      if (release.releaseId != rec.releaseId)
        continue;
      if (!release.dependencies || !matchesFile(item, release, stop)) {
        file.unknown << QCoreApplication::translate("ModLibrary", "平台依赖记录缺失或无法核对文件摘要");
        return false;
      }
      for (const auto &dep : *release.dependencies) {
        if (dep.kind == Kind::Embedded)
          continue;
        if (!dep.target || dep.target->sourceId != rec.sourceId ||
            (dep.target->projectId.isEmpty() &&
             dep.target->releaseId.isEmpty())) {
          file.unknown << QCoreApplication::translate("ModLibrary", "缺少可核对的同平台依赖 ID");
          continue;
        }
        file.relations.append({dep.kind, *dep.target, {}});
      }
      return true;
    }
  }
  return false;
}

inline void readManifest(File &file, const InstalledModInfo &item) {
  const auto metadata = readModMetadata(item.absolutePath, true);
  if (!metadata || metadata->modIds.isEmpty()) {
    file.unknown << QCoreApplication::translate("ModLibrary", "无法读取或识别顶层清单");
    return;
  }
  file.provides = metadata->modIds;
  file.version = metadata->version;
  if (metadata->loader == "legacy_forge" || metadata->relations.size() >= 128)
    file.unknown << QCoreApplication::translate("ModLibrary", "清单关系可能不完整");
  for (const auto &rel : metadata->relations) {
    const auto id = normalizeModId(rel.id);
    if (id.isEmpty())
      continue;
    const auto kind = rel.kind == "required"       ? Kind::Required
                      : rel.kind == "optional"     ? Kind::Optional
                      : rel.kind == "incompatible" ? Kind::Incompatible
                                                   : Kind::Unknown;
    file.relations.append({kind, {{}, id, {}}, rel.versionRange});
  }
}
} // namespace detail
} // namespace ModDependencyAudit
