#pragma once

#include <QByteArray>
#include <QString>
#include <expected>
#include <functional>

// 用于资源和整合包导入。写入目标由调用方限定在全新的私有暂存目录中。
namespace ResourceZip {
template <class T> using Result = std::expected<T, QString>;
bool validName(const QString &name);
bool validPath(const QString &relative);
struct Output {
  QString path;                // 只创建新文件
  QByteArray *bytes = nullptr; // 小型清单，限制为 16 MiB
  bool verify = false;         // 不落盘，读到条目末尾并校验
  qsizetype byteLimit = 16 * 1024 * 1024; // 可为缩略图等用途指定更小的上限
};
using Select = std::function<Result<Output>(const QString &relative)>;
// 默认 Output{} 跳过内容。所有条目都检查类型、路径、重名和声明大小。
// 需要固定根目录结构时，可取得包含目录在内的条目总数。
Result<void> visit(const QString &path, const Select &select,
                   int *entryCount = nullptr);
} // namespace ResourceZip
