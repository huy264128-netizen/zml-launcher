#include "Gui/JvmArgumentsPage.hpp"
#include "JvmEditor_p.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

using namespace JvmEditor;
namespace {
QPair<int, int> memoryMiB() {
    int total = 0, available = 0;
#ifdef Q_OS_WIN
    MEMORYSTATUSEX info{};
    info.dwLength = sizeof(info);
    if (GlobalMemoryStatusEx(&info)) {
        total = int(info.ullTotalPhys / mib);
        available = int(info.ullAvailPhys / mib);
    }
#else
    QFile file("/proc/meminfo");
    if (file.open(QIODevice::ReadOnly)) {
        for (const auto &line : file.readAll().split('\n')) {
            if (line.startsWith("MemTotal:")) total = line.simplified().split(' ').value(1).toLongLong() / 1024;
            if (line.startsWith("MemAvailable:")) available = line.simplified().split(' ').value(1).toLongLong() / 1024;
        }
    }
#endif
    return {total, available};
}

QString optionName(const QString &key) {
    if (key == "-Xmx") return "MaxHeapSize";
    if (key == "-Xms") return "InitialHeapSize";
    if (key == "-Xss") return "ThreadStackSize";
    return key.startsWith("-XX:") ? key.mid(4) : key;
}
}

QWidget *JvmArgumentsPage::commonView() {
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *body = new QWidget(scroll);
    scroll->setWidget(body);
    body->setAutoFillBackground(false);
    scroll->viewport()->setAutoFillBackground(false);
    auto *content = new QVBoxLayout(body);
    content->setContentsMargins(0, 0, 6, 0);
    QFormLayout *form = nullptr;
    auto group = [&](const QString &title, bool open = false) {
        auto *button = new QToolButton(body);
        button->setText(title);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setAutoRaise(true);
        button->setCheckable(true);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        auto *section = new QWidget(body);
        section->setProperty("header", QVariant::fromValue(button));
        form = new QFormLayout(section);
        form->setContentsMargins(8, 2, 0, 6);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        content->addWidget(button);
        content->addWidget(section);
        auto expand = [section, button](bool on) {
            button->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
            section->setVisible(on);
        };
        connect(button, &QToolButton::toggled, section, expand);
        button->setChecked(open);
        expand(open);
        const auto filter = [this, button] {
            if (views->currentIndex() != Common) return;
            const bool active = !search->text().isEmpty() || modified->isChecked();
            if (active && !button->property("expanded").isValid()) {
                button->setProperty("expanded", button->isChecked());
                button->setChecked(true);
            } else if (!active && button->property("expanded").isValid()) {
                button->setChecked(button->property("expanded").toBool());
                button->setProperty("expanded", {});
            }
        };
        connect(search, &QLineEdit::textChanged, section, filter);
        connect(modified, &QCheckBox::toggled, section, filter);
        connect(views, &QStackedWidget::currentChanged, section, filter);
    };
    const QMap<QString, QString> tips{
        {"MaxGCPauseMillis", tr("目标最大暂停时间")},
        {"UseStringDeduplication", tr("字符串去重")},
        {"G1HeapRegionSize", tr("G1 区域大小")},
        {"G1ReservePercent", tr("G1 保留空间比例")},
        {"InitiatingHeapOccupancyPercent", tr("并发标记启动阈值")},
        {"SoftMaxHeapSize", tr("软堆内存上限")},
        {"ZUncommitDelay", tr("归还未使用内存前的等待时间")},
        {"ParallelGCThreads", tr("并行回收线程数")},
        {"ConcGCThreads", tr("并发回收线程数")},
        {"ActiveProcessorCount", tr("JVM 可用处理器数量")},
        {"TieredCompilation", tr("分层编译")},
        {"CICompilerCount", tr("JIT 编译线程数")},
        {"ReservedCodeCacheSize", tr("代码缓存上限")},
        {"DisableExplicitGC", tr("禁止显式垃圾回收")},
        {"HeapDumpPath", tr("堆转储路径")},
        {"ErrorFile", tr("JVM 崩溃日志路径")}
    };
    auto add = [&](QString key, QString name, QWidget *editor, QString collectors = {}, int scale = 1) {
        auto *line = new QWidget(body);
        auto *layout = new QHBoxLayout(line);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *values = new QBoxLayout(QBoxLayout::LeftToRight);
        auto *hint = new QLabel(line);
        hint->setObjectName(editor->objectName() + "Hint");
        hint->setTextFormat(Qt::PlainText);
        hint->setWordWrap(true);
        editor->setAccessibleName(name);
        if (tips.contains(name)) editor->setToolTip(tips.value(name));
        editor->setMinimumWidth(116);
        editor->setMaximumWidth(240);
        values->addWidget(editor);
        values->addWidget(hint, 1);
        layout->addLayout(values, 1);
        if (key == "-XX:HeapDumpPath" || key == "-XX:ErrorFile") {
            auto *browse = new QToolButton(line);
            browse->setText(tr("浏览"));
            connect(browse, &QToolButton::clicked, this, [this, key] {
                const auto file = QFileDialog::getSaveFileName(this, tr("选择输出路径"), edited->directory.path());
                if (!file.isEmpty()) changeOption(key, key + "=" + file);
            });
            layout->addWidget(browse);
        }
        auto *menuButton = new QToolButton(line);
        menuButton->setText("⋯");
        menuButton->setAccessibleName(name + tr(" 操作"));
        menuButton->setAutoRaise(true);
        auto *menu = new QMenu(menuButton);
        menu->addAction(tr("恢复默认"), this, [this, key] { changeOption(key, {}); });
        auto *block = menu->addAction(tr("屏蔽版本参数"), this, [this, key] { changeOption(key, {}, true); });
        block->setObjectName(editor->objectName() + "Block");
        menuButton->setMenu(menu);
        menuButton->setPopupMode(QToolButton::InstantPopup);
        editor->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(editor, &QWidget::customContextMenuRequested, menu, [menu, editor](QPoint pos) {
            menu->popup(editor->mapToGlobal(pos));
        });
        layout->addWidget(menuButton);
        form->addRow(name, line);
        form->labelForField(line)->setToolTip(editor->toolTip());
        rows.append({key, name, collectors, editor, line, values, hint, form, scale});
        if (auto *number = qobject_cast<QSpinBox *>(editor)) {
            connect(number, &QSpinBox::valueChanged, this, [this, key, scale](int n) {
                const auto suffix = scale == mib ? "M" : scale == 1024 ? "K" : "";
                const auto prefix = key.startsWith("-XX:") ? key + "=" : key;
                changeOption(key, n ? prefix + QString::number(n) + suffix : QString{});
            });
        } else if (auto *box = qobject_cast<QComboBox *>(editor)) {
            connect(box, &QComboBox::currentIndexChanged, this, [this, box, key] {
                changeOption(key, box->currentData().toString());
            });
        } else if (auto *path = qobject_cast<QLineEdit *>(editor)) {
            connect(path, &QLineEdit::editingFinished, this, [this, key, path] {
                if (path->isModified()) changeOption(key, path->text().isEmpty() ? QString{} : key + "=" + path->text());
            });
        }
    };
    const auto number = [&](QString key, QString name, QString unit, QString gc = {}, QString id = {}) {
        auto *spin = new QSpinBox(body);
        spin->setObjectName(id.isEmpty() ? optionName(key) : id);
        spin->setRange(0, unit == "%" ? 100 : unit == "MiB" ? 1048576 : 2147483647);
        spin->setKeyboardTracking(false);
        spin->setSuffix(unit.isEmpty() ? QString{} : " " + unit);
        spin->setSingleStep(key == "-Xmx" || key == "-Xms" ? 256 : 1);
        spin->setToolTip(optionName(key));
        add(key, name, spin, gc, unit == "MiB" ? mib : unit == "KiB" ? 1024 : 1);
    };
    const auto toggle = [&](QString name, QString title, QString gc = {}) {
        auto *box = new QComboBox(body);
        box->setObjectName(name);
        box->addItem(tr("使用默认值"), QString{});
        box->addItem(tr("开启"), "-XX:+" + name);
        box->addItem(tr("关闭"), "-XX:-" + name);
        box->setToolTip(name);
        add("-XX:" + name, title, box, gc);
    };
    group(tr("内存分配"), true);
    memory = new QLabel(body);
    memory->setWordWrap(true);
    form->addRow(memory);
    number("-Xmx", tr("最大堆内存"), "MiB", {}, "maximumHeap");
    slider = new QSlider(Qt::Horizontal, body);
    slider->setObjectName("heapSlider");
    slider->setTracking(false);
    connect(slider, &QSlider::valueChanged, this, [this](int n) {
        changeOption("-Xmx", n ? QString("-Xmx%1M").arg(n * 256) : QString{});
    });
    form->addRow(slider);
    number("-Xms", tr("初始堆内存"), "MiB", {}, "initialHeap");
    linked = new QCheckBox(tr("初始堆内存与最大堆内存联动"), body);
    form->addRow(linked);
    connect(linked, &QCheckBox::clicked, this, [this](bool on) {
        if (on) changeOption("-Xmx", launch.value("-Xmx"));
    });
    group(tr("更多内存设置"));
    number("-Xss", tr("线程栈大小"), "KiB");
    number("-XX:MaxDirectMemorySize", tr("最大直接内存"), "MiB");
    toggle("AlwaysPreTouch", tr("预分配堆内存"));
    toggle("UseLargePages", tr("大页内存"));
    group(tr("垃圾回收"), true);
    collector = new QComboBox(body);
    collector->setObjectName("garbageCollector");
    add("gc", tr("垃圾回收器"), collector);
    number("-XX:MaxGCPauseMillis", "MaxGCPauseMillis", "ms", "G1GC ParallelGC");
    toggle("UseStringDeduplication", "UseStringDeduplication", "G1GC ZGC ShenandoahGC");
    number("-XX:G1HeapRegionSize", "G1HeapRegionSize", "MiB", "G1GC");
    number("-XX:G1ReservePercent", "G1ReservePercent", "%", "G1GC");
    number("-XX:InitiatingHeapOccupancyPercent", "InitiatingHeapOccupancyPercent", "%", "G1GC");
    number("-XX:SoftMaxHeapSize", "SoftMaxHeapSize", "MiB", "ZGC");
    number("-XX:ZUncommitDelay", "ZUncommitDelay", "s", "ZGC");
    group(tr("更多 GC 参数"));
    number("-XX:ParallelGCThreads", "ParallelGCThreads", "", "G1GC ZGC ParallelGC ShenandoahGC");
    number("-XX:ConcGCThreads", "ConcGCThreads", "", "G1GC ZGC ShenandoahGC");
    group(tr("性能与线程"));
    number("-XX:ActiveProcessorCount", "ActiveProcessorCount", "");
    toggle("TieredCompilation", "TieredCompilation");
    number("-XX:CICompilerCount", "CICompilerCount", "");
    number("-XX:ReservedCodeCacheSize", "ReservedCodeCacheSize", "MiB");
    toggle("DisableExplicitGC", "DisableExplicitGC");
    group(tr("日志与诊断"));
    toggle("HeapDumpOnOutOfMemoryError", tr("内存溢出时转储"));
    for (const auto &key : {QString("HeapDumpPath"), QString("ErrorFile")}) {
        auto *path = new QLineEdit(body);
        path->setObjectName(key);
        add("-XX:" + key, key, path);
    }
    auto *log = new QComboBox(body);
    log->setObjectName("gcLogging");
    add("-Xlog:gc", tr("GC 日志"), log);
    auto *assertions = new QComboBox(body);
    assertions->setObjectName("assertions");
    assertions->addItem(tr("使用默认值"), QString{});
    assertions->addItem(tr("开启"), "-ea");
    assertions->addItem(tr("关闭"), "-da");
    add("-ea", tr("Java 断言"), assertions);
    content->addStretch();
    return scroll;
}

void JvmArgumentsPage::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    for (const auto &row : std::as_const(rows))
        row.values->setDirection(width() < 710 ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
}

void JvmArgumentsPage::refreshCommon() {
    const auto [total, available] = memoryMiB();
    memory->setText(tr("物理内存 %1 MiB    可用 %2 MiB").arg(total).arg(available));
    const auto bytes = sizeBytes(launch.value("-Xmx"));
    {
        const QSignalBlocker guard(slider);
        slider->setRange(0, qMax(1, (total ? total : 32768) / 256));
        slider->setValue(int(qMin<qint64>(bytes / (256 * mib), slider->maximum())));
        slider->setToolTip(tr("每步 256 MiB，最左侧恢复默认"));
    }
    if (available && bytes > available * mib) memory->setText(memory->text() + tr(" · 堆上限超过当前可用内存"));
    linked->setEnabled(bytes > 0);
    const bool filtered = modified->isChecked() || !search->text().trimmed().isEmpty();
    memory->setVisible(!filtered);
    slider->setVisible(!filtered);
    linked->setVisible(!filtered);
    const auto gc = launch.value("gc", probe.collector).mid(8);
    QMap<QFormLayout *, bool> visible;
    QStringList conflicts;
    for (const auto &row : std::as_const(rows)) {
        const QSignalBlocker guard(row.editor);
        const auto &key = row.key;
        const auto name = optionName(key);
        const auto token = overridden.value(key);
        const bool masked = blocked.contains(key);
        const bool changed = masked || !token.isEmpty();
        const bool supported = probe.flags.isEmpty() || !key.startsWith("-XX:") || probe.flags.contains(name);
        const bool compatible = row.collectors.isEmpty() || row.collectors.split(' ').contains(gc);
        if ((!supported || (!compatible && !gc.isEmpty())) && launch.contains(key)) conflicts << name;
        const auto query = search->text().trimmed();
        const bool match = (row.name + " " + name + " " + key + " " + row.editor->toolTip()).contains(query, Qt::CaseInsensitive);
        const bool show = match && (changed || (!modified->isChecked() &&
            ((supported && compatible) || launch.contains(key))));
        row.form->setRowVisible(row.line, show);
        visible[row.form] |= show;
        const auto label = masked ? tr("已屏蔽") : token.isEmpty() ? tr("使用默认值") : tr("自定义");
        if (auto *box = qobject_cast<QSpinBox *>(row.editor)) {
            const auto n = sizeBytes(token);
            box->setSpecialValueText(label);
            box->setValue(n % row.scale == 0 && n / row.scale <= box->maximum() ? int(n / row.scale) : 0);
        } else if (auto *combo = qobject_cast<QComboBox *>(row.editor)) {
            if (key == "gc") {
                combo->clear();
                combo->addItem(tr("使用默认值"), QString{});
                for (const auto &entry : jvmCollectors) {
                    const auto id = QString::fromLatin1(entry.option);
                    if (entry.label && (probe.flags.isEmpty() || probe.flags.contains(id.mid(5))))
                        combo->addItem(QString::fromLatin1(entry.label), id);
                }
            } else if (key == "-Xlog:gc") {
                combo->clear();
                combo->addItem(tr("使用默认值"), QString{});
                combo->addItem(tr("开启"), probe.major >= 9 ? "-Xlog:gc" : "-verbose:gc");
                if (probe.major >= 9) {
                    combo->addItem("Debug", "-Xlog:gc=debug");
                    combo->addItem("Trace", "-Xlog:gc=trace");
                }
            }
            combo->setPlaceholderText(label);
            combo->setCurrentIndex(masked ? -1 : token.isEmpty() ? 0 : combo->findData(token));
        } else if (auto *text = qobject_cast<QLineEdit *>(row.editor)) {
            text->setPlaceholderText(label);
            if (!text->hasFocus() || !text->isModified()) text->setText(valueOf(token));
        }
        const auto actual = launch.value(key);
        auto detected = key == "gc" ? probe.collector : probe.flags.value(name).value;
        if (auto *number = qobject_cast<QSpinBox *>(row.editor); number && !detected.isEmpty()) {
            bool numeric = false;
            const auto n = detected.toLongLong(&numeric);
            if (numeric && row.scale == mib)
                detected = n % mib == 0 ? QString::number(n / mib) + " MiB" : detected + " B";
            else if (numeric) detected += number->suffix();
        }
        auto info = !edited ? QString{} : masked ? tr("已屏蔽") :
            !token.isEmpty() ? tr("覆盖 · %1").arg(token) :
            !edited->usingVersion ? tr("版本未就绪，暂无法预览") :
            !actual.isEmpty() ? tr("启动时使用 %1").arg(actual) :
            !detected.isEmpty() ? tr("探测值 · %1").arg(detected) : tr("由 JVM 决定");
        row.hint->setText(info);
        row.hint->setToolTip(Qt::convertFromPlainText(info + (changed && inherited.contains(key)
            ? tr("\n版本参数 %1").arg(inherited.value(key)) : QString{})));
        auto *title = row.form->labelForField(row.line);
        title->setStyleSheet(changed ? QString("border-left: 3px solid %1; padding-left: 4px; font-weight: bold;")
            .arg(masked ? "#e19737" : "#4189de") : QString{});
    }
    for (auto it = visible.cbegin(); it != visible.cend(); ++it)
        it.key()->parentWidget()->property("header").value<QToolButton *>()->setVisible(it.value());
    if (!probe.flags.isEmpty() && launch.contains("gc") && !probe.flags.contains(launch.value("gc").mid(5)))
        conflicts << launch.value("gc");
    if (!conflicts.isEmpty() && feedback->text().isEmpty())
        feedback->setText(tr("请检查当前 JVM 或收集器是否支持 %1").arg(conflicts.join(", ")));
}

QWidget *JvmArgumentsPage::tableView(View view, QTableWidget *&target) {
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *table = new QTableWidget(page);
    target = table;
    table->setObjectName(view == Flags ? "jvmFlags" : view == Properties ? "jvmProperties" : "jvmDenyList");
    const QStringList headers = view == Flags ? QStringList{tr("参数"), tr("类型"), tr("探测值"), tr("启动参数"), tr("状态")} :
        view == Properties ? QStringList{tr("属性名"), tr("值"), tr("来源")} :
                             QStringList{tr("排除项"), tr("类型"), tr("来源")};
    table->setColumnCount(headers.size());
    table->setHorizontalHeaderLabels(headers);
    table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setAlternatingRowColors(true);
    table->setShowGrid(false);
    table->setWordWrap(false);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->setMinimumSectionSize(70);
    table->setColumnWidth(headers.size() - 1, 84);
    if (view == Flags) table->setColumnWidth(1, 78);
    if (view == Properties) {
        auto *options = new QHBoxLayout;
        builtins = new QCheckBox(tr("显示 JVM 内置属性"), page);
        internal = new QCheckBox(tr("显示启动器内部属性"), page);
        for (auto *box : {builtins, internal}) {
            options->addWidget(box);
            connect(box, &QCheckBox::toggled, this, &JvmArgumentsPage::refreshView);
        }
        layout->addLayout(options);
        table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    }
    layout->addWidget(table, 1);
    auto *actions = new QHBoxLayout;
    layout->addLayout(actions);
    const auto button = [&](QString text, QString name) {
        auto *b = new QPushButton(text, page);
        b->setObjectName(table->objectName() + name);
        actions->addWidget(b);
        return b;
    };
    const auto key = [table] {
        const auto *item = table->item(table->currentRow(), 0);
        return item ? item->data(Qt::UserRole).toString() : QString{};
    };
    if (view != Flags) {
        auto *add = button(tr("添加"), "Add");
        connect(add, &QPushButton::clicked, this, [this, view] { editRow(view, {}); });
    }
    if (view != Deny) {
        auto *edit = button(tr("覆盖"), "Edit");
        auto *mask = button(tr("屏蔽"), "Block");
        connect(edit, &QPushButton::clicked, this, [this, view, key] {
            if (!key().isEmpty()) editRow(view, key());
        });
        connect(table, &QTableWidget::cellDoubleClicked, edit, &QPushButton::click);
        connect(mask, &QPushButton::clicked, this, [this, key] {
            if (!key().isEmpty()) changeOption(key(), {}, true);
        });
    }
    auto *reset = button(tr("恢复默认"), "Reset");
    connect(reset, &QPushButton::clicked, this, [this, key] {
        if (!key().isEmpty()) changeOption(key(), {});
    });
    const auto update = [=, this] {
        const auto id = key();
        for (auto *b : page->findChildren<QPushButton *>(Qt::FindDirectChildrenOnly)) {
            if (b->objectName().endsWith("Add")) continue;
            b->setEnabled(!id.isEmpty() && (b != reset || blocked.contains(id) || overridden.contains(id)));
        }
    };
    connect(table, &QTableWidget::currentCellChanged, page, update);
    update();
    actions->addStretch();
    return page;
}

void JvmArgumentsPage::refreshView() {
    const auto view = static_cast<View>(views->currentIndex());
    if (view == Raw) return;
    if (view == Common) {
        if (valid) refreshCommon();
        return;
    }
    auto *table = view == Flags ? flags : view == Properties ? properties : deny;
    views->currentWidget()->setEnabled(valid && edited.has_value());
    const auto *current = table->item(table->currentRow(), 0);
    const auto selection = current ? current->text() : QString{};
    const auto query = search->text().trimmed();
    table->setUpdatesEnabled(false);
    const auto sorted = table->isSortingEnabled();
    table->setSortingEnabled(false);
    table->setRowCount(0);
    auto append = [&](QString key, QStringList cells) {
        if (!query.isEmpty() && !cells.join(' ').contains(query, Qt::CaseInsensitive) &&
            !key.contains(query, Qt::CaseInsensitive)) return;
        const auto n = table->rowCount();
        table->insertRow(n);
        for (int i = 0; i < cells.size(); ++i) {
            auto *item = new QTableWidgetItem(cells[i]);
            item->setToolTip(Qt::convertFromPlainText(cells[i]));
            if (!i) item->setData(Qt::UserRole, key);
            table->setItem(n, i, item);
        }
        if (cells.first() == selection) table->setCurrentCell(n, 0);
    };
    if (valid && view == Flags) {
        for (auto it = probe.flags.cbegin(); it != probe.flags.cend(); ++it) {
            const auto key = flagKey(it.key());
            const bool gc = key == "gc";
            const auto id = "-XX:" + it.key();
            const bool selected = gc && launch.value(key) == "-XX:+" + it.key();
            const auto actual = gc && !selected ? id : key;
            const bool masked = blocked.contains(key) || blocked.contains(actual);
            const bool changed = overridden.contains(actual);
            if (modified->isChecked() && !masked && !changed) continue;
            const auto state = masked ? tr("已屏蔽") : changed ? tr("覆盖") :
                launch.contains(actual) ? tr("继承") : tr("默认");
            append(gc && (overridden.contains(id) || blocked.contains(id) || (!selected && !blocked.contains("gc"))) ? id : key,
                   {it.key(), it->type, it->value, launch.value(actual, "—"), state});
        }
    } else if (valid && view == Properties) {
        QMap<QString, QString> values;
        if (builtins->isChecked()) values = probe.properties;
        for (auto it = launch.cbegin(); it != launch.cend(); ++it)
            if (it.value().startsWith("-D")) values.insert(it.value().section('=', 0, 0).mid(2), valueOf(it.value()));
        for (const auto &key : std::as_const(blocked))
            if (key.startsWith("-D")) values.insert(key.mid(2), "—");
        for (auto it = values.cbegin(); it != values.cend(); ++it) {
            const auto key = "-D" + it.key();
            const bool system = it.key() == "java.library.path" || it.key() == "java.class.path" ||
                                it.key().startsWith("minecraft.launcher.");
            if (system && !internal->isChecked()) continue;
            if (modified->isChecked() && !blocked.contains(key) && !overridden.contains(key)) continue;
            append(system ? QString{} : key, {it.key(), it.value(), blocked.contains(key) ? tr("已屏蔽") :
                overridden.contains(key) ? tr("实例") : system ? tr("启动器") : launch.contains(key) ? tr("版本") : "JVM"});
        }
    } else if (valid && view == Deny) {
        const auto addMask = [&](const QString &key, bool own) {
            append(own ? key : QString{}, {key, key.startsWith("-D") ? tr("系统属性") : tr("JVM 参数"),
                                         own ? tr("实例") : tr("版本")});
        };
        for (const auto &key : std::as_const(blocked)) addMask(key, true);
        if (edited && edited->usingVersion) {
            const auto list = edited->usingVersion->jvmDenyList();
            for (const auto &key : list.argumentKeys()) addMask(key, false);
            for (const auto &coord : list.libraryCoordinates())
                append({}, {coord, tr("依赖库"), edited->usingVersion->spec.mmcPatchHash.isEmpty() ? tr("版本") : "MMC-Pack"});
        }
    }
    if (!sorted) table->sortByColumn(0, Qt::AscendingOrder);
    table->setSortingEnabled(true);
    table->setUpdatesEnabled(true);
}

void JvmArgumentsPage::editRow(View view, const QString &key) {
    if (!edited || !valid) return;
    const auto binding = edited->config;
    bool ok = false;
    if (view == Deny) {
        const auto id = QInputDialog::getText(this, tr("添加排除项"), tr("参数标识，如 -Xmx、gc、-Dexample、-XX:AlwaysPreTouch"),
            QLineEdit::Normal, {}, &ok).trimmed();
        if (!ok || !edited || edited->config != binding) return;
        if (id == "-Djava.class.path" || id == "-Djava.library.path" || id.startsWith("-Dminecraft.launcher.")) {
            feedback->setText(tr("启动器内部属性只读。"));
            return;
        }
        if (id == "gc" || id == "-Xmx" || id == "-Xms" || id == "-Xss" ||
            id.contains(QRegularExpression(R"(^(-D[\w.-]+|-XX:\w+)$)"))) {
            changeOption(id.startsWith("-XX:") ? flagKey(id.mid(4)) : id, {}, true);
        } else feedback->setText(tr("请输入有效的参数标识。"));
        return;
    }
    if (view == Properties) {
        const auto input = QInputDialog::getText(this, tr("系统属性"), key.isEmpty() ? tr("名称=值，可粘贴 -D 参数") : key.mid(2),
            QLineEdit::Normal, key.isEmpty() ? QString{} : launch.contains(key) || inherited.contains(key)
                ? valueOf(launch.value(key, inherited.value(key))) : probe.properties.value(key.mid(2)).section('\n', 0, 0), &ok);
        if (!ok || !edited || edited->config != binding) return;
        QString token = key.isEmpty() ? input : key + "=" + input;
        if (!token.startsWith("-D")) token.prepend("-D");
        const auto id = token.section('=', 0, 0);
        if (!token.contains('=') || id.size() < 3 || id.contains(QRegularExpression("\\s")) ||
            id == "-Djava.class.path" || id == "-Djava.library.path" || id.startsWith("-Dminecraft.launcher.")) {
            feedback->setText(tr("请输入有效的属性名和值，启动器内部属性只读。"));
            return;
        }
        changeOption(id, token);
        return;
    }
    const auto name = flags->item(flags->currentRow(), 0)->text();
    const auto flag = probe.flags.value(name);
    const auto path = probedPath;
    QString token;
    if (flag.type == "bool") {
        const auto current = launch.contains(key) ? valueOf(launch.value(key)) : flag.value;
        const auto choice = QInputDialog::getItem(this, name, tr("覆盖值"), {"true", "false"},
            current == "false" ? 1 : 0, false, &ok);
        token = (choice == "true" ? "-XX:+" : "-XX:-") + name;
    } else {
        auto prior = launch.contains(key) ? valueOf(launch.value(key)) : flag.value;
        if (key == "-Xss" && launch.value(key).startsWith("-Xss"))
            prior = QString::number(sizeBytes(launch.value(key)) / 1024);
        const auto value = QInputDialog::getText(this, name, key == "-Xss" ? "KiB" : flag.type, QLineEdit::Normal,
            prior, &ok);
        if (!ok) return;
        const bool number = flag.type != "ccstr" && flag.type != "ccstrlist";
        const bool unsignedType = flag.type.startsWith('u') || flag.type == "size_t";
        const bool numeric = flag.type == "double" ? value.contains(QRegularExpression(R"(^-?\d+(?:\.\d+)?$)")) :
            value.contains(QRegularExpression(R"(^-?\d+[kKmMgGtT]?$)"));
        if ((number && (!numeric || (unsignedType && value.startsWith('-')))) ||
            (key == "-Xss" && !value.toUInt()) ||
            ((key == "-Xms" || key == "-Xmx") && !sizeBytes(key + value))) {
            feedback->setText(tr("参数值与类型不符。"));
            return;
        }
        token = key == "-Xms" || key == "-Xmx" ? key + value :
                key == "-Xss" ? key + value + "K" : "-XX:" + name + "=" + value;
    }
    if (ok && edited && edited->config == binding && path == probedPath)
        changeOption(collectorOption(token) ? "gc" : key, token);
}
