#include "GameRunner/AbstractGameRunner.hpp"
#include "PrimeRun_p.hpp"
#include <QProcess>

AbstractGameRunner::AbstractGameRunner(AppContext &context, DotMinecraft &directory,
                                     Instance &gameInstance, QObject *parent)
    : QObject(parent), appContext(context), dotMinecraft(directory),
      instance(gameInstance) {}

void AbstractGameRunner::configureGameProcess(QProcess &process, const QDir &workingDirectory) const {
    process.setWorkingDirectory(workingDirectory.absolutePath());
#ifdef Q_OS_LINUX
    // 直接应用 prime-run 的环境，避免包装脚本改变监控和终止操作使用的 PID。
    if (instance.usePrimeRun) {
        auto env = QProcessEnvironment::systemEnvironment();
        zml::applyPrimeEnvironment([&](const char *name, const char *value) { env.insert(name, value); });
        process.setProcessEnvironment(env);
    }
#endif
}
