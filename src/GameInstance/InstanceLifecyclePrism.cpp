#include "InstanceLifecycle_p.hpp"
#include "VersionData_p.hpp"
#include "JvmArgManager/JvmArgParser.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QRegularExpression>
#include <tuple>
#include <QUrl>
#include <algorithm>

namespace zml::lifecycle::detail {
namespace {
QString tr(const char *text) { return QCoreApplication::translate("GameInstance", text); }

void fields(const QJsonObject &object, const QStringList &allowed) {
  for (auto it = object.begin(); it != object.end(); ++it)
    require(allowed.contains(it.key()), tr("无法转换 Prism 补丁字段：%1").arg(it.key()));
}

void validateDownload(const QJsonObject &file) {
  fields(file, {"url", "sha1", "size", "id", "totalSize"});
  const QUrl url(file["url"].toString(), QUrl::StrictMode);
  static const QSet<QString> hosts{"libraries.minecraft.net", "launcher.mojang.com", "piston-data.mojang.com",
      "piston-meta.mojang.com", "launchermeta.mojang.com", "files.prismlauncher.org", "repo1.maven.org",
      "repo.maven.apache.org", "maven.minecraftforge.net", "github.com"};
  static const QRegularExpression sha(R"(\A[0-9a-fA-F]{40}\z)");
  require(url.isValid() && url.scheme() == "https" && hosts.contains(url.host()) && url.userInfo().isEmpty() &&
              url.port() == -1 && !url.hasQuery() && !url.hasFragment() && !file.contains("path") &&
              file["sha1"].toString().contains(sha) && file["size"].toInteger() > 0 &&
              file["size"].toInteger() <= 1024LL * 1024 * 1024, tr("远程依赖缺少有效校验或来源不受支持。"));
}

void validateRemoteLibrary(const QJsonObject &lib) {
  fields(lib, {"downloads", "name", "extract", "natives", "rules"});
  const auto files = lib["downloads"].toObject();
  fields(files, {"artifact", "classifiers"});
  require(!files.isEmpty(), tr("远程依赖没有下载描述。"));
  if (files.contains("artifact")) validateDownload(files["artifact"].toObject());
  const auto classifiers = files["classifiers"].toObject();
  for (const auto &item : classifiers) validateDownload(item.toObject());
  const auto natives = lib["natives"].toObject();
  for (const auto &value : natives) {
    auto key = value.toString();
    require(safeName(key.replace("${arch}", "64")) && !classifiers.isEmpty(), tr("平台库分类器无效。"));
  }
}

void addJvmArguments(QJsonArray &dest, const QJsonArray &args) {
  static const QRegularExpression loader(R"(\A-Djava\.system\.class\.loader=[A-Za-z_$][A-Za-z0-9_.$]*\z)");
  static const QRegularExpression module(R"(\A[\w.]+/[\w.]+=ALL-UNNAMED(?:,[\w.]+)*\z)");
  for (qsizetype i = 0; i < args.size(); ++i) {
    const auto arg = args[i].toString();
    dest.append(arg);
    if (arg == "-Dfile.encoding=UTF-8" || arg.contains(loader)) continue;
    require(++i < args.size(), tr("不支持或不完整的 JVM 参数。"));
    const auto value = args[i].toString();
    require((arg == "--enable-native-access" && value == "ALL-UNNAMED") ||
            ((arg == "--add-opens" || arg == "--add-exports") && value.contains(module)),
            tr("补丁包含不支持的 JVM 参数。"));
    dest.append(value);
  }
}

QJsonObject describeJar(const QString &path, const QJsonObject &expected = {}) {
  QFile file(path);
  QCryptographicHash hash(QCryptographicHash::Sha1);
  require(!link(QFileInfo(path)) && file.open(QIODevice::ReadOnly) && file.size() > 0 &&
              file.size() <= 1024LL * 1024 * 1024 && hash.addData(&file) && file.error() == QFile::NoError,
          tr("无法读取 JAR：%1").arg(path));
  const auto sha1 = QString::fromLatin1(hash.result().toHex());
  require((!expected.contains("sha1") || expected["sha1"].toString().toLower() == sha1) &&
              (!expected.contains("size") || expected["size"].toInteger(-1) == file.size()),
          tr("JAR 大小或 SHA-1 校验失败：%1").arg(path));
  return {{"sha1", sha1}, {"size", file.size()}, {"url", ""}};
}

// 只继承本机已安装的托管版本，包不能指定本机目录。记录整个继承链供确认时复查。
VersionData findBase(const Location &target, const QJsonObject &versions, QString &parent,
                     QMap<QString, QByteArray> &dependencies) {
  const QDir folder(target.root.filePath("versions"));
  for (const auto &name : folder.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name)) {
    if (!safeName(name))
      continue;
    const auto config = "versions/" + name + "/zml/version.json";
    QMap<QString, QByteArray> inputs;
    const auto candidate = run([&]() -> std::optional<VersionData> {
      const auto read = [&](const QString &file, qint64 limit) {
        checkParents(target.root, file);
        const auto bytes = readSmall(target.root.filePath(file), limit);
        inputs.insert(file, QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        return parseObject(bytes);
      };
      auto meta = read(config, 65536);
      if (meta.contains("jvmArgsOverride") || meta.contains("jvmArgsDeny") ||
          meta.contains("requireJavaOverride") || folder.exists(name + "/zml/denyLibraries.json") ||
          !meta.value("mmcPatchHash").toString().isEmpty() || meta["managed"] != true || (meta.contains("enableLibOverride") && meta["enableLibOverride"] != false))
        return {};
      // 旧版本可能只有 managed。与 Version::loadJson 一样，从继承链取得缺省的版本号。
      if (!meta.value("minecraftVersion").toString().isEmpty() && spec(meta) != versions)
        return {};
      auto current = name;
      QSet<QString> seen;
      while (true) {
        require(safeName(current) && !seen.contains(current) && seen.size() < 63, tr("托管版本继承关系无效。"));
        seen.insert(current);
        const auto json = read("versions/" + current + '/' + current + ".json", 16 * 1024 * 1024);
        if (!json.contains("inheritsFrom"))
          break;
        current = json["inheritsFrom"].toString();
      }
      auto data = VersionDetail::readMetadata(QDir(folder.filePath(name)));
      if (!data || data->mainClass.isEmpty())
        return {};
      if (!meta.contains("minecraftVersion") || meta["minecraftVersion"] == "")
        meta.insert("minecraftVersion", data->baseId);
      if (spec(meta) != versions)
        return {};
      return std::move(*data);
    });
    if (!candidate || !*candidate)
      continue;
    dependencies = std::move(inputs);
    parent = name;
    return **candidate;
  }
  throw Failure{tr("请先安装对应的托管 Minecraft 版本和加载器，再导入自定义组件：%1")
                    .arg(versions["minecraftVersion"].toString())};
}

} // namespace

void parsePrismSettings(Tree &tree, const QByteArray &bytes) {
  // 只读取实例级选项，不复制账号、命令或本机 Java 路径。
  QMap<QString, QString> fields;
  bool general = true;
  const auto text = QString::fromUtf8(bytes);
  const bool modern = text.contains(QRegularExpression(R"((?m)^\s*ConfigVersion\s*=\s*1\.3\b)"));
  for (const auto &raw : QStringView(text).split('\n')) {
    const auto line = raw.trimmed();
    if (line.startsWith('[')) {
      general = line == u"[General]";
      continue;
    }
    const auto eq = line.indexOf('=');
    if (!general || eq < 1) continue;
    const auto key = line.left(eq).trimmed();
    if (key != u"OverrideJavaArgs" && key != u"OverrideMemory" && key != u"JvmArgs" &&
        key != u"MinMemAlloc" && key != u"MaxMemAlloc") continue;
    auto value = line.mid(eq + 1).trimmed();
    // Qt INI 用外层引号保护包含等号或逗号的值，内部的引号仍属于 JVM 命令行。
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"' &&
        (modern || value.contains('=') || value.contains(',') || value.contains(';')))
      value = value.sliced(1, value.size() - 2);
    QString decoded;
    for (qsizetype i = 0; i < value.size(); ++i) {
      auto c = value.at(i);
      if (!modern && c == '#') break;
      if (c == '\\' && i + 1 < value.size()) {
        c = value.at(++i);
        if (c == 'n') c = '\n';
        else if (c == 't') c = '\t';
        else if (c == 'r' && modern) c = '\r';
      }
      decoded += c;
    }
    fields.insert(key.toString(), decoded.trimmed());
  }
  auto enabled = [&](const QString &key) {
    const auto value = fields.value(key).toLower();
    return value == "true" || value == "1";
  };
  QStringList args;
  if (enabled("OverrideMemory")) {
    auto memory = [&](const QString &key) {
      if (!fields.contains(key)) return 0;
      const int mb = fields.value(key).toInt();
      require(mb > 0, tr("instance.cfg 中的 %1 必须是正整数（MiB）。").arg(key));
      return mb;
    };
    int low = memory("MinMemAlloc"), high = memory("MaxMemAlloc");
    if (high && low > high) std::swap(low, high);
    // ZML 同类参数首项优先，Prism 的内存设置在手写参数之后生效。
    if (low) args << QString("-Xms%1m").arg(low);
    if (high) args << QString("-Xmx%1m").arg(high);
  }
  if (enabled("OverrideJavaArgs")) {
    const auto tokens = VersionDetail::splitLegacy(fields.value("JvmArgs"), {});
    require(bool(tokens), tr("instance.cfg 中的 JvmArgs 引号未闭合。"));
    args += *tokens;
  }
  if (args.isEmpty()) return;
  QJsonArray rows;
  try {
    for (const auto &arg : parseJvmArgList(args))
      rows.append(QJsonObject{{"arguments", QJsonArray::fromStringList(arg.argContent)}});
  } catch (const std::invalid_argument &) {
    throw Failure{tr("instance.cfg 中的 JVM 参数缺少对应的值。")};
  }
  require(QJsonDocument(rows).toJson().size() <= 1024 * 1024, tr("实例 JVM 参数过大。"));
  tree.runtime.insert("jvmArguments", rows);
  validateSettings(tree.runtime);
}

bool prismComponentFile(const QString &name) {
  return name.startsWith("patches/") || name.startsWith("libraries/") || name.startsWith("jarmods/");
}

void convertPrism(Tree &tree, Tree &runtime, const Location &target, const QDir &workspace,
                  QMap<QString, QByteArray> &dependencies) {
  QString parent;
  const bool complete = tree.files.contains("patches/net.minecraft.json");
  const auto base = complete ? VersionData{} : findBase(target, tree.versions, parent, dependencies);
  require(!target.name().contains(';'), tr("版本绑定实例名称不能包含类路径分隔符。"));
  QJsonObject child{{"id", target.name()}, {"inheritsFrom", parent}};
  if (complete) child = {};
  Tree result;
  result.caseSensitiveConfig = tree.caseSensitiveConfig;
  result.kind = tree.kind;
  result.runtime = tree.runtime;
  result.versions = tree.versions;
  QSet<QString> used;
  QSet<QString> coordinates;
  for (const auto &lib : base.libraries)
    coordinates.insert(lib["name"].toString().section(':', 0, 1));
  QJsonArray libraries, game, jvm, components, majors;
  QMap<QString, QString> componentVersions;
  QList<QJsonObject> patches;
  QSet<QString> replaced;
  bool hasLocal = false;
  QStringList mods;
  QString client;
  const auto addGenerated = [&](const QString &name) {
    const auto path = workspace.filePath(name);
    result.add(name, {path, QFileInfo(path).size(), digest(path)});
  };
  const auto local = [&](const QJsonObject &lib, const QString &folder, bool legacy = false) {
    fields(lib, {"name", "MMC-hint", "MMC-displayname", "MMC-filename", "sha1", "size"});
    const auto name = lib["name"].toString();
    static const QRegularExpression coordinate(R"(\A[\w.-]+:[\w.-]+:[\w.+-]+(?::[\w.+-]+)?(?:@jar)?\z)");
    require(legacy || (lib["MMC-hint"] == "local" && name.contains(coordinate)),
            tr("仅支持包内自带的本地 JAR 依赖：%1").arg(name));
    const auto path = legacy ? name : VersionDetail::mavenPath(name).value_or(QString{});
    require(!name.section(':', 3, 3).startsWith("natives-"), tr("暂不支持自定义平台库。"));
    require(!lib.contains("MMC-filename") || lib["MMC-filename"].isString(), tr("本地依赖文件名无效。"));
    const auto file = legacy ? name : lib.value("MMC-filename").toString(path.section('/', -1));
    const auto key = folder + '/' + file;
    require(safeRelative(path) && safeName(file) && file.endsWith(".jar", Qt::CaseInsensitive) &&
                included(key, true) && tree.files.contains(key) && !used.contains(key),
            tr("缺少本地 JAR、重复引用或文件名无效：%1").arg(key));
    used.insert(key);
    const auto entry = tree.files.value(key);
    const auto descriptor = describeJar(entry.source, lib);
    if (folder == "libraries")
      validatePrismJar(entry.source);
    return std::tuple{path, entry, descriptor};
  };

  bool patched = false;
  for (const auto &item : tree.prismDocument["components"].toArray()) {
    const auto component = item.toObject();
    const auto uid = component["uid"].toString();
    const auto key = "patches/" + uid + ".json";
    require(!component.contains("version") || component["version"].isString(), tr("组件版本格式无效。"));
    const auto declared = component.value("version").toString();
    componentVersions.insert(uid, declared);
    components.append(QJsonArray{uid, declared});
    if (!tree.files.contains(key)) {
      require(!patched, tr("自定义补丁必须位于基础组件之后。"));
      continue;
    }
    patched = true;
    used.insert(key);
    const auto patch = parseObject(readSmall(tree.files.value(key).source));
    QStringList allowed{"formatVersion", "uid", "fileId", "name", "version", "order", "mainClass", "mainJar",
                        "libraries", "+libraries", "jarMods", "+jarMods", "+tweakers", "requires", "+jvmArgs",
                        "compatibleJavaMajors", "+traits", "conflicts", "releaseTime", "type", "volatile"};
    if (complete && uid == "net.minecraft")
      allowed << "assetIndex" << "compatibleJavaName" << "minecraftArguments";
    fields(patch, allowed);
    require(!patch.contains("version") || (patch["version"].isString() && safeName(patch["version"].toString())),
            tr("补丁版本无效。"));
    require(!patch.contains("order") || patch["order"].toInteger(INT64_MIN) != INT64_MIN, tr("补丁顺序无效。"));
    componentVersions[uid] = patch.value("version").toString(declared);
    if (patch.contains("minecraftArguments"))
      require(patch["minecraftArguments"].isString() &&
                  !patch["minecraftArguments"].toString().contains(QRegularExpression(R"((?i)(?:--(?:accessToken|session|password)\s+)(?!\$\{auth_(?:access_token|session)\}))")),
              tr("不支持内嵌登录凭据。"));
    // 只记录运行时字段。包名、显示名称、源文件名及安装位置不进入身份。
    auto identity = patch;
    for (const auto field : {"name", "releaseTime", "volatile", "compatibleJavaName", "libraries", "+libraries"})
      identity.remove(field);
    components.append(identity);
    require((!patch.contains("formatVersion") || patch["formatVersion"] == 1) &&
                patch.value("uid").toString(patch["fileId"].toString()) == uid &&
                (!patch.contains("fileId") || patch["fileId"] == uid) &&
                (!component.contains("version") || component["version"] == patch["version"]),
            tr("自定义补丁标识或版本不匹配：%1").arg(uid));
    patches.append(patch);
  }
  std::stable_sort(patches.begin(), patches.end(), [](const auto &a, const auto &b) {
    return a["order"].toInteger() < b["order"].toInteger();
  });
  for (const auto &patch : std::as_const(patches)) {
    const auto uid = patch.value("uid").toString(patch["fileId"].toString());
    for (const auto *field : {"libraries", "+libraries", "jarMods", "+jarMods", "+tweakers", "requires",
                              "+jvmArgs", "compatibleJavaMajors", "conflicts", "+traits"})
      require(!patch.contains(field) || patch[field].isArray(), tr("补丁字段必须是数组：%1").arg(field));
    for (const auto &conflict : patch["conflicts"].toArray()) {
      const auto rule = conflict.toObject();
      fields(rule, {"uid"});
      require(!rule["uid"].toString().isEmpty() && !componentVersions.contains(rule["uid"].toString()),
              tr("补丁组件冲突。"));
    }
    for (const auto &trait : patch["+traits"].toArray())
      require(trait == "FirstThreadOnMacOS", tr("不支持此平台特性。"));
    if (patch.contains("compatibleJavaMajors")) {
      const auto values = patch["compatibleJavaMajors"].toArray();
      require(!values.isEmpty() && majors.isEmpty(), tr("Java 版本要求为空或重复。"));
      for (const auto &value : values) {
        require(value.toInt() > 0 && !majors.contains(value), tr("Java 主版本无效。"));
        majors.append(value);
      }
    }
    addJvmArguments(jvm, patch["+jvmArgs"].toArray());
    require(patch.contains("mainClass") || patch.contains("+jvmArgs") || patch.contains("compatibleJavaMajors") || patch.contains("mainJar") ||
                !patch["libraries"].toArray().isEmpty() || !patch["+libraries"].toArray().isEmpty() ||
                !patch["jarMods"].toArray().isEmpty() || !patch["+jarMods"].toArray().isEmpty() ||
                !patch["+tweakers"].toArray().isEmpty(),
            tr("自定义组件缺少可转换的内容：%1").arg(uid));
    for (const auto &value : patch["requires"].toArray()) {
      const auto req = value.toObject();
      fields(req, {"uid", "equals", "suggests"});
      const auto dependency = req["uid"].toString();
      require(componentVersions.contains(dependency) &&
                  (!req.contains("equals") || req["equals"] == componentVersions.value(dependency)),
              tr("补丁依赖不匹配或无法验证。"));
    }
    static const QRegularExpression javaName(R"(\A[A-Za-z_$][\w$]*(?:\.[A-Za-z_$][\w$]*)*\z)");
    if (patch.contains("mainClass")) {
      require(patch["mainClass"].toString().contains(javaName), tr("补丁启动入口无效。"));
      child.insert("mainClass", patch["mainClass"]);
    }
    for (const auto &tweaker : patch["+tweakers"].toArray()) {
      require(tweaker.toString().contains(javaName), tr("补丁 Tweaker 无效。"));
      game.append("--tweakClass");
      game.append(tweaker);
    }
    for (const auto *field : {"libraries", "+libraries"}) {
      for (const auto &value : patch[field].toArray()) {
        const auto lib = value.toObject();
        const auto name = lib["name"].toString();
        const auto id = name.section(':', 0, 1) + ':' + name.section(':', 3, 3);
        static const QRegularExpression coordinate(R"(\A[\w.-]+:[\w.-]+:[\w.+-]+(?::[\w.+-]+)?(?:@jar)?\z)");
        const auto relative = VersionDetail::mavenPath(name);
        require(name.contains(coordinate) && relative && safeRelative(*relative),
                tr("无效的 Maven 依赖：%1").arg(name));
        if (!complete)
          require(!coordinates.contains(name.section(':', 0, 1)), tr("无法无歧义地替换已有依赖：%1").arg(name));
        if (coordinates.contains(id)) {
          require(complete, tr("重复的增量依赖。"));
          for (qsizetype i = libraries.size(); i-- > 0;) {
            const auto previous = libraries.at(i).toObject();
            const auto old = previous["name"].toString();
            if (old.section(':', 0, 1) + ':' + old.section(':', 3, 3) != id) continue;
            require(!previous.contains("rules") && !lib.contains("rules") &&
                        !previous["downloads"].toObject()["artifact"].toObject().contains("sha256"),
                    tr("不能无损替换平台依赖或随包库。"));
            if (old != name) replaced.insert(old);
            libraries.removeAt(i);
          }
        }
        coordinates.insert(id);
        if (lib.contains("downloads")) {
          require(complete, tr("增量补丁无法替换远程依赖。"));
          validateRemoteLibrary(lib);
          libraries.append(lib);
        } else {
          auto [path, entry, descriptor] = local(lib, "libraries");
          runtime.add("libraries/" + path, entry);
          hasLocal = true;
          descriptor.insert("path", path);
          descriptor.insert("sha256", QString::fromLatin1(entry.sha256));
          libraries.append(QJsonObject{{"name", name}, {"downloads", QJsonObject{{"artifact", descriptor}}}});
        }
      }
    }
    if (complete && uid == "net.minecraft") {
      const auto main = patch["mainJar"].toObject();
      const auto download = main["downloads"].toObject()["artifact"].toObject();
      validateDownload(download);
      const auto assets = patch["assetIndex"].toObject();
      validateDownload(assets);
      require(safeName(assets["id"].toString()) && patch["minecraftArguments"].isString() &&
                  patch.contains("mainClass"), tr("完整 Minecraft 组件缺少必要字段。"));
      child.insert("downloads", QJsonObject{{"client", download}});
      child.insert("assetIndex", assets);
      child.insert("assets", assets["id"]);
      const auto args = VersionDetail::splitLegacy(patch["minecraftArguments"].toString(), {});
      require(bool(args), tr("旧版游戏参数格式无效。"));
      for (auto it = args->crbegin(); it != args->crend(); ++it) game.prepend(*it);
    } else if (patch.contains("mainJar")) {
      require(!complete && client.isEmpty(), tr("不支持多个自定义客户端。"));
      client = std::get<1>(local(patch["mainJar"].toObject(), "libraries")).source;
    }
    require(!complete || (!patch.contains("jarMods") && !patch.contains("+jarMods")), tr("完整组件不能叠加客户端 JAR 修改。"));
    require(!patch.contains("jarMods") || !patch.contains("+jarMods"), tr("JAR 补丁格式冲突。"));
    for (const auto *field : {"jarMods", "+jarMods"})
      for (const auto &value : patch[field].toArray())
        mods.append(std::get<1>(local(value.toObject(), "jarmods", *field == '+')).source);
  }
  require(patched, tr("缺少自定义组件补丁。"));
  for (auto it = tree.files.cbegin(); it != tree.files.cend(); ++it) {
    if (prismComponentFile(it.key()))
      require(used.contains(it.key()), tr("未声明的补丁或本地文件：%1").arg(it.key()));
    else
      result.add(it.key(), it.value());
  }
  if (!complete && client.isEmpty()) {
    client = base.clientJar;
    const auto relative = target.root.relativeFilePath(client);
    checkParents(target.root, relative);
    dependencies.insert(relative, digest(client));
    describeJar(client, base.clientDownload);
    if (mods.isEmpty())
      validatePrismJar(client);
  }
  if (!mods.isEmpty() || client != base.clientJar) {
    const auto jar = target.name() + ".jar";
    const auto output = workspace.filePath(jar);
    if (mods.isEmpty())
      require(QFile::copy(client, output), tr("无法暂存客户端。"));
    else
      mergePrismJar(client, mods, output);
    child.insert("downloads", QJsonObject{{"client", describeJar(output)}});
    addGenerated(jar);
  }
  if (!libraries.isEmpty())
    child.insert("libraries", libraries);
  QJsonObject arguments;
  if (!game.isEmpty()) arguments.insert("game", game);
  if (!arguments.isEmpty()) child.insert("arguments", arguments);
  auto config = tree.versions;
  config.insert("enableLibOverride", hasLocal);
  if (!jvm.isEmpty()) config.insert("jvmArgsOverride", jvm);
  if (!majors.isEmpty()) config.insert("requireJavaOverride", majors);
  const bool shared = !child.contains("downloads") || complete;
  config.insert("managed", shared);
  auto &output = shared ? runtime : result;
  if (!shared) {
    for (auto it = runtime.files.cbegin(); it != runtime.files.cend(); ++it) result.add(it.key(), it.value());
    runtime = {};
  } else {
    child.insert("id", tree.versions["minecraftVersion"]);
    child.insert("zmlMmcComponents", components);
    if (!complete) child.insert("zmlParentClientSha256", QString::fromLatin1(dependencies.value(target.root.relativeFilePath(client))));
    for (const auto &lib : std::as_const(libraries)) replaced.remove(lib.toObject()["name"].toString());
    auto exclusions = replaced.values();
    exclusions.sort();
    const auto deny = QJsonArray::fromStringList(exclusions);
    const auto hash = VersionDetail::mmcHash(child, config, deny, base.metadataDigest);
    config.insert("mmcPatchHash", hash);
    result.versions.insert("mmcPatchHash", hash);
    runtime.instance = "[MMC]" + hash;
    if (!deny.isEmpty()) {
      const auto path = workspace.filePath("zml/denyLibraries.json");
      writeNew(path, QJsonDocument(deny).toJson());
      runtime.add("zml/denyLibraries.json", {path, QFileInfo(path).size(), digest(path)});
    }
  }
  const auto json = (shared ? runtime.instance : target.name()) + ".json";
  const auto metadata = QJsonDocument(child).toJson(QJsonDocument::Compact);
  require(metadata.size() <= 16 * 1024 * 1024, tr("转换后的版本信息过大。"));
  writeNew(workspace.filePath(json), metadata);
  const auto settings = QJsonDocument(config).toJson();
  require(settings.size() <= 64 * 1024, tr("转换后的版本配置过大。"));
  writeNew(workspace.filePath("zml/version.json"), settings);
  for (const auto &key : {json, QString("zml/version.json")}) {
    const auto file = workspace.filePath(key);
    output.add(key, {file, QFileInfo(file).size(), digest(file)});
  }
  tree = std::move(result);
}
} // namespace zml::lifecycle::detail
