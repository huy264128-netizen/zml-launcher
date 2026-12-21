#include "ModLibrary/ModLibrary.hpp"
#include "File/HardLink.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QFile>
#include <QStorageInfo>
#include <QTemporaryDir>

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      qCritical() << "Check failed at line" << __LINE__ << #condition;         \
      return 1;                                                                \
    }                                                                          \
  } while (false)

static bool writeFile(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  return file.open(QFile::WriteOnly) && file.write(bytes) == bytes.size() &&
         file.flush();
}

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  QTemporaryDir root;
  CHECK(root.isValid());
  const QDir library(root.filePath(".modlib"));
  const QDir first(root.filePath("instances/a/mods"));
  const QDir second(root.filePath("versions/b/mods"));
  CHECK(QDir(root.path()).mkpath("instances/a"));
  CHECK(QDir(root.path()).mkpath("versions/b"));
  ModHashIndex index;
  const QStringList instances{root.filePath("instances/a"),
                              root.filePath("versions/b")};
  index.initialize(QDir(root.path()), instances);
  const ModLibrary mods(QDir(root.path()), index);
  const ModRef ref{"test-source", "sample", "v1"};
  const QString input = root.filePath("download");
  const QByteArray contents = "sample data";
  CHECK(writeFile(input, contents));
  ModFile file;
  file.fileName = QStringLiteral("样例-1.jar");
  file.urls = {QUrl("https://example.org/files/1.jar?signature=first")};
  file.size = contents.size();
  file.hashes.insert(
      "sha512",
      QCryptographicHash::hash(contents, QCryptographicHash::Sha512).toHex());
  const QString hash = file.hashes.value("sha512");
  const QString a = first.filePath(file.fileName);
  const QString b = second.filePath(file.fileName);
  auto miss = mods.install(ref, file, first);
  CHECK(miss && miss->status == ModLibrary::Status::NeedsDownload);
  const QString key = miss->entryName;
  const QString stored = library.filePath(key);
  CHECK(key.startsWith("test-source--") && key.endsWith(file.fileName));
  CHECK(!key.contains("signature"));
  CHECK(!QFile::exists(stored) && !QFile::exists(a));

  auto bad = file;
  bad.hashes["sha512"] = "ff";
  CHECK(!mods.install(ref, bad, first, input));
  CHECK(!QFile::exists(stored) && !QFile::exists(a));
  bad = file;
  bad.fileName = "../outside";
  CHECK(!mods.install(ref, bad, first, input));
  CHECK(!mods.uninstall("../" + key, first));

#ifdef Q_OS_LINUX
  QTemporaryDir otherVolume("/dev/shm/zml-test-XXXXXX");
  if (otherVolume.isValid() && QStorageInfo(root.path()).device() !=
                                   QStorageInfo(otherVolume.path()).device()) {
    CHECK(!mods.install(ref, file, QDir(otherVolume.path()), input));
    CHECK(!QFile::exists(stored));
    CHECK(!QFile::exists(otherVolume.filePath(file.fileName)));
  }
  const QString alias = root.filePath("alias");
  CHECK(QFile::link(root.path(), alias));
  CHECK(!mods.install(ref, file, QDir(alias), input));
  CHECK(!QFile::exists(root.filePath(file.fileName)));
#endif

  const auto linked = mods.install(ref, file, first, input);
  CHECK(linked && linked->status == ModLibrary::Status::Linked);
  CHECK(index.find(hash).libraryFiles == QStringList{stored});
  CHECK(index.find(hash).modFiles == QStringList{a});
  const QDir unmanaged(root.filePath("unmanaged/mods"));
  CHECK(mods.install(ref, file, unmanaged));
  CHECK(QFile::exists(unmanaged.filePath(file.fileName)));
  CHECK(index.find(hash).modFiles == QStringList{a});
  CHECK(index.hashes(unmanaged.filePath(file.fileName)).isEmpty());
  CHECK(mods.uninstall(key, unmanaged));
  CHECK(writeFile(input, "changed"));
  const auto repeated = mods.install(ref, file, first);
  CHECK(repeated && repeated->status == ModLibrary::Status::AlreadyLinked);
  CHECK(mods.referenceCount(key) == 1);
  file.urls.first().setQuery("signature=second");
  const auto reused = mods.install(ref, file, second);
  CHECK(reused && reused->status == ModLibrary::Status::Linked &&
        reused->entryName == key);
  CHECK(isSameFile(QFileInfo(a).filesystemFilePath(),
                   QFileInfo(b).filesystemFilePath()) == true);
  CHECK(hardLinkCount(QFileInfo(stored).filesystemFilePath()) == 3);
  CHECK(index.find(hash).modFiles == QStringList({a, b}));
  index.rebuild();
  CHECK(index.hashes(a) == index.hashes(stored));
  CHECK(index.hashes(b).value("sha512") == hash);
  CHECK(index.hashes(b).value("md5") ==
        QCryptographicHash::hash(contents, QCryptographicHash::Md5).toHex());
  const QString sha256 =
      QCryptographicHash::hash(contents, QCryptographicHash::Sha256).toHex();
  CHECK(index.find(sha256).libraryFiles == QStringList{stored});
  CHECK(index.find(sha256).modFiles == QStringList({a, b}));
  CHECK(mods.referenceCount(key) == 2);
  CHECK(createHardLink(
      QFileInfo(a).filesystemFilePath(),
      QFileInfo(root.filePath("external.jar")).filesystemFilePath()));
  CHECK(mods.referenceCount(key) == 3);
  CHECK(QFile::remove(root.filePath("external.jar")));
  CHECK(mods.referenceCount(key) == 2);
  CHECK(mods.collectUnused() == 0);
  CHECK(mods.uninstall(key, first));
  CHECK(index.find(hash).modFiles == QStringList{b});
  CHECK(index.hashes(a).isEmpty());
  CHECK(mods.referenceCount(key) == 1 && QFile::exists(b));
  CHECK(mods.uninstall(key, second));
  CHECK(!QFile::exists(b) && !QFile::exists(stored));
  CHECK(index.find(hash).libraryFiles.isEmpty() &&
        index.find(hash).modFiles.isEmpty());

  CHECK(writeFile(input, contents));
  CHECK(mods.install(ref, file, first, input));
  CHECK(QFile::remove(a));
  CHECK(writeFile(a, contents));
  CHECK(!mods.uninstall(key, first));
  CHECK(!mods.install(ref, file, first));
  CHECK(QFile::exists(a) && mods.referenceCount(key) == 0);
  const QString foreign = library.filePath("user.jar");
  CHECK(writeFile(foreign, "unmanaged"));
  CHECK(mods.collectUnused() == 1);
  CHECK(index.hashes(stored).isEmpty());
  CHECK(index.find(hash).modFiles == QStringList{a});
  CHECK(!QFile::exists(stored) && QFile::exists(foreign) && QFile::exists(a));

  auto alternative = file;
  alternative.urls.first().setPath("/files/2.jar");
  auto other = mods.install(ref, alternative, second);
  CHECK(other && other->entryName != key);
  CHECK(mods.install(ref, file, second, input));
  CHECK(writeFile(b, "broken data"));
  CHECK(QFile::remove(a));
  CHECK(!mods.install(ref, file, first));
  CHECK(!QFile::exists(a));
  CHECK(mods.uninstall(key, second));
  return 0;
}
