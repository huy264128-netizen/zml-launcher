#pragma once

#include "GameInstance/LaunchMode.hpp"
#include <QComboBox>
#include <QCoreApplication>

inline void populateLaunchModes(QComboBox *box) {
    for (const auto &choice : LaunchModes::choices)
        box->addItem(QCoreApplication::translate("LaunchModes", choice.label), QString::fromLatin1(choice.key));
}
