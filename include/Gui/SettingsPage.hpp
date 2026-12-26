#pragma once

#include <QIcon>
#include <QMap>
#include <QPointer>
#include <QStringList>
#include <QWidget>
#include <functional>

class QLabel;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QScrollArea;
class QStackedWidget;

// 子页持有自己的草稿、业务服务和详细错误。公共状态不传表单值或凭据。
class SettingsSection : public QWidget {
  Q_OBJECT
public:
  enum class SaveMode { Immediate, Explicit, Managed };
  enum class Error { None, Load, Validation, Save, Operation };
  struct State {
    bool writable = false;
    bool dirty = false;
    bool busy = false;
    Error error = Error::None;
    bool operator==(const State &) const = default;
  };

  explicit SettingsSection(SaveMode mode, QWidget *parent = nullptr);
  [[nodiscard]] SaveMode saveMode() const { return mode; }
  [[nodiscard]] State state() const { return current; }
  [[nodiscard]] bool canWrite() const {
    return current.writable && !current.busy && current.error != Error::Load;
  }
  void setState(State state);

signals:
  void stateChanged();
  void refreshRequested();
  // 仅 Explicit 页面使用。完成或失败后，由子页显式报告新状态。
  void applyRequested();
  void discardRequested();

private:
  const SaveMode mode;
  State current;
};

// 作为一个 QWidget 注册到主导航。分类按 order 升序，同序按注册顺序。
class SettingsPage final : public QWidget {
  Q_OBJECT
public:
  struct Page {
    QString key;
    QString title;
    QIcon icon;
    int order = 0;
    std::function<SettingsSection *(QWidget *parent)> create;
    // 固定操作栏的分类自行滚动正文，避免出现嵌套滚动条。
    bool scrollsInternally = false;
  };

  explicit SettingsPage(QWidget *parent = nullptr);
  [[nodiscard]] bool registerPage(Page page);
  [[nodiscard]] bool selectPage(const QString &key);
  [[nodiscard]] QString currentPageKey() const;
  [[nodiscard]] QStringList pageKeys() const;
  [[nodiscard]] QStringList pendingPageKeys() const;
  void refreshCurrentPage();

signals:
  void currentPageChanged(const QString &key);
  // 由入口连接 TabManager::selectTab，让隐藏的设置页也能回到前台。
  void closeBlocked(const QString &key);

protected:
  void showEvent(QShowEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  void changeEvent(QEvent *event) override;
  void closeEvent(QCloseEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  class CloseDialog;
  struct Entry {
    Page page;
    QListWidgetItem *item;
    QWidget *container;
    QPointer<SettingsSection> section;
  };

  void updateNavigationSize();
  void updateEntry(Entry &entry);
  SettingsSection *currentSection() const;
  bool blockClose();

  QMap<QString, Entry> entries;
  QPointer<QWidget> host;
  QListWidget *navigation = nullptr;
  QStackedWidget *content;
  QLabel *placeholder;
  QLabel *title;
  QLabel *status;
  QPushButton *apply;
  QPushButton *discard;
  QPushButton *retry;
  QPointer<CloseDialog> closePrompt;
  QString blockedKey;
  bool keepSelection = false;
};
