#pragma once

#include "common.h"

#include <ole2.h>

#include <UIAutomation.h>
#include <wrl/client.h>

namespace tpk {

using Microsoft::WRL::ComPtr;

constexpr int kUiaEdit = 50004;
constexpr int kUiaDocument = 50030;

struct CaretBounds {
    int x = 0;
    int y = 0;
    int height = 0;
};

struct ForegroundInfo {
    std::wstring process;
    std::wstring class_name;
    bool fullscreen = false;
    bool caret = false;
    bool edit = false;
    int uia = 0;
    std::wstring source;
};

bool uia_init();
ComPtr<IUIAutomation> automation();
ComPtr<IUIAutomationElement> focused_element();
ComPtr<IUIAutomationElement> focused_editable(DWORD pid);
ComPtr<IUIAutomationElement> find_editable(HWND target);
ComPtr<IUIAutomationElement> find_edit(HWND target);
bool read_element_text(IUIAutomationElement* element, std::wstring& out);
bool set_focus(IUIAutomationElement* element);
int element_control_type(IUIAutomationElement* element);
DWORD element_process_id(IUIAutomationElement* element);
int focus_control_type();
int point_control_type();
std::wstring uia_label(int control_type);
std::wstring control_type_text(int control_type);

std::wstring process_name(HWND hwnd);
std::wstring window_class(HWND hwnd);
DWORD process_id(HWND hwnd);
HWND resolve_uwp(HWND hwnd);
bool is_fullscreen(HWND hwnd);
bool caret_present(HWND foreground);
bool focus_is_edit(HWND foreground);
bool ime_composing(HWND hwnd);
std::optional<CaretBounds> caret_bounds(HWND hwnd);
bool process_matches(HWND hwnd, const std::wstring& expected);

std::wstring classify(const std::wstring& process,
                      const std::wstring& class_name, bool fullscreen,
                      bool caret = false, bool edit = false, int uia = 0);
std::wstring foreground_kind(ForegroundInfo* details = nullptr,
                             bool quiet = false);
std::wstring describe_window(HWND hwnd, bool probe_uia = false);

}  // namespace tpk
