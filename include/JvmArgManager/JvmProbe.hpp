#pragma once
#include <QMap>
#include <QString>

struct JvmProbe {
    struct Flag { QString type, value; };
    QMap<QString, Flag> flags;
    QMap<QString, QString> properties;
    QString collector;
    int major = 0;
    static JvmProbe parse(const QByteArray &output);
};
