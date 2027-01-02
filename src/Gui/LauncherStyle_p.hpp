#pragma once
#include "Gui/ThemeColors.hpp"
#include "LauncherColor_p.hpp"
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QString>
#include <QTemporaryDir>
#include <functional>
#include <utility>

namespace {
// QSS 无法内联矢量图形，复选框勾选、单选圆点与各类箭头按当前配色绘制为
// 高分辨率 PNG，放在进程退出时自动删除的临时目录中；图标随颜色命名，换色后重新生成。
QString launcherStyleAsset(const QString &name, const QColor &color, int units,
                           const std::function<void(QPainter &)> &draw) {
  static QTemporaryDir directory(QDir::tempPath() +
                                 QStringLiteral("/zml-style-XXXXXX"));
  if (!directory.isValid())
    return {};
  const auto path = directory.filePath(
      QStringLiteral("%1-%2.png").arg(name, color.name().mid(1)));
  if (!QFile::exists(path)) {
    constexpr int scale = 4; // 缩小绘制，兼顾高分屏与 300% 缩放。
    QImage image(units * scale, units * scale,
                 QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(scale, scale);
    painter.setPen(
        QPen(color, 2.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    draw(painter);
    painter.end();
    if (!image.save(path))
      return {};
  }
  return QDir::fromNativeSeparators(path);
}

// 由当前平台配色派生层次，系统切换明暗主题时重新取色。
// 约定：
// - 只调整控件填充的透明度，文字、焦点框和弹出列表保留主题色；
// - 按钮默认柔和填充，主操作设 primary=true（或语义 objectName），危险操作设
//   danger=true；按钮形状和次要操作的底色由 material-buttons.qss 提供。
QString launcherStyle(const QPalette &palette, const ThemeColors *colors = nullptr) {
  using namespace LauncherColor;
  const auto base = palette.color(QPalette::Base);
  const auto ink = palette.color(QPalette::Text);
  const auto rawAccent = palette.color(QPalette::Highlight);
  const auto window = palette.color(QPalette::Window);
  const bool dark = base.lightness() < ink.lightness();

  const auto canvas = dark ? base : mix(base, rawAccent, 0.035f);
  const auto surface =
      dark ? (window.lightness() > base.lightness() + 4
                  ? window
                  : mix(base, ink, 0.06f))
           : base;

  const QColor white(Qt::white);
  const QColor nearBlack(0x10, 0x13, 0x18);
  const bool useDarkOnAccent =
      contrast(rawAccent, nearBlack) > contrast(rawAccent, white) + 1.2 &&
      luminance(rawAccent) > 0.42;
  const auto onAccent = colors ? colors->onAccent : useDarkOnAccent ? nearBlack : white;
  const auto accent = ensureContrast(
      rawAccent, onAccent, useDarkOnAccent ? white : nearBlack, 4.6);
  const auto accentHover =
      mix(accent, dark ? white : nearBlack, dark ? 0.14f : 0.12f);
  const auto accentPressed =
      mix(accent, dark ? nearBlack : nearBlack, dark ? 0.14f : 0.22f);

  const auto tint = mix(surface, accent, dark ? 0.20f : 0.10f);
  const auto tintStrong = mix(surface, accent, dark ? 0.30f : 0.17f);
  const auto accentText =
      ensureContrast(dark ? mix(rawAccent, white, 0.36f) : accent, tint,
                     dark ? white : nearBlack, 4.6);

  const auto secondary = mix(surface, ink, dark ? 0.68f : 0.62f);
  const auto disabledInk = mix(surface, ink, 0.40f);
  const auto line = mix(surface, ink, dark ? 0.15f : 0.12f);
  const auto lineStrong = mix(surface, ink, dark ? 0.29f : 0.26f);
  const auto subtle = mix(surface, ink, dark ? 0.068f : 0.042f);
  const auto subtleHover = mix(surface, ink, dark ? 0.12f : 0.082f);
  const auto subtlePressed = mix(surface, ink, dark ? 0.175f : 0.128f);
  const auto placeholder =
      QStringLiteral("rgba(%1, %2, %3, %4)")
          .arg(ink.red())
          .arg(ink.green())
          .arg(ink.blue())
          .arg(dark ? 168 : 138);

  const QColor dangerColor(dark ? "#dc4c4c" : "#c92a2a");
  const QColor dangerHoverColor(dark ? "#e85d5d" : "#b02020");
  const QColor dangerPressedColor(dark ? "#bd3535" : "#961a1a");
  const QColor dangerTintColor = mix(surface, dangerColor, dark ? 0.20f : 0.09f);
  const QColor dangerTextColor(dark ? "#f87171" : "#b91c1c");

  const auto check = launcherStyleAsset(
      QStringLiteral("check"), onAccent, 18, [](QPainter &p) {
        p.drawPolyline(QPolygonF{{4.8, 9.4}, {7.6, 12.2}, {13.2, 6.0}});
      });
  const auto menuCheck = launcherStyleAsset(
      QStringLiteral("menu-check"), colors ? colors->iconSelected : accentText, 16, [](QPainter &p) {
        p.drawPolyline(QPolygonF{{3.8, 8.2}, {6.8, 11.2}, {12.4, 5.2}});
      });
  const auto partial = launcherStyleAsset(
      QStringLiteral("partial"), onAccent, 18,
      [](QPainter &p) { p.drawLine(QPointF(5.2, 9.0), QPointF(12.8, 9.0)); });
  const auto dot = launcherStyleAsset(
      QStringLiteral("dot"), onAccent, 18, [onAccent](QPainter &p) {
        p.setPen(Qt::NoPen);
        p.setBrush(onAccent);
        p.drawEllipse(QPointF(9.0, 9.0), 3.6, 3.6);
      });
  const auto chevron = [&](const QString &name, const QColor &color, int dir) {
    // dir: 0=down, 1=up, 2=right, 3=left
    return launcherStyleAsset(name, color, 12, [dir](QPainter &p) {
      p.setPen(QPen(p.pen().color(), 1.65, Qt::SolidLine, Qt::RoundCap,
                    Qt::RoundJoin));
      switch (dir) {
      case 0:
        p.drawPolyline(QPolygonF{{3.0, 4.5}, {6.0, 7.5}, {9.0, 4.5}});
        break;
      case 1:
        p.drawPolyline(QPolygonF{{3.0, 7.5}, {6.0, 4.5}, {9.0, 7.5}});
        break;
      case 2:
        p.drawPolyline(QPolygonF{{4.5, 3.0}, {7.5, 6.0}, {4.5, 9.0}});
        break;
      default:
        p.drawPolyline(QPolygonF{{7.5, 3.0}, {4.5, 6.0}, {7.5, 9.0}});
        break;
      }
    });
  };

  const auto arrow = colors ? colors->icon : secondary;
  const auto disabledArrow = colors ? colors->iconDisabled : disabledInk;
  const auto fill = [](QColor color, int alpha) {
    color.setAlpha(alpha);
    return color.name(QColor::HexArgb);
  };
  const std::pair<const char *, QString> tokens[] = {
      {"dialogFill", fill(colors ? colors->canvas : canvas, 226)},
      {"panelFill", fill(colors ? colors->surface : surface, 183)},
      {"assistantFill", fill(colors ? colors->chatAssistant : surface, 183)},
      {"userFill", fill(colors ? colors->chatUser : tint, 183)},
      {"noticeFill", fill(colors ? colors->chatNotice : subtle, 183)},
      {"menuFill", fill(colors ? colors->menu : surface, 210)},
      {"popupFill", fill(colors ? colors->surface : surface, 210)},
      {"fieldFill", fill(colors ? colors->input : base, 156)},
      {"mutedFill", fill(colors ? colors->subtle : subtle, 124)},
      {"composerFill", fill(colors ? colors->composer : surface, 156)},
      {"primaryFill", fill(colors ? colors->accent : accent, 204)},
      {"primaryHover", fill(colors ? colors->accentHover : accentHover, 222)},
      {"primaryPressed", fill(colors ? colors->accentPressed : accentPressed, 236)},
      {"dangerFill", fill(colors ? colors->danger : dangerColor, 204)},
      {"dangerHoverFill", fill(colors ? colors->dangerHover : dangerHoverColor, 222)},
      {"dangerPressedFill", fill(colors ? colors->dangerPressed : dangerPressedColor, 236)},
      {"dangerTintFill", fill(colors ? colors->dangerTint : dangerTintColor, 156)},
      {"buttonFill", colors ? fill(colors->button, 148) : QStringLiteral("rgba(100, 128, 196, 38)")},
      {"buttonHoverFill", colors ? fill(colors->buttonHover, 184) : QStringLiteral("rgba(100, 128, 196, 58)")},
      {"buttonPressedFill", colors ? fill(colors->buttonPressed, 218) : QStringLiteral("rgba(100, 128, 196, 82)")},
      {"buttonCheckedFill", colors ? fill(colors->buttonChecked, 198) : QStringLiteral("rgba(100, 128, 196, 68)")},
      {"buttonDisabledFill", colors ? fill(colors->buttonDisabled, 108) : QStringLiteral("rgba(128, 136, 152, 28)")},
      {"buttonFocus", QStringLiteral("palette(highlight)")},
      {"onDanger", QStringLiteral("#ffffff")},
      {"dangerWhite", QStringLiteral("white")},
      {"canvas", canvas.name()},
      {"surface", surface.name()},
      {"subtle", subtle.name()},
      {"subtleHover", subtleHover.name()},
      {"subtlePressed", subtlePressed.name()},
      {"line", line.name()},
      {"lineStrong", lineStrong.name()},
      {"ink", ink.name()},
      {"secondary", secondary.name()},
      {"disabledInk", disabledInk.name()},
      {"placeholder", placeholder},
      {"tint", tint.name()},
      {"tintStrong", tintStrong.name()},
      {"accentText", accentText.name()},
      {"accentHover", accentHover.name()},
      {"accentPressed", accentPressed.name()},
      {"accent", accent.name()},
      {"onAccent", onAccent.name()},
      {"dangerHover", dangerHoverColor.name()},
      {"dangerPressed", dangerPressedColor.name()},
      {"dangerTint", dangerTintColor.name()},
      {"dangerText", dangerTextColor.name()},
      {"danger", dangerColor.name()},
      {"navBorder", dark ? QStringLiteral("none")
                         : QStringLiteral("1px solid %1").arg(colors ? colors->line.name() : line.name())},
      {"checkImage", check},
      {"menuCheckImage", menuCheck},
      {"partialImage", partial},
      {"dotImage", dot},
      {"downImage", chevron(QStringLiteral("down"), arrow, 0)},
      {"upImage", chevron(QStringLiteral("up"), arrow, 1)},
      {"rightImage", chevron(QStringLiteral("right"), arrow, 2)},
      {"leftImage", chevron(QStringLiteral("left"), arrow, 3)},
      {"downInkImage", chevron(QStringLiteral("down-ink"), ink, 0)},
      {"rightInkImage", chevron(QStringLiteral("right-ink"), ink, 2)},
      {"downDisabledImage", chevron(QStringLiteral("down"), disabledArrow, 0)},
      {"upDisabledImage", chevron(QStringLiteral("up"), disabledArrow, 1)},
      {"rightDisabledImage", chevron(QStringLiteral("right"), disabledArrow, 2)},
      {"leftDisabledImage", chevron(QStringLiteral("left"), disabledArrow, 3)},
  };

  QString sheet = QStringLiteral(R"(
    /* ---------- 画布、滚动区与分割线 ---------- */
    /* 主窗由壁纸绘制，避免透明 QSS 将调色板的 Window 角色重置为透明黑。 */
    QDialog { background: @dialogFill@; }
    QScrollArea { background: transparent; border: none; }
    QScrollArea > QWidget#qt_scrollarea_viewport { background: transparent; }
    QScrollArea > QWidget#qt_scrollarea_viewport > QWidget { background: transparent; }
    QFrame[frameShape="4"], QFrame[frameShape="HLine"], QFrame#settingsDivider {
      background: @line@; border: none; min-height: 1px; max-height: 1px;
    }
    QFrame[frameShape="5"], QFrame[frameShape="VLine"] {
      background: @line@; border: none; min-width: 1px; max-width: 1px;
    }
    QSizeGrip { background: transparent; width: 14px; height: 14px; }

    /* ---------- 卡片与容器 ---------- */
    QFrame#cardStrip, QFrame#downloadOverview, QFrame#resourceSearchPanel, QFrame#resourceActions,
    QFrame#themeHeading, QFrame#themeSamplePanel, QWidget#launcherBar,
    QFrame#settingsPanel, QTabWidget::pane {
      background: @panelFill@; border: 1px solid @line@; border-radius: 12px;
    }
    QWidget#launcherBar { border-width: 0 0 1px 0; border-radius: 0; }
    QTabBar#managementTabBar, QTabBar#homeTabs {
      background: @panelFill@; border-radius: 9px;
    }
    QScrollArea#manageInstanceLifecycle, QScrollArea#packMigration,
    QScrollArea#launchSettingsScroll, QScrollArea#manageInstanceLifecycle QTabWidget::pane,
    QScrollArea#packMigration QTabWidget::pane {
      background: transparent; border-radius: 10px;
    }
    QLabel#instanceLoaderTitle, QLabel#instanceLoaderHint, QLabel#instanceManagementStatus,
    QLabel#installedModsEmpty, QLabel#instanceResourceHint, QLabel#instanceResourceEmpty,
    QLabel#downloadTaskCount, QLabel#downloadEmpty, QLabel#themeStatus {
      background: @panelFill@; border-radius: 7px; padding: 4px 9px;
    }
    QTabWidget::tab-bar { left: 2px; }
    QTabWidget::pane { margin-top: 6px; padding: 8px; }
    QFrame#downloadTaskCard {
      background: @panelFill@; border: 1px solid @line@; border-radius: 10px;
    }
    QFrame#downloadTaskCard:hover { border-color: @lineStrong@; }
    QFrame#downloadTaskCard QLabel { border: none; background: transparent; }
    QFrame#gettingStartedStep {
      background: @tint@; border: 1px solid @tintStrong@; border-radius: 10px;
    }
    QLabel#guideProgress {
      background: @panelFill@; color: @accentText@; border-radius: 8px;
      padding: 9px 13px; font-weight: 600;
    }
    QLabel#guideTitle { font-size: 15px; font-weight: 600; }
    QLabel#guideDescription { color: @ink@; }
    QLabel#firstSetupWelcome {
      background: @tint@; color: @accentText@; border-radius: 8px;
      padding: 7px 10px; font-weight: 600;
    }
    QLabel#setupDeferHint { color: @secondary@; }
    QToolButton#showGettingStarted, QToolButton#hideGettingStarted { color: @accentText@; }
    QFrame#approvalCard, QFrame#questionCard {
      background: @panelFill@; border: 1px solid @line@; border-radius: 14px;
    }
    QFrame#resourceProjectCard {
      background: @panelFill@; border: 1px solid @line@; border-radius: 10px;
    }
    QFrame#resourceProjectCard QLabel { border: none; background: transparent; }
    QLabel#resourceProjectTitle { font-size: 14px; font-weight: 600; }
    QLabel#resourceProjectSummary, QLabel#resourceInstanceSummary,
    QLabel#resourceProjectsCount, QLabel#resourceVersionsCount,
    QLabel#resourceStatus, QLabel#installedModsStatus, QLabel#installedModsEmpty,
    QLabel#instanceLoaderHint, QLabel#instanceManagementStatus,
    QLabel#instanceResourceHint, QLabel#instanceResourceEmpty {
      color: @secondary@;
    }
    QLabel#instanceSettingSummary { font-size: 11px; color: @secondary@; }
    QLabel#instanceLoaderTitle { font-weight: 600; padding-top: 5px; }
    QLabel#resourceSectionHeading, QLabel#installedModsCounts, QLabel#instanceResourceStatus { font-weight: 600; }
    QLabel#installedModsSelected { color: @accentText@; font-weight: 600; }
    QTableView#installedModsTable, QTableView#installedModsTable:focus,
    QTableView#instanceResourcesTable, QTableView#instanceResourcesTable:focus {
      border: none; padding: 0; selection-background-color: @accent@;
    }
    QComboBox#installedModsFilter, QComboBox#installedModsSort,
    QComboBox#instanceResourceKind, QComboBox#instanceResourceSort { padding-right: 12px; }
    QComboBox#installedModsFilter:focus, QComboBox#installedModsSort:focus,
    QComboBox#instanceResourceKind:focus, QComboBox#instanceResourceSort:focus { padding-right: 11px; }
    QPushButton#downloadMods, QPushButton#importLocalMods, QPushButton#checkModUpdates,
    QPushButton#instanceResourceDownload, QPushButton#instanceResourceImport, QPushButton#instanceResourceBackup,
    QPushButton#applyInstanceManagement, QPushButton#openInstanceSync, QPushButton#openInstanceAutomation {
      padding: 8px 10px;
    }
    QPushButton#downloadMods:focus, QPushButton#importLocalMods:focus, QPushButton#checkModUpdates:focus,
    QPushButton#instanceResourceDownload:focus, QPushButton#instanceResourceImport:focus, QPushButton#instanceResourceBackup:focus,
    QPushButton#applyInstanceManagement:focus, QPushButton#openInstanceSync:focus, QPushButton#openInstanceAutomation:focus {
      padding: 7px 9px;
    }
    QPushButton#refreshManagementManifests, QPushButton#openModsDirectory, QPushButton#refreshInstalledMods,
    QPushButton#instanceResourceOpen, QPushButton#instanceResourceRefresh {
      min-width: 0; padding: 9px;
    }
    QPushButton#refreshManagementManifests:focus, QPushButton#openModsDirectory:focus, QPushButton#refreshInstalledMods:focus,
    QPushButton#instanceResourceOpen:focus, QPushButton#instanceResourceRefresh:focus {
      border-color: @accent@;
    }
    QPushButton[modAction="true"] { min-width: 0; padding: 8px 11px; }
    QPushButton[modAction="true"]:focus { padding: 7px 10px; }
    QPushButton#uninstallMods:enabled, QPushButton#instanceResourceRemove:enabled { color: @dangerText@; background: @dangerTintFill@; }
    QPushButton#uninstallMods:enabled:hover { color: @dangerWhite@; background: @dangerFill@; }
    QListWidget#resourceProjects::item, QListWidget#resourceVersions::item {
      padding: 0px; border-radius: 8px;
    }
    QLabel#currentSkin, QLabel#localSkin {
      background: @mutedFill@; border: 1px solid @line@; border-radius: 10px;
      color: @secondary@;
    }

    /* ---------- 文本层次与状态标签 ---------- */
    QLabel#brandDisclaimer { color: @secondary@; font-size: 12px; }
    QLabel#downloadTaskTitle { font-weight: 600; }
    QLabel#downloadTaskStatus {
      background: @subtle@; color: @secondary@; border-radius: 6px;
      padding: 4px 10px; font-size: 12px; font-weight: 600;
    }
    QLabel#downloadTaskCount, QLabel#downloadEmpty, QLabel#downloadTaskSource,
    QLabel#downloadTaskSize, QLabel#downloadTaskDirectory, QLabel#downloadSummary,
    QLabel#downloadTotals, QLabel#launchStatus, QLabel#selectedInstanceLabel,
    QLabel#settingsStatus, QLabel#gameLogNotice, QLabel#gameLogCount,
    QLabel#microsoftAuthStatus, QLabel#javaAutoHint, QLabel#backendNote,
    QLabel#launcherStartupHelp, QLabel#javaDownloadHint, QLabel#storageHint,
    QLabel#skinHint, QLabel#defaultAccountScope, QLabel#approvalHint {
      color: @secondary@;
    }
    QLabel#instanceTreeError, QLabel#importPackNameError, QLabel#downloadTaskError,
    QLabel#assistantLoadError {
      color: @dangerText@; font-weight: 600;
    }
    QLabel#chatWelcome { font-size: 24px; font-weight: 600; padding: 10px; }
    QLabel#permissionCategoryHeading { font-weight: 600; padding: 6px 0 4px 0; color: @secondary@; }

    /* ---------- 标题栏窗口控制 ---------- */
    QWidget#launcherBar > QToolButton {
      border: 2px solid transparent; border-radius: 8px; background: transparent;
    }
    QWidget#launcherBar > QToolButton:hover { background: @buttonHoverFill@; }
    QWidget#launcherBar > QToolButton:pressed { background: @buttonPressedFill@; }
    QWidget#launcherBar > QToolButton:focus { border-color: @accent@; }
    QWidget#launcherBar > QToolButton#windowCloseButton:hover { background: @dangerFill@; }
    QWidget#launcherBar > QToolButton#windowCloseButton:pressed { background: @dangerPressedFill@; }

    /* ---------- 导航与标签 ---------- */
    QTabBar { qproperty-drawBase: 0; background: transparent; }
    QTabBar::tab {
      padding: 8px 16px; margin-right: 3px; border: 2px solid transparent;
      border-radius: 8px; color: @secondary@; background: transparent;
    }
    QTabBar::tab:enabled:hover { background: @subtleHover@; color: @ink@; }
    QTabBar::tab:selected { background: @tint@; color: @accentText@; font-weight: 600; }
    QTabBar::tab:selected:hover { background: @tintStrong@; }
    QTabBar::tab:selected:focus { border-color: @accent@; }
    QTabBar::tab:disabled { color: @disabledInk@; background: transparent; }
    QTabBar#launcherTabs::tab { font-weight: 600; }
    QTabBar#managementTabBar::tab, QTabBar#homeTabs::tab { padding: 8px 10px; margin-right: 3px; }
    QTabBar#mirrorServices::tab { padding: 8px; margin-right: 1px; }
    QTabBar::scroller { width: 44px; }
    QTabBar QToolButton {
      background: @buttonFill@; border: 1px solid @line@; border-radius: 6px;
      margin: 2px 1px; padding: 3px;
    }
    QTabBar QToolButton:hover { background: @buttonHoverFill@; border-color: @lineStrong@; }
    QToolButton::left-arrow { image: url("@leftImage@"); width: 10px; height: 10px; }
    QToolButton::right-arrow { image: url("@rightImage@"); width: 10px; height: 10px; }
    QToolButton::up-arrow { image: url("@upImage@"); width: 10px; height: 10px; }
    QToolButton::down-arrow { image: url("@downImage@"); width: 10px; height: 10px; }
    QToolButton#guidePrevious::left-arrow, QToolButton#guideNext::right-arrow {
      width: 16px; height: 16px;
    }
    QToolButton#assistantAdvanced::right-arrow, QToolButton#assistantAdvanced::down-arrow {
      subcontrol-position: left center;
    }
    QToolButton::left-arrow:disabled { image: url("@leftDisabledImage@"); }
    QToolButton::right-arrow:disabled { image: url("@rightDisabledImage@"); }
    QToolButton::up-arrow:disabled { image: url("@upDisabledImage@"); }
    QToolButton::down-arrow:disabled { image: url("@downDisabledImage@"); }

    /* ---------- 按钮 ---------- */
    QPushButton {
      background: @buttonFill@; color: palette(button-text); border: 1px solid @line@;
      padding: 8px 18px; border-radius: 8px;
    }
    QPushButton:enabled:hover { background: @buttonHoverFill@; border-color: @lineStrong@; }
    QPushButton:enabled:pressed { background: @buttonPressedFill@; }
    QPushButton:checked {
      background: @buttonCheckedFill@; color: @accentText@; border-color: @tintStrong@;
    }
    QPushButton:flat { background: transparent; border-color: transparent; }
    QPushButton:flat:enabled:hover { background: @buttonHoverFill@; }
    QPushButton::menu-indicator {
      subcontrol-origin: padding; subcontrol-position: center right;
      image: url("@downImage@"); width: 10px; height: 10px; right: 2px;
    }

    /* 主操作按钮 */
    QPushButton[primary="true"]:enabled,
    QPushButton[objectName="launchGame"]:enabled,
    QPushButton[objectName="saveLauncherSettings"]:enabled,
    QPushButton[objectName="saveLaunchSettings"]:enabled,
    QPushButton[objectName="applyInstanceManagement"]:enabled,
    QPushButton[objectName="resourceSearch"]:enabled,
    QPushButton[objectName="installResource"]:enabled,
    QPushButton[objectName="checkUpdates"]:enabled,
    QPushButton[objectName="previewUpdates"]:enabled,
    QPushButton[objectName="saveJvmArguments"]:enabled,
    QPushButton[objectName="startRuntimeInstall"]:enabled,
    QPushButton[objectName="confirmModDependencyPreview"]:enabled,
    QPushButton[objectName="saveStorage"]:enabled,
    QPushButton[objectName="authorizeStorage"]:enabled,
    QPushButton[objectName="saveAssistantSettings"]:enabled,
    QPushButton[objectName="saveStartupCheck"]:enabled,
    QPushButton[objectName="settingsApply"]:enabled {
      background: @primaryFill@; color: @onAccent@; border-color: @accent@; font-weight: 600;
    }
    QPushButton[primary="true"]:enabled:hover,
    QPushButton[objectName="launchGame"]:enabled:hover,
    QPushButton[objectName="saveLauncherSettings"]:enabled:hover,
    QPushButton[objectName="saveLaunchSettings"]:enabled:hover,
    QPushButton[objectName="applyInstanceManagement"]:enabled:hover,
    QPushButton[objectName="resourceSearch"]:enabled:hover,
    QPushButton[objectName="installResource"]:enabled:hover,
    QPushButton[objectName="checkUpdates"]:enabled:hover,
    QPushButton[objectName="previewUpdates"]:enabled:hover,
    QPushButton[objectName="saveJvmArguments"]:enabled:hover,
    QPushButton[objectName="startRuntimeInstall"]:enabled:hover,
    QPushButton[objectName="confirmModDependencyPreview"]:enabled:hover,
    QPushButton[objectName="saveStorage"]:enabled:hover,
    QPushButton[objectName="authorizeStorage"]:enabled:hover,
    QPushButton[objectName="saveAssistantSettings"]:enabled:hover,
    QPushButton[objectName="saveStartupCheck"]:enabled:hover,
    QPushButton[objectName="settingsApply"]:enabled:hover {
      background: @primaryHover@; border-color: @accentHover@;
    }
    QPushButton[primary="true"]:enabled:pressed,
    QPushButton[objectName="launchGame"]:enabled:pressed,
    QPushButton[objectName="saveLauncherSettings"]:enabled:pressed,
    QPushButton[objectName="saveLaunchSettings"]:enabled:pressed,
    QPushButton[objectName="applyInstanceManagement"]:enabled:pressed,
    QPushButton[objectName="resourceSearch"]:enabled:pressed,
    QPushButton[objectName="installResource"]:enabled:pressed,
    QPushButton[objectName="checkUpdates"]:enabled:pressed,
    QPushButton[objectName="previewUpdates"]:enabled:pressed,
    QPushButton[objectName="saveJvmArguments"]:enabled:pressed,
    QPushButton[objectName="startRuntimeInstall"]:enabled:pressed,
    QPushButton[objectName="confirmModDependencyPreview"]:enabled:pressed,
    QPushButton[objectName="saveStorage"]:enabled:pressed,
    QPushButton[objectName="authorizeStorage"]:enabled:pressed,
    QPushButton[objectName="saveAssistantSettings"]:enabled:pressed,
    QPushButton[objectName="saveStartupCheck"]:enabled:pressed,
    QPushButton[objectName="settingsApply"]:enabled:pressed {
      background: @primaryPressed@; border-color: @accentPressed@;
    }

    /* 强危险与悬停危险按钮 */
    QPushButton[danger="true"]:enabled,
    QPushButton#launchGame[stopMode="true"]:enabled {
      background: @dangerFill@; color: @onDanger@; border-color: @danger@; font-weight: 600;
    }
    QPushButton[danger="true"]:enabled:hover,
    QPushButton#launchGame[stopMode="true"]:enabled:hover {
      background: @dangerHoverFill@; border-color: @dangerHover@;
    }
    QPushButton[danger="true"]:enabled:pressed,
    QPushButton#launchGame[stopMode="true"]:enabled:pressed {
      background: @dangerPressedFill@; border-color: @dangerPressed@;
    }
    QPushButton#removeMicrosoft:enabled:hover, QPushButton#removeRuntime:enabled:hover,
    QPushButton#removeStorage:enabled:hover, QPushButton#instanceResourceRemove:enabled:hover,
    QPushButton#clearAssistantSettings:enabled:hover, QPushButton#downloadsClearKey:enabled:hover,
    QPushButton#downloadCancel:enabled:hover, QPushButton#downloadCancelAll:enabled:hover,
    QPushButton#clearGameLog:enabled:hover, QPushButton#resetSkin:enabled:hover {
      background: @dangerTintFill@; color: @dangerText@; border-color: @danger@;
    }
    QPushButton#removeMicrosoft:enabled:pressed, QPushButton#removeRuntime:enabled:pressed,
    QPushButton#removeStorage:enabled:pressed, QPushButton#instanceResourceRemove:enabled:pressed,
    QPushButton#clearAssistantSettings:enabled:pressed, QPushButton#downloadsClearKey:enabled:pressed,
    QPushButton#downloadCancel:enabled:pressed, QPushButton#downloadCancelAll:enabled:pressed,
    QPushButton#clearGameLog:enabled:pressed, QPushButton#resetSkin:enabled:pressed {
      background: @dangerFill@; color: @onDanger@; border-color: @danger@;
    }

    QPushButton#launchGame {
      padding: 12px 20px; border-radius: 10px; font-size: 14px; font-weight: 700;
    }
    QPushButton:disabled {
      background: @buttonDisabledFill@; color: @disabledInk@; border-color: @subtle@;
    }
    QPushButton:focus { border: 2px solid @accent@; padding: 7px 17px; }
    QPushButton[primary="true"]:enabled:focus, QPushButton[danger="true"]:enabled:focus,
    QPushButton#launchGame:enabled:focus { border-color: @ink@; }
    QPushButton#launchGame:focus { padding: 11px 19px; }

    QToolButton {
      background: transparent; border: 2px solid transparent; border-radius: 8px; padding: 5px;
    }
    QToolButton:enabled:hover { background: @buttonHoverFill@; }
    QToolButton:enabled:pressed { background: @buttonPressedFill@; }
    QToolButton:checked { background: @buttonCheckedFill@; }
    QToolButton:focus { border-color: @accent@; }

    /* ---------- 输入控件 ---------- */
    QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QDateTimeEdit, QTimeEdit, QDateEdit {
      background: @fieldFill@; color: palette(text);
      placeholder-text-color: @placeholder@;
      border: 1px solid @line@; border-radius: 8px; padding: 8px 13px;
      selection-background-color: @accent@; selection-color: @onAccent@;
    }
    QLineEdit:enabled:hover, QComboBox:enabled:hover, QSpinBox:enabled:hover,
    QDoubleSpinBox:enabled:hover, QDateTimeEdit:enabled:hover {
      border-color: @lineStrong@;
    }
    QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus,
    QDateTimeEdit:focus { border: 2px solid @accent@; padding: 7px 12px; }
    QLineEdit:read-only { background: @mutedFill@; }
    QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled,
    QDateTimeEdit:disabled {
      background: @mutedFill@; color: @disabledInk@; border-color: @subtle@;
    }

    /* 统一用列表绘制下拉项，让 Fusion 也能应用 ::item 的外边距。 */
    QComboBox { combobox-popup: 0; padding-right: 32px; }
    QComboBox:focus { padding-right: 31px; }
    QComboBox::drop-down {
      subcontrol-origin: border; subcontrol-position: center right;
      width: 30px; border: none; background: transparent;
    }
    QComboBox::down-arrow { image: url("@downImage@"); width: 10px; height: 10px; }
    QComboBox::down-arrow:disabled { image: url("@downDisabledImage@"); }
    QComboBox::down-arrow:on { image: url("@upImage@"); }
    QComboBox QLineEdit, QComboBox QLineEdit:focus, QComboBox QLineEdit:hover {
      border: none; padding: 0; background: transparent;
    }
    QComboBox > QFrame { background: transparent; border: none; }
    QComboBox QAbstractItemView {
      background: @popupFill@; color: @ink@; border: 1px solid @lineStrong@;
      padding: 8px 6px; outline: none;
      selection-background-color: @tint@; selection-color: @ink@;
    }
    QComboBox QAbstractItemView::item {
      margin: 3px 0; padding: 4px 13px 3px; border-radius: 6px;
    }
    QComboBox QAbstractItemView::item:hover:!selected { background: @subtleHover@; }

    QSpinBox, QDoubleSpinBox, QDateTimeEdit { padding-right: 28px; }
    QSpinBox:focus, QDoubleSpinBox:focus, QDateTimeEdit:focus { padding-right: 27px; }
    QAbstractSpinBox::up-button, QAbstractSpinBox::down-button {
      subcontrol-origin: border; width: 26px; border: none; background: transparent;
    }
    QAbstractSpinBox::up-button {
      subcontrol-position: top right; border-top-right-radius: 7px;
    }
    QAbstractSpinBox::down-button {
      subcontrol-position: bottom right; border-bottom-right-radius: 7px;
    }
    QAbstractSpinBox::up-button:hover, QAbstractSpinBox::down-button:hover {
      background: @subtleHover@;
    }
    QAbstractSpinBox::up-arrow { image: url("@upImage@"); width: 9px; height: 9px; }
    QAbstractSpinBox::down-arrow { image: url("@downImage@"); width: 9px; height: 9px; }
    QAbstractSpinBox::up-arrow:disabled, QAbstractSpinBox::up-arrow:off {
      image: url("@upDisabledImage@");
    }
    QAbstractSpinBox::down-arrow:disabled, QAbstractSpinBox::down-arrow:off {
      image: url("@downDisabledImage@");
    }

    /* ---------- 复选与单选 ---------- */
    QCheckBox, QRadioButton { padding: 2px 0; spacing: 8px; background: transparent; }
    QCheckBox:disabled, QRadioButton:disabled { color: @disabledInk@; }
    QCheckBox::indicator, QRadioButton::indicator, QAbstractItemView::indicator {
      width: 16px; height: 16px; border: 1px solid @lineStrong@; background: palette(base);
    }
    QCheckBox::indicator, QAbstractItemView::indicator { border-radius: 5px; }
    QRadioButton::indicator { border-radius: 9px; }
    QCheckBox::indicator:hover, QRadioButton::indicator:hover,
    QAbstractItemView::indicator:hover { border-color: @accent@; }
    QCheckBox:focus, QRadioButton:focus { outline: none; }
    QCheckBox::indicator:focus, QRadioButton::indicator:focus {
      border: 2px solid @accent@; width: 14px; height: 14px;
    }
    QCheckBox::indicator:checked, QCheckBox::indicator:indeterminate,
    QRadioButton::indicator:checked, QAbstractItemView::indicator:checked,
    QAbstractItemView::indicator:indeterminate {
      background: @accent@; border-color: @accent@;
    }
    QCheckBox::indicator:checked, QAbstractItemView::indicator:checked {
      image: url("@checkImage@");
    }
    QCheckBox::indicator:indeterminate, QAbstractItemView::indicator:indeterminate {
      image: url("@partialImage@");
    }
    QRadioButton::indicator:checked { image: url("@dotImage@"); }
    QCheckBox::indicator:checked:hover, QRadioButton::indicator:checked:hover,
    QAbstractItemView::indicator:checked:hover {
      background: @accentHover@; border-color: @accentHover@;
    }
    QCheckBox::indicator:checked:focus, QRadioButton::indicator:checked:focus {
      border-color: @ink@;
    }
    QCheckBox::indicator:disabled, QRadioButton::indicator:disabled,
    QAbstractItemView::indicator:disabled {
      background: @subtle@; border-color: @line@;
    }
    QCheckBox::indicator:checked:disabled, QRadioButton::indicator:checked:disabled,
    QAbstractItemView::indicator:checked:disabled {
      background: @lineStrong@; border-color: @lineStrong@;
    }

    /* ---------- 列表、树、表格与文本视图 ---------- */
    QTreeView, QListView, QTableView {
      background: @fieldFill@; color: palette(text);
      border: 1px solid @line@; border-radius: 10px; outline: none; padding: 6px;
      selection-background-color: @tintStrong@; selection-color: @ink@;
    }
    QTreeView, QListView { padding: 8px 6px; }
    /* 分支和条目分别绘制选中背景，保留相邻行之间的空隙。 */
    QTreeView { show-decoration-selected: 0; }
    QTreeView::branch { margin: 3px 0; background: transparent; border-image: none; image: none; }
    QTreeView::branch:hover:!selected { background: @subtleHover@; }
    QTreeView::branch:selected { background: @tint@; }
    QTreeView::branch:selected:active { background: @tintStrong@; }
    QTreeView::branch:has-children:!has-siblings:closed,
    QTreeView::branch:closed:has-children:has-siblings {
      image: url("@rightImage@");
    }
    QTreeView::branch:has-children:!has-siblings:closed:hover,
    QTreeView::branch:closed:has-children:has-siblings:hover {
      image: url("@rightInkImage@");
    }
    QTreeView::branch:open:has-children:!has-siblings,
    QTreeView::branch:open:has-children:has-siblings {
      image: url("@downImage@");
    }
    QTreeView::branch:open:has-children:!has-siblings:hover,
    QTreeView::branch:open:has-children:has-siblings:hover {
      image: url("@downInkImage@");
    }
    QTreeView::item { margin: 4px 0; padding: 9px 12px; }
    QListView::item { margin: 4px 0; padding: 10px 14px; border-radius: 6px; }
    QTableView { gridline-color: @line@; alternate-background-color: @mutedFill@; }
    QTableView::item { padding: 8px 14px; }
    QTreeView::item:hover:!selected, QListView::item:hover:!selected,
    QTableView::item:hover:!selected { background: @subtleHover@; }
    QTreeView::item:selected, QListView::item:selected, QTableView::item:selected {
      background: @tint@; color: @ink@;
    }
    QTreeView::item:selected:active, QListView::item:selected:active,
    QTableView::item:selected:active { background: @tintStrong@; color: @ink@; }

    QPlainTextEdit, QTextEdit, QTextBrowser {
      background: @fieldFill@; color: palette(text);
      placeholder-text-color: @placeholder@;
      border: 1px solid @line@; border-radius: 10px; padding: 4px 6px;
      selection-background-color: @accent@; selection-color: @onAccent@;
    }
    QTextEdit[frameShape="0"], QPlainTextEdit[frameShape="0"],
    QTextEdit[frameShape="NoFrame"], QPlainTextEdit[frameShape="NoFrame"] {
      background: transparent; border: none; border-radius: 0; padding: 0;
    }
    QTextEdit[frameShape="0"]:focus, QPlainTextEdit[frameShape="0"]:focus,
    QTextEdit[frameShape="NoFrame"]:focus, QPlainTextEdit[frameShape="NoFrame"]:focus {
      border: none;
    }
    QTreeView:disabled, QListView:disabled, QTableView:disabled {
      color: @disabledInk@; background: @mutedFill@;
    }
    QPlainTextEdit:disabled, QTextEdit:disabled {
      color: @disabledInk@; background: @mutedFill@;
    }

    QHeaderView { background: transparent; border: none; }
    QHeaderView::section {
      border: none; border-bottom: 1px solid @line@; border-radius: 0;
      padding: 11px 14px; background: transparent; color: @secondary@; font-weight: 600;
    }
    QHeaderView::section:hover { background: @subtle@; color: @ink@; }
    QHeaderView::up-arrow { image: url("@upImage@"); width: 10px; height: 10px; subcontrol-position: center right; right: 6px; }
    QHeaderView::down-arrow { image: url("@downImage@"); width: 10px; height: 10px; subcontrol-position: center right; right: 6px; }
    QTableCornerButton::section { background: transparent; border: none; }
    QTreeView:focus, QListView:focus, QTableView:focus,
    QPlainTextEdit:focus, QTextEdit:focus { border: 1px solid @accent@; }

    /* 设置页顶部导航：选中态使用强调色浅底。 */
    QListView#settingsNavigation {
      background: @fieldFill@; border: @navBorder@; border-radius: 12px;
      padding: 2px;
    }
    QListView#settingsNavigation::item {
      margin: 0; padding: 7px 10px; border-radius: 8px; color: @secondary@;
    }
    QListView#settingsNavigation::item:hover:!selected {
      background: @subtleHover@; color: @ink@;
    }
    QListView#settingsNavigation::item:selected {
      background: @tint@; color: @accentText@; font-weight: 600;
    }
    QListView#settingsNavigation::item:selected:active {
      background: @tint@; color: @accentText@;
    }
    QListView#settingsNavigation:focus { border: @navBorder@; }

    /* ---------- 进度、滑块与分组 ---------- */
    QProgressBar {
      background: @subtle@; border: 1px solid @line@; border-radius: 8px;
      color: @ink@; text-align: center; min-height: 18px;
      font-size: 11px; font-weight: 600;
    }
    QProgressBar::chunk { background: @tintStrong@; border-radius: 7px; }
    QProgressBar::chunk:disabled { background: @lineStrong@; }
    QProgressBar[textVisible="false"] {
      background: @subtleHover@; border: none;
      min-height: 6px; max-height: 6px; border-radius: 3px;
    }
    QProgressBar[textVisible="false"]::chunk {
      background: @accent@; border-radius: 3px;
    }
    QProgressBar[textVisible="false"]::chunk:disabled { background: @lineStrong@; }

    QSlider::groove:horizontal { height: 4px; background: @subtleHover@; border-radius: 2px; }
    QSlider::groove:vertical { width: 4px; background: @subtleHover@; border-radius: 2px; }
    QSlider::sub-page:horizontal, QSlider::add-page:vertical {
      background: @accent@; border-radius: 2px;
    }
    QSlider::handle {
      background: @surface@; border: 2px solid @accent@;
      width: 12px; height: 12px; border-radius: 8px;
    }
    QSlider::handle:horizontal { margin: -6px 0; }
    QSlider::handle:vertical { margin: 0 -6px; }
    QSlider::handle:hover, QSlider::handle:focus { background: @tint@; }
    QSlider::handle:disabled { border-color: @lineStrong@; }

    QGroupBox {
      background: transparent; border: 1px solid @line@; border-radius: 10px;
      margin-top: 22px; padding: 16px 14px 14px 14px;
    }
    QGroupBox::title {
      subcontrol-origin: margin; subcontrol-position: top left;
      top: 3px; left: 2px; padding: 0 4px; color: @secondary@; font-weight: 600;
    }
    QGroupBox::indicator { width: 14px; height: 14px; }

    /* ---------- 菜单与提示 ---------- */
    QMenu {
      background: @menuFill@; color: @ink@; border: 1px solid @lineStrong@; padding: 9px 7px;
    }
    QMenu::item {
      margin: 3px 0; padding: 8px 30px 8px 16px; border-radius: 6px; background: transparent;
    }
    QMenu::item:selected { background: @tint@; color: @ink@; }
    QMenu::item:disabled { color: @disabledInk@; background: transparent; }
    QMenu::separator { height: 1px; background: @line@; margin: 5px 8px; }
    QMenu::icon { padding-left: 8px; }
    QMenu::indicator { width: 14px; height: 14px; margin-left: 6px; }
    QMenu::indicator:checked { image: url("@menuCheckImage@"); }
    QMenu::right-arrow { image: url("@rightImage@"); width: 10px; height: 10px; right: 8px; }
    QToolTip {
      background: @surface@; color: @ink@; border: 1px solid @lineStrong@;
      padding: 8px 13px;
    }

    /* ---------- 滚动条与分隔条 ---------- */
    QScrollBar:vertical { background: transparent; width: 10px; margin: 2px 1px; }
    QScrollBar:horizontal { background: transparent; height: 10px; margin: 1px 2px; }
    QScrollBar::handle { background: @line@; border-radius: 4px; }
    QScrollBar::handle:vertical { min-height: 32px; margin: 0 1px; }
    QScrollBar::handle:horizontal { min-width: 32px; margin: 1px 0; }
    QScrollBar::handle:hover { background: @lineStrong@; }
    QScrollBar::handle:pressed { background: @secondary@; }
    QScrollBar::add-line, QScrollBar::sub-line {
      width: 0; height: 0; border: none; background: none;
    }
    QScrollBar::add-page, QScrollBar::sub-page { background: none; }
    QAbstractScrollArea::corner { background: transparent; }

    QSplitter::handle { background: transparent; border-radius: 3px; }
    QSplitter::handle:hover { background: @tint@; }
    QSplitter::handle:horizontal { width: 6px; }
    QSplitter::handle:vertical { height: 6px; }

    /* ---------- 助手对话与审批卡片 ---------- */
    QFrame#chatUserMessage, QFrame#chatAssistantMessage,
    QFrame#chatNoticeMessage, QFrame#toolHistory {
      background: @panelFill@; border: 1px solid @line@; border-radius: 12px;
    }
    QFrame#chatAssistantMessage { background: @assistantFill@; }
    QFrame#chatUserMessage { background: @userFill@; border-color: @tintStrong@; }
    QFrame#chatNoticeMessage { background: @noticeFill@; }
    QLabel#chatSpeaker { font-weight: 600; color: @accentText@; }
    QLabel#toolHistorySummary, QToolButton#copyChatMessage,
    QToolButton#copyToolResult { color: @secondary@; }
    QToolButton#approvalCategories { padding: 7px 22px 7px 11px; }
    QToolButton#approvalCategories::menu-indicator {
      subcontrol-origin: padding; subcontrol-position: center right;
      image: url("@downImage@"); width: 10px; height: 10px; right: 4px;
    }
    QToolButton#openToolDestination { color: @accentText@; padding: 5px 10px; }
    QToolButton#openToolDestination:hover { background: @buttonCheckedFill@; }
    QToolButton#chatJumpToLatest {
      background: @fieldFill@; border: 1px solid @lineStrong@; border-radius: 16px;
    }
    QToolButton#chatJumpToLatest:hover, QToolButton#chatJumpToLatest:focus {
      border-color: @accent@; background: @buttonCheckedFill@;
    }
    QToolButton#toggleToolHistory:checked { background: transparent; }
    QToolButton#toggleToolHistory:checked:hover { background: @subtleHover@; }
    QLabel#toolCallState {
      color: @secondary@; background: @subtle@; font-weight: 600;
      padding: 5px 12px; border-radius: 8px;
    }
    QLabel#toolCallState[tone="active"] { color: @accentText@; background: @tint@; }
    QLabel#toolCallState[tone="success"] { color: @ink@; background: @subtleHover@; }
    QLabel#toolCallState[tone="failure"] { color: @dangerText@; background: @dangerTint@; }
    QTextEdit#assistantMessageBody, QTextEdit#assistantMessageBody:focus {
      background: transparent; border: none; font-size: 15px; padding: 0;
    }
    QFrame#composer {
      background: @composerFill@; border: 1px solid @line@; border-radius: 18px;
    }
    QFrame#composer QPlainTextEdit {
      background: transparent; border: none; font-size: 15px; padding: 0 6px;
    }
    QFrame#composer QPlainTextEdit:focus { border: none; }
    QFrame#composer QPushButton {
      border: 2px solid transparent; border-radius: 16px; background: @buttonFill@;
      padding: 8px 19px; font-weight: 600;
    }
    QFrame#composer QPushButton:enabled:hover {
      background: @buttonHoverFill@; border-color: transparent;
    }
    QFrame#composer QPushButton:focus { border-color: @accent@; padding: 8px 19px; }
    QFrame#composer QPushButton#send:enabled { background: @primaryFill@; color: @onAccent@; }
    QFrame#composer QPushButton#send:enabled:hover { background: @primaryHover@; }
    QFrame#composer QPushButton#send:enabled:pressed { background: @primaryPressed@; }
    QFrame#composer QPushButton#send:focus { border-color: @ink@; }
    QFrame#composer QPushButton:disabled { background: @buttonDisabledFill@; color: @disabledInk@; }
    QFrame#composer QLabel { color: @secondary@; font-size: 12px; }

    QLabel#approvalTitle { font-size: 15px; font-weight: 600; }
    QLabel#approvalStats {
      font-size: 12px; font-weight: 600; padding: 5px 12px;
      border-radius: 8px; background: @tint@; color: @accentText@;
    }
    QLabel#approvalHint, QLineEdit#localInstancePath { font-size: 12px; }
    QLineEdit#localInstancePath, QLineEdit#localInstancePath:focus {
      border: none; background: transparent; padding: 0; color: @secondary@;
    }
    QFrame#approvalCard QPlainTextEdit, QFrame#questionCard QPlainTextEdit {
      background: @mutedFill@; border: 1px solid @line@; padding: 8px 11px;
      border-radius: 9px; font-size: 13px;
    }
    QFrame#approvalCard QPushButton, QFrame#questionCard QPushButton {
      border-radius: 10px; font-weight: 600;
    }
  )");
  // 将局部规则也放到主窗，切换原生外观时所有页面和对话框一起卸下 QSS。
  if (!colors) {
    sheet += QStringLiteral(R"(
      QWidget#assistantSettingsSection QLineEdit { placeholder-text-color: rgba(%1,%2,%3,174); }
      QWidget#storageAccountEditor QLineEdit { placeholder-text-color: rgba(%1,%2,%3,175); }
    )").arg(ink.red()).arg(ink.green()).arg(ink.blue());
  }
  const auto windowText = palette.color(QPalette::WindowText);
  sheet += QStringLiteral(R"(
    QFrame#dependencyCard {
      background: %1;
      border: 1px solid %2;
      border-radius: 12px;
    }
    QFrame#dependencyCard[selected="true"] {
      background: %3;
      border-color: %4;
    }
    QFrame#dependencyCard:hover { border-color: %5; }
    QPushButton#dependencyConfirm:enabled {
      background: @primaryFill@;
      color: %7;
      border: 1px solid %6;
      padding: 8px 18px;
    }
    QPushButton#dependencyConfirm:hover { background: @primaryHover@; }
    QPushButton#dependencyConfirm:pressed { background: @primaryPressed@; color: %7; }
  )")
      .arg(fill(colors ? colors->instanceCard : mix(window, windowText, 0.042f), 183),
           colors ? colors->line.name() : mix(window, windowText, 0.12f).name(),
           fill(colors ? colors->instanceSelected : mix(window, rawAccent, 0.11f), 230),
           colors ? colors->focus.name() : mix(window, rawAccent, 0.46f).name(),
           colors ? colors->lineStrong.name() : mix(window, rawAccent, 0.64f).name(),
           colors ? colors->accent.name() : rawAccent.name(),
           colors ? colors->onAccent.name() : palette.color(QPalette::HighlightedText).name());
  QFile buttons(QStringLiteral(":/assets/material-buttons.qss"));
  if (buttons.open(QIODevice::ReadOnly))
    sheet += QString::fromUtf8(buttons.readAll());
  if (colors) {
    // 先用完整清单替换语义色。下面的系统分支只负责原主题、样式覆盖和共用图标路径。
    sheet += QStringLiteral(R"(
      QWidget {
        color: @ink@; placeholder-text-color: @placeholder@;
        selection-background-color: @highlight@; selection-color: @highlightedText@;
      }
      /* 只有可交互控件需要焦点框。顶层窗口与页面容器不绘制外框。 */
      QWidget#launcherWindow, QWidget#launcherPages { border: none; outline: none; }
      QToolButton#themeButton { color: @buttonText@; }
      QWidget:disabled { color: @disabledInk@; }
      QDialog, QMessageBox { background: @dialogFill@; color: @ink@; }
      QListWidget#themeLibrary, QListWidget#themeLibrary:focus {
        background: transparent; color: @ink@; border: none; padding: 0;
      }
      QLabel#themeCurrent, QLabel#themeStatus, QLabel#themeDescription { color: @secondary@; }
      QPushButton#importTheme:enabled, QPushButton#restoreDefaultTheme:enabled,
      QPushButton#cancelTheme:enabled {
        background: @buttonFill@; color: @buttonText@; border-color: @line@;
      }
      QPushButton#importTheme:enabled:hover, QPushButton#restoreDefaultTheme:enabled:hover,
      QPushButton#cancelTheme:enabled:hover { background: @buttonHoverFill@; color: @buttonText@; }
      QPushButton#importTheme:enabled:pressed, QPushButton#restoreDefaultTheme:enabled:pressed,
      QPushButton#cancelTheme:enabled:pressed { background: @buttonPressedFill@; color: @buttonText@; }
      QPushButton#applyTheme:enabled { background: @primaryFill@; color: @onAccent@; }
      QPushButton#applyTheme:enabled:hover { background: @primaryHover@; color: @onAccent@; }
      QPushButton#applyTheme:enabled:pressed { background: @primaryPressed@; color: @onAccent@; }
      QPushButton#importTheme:enabled:focus, QPushButton#restoreDefaultTheme:enabled:focus,
      QPushButton#cancelTheme:enabled:focus, QPushButton#applyTheme:enabled:focus {
        border-color: @focus@;
      }
      QPushButton#importTheme:disabled, QPushButton#restoreDefaultTheme:disabled,
      QPushButton#cancelTheme:disabled, QPushButton#applyTheme:disabled {
        background: @buttonDisabledFill@; color: @disabledInk@; border-color: @line@;
      }
      QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus,
      QDateTimeEdit:focus, QTreeView:focus, QListView:focus, QTableView:focus,
      QPlainTextEdit:focus, QTextEdit:focus, QToolButton:focus, QTabBar::tab:selected:focus,
      QWidget#launcherBar > QToolButton:focus, QCheckBox::indicator:focus,
      QRadioButton::indicator:focus, QFrame#composer QPushButton:focus { border-color: @focus@; }
      QTreeView, QListView, QTableView, QComboBox QAbstractItemView {
        selection-background-color: @selection@; selection-color: @selectionText@;
      }
      QTreeView::item:selected, QListView::item:selected, QTableView::item:selected,
      QTreeView::item:selected:active, QListView::item:selected:active,
      QTableView::item:selected:active { background: @selection@; color: @selectionText@; }
      QTreeView::branch:selected, QTreeView::branch:selected:active { background: @selection@; }
      /* 图标由 DecorationRole 在行底上绘制，分支与条目共用同一个状态色。 */
      QTreeView#instanceTree {
        selection-background-color: @instanceSelected@; selection-color: @selectionText@;
      }
      QTreeView#instanceTree::item, QTreeView#instanceTree::branch {
        border: none; border-radius: 0;
      }
      QTreeView#instanceTree::item:hover:!selected, QTreeView#instanceTree::branch:hover:!selected {
        background: @instanceHover@;
      }
      QTreeView#instanceTree::item:selected, QTreeView#instanceTree::branch:selected {
        background: @instanceSelected@; color: @selectionText@;
      }
      QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QDateTimeEdit, QTimeEdit, QDateEdit,
      QPlainTextEdit, QTextEdit, QTextBrowser {
        selection-background-color: @highlight@; selection-color: @highlightedText@;
      }
      QLabel#toolCallState[tone="success"] {
        color: @successText@; background: @successTint@; border-left: 3px solid @success@;
      }
      QLabel#toolCallState[tone="warning"] {
        color: @warningText@; background: @warningTint@; border-left: 3px solid @warning@;
      }
      QLabel#toolCallState[tone="failure"] {
        color: @dangerText@; background: @dangerTint@; border-left: 3px solid @danger@;
      }
      QProgressBar { background: @progressTrack@; color: @progressText@; }
      QProgressBar::chunk { background: @progressFill@; }
      QProgressBar[textVisible="false"]::chunk { background: @progressBar@; }
      QMenu { color: @menuText@; }
      QMenu::item:selected { background: @menuSelection@; color: @menuSelectionText@; }
      QToolTip { background: @tooltip@; color: @tooltipText@; }
      QScrollBar::handle { background: @scrollHandle@; }
      QScrollBar::handle:hover { background: @scrollHover@; }
      QScrollBar::handle:pressed { background: @scrollPressed@; }
      QLabel#chatSpeaker { color: @chatSpeaker@; }
      QFrame#downloadTaskCard { background: @downloadCard@; }
      QLabel#downloadTaskStatus { background: @downloadStatus@; color: @downloadStatusText@; }
    )");
    sheet.replace("palette(base)", colors->input.name());
    sheet.replace("palette(text)", colors->ink.name());
    sheet.replace("palette(button-text)", colors->buttonText.name());
    sheet.replace("@buttonFocus@", colors->focus.name());
    sheet.replace("@dangerWhite@", colors->onDanger.name());
    for (const auto &[name, field] : ThemeColors::fields())
      sheet.replace(QLatin1Char('@') + QLatin1String(name) + QLatin1Char('@'),
                    (colors->*field).name());
  }
  for (const auto &[key, value] : tokens)
    sheet.replace(QLatin1Char('@') + QLatin1String(key) + QLatin1Char('@'),
                  value);
  return sheet;
}
} // namespace
