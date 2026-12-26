#pragma once
#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <memory>
#include <vector>

// 与实例移动、安装、运行、同步和安全回收使用同一组互斥文件，GUI 线程不等待。
class InstanceWriteLocks {
public:
    bool acquire(const QDir &root, const QString &name = QStringLiteral(".instance-create.lock")) {
        const QFileInfo base(root.absolutePath()), folder(root.filePath("zml"));
        const QFileInfo file(root.filePath("zml/" + name));
        if (!base.isDir() || base.isSymLink() || base.isJunction() ||
            folder.isSymLink() || folder.isJunction() || !root.mkpath("zml") ||
            file.isSymLink() || file.isJunction() || (file.exists() && !file.isFile())) return false;
        auto lock = std::make_unique<QLockFile>(file.absoluteFilePath());
        lock->setStaleLockTime(0);
        if (!lock->tryLock(0)) return false;
        locks.push_back(std::move(lock));
        return true;
    }

private:
    std::vector<std::unique_ptr<QLockFile>> locks;
};
