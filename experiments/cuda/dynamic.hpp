#pragma once
// 网页加速构建使用。只加载系统驱动和随程序分发的 NVRTC，不从工作目录或 PATH 找 DLL。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bit>

namespace mapgpu {
namespace {
// 使用 CUDA 头文件的函数原型和版本宏，例如 cuMemAlloc 会展开为 cuMemAlloc_v2。
// 所有入口一次性解析；在 adapter() 的线程安全静态初始化结束前，其他线程不能使用它们。
#define DRIVER_SYMBOLS(X) \
    X(cuInit) X(cuDriverGetVersion) X(cuGetErrorString) X(cuDeviceGetCount) X(cuDeviceGet) X(cuDeviceGetName) \
    X(cuDeviceGetAttribute) X(cuDevicePrimaryCtxRetain) X(cuDevicePrimaryCtxRelease) X(cuCtxSetCurrent) \
    X(cuModuleLoadData) X(cuModuleUnload) X(cuModuleGetFunction) X(cuMemAlloc) X(cuMemFree) \
    X(cuMemAllocHost) X(cuMemFreeHost) X(cuMemcpyHtoD) X(cuMemcpyHtoDAsync) X(cuMemcpyDtoH) X(cuMemcpyDtoHAsync) \
    X(cuStreamCreate) X(cuStreamSynchronize) X(cuStreamDestroy) X(cuLaunchKernel) X(cuEventCreate) \
    X(cuEventRecord) X(cuEventSynchronize) X(cuEventElapsedTime) X(cuEventDestroy)
#define NVRTC_SYMBOLS(X) \
    X(nvrtcVersion) X(nvrtcGetErrorString) X(nvrtcGetNumSupportedArchs) X(nvrtcGetSupportedArchs) X(nvrtcCreateProgram) \
    X(nvrtcDestroyProgram) X(nvrtcCompileProgram) X(nvrtcGetProgramLogSize) X(nvrtcGetProgramLog) \
    X(nvrtcGetCUBINSize) X(nvrtcGetCUBIN)
#define DECLARE_API(name) decltype(&::name) name{};
DRIVER_SYMBOLS(DECLARE_API)
NVRTC_SYMBOLS(DECLARE_API)
#undef DECLARE_API

template <class F> void resolve(HMODULE lib, F &entry, const char *name) {
    auto address = GetProcAddress(lib, name);
    if (!address) throw DeviceError(std::string("驱动或 CUDA 组件缺少接口：") + name);
    entry = std::bit_cast<F>(address);
}
#define LOAD_API(name) resolve(module, name, #name);
#define EXPAND_API(name) LOAD_API(name)
void load_driver() {
    auto module = LoadLibraryExW(L"nvcuda.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) throw DeviceError("未检测到 NVIDIA CUDA 驱动");
    DRIVER_SYMBOLS(EXPAND_API)
}
void load_compiler() {
    constexpr DWORD flags = LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32;
    auto module = LoadLibraryExW(L"nvrtc64_120_0.dll", nullptr, flags);
    if (!module || !LoadLibraryExW(SEEDLAB_NVRTC_BUILTINS, nullptr, flags))
        throw DeviceError("缺少 NVRTC 组件，请完整解压 Windows 压缩包");
    NVRTC_SYMBOLS(EXPAND_API)
}
#undef EXPAND_API
#undef LOAD_API
#undef DRIVER_SYMBOLS
#undef NVRTC_SYMBOLS
} // 匿名命名空间
} // 命名空间 mapgpu
