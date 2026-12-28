#pragma once
// 仅 Windows 启用。进程缓存仍由 cached_program 负责；磁盘缓存只在本进程首次请求该拓扑时读取。
#include <dpapi.h>
#include <filesystem>
#include <fstream>

namespace mapgpu {
namespace {
class CudaCache {
    std::filesystem::path path;
    std::string context;
    static constexpr DWORD limit = 16u << 20;
    struct Blob : DATA_BLOB {
        Blob(const Blob &) = delete;
        Blob &operator=(const Blob &) = delete;
        Blob() : DATA_BLOB{} {}
        ~Blob() { LocalFree(pbData); }
    };
    static DATA_BLOB bytes(const char *p, std::size_t n) {
        return {DWORD(n), reinterpret_cast<BYTE *>(const_cast<char *>(p))};
    }

  public:
    CudaCache(const seedlab::Config &cfg, CUdevice device) {
        namespace fs = std::filesystem;
        // 基准工具和测试使用独立的临时目录，禁用时既不读取也不写入用户缓存。
        auto dir = _wgetenv(L"SEEDLAB_CUDA_CACHE_DIR");
        if (!dir) dir = _wgetenv(L"LOCALAPPDATA");
        if (!dir || !fs::path(dir).is_absolute()) return;
        int driver, major, minor, sm, smMinor;
        if (cuDriverGetVersion(&driver) != CUDA_SUCCESS || nvrtcVersion(&major, &minor) != NVRTC_SUCCESS ||
            cuDeviceGetAttribute(&sm, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, device) != CUDA_SUCCESS ||
            cuDeviceGetAttribute(&smMinor, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, device) != CUDA_SUCCESS)
            return;
        const auto arch = std::to_string(sm * 10 + smMinor);
        // 每个架构和拓扑只留一份。完整源码、编译选项、编译器和驱动版本共同绑定缓存。
        context = std::to_string(driver) + ":" + std::to_string(major) + "." + std::to_string(minor) +
                  ":" + arch + ":" + compile_standard + ":" + compile_math + ":" + kernel_source(cfg, source);
        path = fs::path(dir) / L"Civ6SeedLab" / L"CUDA" /
               ("sm" + arch + "-" + std::to_string(variant(cfg)) + ".bin");
    }
    std::vector<char> load() const {
        if (path.empty()) return {};
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) return {};
        const std::streamoff size = f.tellg();
        if (size <= 0 || size > limit) return {};
        std::vector<char> sealed(static_cast<std::size_t>(size));
        if (!f.seekg(0).read(sealed.data(), size)) return {};
        // 当前用户的 DPAPI 校验失败（旧版、损坏或其他用户）时，绝不把文件直接交给驱动。
        auto data = bytes(sealed.data(), sealed.size()), entropy = bytes(context.data(), context.size());
        Blob out;
        if (!CryptUnprotectData(&data, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out) ||
            !out.cbData || out.cbData > limit) return {};
        return {out.pbData, out.pbData + out.cbData};
    }
    void store(const std::vector<char> &binary) const {
        if (path.empty() || binary.empty() || binary.size() > limit) return;
        auto data = bytes(binary.data(), binary.size()), entropy = bytes(context.data(), context.size());
        Blob out;
        if (!CryptProtectData(&data, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out) ||
            out.cbData > limit) return;
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) return;
        // 同目录独占创建、写完原子替换，多进程之间不会读到未完成文件。
        auto tmp = path;
        tmp += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
        HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return;
        DWORD written = 0;
        const bool ok = WriteFile(f, out.pbData, out.cbData, &written, nullptr) && written == out.cbData;
        CloseHandle(f);
        if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(tmp.c_str());
    }
};
} // 匿名命名空间
} // 命名空间 mapgpu
