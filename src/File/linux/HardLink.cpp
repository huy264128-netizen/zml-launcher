#include "File/HardLink.hpp"

#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>

namespace {
std::expected<struct stat, std::error_code>
regularFileInfo(const std::filesystem::path &path) {
  struct stat info {};
  if (::lstat(path.c_str(), &info) != 0)
    return std::unexpected(std::error_code(errno, std::generic_category()));
  if (!S_ISREG(info.st_mode))
    return std::unexpected(std::make_error_code(std::errc::invalid_argument));
  return info;
}
} // namespace

std::expected<void, std::error_code>
createHardLink(const std::filesystem::path &existingPath,
               const std::filesystem::path &linkPath) {
  const auto source = regularFileInfo(existingPath);
  if (!source)
    return std::unexpected(source.error());
  if (::link(existingPath.c_str(), linkPath.c_str()) != 0)
    return std::unexpected(std::error_code(errno, std::generic_category()));
  return {};
}

std::expected<std::uintmax_t, std::error_code>
hardLinkCount(const std::filesystem::path &path) {
  const auto info = regularFileInfo(path);
  if (!info)
    return std::unexpected(info.error());
  return info->st_nlink;
}

std::expected<bool, std::error_code>
isSameFile(const std::filesystem::path &firstPath,
           const std::filesystem::path &secondPath) {
  const auto first = regularFileInfo(firstPath);
  if (!first)
    return std::unexpected(first.error());
  const auto second = regularFileInfo(secondPath);
  if (!second)
    return std::unexpected(second.error());
  return first->st_dev == second->st_dev && first->st_ino == second->st_ino;
}
