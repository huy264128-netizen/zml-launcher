#pragma once

#include <QStringList>

template <typename T> class ArrayConfigManager;

// 保存原始 argv；priority 和 flags 在解析时生成，不存储求值状态。
struct JvmArgConfig {
  QStringList arguments;
  static void configureConfig(ArrayConfigManager<JvmArgConfig> &manager);
};
