#include "StorageAudit_p.hpp"
#include "ModLibrary/InstanceMods.hpp"

#include <QCoreApplication>
#include <QRegularExpression>
#include <limits>

namespace zml::storage::detail {
namespace {
void sum(qint64 &total, qint64 bytes) {
  require(bytes >= 0 && bytes <= std::numeric_limits<qint64>::max() - total,
          QCoreApplication::translate("Storage", "文件统计超出范围。"));
  total += bytes;
}

void account(Usage &usage, std::set<FileIdentity> &seen, const Stamp &stamp) {
  ++usage.paths;
  sum(usage.pathBytes, stamp.size);
  if (seen.insert(stamp.id).second) {
    ++usage.uniqueFiles;
    sum(usage.logicalBytes, stamp.size);
    sum(usage.allocatedBytes, stamp.allocated);
  } else {
    sum(usage.hardLinkSavings, stamp.allocated);
  }
}

void recordReuse(Usage &usage, std::set<FileIdentity> &seen, const Stamp &stamp) {
  if (seen.insert(stamp.id).second) {
    ++usage.reusableObjects;
    sum(usage.reusableBytes, stamp.size);
  }
}

bool protectedBy(const QSet<QString> &paths, const QString &file) {
  const auto path = key(file);
  for (const auto &protectedPath : paths)
    if (protectedPath == path || beneath(path, protectedPath) || beneath(protectedPath, path))
      return true;
  return false;
}

QStringList scopes(const Request &request, const QString &root) {
  return QStringList{root} + request.installerWorkspaces.keys(root);
}

void validate(Request &request) {
  request.roots.removeDuplicates();
  request.roots.sort();
  require(!request.roots.isEmpty(), QCoreApplication::translate("Storage", "请先选择游戏目录。"));
  static const QRegularExpression workspace(QStringLiteral(R"(\Azml-install-[A-Za-z0-9]{6}\z)"));
  for (auto it = request.installerWorkspaces.cbegin(); it != request.installerWorkspaces.cend(); ++it)
    require(request.roots.contains(it.value()) && QFileInfo(it.key()).fileName().contains(workspace),
            QCoreApplication::translate("Storage", "无法确定下载临时目录所属的游戏目录或任务。"));
  QStringList known;
  for (const auto &path : request.roots + request.installerWorkspaces.keys()) {
    checkDirectory(path);
    const auto normalized = key(path);
    for (const auto &other : std::as_const(known))
      require(normalized != other && !beneath(normalized, other) && !beneath(other, normalized),
              QCoreApplication::translate("Storage", "游戏目录和下载临时目录不能相互包含，也不能指向同一位置。"));
    known << normalized;
  }
}

void inspectLeases(Plan &plan, bool holdingLocks) {
  for (const auto &file : std::as_const(plan.locks)) {
    if (plan.entries.contains(file))
      plan.report.warnings << QCoreApplication::translate("Storage", "其他任务可能正在使用此目录，请稍后重新扫描：%1").arg(file);
  }
  if (!plan.report.warnings.isEmpty())
    return;
  // 关闭同进程另一个文件描述符可能释放 JNI 游戏的 POSIX 进程锁。
  // 先锁住所有实例，只有确认没有运行中的游戏才探测世界锁。
  QList<InstanceModLock::Ptr> leases;
  if (!holdingLocks) {
    for (const auto &path : std::as_const(plan.games)) {
      auto lease = InstanceModLock::acquire(QDir(path));
      if (!lease) {
        plan.report.warnings << lease.error();
        return;
      }
      leases << std::move(*lease);
    }
  }
  for (auto it = plan.entries.constBegin(); it != plan.entries.cend(); ++it) {
    if (it.key().endsWith("/session.lock", Qt::CaseInsensitive) &&
        it.key().contains("/saves/", Qt::CaseInsensitive))
      checkSession(it.key());
  }
}

References externalReferences(const Request &request, const QString &root) {
  if (!request.readReferences)
    return {};
  auto result = request.readReferences(root);
  if (!result)
    throw Failure{QCoreApplication::translate("Storage", "无法核实保留策略或任务状态：%1").arg(result.error())};
  return std::move(*result);
}
} // namespace

void Root::add(Kind kind, const QString &target, State state, QString reason, QStringList inputs,
               QStringList emptyAfter, bool reusable) {
  Item row{kind, state, base, target, std::move(reason)};
  std::set<FileIdentity> seen;
  for (const auto &input : std::as_const(inputs)) {
    const auto &info = entry(input);
    ++row.files;
    if (seen.insert(info.id).second) {
      sum(row.logicalBytes, info.size);
      sum(row.allocatedBytes, info.allocated);
    }
    if (reusable) {
      recordReuse(plan.report.total, reused, info);
      recordReuse(plan.report.byRoot[base], rootReused, info);
    }
    if (row.state == State::Eligible && info.links != 1) {
      row.state = State::Referenced;
      row.reason = QCoreApplication::translate("Storage", "其他位置仍有指向此文件的硬链接，可能在其他游戏目录或扫描范围外。");
    }
  }
  if (row.state == State::Eligible && protectedBy(retained, target)) {
    row.state = State::Referenced;
    row.reason = QCoreApplication::translate("Storage", "其他任务需要此文件，或保留规则要求保留此文件。");
  }
  if (row.state == State::Eligible) {
    for (const auto &input : std::as_const(inputs))
      (void)hash(input);
    plan.candidates.insert(target, {kind, std::move(inputs), std::move(emptyAfter)});
  }
  plan.report.items << std::move(row);
}

void Root::version(const QString &dir) {
  const auto name = QFileInfo(dir).fileName();
  const auto metadata = dir + "/zml/version.json";
  if (!present(metadata))
    return;
  const auto config = json(metadata, 64 * 1024);
  if (config["managed"] != true)
    return;

  const auto client = dir + '/' + name + ".json";
  const auto jar = dir + '/' + name + ".jar";
  const auto data = files(dir);
  if (namedVersions.contains(key(name)) || requirements.contains(spec(config)))
    return add(Kind::ManagedVersion, dir, State::Referenced,
               QCoreApplication::translate("Storage", "现有实例、版本依赖、回收站或版本历史仍需使用此版本。"), data);
  const auto unknown = [&] {
    add(Kind::ManagedVersion, dir, State::Uncertain,
        QCoreApplication::translate("Storage", "此版本包含额外文件、文件夹或无法验证的客户端，已保留整个版本。"), data);
  };
  const auto childrenHere = children(dir);
  if (!childrenHere.contains(client) || !childrenHere.contains(dir + "/zml") ||
      childrenHere.size() != (childrenHere.contains(jar) ? 3 : 2) ||
      children(dir + "/zml") != QStringList{metadata})
    return unknown();

  static const QSet<QString> fields{
      "managed",      "minecraftVersion", "forgeVersion",      "neoforgeVersion", "fabricVersion",
      "quiltVersion", "optifineVersion",  "liteloaderVersion", "riftVersion",     "cleanroomLoaderVersion"};
  for (auto it = config.constBegin(); it != config.constEnd(); ++it)
    if (!fields.contains(it.key()))
      return unknown();

  const auto document = json(client, 16 * 1024 * 1024);
  if ((document["id"] != name && document["id"] != config["minecraftVersion"]) ||
      document["mainClass"].toString().trimmed().isEmpty() || document.contains("inheritsFrom") ||
      (document.contains("jar") && document["jar"].toString() != name))
    return unknown();
  if (childrenHere.contains(jar)) {
    const auto download = document["downloads"].toObject()["client"].toObject();
    const auto expected = download["sha1"].toString().toLatin1().toLower();
    const auto &stamp = entry(jar);
    if (stamp.links != 1)
      return add(Kind::ManagedVersion, dir, State::Referenced, QCoreApplication::translate("Storage", "其他位置仍通过硬链接共用此客户端文件。"),
                 data);
    if (expected.size() != 40 || download["size"].toInteger(-1) != stamp.size ||
        readFile(jar, stamp, stop, 0, QCryptographicHash::Sha1) != expected)
      return unknown();
  }
  add(Kind::ManagedVersion, dir, State::Eligible, QCoreApplication::translate("Storage", "这是托管版本，没有实例或恢复点需要它。"),
      data, {dir + "/zml", dir});
}

void Root::library(const QString &file) {
  const auto name = QFileInfo(file).fileName();
  if (!libraryKey(name) || entry(file).size <= 0)
    return add(Kind::ModLibrary, file, State::Uncertain, QCoreApplication::translate("Storage", "无法识别此共享资源，或文件为空，已保留。"),
               {file});
  if (present(file + ".aria2"))
    return add(Kind::ModLibrary, file, State::Uncertain, QCoreApplication::translate("Storage", "仍有下载续传记录，保留库文件。"),
               {file});
  const bool used = libraries.contains(key(name));
  add(Kind::ModLibrary, file, used ? State::Referenced : State::Eligible,
      used ? QCoreApplication::translate("Storage", "实例、更新备份或快照仍需使用此共享资源。")
           : QCoreApplication::translate("Storage", "没有记录表明仍需使用此文件，也没有其他硬链接。"),
      {file}, {}, true);
}

void Root::object(const QString &file) {
  const auto name = QFileInfo(file).fileName();
  if (!validHash(name) || path("zml/snapshots/objects/" + name.first(2) + '/' + name) != file)
    return add(Kind::SnapshotObject, file, State::Uncertain, QCoreApplication::translate("Storage", "快照文件的位置不符合预期，已保留。"),
               {file});
  if (objects.contains(name))
    return add(Kind::SnapshotObject, file, State::Referenced,
               QCoreApplication::translate("Storage", "恢复点、其他快照或保留规则仍需要此文件。"), {file}, {}, true);
  if (entry(file).links != 1)
    return add(Kind::SnapshotObject, file, State::Referenced, QCoreApplication::translate("Storage", "存在外部硬链接。"), {file});
  if (present(file + ".aria2"))
    return add(Kind::SnapshotObject, file, State::Uncertain, QCoreApplication::translate("Storage", "文件可能需要续传，已保留。"),
               {file});
  if (hash(file) != name.toLatin1())
    return add(Kind::SnapshotObject, file, State::Uncertain, QCoreApplication::translate("Storage", "文件内容与记录的校验值不符，已保留。"),
               {file});
  add(Kind::SnapshotObject, file, State::Eligible, QCoreApplication::translate("Storage", "文件校验通过，没有恢复点需要它。"),
      {file}, {}, true);
}

void Root::download(const QString &file, bool known) {
  const auto expected = external.releasedDownloads.value(file);
  const bool released = known && plan.request.reserve && validHash(QString::fromLatin1(expected)) &&
                        !present(file + ".aria2") && !file.endsWith(".aria2") && entry(file).links == 1 &&
                        hash(file) == expected;
  add(Kind::Download, file, released ? State::Eligible : State::Uncertain,
      released ? QCoreApplication::translate("Storage", "下载任务已停止且不会再续传。清理前会锁定目录。")
               : QCoreApplication::translate("Storage", "无法确认此文件属于哪个任务、是否正在使用或是否还需续传。"),
      {file});
}

void Root::classify() {
  for (const auto &dir : children(path("versions"))) {
    checkCancel(stop);
    if (plan.entries.value(dir).directory)
      version(dir);
  }
  static const QRegularExpression importing(QStringLiteral(R"(\A\.import-[A-Za-z0-9]{6}\z)"));
  for (const auto &file : children(path(".modlib"))) {
    checkCancel(stop);
    if (plan.entries.value(file).directory) {
      for (const auto &nested : files(file))
        download(nested, QFileInfo(file).fileName().contains(importing) && nested == file + "/payload");
    } else if (file.endsWith(".aria2")) {
      download(file, false);
    } else if (QFileInfo(file).fileName() != ".lock") {
      library(file);
    }
  }
  for (const auto &file : files(path("zml/snapshots/objects"))) {
    checkCancel(stop);
    object(file);
  }
  static const QRegularExpression owned(QStringLiteral(R"(\A[0-9a-f]{32}/payload\.part\z)"));
  for (const auto &file : files(path("zml/downloads")))
    download(file, file.sliced(path("zml/downloads/").size()).contains(owned));

  static const QRegularExpression transfer(
      QStringLiteral(R"(\Arequests/[0-9]+/(?:[^/]+\.(?:jar|json|zip|sha1)|[a-f0-9]{40}|[a-f0-9]{64})\z)"));
  for (const auto &workspace : plan.request.installerWorkspaces.keys(base)) {
    for (const auto &file : files(workspace))
      download(file, file.sliced(workspace.size() + 1).contains(transfer));
  }
}

void verifyReferences(const Plan &plan) {
  for (auto it = plan.refs.cbegin(); it != plan.refs.cend(); ++it)
    require(externalReferences(plan.request, it.key()) == it.value(),
            QCoreApplication::translate("Storage", "任务状态或文件保留策略已更改，请重新扫描。"));
}

std::shared_ptr<Plan> scan(Request request, const Exclusions &ours, const Cancel &cancel) {
  checkCancel(cancel);
  validate(request);
  auto plan = std::make_shared<Plan>();
  plan->request = std::move(request);
  auto &report = plan->report;
  plan->entries = inventory(plan->request, ours, cancel, report.warnings);
  std::set<FileIdentity> seen, reusable;
  for (const auto &root : std::as_const(plan->request.roots)) {
    checkCancel(cancel);
    auto &usage = report.byRoot[root];
    std::set<FileIdentity> local;
    const auto &entries = std::as_const(plan->entries);
    for (const auto &dir : scopes(plan->request, root)) {
      for (auto it = entries.lowerBound(dir + '/'); it != entries.end() && beneath(it.key(), dir); ++it) {
        if (!it->directory) {
          account(usage, local, it.value());
          account(report.total, seen, it.value());
        }
      }
    }
    try {
      plan->refs.insert(root, externalReferences(plan->request, root));
      Root work(*plan, root, cancel, *plan->refs.constFind(root), reusable);
      try {
        work.collectReferences();
      } catch (const Failure &failure) {
        checkCancel(cancel);
        report.warnings << root + " · " + failure.message;
      }
      work.classify();
    } catch (const Failure &failure) {
      checkCancel(cancel);
      report.warnings << root + " · " + failure.message;
    }
  }
  try {
    inspectLeases(*plan, !ours.isEmpty());
  } catch (const Failure &failure) {
    report.warnings << failure.message;
  }
  if (!report.warnings.isEmpty()) {
    plan->candidates.clear();
    for (auto &row : report.items) {
      if (row.state == State::Eligible) {
        row.state = State::Uncertain;
        row.reason = QCoreApplication::translate("Storage", "无法确认文件是否仍在使用，本次只显示扫描结果。");
      }
    }
  }
  checkCancel(cancel);
  return plan;
}
} // namespace zml::storage::detail

namespace zml::storage {
Estimate Report::estimate(const QSet<Kind> &selection) const {
  Estimate result;
  for (const auto &row : items) {
    if (row.state == State::Eligible && selection.contains(row.kind)) {
      ++result.items;
      result.files += row.files;
      result.logicalBytes += row.logicalBytes;
      result.allocatedBytes += row.allocatedBytes;
    }
  }
  return result;
}

const Report &Preview::report() const { return plan->report; }

Result<Preview> preview(const Request &request, Cancel cancel) {
  return detail::run([&] { return Preview(detail::scan(request, {}, cancel)); });
}
} // namespace zml::storage
