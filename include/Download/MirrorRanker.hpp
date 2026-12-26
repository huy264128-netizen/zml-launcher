#pragma once

#include "Download/MirrorSources.hpp"
#include <QObject>
#ifdef ZML_RESOURCE_TESTS
#include <functional>
#endif

namespace zml::sources {
// 在启动器主线程发起异步测速。只比较有多个已启用来源的服务，不写配置。
class MirrorRanker final : public QObject {
  Q_OBJECT
public:
  void start();
  void reset();
  // 用户手动修改的服务退出本轮排序，迟到的测量结果不能覆盖它。
  void discard(Platform platform);
  bool tracks(Platform platform) const { return orders.contains(platform); }
  // 未返回时为空，失败或超时为 -1。
  std::optional<qint64> latency(Platform platform, const QString &id) const;

#ifdef ZML_RESOURCE_TESTS
  // 测试不连接公网。回调必须以给定对象为上下文。
  inline static std::function<void(const QString &, QObject *,
                                   std::function<void(qint64)>)>
      probeFixture;
#endif

signals:
  void ranked(Platform platform);

private:
  struct Probe;
  void measure(const QString &host, Probe *probe);
  void rank(Platform platform);
  QMap<Platform, QStringList> orders;
  QMap<QString, Probe *> pending;
  QMap<QString, qint64> measurements;
};
} // namespace zml::sources
