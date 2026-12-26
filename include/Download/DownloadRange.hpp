#pragma once

#include <QByteArray>
#include <QUrl>
#include <expected>
#include <functional>

class QNetworkAccessManager;

struct DownloadRange {
  QByteArray bytes;
  qint64 total = -1;
  QByteArray etag;
};

// worker 线程使用，区间两端均包含。测试可注入内存数据源。
using RangeLookup = std::function<std::expected<DownloadRange, QString>(
    const QUrl &, qint64 first, qint64 last)>;
