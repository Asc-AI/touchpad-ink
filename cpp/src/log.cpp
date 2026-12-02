#include "log.h"

#include <cstdio>
#include <filesystem>
#include <fstream>

#include "paths.h"

namespace tpk {
namespace {

std::wstring timestamp_text() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t buffer[64];
    swprintf_s(buffer, L"%04d-%02d-%02d %02d:%02d:%02d", st.wYear, st.wMonth,
               st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buffer;
}

void append_line(const wchar_t* name, const std::wstring& text) {
    try {
        std::filesystem::path path(data_dir());
        path /= name;
        std::ofstream stream(path, std::ios::binary | std::ios::app);
        if (!stream) {
            return;
        }
        std::string line = to_utf8(timestamp_text() + L" " + text + L"\n");
        stream.write(line.data(), static_cast<std::streamsize>(line.size()));
    } catch (...) {
    }
}

}  // namespace

void log_auto(const std::wstring& text) {
    append_line(L"auto.log", text);
}

void log_input(const std::wstring& text) {
    append_line(L"ime_input.log", text);
}

void log_console(const std::wstring& text) {
    append_line(L"tray_console.log", text);
}

}  // namespace tpk
