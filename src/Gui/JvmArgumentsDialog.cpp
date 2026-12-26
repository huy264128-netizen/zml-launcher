#include "Gui/JvmArgumentsDialog.hpp"
#include "LauncherSpacing_p.hpp"
#include "JvmArgManager/JvmArgParser.hpp"
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>
#include <limits>
#include <stdexcept>

namespace {
constexpr qint64 mib = 1024 * 1024;

qint64 heapBytes(const QString &option) {
    static const QRegularExpression size(QStringLiteral("^-Xm[sx]([0-9]+)([kKmMgGtT]?)$"));
    const auto match = size.match(option);
    const qint64 value = match.captured(1).toLongLong();
    const auto unit = match.captured(2).toLower();
    const qint64 factor = unit == "t" ? mib * mib : unit == "g" ? 1024 * mib :
                          unit == "m" ? mib : unit == "k" ? 1024 : 1;
    return value > 0 && value <= std::numeric_limits<qint64>::max() / factor ? value * factor : 0;
}

bool editorCollector(const QString &token) {
    for (const auto &entry : jvmCollectors)
        if (token == QLatin1StringView(entry.option)) return true;
    return false;
}
}

JvmArgumentsDialog::JvmArgumentsDialog(const Instance &source, QWidget *parent)
    : QDialog(parent), edited(source) {
    setObjectName("jvmArgumentsDialog");
    setWindowTitle(tr("Java 内存和 JVM 参数 · %1").arg(source.name()));
    resize(640, 510);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(LauncherSpacing::dialog);
    layout->setSpacing(10);
    auto *form = new QFormLayout;
    const auto heapBox = [this](const QString &name) {
        auto *box = new QSpinBox(this);
        box->setObjectName(name);
        box->setRange(0, 1024 * 1024);
        box->setSpecialValueText(tr("使用默认值"));
        box->setSuffix(" MiB");
        box->setSingleStep(256);
        box->setKeyboardTracking(false);
        return box;
    };
    minimum = heapBox("initialHeap");
    maximum = heapBox("maximumHeap");
    minimum->setAccessibleName(tr("初始堆内存"));
    maximum->setAccessibleName(tr("最大堆内存"));
    minimum->setToolTip(tr("Java 启动时分配的堆内存（-Xms）。"));
    maximum->setToolTip(tr("Java 堆内存上限（-Xmx）。游戏还需要额外内存，建议为系统和其他程序留出空间。"));
    auto *heap = new QHBoxLayout;
    heap->addWidget(minimum, 1);
    heap->addWidget(new QLabel(tr("最大堆内存"), this));
    heap->addWidget(maximum, 1);
    form->addRow(tr("初始堆内存"), heap);
    collector = new QComboBox(this);
    collector->setObjectName("garbageCollector");
    collector->addItem(tr("使用默认值"), QString{});
    for (const auto &entry : jvmCollectors)
        if (entry.label) collector->addItem(QString::fromLatin1(entry.label), QString::fromLatin1(entry.option));
    form->addRow(tr("垃圾回收器"), collector);
    layout->addLayout(form);
    auto *hint = new QLabel(tr("上方设置会同步到下方参数。每行填一个 JVM 参数，路径中的空格可保留。需要单独传入的值请另起一行。"), this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    raw = new QPlainTextEdit(this);
    raw->setAccessibleName(tr("自定义 JVM 参数"));
    raw->setObjectName("jvmArgumentText");
    raw->setPlaceholderText("-Xmx4096M\n-Dexample=My Game\n--add-opens\njava.base/java.lang=ALL-UNNAMED");
    raw->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    raw->setLineWrapMode(QPlainTextEdit::NoWrap);
    raw->setTabChangesFocus(true);
    layout->addWidget(raw, 1);
    feedback = new QLabel(this);
    feedback->setTextFormat(Qt::PlainText);
    feedback->setWordWrap(true);
    feedback->setObjectName("jvmFeedback");
    layout->addWidget(feedback);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel |
                                          QDialogButtonBox::Reset, this);
    apply = buttons->button(QDialogButtonBox::Save);
    apply->setObjectName("saveJvmArguments");
    apply->setText(tr("保存"));
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("取消"));
    auto *reset = buttons->button(QDialogButtonBox::Reset);
    reset->setText(tr("清空全部参数"));
    reset->setToolTip(tr("清除本实例的自定义参数，内存和垃圾回收器恢复默认值。保存后生效。"));
    connect(reset, &QPushButton::clicked, raw, &QPlainTextEdit::clear);
    connect(buttons, &QDialogButtonBox::accepted, this, &JvmArgumentsDialog::save);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    connect(raw, &QPlainTextEdit::textChanged, this, &JvmArgumentsDialog::validate);
    connect(minimum, &QSpinBox::valueChanged, this, [this](int value) {
        changeOption("-Xms", value ? QStringLiteral("-Xms%1M").arg(value) : QString{});
    });
    connect(maximum, &QSpinBox::valueChanged, this, [this](int value) {
        changeOption("-Xmx", value ? QStringLiteral("-Xmx%1M").arg(value) : QString{});
    });
    connect(collector, &QComboBox::currentIndexChanged, this, [this] {
        changeOption("gc", collector->currentData().toString());
    });
    QStringList tokens;
    for (const auto &group : source.jvmArguments) tokens.append(group.arguments);
    raw->setPlainText(tokens.join('\n'));
    validate();
}

void JvmArgumentsDialog::changeOption(const QString &key, const QString &value) {
    auto lines = raw->toPlainText().split('\n', Qt::SkipEmptyParts);
    lines.removeIf([&](const QString &line) {
        return key == "gc" ? editorCollector(line) : line.startsWith(key);
    });
    if (!value.isEmpty()) lines.prepend(value);
    raw->selectAll();
    raw->insertPlainText(lines.join('\n'));
}

void JvmArgumentsDialog::validate() {
    const auto lines = raw->toPlainText().split('\n', Qt::SkipEmptyParts);
    apply->setEnabled(false);
    entries.clear();
    qint64 initial = 0, limit = 0;
    QString gc;
    JvmArgs effective;
    try {
        for (const auto &option : parseJvmArgList(lines)) {
            const auto &token = option.argContent.first();
            if (!token.startsWith('-') || token == "-" || token == "--" || token == "-jar" ||
                token == "-m" || token == "--module" || token.startsWith("--module=") ||
                token.contains(QChar::Null) || (option.argContent.size() == 2 &&
                 (option.argContent.last().startsWith('-') || option.argContent.last().trimmed().isEmpty() ||
                  option.argContent.last().contains(QChar::Null)))) {
                feedback->setText(tr("第 %1 组 JVM 参数无效。单独的值应另起一行，请勿填写 Java 命令、主类或游戏参数。").arg(entries.size() + 1));
                return;
            }
            if (token.startsWith("-Xms") || token.startsWith("-Xmx")) {
                auto &bytes = token.startsWith("-Xms") ? initial : limit;
                if (bytes || !(bytes = heapBytes(token))) {
                    feedback->setText(tr("内存参数不能重复，大小须为正整数，例如 -Xmx4096M。"));
                    return;
                }
            }
            if (editorCollector(token)) {
                if (!gc.isEmpty()) {
                    feedback->setText(tr("只能选择一种垃圾回收器。"));
                    return;
                }
                gc = token;
            }
            entries.append(JvmArgConfig{option.argContent});
            effective.addArg(option);
        }
    } catch (const std::invalid_argument &) {
        feedback->setText(tr("最后一个选项缺少值，请在下一行补全。"));
        return;
    }
    const QSignalBlocker blockMin(minimum), blockMax(maximum), blockGc(collector);
    const auto display = [](QSpinBox *box, qint64 bytes) {
        const bool exact = bytes % mib == 0 && bytes / mib <= box->maximum();
        box->setSpecialValueText(exact ? tr("使用默认值") : tr("自定义"));
        box->setValue(exact ? int(bytes / mib) : 0);
    };
    display(minimum, initial);
    display(maximum, limit);
    collector->setCurrentIndex(gc.isEmpty() ? 0 : collector->findData(gc));
    collector->setPlaceholderText(tr("自定义"));
    if (limit && initial > limit) {
        feedback->setText(tr("初始堆内存不能大于最大堆内存。"));
        return;
    }
    if (effective.toArgs().size() != lines.size()) {
        feedback->setText(tr("存在重复或互斥的 JVM 参数，请检查后再保存。"));
        return;
    }
    feedback->clear();
    apply->setEnabled(true);
}

void JvmArgumentsDialog::save() {
    if (!apply->isEnabled()) return;
    if (auto saved = edited.saveJvmArguments(entries); !saved) {
        feedback->setText(tr("无法保存 JVM 参数。%1").arg(saved.error()));
        return;
    }
    accept();
}
