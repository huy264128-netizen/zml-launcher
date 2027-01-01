#pragma once

class QCoreApplication;
class DownloadManager;
class MinecraftAuthSession;

// 公开的实例启动入口。--jni-worker 仍只接收启动器生成的二进制启动计划。
namespace JniHostCli {
bool requested(int argc, char **argv);
int run(QCoreApplication &app, DownloadManager &downloads, MinecraftAuthSession &auth);
}
