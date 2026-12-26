#pragma once
#include <QStringList>
#include <QVersionNumber>

namespace ModVersions {
enum class Match { No, Unknown, Yes };

inline QVersionNumber number(const QString &text) {
  qsizetype end = 0;
  const auto value = QVersionNumber::fromString(text, &end);
  return end == text.size() ? value : QVersionNumber{};
}

// 不可比较的版本保留 Unknown。清单约束只作用于运行时版本号。
inline Match numericMatch(const QString &version, const QString &constraint) {
  const auto range = constraint.trimmed();
  if (range.isEmpty() || range == "*")
    return Match::Yes;
  const auto actual = number(version);
  if (actual.isNull())
    return Match::Unknown;
  const auto compare = [&](QString text, const QString &op) {
    const auto required = number(text.trimmed());
    if (required.isNull())
      return Match::Unknown;
    const auto order =
        QVersionNumber::compare(actual.normalized(), required.normalized());
    const bool matches = op == ">="   ? order >= 0
                         : op == "<=" ? order <= 0
                         : op == ">"  ? order > 0
                         : op == "<"  ? order < 0
                                      : order == 0;
    return matches ? Match::Yes : Match::No;
  };
  if ((range.startsWith('[') || range.startsWith('(')) &&
      (range.endsWith(']') || range.endsWith(')'))) {
    const auto ends = range.mid(1, range.size() - 2).split(',');
    if (ends.size() == 1 && range.startsWith('[') && range.endsWith(']'))
      return compare(ends.front(), "=");
    if (ends.size() != 2)
      return Match::Unknown;
    const auto lower =
        ends[0].trimmed().isEmpty()
            ? Match::Yes
            : compare(ends[0], range.front() == '[' ? ">=" : ">");
    const auto upper = ends[1].trimmed().isEmpty()
                           ? Match::Yes
                           : compare(ends[1], range.back() == ']' ? "<=" : "<");
    if (lower == Match::Unknown || upper == Match::Unknown)
      return Match::Unknown;
    return lower == Match::Yes && upper == Match::Yes ? Match::Yes : Match::No;
  }
  for (const QString op : {">=", "<=", ">", "<", "="})
    if (range.startsWith(op))
      return compare(range.mid(op.size()), op);
  return compare(range, "=");
}

inline Match versionMatch(const QString &version, const QString &constraint) {
  const auto range = constraint.trimmed();
  if (range.isEmpty() || range == "*")
    return Match::Yes;
  if (range.contains('|')) {
    Match any = Match::No;
    for (const auto &part : range.split('|', Qt::SkipEmptyParts)) {
      const auto m = versionMatch(version, part);
      if (m == Match::Yes)
        return m;
      if (m == Match::Unknown)
        any = m;
    }
    return any;
  }
  const auto actual = number(version.section('+', 0, 0));
  if (actual.isNull())
    return Match::Unknown;
  if (range.endsWith(".x", Qt::CaseInsensitive) || range.endsWith(".*")) {
    const auto prefix = number(range.chopped(2));
    if (prefix.isNull())
      return Match::Unknown;
    for (qsizetype i = 0; i < prefix.segmentCount(); ++i)
      if (prefix.segmentAt(i) != actual.segmentAt(i))
        return Match::No;
    return Match::Yes;
  }
  if (range.startsWith('~') || range.startsWith('^')) {
    auto base = number(range.mid(1));
    if (base.isNull())
      return Match::Unknown;
    qsizetype keep = 1;
    if (range.startsWith('~'))
      keep = qMin<qsizetype>(2, base.segmentCount());
    else
      while (keep < base.segmentCount() && !base.segmentAt(keep - 1))
        ++keep;
    for (qsizetype i = 0; i < keep; ++i)
      if (base.segmentAt(i) != actual.segmentAt(i))
        return Match::No;
    return actual.normalized() < base.normalized() ? Match::No : Match::Yes;
  }
  const auto parts = range.simplified().split(' ');
  if (parts.size() > 1 && parts.first().back().isDigit() &&
      !range.contains(',')) {
    Match all = Match::Yes;
    for (const auto &part : parts) {
      const auto m = versionMatch(version, part);
      if (m == Match::No)
        return m;
      if (m == Match::Unknown)
        all = m;
    }
    return all;
  }
  return numericMatch(version.section('+', 0, 0), range);
}
} // namespace ModVersions
