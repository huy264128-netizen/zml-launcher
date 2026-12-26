#pragma once

#include "AppContext/JvmScanner.hpp"
#include "GameInstance/InstanceOperations.hpp"
#include "InstanceTools_p.hpp"
#include "JavaRuntime/JavaRuntimeInstaller.hpp"
#include "VersionAssistant_p.hpp"
#include <QCoreApplication>
#include <QJsonArray>
#include <QMutex>

namespace zml::agent::detail::versions {
using Review = std::expected<ToolReview, QJsonObject>;
using Manifest = GameInstaller::ManifestType;
using zml::java::Target;

struct Loader {
  QString key;
  Manifest type;
  QString VersionSpec::*field;
  QHash<QString, QStringList> GameInstaller::*list;
  void (GameInstaller::*fetch)();
};

const QList<Loader> &loaders();
const Loader *loader(const QString &key);
bool publicVersion(const QString &value);
bool trustedSource(const QUrl &url);
bool sameSpec(VersionSpec a, VersionSpec b);
QJsonObject describe(const VersionSpec &spec, bool listed = false);
QString label(const VersionSpec &spec, bool listed = false);

struct Candidate {
  VersionSpec spec;
  QString loader;
  VanillaVersion release;
};

struct Catalog {
  QMutex mutex;
  QList<QPair<QString, Candidate>> rows;
  QString remember(Candidate candidate);
  std::optional<Candidate> lookup(const QString &id);
};

// 从 GUI 线程取得值快照。context、下载与刷新回调仅由 GUI 线程使用。
struct Scope {
  Folder folder;
  QDir root;
  FileIdentity rootId;
  QString name, mode, selectedJvm, arch;
  bool asVersion, native;
  VersionSpec required;
  std::shared_ptr<const Version> current;
  QList<Version> installed;
  QList<jvmInfo> runtimes;
  QList<JvmArgConfig> jvm;
  std::optional<Target> recommended;
  AppContext *context;
  QPointer<DownloadManager> downloads;
  std::function<void(DownloadTaskPtr)> taskAdded;
  InstanceServices::Refresh refresh;
  BindInstallChecks bind;
  BindJavaCheck bindJava;
  QDir profile;
  std::optional<FileIdentity> profileId;
  std::shared_ptr<Catalog> catalog;

  bool valid() const;
  QString ref(const QByteArray &bytes) const;
};
using Bound = std::shared_ptr<const Scope>;

struct Settings {
  QString stamp;
  std::optional<FileIdentity> directory;
  QJsonObject config;
  QJsonArray arguments;
};
std::optional<Settings> readSettings(const Scope &scope);
std::optional<QString> javaListStamp(const Scope &scope);

struct LocalVersion {
  Version version;
  QString stamp;
};
std::optional<LocalVersion> inspectVersion(const Scope &scope,
                                           const Version &version);
std::optional<LocalVersion> resolve(const Scope &scope, const QString &ref,
                                    std::stop_token token);
QJsonObject repairPlan(const Scope &scope, const LocalVersion &version,
                       std::stop_token token);
QJsonObject javaOptions(const Scope &scope, int offset, std::stop_token token);

struct Plan {
  Bound scope;
  QString action;
  Settings before;
  QString title, details, confirm;
  std::optional<LocalVersion> dependency;
  std::optional<Candidate> install;
  std::optional<Target> runtime;
  QString javaRef;
  QString javaList;
  QJsonObject settings;
  QList<JvmArgConfig> jvm;
  QJsonObject summary;
};
std::expected<void, QJsonObject> configure(Plan &plan, const QJsonObject &args);
bool runtimeMatches(const Plan &plan);
bool saveSettings(const Plan &plan, const QString &installedJava,
                  std::stop_token token);

ToolSpec catalogTool(Bound scope);
void loadCatalog(GameInstaller &installer, const QString &key,
                 std::function<void(bool)> done);
bool stillListed(const GameInstaller &installer, const Candidate &target);

QJsonObject unavailable();
QJsonObject invalid();
QJsonObject stale();
ToolSpec statusTool(Bound scope);
ToolReview review(Plan plan);
} // namespace zml::agent::detail::versions
