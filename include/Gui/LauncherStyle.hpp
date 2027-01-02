#pragma once

#include <QProxyStyle>

class LauncherStyle final : public QProxyStyle {
public:
  int pixelMetric(PixelMetric metric, const QStyleOption *option = nullptr,
                  const QWidget *widget = nullptr) const override;

  QIcon standardIcon(StandardPixmap icon, const QStyleOption *option = nullptr,
                     const QWidget *widget = nullptr) const override;

  QRect subControlRect(ComplexControl control, const QStyleOptionComplex *option,
                       SubControl part, const QWidget *widget = nullptr) const override {
    auto rect = QProxyStyle::subControlRect(control, option, part, widget);
    if (control == CC_ComboBox && part == SC_ComboBoxListBoxPopup) {
      // Qt 用矩形的首行或末行定位弹窗，两端各多移一像素以避开控件边框。
      constexpr int gap = 6;
      rect.adjust(0, -gap - 1, 0, gap + 1);
    }
    return rect;
  }
};
