// NVIDIA Optimus 在启动时读取主 EXE 的这个导出，值为 1 表示优先使用独显。
// Windows 的 DWORD 为 32 位 unsigned long；此处不依赖 Windows SDK 头文件。
// https://developer.download.nvidia.com/devzone/devcenter/gamegraphics/files/OptimusRenderingPolicies.pdf
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001UL;
}

static_assert(sizeof(NvOptimusEnablement) == 4);
