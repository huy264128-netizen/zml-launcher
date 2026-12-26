#pragma once

#include "File/HardLink.hpp"
#include <QAbstractItemModel>
#include <QBuffer>
#include <QCache>
#include <QImageReader>
#include <QSet>
#include <QtConcurrentRun>
#include <functional>
#include <optional>

// 仅为可见卡片加载图标，同时最多解码两张。空结果也缓存，避免反复打开无图标的文件。
class InstalledIconLoader final : public QObject {
public:
  explicit InstalledIconLoader(QAbstractItemModel *model)
      : QObject(model), model(model) {}

  struct Source {
    QString path;
    std::optional<FileIdentity> identity;
    qint64 size;
    qint64 modified;
    bool operator==(const Source &) const = default;
  };

  QImage get(const QModelIndex &index, const Source &source,
             std::function<QImage()> load) {
    if (const auto *icon = cache.object(source.path);
        icon && icon->source == source)
      return icon->image;
    if (!pending.contains(source.path)) {
      pending.insert(source.path);
      queue.append(Job{index, source, std::move(load)});
      pump();
    }
    return {};
  }

  void reset(bool clearCache) {
    queue.clear();
    pending.clear();
    if (clearCache)
      cache.clear();
  }

  static QImage decode(const QByteArray &bytes) {
    if (bytes.isEmpty() || bytes.size() > 2 * 1024 * 1024)
      return {};
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    const auto format = reader.format();
    if (format != "png" && format != "jpeg" && format != "webp" &&
        format != "gif" && format != "bmp")
      return {};
    const auto size = reader.size();
    if (size.isEmpty() || size.width() > 2048 || size.height() > 2048)
      return {};
    const auto image = reader.read();
    if (image.isNull())
      return {};
    return image.scaled(96, 96, Qt::KeepAspectRatio, Qt::SmoothTransformation)
        .convertToFormat(QImage::Format_ARGB32_Premultiplied);
  }

private:
  struct Job {
    QPersistentModelIndex index;
    Source source;
    std::function<QImage()> load;
  };
  struct Icon {
    Source source;
    QImage image;
  };

  void pump() {
    while (running < 2 && !queue.isEmpty()) {
      auto job = queue.takeLast();
      ++running;
      (void)QtConcurrent::run(std::move(job.load))
          .then(this, [this, index = job.index,
                       source = job.source](QImage image) {
            --running;
            // 清空或替换列表会使旧索引失效，排序则保留条目的对应关系。
            if (index.isValid()) {
              cache.insert(source.path, new Icon{source, std::move(image)});
              pending.remove(source.path);
              emit model->dataChanged(index, index, {Qt::DecorationRole});
            }
            pump();
          });
    }
  }

  QAbstractItemModel *model;
  QCache<QString, Icon> cache{256};
  QSet<QString> pending;
  QList<Job> queue;
  int running = 0;
};
