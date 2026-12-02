#include "autostart.h"

#include <windows.h>

namespace tpk {
namespace {

constexpr wchar_t kRunKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kValueName[] = L"TouchpadInk";

std::optional<std::wstring> query() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &key) !=
        ERROR_SUCCESS) {
        return std::nullopt;
    }
    wchar_t buffer[2048] = {};
    DWORD size = sizeof(buffer);
    DWORD type = 0;
    LONG result =
        RegQueryValueExW(key, kValueName, nullptr, &type,
                         reinterpret_cast<LPBYTE>(buffer), &size);
    RegCloseKey(key);
    if (result != ERROR_SUCCESS || type != REG_SZ) {
        return std::nullopt;
    }
    std::wstring text(buffer);
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\t')) {
        text.pop_back();
    }
    if (text.empty()) {
        return std::nullopt;
    }
    return text;
}

}  // namespace

std::wstring startup_command() {
    wchar_t path[MAX_PATH * 2] = {};
    DWORD size =
        GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    if (size == 0 || size >= std::size(path)) {
        return {};
    }
    return L"\"" + std::wstring(path, size) + L"\"";
}

bool startup_enabled() { return query().has_value(); }

std::wstring startup_stored_command() {
    auto value = query();
    return value ? *value : std::wstring();
}

bool startup_enable() {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS) {
        return false;
    }
    std::wstring command = startup_command();
    LONG result = RegSetValueExW(
        key, kValueName, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(command.c_str()),
        static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return result == ERROR_SUCCESS;
}

bool startup_disable() {
    HKEY key = nullptr;
    LONG open = RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE,
                              &key);
    if (open == ERROR_FILE_NOT_FOUND) {
        return true;
    }
    if (open != ERROR_SUCCESS) {
        return false;
    }
    LONG result = RegDeleteValueW(key, kValueName);
    RegCloseKey(key);
    return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
}

std::optional<bool> startup_toggle() {
    if (startup_enabled()) {
        return startup_disable() ? std::optional<bool>(false) : std::nullopt;
    }
    return startup_enable() ? std::optional<bool>(true) : std::nullopt;
}

bool startup_refresh() {
    if (!startup_enabled()) {
        return false;
    }
    std::wstring wanted = startup_command();
    if (startup_stored_command() == wanted) {
        return false;
    }
    return startup_enable();
}

}  // namespace tpk
