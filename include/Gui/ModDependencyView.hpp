#pragma once

#include <QIcon>
#include <QList>
#include <QString>
#include <QWidget>

class QCheckBox;
class QComboBox;

struct ModDependencyVersion {
  QString id;
  QString label;
};

struct ModDependencyRow {
  QString id;
  QString name;
  QString summary;
  QIcon logo;
  QList<ModDependencyVersion> versions;
  QString defaultVersionId;
  bool checked = true;
};

struct ModDependencySelection {
  QString modId;
  QString versionId;
};

// 收集本次要下载的条目。取消勾选不改变依赖关系，确认时可以返回空列表。
class ModDependencyView final : public QWidget {
  Q_OBJECT
public:
  explicit ModDependencyView(const QList<ModDependencyRow> &mods,
                             QWidget *parent = nullptr);

  [[nodiscard]] QList<ModDependencySelection> selections() const;

signals:
  void selectionConfirmed();

private:
  struct Controls {
    QString modId;
    QComboBox *version;
    QCheckBox *download;
  };
  QList<Controls> rows;
};
