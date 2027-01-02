#pragma once

#include "Download/DownloadTask.hpp"
#include <QDir>
#include <QObject>
#include <QPointer>
#include <atomic>
#include <expected>
#include <functional>

class AppContext;
struct JavaRequirement;
class DownloadManager;
struct jvmInfo;

namespace zml::java {

struct Target {
    QString os;
    QString arch;
    int major;
    [[nodiscard]] QString key() const;
    [[nodiscard]] QString manifestUrl() const;
};

// 使用与 JvmScanner 相同的架构别名。优先选择满足最低要求的长期支持版。
[[nodiscard]] std::expected<Target, QString> targetFor(int minimum, QString os, const QString &arch);
[[nodiscard]] std::expected<Target, QString> targetFor(const AppContext &context, int minimum);
[[nodiscard]] std::expected<Target, QString> targetFor(const AppContext &context, const JavaRequirement &requirement);
[[nodiscard]] QDir runtimeRoot(const AppContext &context);
// 仅在自动匹配命中托管 Java 时检查更新。显式实例和 GraalVM 由启动控制器跳过。
[[nodiscard]] bool updateDue(const AppContext &context, const jvmInfo &runtime);
// 更新失败时，在后台重新校验旧安装，不能回退到已损坏的运行时。
[[nodiscard]] bool verifyInstalled(const QDir &home, const Target &target, const std::atomic_bool &cancelled);

class InstallJob;

// context 和 downloads 须比安装器存活更久。关闭安装器会放弃发布，已发出的下载保留暂存目录到结束。
class JavaRuntimeInstaller final : public QObject {
    Q_OBJECT
public:
    JavaRuntimeInstaller(AppContext &context, DownloadManager &downloads, QObject *parent = nullptr);
    ~JavaRuntimeInstaller() override;
    [[nodiscard]] bool busy() const { return !job.isNull(); }
    void install(int minimum);
    void cancel();
    // 可选限制，只在 GUI 线程上开始下载和登记到共享列表前复核。
    std::function<bool()> approveRegistration;

signals:
    void taskAdded(DownloadTaskPtr task);
    void progress(const QString &message, qint64 completed, qint64 total);
    // 已发布到共享目录并单独更新 java.json。不会修改首选 Java 或实例配置。
    void installed(const QString &home, bool reused);
    void failed(const QString &message);

private:
    friend class InstallJob;
    AppContext &context;
    DownloadManager &downloads;
    QPointer<InstallJob> job;
};

} // namespace zml::java
