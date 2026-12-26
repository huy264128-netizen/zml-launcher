#include "AutomationPolicy_p.hpp"
#include "AppContext/ConfigManager.hpp"
#include "CloudStorage/StorageManager.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QThread>
#include <algorithm>

namespace zml::automation::detail {
namespace {
using namespace zml::storage;
QString digest(const QByteArray &data) {
  return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

Result<QString> directoryStamp(const QDir &dir) {
  const QFileInfo info(dir.absolutePath());
  const auto identity = directoryIdentity(info.filesystemFilePath());
  if (!dir.isAbsolute() || !identity || info.isSymLink() || info.isJunction())
    return std::unexpected(QCoreApplication::translate("Automation", "无法确认目录身份，路径不存在或含链接。"));
  auto bytes = keyFor(dir).toUtf8();
  for (const auto part : *identity)
    bytes += ':' + QByteArray::number(qulonglong(part));
  if (info.birthTime().isValid()) bytes += ':' + QByteArray::number(info.birthTime().toMSecsSinceEpoch());
  return digest(bytes);
}

Result<QString> policyPath(const QDir &profile, const QDir &game) {
  const auto path = profile.filePath("automation/" + digest(keyFor(game).toUtf8()) + ".json");
  for (const auto &dir : {profile, QFileInfo(path).dir()}) {
    const QFileInfo info(dir.absolutePath());
    if (!dir.isAbsolute() || info.isSymLink() || info.isJunction() || (info.exists() && !info.isDir()))
      return std::unexpected(QCoreApplication::translate("Automation", "启动器策略目录无效或含链接。"));
  }
  const QFileInfo file(path);
  if (file.isSymLink() || file.isJunction() ||
      (file.exists() && (!file.isFile() || hardLinkCount(file.filesystemFilePath()) != 1)))
    return std::unexpected(QCoreApplication::translate("Automation", "策略文件不是独立的普通文件。"));
  return path;
}

bool isDigest(const QString &value) {
  return value.size() == 64 && QByteArray::fromHex(value.toLatin1()).toHex() == value.toLatin1();
}

bool valid(const Settings &s) {
  const auto &p = s.policy;
  return p.intervalMinutes >= 0 && p.intervalMinutes <= 7 * 24 * 60 &&
         p.keepFull >= 0 && p.keepFull <= 1000 && p.sync >= SyncMode::Off &&
         p.sync <= SyncMode::Both &&
         (p.sync == SyncMode::Off ? s.approval.isEmpty() : isDigest(s.approval));
}
} // namespace

QString keyFor(const QDir &game) {
  auto key = QDir::cleanPath(game.absolutePath());
#ifdef Q_OS_WIN
  key = key.toCaseFolded();
#endif
  return key;
}

Result<QString> identityFor(const QDir &game) {
  const auto parent = QFileInfo(game.absolutePath()).dir();
  const auto root = QFileInfo(parent.absolutePath()).dir();
  if ((parent.dirName() != "instances" && parent.dirName() != "versions") ||
      !directoryStamp(parent) || !directoryStamp(root))
    return std::unexpected(QCoreApplication::translate("Automation", "请选择已存在的实例目录。"));
  return directoryStamp(game);
}

Result<Settings> readSettings(const QDir &profile, const QDir &game) {
  const auto identity = identityFor(game);
  if (!identity) return std::unexpected(identity.error());
  const auto path = policyPath(profile, game);
  if (!path) return std::unexpected(path.error());
  Settings result{{}, {}, *identity};
  QFile file(*path);
  if (!file.exists()) return result;
  if (!file.open(QIODevice::ReadOnly) || file.size() > 8192)
    return std::unexpected(QCoreApplication::translate("Automation", "无法读取自动化策略，请检查配置文件。"));
  const auto object = QJsonDocument::fromJson(file.read(8193)).object();
  const auto invalid = QCoreApplication::translate("Automation", "自动化策略已损坏或版本不兼容。请检查后重设策略。");
  if (file.error() != QFile::NoError || object.value("format").toInt() != 1 ||
      !object.value("identity").isString() || !object.value("approval").isString())
    return std::unexpected(invalid);
  for (const auto field : {"beforeInstall", "beforeUpdate", "beforeDisable", "fullOnExit"})
    if (!object.value(field).isBool()) return std::unexpected(invalid);
  auto &p = result.policy;
  p.beforeInstall = object.value("beforeInstall").toBool();
  p.beforeUpdate = object.value("beforeUpdate").toBool();
  p.beforeDisable = object.value("beforeDisable").toBool();
  p.fullOnExit = object.value("fullOnExit").toBool();
  p.intervalMinutes = object.value("intervalMinutes").toInt(-1);
  p.keepFull = object.value("keepFull").toInt(-1);
  p.sync = SyncMode(object.value("sync").toInt(-1));
  result.approval = object.value("approval").toString();
  const auto original = object.value("identity").toString();
  if (!valid(result) || !isDigest(original))
    return std::unexpected(invalid);
  // 同一路径的新实例不继承旧目录的执行权限。
  if (original != *identity) return Settings{{}, {}, *identity};
  return result;
}

Result<void> writeSettings(const QDir &profile, const QDir &game, const Settings &settings) {
  if (!valid(settings) || identityFor(game) != settings.identity)
    return std::unexpected(QCoreApplication::translate("Automation", "策略参数无效或实例已变化，请重新打开。"));
  const auto path = policyPath(profile, game);
  if (!path) return std::unexpected(path.error());
  const auto &p = settings.policy;
  const QJsonObject json{{"format", 1}, {"identity", settings.identity}, {"approval", settings.approval},
                         {"beforeInstall", p.beforeInstall}, {"beforeUpdate", p.beforeUpdate},
                         {"beforeDisable", p.beforeDisable}, {"fullOnExit", p.fullOnExit},
                         {"intervalMinutes", p.intervalMinutes}, {"sync", int(p.sync)}, {"keepFull", p.keepFull}};
  ConfigWriteBatch batch;
  if (auto staged = batch.stage(*path, QJsonDocument(json).toJson()); !staged) return staged;
  return batch.commit();
}

Result<Approval> describe(const QDir &game, SyncMode mode, const StorageManager &manager, const QUuid &session) {
  if (mode <= SyncMode::Off || mode > SyncMode::Both)
    return std::unexpected(QCoreApplication::translate("Automation", "请选择同步方式。"));
  if (manager.thread() != QThread::currentThread() || manager.state() != StorageManager::State::Ready)
    return std::unexpected(QCoreApplication::translate("Automation", "存储账号尚未就绪，请稍后重试。"));
  const auto identity = identityFor(game);
  if (!identity) return std::unexpected(identity.error());
  const auto saved = InstanceSync::binding(game);
  if (!saved) return std::unexpected(saved.error());
  if (!*saved) return std::unexpected(QCoreApplication::translate("Automation", "请在云同步中先绑定账号、同步编号和范围。"));
  const auto &binding = **saved;
  const auto accounts = manager.accounts();
  const auto account = std::ranges::find(accounts, binding.accountId, &StorageAccount::uuid);
  if (account == accounts.cend() || InstanceSync::destinationId(*account) != binding.destination)
    return std::unexpected(QCoreApplication::translate("Automation", "账号或目标已变更，请先在云同步中核对并重新绑定。"));
  if (account->provider == Provider::S3 && (mode == SyncMode::Both || mode == SyncMode::Upload))
    return std::unexpected(QCoreApplication::translate("Automation", "S3 写入测试需要单独确认，请使用手动云同步。"));
  const bool local = account->provider == Provider::Local;
  QString proof = session.toString();
  if (local) {
    const auto folder = directoryStamp(QDir(account->rootDirectory));
    if (!folder) return std::unexpected(folder.error());
    proof = *folder;
  }
  // StorageManager 不公开密钥版本。远程许可只在本会话内有效，保存/重载账号即失效。
  const QJsonArray fields{*identity, int(mode), binding.accountId.toString(), binding.channel.toString(),
                          binding.destination, binding.worlds, binding.mods, binding.manifest,
                          QJsonArray::fromStringList(account->grantedScopes), proof};
  QStringList scope;
  if (binding.worlds) scope << QCoreApplication::translate("Automation", "存档");
  if (binding.mods) scope << QCoreApplication::translate("Automation", "模组");
  if (binding.manifest) scope << QCoreApplication::translate("Automation", "版本清单");
  const QStringList directions{QString{}, QCoreApplication::translate("Automation", "仅预览"), QCoreApplication::translate("Automation", "允许上传"),
                               QCoreApplication::translate("Automation", "允许下载"), QCoreApplication::translate("Automation", "允许双向传输")};
  const auto location = local ? account->rootDirectory :
      (account->endpoint.isEmpty() ? account->provider : account->endpoint);
  const auto description = QCoreApplication::translate("Automation", "%1 · %2\n%3\n同步编号 %4\n%5 · %6")
      .arg(game.dirName(), directions.at(int(mode)), account->name, binding.channel.toString(QUuid::WithoutBraces),
           location, scope.join(", ")) +
      (local ? QString{} : QCoreApplication::translate("Automation", "\n仅在本次打开启动器期间允许自动访问云端。保存或重新加载账号后也需再次确认。"));
  return Approval{description, digest(QJsonDocument(fields).toJson(QJsonDocument::Compact)), binding};
}
} // namespace zml::automation::detail
