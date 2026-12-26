#pragma once

#include "Update/LauncherUpdater.hpp"
#include <expected>
#include <optional>

namespace zml::updates {
using Release = LauncherUpdater::Release;

struct Prepared {
    QByteArray executable;
    QByteArray originalHash;
};

std::expected<std::optional<Release>, QString> parseLatest(const QByteArray &data);
std::expected<Prepared, QString> prepare(const Release &release, const QString &archivePath, const QString &target);
std::expected<QString, QString> install(const QString &target, const Prepared &prepared);
}
