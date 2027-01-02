#pragma once

#include "JvmArgManager/JvmArgs.hpp"
#include <QDir>
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QSize>
#include <QStringList>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QUuid>
#include <memory>

// 账号已完成登录/刷新后的内存快照；不负责读写账号配置。
struct LaunchAccount {
    QString username;
    QUuid uuid;
    QString accessToken;
    QString userType = QStringLiteral("msa");
    QString xuid;
    QString clientId;
    QJsonObject userProperties;

    // 只在认证会话成功后写入，不能通过本地配置或自定义 Profile 拼出已验证的快照。
    [[nodiscard]] bool isVerified() const {
        return !uuid.isNull() && !username.isEmpty() && !accessToken.isEmpty() && accessToken != "0"
            && verifiedUntil.isValid() && verifiedUntil > QDateTime::currentDateTimeUtc().addSecs(60)
            && uuid == verifiedUuid && username == verifiedName && accessToken == verifiedToken
            && userType == QStringLiteral("msa");
    }
private:
    friend class MinecraftAuthSession;
#ifdef ZML_FIXTURE_TESTS
    friend struct FixtureAccount;
#endif
    void markVerified(const QDateTime &expiresAt) {
        verifiedUntil = expiresAt;
        verifiedName = username;
        verifiedUuid = uuid;
        verifiedToken = accessToken;
    }
    QDateTime verifiedUntil;
    QUuid verifiedUuid;
    QString verifiedName;
    QString verifiedToken;
};

struct LaunchPlatform {
#ifdef Q_OS_WIN
    QString osName = QStringLiteral("windows");
#else
    QString osName = QStringLiteral("linux");
#endif
    QString osVersion = QSysInfo::kernelVersion();
    QString arch = QSysInfo::currentCpuArchitecture();
    QHash<QString, bool> features;
};

enum class LaunchTarget { Jvm, NativeImage };

struct LaunchContext {
    QDir minecraftDirectory;
    QDir gameDirectory;
    QString javaHome; // 也接受 bin/java[.exe]，准备后规范化为安装目录。
    JvmArgs instanceJvmArguments;
    LaunchAccount account;
    LaunchPlatform platform;
    QSize resolution{854, 480};
    QHash<QString, QString> extraPlaceholders; // 例如 quickPlayPath；不能覆盖内建占位符。
    bool verifyHashes = true; // 有元数据时检查 SHA-1；文件存在性及声明的大小始终检查。
    LaunchTarget target = LaunchTarget::Jvm; // 已构建的原生镜像不需要本机安装 Java。
};

struct SandboxSession;
struct LaunchPlan {
    QString javaHome;
    QDir workingDirectory;
    QStringList jvmArguments;
    QString mainClass;
    QStringList gameArguments;
    QDir nativesDirectory;
    // 副本共享目录生命周期；JNI 工作线程也必须持有它。
    std::shared_ptr<QTemporaryDir> nativeWorkspace;
    std::shared_ptr<SandboxSession> sandbox;

    [[nodiscard]] QStringList commandArguments() const {
        QStringList result = jvmArguments;
        if (!mainClass.isEmpty())
            result.append(mainClass);
        result.append(gameArguments);
        return result;
    }
};
