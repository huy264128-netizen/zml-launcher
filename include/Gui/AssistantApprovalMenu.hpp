#pragma once

#include <QToolButton>

// 只显示当前实例的授权快照。授予和撤销仍由 ChatPage 复核。
class AssistantApprovalMenu final : public QToolButton {
  Q_OBJECT
public:
  struct Category {
    int id;
    QString label;
    bool automatic;
    bool operator==(const Category &) const = default;
  };

  explicit AssistantApprovalMenu(QWidget *parent = nullptr);
  void setCategories(const QList<Category> &categories);

signals:
  void revokeRequested(int id);

private:
  QList<Category> current;
};
