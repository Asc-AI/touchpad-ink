#include "paths.h"

#include <filesystem>

namespace tpk {

std::wstring app_dir() {
    static std::wstring cached;
    if (!cached.empty()) {
        return cached;
    }
    wchar_t path[MAX_PATH * 2] = {};
    DWORD size = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    if (size == 0 || size >= std::size(path)) {
        cached = L".";
        return cached;
    }
    std::filesystem::path exe(path);
    cached = exe.parent_path().wstring();
    return cached;
}

std::wstring data_dir() {
    static std::wstring cached;
    if (!cached.empty()) {
        return cached;
    }
    std::filesystem::path path(app_dir());
    path /= L"data";
    std::error_code error;
    std::filesystem::create_directories(path, error);
    cached = path.wstring();
    return cached;
}

void ensure_data_dir() {
    data_dir();
}

}  // namespace tpk
