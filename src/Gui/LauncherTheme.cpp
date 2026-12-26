#include "Gui/LauncherTheme.hpp"
#include "File/ResourceZip.hpp"
#include <QCoreApplication>
#include <QFile>
#include <QMap>
#include <QRegularExpression>
#include <QTemporaryDir>

namespace LauncherTheme {
namespace {
constexpr qsizetype sheetLimit = 256 * 1024;
constexpr qsizetype packageLimit = 8 * 1024 * 1024;
constexpr qsizetype imageLimit = 2 * 1024 * 1024;

QString invalid() {
  return QCoreApplication::translate(
      "LauncherTheme",
      "请使用有效的 UTF-8 QSS 文件，或根目录含 theme.qss 的 ZIP 包。");
}
QString badAsset() {
  return QCoreApplication::translate(
      "LauncherTheme",
      "图片必须是主题包内的 PNG、JPG 或 JPEG 文件，请检查相对路径。");
}
bool image(const QString &path) {
  const auto suffix = QFileInfo(path).suffix().toLower();
  return suffix == "png" || suffix == "jpg" || suffix == "jpeg";
}
bool safe(const QFileInfo &info) {
  return !info.isSymLink() && !info.isJunction();
}
bool validId(const QString &name) {
  return ResourceZip::validName(name) && !name.startsWith('.');
}
Result readSheet(const QDir &dir) {
  QFile file(dir.filePath("theme.qss"));
  if (!safe(QFileInfo(file)) || !QFileInfo(file).isFile() ||
      !file.open(QIODevice::ReadOnly))
    return std::unexpected(invalid());
  const auto data = file.read(sheetLimit + 1);
  if (file.error() != QFile::NoError || data.size() > sheetLimit ||
      !data.isValidUtf8() || data.contains('\0'))
    return std::unexpected(invalid());
  auto sheet = QString::fromUtf8(data);
  // 只做结构检查，具体选择器和属性由 Qt 解析。
  static const QRegularExpression comments(
      R"(/\*.*?\*/)", QRegularExpression::DotMatchesEverythingOption);
  sheet.remove(comments);
  if (sheet.contains("/*") ||
      sheet.contains("qproperty-", Qt::CaseInsensitive) ||
      sheet.contains('\\') || sheet.contains('@') ||
      !sheet.trimmed().endsWith('}'))
    return std::unexpected(invalid());
  for (const auto &rule : sheet.split('}')) {
    if (rule.trimmed().isEmpty())
      continue;
    const auto brace = rule.indexOf('{');
    if (brace < 1 || rule.left(brace).trimmed().isEmpty() ||
        rule.count('{') != 1 || rule.indexOf(':', brace) < 0)
      return std::unexpected(invalid());
  }

  // Qt 按进程工作目录解析相对图片，改为主题目录中的绝对路径。
  static const QRegularExpression url(
      R"rx(\burl\s*\(\s*(["']?)([^"'()]+?)\1\s*\)|\burl\s*\()rx",
      QRegularExpression::CaseInsensitiveOption);
  QString result;
  qsizetype offset = 0;
  int references = 0;
  for (const auto &match : url.globalMatch(sheet)) {
    if (!match.hasCaptured(2) || ++references > 512)
      return std::unexpected(badAsset());
    const auto relative = match.captured(2).trimmed();
    if (!ResourceZip::validPath(relative) || !image(relative))
      return std::unexpected(badAsset());
    auto path = dir.absolutePath();
    for (const auto &part : relative.split('/')) {
      path += '/' + part;
      if (!safe(QFileInfo(path)))
        return std::unexpected(badAsset());
    }
    const QFileInfo asset(path);
    if (!asset.isFile() || asset.size() > imageLimit || path.contains('"'))
      return std::unexpected(badAsset());
    result += sheet.mid(offset, match.capturedStart() - offset);
    result += "url(\"" + path + "\")";
    offset = match.capturedEnd();
  }
  return result + sheet.mid(offset);
}
} // namespace

QStringList installed(const QDir &profile) {
  const QDir themes(profile.filePath("themes"));
  if (!safe(QFileInfo(themes.path())))
    return {};
  auto names =
      themes.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks,
                       QDir::Name | QDir::IgnoreCase);
  names.removeIf([&](const QString &name) {
    return !validId(name) ||
           !QFileInfo(themes.filePath(name + "/theme.qss")).isFile();
  });
  return names;
}

Result style(const QDir &profile, const QString &name) {
  if (name.isEmpty())
    return QString{};
  const QDir themes(profile.filePath("themes"));
  if (!validId(name) || !safe(QFileInfo(themes.path())) ||
      !safe(QFileInfo(themes.filePath(name))))
    return std::unexpected(invalid());
  return readSheet(QDir(themes.filePath(name)));
}

Result install(const QDir &profile, const QString &source) {
  const QFileInfo input(source);
  const auto base = input.completeBaseName().trimmed();
  const auto suffix = input.suffix().toLower();
  if (!validId(base) || !input.isFile() || !safe(input) ||
      input.size() > packageLimit)
    return std::unexpected(invalid());
  QMap<QString, QByteArray> files;
  if (suffix == "qss") {
    QFile file(source);
    if (!file.open(QIODevice::ReadOnly))
      return std::unexpected(file.errorString());
    files["theme.qss"] = file.read(sheetLimit + 1);
    if (file.error() != QFile::NoError)
      return std::unexpected(file.errorString());
  } else if (suffix == "zip") {
    qsizetype remaining = packageLimit;
    QByteArray *previous = nullptr;
    auto status = ResourceZip::visit(
        source,
        [&](const QString &path) -> ResourceZip::Result<ResourceZip::Output> {
          if (previous)
            remaining -= previous->size();
          if (files.size() >= 128 || (path != "theme.qss" && !image(path)))
            return std::unexpected(invalid());
          previous = &files[path];
          return ResourceZip::Output{
              .bytes = previous,
              .byteLimit = qMin(remaining,
                                path == "theme.qss" ? sheetLimit : imageLimit)};
        });
    if (!status)
      return std::unexpected(status.error());
  } else
    return std::unexpected(invalid());

  const QDir themes(profile.filePath("themes"));
  const auto failed = std::unexpected(QCoreApplication::translate(
      "LauncherTheme", "无法保存主题，请检查文件名和目录写入权限。"));
  if (!safe(QFileInfo(themes.path())) || !themes.mkpath("."))
    return failed;
  QTemporaryDir stage(themes.filePath(".import-XXXXXX"));
  if (!stage.isValid())
    return failed;
  for (auto it = files.cbegin(); it != files.cend(); ++it) {
    QFile out(stage.filePath(it.key()));
    if (!QDir().mkpath(QFileInfo(out).absolutePath()) ||
        !out.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
        out.write(it.value()) != it.value().size() || !out.flush())
      return failed;
  }
  if (auto checked = readSheet(QDir(stage.path())); !checked)
    return std::unexpected(checked.error());
  auto name = base;
  for (int i = 2; themes.exists(name); ++i)
    name = base + QString(" (%1)").arg(i);
  if (!QDir().rename(stage.path(), themes.filePath(name)))
    return failed;
  stage.setAutoRemove(false);
  return name;
}
} // namespace LauncherTheme
