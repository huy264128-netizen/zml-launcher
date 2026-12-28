#pragma once

#include "Gui/ThemePage.hpp"
#include <QApplication>
#include <QBuffer>
#include <QDialog>
#include <QFileDialog>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QListWidget>
#include <QMap>
#include <QPainter>
#include <QPushButton>
#include <QTest>
#include <archive.h>
#include <archive_entry.h>
#include <memory>

// 仅在临时测试目录内生成的本地示例。不安装示例资源到发行程序。
namespace ThemeFixture {
inline const QByteArray sheet =
    "QWidget#launcherBar { background: #d6eeeb; }"
    "QLabel#settingsTitle { color: #128674; }"
    "QPushButton#launchGame:enabled { background: #126957; color: white; }"
    "QProgressBar::chunk { background: #128674; }"
    "QFrame#chatAssistantMessage { background: #d6eeeb; }";

inline QByteArray logo(int size = 128) {
  QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
  image.fill(Qt::transparent);
  QPainter p(&image);
  p.setRenderHint(QPainter::Antialiasing);
  p.scale(size / 128., size / 128.);
  p.setPen(Qt::NoPen);
  p.setBrush(QColor("#126957"));
  p.drawRoundedRect(QRectF(0, 0, 128, 128), 30, 30);
  p.setBrush(Qt::white);
  p.drawEllipse(QRectF(32, 32, 64, 64));
  p.setBrush(QColor("#126957"));
  p.drawEllipse(QRectF(46, 46, 36, 36));
  p.end();
  QBuffer buffer;
  buffer.open(QIODevice::WriteOnly);
  image.save(&buffer, "PNG");
  return buffer.data();
}

inline QJsonObject manifest() {
  return {{"formatVersion", 1},
          {"id", "zml.fixture"},
          {"name", "Test theme"},
          {"nameZh", "测试主题"},
          {"description", "Sample colors for the local preview."},
          {"descriptionZh", "用于本地预览的示例配色。"},
          {"version", "1.0.0"},
          {"author", "ZML Theme Collection"}};
}

using Files = QMap<QString, QByteArray>;
inline Files files(const QJsonObject &meta = manifest(), int side = 128) {
  return {{"theme.qss", sheet},
          {"logo.png", logo(side)},
          {"theme.json", QJsonDocument(meta).toJson()}};
}

inline bool write(const QString &path, const QByteArray &contents) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly) &&
         file.write(contents) == contents.size() && file.flush();
}

inline bool package(const QString &path, const Files &entries = files()) {
  QByteArray bytes(1024 * 1024, Qt::Uninitialized);
  size_t size = 0;
  std::unique_ptr<archive, decltype(&archive_write_free)> writer(
      archive_write_new(), archive_write_free);
  auto *zip = writer.get();
  if (!zip || archive_write_set_format_zip(zip) != ARCHIVE_OK ||
      archive_write_open_memory(zip, bytes.data(), bytes.size(), &size) !=
          ARCHIVE_OK)
    return false;
  for (auto it = entries.cbegin(); it != entries.cend(); ++it) {
    std::unique_ptr<archive_entry, decltype(&archive_entry_free)> part(
        archive_entry_new(), archive_entry_free);
    archive_entry_set_pathname(part.get(), it.key().toUtf8().constData());
    archive_entry_set_filetype(part.get(),
                               it.key().endsWith('/') ? AE_IFDIR : AE_IFREG);
    archive_entry_set_size(part.get(), it.value().size());
    if (archive_write_header(zip, part.get()) != ARCHIVE_OK ||
        archive_write_data(zip, it.value().constData(), it.value().size()) !=
            it.value().size())
      return false;
  }
  return archive_write_close(zip) == ARCHIVE_OK &&
         write(path, bytes.first(qsizetype(size)));
}

inline ThemePage *page() {
  for (auto *window : QApplication::topLevelWidgets()) {
    if (auto *page = window->findChild<ThemePage *>();
        page && page->isVisible())
      return page;
  }
  return nullptr;
}

inline void importFile(ThemePage *center, const QString &path) {
  auto *button = center->findChild<QPushButton *>("importTheme");
  QVERIFY(button && button->isEnabled());
  QTest::mouseClick(button, Qt::LeftButton);
  QTRY_VERIFY(qobject_cast<QFileDialog *>(QApplication::activeModalWidget()));
  auto *picker = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
  if (path.isEmpty()) {
    picker->reject();
  } else {
    picker->setDirectory(QFileInfo(path).absoluteDir());
    picker->selectFile(QFileInfo(path).fileName());
    QTRY_COMPARE(picker->selectedFiles(), QStringList{path});
    QVERIFY(QMetaObject::invokeMethod(picker, "accept"));
  }
  QTRY_VERIFY(!QApplication::activeModalWidget());
  QTRY_COMPARE(page(), center);
}

inline void select(QListWidget *list, const QString &key) {
  for (int row = 0; row < list->count(); ++row) {
    auto *item = list->item(row);
    if (item->data(Qt::UserRole).toString() != key ||
        !item->flags().testFlag(Qt::ItemIsEnabled))
      continue;
    list->scrollToItem(item);
    QCoreApplication::processEvents();
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                      list->visualItemRect(item).center());
    QCOMPARE(list->currentItem(), item);
    return;
  }
  QFAIL("Theme is not listed");
}
} // namespace ThemeFixture
