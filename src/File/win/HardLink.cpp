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
openEntry(const std::filesystem::path &path, bool directory = false) {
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
  if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
      bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory)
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
  const auto source = openEntry(existingPath);
  if (!source)
    return std::unexpected(source.error());
  if (!::CreateHardLinkW(linkPath.c_str(), existingPath.c_str(), nullptr))
    return std::unexpected(lastError());
  return {};
}

std::expected<std::uintmax_t, std::error_code>
hardLinkCount(const std::filesystem::path &path) {
  const auto file = openEntry(path);
  if (!file)
    return std::unexpected(file.error());
  return file->linkCount;
}

static std::expected<FileIdentity, std::error_code>
entryIdentity(const std::filesystem::path &path, bool directory) {
  const auto file = openEntry(path, directory);
  if (!file)
    return std::unexpected(file.error());
  const auto id = fileIdentity(file->handle.get());
  if (!id)
    return std::unexpected(id.error());
  FileIdentity result{id->VolumeSerialNumber, 0, 0};
  std::memcpy(&result[1], id->FileId.Identifier, sizeof(id->FileId.Identifier));
  return result;
}

std::expected<FileIdentity, std::error_code>
regularFileIdentity(const std::filesystem::path &path) {
  return entryIdentity(path, false);
}

std::expected<FileIdentity, std::error_code>
directoryIdentity(const std::filesystem::path &path) {
  return entryIdentity(path, true);
}

std::expected<void, std::error_code>
moveFileNoReplace(const std::filesystem::path &from,
                  const std::filesystem::path &to) {
  if (const auto file = openEntry(from); !file)
    return std::unexpected(file.error());
  if (!::MoveFileW(from.c_str(), to.c_str()))
    return std::unexpected(lastError());
  return {};
}
