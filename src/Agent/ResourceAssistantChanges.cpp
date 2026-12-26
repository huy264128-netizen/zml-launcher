#include "../GameInstance/InstanceLifecycle_p.hpp"
#include "File/ResourceZip.hpp"
#include "ModAssistant_p.hpp"
#include "ModLibrary/ResourceInstaller.hpp"
#include "ResourceAssistant_p.hpp"
#include <QCryptographicHash>
#include <QDirListing>
#include <QFile>
#include <QJsonDocument>
#include <QtConcurrentRun>

namespace zml::agent::detail::resources {
namespace {
namespace fs = zml::lifecycle::detail;
constexpr qint64 resourceLimit = 4LL * 1024 * 1024 * 1024;

QJsonObject stale() {
  return error(QCoreApplication::translate(
      "Agent",
      "实例、资源或存档已变化、正被占用或存在同名项。请刷新列表并重新预览。"));
}
QJsonObject failed() {
  return {{"status", "failed"},
          {"changed", false},
          {"error", QCoreApplication::translate(
                        "Agent", "资源操作未完成。请检查实例占用、自动快照、来"
                                 "源权限、文件变化和下载校验结果。")}};
}

bool displayable(const QString &value) {
  return !value.isEmpty() && mods::singleLine(value) &&
         publicLabel(value, 256) == value;
}

QString hashFile(const QFileInfo &info, std::stop_token token,
                 bool linked = false) {
  const auto path = info.filesystemFilePath();
  const auto id = regularFileIdentity(path);
  if (!id || info.size() > resourceLimit ||
      (!linked && hardLinkCount(path) != 1u))
    return {};
  QFile file(info.absoluteFilePath());
  if (!file.open(QIODevice::ReadOnly))
    return {};
  QCryptographicHash hash(QCryptographicHash::Sha256);
  while (!file.atEnd()) {
    if (token.stop_requested() || file.pos() > info.size())
      return {};
    const auto bytes = file.read(256 * 1024);
    if (bytes.isEmpty())
      return {};
    hash.addData(bytes);
  }
  if (file.error() != QFile::NoError || file.pos() != info.size() ||
      regularFileIdentity(path) != id || (!linked && hardLinkCount(path) != 1u))
    return {};
  return QString::fromLatin1(hash.result().toHex());
}

// 目录型资源也要发现保留修改时间的内容变化。拒绝链接和不应读取的私人文件。
QString fingerprint(const InstalledResource &item, std::stop_token token) {
  if (!item.directory)
    return hashFile(QFileInfo(item.path), token, !item.libraryEntry.isEmpty());
  if (item.target.kind == ResourceKind::World) {
    // 启停只移动整个目录。检查世界锁和层级，不为移动而读取玩家数据。
    const auto tree =
        fs::run([&] { return fs::scanWorld(QDir(item.path), false); });
    if (!tree)
      return {};
    return hashFile(QFileInfo(QDir(item.path), "level.dat"), token);
  }
  QJsonObject hashes;
  qint64 bytes = 0;
  const QDir root(item.path);
  using Flag = QDirListing::IteratorFlag;
  for (const auto &entry :
       QDirListing(item.path, Flag::Recursive | Flag::IncludeHidden)) {
    const auto file = entry.fileInfo();
    const auto relative = root.relativeFilePath(file.absoluteFilePath());
    if (token.stop_requested() || hashes.size() >= 50000 || fs::link(file) ||
        !fs::safeRelative(relative) || !fs::included(relative, true) ||
        !mods::singleLine(file.fileName()) || sensitive(file.fileName()))
      return {};
    if (file.isDir()) {
      if (!file.isReadable())
        return {};
      hashes[relative] = true;
    } else {
      if (!file.isFile() || file.size() > resourceLimit - bytes)
        return {};
      bytes += file.size();
      const auto sha = hashFile(file, token);
      if (sha.isEmpty())
        return {};
      hashes[relative] = sha;
    }
  }
  if (hashes.isEmpty())
    return {};
  return digest(QJsonDocument(hashes).toJson(QJsonDocument::Compact));
}

bool freeName(const QDir &dir, const QString &name) {
  const auto key = name.normalized(QString::NormalizationForm_C).toCaseFolded();
  if (dir.exists() && !dir.isReadable())
    return false;
  for (const auto &other : dir.entryList(QDir::AllEntries | QDir::Hidden |
                                         QDir::System | QDir::NoDotAndDotDot))
    if (other.normalized(QString::NormalizationForm_C).toCaseFolded() == key)
      return false;
  return true;
}

bool destination(const Target &target, const ResourceTarget &to,
                 const QString &name, const QJsonObject &args,
                 std::optional<bool> enabled = {}) {
  if (to.kind == ResourceKind::DataPack) {
    const auto world = resolve(target, args);
    if (!world || world->world != to.world || !displayable(to.world) ||
        !fs::run([&] {
          fs::verifyWorldName(fs::locate(target.instance), to.world, true);
        }))
      return false;
  }
  for (const bool state : {true, false}) {
    if (enabled && *enabled != state)
      continue;
    const auto dir = InstanceResources::directory(target.instance, to, state);
    if (!dir || !freeName(*dir, name))
      return false;
  }
  if (to.kind == ResourceKind::World && !enabled) {
    const auto folder = folderFor(target);
    const auto relative = "zml/map-archives/" + name;
    if (!folder.allows(relative, true))
      return false;
    const QDir cache(target.instance.filePath(relative));
    if (cache.exists() && (!cache.isReadable() || !cache.isEmpty()))
      return false;
  }
  return true;
}

struct Plan {
  Context context;
  QJsonObject args;
  ResourceTarget to;
  QString name;
  std::optional<InstalledResource> item;
  QString hash;
  std::optional<Archive> input;
  std::optional<Selection> online;

  QJsonObject applied() const {
    QJsonObject result{{"status", "applied"},
                       {"kind", "resource"},
                       {"resourceKind", args["kind"]},
                       {"action", args["action"]},
                       {"changed", true},
                       {"enabled", args["action"] != "disable"},
                       {"gameSelectionChanged", false}};
    if (online) {
      result["source"] = online->ref.sourceId;
      result["projectId"] = online->ref.projectId;
      result["releaseId"] = online->ref.releaseId;
    }
    if (args.contains("worldRef"))
      result["worldRef"] = args["worldRef"];
    return result;
  }

  bool matches(std::stop_token token) const {
    const auto &target = context.target;
    if (!current(target, token) ||
        !destination(target, to, name, args,
                     item ? std::optional<bool>(!item->enabled) : std::nullopt))
      return false;
    if (online && !sourceAvailable(online->ref.sourceId, to.kind))
      return false;
    if (online && online->dependencyIndex &&
        (target.index.records(ModScope::All) != *online->dependencyIndex ||
         mods::indexMatches(target, *online->dependencyIndex) !=
             online->dependencies["modIndexCurrent"].toBool()))
      return false;
    if (item && (resourceRef(folderFor(target), *item) !=
                     args["resourceRef"].toString() ||
                 fingerprint(*item, token) != hash))
      return false;
    if (input && (!archive(target, input->ref) ||
                  hashFile(QFileInfo(input->path), token) != hash))
      return false;
    return !token.stop_requested();
  }
};

// ResourceInstaller 的命中、下载后重试和最终发布均走同一个守卫。
// 保护策略本身会申请生命周期锁，因此先运行保护，再持有发布锁并复核目标。
Guard writeGuard(const Plan &plan, std::stop_token token) {
  struct Lease {
    std::unique_ptr<QLockFile> publication;
  };
  return [plan, token,
          lease = std::make_shared<Lease>()](const InstanceModLock::Ptr &lock) {
    const auto &target = plan.context.target;
    if (!lock || !lock->covers(target.instance) || !current(target, token))
      return false;
    if (!lease->publication) {
      if (!plan.matches(token))
        return false;
      const auto &protect = plan.item ? plan.context.protection.disable
                                      : plan.context.protection.install;
      if (protect && (!plan.item || plan.item->enabled)) {
        mods::Cancel cancel(token);
        if (!protect(target.instance, lock, cancel.flag) ||
            !current(target, token))
          return false;
      }
      auto held = fs::run(
          [&] { return fs::publicationLock(fs::locate(target.instance)); });
      if (!held)
        return false;
      lease->publication = std::move(*held);
    }
    return lease->publication->isLocked() && plan.matches(token);
  };
}

QJsonObject applyLocal(const Plan &plan, std::stop_token token) {
  if (!current(plan.context.target, token))
    return failed();
  auto resources = plan.context.open(writeGuard(plan, token));
  if (plan.item)
    return resources.change(*plan.item, InstanceResources::Action::Toggle)
               ? plan.applied()
               : failed();
  if (!plan.input || plan.hash.isEmpty())
    return failed();
  const ModFile file{QFileInfo(plan.input->path).fileName(),
                     plan.input->bytes,
                     {{"sha256", plan.hash}},
                     {},
                     true};
  // 使用预览固定的 SHA-256，不让导入函数重新选择同名替换文件。
  const auto result = resources.install(plan.to, {"local", "zip", plan.hash},
                                        file, plan.input->path);
  return result && !result->needsDownload ? plan.applied() : failed();
}

void apply(const Plan &plan, QObject *owner, std::stop_token token,
           ToolCompletion done) {
  if (token.stop_requested())
    return done(failed());
  if (!plan.online) {
    (void)QtConcurrent::run([plan, token] {
      return applyLocal(plan, token);
    }).then(owner, std::move(done));
    return;
  }
  // 审批后重新查询精确发布，包括缓存命中。下载器只能在其所属线程使用。
  (void)QtConcurrent::run([plan, token]() -> std::optional<ModFile> {
    if (!plan.matches(token))
      return {};
    const auto refreshed =
        select(plan.context.target, plan.to.kind, plan.args, token);
    if (!refreshed || refreshed->evidence != plan.online->evidence ||
        !plan.matches(token))
      return {};
    return refreshed->file;
  })
      .then(owner, [owner = QPointer<QObject>(owner), plan, token,
                    done = std::move(done)](std::optional<ModFile> file) {
        const auto manager = plan.context.downloads;
        if (!file || token.stop_requested() || !manager ||
            manager->thread() != owner->thread())
          return done(failed());
        // 下载器只在所属线程接收取消。下载目录和实例锁仍由安装器保留到后端终态。
        using Cancel = std::stop_callback<std::function<void()>>;
        auto transfer = std::make_shared<std::optional<Cancel>>();
        auto added = [transfer, token, manager,
                      notify = plan.context.taskAdded](DownloadTaskPtr task) {
          transfer->emplace(token, [manager, task] {
            if (manager)
              QMetaObject::invokeMethod(
                  manager.data(),
                  [manager, task] {
                    if (manager)
                      manager->cancelTask(task);
                  },
                  Qt::QueuedConnection);
          });
          if (notify)
            notify(task);
        };
        installResource(
            *manager, plan.context.open(writeGuard(plan, token)), plan.to,
            plan.online->ref, std::move(*file), std::move(added),
            [owner, plan, transfer, done = std::move(done)](
                std::expected<ResourceInstall, QString> result) {
              transfer->reset();
              if (owner)
                done(result && !result->needsDownload ? plan.applied()
                                                      : failed());
            });
      });
}

QString notes(const ResourceTarget &to) {
  if (to.kind == ResourceKind::World)
    return QCoreApplication::translate(
        "Agent", "存档内容不自动删除，地图 ZIP "
                 "缓存与可编辑的世界分开。未验证世界升级或降级兼容性。");
  if (to.kind == ResourceKind::DataPack)
    return QCoreApplication::translate(
               "Agent", "目标世界　%"
                        "1\n只操作这个世界的数据包。进入世界后可能执行数据包命"
                        "令。配置修订版不备份世界，请先单独备份。")
        .arg(to.world);
  if (to.kind == ResourceKind::ShaderPack)
    return QCoreApplication::translate("Agent",
                                       "光影需要兼容的光影加载器。只调整文件所"
                                       "在目录，不会切换游戏内的光影选项。");
  return QCoreApplication::translate(
      "Agent", "只调整文件所在目录，不会切换游戏内的资源包选项。");
}

bool validZip(const Plan &plan, std::stop_token token) {
  if (plan.to.kind == ResourceKind::World) {
    const auto check = zml::lifecycle::previewWorldRestore(
        plan.context.target.instance, plan.name, plan.input->path);
    return check && check->createsTarget();
  }
  QByteArray metadata;
  bool shaders = false, assets = false, data = false;
  const auto ok = ResourceZip::visit(
      plan.input->path,
      [&](const QString &path) -> ResourceZip::Result<ResourceZip::Output> {
        if (token.stop_requested())
          return std::unexpected(QString{});
        if (path == "pack.mcmeta" && plan.to.kind != ResourceKind::ShaderPack)
          return ResourceZip::Output{{}, &metadata};
        shaders |= path.startsWith("shaders/");
        assets |= path.startsWith("assets/");
        data |= path.startsWith("data/");
        return ResourceZip::Output{{}, nullptr, true};
      });
  return ok &&
         (plan.to.kind == ResourceKind::ShaderPack
              ? shaders
              : QJsonDocument::fromJson(metadata).object()["pack"].isObject() &&
                    (plan.to.kind == ResourceKind::ResourcePack ? assets
                                                                : data));
}
} // namespace

Review manage(const Context &context, const QJsonObject &args,
              std::stop_token token) {
  const auto &target = context.target;
  if (!current(target, token))
    return std::unexpected(stale());
  const auto action = args["action"].toString();
  const auto to = resolve(target, args);
  if (!to || (!to->world.isEmpty() && !displayable(to->world)))
    return std::unexpected(error(QCoreApplication::translate(
        "Agent", "只有数据包需要启用世界的有效 worldRef。")));
  Plan plan{context, args, *to};
  const auto label = InstanceResources::label(to->kind);
  const bool map = to->kind == ResourceKind::World;
  QString title;
  QStringList lines;
  if (action == "enable" || action == "disable") {
    if (!only(args, {"kind", "action", "worldRef", "resourceRef"}) ||
        args["resourceRef"].toString().size() != 24)
      return std::unexpected(error(QCoreApplication::translate(
          "Agent",
          "启停只接受资源类别、resourceRef 和数据包所需的 worldRef。")));
    const auto lock = InstanceModLock::acquire(target.instance);
    if (!lock)
      return std::unexpected(stale());
    const auto entries =
        InstanceResources(target.instance, target.library()).list(*to);
    if (!entries)
      return std::unexpected(stale());
    const auto folder = folderFor(target);
    for (const auto &entry : *entries) {
      if (token.stop_requested())
        return std::unexpected(stale());
      if (resourceRef(folder, entry) != args["resourceRef"].toString())
        continue;
      if (plan.item || !displayable(entry.name) || entry.cacheOnly())
        return std::unexpected(stale());
      plan.item = entry;
    }
    if (!plan.item)
      return std::unexpected(stale());
    const bool enable = action == "enable";
    if (plan.item->enabled == enable)
      return std::unexpected(QJsonObject{
          {"status", "unchanged"}, {"changed", false}, {"enabled", enable}});
    plan.name = plan.item->name;
    plan.hash = fingerprint(*plan.item, token);
    if (plan.hash.isEmpty())
      return std::unexpected(stale());
    title = (enable ? QCoreApplication::translate("Agent", "启用%1")
                    : QCoreApplication::translate("Agent", "禁用%1"))
                .arg(label);
    lines << (enable ? QCoreApplication::translate(
                           "Agent", "从禁用目录移回游戏可见目录。")
                     : QCoreApplication::translate(
                           "Agent", "移至禁用目录，游戏将不再看到此项。"));
  } else {
    if (map != args.contains("newName") ||
        (map && !validName(args["newName"].toString())))
      return std::unexpected(error(QCoreApplication::translate(
          "Agent", "只有地图安装需要全新的存档名称 newName。")));
    if (map)
      plan.to.world = args["newName"].toString();
    QString file;
    if (action == "import" &&
        only(args, {"kind", "action", "newName", "worldRef", "archiveRef"})) {
      plan.input = archive(target, args["archiveRef"].toString());
      if (!plan.input || plan.input->bytes > resourceLimit ||
          !plan.input->path.endsWith(".zip", Qt::CaseInsensitive))
        return std::unexpected(stale());
      file = QFileInfo(plan.input->path).fileName();
      if (file.toUtf8().size() > 178)
        return std::unexpected(stale());
      plan.name = map ? plan.to.world : file;
      if (!destination(target, plan.to, plan.name, args) ||
          !validZip(plan, token))
        return std::unexpected(error(QCoreApplication::translate(
            "Agent", "ZIP 内容与资源类别不符、文件不可用或目标已存在。")));
      plan.hash = hashFile(QFileInfo(plan.input->path), token);
      if (plan.hash.isEmpty())
        return std::unexpected(stale());
      title = QCoreApplication::translate("Agent", "导入%1").arg(label);
      lines << QCoreApplication::translate("Agent",
                                           "本实例待导入文件　%1（%2 字节）")
                   .arg(file, QString::number(plan.input->bytes))
            << QStringLiteral("SHA-256　") + plan.hash;
    } else if (action == "install" && context.downloads &&
               only(args, {"kind", "action", "source", "projectId", "releaseId",
                           "fileRef", "worldRef", "newName"})) {
      auto selected = select(target, to->kind, args, token);
      if (!selected)
        return std::unexpected(selected.error());
      plan.online = std::move(*selected);
      const auto &pick = *plan.online;
      file = pick.file.fileName;
      plan.name = map ? plan.to.world : file;
      title = QCoreApplication::translate("Agent", "安装%1").arg(label);
      const auto &deps = pick.dependencies;
      lines
          << QCoreApplication::translate("Agent", "来源　%1　项目 %2　发布 %3")
                 .arg(pick.ref.sourceId, pick.ref.projectId, pick.ref.releaseId)
          << QCoreApplication::translate("Agent", "资源　%1　%2（%3）")
                 .arg(pick.title, pick.version, mods::channelName(pick.channel))
          << QCoreApplication::translate(
                 "Agent", "复核分发许可后使用缓存或下载　%1（最多 %2 字节）")
                 .arg(file, QString::number(pick.file.size));
      if (deps["known"].toBool())
        lines << QCoreApplication::translate(
                     "Agent", "直接必需前置 %1 项，当前模组索引未核实 %2 "
                              "项，已启用的冲突项 %3 项。")
                     .arg(deps["required"].toInt())
                     .arg(deps["unverifiedRequired"].toInt())
                     .arg(deps["enabledConflicts"].toInt());
      else
        lines << QCoreApplication::translate("Agent", "来源未提供依赖信息。");
      lines << QCoreApplication::translate(
          "Agent", "只安装此 ZIP，不自动安装前置或停用冲突项。");
    } else {
      return std::unexpected(error(QCoreApplication::translate(
          "Agent", "仅支持精确来源安装或使用本实例的 archiveRef 导入。")));
    }
    lines << QCoreApplication::translate(
        "Agent", "只接受可信内容。不会替换现有文件、启动游戏或运行模组。");
  }
  if (!current(target, token) ||
      !destination(target, plan.to, plan.name, args,
                   plan.item ? std::optional<bool>(!plan.item->enabled)
                             : std::nullopt))
    return std::unexpected(stale());
  lines.prepend(QCoreApplication::translate("Agent", "目标　%1　Minecraft %2")
                    .arg(plan.name, publicLabel(target.spec.minecraftVersion)));
  lines << notes(plan.to);
  return ToolReview{title, lines.join('\n'),
                    QCoreApplication::translate("Agent", "确认%1").arg(title),
                    [plan = std::move(plan)](QObject *owner,
                                             std::stop_token token,
                                             ToolCompletion done) {
                      apply(plan, owner, token, std::move(done));
                    }};
}
} // namespace zml::agent::detail::resources
