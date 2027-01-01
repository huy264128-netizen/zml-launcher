#pragma once

#include "GameInstance/InstanceOperations.hpp"
#include "InstanceLifecycle_p.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QJsonArray>
#include <optional>
#include <vector>

namespace zml::instances::detail {
namespace life = zml::lifecycle::detail;
using life::Failure;
using life::link;
using life::occupied;
using life::readSmall;
using life::require;
using life::run;

constexpr auto trashPath = "zml/instance-trash";
constexpr auto identityPath = "zml/instance-id.json";
constexpr auto entryFile = "entry.json";
constexpr auto allEntries = QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;
constexpr qint64 jsonLimit = 16 * 1024 * 1024;

inline void checkpoint(const Cancel &cancel) {
    require(!cancel || !cancel->load(), QCoreApplication::translate("GameInstance", "已取消操作。"));
}

inline QString folded(const QString &name) {
    return name.normalized(QString::NormalizationForm_C).toCaseFolded();
}

inline QByteArray hash(QByteArrayView bytes) {
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

inline QByteArray encode(const QJsonObject &object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

inline QString relative(bool version, const QString &name) {
    return (version ? QStringLiteral("versions/") : QStringLiteral("instances/")) + name;
}

inline FileIdentity directoryId(const QDir &dir) {
    const QFileInfo info(dir.absolutePath());
    const auto id = directoryIdentity(info.filesystemFilePath());
    bool accessible = info.isReadable();
#ifndef Q_OS_WIN
    accessible = accessible && info.isExecutable();
#endif
    require(id && !link(info) && accessible,
            QCoreApplication::translate("GameInstance", "目录不存在、不可读或是链接：%1").arg(info.absoluteFilePath()));
    return *id;
}

// 预览只保留目录身份、元数据摘要和拟写入的新值，不在内存复制实例文件。
struct Stamp {
    FileIdentity identity{};
    QByteArray digest;
    bool operator==(const Stamp &) const = default;
};

struct FileChange {
    QString path;
    QByteArray after;
};

struct Revision {
    QString directory;
    QString next;
    QString parent;
    bool local;
};

struct Deletion {
    QString path;
    FileIdentity identity;
    qint64 size;
    qint64 modified;
    bool directory;
    bool operator==(const Deletion &) const = default;
};

struct Plan {
    Change change;
    QDir root, game, destination, trash, history, nextHistory;
    TrashEntry entry;
    QMap<QString, Stamp> stamps;
    QList<FileChange> patches;
    QList<Revision> revisions;
    QList<Deletion> removals;
    QStringList affected;
    QStringList moveSuffixes;
    Cancel cancel;

    Preview finish() &&;
    void watchDirectory(const QDir &path, bool optional = false);
    QByteArray read(const QString &path, qint64 limit = jsonLimit, bool optional = false);
    QJsonObject object(const QString &path, bool optional = false, qint64 limit = jsonLimit);
    void replace(const QString &path, const QJsonObject &doc);
    void checkFile(const QString &path) const;
    void checkDirectories() const;
    void checkWorlds(const QDir &dir) const;
    void prepareHistory();
    void prepareVersions();
    void prepareTree();
    void preparePurge();
    void relocateRemovals();
    void removeFiles(bool *started = nullptr) const;
    void executePurge() const;
    void publish();
    void addAffected(const QDir &path);
    bool renaming() const { return !change.newName.isEmpty() && change.newName != change.name; }
};

void validateName(const QString &name, bool version);
bool validId(const QString &id);
QString readId(const QDir &game, Plan *plan = nullptr);
TrashEntry loadEntry(const QDir &dir, Plan *plan = nullptr);
QJsonObject encodeEntry(const TrashEntry &entry);
QByteArray migratedManifest(const Revision &revision, const QByteArray &bytes, const Change &change);

// 每个移动均不覆盖目标。中途失败逆序撤销，回退受阻时保留原文件和相对路径日志。
class Transaction {
public:
    explicit Transaction(Plan &plan);
    void move(const QString &from, const QString &to, bool directory = true);
    void createDirectory(const QString &path);
    void replace(const QString &path, const QByteArray &bytes);
    void retire(const QString &path);
    void commit();
    QString finish();
    [[noreturn]] void rollback(const QString &message);
    QString stagePath(const QString &name) const { return stage.filePath(name); }

private:
    struct Move {
        QString from;
        QString to;
        bool directory;
        FileIdentity identity;
    };
    void record(const Move &move);
    bool clean();
    Plan &plan;
    QTemporaryDir stage;
    QList<Move> steps;
    QMap<QString, Stamp> scratch;
};

#ifdef ZML_INSTANCE_OPERATIONS_TESTS
// 仅独立回归目标启用，用于精确模拟目录已经移动后外部写入配置。
extern thread_local std::function<void()> beforeTreeCommit;
extern thread_local std::function<void()> beforePurge;
#endif
} // namespace zml::instances::detail
