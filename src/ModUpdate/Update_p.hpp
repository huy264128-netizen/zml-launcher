#pragma once
#include "ModUpdate/UpdatePlan.hpp"
#include <QJsonObject>

struct Modpack;
namespace ModUpdate {
inline const QString manifestPath = QStringLiteral("zml/modpack.json");
inline const QString receiptPath = QStringLiteral("zml/last-mod-update.json");

// 一个相对路径最多一份操作。改名表现为移除旧路径并新增另一路径。
struct Payload {
  ModFile file;
  ModRef ref;
  QString title;
  QString version;
  QString localPath;   // 覆盖文件或撤销时保留的原件
  QByteArray contents; // 仅用于启动器生成的来源记录
  QString libraryEntry;
  std::optional<ModMetadata> preview;
};
struct Change {
  std::optional<ModFile> before;
  std::optional<Payload> after;
};
struct Details {
  enum class Kind { Mods, Pack, Associate, Undo };
  Target target;
  Kind kind = Kind::Mods;
  QList<InstalledModRecord> records;
  QMap<QString, Change> changes;
  QMap<QString, ModFile> guards;
  QStringList notes;
  QStringList errors;
  std::shared_ptr<Modpack> workspace;
  QString undoId;
};

bool cancelled(const Cancellation &flag);
bool realDirectory(const QString &path, bool required = true);
bool safeRelative(const QString &path);
bool packPath(const QString &path);
bool modJar(const QString &path);
bool safeParents(const QDir &root, const QString &relative);
bool occupied(const QString &path);
Result<ModFile> fingerprint(const QString &path,
                            const ModFile *expected = nullptr);
ModFile fingerprint(const QByteArray &data);
QJsonObject describe(const ModFile &file);
Result<ModFile> readDescription(const QJsonObject &obj);
Result<QJsonObject> readObject(const QString &path);
Result<QJsonObject> readManifest(const Target &target);
QString label(const ModRelease &release);
const ModFile *primary(const ModRelease &release, bool pack);
bool compatible(const ModRelease &release, const Target &target, bool pack);
bool inChannel(const ModRelease &release, ModRelease::Channel channel);
Result<ModInfo> fetch(const Source &source, const ModRef &ref,
                      ModFilter filter = {});
Result<Candidate> candidates(const Target &target, const Source &source,
                             const ModRef &current, ModRelease::Channel channel,
                             bool pack);
} // namespace ModUpdate
