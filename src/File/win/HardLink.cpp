#include "File/HardLink.hpp"

#include <windows.h>

#include <cstring>
#include <memory>
#include <utility>

namespace {
struct CloseFileHandle {
  void operator()(HANDLE handle) const { ::CloseHandle(handle); }
};

using FileHandle = std::unique_ptr<void, CloseFileHandle>;

std::error_code lastError() {
  return {static_cast<int>(::GetLastError()), std::system_category()};
}

struct RegularFile {
  FileHandle handle;
  DWORD linkCount;
};

std::expected<RegularFile, std::error_code>
openRegularFile(const std::filesystem::path &path) {
  HANDLE nativeHandle = ::CreateFileW(
      path.c_str(), FILE_READ_ATTRIBUTES,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
      nullptr);
  if (nativeHandle == INVALID_HANDLE_VALUE)
    return std::unexpected(lastError());
  FileHandle handle(nativeHandle);
  if (::GetFileType(handle.get()) != FILE_TYPE_DISK)
    return std::unexpected(std::make_error_code(std::errc::invalid_argument));

  BY_HANDLE_FILE_INFORMATION info{};
  if (!::GetFileInformationByHandle(handle.get(), &info))
    return std::unexpected(lastError());
  if (info.dwFileAttributes &
      (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
    return std::unexpected(std::make_error_code(std::errc::invalid_argument));
  return RegularFile{std::move(handle), info.nNumberOfLinks};
}

std::expected<FILE_ID_INFO, std::error_code> fileIdentity(HANDLE handle) {
  FILE_ID_INFO info{};
  if (!::GetFileInformationByHandleEx(handle, FileIdInfo, &info, sizeof(info)))
    return std::unexpected(lastError());
  return info;
}
} // namespace

std::expected<void, std::error_code>
createHardLink(const std::filesystem::path &existingPath,
               const std::filesystem::path &linkPath) {
  const auto source = openRegularFile(existingPath);
  if (!source)
    return std::unexpected(source.error());
  if (!::CreateHardLinkW(linkPath.c_str(), existingPath.c_str(), nullptr))
    return std::unexpected(lastError());
  return {};
}

std::expected<std::uintmax_t, std::error_code>
hardLinkCount(const std::filesystem::path &path) {
  const auto file = openRegularFile(path);
  if (!file)
    return std::unexpected(file.error());
  return file->linkCount;
}

std::expected<bool, std::error_code>
isSameFile(const std::filesystem::path &firstPath,
           const std::filesystem::path &secondPath) {
  const auto first = openRegularFile(firstPath);
  if (!first)
    return std::unexpected(first.error());
  const auto second = openRegularFile(secondPath);
  if (!second)
    return std::unexpected(second.error());
  const auto firstId = fileIdentity(first->handle.get());
  if (!firstId)
    return std::unexpected(firstId.error());
  const auto secondId = fileIdentity(second->handle.get());
  if (!secondId)
    return std::unexpected(secondId.error());
  return firstId->VolumeSerialNumber == secondId->VolumeSerialNumber &&
         std::memcmp(firstId->FileId.Identifier, secondId->FileId.Identifier,
                     sizeof(firstId->FileId.Identifier)) == 0;
}
