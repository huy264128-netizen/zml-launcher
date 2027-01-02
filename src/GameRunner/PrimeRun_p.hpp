#pragma once

#include <QtGlobal>

namespace zml {
template<class Insert>
inline void applyPrimeEnvironment(Insert insert) {
    insert("__NV_PRIME_RENDER_OFFLOAD", "1");
    insert("__VK_LAYER_NV_optimus", "NVIDIA_only");
    insert("__GLX_VENDOR_LIBRARY_NAME", "nvidia");
    // lwjgl3ify 在 Linux 强制使用 EGL，可能导致 PRIME 无法创建窗口。允许 SDL 在 X11 上使用 GLX。
    if (!qEnvironmentVariableIsSet("SDL_VIDEO_FORCE_EGL"))
        insert("SDL_VIDEO_FORCE_EGL", "0");
}
}
