#include "CurseForge_p.hpp"
#include "File/ResourceZip.hpp"
#include "ModSource/CurseForgeSource.hpp"

#include <QCoreApplication>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QRegularExpression>
#include <QTimer>
#include <QtConcurrentRun>
#include <algorithm>

namespace ModUpdate {
namespace {
using Code = ModSourceError::Code;

QString cancellationMessage() {
  return QCoreApplication::translate("ModUpdate", "已取消，未更改实例。");
}

template <typename T> T await(QFuture<T> future, const Cancellation &cancel) {
  QFutureWatcher<T> watcher;
  QEventLoop loop;
  QTimer poll;
  QObject::connect(&watcher, &QFutureWatcherBase::finished, &loop,
                   &QEventLoop::quit);
  if (cancel) {
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
      if (cancelled(cancel))
        loop.quit();
    });
    poll.start(80);
  }
  watcher.setFuture(future);
  if (!watcher.isFinished() && !cancelled(cancel))
    loop.exec();
  if (cancelled(cancel) || !watcher.isFinished() || watcher.isCanceled())
    return std::unexpected(
        ModSourceError{Code::InvalidQuery, cancellationMessage()});
  return watcher.result();
}

struct Session {
  CurseForgeSource api;
  std::optional<ModSourceError> failure;
};

// 不比较短时签名地址。确认后仅替换为这一轮 API 返回的地址。
QStringList relations(const ModRelease &release) {
  QStringList rows;
  if (release.dependencies)
    for (const auto &dep : *release.dependencies) {
      const auto ref = dep.target.value_or(ModRef{});
      rows << QString::number(static_cast<int>(dep.kind)) + "/" + ref.sourceId +
                  "/" + ref.projectId + "/" + ref.releaseId;
    }
  rows.sort();
  return rows;
}
} // namespace

Source curseForge(Cancellation cancel) {
  auto session = std::make_shared<Session>();
  return {
      cf::id,
      [session,
       cancel](ModInfoQuery query) -> std::expected<ModInfo, ModSourceError> {
        if (cancelled(cancel))
          return std::unexpected(
              ModSourceError{Code::InvalidQuery, cancellationMessage()});
        if (query.ref.sourceId != cf::id || !cf::validId(query.ref.projectId))
          return std::unexpected(ModSourceError{
              Code::InvalidQuery, QCoreApplication::translate("ModUpdate", "缺少已记录的 CurseForge 项目 ID。")});
        if (session->failure)
          return std::unexpected(*session->failure);
        auto result = await(session->api.getModInfo(std::move(query)), cancel);
        if (!result && (result.error().code == Code::RateLimited ||
                        result.error().code == Code::Network))
          session->failure = result.error();
        return result;
      },
      {},
      std::move(cancel)};
}

Result<Source> sourceFor(const QString &sourceId, Cancellation cancel) {
  if (sourceId == cf::id)
    return curseForge(std::move(cancel));
  if (sourceId == "modrinth")
    return modrinth(std::move(cancel));
  return std::unexpected(QCoreApplication::translate("ModUpdate", "未记录或不支持此更新来源。"));
}

namespace cf {
Result<void> captureTarget(Target &target) {
  if (!target.directoryId) {
    const auto identity = directoryIdentity(
        QFileInfo(target.instance.absolutePath()).filesystemFilePath());
    if (!identity)
      return std::unexpected(QCoreApplication::translate("ModUpdate", "无法核对实例目录身份。"));
    target.directoryId = *identity;
  }
  return checkTarget(target);
}

bool disabledConflict(const QDir &game, const QString &path) {
  const auto disabled = modJar(path)
                            ? "zml/disabled-mods/" + path.section('/', 1)
                            : "zml/disabled-resources/" + path;
  return !safeParents(game, disabled) || occupied(game.filePath(disabled));
}

bool validId(const QString &value) {
  const auto number = value.toInt();
  return number > 0 && QString::number(number) == value;
}

QString detectedLoader(const VersionSpec &s) {
  const QStringList configured{s.fabricVersion, s.quiltVersion, s.forgeVersion,
                               s.neoforgeVersion, s.cleanroomLoaderVersion};
  const QStringList names{"fabric", "quilt", "forge", "neoforge", "forge"};
  QStringList active;
  for (qsizetype i = 0; i < configured.size(); ++i)
    if (!configured[i].isEmpty())
      active << names[i];
  return active.size() == 1 ? active.first() : QString{};
}

bool matchesLoader(const Target &target) {
  return !target.spec.minecraftVersion.isEmpty() && !target.loader.isEmpty() &&
         detectedLoader(target.spec) == target.loader;
}

bool sameRelease(const ModRelease &lhs, const ModRelease &rhs) {
  if (lhs.files.size() != 1 || rhs.files.size() != 1)
    return false;
  const auto &a = lhs.files.first(), &b = rhs.files.first();
  return lhs.releaseId == rhs.releaseId && lhs.channel == rhs.channel &&
         lhs.version == rhs.version && lhs.publishedAt == rhs.publishedAt &&
         lhs.minecraftVersions == rhs.minecraftVersions &&
         lhs.loaders == rhs.loaders &&
         lhs.dependencies.has_value() == rhs.dependencies.has_value() &&
         relations(lhs) == relations(rhs) && a.fileName == b.fileName &&
         a.size == b.size && a.hashes.value("sha1") == b.hashes.value("sha1") &&
         a.hashes.value("md5") == b.hashes.value("md5");
}

Result<QString> destination(const Target &target, ResourceKind kind,
                            const ModRelease &release) {
  if (!validId(release.releaseId) || release.files.size() != 1 ||
      release.channel == ModRelease::Channel::Unknown ||
      !release.minecraftVersions.contains(target.spec.minecraftVersion) ||
      (kind == ResourceKind::Mod &&
       (!matchesLoader(target) || !release.loaders.contains(target.loader))))
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "文件的游戏版本、加载器或发布信息不匹配。"));
  const auto &file = release.files.first();
  const auto url = file.urls.value(0);
  static const QRegularExpression sha1(R"(\A[0-9a-f]{40}\z)");
  if (file.size <= 0 || !ResourceZip::validName(file.fileName) ||
      !sha1.match(file.hashes.value("sha1")).hasMatch() ||
      file.urls.size() != 1 || !url.isValid() || url.scheme() != "https" ||
      !url.userInfo().isEmpty() || url.port(443) != 443 || url.hasFragment() ||
      !(url.host() == "forgecdn.net" || url.host().endsWith(".forgecdn.net")) ||
      url.path().isEmpty() || url.path().endsWith('/'))
    return std::unexpected(QCoreApplication::translate("ModUpdate",
        "缺少可分发的客户端直链、SHA-1 或安全文件名，请在 CurseForge 核对。"));
  if (kind == ResourceKind::Mod &&
      file.fileName.endsWith(".jar", Qt::CaseInsensitive)) {
    if (!release.dependencies)
      return std::unexpected(QCoreApplication::translate("ModUpdate", "未提供模组依赖数据。"));
    return "mods/" + file.fileName;
  }
  if (file.fileName.endsWith(".zip", Qt::CaseInsensitive)) {
    if (kind == ResourceKind::ResourcePack)
      return "resourcepacks/" + file.fileName;
    if (kind == ResourceKind::ShaderPack)
      return "shaderpacks/" + file.fileName;
  }
  return std::unexpected(
      QCoreApplication::translate("ModUpdate", "CurseForge 分类与文件类型不匹配或不受支持。"));
}

Result<Pins> resolve(const Target &target, const QList<ModRef> &refs,
                     const Cancellation &cancel) {
  Pins result;
  if (refs.isEmpty())
    return result;
  CurseForgeSource api;
  for (qsizetype i = 0; i < refs.size(); i += 50) {
    if (cancelled(cancel))
      return std::unexpected(cancellationMessage());
    const auto batch = refs.mid(i, 50);
    for (const auto &ref : batch)
      if (ref.sourceId != id || !validId(ref.projectId) ||
          !validId(ref.releaseId) || result.contains(ref.releaseId))
        return std::unexpected(
            QCoreApplication::translate("ModUpdate", "来源、项目或文件 ID 无效或重复。"));
    const auto page = await(api.pinnedFiles(batch), cancel);
    if (!page)
      return std::unexpected(page.error().message);
    if (page->size() != batch.size())
      return std::unexpected(QCoreApplication::translate("ModUpdate", "未能核对全部 CurseForge 文件。"));
    for (qsizetype j = 0; j < batch.size(); ++j) {
      const auto &info = page->at(j);
      if (info.releases.size() != 1 || info.project.ref.sourceId != id ||
          info.project.ref.projectId != batch.at(j).projectId ||
          info.releases.first().releaseId != batch.at(j).releaseId)
        return std::unexpected(
            QCoreApplication::translate("ModUpdate", "CurseForge 返回的项目与固定文件不匹配。"));
      const auto &release = info.releases.first();
      auto ref = info.project.ref;
      ref.releaseId = release.releaseId;
      const auto path = destination(target, info.project.kind, release);
      if (!path)
        return std::unexpected(
            QCoreApplication::translate("ModUpdate", "项目 %1 · 文件 %2 · %3")
                .arg(ref.projectId, ref.releaseId, path.error()));
      result.insert(ref.releaseId,
                    {ref, info.project.kind, info.project.name, release});
    }
  }
  return result;
}
} // namespace cf

SourcePlan::SourcePlan(Plan plan) {
  // 不允许把漏掉分发复核的普通计划当成已授权的 CurseForge 下载。
  if (ModUpdate::executable(plan) && plan->kind != Details::Kind::Undo &&
      std::ranges::any_of(plan->changes, [](const Change &change) {
        return change.after && change.after->ref.sourceId == cf::id;
      })) {
    auto blocked = std::make_shared<Details>(*plan);
    blocked->errors << QCoreApplication::translate("ModUpdate", "缺少分发复核信息，请使用 CurseForge 来源重新预览。");
    plan = std::move(blocked);
  }
  data = std::make_shared<SourcePlanData>(SourcePlanData{std::move(plan), {}});
}
SourcePlan::SourcePlan(std::shared_ptr<const SourcePlanData> value)
    : data(std::move(value)) {}
bool SourcePlan::executable() const {
  return data && ModUpdate::executable(data->plan);
}
QString SourcePlan::preview() const {
  return ModUpdate::preview(data ? data->plan : Plan{});
}
QDir SourcePlan::instance() const {
  return planInstance(data ? data->plan : Plan{});
}

Result<Plan> SourcePlanData::recheck(const Cancellation &cancel) const {
  if (auto valid = checkTarget(plan->target); !valid)
    return std::unexpected(valid.error());
  if (plan->records != plan->target.index.records(ModScope::All))
    return std::unexpected(QCoreApplication::translate("ModUpdate", "模组索引已变化，请重新预览。"));
  // 在发送固定项目 ID 之前检查来源。发布时公共事务会再次核对文件内容。
  const auto path = plan->target.instance.filePath(manifestPath);
  const auto expected = plan->guards.constFind(manifestPath);
  if (expected == plan->guards.cend() ? occupied(path)
                                      : !fingerprint(path, &*expected))
    return std::unexpected(QCoreApplication::translate("ModUpdate", "整合包来源已变化，请重新预览。"));
  QList<ModRef> refs;
  for (const auto &pin : pins)
    refs.append(pin.ref);
  const auto fresh = cf::resolve(plan->target, refs, cancel);
  if (!fresh)
    return std::unexpected(fresh.error());
  for (const auto &pin : pins) {
    const auto it = fresh->constFind(pin.ref.releaseId);
    if (it == fresh->cend() || it->kind != pin.kind ||
        !cf::sameRelease(it->release, pin.release))
      return std::unexpected(
          QCoreApplication::translate("ModUpdate", "CurseForge 发布或依赖已变化，请重新预览 · ") +
          pin.ref.releaseId);
  }

  auto verified = std::make_shared<Details>(*plan);
  for (auto it = verified->changes.begin(); it != verified->changes.end();
       ++it) {
    auto &item = it->after;
    if (!item || !item->contents.isEmpty() || !item->localPath.isEmpty())
      continue;
    const auto current = fresh->constFind(item->ref.releaseId);
    if (current == fresh->cend() || item->ref.sourceId != cf::id ||
        current->ref.projectId != item->ref.projectId)
      return std::unexpected(
          QCoreApplication::translate("ModUpdate", "下载项目与预览不匹配，请重新预览。"));
    const auto &file = current->release.files.first();
    if (file.fileName != item->file.fileName || file.size != item->file.size ||
        file.hashes.value("sha1") != item->file.hashes.value("sha1") ||
        cf::disabledConflict(verified->target.instance, it.key()))
      return std::unexpected(
          QCoreApplication::translate("ModUpdate", "文件信息或禁用目录已变化，请重新预览 · ") + it.key());
    item->file.urls = file.urls;
  }
  for (const auto &pin : *fresh)
    if (pin.kind == ResourceKind::Mod)
      verified->target.index.rememberRelease(pin.ref, pin.release);
  return verified;
}

void SourcePlan::apply(DownloadManager &downloads, TaskAdded added,
                       std::function<void(Result<void>)> finished,
                       Cancellation cancel, ModWriteGuard beforeWrite) const {
  if (!executable())
    return finished(
        std::unexpected(QCoreApplication::translate("ModUpdate", "更新计划为空或仍有冲突。")));
  if (cancelled(cancel))
    return finished(std::unexpected(cancellationMessage()));
  if (data->pins.isEmpty())
    return ModUpdate::apply(downloads, data->plan, std::move(added),
                            std::move(finished), std::move(cancel), std::move(beforeWrite));
  (void)QtConcurrent::run(
      [snapshot = data, cancel] { return snapshot->recheck(cancel); })
      .then(&downloads,
            [&downloads, added = std::move(added),
             finished = std::move(finished), cancel,
             beforeWrite = std::move(beforeWrite)](Result<Plan> ready) mutable {
              if (!ready)
                return finished(std::unexpected(ready.error()));
              if (cancelled(cancel))
                return finished(std::unexpected(cancellationMessage()));
              ModUpdate::apply(downloads, std::move(*ready), std::move(added),
                               std::move(finished), cancel, std::move(beforeWrite));
            });
}
} // namespace ModUpdate
