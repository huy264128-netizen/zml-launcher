#pragma once

#include "ModSource/ModResolver.hpp"
#include <QDialog>
#include <QPixmap>

class QCheckBox;
class QComboBox;
class QLabel;

class ModDependencyView final : public QDialog {
  Q_OBJECT
public:
  ModDependencyView(const ModInstallPlan &plan, ModInstallChoices initial,
                    const QHash<QString, QString> &names,
                    const QHash<QString, QPixmap> &icons, QWidget *parent);

  [[nodiscard]] ModInstallChoices selections() const;
  void applyIcon(const QUrl &url, const QPixmap &pixmap);

private:
  struct Controls {
    QString key;
    QSet<QString> optionalKeys;
    QString defaultVersion;
    QComboBox *version;
    QCheckBox *download;
  };
  ModInstallChoices initial;
  QList<Controls> rows;
  QMultiHash<QString, QLabel *> logos;
};
