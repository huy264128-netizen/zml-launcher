#pragma once

#include <QStringList>

template <typename T> class ArrayConfigManager;

// 保存原始 argv；priority 和 flags 在解析时生成，不存储求值状态。
struct JvmArgConfig {
  QStringList arguments;
  QString blocked; // 屏蔽项只保存参数标识，arguments 为空。
  bool operator==(const JvmArgConfig &) const = default;
  static void configureConfig(ArrayConfigManager<JvmArgConfig> &manager);
};
