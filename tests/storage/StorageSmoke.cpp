// 不带 Qt Test 的静态 Windows SDK 也能验证实际文件身份、硬链接、锁与清理。
#include "File/HardLink.hpp"
#include "Storage/StorageAudit.hpp"
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QLockFile>
#include <QTemporaryDir>
#include <cstdio>

using namespace zml::storage;
#define VERIFY(expression)                                                                                   \
  do {                                                                                                       \
    if (!(expression)) {                                                                                     \
      qCritical() << "storage smoke failed" << __LINE__ << #expression;                                      \
      return 1;                                                                                              \
    }                                                                                                        \
  } while (false)

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  QTemporaryDir tmp;
  VERIFY(tmp.isValid());
  const auto root = tmp.filePath("root");
  VERIFY(QDir().mkpath(root + "/zml"));
  VERIFY(QDir().mkpath(root + "/.modlib"));
  const auto path = root + "/.modlib/modrinth--" + QString(64, 'a') + "--test.jar";
  const auto other = tmp.filePath("other.jar");
  QFile file(path);
  VERIFY(file.open(QIODevice::NewOnly | QIODevice::WriteOnly));
  VERIFY(file.write(QByteArray(16384, 'z')) == 16384);
  file.close();
  Request request;
  request.roots << root;
  const QSet<Kind> selected{Kind::ModLibrary};
  auto plan = preview(request);
  if (!plan)
    qCritical() << plan.error();
  VERIFY(plan);
  if (!plan->report().warnings.isEmpty())
    qCritical() << plan->report().warnings;
  VERIFY(plan->report().total.logicalBytes == 16384);
  VERIFY(plan->report().total.allocatedBytes > 0);
  VERIFY(plan->report().estimate(selected).items == 1);
  VERIFY(!reclaim(*plan, selected, Confirmation::Cancel));
#ifdef Q_OS_WIN
  // Windows 默认大小写不敏感，目录别名不能被当成没有实例。
  VERIFY(QDir().mkpath(root + "/Instances/ambiguous"));
  if (QFileInfo::exists(root + "/instances")) {
    const auto ambiguous = preview(request);
    VERIFY(ambiguous && !ambiguous->report().warnings.isEmpty());
    VERIFY(ambiguous->report().estimate(selected).items == 0);
  }
  VERIFY(QDir().rmdir(root + "/Instances/ambiguous"));
  VERIFY(QDir().rmdir(root + "/Instances"));
#endif
  QLockFile lock(root + "/zml/install.lock");
  VERIFY(lock.tryLock(0));
  VERIFY(!reclaim(*plan, selected, Confirmation::DeletePermanently));
  lock.unlock();
  VERIFY(createHardLink(QFileInfo(path).filesystemFilePath(), QFileInfo(other).filesystemFilePath()));
  VERIFY(!reclaim(*plan, selected, Confirmation::DeletePermanently));
  auto busy = preview(request);
  VERIFY(busy && busy->report().estimate(selected).items == 0);
  VERIFY(QFile::remove(other));
  plan = preview(request);
  VERIFY(plan);
  const auto done = reclaim(*plan, selected, Confirmation::DeletePermanently);
  if (!done)
    qCritical() << done.error();
  VERIFY(done && done->items == 1 && done->files == 1 && !QFileInfo::exists(path));
  std::puts("storage smoke passed");
  return 0;
}
