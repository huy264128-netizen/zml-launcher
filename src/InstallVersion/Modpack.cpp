#include "InstallVersion/Modpack.hpp"
#include <QCoreApplication>
#include <archive.h>
#include <archive_entry.h>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

namespace {
bool safePath(const QString &path) {
    static const QRegularExpression invalid(R"([\\:*?"<>|\x00-\x1f])");
    static const QRegularExpression device(R"(^(con|prn|aux|nul|com[1-9]|lpt[1-9])($|\.))",
                                            QRegularExpression::CaseInsensitiveOption);
    if (path.size() > 1024 || path.contains(invalid) || path.section('/', 0, 0).toLower() == "zml") return false;
    for (const auto &part : path.split('/'))
        if (part.isEmpty() || part.endsWith('.') || part.endsWith(' ') || part.contains(device)) return false;
    return true;
}

std::expected<void, QString> parseIndex(Modpack &pack, const QJsonObject &index) {
    pack.name = index["name"].toString().trimmed();
    if (index["formatVersion"].toInt() != 1 || index["game"] != "minecraft" ||
        pack.name.isEmpty() || !index["files"].isArray())
        return std::unexpected(QCoreApplication::translate("InstallVersion", "无效或不支持的 Modrinth 整合包清单。"));
    const auto deps = index["dependencies"].toObject();
    static const QRegularExpression version(R"(\A[A-Za-z0-9][A-Za-z0-9._+-]{0,127}\z)");
    for (auto it = deps.begin(); it != deps.end(); ++it) {
        const auto value = it.value().toString();
        if (!version.match(value).hasMatch() || value.endsWith('.'))
            return std::unexpected(QCoreApplication::translate("InstallVersion", "整合包依赖版本无效。"));
        if (it.key() == "minecraft") pack.spec.minecraftVersion = value;
        else if (it.key() == "fabric-loader") pack.spec.fabricVersion = value;
        else if (it.key() == "quilt-loader") pack.spec.quiltVersion = value;
        else if (it.key() == "forge") pack.spec.forgeVersion = value;
        else if (it.key() == "neoforge") pack.spec.neoforgeVersion = value;
        else return std::unexpected(QCoreApplication::translate("InstallVersion", "不支持的整合包依赖：%1").arg(it.key()));
    }
    if (pack.spec.minecraftVersion.isEmpty() || deps.size() > 2)
        return std::unexpected(QCoreApplication::translate("InstallVersion", "缺少 Minecraft 版本或加载器冲突。"));

    auto baseline = pack.updateManifest["files"].toObject();
    QSet<QString> paths;
    const auto files = index["files"].toArray();
    for (const auto &entry : files) {
        const auto item = entry.toObject();
        const auto client = item["env"].toObject()["client"].toString("required");
        if (client == "unsupported") continue;
        const auto path = item["path"].toString();
        VersionInstallFile file;
        file.size = item["fileSize"].toInteger(-1);
        file.sha1 = item["hashes"].toObject()["sha1"].toString();
        static const QRegularExpression digest(R"(\A[a-fA-F0-9]{40}\z)");
        if ((client != "required" && client != "optional") || !safePath(path) ||
            paths.contains(path.toCaseFolded()) || file.size < 0 || !digest.match(file.sha1).hasMatch())
            return std::unexpected(QCoreApplication::translate("InstallVersion", "整合包文件信息无效或路径重复：%1").arg(path));
        paths.insert(path.toCaseFolded());
        file.path = pack.game.filePath(path);
        static const QSet<QString> hosts{"cdn.modrinth.com", "github.com", "raw.githubusercontent.com", "gitlab.com"};
        for (const auto &link : item["downloads"].toArray()) {
            const QUrl url(link.toString(), QUrl::StrictMode);
            if (url.isValid() && url.scheme() == "https" && hosts.contains(url.host()) &&
                url.userInfo().isEmpty() && url.port(443) == 443) {
                file.url = url;
                break;
            }
        }
        if (file.url.isEmpty()) return std::unexpected(QCoreApplication::translate("InstallVersion", "缺少受支持的下载地址：%1").arg(path));
        // 包内覆盖文件优先于清单下载。
        if (!QFileInfo::exists(file.path)) {
            const auto sha512 = item["hashes"].toObject()["sha512"].toString().toLower();
            static const QRegularExpression strongDigest(R"(\A[a-f0-9]{128}\z)");
            if (!sha512.isEmpty() && !strongDigest.match(sha512).hasMatch())
                return std::unexpected(QCoreApplication::translate("InstallVersion", "整合包文件 SHA-512 无效：%1").arg(path));
            baseline.insert(path, QJsonObject{{"size", file.size}, {"sha1", file.sha1.toLower()}, {"sha512", sha512}});
            pack.files.append(file);
        }
        else if (!QFileInfo(file.path).isFile()) return std::unexpected(QCoreApplication::translate("InstallVersion", "整合包路径冲突：%1").arg(path));
    }
    pack.updateManifest.insert("files", baseline);
    pack.updateManifest.insert("name", pack.name);
    pack.updateManifest.insert("version", index["versionId"].toString());
    pack.updateManifest.insert("dependencies", deps);
    return {};
}
}

std::expected<std::shared_ptr<Modpack>, QString> Modpack::unpack(const QString &path, const QDir &root) {
    const auto canonical = root.canonicalPath();
    if (canonical.isEmpty()) return std::unexpected(QCoreApplication::translate("InstallVersion", "游戏目录不存在。"));
    auto pack = std::make_shared<Modpack>(QDir(canonical));
    if (!pack->workspace.isValid() || !pack->game.mkpath("."))
        return std::unexpected(QCoreApplication::translate("InstallVersion", "无法创建整合包暂存目录。"));
    std::unique_ptr<archive, decltype(&archive_read_free)> reader(archive_read_new(), archive_read_free);
    auto *zip = reader.get();
    archive_read_support_format_zip(zip);
#ifdef Q_OS_WIN
    const int opened = archive_read_open_filename_w(zip, path.toStdWString().c_str(), 65536);
#else
    const int opened = archive_read_open_filename(zip, QFile::encodeName(path).constData(), 65536);
#endif
    const auto invalid = std::unexpected(QCoreApplication::translate("InstallVersion", "整合包损坏、包含不安全路径或超出解压限制。"));
    if (opened != ARCHIVE_OK) return invalid;
    QFile original(path);
    QCryptographicHash hash(QCryptographicHash::Sha512);
    if (!original.open(QIODevice::ReadOnly) || !hash.addData(&original)) return invalid;
    original.close();
    pack->updateManifest = {{"schema", 1}, {"source", "modrinth"},
                            {"archiveSha512", QString::fromLatin1(hash.result().toHex())}};
    QJsonObject overrides;
    QByteArray index;
    QSet<QString> seen, clientPaths;
    qint64 remaining = 4LL * 1024 * 1024 * 1024;
    archive_entry *entry;
    int result, count = 0;
    while ((result = archive_read_next_header(zip, &entry)) == ARCHIVE_OK) {
        if (++count > 50000 || archive_entry_symlink(entry) || archive_entry_hardlink(entry)) return invalid;
        if (archive_entry_filetype(entry) == AE_IFDIR) continue;
        const auto name = QString::fromUtf8(archive_entry_pathname_utf8(entry));
        if (archive_entry_filetype(entry) != AE_IFREG || name.isEmpty()) return invalid;
        const bool manifest = name == "modrinth.index.json";
        const bool client = name.startsWith("client-overrides/");
        if (!manifest && !client && !name.startsWith("overrides/")) continue;
        if (seen.contains(name.toCaseFolded())) return invalid;
        seen.insert(name.toCaseFolded());
        QFile output;
        QCryptographicHash content(QCryptographicHash::Sha512);
        if (!manifest) {
            const auto relative = name.section('/', 1);
            if (!safePath(relative)) return invalid;
            if (!client && clientPaths.contains(relative)) continue;
            if (client) clientPaths.insert(relative);
            output.setFileName(pack->game.filePath(relative));
            if (!QDir().mkpath(QFileInfo(output).absolutePath()) || !output.open(QIODevice::WriteOnly))
                return std::unexpected(QCoreApplication::translate("InstallVersion", "无法解压文件：%1").arg(relative));
        }
        char buffer[65536];
        for (;;) {
            const auto size = archive_read_data(zip, buffer, sizeof buffer);
            if (!size) break;
            if (size < 0 || (remaining -= size) < 0) return invalid;
            if (manifest) {
                if (index.size() + size > 16 * 1024 * 1024) return invalid;
                index.append(buffer, size);
            } else {
                if (output.write(buffer, size) != size) return std::unexpected(output.errorString());
                content.addData(QByteArrayView(buffer, size));
            }
        }
        if (!manifest) {
            if (!output.flush()) return std::unexpected(output.errorString());
            overrides.insert(name.section('/', 1), QJsonObject{{"size", output.size()},
                {"sha512", QString::fromLatin1(content.result().toHex())}});
        }
    }
    if (result != ARCHIVE_EOF) return invalid;
    pack->updateManifest.insert("files", overrides);
    if (auto parsed = parseIndex(*pack, QJsonDocument::fromJson(index).object()); !parsed)
        return std::unexpected(parsed.error());
    return pack;
}
