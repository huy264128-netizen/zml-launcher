#include "JvmArgManager/JvmArgParser.hpp"

#include <stdexcept>

namespace {
struct Option {
  const char *name;
  const char *identity;
  bool repeatable;
};

constexpr Option options[] = {
    {"-cp", "--class-path", false},
    {"-classpath", "--class-path", false},
    {"--class-path", "--class-path", false},
    {"-p", "--module-path", false},
    {"--module-path", "--module-path", false},
    {"--upgrade-module-path", "--upgrade-module-path", false},
    {"--limit-modules", "--limit-modules", false},
    {"--add-opens", "--add-opens", true},
    {"--add-exports", "--add-exports", true},
    {"--add-reads", "--add-reads", true},
    {"--add-modules", "--add-modules", true},
    {"--patch-module", "--patch-module", true},
    {"--enable-native-access", "--enable-native-access", true},
};

QString singleTokenIdentity(const QString &token) {
  if (token.startsWith("-XX:MaxHeapSize=")) return "-Xmx";
  if (token.startsWith("-XX:InitialHeapSize=")) return "-Xms";
  if (token.startsWith("-XX:ThreadStackSize=")) return "-Xss";
  if (token == "-Xlog:gc" || token == "-verbose:gc" || token == "-Xlog:gc=debug" || token == "-Xlog:gc=trace") return "-Xlog:gc";
  if (token == "-ea" || token == "-da" || token == "-enableassertions" || token == "-disableassertions")
    return "-ea";
  if (token.startsWith("-Djava.class.path="))
    return QStringLiteral("--class-path");
  for (const auto *prefix : {"-Xmx", "-Xms", "-Xss"}) {
    if (token.startsWith(QLatin1String(prefix)))
      return QString::fromLatin1(prefix);
  }
  if (token.startsWith(QLatin1String("-D")) && token.size() > 2)
    return token.section('=', 0, 0);
  if (token.startsWith(QLatin1String("-XX:"))) {
    QString name = token.mid(4).section('=', 0, 0);
    if (name.startsWith('+') || name.startsWith('-'))
      name.remove(0, 1);
    if (!name.isEmpty())
      return QStringLiteral("-XX:") + name;
  }
  return {};
}
} // namespace

QList<JvmArg> parseJvmArgList(const QStringList &arguments) {
  QList<JvmArg> result;
  for (qsizetype index = 0; index < arguments.size(); ++index) {
    const QString &token = arguments[index];
    bool matched = false;
    for (const auto &option : options) {
      const QString name = QString::fromLatin1(option.name);
      const bool inlineValue = name.startsWith("--") && token.startsWith(name + '=');
      if (token != name && !inlineValue)
        continue;
      QStringList content{token};
      QString value;
      if (inlineValue) {
        value = token.mid(name.size() + 1);
      } else {
        if (index + 1 == arguments.size())
          throw std::invalid_argument((name + QStringLiteral(" requires a value")).toStdString());
        value = arguments[++index];
        content.append(value);
      }
      if (option.repeatable) {
        // 内联值与分开的值使用同一去重 ID，同时保留原始 argv 写法。
        const JvmArg canonical(QStringList{QString::fromLatin1(option.identity), value});
        result.append(JvmArg(canonical.identity, content));
      } else {
        result.append(JvmArg(QString::fromLatin1(option.identity), content));
      }
      matched = true;
      break;
    }
    if (matched)
      continue;
    const QString identity = singleTokenIdentity(token);
    result.append(identity.isEmpty() ? JvmArg(token) : JvmArg(identity, token));
  }
  return result;
}

JvmArgs parseJvmArgs(const QStringList &arguments) {
  JvmArgs result;
  for (const auto &argument : parseJvmArgList(arguments)) {
    result.addArg(argument);
  }
  return result;
}
