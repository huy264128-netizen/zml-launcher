#pragma once

#include "CardGlass_p.hpp"
#include "LauncherSpacing_p.hpp"
#include <QBoxLayout>
#include <QFrame>

// 工具和说明共用局部底色，让相邻的卡片列表保持透明。
inline QFrame *cardStrip(QBoxLayout *contents) {
  auto *frame = new QFrame;
  frame->setObjectName("cardStrip");
  new zml::render::CardGlass(frame);
  contents->setContentsMargins(LauncherSpacing::strip);
  frame->setLayout(contents);
  return frame;
}
