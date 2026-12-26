#pragma once
#include "GameInstance/instance.hpp"
#include <QCoreApplication>
#include <QDialog>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;

// 使用实例快照，保存只更新该实例的 zml/jvmArgs.json。
class JvmArgumentsDialog final : public QDialog {
  Q_DECLARE_TR_FUNCTIONS(JvmArgumentsDialog)
public:
    explicit JvmArgumentsDialog(const Instance &source, QWidget *parent = nullptr);
    const Instance &instance() const { return edited; }

private:
    void validate();
    void changeOption(const QString &key, const QString &value);
    void save();
    Instance edited;
    QSpinBox *minimum;
    QSpinBox *maximum;
    QComboBox *collector;
    QPlainTextEdit *raw;
    QLabel *feedback;
    QPushButton *apply;
    QList<JvmArgConfig> entries;
};
