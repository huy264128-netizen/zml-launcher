#include "Gui/JvmArgumentsPage.hpp"
#include "CardGlass_p.hpp"
#include "AppContext/JvmScanner.hpp"
#include "LauncherSpacing_p.hpp"
#include "JvmEditor_p.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QFontDatabase>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <stdexcept>

using namespace JvmEditor;

JvmArgumentsPage::JvmArgumentsPage(QWidget *parent) : QWidget(parent) {
    setObjectName("jvmArgumentsPage");
    new zml::render::CardGlass(this, 10);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(LauncherSpacing::dialog);
    auto *header = new QHBoxLayout;
    heading = new QLabel(tr("请选择实例"), this);
    heading->setTextFormat(Qt::PlainText);
    heading->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    header->addWidget(heading, 1);
    runtime = new QLabel(this);
    runtime->setTextFormat(Qt::PlainText);
    header->addWidget(runtime);
    auto *refresh = new QToolButton(this);
    refresh->setText(tr("刷新"));
    refresh->setToolTip(tr("重新读取所选 Java 的参数与系统属性"));
    header->addWidget(refresh);
    connect(refresh, &QToolButton::clicked, this, [this] { probeJava(true); });
    layout->addLayout(header);
    auto *tabs = new QTabBar(this);
    tabs->setObjectName("jvmViews");
    tabs->setDocumentMode(true);
    tabs->setUsesScrollButtons(true);
    for (const auto &title : {tr("常用设置"), tr("全部参数"), tr("系统属性"), tr("排除列表"), tr("原始参数")})
        tabs->addTab(title);
    layout->addWidget(tabs);
    auto *filters = new QWidget(this);
    auto *bar = new QHBoxLayout(filters);
    bar->setContentsMargins(0, 0, 0, 0);
    search = new QLineEdit(filters);
    search->setObjectName("jvmSearch");
    search->setPlaceholderText(tr("搜索参数名、属性或说明"));
    search->setClearButtonEnabled(true);
    modified = new QCheckBox(tr("仅已修改"), filters);
    bar->addWidget(search, 1);
    bar->addWidget(modified);
    layout->addWidget(filters);
    views = new QStackedWidget(this);
    layout->addWidget(views, 1);
    views->addWidget(commonView());
    views->addWidget(tableView(Flags, flags));
    views->addWidget(tableView(Properties, properties));
    views->addWidget(tableView(Deny, deny));
    auto *editor = new QWidget(views);
    auto *content = new QVBoxLayout(editor);
    content->setContentsMargins(0, 0, 0, 0);
    auto *hint = new QLabel(tr("实例覆盖参数 · 每行一个参数，独立的值另起一行。路径中的空格可保留。"), editor);
    hint->setWordWrap(true);
    content->addWidget(hint);
    raw = new QPlainTextEdit(editor);
    raw->setAccessibleName(tr("自定义 JVM 参数"));
    raw->setObjectName("jvmArgumentText");
    raw->setPlaceholderText("-Xmx4096M\n-Dexample=My Game\n--add-opens\njava.base/java.lang=ALL-UNNAMED");
    raw->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    raw->setLineWrapMode(QPlainTextEdit::NoWrap);
    raw->setTabChangesFocus(true);
    content->addWidget(raw, 1);
    views->addWidget(editor);
    connect(tabs, &QTabBar::currentChanged, this, [this, filters](int index) {
        views->setCurrentIndex(index);
        filters->setVisible(index != Raw);
        modified->setVisible(index != Deny);
        refreshView();
    });
    connect(search, &QLineEdit::textChanged, this, &JvmArgumentsPage::refreshView);
    connect(modified, &QCheckBox::toggled, this, &JvmArgumentsPage::refreshView);
    feedback = new QLabel(this);
    feedback->setTextFormat(Qt::PlainText);
    feedback->setWordWrap(true);
    feedback->setObjectName("jvmFeedback");
    layout->addWidget(feedback);
    previewButton = new QToolButton(this);
    previewButton->setCheckable(true);
    previewButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    previewButton->setArrowType(Qt::RightArrow);
    layout->addWidget(previewButton, 0, Qt::AlignLeft);
    preview = new QPlainTextEdit(this);
    preview->setObjectName("jvmPreview");
    preview->setReadOnly(true);
    preview->setMaximumHeight(120);
    preview->hide();
    layout->addWidget(preview);
    connect(previewButton, &QToolButton::toggled, this, [this](bool show) {
        preview->setVisible(show);
        previewButton->setArrowType(show ? Qt::DownArrow : Qt::RightArrow);
    });
    auto *buttons = new QHBoxLayout;
    auto *reset = new QPushButton(tr("全部恢复默认"), this);
    auto *cancel = new QPushButton(tr("撤销修改"), this);
    apply = new QPushButton(tr("保存 JVM 参数"), this);
    apply->setObjectName("saveJvmArguments");
    buttons->addWidget(reset);
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(apply);
    layout->addLayout(buttons);
    connect(reset, &QPushButton::clicked, this, [this] { restore({}); });
    connect(cancel, &QPushButton::clicked, this, [this] { restore(original); });
    connect(apply, &QPushButton::clicked, this, &JvmArgumentsPage::save);
    connect(raw, &QPlainTextEdit::textChanged, this, [this] {
        linked->setChecked(false);
        validate();
    });
}

void JvmArgumentsPage::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    probeJava();
}

void JvmArgumentsPage::probeJava(bool force) {
    QString path;
    if (edited) {
        path = javaSelection ? javaSelection() : edited->selectedJvm;
        if (path.isEmpty() && edited->usingVersion) {
            if (const auto best = edited->appContext.get().findCompatibleJvm(edited->usingVersion->javaRequirement()))
                path = best->path.absolutePath();
        }
    }
    if (!force && !path.isEmpty() && probedPath == path) return;
    if (process) {
        process->disconnect(this);
        process->kill();
        process.clear();
    }
    probe = {};
    probedPath = path;
    runtime->setText(tr("未匹配到 Java"));
    runtime->setToolTip(Qt::convertFromPlainText(path));
    validate();
    if (!QDir::isAbsolutePath(path)) return;
    QDir home(path);
    if (QFileInfo(path).isFile()) {
        home = QFileInfo(path).absoluteDir();
        if (home.dirName().compare("bin", Qt::CaseInsensitive) != 0 || !home.cdUp()) return;
    }
    const auto java = JvmScanner::inspect(home);
    if (!java) return;
    // 只执行所选 JDK 的 java，不把实例参数、代理或环境中的 JVM 选项用于探测。
    const auto executable = java->path.filePath(
#ifdef Q_OS_WIN
        "bin/java.exe"
#else
        "bin/java"
#endif
    );
    // 页面销毁时，子控件可能先于 QProcess 析构。让探测进程自行异步收尾。
    auto *job = new QProcess(QCoreApplication::instance());
    connect(this, &QObject::destroyed, job, &QProcess::kill);
    connect(job, &QProcess::finished, job, &QObject::deleteLater);
    connect(job, &QProcess::errorOccurred, job, [job](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) job->deleteLater();
    });
    process = job;
    auto env = QProcessEnvironment::systemEnvironment();
    for (const auto *key : {"JAVA_TOOL_OPTIONS", "JDK_JAVA_OPTIONS", "_JAVA_OPTIONS", "CLASSPATH"})
        env.remove(key);
    job->setProcessEnvironment(env);
    job->setWorkingDirectory(java->path.absolutePath());
    runtime->setText(tr("读取 Java 参数中…"));
    const auto finish = [this, job](bool ok) {
        if (process != job) return;
        process.clear();
        if (ok) probe = JvmProbe::parse(job->readAllStandardOutput() + '\n' + job->readAllStandardError());
        runtime->setText(probe.flags.isEmpty() ? tr("无法读取 JVM 参数") :
            tr("Java %1 · %2 项").arg(probe.properties.value("java.version")).arg(probe.flags.size()));
        validate();
    };
    connect(job, &QProcess::finished, this, [finish](int code, QProcess::ExitStatus status) {
        finish(status == QProcess::NormalExit && code == 0);
    });
    connect(job, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finish(false);
    });
    QTimer::singleShot(8000, job, [job] { job->kill(); });
    job->start(executable, {"-XX:+PrintFlagsFinal", "-XshowSettings:properties", "-version"});
}

void JvmArgumentsPage::setInstance(const Instance *source) {
    if (!source && !edited) return;
    if (source && edited && edited->config == source->config &&
        edited->usingVersion == source->usingVersion && edited->jvmArguments == source->jvmArguments) return;
    if (edited) {
        Draft current{raw->toPlainText(), blocked};
        if (current != original) drafts.insert(edited->config, current);
        else drafts.remove(edited->config);
    }
    linked->setChecked(false);
    edited.reset();
    inherited.clear();
    original = {};
    if (!source) {
        restore({});
        probeJava();
        return;
    }
    edited = *source;
    if (source->usingVersion) {
        if (const auto args = source->usingVersion->mergedJvmArguments({})) {
            for (const auto &arg : parseJvmArgList(*args)) {
                inherited.insert(keyFor(arg), arg.argContent.first());
            }
        }
    }
    QStringList tokens;
    for (const auto &group : source->jvmArguments) {
        tokens.append(group.arguments);
        if (!group.blocked.isEmpty()) original.blocked.insert(group.blocked);
    }
    original.text = tokens.join('\n');
    restore(drafts.value(source->config, original));
    if (isVisible()) probeJava();
}

void JvmArgumentsPage::restore(const Draft &draft) {
    linked->setChecked(false);
    blocked = draft.blocked;
    const QSignalBlocker guard(raw);
    raw->setPlainText(draft.text);
    validate();
}

void JvmArgumentsPage::changeOption(const QString &key, const QString &value, bool suppress) {
    if (!valid || !edited) return;
    QStringList lines;
    const bool pair = linked->isChecked() && (key == "-Xmx" || key == "-Xms");
    for (const auto &option : parseJvmArgList(raw->toPlainText().split('\n', Qt::SkipEmptyParts))) {
        const auto id = keyFor(option);
        if (id == key || (pair && (id == "-Xmx" || id == "-Xms"))) continue;
        if (key == "gc" && !value.isEmpty() && id == "-XX:" + value.mid(5)) continue;
        lines.append(option.argContent);
    }
    const auto set = [&](const QString &id, const QString &token) {
        if (suppress) blocked.insert(id);
        else blocked.remove(id);
        if (!token.isEmpty()) lines.prepend(token);
    };
    if (pair && (suppress || value.isEmpty())) linked->setChecked(false);
    if (pair && linked->isChecked()) {
        const QString opposite = key == "-Xms" ? "-Xmx" : "-Xms";
        set(opposite, value.isEmpty() ? QString{} : opposite + valueOf(value));
    }
    set(key, value);
    const QSignalBlocker guard(raw);
    raw->selectAll();
    raw->insertPlainText(lines.join('\n'));
    validate();
}

void JvmArgumentsPage::validate() {
    valid = false;
    overridden.clear();
    launch.clear();
    preview->clear();
    previewButton->setText(tr("启动参数预览"));
    views->widget(Common)->setEnabled(false);
    for (const auto &row : std::as_const(rows)) row.hint->clear();
    feedback->clear();
    heading->setText(!edited ? tr("请选择实例") :
        tr("%1 · JVM 参数").arg(edited->name()) +
        (Draft{raw->toPlainText(), blocked} == original ? QString{} : tr("  ·  未保存")));
    heading->setToolTip(Qt::convertFromPlainText(heading->text()));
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
            if (option.identity == "-Xms" || option.identity == "-Xmx") {
                auto &bytes = option.identity == "-Xms" ? initial : limit;
                if (bytes || !(bytes = sizeBytes(token))) {
                    feedback->setText(tr("内存参数不能重复，大小须为正整数，例如 -Xmx4096M。"));
                    return;
                }
            }
            if (collectorOption(token)) {
                if (!gc.isEmpty()) {
                    feedback->setText(tr("只能选择一种垃圾回收器。"));
                    return;
                }
                gc = token;
            }
            overridden.insert(keyFor(option), token);
            entries.append(JvmArgConfig{option.argContent});
            effective.addArg(option);
        }
    } catch (const std::invalid_argument &) {
        feedback->setText(tr("最后一个选项缺少值，请在下一行补全。"));
        return;
    }
    if (effective.toArgs().size() != lines.size()) {
        feedback->setText(tr("存在重复或互斥的 JVM 参数，请检查后再保存。"));
        return;
    }
    for (auto it = overridden.cbegin(); it != overridden.cend(); ++it) blocked.remove(it.key());
    auto masks = blocked.values();
    masks.sort();
    for (const auto &key : std::as_const(masks)) {
        effective.blockInherited(key);
        entries.append(JvmArgConfig{{}, key});
    }
    valid = true;
    views->widget(Common)->setEnabled(true);
    auto tokens = effective.toArgs();
    const auto version = edited ? edited->usingVersion : nullptr;
    if (version) {
        auto result = version->mergedJvmArguments(effective);
        if (!result) feedback->setText(result.error().message);
        else tokens = *result;
    }
    for (const auto &arg : parseJvmArgList(tokens))
        launch.insert(keyFor(arg), arg.argContent.first());
    preview->setPlainText(tokens.join('\n'));
    previewButton->setText((version && feedback->text().isEmpty()
        ? tr("启动参数预览 · %1 项覆盖 · %2 项屏蔽") : tr("仅实例参数 · %1 项覆盖 · %2 项屏蔽"))
        .arg(overridden.size()).arg(blocked.size()));
    if (views->currentIndex() != Common) refreshCommon();
    refreshView();
    if (!edited) return;
    initial = sizeBytes(launch.value("-Xms"));
    limit = sizeBytes(launch.value("-Xmx"));
    if (limit && initial > limit) {
        feedback->setText(tr("初始堆内存不能大于最大堆内存，请检查继承值和覆盖值。"));
        return;
    }
    apply->setEnabled(true);
}

void JvmArgumentsPage::save() {
    if (!edited || !apply->isEnabled()) return;
    if (auto saved = commit(*edited, entries); !saved) {
        feedback->setText(tr("无法保存 JVM 参数。%1").arg(saved.error()));
        return;
    }
    drafts.remove(edited->config);
    original = {raw->toPlainText(), blocked};
    validate();
    feedback->setText(tr("已保存 %1 的 JVM 参数。").arg(edited->name()));
}
