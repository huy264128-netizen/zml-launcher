#pragma once

#include <functional>

class QObject;
class QWidget;
void configureCurseForge(QWidget *parent);
void onExternalCurseForgeKeyChanged(QObject *receiver,
                                    std::function<void()> callback);
