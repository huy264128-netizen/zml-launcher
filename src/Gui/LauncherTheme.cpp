#include "Gui/LauncherTheme.hpp"
#include "File/ResourceZip.hpp"
#include <QBuffer>
#include <QCoreApplication>
#include <QFile>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtEndian>
#include <algorithm>

namespace LauncherTheme {
namespace {
constexpr qsizetype sheetLimit = 256 * 1024;
constexpr qsizetype packageLimit = 8 * 1024 * 1024;
constexpr qsizetype imageLimit = 2 * 1024 * 1024;
constexpr qsizetype manifestLimit = 16 * 1024;
const QString builtinPrefix = QStringLiteral("builtin:");
const QString packagePrefix = QStringLiteral("package:");
const QDir resources(QStringLiteral(":/themes"));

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
bool packageId(const QString &name) {
  static const QRegularExpression id(R"(\A[a-z0-9]+(?:[.-][a-z0-9]+)*\z)");
  return name.size() <= 96 && validId(name) && id.match(name).hasMatch();
}

QByteArray readLimited(const QString &path, qsizetype limit) {
  QFile file(path);
  const QFileInfo info(file);
  if (!safe(info) || !info.isFile() || info.size() > limit ||
      !file.open(QIODevice::ReadOnly))
    return {};
  const auto bytes = file.read(limit + 1);
  if (file.error() != QFile::NoError || bytes.size() > limit)
    return {};
  return bytes;
}

QString badPackage() {
  return QCoreApplication::translate(
      "LauncherTheme",
      "新版主题包的根目录只能包含 theme.qss、logo.png 和 theme.json。");
}

QImage readLogo(const QDir &dir) {
  auto data = readLimited(dir.filePath("logo.png"), imageLimit);
  // 在调用图片插件前核对 PNG 文件头和 IHDR，禁止根据扩展名尝试其他格式。
  if (data.size() < 33 || !data.startsWith("\x89PNG\r\n\x1a\n") ||
      data.sliced(12, 4) != "IHDR")
    return {};
  const auto width = qFromBigEndian<quint32>(data.constData() + 16);
  const auto height = qFromBigEndian<quint32>(data.constData() + 20);
  if (width != height || (width != 128 && width != 256))
    return {};
  QBuffer buffer(&data);
  if (!buffer.open(QIODevice::ReadOnly))
    return {};
  QImageReader reader(&buffer, "png");
  reader.setAutoDetectImageFormat(false);
  const QSize expected(width, height);
  if (reader.size() != expected)
    return {};
  const auto image = reader.read();
  return image.size() == expected ? image : QImage{};
}

std::expected<ThemeColors, QString> readColors(const QJsonObject &object) {
  if (object.value("version").toInt() != 1)
    return std::unexpected(QCoreApplication::translate(
        "LauncherTheme", "完整主题需要 colors 对象，且 colors.version 必须为 1。"));

  static const QRegularExpression rgb(R"(\A#[0-9a-fA-F]{6}\z)");
  ThemeColors colors;
  static constexpr auto fields = ThemeColors::fields();
  for (const auto &[name, field] : fields) {
    const auto key = QLatin1StringView(name);
    const auto value = object.value(key).toString();
    if (!rgb.match(value).hasMatch())
      return std::unexpected(QCoreApplication::translate(
          "LauncherTheme", "颜色 colors.%1 缺失或无效，请填写 #RRGGBB。").arg(key));
    colors.*field = QColor::fromString(value);
  }
  if (object.size() != qsizetype(fields.size()) + 1)
    return std::unexpected(QCoreApplication::translate(
        "LauncherTheme", "colors 含有未支持的颜色角色，请检查清单版本。"));
  return colors;
}

std::expected<Theme, QString> readPackage(const QDir &dir) {
  const auto files = dir.entryList(QDir::AllEntries | QDir::Hidden |
                                   QDir::System | QDir::NoDotAndDotDot);
  if (files.size() != 3 || !files.contains("theme.qss") ||
      !files.contains("theme.json") || !files.contains("logo.png"))
    return std::unexpected(badPackage());
  const auto badManifest = std::unexpected(QCoreApplication::translate(
      "LauncherTheme",
      "请检查 theme.json 的 UTF-8 编码、格式版本和必填字段。"));
  const auto data = readLimited(dir.filePath("theme.json"), manifestLimit);
  if (data.isEmpty() || !data.isValidUtf8() || data.contains('\0'))
    return badManifest;
  const auto object = QJsonDocument::fromJson(data).object();
  const auto text = [&object](const QString &key, qsizetype limit) {
    const auto value = object.value(key).toString().simplified();
    if (value.size() > limit || value.contains(QChar::Null))
      return QString{};
    return value;
  };
  Theme theme;
  theme.id = object.value("id").toString();
  theme.name = text("name", 96);
  theme.description = text("description", 512);
  theme.author = text("author", 128);
  theme.version = text("version", 64);
  const int version = object.value("formatVersion").toInt();
  if ((version != 1 && version != 2) || !packageId(theme.id) ||
      theme.name.isEmpty() || theme.description.isEmpty() || theme.version.isEmpty())
    return badManifest;
  if (version == 2 || object.contains("colors")) {
    auto colors = readColors(object.value("colors").toObject());
    if (!colors)
      return std::unexpected(colors.error());
    if (object.value("iconStyle").toString() == "angular")
      colors->iconStyle = ThemeColors::IconStyle::Angular;
    theme.colors = std::move(*colors);
  }
  //: 已生效的界面语言标识。英文翻译填 en，不能跟随尚未重启的语言偏好。
  if (QCoreApplication::translate("LauncherTheme", "zh_CN") == "zh_CN") {
    if (const auto name = text("nameZh", 96); !name.isEmpty())
      theme.name = name;
    if (const auto description = text("descriptionZh", 512); !description.isEmpty())
      theme.description = description;
  }
  theme.logo = readLogo(dir);
  if (theme.logo.isNull())
    return std::unexpected(QCoreApplication::translate(
        "LauncherTheme", "logo.png 必须是 128 × 128 或 256 × 256 的 PNG 图片。"));
  return theme;
}

Result readSheet(const QDir &dir, const std::optional<ThemeColors> &colors) {
  const auto data = readLimited(dir.filePath("theme.qss"), sheetLimit);
  if (data.isEmpty() || !data.isValidUtf8() || data.contains('\0'))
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

  // 只有经完整校验的颜色才可进入样式表，展开值始终是固定长度的十六进制颜色。
  static const QRegularExpression token(R"(\btheme\s*\(\s*([A-Za-z]+)\s*\)|\btheme\s*\()",
                                        QRegularExpression::CaseInsensitiveOption);
  if (sheet.contains(token)) {
    QString resolved;
    qsizetype start = 0;
    static constexpr auto fields = ThemeColors::fields();
    for (const auto &match : token.globalMatch(sheet)) {
      const auto key = match.capturedView(1);
      if (key.isEmpty())
        return std::unexpected(QCoreApplication::translate(
            "LauncherTheme", "theme.qss 中的 theme() 需要有效的颜色角色名。"));
      const auto field = std::ranges::find_if(fields, [key](const auto &field) {
        return key == QLatin1StringView(field.first);
      });
      if (!colors || field == fields.end())
        return std::unexpected(QCoreApplication::translate(
            "LauncherTheme", "theme.qss 引用了无效的颜色角色：%1。").arg(key));
      resolved += sheet.sliced(start, match.capturedStart() - start);
      resolved += (colors.value().*field->second).name();
      start = match.capturedEnd();
    }
    sheet = resolved + sheet.sliced(start);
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

QStringList builtIn() {
  QStringList keys{nativeKey};
  for (const auto &id : resources.entryList(QDir::Dirs | QDir::NoDotAndDotDot,
                                             QDir::Name))
    if (packageId(id))
      keys << builtinPrefix + id;
  return keys;
}

QStringList installed(const QDir &profile) {
  const QDir themes(profile.filePath("themes"));
  if (!safe(QFileInfo(themes.path())))
    return {};
  auto names =
      themes.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks,
                       QDir::Name | QDir::IgnoreCase);
  names.removeIf([&](const QString &name) {
    return !validId(name) || !safe(QFileInfo(themes.filePath(name))) ||
           !QFileInfo(themes.filePath(name + "/theme.qss")).isFile();
  });
  const QDir packages(themes.filePath(".packages"));
  if (safe(QFileInfo(packages.path()))) {
    const auto dirs = packages.entryList(
        QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name);
    for (const auto &id : dirs)
      if (packageId(id) && safe(QFileInfo(packages.filePath(id))))
        names << packagePrefix + id;
  }
  return names;
}

std::expected<Theme, QString> load(const QDir &profile, const QString &key) {
  Theme theme;
  if (key.isEmpty()) {
    theme.name = QCoreApplication::translate("LauncherTheme", "默认主题");
    theme.description = QCoreApplication::translate(
        "LauncherTheme", "使用 ZML 原始样式，跟随系统明暗配色。");
    return theme;
  }
  if (key == lightKey || key == darkKey) {
    theme.key = key;
    theme.name = key == lightKey
        ? QCoreApplication::translate("LauncherTheme", "默认主题 · 强制浅色")
        : QCoreApplication::translate("LauncherTheme", "默认主题 · 强制深色");
    theme.description = QCoreApplication::translate(
        "LauncherTheme", "保留 ZML 默认样式，配色不随系统明暗变化。");
    return theme;
  }
  if (key == nativeKey) {
    theme.key = key;
    theme.source = Source::BuiltIn;
    theme.id = key.mid(builtinPrefix.size());
    theme.name = QCoreApplication::translate("LauncherTheme", "系统原生");
    theme.description = QCoreApplication::translate(
        "LauncherTheme", "使用 Qt 平台控件样式和系统配色，不应用任何 QSS。");
    return theme;
  }
  const bool bundled = key.startsWith(builtinPrefix);
  const bool packaged = key.startsWith(packagePrefix);
  const QDir themes(profile.filePath("themes"));
  if (!bundled && !safe(QFileInfo(themes.path())))
    return std::unexpected(invalid());
  QDir dir;
  if (bundled || packaged) {
    const auto id = key.mid(bundled ? builtinPrefix.size() : packagePrefix.size());
    const QDir root = bundled ? resources : QDir(themes.filePath(".packages"));
    if (!packageId(id) || !safe(QFileInfo(root.path())) ||
        !safe(QFileInfo(root.filePath(id))))
      return std::unexpected(invalid());
    dir = QDir(root.filePath(id));
    auto package = readPackage(dir);
    if (!package)
      return std::unexpected(package.error());
    if (package->id != id || (bundled && !package->colors))
      return std::unexpected(badPackage());
    theme = std::move(*package);
  } else {
    if (!validId(key) || !safe(QFileInfo(themes.filePath(key))))
      return std::unexpected(invalid());
    dir = QDir(themes.filePath(key));
    theme.name = key;
    theme.description = QCoreApplication::translate(
        "LauncherTheme", "从本地 QSS 文件或旧版 ZIP 导入。");
  }
  auto sheet = readSheet(dir, theme.colors);
  if (!sheet)
    return std::unexpected(sheet.error());
  theme.key = key;
  theme.source = bundled ? Source::BuiltIn : Source::Imported;
  theme.sheet = std::move(*sheet);
  return theme;
}

Result style(const QDir &profile, const QString &name) {
  auto theme = load(profile, name);
  if (!theme)
    return std::unexpected(theme.error());
  return std::move(theme->sheet);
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
    const auto readError = [&file] {
      const auto message = QCoreApplication::translate(
          "LauncherTheme", "无法读取 QSS 文件（%1）。");
      return std::unexpected(message.arg(file.errorString()));
    };
    if (!file.open(QIODevice::ReadOnly))
      return readError();
    files["theme.qss"] = file.read(sheetLimit + 1);
    if (file.error() != QFile::NoError)
      return readError();
  } else if (suffix == "zip") {
    int entries = 0;
    qsizetype remaining = packageLimit;
    QByteArray *previous = nullptr;
    auto status = ResourceZip::visit(
        source,
        [&](const QString &path) -> ResourceZip::Result<ResourceZip::Output> {
          if (previous)
            remaining -= previous->size();
          if (files.size() >= 128 ||
              (path != "theme.qss" && path != "theme.json" && !image(path)))
            return std::unexpected(invalid());
          previous = &files[path];
          const auto limit = path == "theme.json" ? manifestLimit
                             : path == "theme.qss" ? sheetLimit : imageLimit;
          return ResourceZip::Output{
              .bytes = previous,
              .byteLimit = qMin(remaining, limit)};
        }, &entries);
    if (!status)
      return std::unexpected(status.error());
    // 有清单就必须完整通过新版校验，不允许降级成旧版主题。
    if (files.contains("theme.json") &&
        (entries != 3 || files.size() != 3 || !files.contains("theme.qss") ||
         !files.contains("logo.png")))
      return std::unexpected(badPackage());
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
  std::optional<ThemeColors> colors;
  auto name = base;
  QDir destination(themes);
  if (files.contains("theme.json")) {
    auto package = readPackage(QDir(stage.path()));
    if (!package)
      return std::unexpected(package.error());
    colors = std::move(package->colors);
    destination = QDir(themes.filePath(".packages"));
    if (!safe(QFileInfo(destination.path())) || !destination.mkpath("."))
      return failed;
    name = package->id;
    // 内置和导入使用独立命名空间。同 ID 的本地副本不会遮蔽内置资源。
    if (destination.exists(name))
      return std::unexpected(QCoreApplication::translate(
          "LauncherTheme", "标识为 %1 的主题已存在，未覆盖原主题。").arg(name));
  } else {
    for (int i = 2; themes.exists(name); ++i)
      name = base + QString(" (%1)").arg(i);
  }
  if (auto checked = readSheet(QDir(stage.path()), colors); !checked)
    return std::unexpected(checked.error());
  if (!QDir().rename(stage.path(), destination.filePath(name)))
    return failed;
  stage.setAutoRemove(false);
  return files.contains("theme.json") ? packagePrefix + name : name;
}
} // namespace LauncherTheme
