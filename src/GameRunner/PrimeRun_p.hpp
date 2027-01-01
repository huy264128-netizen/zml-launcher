#pragma once

namespace zml {
inline constexpr struct PrimeVariable {
    const char *name;
    const char *value;
} primeEnvironment[] = {
    {"__NV_PRIME_RENDER_OFFLOAD", "1"},
    {"__VK_LAYER_NV_optimus", "NVIDIA_only"},
    {"__GLX_VENDOR_LIBRARY_NAME", "nvidia"},
};
}
