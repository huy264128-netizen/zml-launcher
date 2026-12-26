#include "ModSource/ModrinthSource.hpp"
#include "Update_p.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QEventLoop>
#include <QFile>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QLocale>
#include <QRegularExpression>
#include <algorithm>
#include <limits>

namespace ModUpdate {
namespace {
template <class T> T await(QFuture<T> future) {
  QFutureWatcher<T> watcher;
  QEventLoop loop;
  QObject::connect(&watcher, &QFutureWatcherBase::finished, &loop,
                   &QEventLoop::quit);
  watcher.setFuture(future);
  if (!watcher.isFinished())
    loop.exec();
  return watcher.result();
}

// 一次批量检查共用一个工作线程和会话。联网失败或限流时不再向同一服务
// 逐项重试，下一次主动检查会创建新会话。单个项目下架不影响其他查询。
struct ModrinthSession {
  ModrinthSource api;
  std::optional<ModSourceError> failure;
  template <class Request> auto request(Request call) {
    using Response = decltype(await(call(api)));
    if (failure)
      return Response(std::unexpected(*failure));
    auto result = await(call(api));
    using Code = ModSourceError::Code;
    if (!result && (result.error().code == Code::RateLimited ||
                    result.error().code == Code::Network))
      failure = result.error();
    return result;
  }
};

bool usableDigest(const QString &value, int size) {
  static const QRegularExpression hex(QStringLiteral(R"(\A[0-9a-fA-F]+\z)"));
  return value.size() == size && hex.match(value).hasMatch();
}
bool usableDownload(const ModFile &file) {
  return file.size > 0 &&
         (usableDigest(file.hashes.value("sha512"), 128) ||
          usableDigest(file.hashes.value("sha256"), 64) ||
          usableDigest(file.hashes.value("sha1"), 40)) &&
         std::ranges::any_of(file.urls, [](const QUrl &url) {
           return url.isValid() && url.scheme() == "https" &&
                  !url.host().isEmpty() && url.userInfo().isEmpty();
         });
}
} // namespace

Source modrinth(Cancellation cancelled) {
  auto session = std::make_shared<ModrinthSession>();
  return {"modrinth",
          [session](ModInfoQuery query) {
            return session->request([&](ModrinthSource &api) {
              return api.getModInfo(std::move(query));
            });
          },
          [session](const QString &sha512) -> Result<ModRef> {
            auto result = session->request([&](ModrinthSource &api) {
              return api.archiveVersion(sha512);
            });
            if (!result)
              return std::unexpected(result.error().message);
            return *result;
          },
          std::move(cancelled)};
}

bool cancelled(const Cancellation &flag) { return flag && flag->load(); }

bool realDirectory(const QString &path, bool required) {
  const QFileInfo info(path);
  return !info.isSymLink() && !info.isJunction() &&
         (info.isDir() || (!required && !info.exists()));
}

bool safeRelative(const QString &path) {
  static const QRegularExpression invalid(
      QStringLiteral(
          R"rx([\x00-\x1f<>:"\\|?*]|[. ]\z|\A(?:con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|\z))rx"),
      QRegularExpression::CaseInsensitiveOption);
  if (path.isEmpty() || path.size() > 1024 || !QDir::isRelativePath(path))
    return false;
  for (const auto &part : path.split('/'))
    if (part.isEmpty() || part.contains(invalid) || part.toUtf8().size() > 255)
      return false;
  return true;
}

bool modJar(const QString &path) {
  return path.startsWith("mods/") && path.count('/') == 1 &&
         path.endsWith(".jar", Qt::CaseInsensitive);
}

bool packPath(const QString &path) {
  // 仅原位更新包直接负责的客户端资源。存档、服务器、截图及启动器配置不在范围内。
  static const QSet<QString> roots{"config",
                                   "defaultconfigs",
                                   "resourcepacks",
                                   "shaderpacks",
                                   "kubejs",
                                   "scripts",
                                   "patchouli_books",
                                   "global_packs",
                                   "global_data_packs",
                                   "global_resource_packs",
                                   "datapacks",
                                   "fancymenu",
                                   "modpack"};
  return safeRelative(path) &&
         (modJar(path) || path == "options.txt" ||
          (path.contains('/') && roots.contains(path.section('/', 0, 0))));
}

bool safeParents(const QDir &root, const QString &relative) {
  if (!safeRelative(relative) || !realDirectory(root.absolutePath()))
    return false;
  QDir dir(root);
  const auto parts = relative.split('/');
  for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
    dir = QDir(dir.filePath(parts.at(i)));
    if (!realDirectory(dir.absolutePath(), false))
      return false;
  }
  const QFileInfo file(root.filePath(relative));
  return !file.isSymLink() && !file.isJunction() &&
         (!file.exists() || file.isFile());
}

bool occupied(const QString &path) {
  const QFileInfo info(path);
  return info.exists() || info.isSymLink() || info.isJunction();
}

Result<void> checkTarget(const Target &target) {
  const auto &game = target.instance;
  if (target.directoryId &&
      directoryIdentity(QFileInfo(game.absolutePath()).filesystemFilePath()) !=
          *target.directoryId)
    return std::unexpected(QCoreApplication::translate("ModUpdate", "实例目录已被替换，请重新选择。"));
  const auto parent = QFileInfo(game.absolutePath()).dir();
  const auto expected = target.versionAsInstance ? "versions" : "instances";
  if (!target.index.isFor(game) || !realDirectory(game.absolutePath()) ||
      !realDirectory(parent.absolutePath()) || parent.dirName() != expected ||
      QFileInfo(parent.absolutePath()).dir().canonicalPath() !=
          target.root.canonicalPath() ||
      !safeParents(game, manifestPath) || !safeParents(game, "zml/mods.json") ||
      !realDirectory(game.filePath("mods"), false) ||
      !realDirectory(game.filePath("zml/disabled-mods"), false))
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "实例目录、模组目录或索引已改变，已停止更新。"));
  // 独立实例可以引用托管依赖。只有直接操作版本目录时才检查托管身份。
  if (target.versionAsInstance && target.spec.managed)
    return std::unexpected(QCoreApplication::translate("ModUpdate", "不能直接更新托管版本的模组。"));
  // 模组页和实例管理页可能持有不同时间取得的快照。只核对游戏和加载器，
  // 选择其他 Java 或调整 JVM 参数不会使预览失效。
  const QString config =
      target.versionAsInstance ? "zml/version.json" : "zml/config.json";
  // 与启动器扫描规则一致。原生版本实例可以没有 zml/version.json，
  // 但其版本 JSON 或独立实例的配置丢失后，不能继续使用旧的实例快照。
  const QFileInfo identity(game.filePath(
      target.versionAsInstance ? game.dirName() + ".json" : config));
  if (!identity.isFile() || identity.isSymLink() || identity.isJunction())
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "实例配置或版本文件已丢失，请重新打开实例。"));
  if (occupied(game.filePath(config))) {
    if (!safeParents(game, config))
      return std::unexpected(QCoreApplication::translate("ModUpdate", "实例版本路径不可用。"));
    const auto data = readObject(game.filePath(config));
    if (!data)
      return std::unexpected(data.error());
    if (target.versionAsInstance && data->contains("managed") &&
        (!data->value("managed").isBool() || data->value("managed").toBool()))
      return std::unexpected(
          QCoreApplication::translate("ModUpdate", "目标已托管或托管标记无效，请重新打开实例。"));
    const auto &s = target.spec;
    const QMap<QString, QString> fields{
        {"minecraftVersion", s.minecraftVersion},
        {"forgeVersion", s.forgeVersion},
        {"neoforgeVersion", s.neoforgeVersion},
        {"fabricVersion", s.fabricVersion},
        {"quiltVersion", s.quiltVersion},
        {"optifineVersion", s.optifineVersion},
        {"liteloaderVersion", s.liteloaderVersion},
        {"riftVersion", s.riftVersion},
        {"cleanroomLoaderVersion", s.cleanroomLoaderVersion}};
    for (auto it = fields.cbegin(); it != fields.cend(); ++it)
      if ((!target.versionAsInstance || data->contains(it.key())) &&
          data->value(it.key()).toString() != it.value())
        return std::unexpected(
            QCoreApplication::translate("ModUpdate", "实例的游戏或加载器版本已改变，请重新打开实例。"));
  }
  if (const auto error = target.index.error(); !error.isEmpty())
    return std::unexpected(error);
  return {};
}

Result<ModFile> fingerprint(const QString &path, const ModFile *expected) {
  const QFileInfo info(path);
  QFile input(path);
  if (!info.isFile() || info.isSymLink() || info.isJunction() ||
      !input.open(QIODevice::ReadOnly) ||
      (expected && expected->size >= 0 && info.size() != expected->size))
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "文件不可用或大小已改变：%1").arg(info.fileName()));
  QCryptographicHash sha512(QCryptographicHash::Sha512);
  QCryptographicHash sha256(QCryptographicHash::Sha256);
  QCryptographicHash sha1(QCryptographicHash::Sha1);
  QByteArray buffer(256 * 1024, Qt::Uninitialized);
  const bool need256 = expected && expected->hashes.contains("sha256");
  const bool need1 = expected && expected->hashes.contains("sha1");
  qint64 bytes = 0;
  while (true) {
    const auto n = input.read(buffer.data(), buffer.size());
    if (n < 0)
      return std::unexpected(input.errorString());
    if (n == 0)
      break;
    bytes += n;
    const QByteArrayView chunk(buffer.constData(), n);
    sha512.addData(chunk);
    if (need1)
      sha1.addData(chunk);
    if (need256)
      sha256.addData(chunk);
  }
  ModFile result;
  result.fileName = info.fileName();
  result.size = bytes;
  result.hashes.insert("sha512", QString::fromLatin1(sha512.result().toHex()));
  if (need1)
    result.hashes.insert("sha1", QString::fromLatin1(sha1.result().toHex()));
  if (need256)
    result.hashes.insert("sha256",
                         QString::fromLatin1(sha256.result().toHex()));
  bool verified = !expected;
  if (expected) {
    for (auto it = result.hashes.cbegin(); it != result.hashes.cend(); ++it) {
      if (!expected->hashes.contains(it.key()))
        continue;
      verified = true;
      if (it.value() != expected->hashes.value(it.key()).toLower()) {
        verified = false;
        break;
      }
    }
  }
  if (!verified || bytes != info.size())
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "文件校验失败：%1").arg(info.fileName()));
  return result;
}
ModFile fingerprint(const QByteArray &data) {
  ModFile result;
  result.size = data.size();
  result.hashes.insert(
      "sha512",
      QString::fromLatin1(
          QCryptographicHash::hash(data, QCryptographicHash::Sha512).toHex()));
  return result;
}
QJsonObject describe(const ModFile &file) {
  return {{"size", file.size}, {"sha512", file.hashes.value("sha512")}};
}
Result<ModFile> readDescription(const QJsonObject &obj) {
  ModFile file;
  file.size = obj["size"].toInteger(-1);
  const auto strong = obj["sha512"].toString();
  const auto sha1 = obj["sha1"].toString();
  if (file.size < 0 || (strong.isEmpty() && sha1.isEmpty()) ||
      (!strong.isEmpty() && !usableDigest(strong, 128)) ||
      (!sha1.isEmpty() && !usableDigest(sha1, 40)))
    return std::unexpected(QCoreApplication::translate("ModUpdate", "文件清单的大小或摘要无效。"));
  if (!strong.isEmpty())
    file.hashes.insert("sha512", strong.toLower());
  if (!sha1.isEmpty())
    file.hashes.insert("sha1", sha1.toLower());
  return file;
}
Result<QJsonObject> readObject(const QString &path) {
  QFile file(path);
  const QFileInfo info(path);
  if (!info.isFile() || info.isSymLink() || info.isJunction() ||
      info.size() > 64 * 1024 * 1024 || !file.open(QIODevice::ReadOnly))
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "无法读取更新记录：%1").arg(info.fileName()));
  const auto doc = QJsonDocument::fromJson(file.readAll());
  if (!doc.isObject())
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "更新记录损坏：%1").arg(info.fileName()));
  return doc.object();
}

QString label(const ModRelease &release) {
  return release.version.isEmpty() || release.version == release.releaseId
             ? release.releaseId
             : release.version + " (" + release.releaseId + ")";
}

const ModFile *primary(const ModRelease &release, bool pack) {
  const ModFile *selected = nullptr;
  int count = 0, primaries = 0;
  for (const auto &file : release.files) {
    if (!file.fileName.endsWith(pack ? ".mrpack" : ".jar", Qt::CaseInsensitive))
      continue;
    ++count;
    if (file.primary)
      ++primaries;
    if (!selected || file.primary)
      selected = &file;
  }
  if (!selected || (count > 1 && primaries != 1) ||
      !safeRelative(selected->fileName) || selected->fileName.contains('/') ||
      !usableDownload(*selected))
    return nullptr;
  return selected;
}

bool compatible(const ModRelease &release, const Target &target, bool pack) {
  return release.minecraftVersions.contains(target.spec.minecraftVersion) &&
         ((pack && target.loader.isEmpty()) ||
          release.loaders.contains(target.loader));
}
bool inChannel(const ModRelease &release, ModRelease::Channel channel) {
  return release.channel != ModRelease::Channel::Unknown &&
         release.channel <= channel;
}

Result<ModInfo> fetch(const Source &source, const ModRef &ref,
                      ModFilter filter) {
  if (!source.lookup || source.id.isEmpty() || ref.sourceId != source.id ||
      (ref.releaseId.isEmpty() && ref.projectId.isEmpty()))
    return std::unexpected(QCoreApplication::translate("ModUpdate", "无法查询此来源或缺少项目标识。"));
  ModInfo result;
  QSet<QString> cursors, ids;
  QString cursor;
  do {
    if (cancelled(source.cancelled))
      return std::unexpected(QCoreApplication::translate("ModUpdate", "已取消检查。"));
    if (cursors.contains(cursor) || cursors.size() >= 1024)
      return std::unexpected(QCoreApplication::translate("ModUpdate", "版本响应分页异常。"));
    cursors.insert(cursor);
    auto page = source.lookup({ref, filter, cursor});
    if (!page)
      return std::unexpected(page.error().message);
    const auto &project = page->project.ref;
    if (project.sourceId != source.id || project.projectId.isEmpty() ||
        (!ref.projectId.isEmpty() && ref.projectId != project.projectId) ||
        (!cursor.isEmpty() &&
         project.projectId != result.project.ref.projectId) ||
        (!ref.releaseId.isEmpty() &&
         (!page->nextCursor.isEmpty() || page->releases.size() != 1)))
      return std::unexpected(QCoreApplication::translate("ModUpdate", "来源返回了不匹配的项目。"));
    result.project = page->project;
    for (auto &release : page->releases) {
      if (release.releaseId.isEmpty() || ids.contains(release.releaseId) ||
          (!ref.releaseId.isEmpty() && release.releaseId != ref.releaseId))
        return std::unexpected(
            QCoreApplication::translate("ModUpdate", "来源返回了无效或重复的发布 ID。"));
      ids.insert(release.releaseId);
      result.releases.append(std::move(release));
    }
    cursor = page->nextCursor;
  } while (!cursor.isEmpty());
  std::ranges::sort(result.releases,
                    [](const ModRelease &a, const ModRelease &b) {
                      if (a.publishedAt != b.publishedAt)
                        return a.publishedAt > b.publishedAt;
                      return a.releaseId < b.releaseId;
                    });
  return result;
}

Result<Candidate> candidates(const Target &target, const Source &source,
                             const ModRef &current, ModRelease::Channel channel,
                             bool pack) {
  const ModRef project{current.sourceId, current.projectId, {}};
  auto versions =
      fetch(source, project, {target.spec.minecraftVersion, target.loader});
  if (!versions)
    return std::unexpected(versions.error());
  Candidate item;
  item.project = project;
  item.title = versions->project.name.isEmpty() ? project.projectId
                                                : versions->project.name;
  const auto it = std::ranges::find(versions->releases, current.releaseId,
                                    &ModRelease::releaseId);
  if (it != versions->releases.end())
    item.current = *it;
  else {
    auto exact = fetch(source, current);
    if (!exact)
      return std::unexpected(exact.error());
    item.current = exact->releases.first();
  }
  if (!item.current.publishedAt.isValid())
    return std::unexpected(
        QCoreApplication::translate("ModUpdate", "已安装版本没有有效发布时间，不能判断更新顺序。"));
  for (const auto &version : std::as_const(versions->releases)) {
    if (version.releaseId != current.releaseId &&
        version.publishedAt > item.current.publishedAt &&
        inChannel(version, channel) && compatible(version, target, pack) &&
        primary(version, pack))
      item.upgrades.append(version);
  }
  return item;
}

bool executable(const Plan &plan) {
  return plan && plan->errors.isEmpty() && !plan->changes.isEmpty();
}

QDir planInstance(const Plan &plan) {
  return plan ? plan->target.instance : QDir{};
}

QString preview(const Plan &plan) {
  if (!plan)
    return QCoreApplication::translate("ModUpdate", "尚未生成更新预览。");
  QStringList lines{
      QCoreApplication::translate("ModUpdate", "实例 · %1").arg(plan->target.instance.dirName())};
  for (const auto &reason : plan->errors)
    lines.append(QCoreApplication::translate("ModUpdate", "无法应用 · ") + reason);
  lines.append(plan->notes);
  qint64 size = 0;
  int additions = 0, replacements = 0, removals = 0;
  QStringList files;
  for (auto it = plan->changes.cbegin(); it != plan->changes.cend(); ++it) {
    if (it.key() == manifestPath)
      continue;
    const auto action = !it->before ? QCoreApplication::translate("ModUpdate", "新增")
                        : !it->after ? QCoreApplication::translate("ModUpdate", "移除")
                                     : QCoreApplication::translate("ModUpdate", "替换");
    if (!it->before)
      ++additions;
    else if (!it->after)
      ++removals;
    else
      ++replacements;
    files.append(action + " · " + it.key());
    if (it->after && it->after->localPath.isEmpty() &&
        it->after->file.size > 0 &&
        it->after->file.size <= std::numeric_limits<qint64>::max() - size)
      size += it->after->file.size;
  }
  if (!files.isEmpty())
    lines.append(QCoreApplication::translate("ModUpdate", "新增 %1 个 · 替换 %2 个 · 移除 %3 个")
                     .arg(additions)
                     .arg(replacements)
                     .arg(removals));
  lines.append(files);
  if (size)
    lines.append(QCoreApplication::translate("ModUpdate", "待获取文件总量 · ") + QLocale().formattedDataSize(size) +
                 QCoreApplication::translate("ModUpdate", "（命中共享库可减少下载）"));
  return lines.join('\n');
}
} // namespace ModUpdate
