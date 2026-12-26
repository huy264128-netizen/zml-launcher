#pragma once

#include "Download/DownloadRange.hpp"
#include "ModLibrary/ModHashIndex.hpp"
#include "ModLibrary/ModMetadata.hpp"
#include "ModSource/ModInfo.hpp"

struct ModProbe {
  ModMetadata metadata;
  qint64 size;
  bool local;
};
using ModProbeResult = std::expected<ModProbe, QString>;

// 先查本地 JAR 和持久化清单，未命中时仅按绝对区间读取
// ZIP。局部数据只供选版，不能代替安装校验。
[[nodiscard]] QFuture<ModProbeResult>
probeModAsync(ModFile file, ModHashIndex index, RangeLookup lookup = {});

// 已在工作线程中的解算器使用同一实现。传入空回调只检查本地及磁盘缓存。
[[nodiscard]] ModProbeResult probeMod(const ModFile &file,
                                      const ModHashIndex &index,
                                      const RangeLookup &lookup);
