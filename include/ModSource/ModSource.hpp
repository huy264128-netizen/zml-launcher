#pragma once

#include "ModSource/ModInfo.hpp"
#include <QFuture>
#include <expected>

// 实例或用户指定的查询条件。空字段表示不限，不携带实例目录或账号。
struct ModFilter {
  QString minecraftVersion;
  QString loader;
  ResourceKind kind = ResourceKind::Mod;

  bool filtersLoader() const {
    return (kind == ResourceKind::Mod || kind == ResourceKind::Modpack) &&
           !loader.isEmpty();
  }
};

struct ModSearchQuery {
  QString keyword;
  ModFilter filter;
  QString cursor;
};

struct ModSearchPage {
  QList<ModSummary> projects;
  QString nextCursor;
};

struct ModInfoQuery {
  ModRef ref;
  ModFilter filter;
  QString cursor;
};

struct ModSourceError {
  enum class Code {
    InvalidQuery, NotFound, AccessDenied, RateLimited, Network, InvalidData
  };
  Code code;
  QString message;
};

// 异步返回值快照。调用方负责按 sourceId 选择来源，并保持其存活到查询结束。
// 每次请求只查询指定项目或版本，不递归查询前置，也不下载安装文件。
class ModSource {
public:
  virtual ~ModSource() = default;

  [[nodiscard]] virtual QFuture<std::expected<ModSearchPage, ModSourceError>>
  search(ModSearchQuery query) = 0;

  // 项目查询按 filter 分页。精确版本查询要求 filter 和 cursor 为空，
  // 返回该版本原始兼容性信息，供调用方发现冲突。
  [[nodiscard]] virtual QFuture<std::expected<ModInfo, ModSourceError>>
  getModInfo(ModInfoQuery query) = 0;
};
