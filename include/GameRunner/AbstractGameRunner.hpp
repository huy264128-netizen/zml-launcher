#pragma once

#include "AppContext/AppContext.hpp"
#include "GameInstance/dotMinecraft.hpp"
#include "GameInstance/instance.hpp"
#include "GameInstance/version.hpp"
#include <QObject>
#include <qobject.h>
#include <qtmetamacros.h>
#include <qvariant.h>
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
signals:
// 仅在操作系统确认子进程已启动时发送，构建编译器不算游戏进程。
void processStarted(qint64 pid);
void sendLog(const QByteArray);
void streamFinished(int exitCode);
};
