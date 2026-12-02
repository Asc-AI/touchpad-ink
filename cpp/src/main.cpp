#include <windows.h>
#include <mmsystem.h>
#include <shellapi.h>

#include "autostart.h"
#include "common.h"
#include "host.h"
#include "ink_engine.h"
#include "log.h"
#include "pad.h"
#include "paths.h"

#pragma comment(lib, "winmm.lib")

namespace {

bool has_arg(const wchar_t* wanted) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        return false;
    }
    bool found = false;
    for (int i = 0; i < argc; ++i) {
        if (_wcsicmp(argv[i], wanted) == 0) {
            found = true;
            break;
        }
    }
    LocalFree(argv);
    return found;
}

bool existing_tray() { return FindWindowW(nullptr, L"TouchpadTray") != nullptr; }

std::wstring pad_line() {
    if (tpk::configured_pad()) {
        return tpk::configured_device_label();
    }
    std::wstring text;
    for (const std::wstring& error : tpk::configured_errors()) {
        if (!text.empty()) {
            text += L"; ";
        }
        text += error;
    }
    return text.empty() ? L"no precision touchpad found" : text;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE /*instance*/, HINSTANCE /*previous*/,
                    LPWSTR /*command_line*/, int /*show*/) {
    tpk::enable_dpi_awareness();
    if (has_arg(L"--ink-check")) {
        int code = tpk::ink_self_check();
        tpk::log_console(L"ink check exit=" + std::to_wstring(code));
        return code;
    }
    bool self_check = has_arg(L"--self-check");
    tpk::ensure_data_dir();
    tpk::configure_pad();
    tpk::log_auto(L"pad: " + pad_line());
    if (existing_tray()) {
        tpk::log_console(
            L"Another touchpad tray is already running: press Ctrl+F8 in the "
            L"old one, then start this build again.");
        return 1;
    }
    if (tpk::startup_refresh()) {
        tpk::log_auto(L"startup: repointed to this build");
    }
    tpk::Host host(self_check, !self_check);
    tpk::log_auto(L"tray started: mode=" + host.mode());
    if (self_check) {
        host.start_self_check();
    }
    // 1 ms timer resolution: the 8 ms host tick drives ink injection, and the
    // default 15.6 ms quantum would otherwise add visible pen lag.
    timeBeginPeriod(1);
    int code = host.run();
    timeEndPeriod(1);
    return code;
}
