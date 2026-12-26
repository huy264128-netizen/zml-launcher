#include "GameInstance/InstanceOperations.hpp"
#include <QCoreApplication>
#include <QFile>
#include <QLockFile>
#include <cstdio>
#ifdef Q_OS_WIN
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#endif

// 在独立进程中持有与启动器或游戏相同的锁。父进程关闭管道即释放。
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    // 两个进程都预览完成后，父进程再同时放行。只接受本测试的临时游戏目录。
    if (args.size() == 4 && args[1] == "race") {
        const QDir root(args.at(2));
        if (!root.dirName().startsWith("zml-move-race-") ||
            root.canonicalPath() != QDir(QDir::temp().canonicalPath()).filePath(root.dirName())) return 7;
        auto plan = zml::instances::previewRename(QDir(root.filePath("instances/Old")), args.at(3));
        if (!plan) return 8;
        std::puts("ready");
        std::fflush(stdout);
        if (std::getchar() != 'g') return 9;
        const auto result = zml::instances::apply(*plan, zml::instances::Confirmation::Proceed);
        std::puts(result ? "won" : "blocked");
        return 0;
    }
    if (args.size() != 3) return 2;
    QFile file(args[2]);
    QLockFile lock(args[2]);
    if (args[1] == "world") {
        if (!file.open(QFile::ReadWrite | QFile::ExistingOnly)) return 3;
#ifdef Q_OS_WIN
        OVERLAPPED offset{};
        auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(file.handle()));
        if (!LockFileEx(handle, LOCKFILE_FAIL_IMMEDIATELY | LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &offset)) return 4;
#else
        struct flock request{};
        request.l_type = F_WRLCK;
        request.l_whence = SEEK_SET;
        if (::fcntl(file.handle(), F_SETLK, &request) != 0) return 4;
#endif
    } else if (args[1] == "launcher") {
        lock.setStaleLockTime(0);
        if (!lock.tryLock()) return 5;
    } else {
        return 6;
    }
    std::puts("ready");
    std::fflush(stdout);
    (void)std::getchar();
    return 0;
}
