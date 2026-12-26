#include "Download/MirrorRanker.hpp"
#include <QElapsedTimer>
#include <QSslSocket>
#include <QTimer>
#include <algorithm>
#include <limits>

namespace zml::sources {
namespace {
QString hostFor(Platform platform, const QString &id) {
  if (id == "official")
    return services[static_cast<int>(platform)].officialHost;
  return id == "mcim" ? mcimHost : bmclHost;
}
} // namespace

struct MirrorRanker::Probe : QObject {
  using QObject::QObject;
  QList<Platform> platforms;
};

void MirrorRanker::start() {
  reset();
  for (const auto &service : services) {
    const auto ids = Routes::enabled(service.platform);
    if (ids.size() < 2)
      continue;
    orders.insert(service.platform, ids);
    for (const auto &id : ids) {
      const auto host = hostFor(service.platform, id);
      auto *&probe = pending[host];
      if (!probe) {
        probe = new Probe(this);
        QTimer::singleShot(0, probe,
                           [this, host, probe] { measure(host, probe); });
      }
      probe->platforms.append(service.platform);
    }
  }
}

void MirrorRanker::reset() {
  qDeleteAll(pending);
  pending.clear();
  measurements.clear();
  for (auto it = orders.cbegin(); it != orders.cend(); ++it)
    Routes::setEnabled(it.key(), it.value());
  orders.clear();
}

void MirrorRanker::discard(Platform platform) {
  for (const auto &id : orders.take(platform)) {
    const auto host = hostFor(platform, id);
    if (auto *probe = pending.value(host)) {
      probe->platforms.removeOne(platform);
      if (probe->platforms.isEmpty())
        delete pending.take(host);
    }
  }
}

std::optional<qint64> MirrorRanker::latency(Platform platform,
                                            const QString &id) const {
  const auto it = measurements.constFind(hostFor(platform, id));
  if (!tracks(platform) || it == measurements.cend())
    return {};
  return *it;
}

void MirrorRanker::measure(const QString &host, Probe *probe) {
  const auto finish = [this, host, probe](qint64 ms) {
    if (pending.value(host) != probe)
      return;
    pending.remove(host);
    probe->deleteLater();
    measurements.insert(host, ms);
    for (const auto platform : std::as_const(probe->platforms))
      rank(platform);
  };
  QTimer::singleShot(4000, probe, [finish] { finish(-1); });
#ifdef ZML_RESOURCE_TESTS
  if (probeFixture)
    probeFixture(host, probe, finish);
  else
    finish(-1);
#else
  // 包含 DNS、TCP 和验证证书的 TLS 握手。无需 HTTP 请求、API 密钥或文件下载。
  auto *socket = new QSslSocket(probe);
  QElapsedTimer timer;
  timer.start();
  connect(socket, &QSslSocket::encrypted, probe,
          [finish, timer] { finish(timer.elapsed()); });
  connect(socket, &QSslSocket::errorOccurred, probe, [finish] { finish(-1); });
  socket->connectToHostEncrypted(host, 443);
#endif
}

void MirrorRanker::rank(Platform platform) {
  // 一对来源都返回后即可生效，无需等待其他服务超时。
  auto ids = orders.value(platform);
  if (ids.isEmpty() || std::ranges::any_of(ids, [&](const QString &id) {
        return !latency(platform, id);
      }))
    return;
  std::ranges::stable_sort(ids, {}, [&](const QString &id) {
    const auto ms = *latency(platform, id);
    return ms < 0 ? std::numeric_limits<qint64>::max() : ms;
  });
  Routes::setEnabled(platform, ids);
  emit ranked(platform);
}
} // namespace zml::sources
