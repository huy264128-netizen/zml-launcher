#include "InstanceTools_p.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QRegularExpression>

namespace zml::agent {
bool InstanceTarget::current() const {
  return !identity || detail::Folder(*this).valid();
}

namespace detail {
Folder::Folder(const InstanceTarget &target)
    : path(target.directory), id(target.identity),
      reserveFiles(target.reserveFiles) {
  if (!id && QDir::isAbsolutePath(path)) {
    if (const auto found =
            directoryIdentity(QFileInfo(path).filesystemFilePath()))
      id = *found;
  }
}

bool Folder::valid() const {
  if (!id || !QDir::isAbsolutePath(path))
    return false;
  const QFileInfo info(path);
  const QFileInfo parent(info.dir().absolutePath());
  return !info.isSymLink() && !info.isJunction() && !parent.isSymLink() &&
         !parent.isJunction() &&
         directoryIdentity(info.filesystemFilePath()) == *id;
}

bool Folder::allows(const QString &relative, bool directory) const {
  if (!valid() || relative.isEmpty() || QDir::isAbsolutePath(relative) ||
      relative.contains('\\') || relative.contains(':') ||
      relative.contains(QChar::Null))
    return false;
  QDir current(path);
  const auto parts = relative.split('/');
  for (qsizetype i = 0; i < parts.size(); ++i) {
    const auto &part = parts.at(i);
    if (part.isEmpty() || part == "." || part == "..")
      return false;
    const QFileInfo entry(current, part);
    const bool dir = directory || i + 1 < parts.size();
    if (entry.isSymLink() || entry.isJunction() ||
        (entry.exists() && !(dir ? entry.isDir() : entry.isFile())))
      return false;
    current = QDir(entry.absoluteFilePath());
  }
  return true;
}

QJsonObject error(const QString &message) { return {{"error", message}}; }

QString digest(const QByteArray &bytes) {
  return QString::fromLatin1(
      QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

ToolField offsetField() {
  return {"offset", QStringLiteral("从 0 开始，续页使用 nextOffset"), IntegerField{0, 1000000}};
}

// 用于配置全文、日志单行及不受信任的展示字段。敏感行整体舍弃，避免只删去
// 多段值中的第一段。路径检查也覆盖 Windows、UNC、网址和编码形式。
bool sensitive(const QString &value) {
  static const QRegularExpression credentials(QStringLiteral(
      R"rx((?ix)[\x00-\x08\x0b\x0c\x0e-\x1f\x7f\p{Cf}\x{2028}\x{2029}]
      | (?:access|refresh|id|auth|session|client)[_\s.-]*(?:token|secret|id|key)
      | (?:auth|authorization|device|verification|access)[_\s.-]*code | XBL3\.0 | \b(?:oauth|jwt|otp)\b
      | (?:api|private|secret|encryption|license|signing|security)[_\s.-]*key
      | auth(?:orization|entication)?\b | bearer\b | password | passphrase | passwd | credential
      | token | secret | cookie | session(?:id)?\b | xbox | xuid | uuid | player[_\s.-]*name
      | user[_\s.-]*(?:name|id) | account | webhook | 密钥 | 令牌 | 密码 | 凭据 | 手机号 | 邮箱
      | (?:sk|ghp|github_pat)[_-][a-z0-9_-]{5,} | AKIA[A-Z0-9]{16}
      | eyJ[a-z0-9_-]+\.[a-z0-9_-]+ | [a-z0-9+_=-]{30,}
      | [0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}
      | (?:\d{1,3}\.){3}\d{1,3}(?::\d+)?\b | [\w.+-]+@[\w.-]+\.[a-z]{2,}
    )rx"));
  static const QRegularExpression locations(QStringLiteral(
      R"rx((?ix)(?:https?|ftp|file|jar)[:%] | [a-z]:[\\/] | \\\\ | %(?:25)*(?:2f|5c)
      | (?<![\w.])/[^\s/] | ~[/\\] | \$\{ | %(?:userprofile|appdata|localappdata|homepath)%
      | \$(?:home|user|pwd)\b | /(?:home|users|var|root|tmp|opt|private|mnt|media)/
    )rx"));
  return value.contains(credentials) || value.contains(locations);
}

QString publicLabel(const QString &value, qsizetype limit) {
  if (value.contains('/') || value.contains('\\') || value.contains('\n') ||
      value.contains('\r') || sensitive(value))
    return QCoreApplication::translate("Agent", "[已隐藏]");
  return value.left(limit);
}
} // namespace detail
} // namespace zml::agent
