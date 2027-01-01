#pragma once

#include <QClipboard>
#include <QGuiApplication>
#ifdef Q_OS_LINUX
#include <QProcess>
#include <QStandardPaths>
#endif

namespace zml {
// 在 GUI 线程调用，按原文复制纯文本。Wayland 下优先让 wl-copy 在应用退出后继续提供内容。
inline void copyTextToClipboard(const QString &text) {
#ifdef Q_OS_LINUX
    // 通过标准输入传递 UTF-8 文本，避免在进程参数中暴露内容。
    if (QGuiApplication::platformName().startsWith("wayland")) {
        const auto path = QStandardPaths::findExecutable("wl-copy");
        if (!path.isEmpty()) {
            QProcess copy;
            copy.setStandardOutputFile(QProcess::nullDevice());
            copy.setStandardErrorFile(QProcess::nullDevice());
            copy.start(path, {"--type", "text/plain;charset=utf-8"});
            const auto bytes = text.toUtf8();
            const auto written = copy.write(bytes);
            copy.closeWriteChannel();
            if (copy.waitForFinished(500) && written == bytes.size() && !copy.bytesToWrite()
                && copy.exitStatus() == QProcess::NormalExit && copy.exitCode() == 0)
                return;
            if (copy.state() != QProcess::NotRunning) {
                copy.kill();
                copy.waitForFinished(100);
            }
        }
    }
#endif
    QGuiApplication::clipboard()->setText(text);
}
}
