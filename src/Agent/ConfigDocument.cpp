#include "ConfigDocument_p.hpp"
#include "InstanceTools_p.hpp"
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <cmath>

namespace zml::agent::detail::config {
namespace {
constexpr auto maxKey = 160;
constexpr auto maxDepth = 20;
constexpr double maxNumber = 9007199254740991.0;

bool safeString(const QString &value) {
  static const QRegularExpression plain(
      QStringLiteral(R"(\A[\p{L}\p{N} #_.:+-]{0,96}\z)"));
  return value.isValidUtf16() && plain.match(value).hasMatch() &&
         !sensitive(value);
}

bool validPart(const QString &name) {
  static const QRegularExpression part(
      QStringLiteral(R"(\A[\p{L}\p{N}_-][\p{L}\p{N}_ -]{0,63}\z)"));
  return part.match(name).hasMatch() && !name.endsWith(' ') && !sensitive(name);
}

QString child(const QString &key, const QString &name) {
  return key.isEmpty() ? name : key + '.' + name;
}

// 键路径采用点分段，数组使用零基索引。不能唯一表达的键、重复项或不支持的
// TOML 语法均拒绝整份文档，避免仅凭某一行猜测它属于哪个表。
class Reader {
public:
  Reader(const QByteArray &bytes, bool toml, const CheckTable &check)
      : data(bytes), toml(toml), checkTable(check) {}

  std::optional<Document> run() {
    if (data.size() > 64 * 1024 || !data.isValidUtf8() || data.contains('\0'))
      return {};
    if (data.startsWith("\xef\xbb\xbf"))
      at = 3;
    if (toml) {
      for (qsizetype i = 0; i < data.size(); ++i)
        if ((data[i] == '\r' &&
             (i + 1 == data.size() || data[i + 1] != '\n')) ||
            (uchar(data[i]) < 32 && data[i] != '\r' && data[i] != '\n' &&
             data[i] != '\t') ||
            data[i] == '\x7f')
          return {};
      if (!tables())
        return {};
    } else {
      if (QJsonDocument::fromJson(data).isNull())
        return {};
      space();
      if (!value({}, 0))
        return {};
      space();
    }
    if (at != data.size())
      return {};
    return std::move(fields);
  }

private:
  char peek() const { return at < data.size() ? data[at] : '\0'; }
  bool take(char c) {
    if (peek() != c)
      return false;
    ++at;
    return true;
  }
  void comment() {
    if (toml && take('#'))
      while (peek() && peek() != '\r' && peek() != '\n')
        ++at;
  }
  void space(bool lines = true) {
    for (;;) {
      if (take(' ') || take('\t'))
        continue;
      if (!lines)
        return;
      comment();
      if (!take('\r') && !take('\n'))
        return;
    }
  }
  std::optional<QString> quoted() {
    const auto start = at;
    const char quote = peek();
    if (!take('"') && !(toml && take('\'')))
      return {};
    while (peek() && peek() != '\n' && peek() != '\r') {
      if (take(quote)) {
        auto raw = data.sliced(start, at - start);
        if (quote == '\'')
          return QString::fromUtf8(raw.sliced(1, raw.size() - 2));
        if (toml)
          raw.replace("\t", "\\t");
        auto decoded = QJsonValue::fromJson(raw);
        if (!decoded.isString() || !decoded.toString().isValidUtf16())
          return {};
        return decoded.toString();
      }
      if (quote == '"' && take('\\')) {
        // TOML 与 JSON 的公共单行转义。全文检查已拒绝 Unicode 转义混淆。
        if (!peek() || !QByteArrayView("\"\\bfnrt").contains(peek()))
          return {};
      }
      ++at;
    }
    return {};
  }

  bool object(const QString &key, int depth) {
    space();
    if (take('}'))
      return true;
    QSet<QString> names;
    for (;;) {
      const auto name = quoted();
      if (!name || !validPart(*name) || names.contains(*name))
        return false;
      names.insert(*name);
      space();
      if (!take(':'))
        return false;
      space();
      if (!value(child(key, *name), depth + 1))
        return false;
      space();
      if (take('}'))
        return true;
      if (!take(','))
        return false;
      space();
    }
  }

  bool array(const QString &key, int depth) {
    space();
    if (take(']'))
      return true;
    for (int index = 0;; ++index) {
      if (!value(child(key, QString::number(index)), depth + 1))
        return false;
      space();
      if (take(']'))
        return true;
      if (!take(','))
        return false;
      space();
      if (toml && take(']'))
        return true;
    }
  }

  bool value(const QString &key, int depth) {
    if (depth > maxDepth || key.size() > maxKey || ++nodes > 8192)
      return false;
    if (take('['))
      return array(key, depth);
    if (!toml && take('{'))
      return object(key, depth);
    const auto start = at;
    if (peek() == '"' || (toml && peek() == '\'')) {
      const auto text = quoted();
      if (!text)
        return false;
      if (safeString(*text))
        fields.insert(key,
                      {start, data.sliced(start, at - start), "string", *text});
      return true;
    }
    while (peek() && !QByteArrayView(" \t\r\n,]}#").contains(peek()))
      ++at;
    const auto raw = data.sliced(start, at - start);
    if (!toml && raw == "null")
      return true;
    if (raw == "true" || raw == "false") {
      fields.insert(key, {start, raw, "bool", raw == "true"});
      return true;
    }
    static const QRegularExpression number(QStringLiteral(
        R"(\A[+-]?(?:0|[1-9](?:_?[0-9])*)(?:\.[0-9](?:_?[0-9])*)?(?:[Ee][+-]?[0-9](?:_?[0-9])*)?\z)"));
    if (raw.isEmpty() || raw.size() > 128 ||
        !number.match(QString::fromLatin1(raw)).hasMatch() ||
        (!toml && (raw.startsWith('+') || raw.contains('_'))))
      return false;
    auto decimal = raw;
    decimal.replace("_", "");
    bool ok = false;
    const bool floating =
        decimal.contains('.') || decimal.contains('e') || decimal.contains('E');
    const auto n =
        floating ? decimal.toDouble(&ok) : double(decimal.toLongLong(&ok));
    if (!ok || !std::isfinite(n))
      return false;
    // 超出 JSON 可精确往返的整数范围时保留原文，但不提供该字段的编辑入口。
    if (std::abs(n) <= maxNumber)
      fields.insert(key, {start, raw, floating ? "float" : "integer", n});
    return true;
  }

  std::optional<QString> part() {
    if (peek() == '"' || peek() == '\'')
      return quoted();
    const auto start = at;
    while ((peek() >= 'A' && peek() <= 'Z') ||
           (peek() >= 'a' && peek() <= 'z') ||
           (peek() >= '0' && peek() <= '9') || peek() == '-' || peek() == '_')
      ++at;
    return QString::fromLatin1(data.sliced(start, at - start));
  }

  bool tables() {
    QString section;
    QSet<QString> declared, headers, parents, assigned;
    space();
    while (peek()) {
      const bool table = take('[');
      QString key = table ? QString{} : section;
      for (;;) {
        space(false);
        const auto name = part();
        if (!name || !validPart(*name))
          return false;
        key = child(key, *name);
        if (key.size() > maxKey || assigned.contains(key))
          return false;
        space(false);
        const bool dotted = take('.');
        // 表头或点分键的父段没有等号，必须额外按普通赋值检查其名称。
        if ((table || dotted) && !checkTable(*name))
          return false;
        if (!dotted)
          break;
        if (!table && headers.contains(key))
          return false;
        parents.insert(key);
        // 点分赋值已定义其父表，此后不能将其重新声明为显式表。
        if (!table)
          declared.insert(key);
      }
      if (table) {
        if (!take(']') || declared.contains(key))
          return false;
        section = key;
        headers.insert(key);
        declared.insert(key);
        parents.insert(key);
      } else {
        if (!take('=') || parents.contains(key))
          return false;
        assigned.insert(key);
        space(false);
        if (!value(key, 0))
          return false;
      }
      space(false);
      comment();
      if (peek() && peek() != '\r' && peek() != '\n')
        return false;
      space();
    }
    return true;
  }

  const QByteArray &data;
  const bool toml;
  const CheckTable &checkTable;
  qsizetype at = 0;
  int nodes = 0;
  Document fields;
};
} // namespace

std::optional<Document> parse(const QByteArray &bytes, const QString &format,
                              const CheckTable &checkTable) {
  if (format != "json" && format != "toml")
    return {};
  return Reader(bytes, format == "toml", checkTable).run();
}

QByteArray encode(const Scalar &field, const QJsonValue &after) {
  if (field.value == after)
    return {};
  if (field.type == "bool") {
    if (!after.isBool())
      return {};
  } else if (field.type == "string") {
    if (!after.isString() || !safeString(after.toString()))
      return {};
    if (field.literal.startsWith('\''))
      return '\'' + after.toString().toUtf8() + '\'';
  } else {
    const double n = after.toDouble();
    if (!after.isDouble() || !std::isfinite(n) || std::abs(n) > maxNumber ||
        (field.type == "integer" && std::trunc(n) != n))
      return {};
  }
  auto raw = after.toJson(QJsonValue::JsonFormat::Compact);
  if (field.type == "float" && !raw.contains('.') && !raw.contains('e') &&
      !raw.contains('E'))
    raw += ".0";
  return raw;
}
} // namespace zml::agent::detail::config
