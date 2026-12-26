#pragma once

#include "Agent/Agent.hpp"
#include <QCoreApplication>

namespace zml::agent {

// 每份配置独立保存。仅约束本地输入估算和工具循环，不能当作服务端额度。
struct ProviderOptions {
  static constexpr int maxRounds = 64;

  int window = 65536;
  int reserve = 0; // 由 History 按窗口自动估算
  int maxToolRounds = 8;

  bool operator==(const ProviderOptions &) const = default;

  [[nodiscard]] std::expected<void, QString> validate() const {
    if (window < 1 || reserve < 0 || reserve >= window)
      return std::unexpected(QCoreApplication::translate(
          "Agent", "上下文长度必须大于 0。为回复预留的长度应小于上下文长度，选择「自动」可由启动器计算。"));
    if (maxToolRounds < 0 || maxToolRounds > maxRounds)
      return std::unexpected(
          QCoreApplication::translate("Agent",
                                      "每条消息的工具调用轮数必须在 0 到 %1 之间。")
              .arg(maxRounds));
    return {};
  }

  [[nodiscard]] RunOptions options(bool stream, int timeoutSeconds) const {
    RunOptions run;
    run.context.window = quint64(window);
    run.context.reserve = quint64(reserve);
    run.maxToolRounds = maxToolRounds;
    run.timeoutMs = timeoutSeconds * 1000;
    run.stream = stream;
    return run;
  }
};
} // namespace zml::agent
