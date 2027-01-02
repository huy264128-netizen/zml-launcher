#pragma once

#include "JvmArgManager/JvmDenyList.hpp"
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

enum class JvmFlag { ZGC, G1GC, ParallelGC, SerialGC, ShenandoahGC, CMS, EpsilonGC };

// 选项优先级、互斥规则与编辑器共用同一份列表。旧版和实验选项只接受手工输入。
struct JvmCollector {
  const char *label;
  const char *option;
  JvmFlag flag;
};
inline constexpr JvmCollector jvmCollectors[] = {
    {"G1", "-XX:+UseG1GC", JvmFlag::G1GC},
    {"ZGC", "-XX:+UseZGC", JvmFlag::ZGC},
    {"Parallel", "-XX:+UseParallelGC", JvmFlag::ParallelGC},
    {"Serial", "-XX:+UseSerialGC", JvmFlag::SerialGC},
    {"Shenandoah", "-XX:+UseShenandoahGC", JvmFlag::ShenandoahGC},
    {nullptr, "-XX:+UseConcMarkSweepGC", JvmFlag::CMS},
    {nullptr, "-XX:+UseEpsilonGC", JvmFlag::EpsilonGC},
};
struct JvmArg {
  JvmArg(const QString &argument); // 单个 argv 元素，不按空格拆分。
  JvmArg(const QString &identity, const QString &argument);
  JvmArg(const QStringList &arguments);
  JvmArg(const QString &identity, const QStringList &arguments);
  QString identity; // 互斥项使用相同 ID；其他项按完整 argv 序列生成 ID。
  QStringList argContent; // 有序 argv 元素，不拼接或添加 shell 引号。
  QList<JvmFlag> denyFlags, requireFlags, createFlags;
  int priority = 100; // 越小越先处理；构造时按 identity 查表，未知项默认 100。
  QStringList toArgs() const; // 返回本项的全部 argv 元素。
};
class JvmArgs {
private:
  JvmDenyList denied;
  QSet<JvmFlag> jvmFlags;
  QList<JvmArg> alternativeArgs; // 已通过筛选的参数，不再参与竞争。
  QList<JvmArg> pendingArgs;
  void resolvePending();
public:
  // 只屏蔽低优先级来源。gc 代表所有显式选择的收集器。
  void blockInherited(const QString &identity) { denied.denyArgument(identity); }
  void applyDenyList(const JvmDenyList &list) { denied.unite(list); }
  [[nodiscard]] const JvmDenyList &denyList() const { return denied; }
  // A 为旧集合：复用 A 的 flags 和参数，再筛选 B；不修改 A、B。
  [[nodiscard]] JvmArgs mergedOver(const JvmArgs &additional) const;
  [[nodiscard]] QStringList toArgs(); // 求值待处理项后展开；重复调用结果不变。
  void addArg(const JvmArg &); // 加入待处理队列；同 identity 优先保留旧项。
};
/*
 * 关于具体的实现设计,我的想法是先按priority对JvmArg排序
 * 之后按顺序去测试,如果不满足,那么就舍弃该参数,满足就把create的flag加入到flag里
 * priority 越小越先处理，同优先级按添加顺序；requireFlags 必须全部存在，denyFlags 任一存在即拒绝。
 * priority是根据identity打表,不同的identity对应一个priority
 * 拥有同样的identity就互斥,merge的时候在原本jvmarg的基础上加,保持原来的flag,也就是说只补不删
 */
