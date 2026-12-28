#include "Gui/LaunchDiagnosticsDialog.hpp"
#include "LauncherSpacing_p.hpp"
#include "AppContext/JvmScanner.hpp"
#include "GameInstance/LaunchMode.hpp"
#include "InstallVersion/GameInstaller.hpp"
#include <QFileInfo>
#include <QFutureWatcher>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <stdexcept>

namespace {
QStringList suggestions(const QString &log) {
    QStringList advice;
    const auto has = [&](const char *pattern) { return log.contains(QLatin1StringView(pattern), Qt::CaseInsensitive); };
    if (has("OutOfMemoryError") || has("GC overhead limit exceeded"))
        advice << QObject::tr("检测到内存耗尽。检查 JVM 参数的最大堆内存，减少高占用模组或资源包。");
    if (has("Could not reserve enough space") || has("Invalid maximum heap size"))
        advice << QObject::tr("JVM 无法分配内存。调低最大堆内存，并检查 Java 架构和系统可用内存。");
    if (has("UnsupportedClassVersionError") || has("more recent version of the Java Runtime"))
        advice << QObject::tr("存在需要更高 Java 版本的类。检查游戏、加载器和模组各自的 Java 要求。");
    if (has("Unrecognized VM option") || has("Unrecognized option:") || has("Multiple garbage collectors selected"))
        advice << QObject::tr("JVM 选项不兼容。检查手动参数、垃圾收集器和所选 Java 的版本。");
    if (has("UnsatisfiedLinkError") || has("failed to load a library"))
        advice << QObject::tr("本地库加载失败。检查 Java 和系统架构是否一致，再校验平台依赖。");
    if (has("ClassNotFoundException") || has("NoClassDefFoundError") || has("Could not find or load main class"))
        advice << QObject::tr("缺少 Java 类。先校验版本文件，再核对加载器和模组前置依赖。");
    if (has("Incompatible mods found") || has("ModResolutionException") || has("ModLoadingException") ||
        has("Mixin apply failed") || has("MixinTransformerError"))
        advice << QObject::tr("可能存在模组冲突。核对加载器、游戏版本和前置依赖，检查最近更改的模组。");
    if (has("GLFW error") || has("Failed to initialize GLFW") || has("Pixel format not accelerated"))
        advice << QObject::tr("图形初始化异常。检查显卡驱动和 OpenGL 支持，暂时关闭着色器再试。");
    if (has("Invalid session") || has("Failed to verify username"))
        advice << QObject::tr("请在「设置 → 游戏账号」中刷新登录，并检查系统时间。");
    return advice;
}

QString describeJava(const AppContext &context, const Version &version, const LaunchDiagnosticsDialog::Input &input) {
    const auto mode = LaunchModes::parse(input.mode);
    if (!mode) return QObject::tr("请选择有效的运行方式。");
    const int required = std::max(8, version.requiredJavaMajorVersion());
    if (input.useGraalVM)
        return QObject::tr("已开启 GraalVM。启动时会检查已编译的游戏。编译时需要 GraalVM（Java %1+）和 Native Image 工具。").arg(required);
    std::optional<jvmInfo> selected;
    if (input.javaHome.isEmpty()) {
        selected = context.findCompatibleJvm(required);
    } else {
        const auto file = QFileInfo(input.javaHome);
        QDir home(input.javaHome);
        if (file.isFile()) {
            home = QFileInfo(file.canonicalFilePath()).dir();
            if (home.dirName().compare("bin", Qt::CaseInsensitive) == 0) home.cdUp();
        }
        selected = JvmScanner::inspect(home);
        if (selected) selected = JvmScanner::selectBest({*selected}, required, context.cpuArch);
    }
    if (!selected)
        return QObject::tr("未找到 Java %1 或更高版本（%2）。请检查路径，或在「设置 → Java 运行时」中安装。")
            .arg(required).arg(context.cpuArch);
    const auto arch = JvmScanner::readOsArch(selected->path);
    return QObject::tr("%1 · %2 · 需要 Java %3 或更高版本\n%4")
        .arg(selected->version, arch.isEmpty() ? QObject::tr("架构未知") : arch,
             QString::number(required), selected->path.absolutePath());
}
}

LaunchDiagnosticsDialog::LaunchDiagnosticsDialog(const AppContext &context, QWidget *parent)
    : QWidget(parent), context(context) {
    setObjectName("launchDiagnosticsPage");
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(LauncherSpacing::card);
    auto *hint = new QLabel(tr("文件校验只检查游戏客户端、依赖库和资源，跳过存档和个人模组。日志仅在本机分析。"), this);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    report = new QPlainTextEdit(this);
    report->setObjectName("diagnosticReport");
    report->setReadOnly(true);
    layout->addWidget(report, 1);
    auto *buttons = new QHBoxLayout;
    layout->addLayout(buttons);
    check = new QPushButton(tr("校验版本文件"), this);
    check->setObjectName("checkVersionFiles");
    buttons->addWidget(check);
    repair = new QPushButton(tr("修复游戏文件…"), this);
    repair->setObjectName("repairVersionFiles");
    repair->setEnabled(false);
    buttons->addWidget(repair);
    buttons->addStretch();
    auto *refresh = new QPushButton(tr("刷新诊断"), this);
    refresh->setObjectName("refreshDiagnostics");
    buttons->addWidget(refresh);
    connect(refresh, &QPushButton::clicked, this, &LaunchDiagnosticsDialog::refreshRequested);
    connect(check, &QPushButton::clicked, this, &LaunchDiagnosticsDialog::inspect);
    connect(repair, &QPushButton::clicked, this, [this] {
        if (!version) return;
        QMessageBox question(QMessageBox::Question, tr("确认修复"),
            tr("将按本地版本清单重新下载缺失或损坏的游戏文件，包括其他实例可能共用的依赖库和资源。手动修改过的文件可能被覆盖。请确认版本来源可信并已备份。继续修复吗？"),
            QMessageBox::Yes | QMessageBox::No, this);
        question.button(QMessageBox::Yes)->setText(tr("下载并修复"));
        question.button(QMessageBox::No)->setText(tr("取消"));
        question.setDefaultButton(QMessageBox::No);
        if (question.exec() == QMessageBox::Yes) {
            emit repairRequested(version);
        }
    });
    check->setEnabled(false);
}

LaunchDiagnosticsDialog::~LaunchDiagnosticsDialog() { *cancelled = true; }

void LaunchDiagnosticsDialog::setReport(const Instance *instance, const Input &input) {
    *cancelled = true;
    cancelled = std::make_shared<std::atomic_bool>(false);
    ++generation;
    root = QDir();
    version.reset();
    repair->setEnabled(false);

    QStringList lines;
    if (!instance) lines << tr("请先在首页双击选择实例。");
    else {
        root = instance->minecraftDirectory;
        version = instance->usingVersion;
        lines << tr("实例    %1").arg(instance->name()) << tr("运行目录    %1").arg(instance->directory.absolutePath());
        if (version) {
            lines << tr("游戏    %1 · %2").arg(version->spec.minecraftVersion, version->id())
                  << tr("Java    %1").arg(describeJava(context, *version, input));
        } else if (instance->versionError)
            lines << tr("无法读取游戏版本。请检查下方的版本文件及其依赖的基础版本。\n%1").arg(instance->versionError->path);
        else lines << tr("尚未安装游戏版本，启动时会自动安装。");
        try {
            lines << tr("JVM 参数    %1 个自定义参数组").arg(locale().toString(instance->getJvmArgs().toArgs().size()));
        } catch (const std::invalid_argument &) {
            lines << tr("JVM 参数缺少值，请在启动设置中修改。");
        }
    }
    lines << tr("运行方式    %1").arg(input.modeLabel) << tr("微软账号    %1").arg(input.accountState);
    if (input.exitCode) lines << tr("上次游戏退出码    %1").arg(*input.exitCode);
    const auto advice = suggestions(input.recentLog);
    if (!advice.isEmpty()) lines << "" << tr("根据最近的日志，建议检查以下问题") << advice;
    else if (input.exitCode && *input.exitCode != 0)
        lines << "" << tr("未找到明确原因。请查看首页的错误提示和「游戏日志」中的第一条异常。");
    if (input.busy) lines << "" << tr("请等当前任务结束后再校验文件。");
    summary = lines.join('\n');
    report->setPlainText(summary);
    check->setEnabled(version && !input.busy);
}

void LaunchDiagnosticsDialog::inspect() {
    if (!version) return;
    check->setEnabled(false);
    repair->setEnabled(false);
    report->setPlainText(summary + tr("\n\n正在校验客户端、依赖和资源…"));
    using Result = std::expected<InstallationCheck, QString>;
    const auto token = generation;
    auto *watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, token] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (token != generation) return;
        check->setEnabled(true);
        QStringList lines;
        if (!result) lines << tr("校验失败。%1").arg(result.error());
        else if (!result->invalid) lines << tr("已检查 %1 个文件，未发现缺失或损坏。").arg(locale().toString(result->total));
        else {
            lines << tr("已检查 %1 个文件，其中 %2 个缺失或校验失败。")
                         .arg(locale().toString(result->total), locale().toString(result->invalid))
                  << result->examples;
            if (result->invalid > result->examples.size()) lines << tr("仅列出前 %1 项。").arg(result->examples.size());
            if (result->assetIndexMissing) lines << tr("资源索引不可用。修复时会先下载索引，再检查游戏资源。");
            if (result->localClientMismatch)
                lines << tr("本地客户端 JAR 与清单不符，可能经过自定义修改。修复会保留该文件，请自行核对版本来源和备份。");
            if (result->unavailable)
                lines << tr("其中 %1 个文件没有可用的下载地址，请恢复本地文件或重新安装加载器。").arg(locale().toString(result->unavailable));
            else repair->setEnabled(result->repairCandidates() > 0);
        }
        report->setPlainText(lines.join('\n') + "\n\n" + summary);
    });
    watcher->setFuture(QtConcurrent::run([root = root, snapshot = version, cancel = cancelled] {
        return GameInstaller::checkInstallation(root, *snapshot, cancel);
    }));
}
