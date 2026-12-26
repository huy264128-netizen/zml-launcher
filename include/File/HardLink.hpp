#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <system_error>

// 仅支持普通文件。目标必须不存在，且两个路径必须位于同一文件系统。
// 不创建父目录，不覆盖目标，也不回退为复制。
// 调用方要保证操作期间源路径及两端父目录不会被并发替换。
[[nodiscard]] std::expected<void, std::error_code>
createHardLink(const std::filesystem::path &existingPath,
               const std::filesystem::path &linkPath);

// 返回普通文件的链接总数，包括传入的路径本身。
[[nodiscard]] std::expected<std::uintmax_t, std::error_code>
hardLinkCount(const std::filesystem::path &path);

// 同一普通文件的硬链接具有相同身份。仅用于本机运行时的文件快照。
using FileIdentity = std::array<std::uint64_t, 3>;
[[nodiscard]] std::expected<FileIdentity, std::error_code>
regularFileIdentity(const std::filesystem::path &path);

// 用于确认前复核目录没有被同路径的新目录替换，拒绝末级符号链接或重解析点。
[[nodiscard]] std::expected<FileIdentity, std::error_code>
directoryIdentity(const std::filesystem::path &path);

// 同一文件系统内移动普通文件。目标已存在时失败，绝不复制或覆盖。
[[nodiscard]] std::expected<void, std::error_code>
moveFileNoReplace(const std::filesystem::path &from,
                  const std::filesystem::path &to);

// 比较文件身份。两个路径都必须指向普通文件；同一路径也可以返回 true。
// 路径不存在或末级是符号链接时返回错误。
[[nodiscard]] inline std::expected<bool, std::error_code>
isSameFile(const std::filesystem::path &firstPath,
           const std::filesystem::path &secondPath) {
  const auto first = regularFileIdentity(firstPath);
  if (!first)
    return std::unexpected(first.error());
  const auto second = regularFileIdentity(secondPath);
  if (!second)
    return std::unexpected(second.error());
  return *first == *second;
}
