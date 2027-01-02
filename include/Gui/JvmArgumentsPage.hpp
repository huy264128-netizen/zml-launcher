#pragma once
#include "GameInstance/instance.hpp"
#include "JvmArgManager/JvmProbe.hpp"
#include <QWidget>
#include <QCoreApplication>
#include <QPointer>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QBoxLayout;
class QFormLayout;
class QLineEdit;
class QCheckBox;
class QSlider;
class QTableWidget;
class QStackedWidget;
class QProcess;
class QToolButton;

class JvmArgumentsPage final : public QWidget {
    Q_DECLARE_TR_FUNCTIONS(JvmArgumentsPage)
public:
    explicit JvmArgumentsPage(QWidget *parent);
    void setInstance(const Instance *source);
    std::function<QString()> javaSelection;
    std::function<std::expected<void, QString>(Instance &, QList<JvmArgConfig>)> commit;

private:
    enum View { Common, Flags, Properties, Deny, Raw };
    struct Draft {
        QString text;
        QSet<QString> blocked;
        bool operator==(const Draft &) const = default;
    };
    struct Row {
        QString key, name, collectors;
        QWidget *editor, *line;
        QBoxLayout *values;
        QLabel *hint;
        QFormLayout *form;
        int scale;
    };
    QList<Row> rows;
    QMap<QString, Draft> drafts;
    Draft original;
    QSet<QString> blocked;
    std::optional<Instance> edited;
    QMap<QString, QString> inherited, overridden, launch;
    QPlainTextEdit *raw, *preview;
    QLabel *feedback, *heading, *runtime, *memory;
    QPushButton *apply;
    QToolButton *previewButton;
    QStackedWidget *views;
    QLineEdit *search;
    QCheckBox *modified, *builtins, *internal, *linked;
    QSlider *slider;
    QComboBox *collector;
    QTableWidget *flags, *properties, *deny;
    QList<JvmArgConfig> entries;
    JvmProbe probe;
    QPointer<QProcess> process;
    QString probedPath;
    bool valid = false;
    void showEvent(QShowEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void probeJava(bool force = false);
    QWidget *commonView();
    QWidget *tableView(View view, QTableWidget *&table);
    void refreshView();
    void refreshCommon();
    void editRow(View view, const QString &key);
    void validate();
    void changeOption(const QString &key, const QString &value, bool suppress = false);
    void restore(const Draft &draft);
    void save();
};
