#pragma once

#include "JvmArgManager/JvmArgs.hpp"

// 输入为 JVM argv（不含 java、主类及游戏参数），不进行 shell 分词。
// 已知带值选项缺少后续元素时抛出 std::invalid_argument；未知项按原 token 保留。
[[nodiscard]] JvmArgs parseJvmArgs(const QStringList &arguments);
// 供编辑器保留原始顺序、重复项和带值选项的边界，不提前执行互斥筛选。
[[nodiscard]] QList<JvmArg> parseJvmArgList(const QStringList &arguments);
