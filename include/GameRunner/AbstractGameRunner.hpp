#pragma once

#include "AppContext/AppContext.hpp"
#include "GameInstance/dotMinecraft.hpp"
#include "GameInstance/instance.hpp"
#include "GameInstance/version.hpp"
#include <QObject>
#include <qobject.h>
#include <qtmetamacros.h>
#include <qvariant.h>
class QProcess;
class AbstractGameRunner:public QObject{
    Q_OBJECT
    public:
    AppContext& appContext;
    DotMinecraft& dotMinecraft;
    Instance& instance;
    // 三个引用对象必须比 runner 存活更久；在所属 Qt 线程调用。
    AbstractGameRunner(AppContext&,DotMinecraft&,Instance&,QObject* = nullptr);
    virtual void launch()=0;
    virtual void terminate()=0;
    virtual ~AbstractGameRunner()=default;
protected:
    void configureGameProcess(QProcess &process, const QDir &workingDirectory) const;
signals:
// 报告游戏宿主 PID。同进程 JNI 在启动工作线程后报告自身 PID，构建编译器不算游戏进程。
void processStarted(qint64 pid);
void sendLog(const QByteArray);
void streamFinished(int exitCode);
};
