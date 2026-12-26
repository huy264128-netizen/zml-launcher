#pragma once

#include "JavaRuntime/JavaRuntimeInstaller.hpp"
#include <QVersionNumber>
#include <atomic>
#include <memory>
#include <optional>

namespace zml::java {

template<typename T> using Result = std::expected<T, QString>;
using Cancellation = std::shared_ptr<std::atomic_bool>;

struct Package {
    Target target;
    QString url;
    QString javaVersion;
    QVersionNumber version;
    QByteArray sha256;
    qint64 size;
};

struct Installation {
    QDir home;
    QByteArray treeHash;
    bool reused = false;
};

constexpr qint64 manifestLimit = 1024 * 1024;
constexpr qint64 packageLimit = 256 * 1024 * 1024;
inline constexpr auto receiptName = ".zml-runtime.json";
[[nodiscard]] Result<QByteArray> verifyHome(const QDir &home, const Target &target, const QString &version,
                                           const std::atomic_bool &cancelled);
[[nodiscard]] Result<Package> parseManifest(const QByteArray &json, const Target &target);
// 持有对应运行时锁时调用。校验缓存时核对所有文件，损坏时重新下载到新目录。
[[nodiscard]] Result<std::optional<Installation>> checkInstalled(const QDir &root, const Package &package,
                                                               const Cancellation &cancelled);
[[nodiscard]] Result<Installation> unpack(const QDir &workspace, const Package &package,
                                          const Cancellation &cancelled);
[[nodiscard]] Result<void> publish(const QDir &root, const Package &package, Installation &installation,
                                   const Cancellation &cancelled);

} // namespace zml::java
