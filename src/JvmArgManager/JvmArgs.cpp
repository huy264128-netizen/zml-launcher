#include "JvmArgManager/JvmArgs.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>

namespace {
QString identityFor(const QStringList &arguments) {
  // 编码整个 token 序列，避免空格、引号和 token 边界造成误去重。
  return QString::fromUtf8(
      QJsonDocument(QJsonArray::fromStringList(arguments))
          .toJson(QJsonDocument::Compact));
}

void configure(JvmArg &argument) {
  if (argument.argContent.size() == 1 &&
      (argument.argContent.first() == "-XX:+UnlockExperimentalVMOptions" ||
       argument.argContent.first() == "-XX:+UnlockDiagnosticVMOptions")) {
    argument.priority = -1;
    return;
  }
  for (const auto &rule : jvmCollectors) {
    const QString name = QString::fromLatin1(rule.option);
    if (argument.argContent == QStringList{name} || argument.identity == name ||
        argument.identity == identityFor(QStringList{name})) {
      argument.priority = 0;
      argument.createFlags.append(rule.flag);
      for (const auto &other : jvmCollectors)
        if (other.flag != rule.flag) argument.denyFlags.append(other.flag);
      return;
    }
  }
}
} // namespace

JvmArg::JvmArg(const QString &argument)
    : JvmArg(QStringList{argument}) {}

JvmArg::JvmArg(const QString &identity, const QString &argument)
    : JvmArg(identity, QStringList{argument}) {}

JvmArg::JvmArg(const QStringList &arguments)
    : JvmArg(identityFor(arguments), arguments) {}

JvmArg::JvmArg(const QString &identity, const QStringList &arguments)
    : identity(identity), argContent(arguments) {
  configure(*this);
}

QStringList JvmArg::toArgs() const { return argContent; }

void JvmArgs::addArg(const JvmArg &argument) {
  const auto sameIdentity = [&argument](const JvmArg &existing) {
    return existing.identity == argument.identity;
  };
  if (std::any_of(alternativeArgs.cbegin(), alternativeArgs.cend(), sameIdentity) ||
      std::any_of(pendingArgs.cbegin(), pendingArgs.cend(), sameIdentity))
    return;
  pendingArgs.append(argument);
}

void JvmArgs::resolvePending() {
  std::stable_sort(pendingArgs.begin(), pendingArgs.end(),
                   [](const JvmArg &left, const JvmArg &right) {
                     return left.priority < right.priority;
                   });
  for (const auto &argument : pendingArgs) {
    const bool denied = std::any_of(
        argument.denyFlags.cbegin(), argument.denyFlags.cend(),
        [this](JvmFlag flag) { return jvmFlags.contains(flag); });
    const bool requirementsMet = std::all_of(
        argument.requireFlags.cbegin(), argument.requireFlags.cend(),
        [this](JvmFlag flag) { return jvmFlags.contains(flag); });
    if (denied || !requirementsMet)
      continue;
    alternativeArgs.append(argument);
    for (JvmFlag flag : argument.createFlags)
      jvmFlags.insert(flag);
  }
  pendingArgs.clear();
}

JvmArgs JvmArgs::mergedOver(const JvmArgs &additional) const {
  JvmArgs result = *this;
  result.resolvePending();
  // 新集合的 flags 不直接导入，只有通过旧 flags 筛选的参数才生成 flags。
  for (const auto &argument : additional.alternativeArgs)
    result.addArg(argument);
  for (const auto &argument : additional.pendingArgs)
    result.addArg(argument);
  result.resolvePending();
  return result;
}

QStringList JvmArgs::toArgs() {
  resolvePending();
  QStringList result;
  for (const auto &argument : alternativeArgs)
    result.append(argument.toArgs());
  return result;
}
