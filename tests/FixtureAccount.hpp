#pragma once
#include "GameInstance/LaunchPlan.hpp"

// 仅独立的版本、安装器和 JNI 单元测试使用，启动器与账号集成测试不编译此类。
struct FixtureAccount {
    static LaunchAccount make(const QString &name, const QUuid &id = QUuid::createUuid(),
                              const QString &token = QStringLiteral("fixture-token")) {
        LaunchAccount result;
        result.username = name;
        result.uuid = id;
        result.accessToken = token;
        result.markVerified(QDateTime::currentDateTimeUtc().addSecs(3600));
        return result;
    }
};
