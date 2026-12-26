#include "File/HardLink.hpp"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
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

std::expected<FileIdentity, std::error_code>
directoryIdentity(const std::filesystem::path &path) {
  struct stat info {};
  if (::lstat(path.c_str(), &info) != 0)
    return std::unexpected(std::error_code(errno, std::generic_category()));
  if (!S_ISDIR(info.st_mode))
    return std::unexpected(std::make_error_code(std::errc::invalid_argument));
  return FileIdentity{info.st_dev, info.st_ino, 0};
}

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

std::expected<FileIdentity, std::error_code>
regularFileIdentity(const std::filesystem::path &path) {
  const auto info = regularFileInfo(path);
  if (!info)
    return std::unexpected(info.error());
  return FileIdentity{info->st_dev, info->st_ino, 0};
}

std::expected<void, std::error_code>
moveFileNoReplace(const std::filesystem::path &from,
                  const std::filesystem::path &to) {
  if (const auto info = regularFileInfo(from); !info)
    return std::unexpected(info.error());
  if (::renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(),
                  RENAME_NOREPLACE))
    return std::unexpected(std::error_code(errno, std::generic_category()));
  return {};
}
