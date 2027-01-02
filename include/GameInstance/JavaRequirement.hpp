#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <algorithm>

// 无覆盖时保留原版最低版本。覆盖集合由 Version::loadJson 校验、排序，最小值仅用于推荐顺序。
struct JavaRequirement {
    int minimum;
    QList<int> allowedMajors;

    JavaRequirement(int minimum = 0) : minimum(minimum) {}
    [[nodiscard]] bool exact() const { return !allowedMajors.isEmpty(); }
    [[nodiscard]] bool accepts(int major) const {
        return major > 0 && (exact() ? allowedMajors.contains(major) : major >= minimum);
    }
    [[nodiscard]] int first() const { return exact() ? allowedMajors.first() : std::max(8, minimum); }
    [[nodiscard]] QString label() const {
        if (!exact()) return QString::number(first()) + '+';
        QStringList values;
        for (int major : allowedMajors) values.append(QString::number(major));
        return values.join(" / ");
    }
    void describe(QJsonObject &report) const {
        report["requiredMajor"] = exact() ? first() : minimum;
        if (exact()) {
            QJsonArray majors;
            for (int major : allowedMajors) majors.append(major);
            report["allowedMajors"] = majors;
        }
    }
};
