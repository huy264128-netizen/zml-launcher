#pragma once

namespace zml::agent {
struct InstanceTarget;

// 仅检查固定元数据文件是否存在，不读取记录及配置正文。点击后才在工作线程
// 按当前工具契约生成完整的本地撤销预览，仍需用户确认。
[[nodiscard]] bool hasConfigUndoRecord(const InstanceTarget &target);
} // namespace zml::agent
