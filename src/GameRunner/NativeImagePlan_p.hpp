#pragma once

#include "GameInstance/LaunchMode.hpp"
#include "GameInstance/version.hpp"
#include <QLockFile>

class GraalVMSearch;

// 构建输入白名单。账号、游戏 argv、临时 natives 和 JVM 系统属性只留在本次 LaunchPlan。
struct NativeImagePlan {
    // 每次启动独立判断。仅在持锁校验已发布的镜像成功后才跳过采集。
    enum class Mode { FirstLaunch, RunImage };
    Mode mode = Mode::FirstLaunch;
    [[nodiscard]] bool firstLaunch() const { return mode == Mode::FirstLaunch; }

    bool embedded = false;
    QDir cache;
    QString program;
    QString compiler;
    QStringList compilerOptions;
    QStringList moduleOptions; // 仅保留 FML 13 已知的模块参数，参与镜像指纹。
    QString buildReason;
    QString mainClass;
    QString version;
    QStringList classPath;
    QDir mods;
    QByteArray fingerprint;
    std::unique_ptr<QLockFile> lock;
    std::unique_ptr<QTemporaryDir> staging;

    // 在同一把锁下判断能否复用，并仅在需要重新采集时选择 GraalVM 和添加 agent。
    static std::expected<std::shared_ptr<NativeImagePlan>, VersionError>
    prepare(LaunchPlan &launch, LaunchModes::Backend mode, const QDir &profile,
            const Version &version, const GraalVMSearch &search);

    std::expected<QStringList, QString> compilerArguments() const;
    // 大文件校验放在工作线程，回到所属线程确认未取消后才切换当前版本。
    std::expected<QByteArray, QString> verifyBuild() const;
    bool publish(const QByteArray &digest);
};
