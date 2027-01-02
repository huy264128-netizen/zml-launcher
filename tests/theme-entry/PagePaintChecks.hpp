#pragma once
#include "../VisualCheck.hpp"
#include "../../src/Gui/ResourceItemStyle_p.hpp"
#include "Gui/ThemeColors.hpp"
#include "ModSource/ModInfo.hpp"
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QListWidget>
#include <QMenu>
#include <QTest>
#include <QTimer>
#include <QTreeWidget>

namespace ThemeReview {
inline bool contains(const QImage &image, const QColor &color) {
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x) {
      const auto pixel = image.pixelColor(x, y);
      if (pixel.alpha() > 235 && qAbs(pixel.red() - color.red()) < 3 &&
          qAbs(pixel.green() - color.green()) < 3 &&
          qAbs(pixel.blue() - color.blue()) < 3)
        return true;
    }
  return false;
}

inline bool hasPopupFill(const QImage &image, const QColor &color) {
  int matches = 0;
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x) {
      const auto pixel = image.pixelColor(x, y);
      if (pixel.alpha() == 210 && (!color.isValid() ||
          (qAbs(pixel.red() - color.red()) <= 1 && qAbs(pixel.green() - color.green()) <= 1 &&
           qAbs(pixel.blue() - color.blue()) <= 1)))
        ++matches;
    }
  return matches > image.width() * image.height() / 5;
}

// Open the actual instance context menu and dismiss it without triggering an action.
inline void menu(QTreeWidget *tree, const ThemeColors *colors, const QString &path) {
  QImage rendered;
  bool actionSelected = false;
  QTimer ready;
  ready.setSingleShot(true);
  QObject::connect(&ready, &QTimer::timeout, tree, [&] {
    if (auto *popup = QApplication::activePopupWidget()) {
      if (auto *menu = qobject_cast<QMenu *>(popup)) {
        for (auto *action : menu->actions())
          if (action->isEnabled() && !action->isSeparator()) {
            menu->setActiveAction(action);
            actionSelected = menu->activeAction() == action;
            break;
          }
        rendered = menu->grab().toImage();
      }
      popup->close();
    }
  });
  ready.start(1);
  tree->customContextMenuRequested(tree->visualItemRect(tree->currentItem()).center());
  QVERIFY(actionSelected);
  ZML_VISUAL(!rendered.isNull());
  if (!path.isEmpty())
    ZML_VISUAL(rendered.save(path));
  ZML_VISUAL(hasPopupFill(rendered, colors ? colors->menu : QColor{}));
  if (colors) {
    ZML_VISUAL(contains(rendered, colors->menuSelection));
    ZML_VISUAL(contains(rendered, colors->menuSelectionText));
  }
}

// Use the real project/release delegates with local data only. Block the normal
// selection callbacks for this fixture: they would fetch versions for a result.
inline void resources(QWidget *window, const ThemeColors *colors, const QString &path,
                      bool english) {
  auto *projects = window->findChild<QListWidget *>("resourceProjects");
  auto *releases = window->findChild<QListWidget *>("resourceVersions");
  auto *kind = window->findChild<QComboBox *>("resourceKindPicker");
  QVERIFY(projects && releases && kind && projects->isVisible() && releases->isVisible());
  kind->showPopup();
  QTRY_VERIFY(kind->view()->isVisible());
  const auto popup = kind->view()->window()->grab().toImage();
  kind->hidePopup();
  ZML_VISUAL(hasPopupFill(popup, colors ? colors->surface : QColor{}));
  kind->setCurrentIndex(kind->findData(int(ResourceKind::ResourcePack)));
  const QSignalBlocker blockProjects(projects), blockReleases(releases);
  QCOMPARE(projects->count(), 0);
  QCOMPARE(releases->count(), 0);
  // Private model roles in ResourceDownloadPage.cpp, in their declared order.
  enum { Summary = Qt::UserRole + 1, Pixmap = Qt::UserRole + 3 };
  enum { Version = Qt::UserRole + 2, Channel, Meta, File, Published, Warning };
  for (const QString title : {"Adventure", "Creative", "Survival"}) {
    auto *project = new QListWidgetItem(title, projects);
    project->setData(Summary, english ? "Local sample resource pack" : "本地示例资源包");
    QPixmap icon(88, 88);
    icon.fill(Qt::transparent);
    QPainter painter(&icon);
    ResourceItemStyle::drawFallback(painter, icon.rect(), ResourceKind::ResourcePack,
                                    projects->palette());
    painter.end();
    project->setData(Pixmap, icon);
  }
  for (const auto channel : {ModRelease::Channel::Stable, ModRelease::Channel::Beta,
                             ModRelease::Channel::Alpha, ModRelease::Channel::Unknown}) {
    const auto version = QString("1.%1.0").arg(releases->count());
    auto *release = new QListWidgetItem(releases);
    release->setData(Version, version);
    release->setData(Channel, int(channel));
    release->setData(Meta, "Minecraft 1.20.4");
    release->setData(File, "adventure-" + version + ".zip");
    release->setData(Published, "2026-01-10  ·  4 MiB");
    if (channel == ModRelease::Channel::Beta)
      release->setData(Warning, english ? "Preview build" : "预览版本");
  }
  projects->setCurrentRow(0);
  releases->setCurrentRow(1);
  releases->setFocus();
  QCoreApplication::processEvents();
  if (!path.isEmpty())
    ZML_VISUAL(window->grab().save(path));
  if (colors) {
    for (auto *list : {projects, releases}) {
      const auto row = list->viewport()->grab(list->visualItemRect(list->currentItem())).toImage();
      ZML_VISUAL(contains(row, colors->selection));
      ZML_VISUAL(contains(row, colors->selectionText));
    }
    const auto rows = releases->viewport()->grab().toImage();
    for (const auto &fill : {colors->successTint, colors->warningTint,
                             colors->dangerTint, colors->badge})
      ZML_VISUAL(contains(rows, fill));
  }
  projects->clear();
  releases->clear();
}
} // namespace ThemeReview
