#include "JvmArgManager/JvmArgs.hpp"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>

namespace {
QString normalizedCoordinate(QString name) {
  if (name.endsWith("@jar")) name.chop(4);
  return name;
}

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
  const auto inherit = [&](const JvmArg &argument) {
    if (!denied.deniesArgument(argument))
      result.addArg(argument);
  };
  for (const auto &argument : additional.alternativeArgs) inherit(argument);
  for (const auto &argument : additional.pendingArgs) inherit(argument);
  result.denied.unite(additional.denied);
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

bool JvmDenyList::deniesArgument(const JvmArg &argument) const {
  if (identities.contains(argument.identity)) return true;
  if (!identities.contains("gc") || argument.argContent.size() != 1) return false;
  for (const auto &collector : jvmCollectors)
    if (argument.argContent.first() == QLatin1StringView(collector.option)) return true;
  return false;
}

void JvmDenyList::denyLibrary(const QString &coordinate) {
  libraries.insert(normalizedCoordinate(coordinate));
}

void JvmDenyList::denyLibraryPath(const QString &relative) {
  paths.insert(QDir::cleanPath(relative));
}

bool JvmDenyList::deniesLibrary(const QString &coordinate) const {
  return libraries.contains(normalizedCoordinate(coordinate));
}

bool JvmDenyList::deniesNative(const QString &coordinate, const QString &classifier) const {
  if (libraries.isEmpty()) return false;
  const auto suffix = coordinate.section('@', 1);
  const auto extension = suffix.isEmpty() ? QString{} : '@' + suffix;
  return deniesLibrary(coordinate.section('@', 0, 0).section(':', 0, 2) + ':' + classifier + extension);
}

void JvmDenyList::unite(const JvmDenyList &other) {
  identities.unite(other.identities);
  libraries.unite(other.libraries);
  paths.unite(other.paths);
}

void JvmDenyList::filterLibraryPaths(QStringList &argv, const QDir &game, const QDir &globalLibraries,
                                     const QDir &localLibraries, const QString &separator,
                                     const QSet<QString> &retained) const {
  if (paths.isEmpty()) return;
  QSet<QString> blocked;
  for (const auto &relative : paths) {
    blocked.insert(globalLibraries.absoluteFilePath(relative));
    blocked.insert(localLibraries.absoluteFilePath(relative));
  }
  blocked.subtract(retained);
  if (blocked.isEmpty()) return;
  static const QSet<QString> options{"-p", "--module-path", "--upgrade-module-path",
                                     "-cp", "-classpath", "--class-path", "-Djava.class.path", "--patch-module"};
  for (qsizetype i = 0; i < argv.size(); ++i) {
    const auto option = argv.at(i).section('=', 0, 0);
    if (!options.contains(option)) continue;
    const auto first = i;
    const bool attached = argv.at(i).contains('=');
    if (!attached && option == "-Djava.class.path") continue;
    if (!attached && ++i >= argv.size()) break;
    auto &argument = argv[i];
    auto start = attached ? option.size() + 1 : 0;
    if (option == "--patch-module") {
      const auto module = argument.indexOf('=', start);
      if (module < 0) continue;
      start = module + 1;
    }
    auto items = argument.mid(start).split(separator);
    if (!items.removeIf([&](const QString &item) {
          const auto path = game.absoluteFilePath(QDir::fromNativeSeparators(item));
          return blocked.contains(QDir::cleanPath(path));
        })) continue;
    if (items.isEmpty()) {
      argv.remove(first, i - first + 1);
      i = first - 1;
    } else {
      argument = argument.left(start) + items.join(separator);
    }
  }
}
