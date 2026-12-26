#pragma once

#include "JavaRuntime/JavaRuntimeInstaller.hpp"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>
#include <archive.h>
#include <archive_entry.h>

namespace JavaFixture {
using zml::java::Target;

inline QString version(const Target &target, int security) {
    if (target.major == 8) return QStringLiteral("1.8.0_%1").arg(security);
    return security ? QStringLiteral("%1.0.%2").arg(target.major).arg(security) : QString::number(target.major);
}

inline QJsonObject entry(const Target &target, const QByteArray &bytes, int security = 7, int build = 1) {
    const auto tag = target.major == 8 ? QStringLiteral("jdk8u%1-b%2").arg(security).arg(build, 2, 10, QChar('0'))
        : QStringLiteral("jdk-%1+%2").arg(version(target, security)).arg(build);
    const auto fileVersion = target.major == 8 ? QStringLiteral("8u%1b%2").arg(security).arg(build, 2, 10, QChar('0'))
        : QStringLiteral("%1_%2").arg(version(target, security)).arg(build);
    const auto name = QStringLiteral("OpenJDK%1U-jre_%2_%3_hotspot_%4").arg(target.major)
        .arg(target.arch, target.os, fileVersion) +
        (target.os == "windows" ? ".zip" : ".tar.gz");
    const auto link = QStringLiteral("https://github.com/adoptium/temurin%1-binaries/releases/download/%2/%3")
        .arg(target.major).arg(QString::fromLatin1(QUrl::toPercentEncoding(tag)), name);
    const QJsonObject file{{"link", link}, {"name", name}, {"size", bytes.size()},
        {"checksum", QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())}};
    const QJsonObject binary{{"os", target.os}, {"architecture", target.arch}, {"heap_size", "normal"},
        {"image_type", "jre"}, {"jvm_impl", "hotspot"}, {"project", "jdk"}, {"package", file}};
    const QJsonObject release{{"major", target.major}, {"minor", 0}, {"security", security}, {"build", build}};
    return {{"vendor", "eclipse"}, {"release_name", tag}, {"version", release}, {"binary", binary}};
}

inline QByteArray manifest(const QJsonObject &entry) {
    return QJsonDocument(QJsonArray{entry}).toJson(QJsonDocument::Compact);
}

inline QString url(const QJsonObject &entry) {
    return entry.value("binary").toObject().value("package").toObject().value("link").toString();
}

struct File {
    QByteArray path;
    QByteArray bytes;
    int mode = 0644;
    QByteArray link;
};

inline QList<File> files(const Target &target, int security = 7) {
    const auto windows = target.os == "windows";
    const QByteArray release = "JAVA_VERSION=\"" + version(target, security).toUtf8() + "\"\nOS_ARCH=\"" +
        (target.arch == "x64" ? "amd64" : "aarch64") + "\"\nOS_NAME=\"" + (windows ? "Windows" : "Linux") +
        "\"\nIMPLEMENTOR=\"Local fixture\"\n";
    const auto library = windows ? "jdk/bin/server/jvm.dll" : target.major != 8 ? "jdk/lib/server/libjvm.so" :
        target.arch == "x64" ? "jdk/lib/amd64/server/libjvm.so" : "jdk/lib/aarch64/server/libjvm.so";
    return {{"jdk/release", release}, {windows ? "jdk/bin/java.exe" : "jdk/bin/java", "fixture", 0755},
            {library, "local library"}, {target.major == 8 ? "jdk/lib/rt.jar" : "jdk/lib/modules", "classes"}};
}

inline QByteArray archiveBytes(const Target &target, const QList<File> &entries) {
    QByteArray output(512 * 1024, Qt::Uninitialized);
    auto *writer = archive_write_new();
    const bool windows = target.os == "windows";
    bool ok = windows ? archive_write_set_format_zip(writer) == ARCHIVE_OK
                      : archive_write_set_format_pax_restricted(writer) == ARCHIVE_OK &&
                        archive_write_add_filter_gzip(writer) == ARCHIVE_OK;
    size_t size = 0;
    ok &= archive_write_open_memory(writer, output.data(), output.size(), &size) == ARCHIVE_OK;
    for (const auto &file : entries) {
        auto *header = archive_entry_new();
        archive_entry_set_pathname(header, file.path.constData());
        archive_entry_set_filetype(header, file.link.isEmpty() ? AE_IFREG : AE_IFLNK);
        if (!file.link.isEmpty()) archive_entry_set_symlink(header, file.link.constData());
        archive_entry_set_perm(header, file.mode);
        archive_entry_set_size(header, file.bytes.size());
        ok &= archive_write_header(writer, header) == ARCHIVE_OK;
        if (!file.bytes.isEmpty())
            ok &= archive_write_data(writer, file.bytes.constData(), file.bytes.size()) == file.bytes.size();
        archive_entry_free(header);
    }
    ok &= archive_write_close(writer) == ARCHIVE_OK;
    archive_write_free(writer);
    return ok ? output.first(size) : QByteArray{};
}
} // namespace JavaFixture
