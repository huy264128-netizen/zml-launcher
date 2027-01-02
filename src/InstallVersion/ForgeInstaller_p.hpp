#pragma once
#include "GameInstance/version.hpp"
#include <atomic>
#include <QSet>

namespace ForgeInstall {
template<class T> using Result = std::expected<T, QString>;
using Cancel = std::shared_ptr<std::atomic_bool>;
struct Package {
    QJsonObject profile;
    QJsonObject launch;
    QString extracted;
    QString legacyArtifact;
    QString legacyFile;
};
struct ProcessorContext {
    QDir root;
    QString installer;
    QString extracted;
    QString minecraftJar;
    QString minecraftVersion;
    QJsonObject profile;
};
Result<Package> unpack(const QString &installer, const QString &destination, const QString &minecraftVersion,
                       bool neo, const Cancel &cancelled);
Result<QByteArray> zipEntry(const QString &path, const QString &entryName);
Result<QString> artifactPath(const QString &coordinate);
Result<QString> resolve(const QString &value, const ProcessorContext &context);
Result<QSet<QString>> generatedPaths(const ProcessorContext &context);
Result<QList<VersionInstallFile>> mappingFiles(const ProcessorContext &context, const QJsonObject &downloads,
                                              const QDir &destinationRoot);
Result<void> runProcessors(const ProcessorContext &context, const QString &java, const Cancel &cancelled);
QString javaExecutable(const QString &configured, const AppContext &context, const JavaRequirement &requirement);
}
