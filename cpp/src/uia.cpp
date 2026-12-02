#include "uia.h"

#include <imm.h>

#include <oleauto.h>

#include <array>
#include <cstdio>

#include "log.h"

#pragma comment(lib, "uiautomationcore.lib")
#pragma comment(lib, "oleaut32.lib")

namespace tpk {
namespace {

ComPtr<IUIAutomation> g_uia;
bool g_uia_failed = false;

const wchar_t* kOnenoteProcess = L"onenote";
const wchar_t* kSlideProcesses[] = {L"powerpnt.exe", L"wpp.exe", L"pptview.exe"};
const wchar_t* kShowClasses[] = {L"screenclass"};
const wchar_t* kBrowserProcesses[] = {
    L"chrome.exe",  L"msedge.exe", L"firefox.exe", L"brave.exe",
    L"opera.exe",   L"vivaldi.exe", L"chromium.exe", L"iexplore.exe",
    L"360se.exe",   L"360chrome.exe", L"qqbrowser.exe", L"sogouexplorer.exe"};
const wchar_t* kChatProcesses[] = {L"qq.exe", L"qqnt.exe"};
const wchar_t* kEditTokens[] = {L"edit", L"scintilla"};
constexpr wchar_t kWechatProcess[] = L"weixin.exe";
constexpr wchar_t kQtSuffix[] = L"qwindowicon";

bool equals_any(const std::wstring& value, const wchar_t* const* items,
                size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (value == items[i]) {
            return true;
        }
    }
    return false;
}

bool contains_any(const std::wstring& value, const wchar_t* const* items,
                  size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (value.find(items[i]) != std::wstring::npos) {
            return true;
        }
    }
    return false;
}

std::optional<CaretBounds> caret_from_rects(
    const std::vector<std::array<double, 4>>& rects, const std::wstring& text) {
    if (rects.empty()) {
        return std::nullopt;
    }
    const auto& last = rects.back();
    double left = last[0];
    double top = last[1];
    double width = last[2];
    double height = last[3];
    if (height <= 0.0) {
        return std::nullopt;
    }
    CaretBounds bounds;
    if (!text.empty()) {
        bounds.x = static_cast<int>(left + width);
        bounds.y = static_cast<int>(top + height);
        bounds.height = static_cast<int>(height);
        return bounds;
    }
    if (width >= 0.0 && width <= 8.0) {
        bounds.x = static_cast<int>(left + width);
        bounds.y = static_cast<int>(top + height);
        bounds.height = static_cast<int>(height);
        return bounds;
    }
    double line = std::min(height, 32.0);
    bounds.x = static_cast<int>(left + 1.0);
    bounds.y = static_cast<int>(top + line);
    bounds.height = static_cast<int>(line);
    return bounds;
}

std::vector<std::array<double, 4>> safe_rects(SAFEARRAY* array) {
    std::vector<std::array<double, 4>> rects;
    if (!array) {
        return rects;
    }
    LONG low = 0;
    LONG high = 0;
    if (FAILED(SafeArrayGetLBound(array, 1, &low)) ||
        FAILED(SafeArrayGetUBound(array, 1, &high))) {
        SafeArrayDestroy(array);
        return rects;
    }
    LONG count = high - low + 1;
    if (count < 4) {
        SafeArrayDestroy(array);
        return rects;
    }
    double* data = nullptr;
    if (FAILED(SafeArrayAccessData(array, reinterpret_cast<void**>(&data))) ||
        !data) {
        SafeArrayDestroy(array);
        return rects;
    }
    for (LONG index = 0; index + 3 < count; index += 4) {
        rects.push_back({data[index], data[index + 1], data[index + 2],
                         data[index + 3]});
    }
    SafeArrayUnaccessData(array);
    SafeArrayDestroy(array);
    return rects;
}

std::optional<CaretBounds> element_caret(IUIAutomationElement* element) {
    if (!element) {
        return std::nullopt;
    }
    ComPtr<IUIAutomationTextPattern> pattern;
    if (FAILED(element->GetCurrentPatternAs(
            UIA_TextPatternId, IID_PPV_ARGS(pattern.GetAddressOf()))) ||
        !pattern) {
        return std::nullopt;
    }
    ComPtr<IUIAutomationTextRangeArray> ranges;
    if (FAILED(pattern->GetSelection(ranges.GetAddressOf())) || !ranges) {
        return std::nullopt;
    }
    int length = 0;
    if (FAILED(ranges->get_Length(&length)) || length < 1) {
        return std::nullopt;
    }
    ComPtr<IUIAutomationTextRange> range;
    if (FAILED(ranges->GetElement(length - 1, range.GetAddressOf())) || !range) {
        return std::nullopt;
    }
    SAFEARRAY* array = nullptr;
    if (FAILED(range->GetBoundingRectangles(&array))) {
        return std::nullopt;
    }
    auto rects = safe_rects(array);
    BSTR bstr = nullptr;
    std::wstring text;
    if (SUCCEEDED(range->GetText(-1, &bstr)) && bstr) {
        text.assign(bstr, SysStringLen(bstr));
        SysFreeString(bstr);
    }
    return caret_from_rects(rects, text);
}

std::optional<CaretBounds> caret_from_element(IUIAutomationElement* element,
                                              DWORD pid) {
    if (!element) {
        return std::nullopt;
    }
    if (pid && element_process_id(element) != pid) {
        return std::nullopt;
    }
    auto bounds = element_caret(element);
    if (!bounds) {
        return std::nullopt;
    }
    if (bounds->height < 1 || bounds->height > 400 || bounds->x <= -100000 ||
        bounds->x >= 100000 || bounds->y <= -100000 || bounds->y >= 100000) {
        return std::nullopt;
    }
    return bounds;
}

}  // namespace

bool uia_init() {
    if (g_uia) {
        return true;
    }
    if (g_uia_failed) {
        return false;
    }
    HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(init) && init != RPC_E_CHANGED_MODE) {
        g_uia_failed = true;
        return false;
    }
    ComPtr<IUIAutomation> automation_ptr;
    HRESULT result = CoCreateInstance(
        __uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(automation_ptr.GetAddressOf()));
    if (FAILED(result) || !automation_ptr) {
        g_uia_failed = true;
        return false;
    }
    g_uia = std::move(automation_ptr);
    return true;
}

ComPtr<IUIAutomation> automation() {
    if (!uia_init()) {
        return nullptr;
    }
    return g_uia;
}

ComPtr<IUIAutomationElement> focused_element() {
    auto uia = automation();
    if (!uia) {
        return nullptr;
    }
    ComPtr<IUIAutomationElement> element;
    if (FAILED(uia->GetFocusedElement(element.GetAddressOf())) || !element) {
        return nullptr;
    }
    return element;
}

ComPtr<IUIAutomationElement> focused_editable(DWORD pid) {
    auto element = focused_element();
    if (!element) {
        return nullptr;
    }
    if (pid && element_process_id(element.Get()) != pid) {
        return nullptr;
    }
    int type = element_control_type(element.Get());
    if (type != kUiaEdit && type != kUiaDocument) {
        return nullptr;
    }
    return element;
}

ComPtr<IUIAutomationElement> find_editable(HWND target) {
    auto uia = automation();
    if (!uia || !target) {
        return nullptr;
    }
    ComPtr<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandle(target, root.GetAddressOf())) || !root) {
        return nullptr;
    }
    const int types[] = {kUiaDocument, kUiaEdit};
    for (int type : types) {
        VARIANT value;
        VariantInit(&value);
        value.vt = VT_I4;
        value.lVal = type;
        ComPtr<IUIAutomationCondition> condition;
        if (FAILED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId,
                                                value,
                                                condition.GetAddressOf())) ||
            !condition) {
            continue;
        }
        ComPtr<IUIAutomationElement> found;
        if (SUCCEEDED(root->FindFirst(TreeScope_Descendants, condition.Get(),
                                      found.GetAddressOf())) &&
            found) {
            return found;
        }
    }
    return nullptr;
}

ComPtr<IUIAutomationElement> find_edit(HWND target) {
    auto uia = automation();
    if (!uia || !target) {
        return nullptr;
    }
    ComPtr<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandle(target, root.GetAddressOf())) || !root) {
        return nullptr;
    }
    VARIANT value;
    VariantInit(&value);
    value.vt = VT_I4;
    value.lVal = kUiaEdit;
    ComPtr<IUIAutomationCondition> condition;
    if (FAILED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, value,
                                            condition.GetAddressOf())) ||
        !condition) {
        return nullptr;
    }
    ComPtr<IUIAutomationElement> found;
    if (SUCCEEDED(root->FindFirst(TreeScope_Descendants, condition.Get(),
                                  found.GetAddressOf())) &&
        found) {
        return found;
    }
    return nullptr;
}

bool read_element_text(IUIAutomationElement* element, std::wstring& out) {
    out.clear();
    if (!element) {
        return false;
    }
    ComPtr<IUIAutomationTextPattern> pattern;
    if (FAILED(element->GetCurrentPatternAs(
            UIA_TextPatternId, IID_PPV_ARGS(pattern.GetAddressOf()))) ||
        !pattern) {
        return false;
    }
    ComPtr<IUIAutomationTextRange> range;
    if (FAILED(pattern->get_DocumentRange(range.GetAddressOf())) || !range) {
        return false;
    }
    BSTR bstr = nullptr;
    if (FAILED(range->GetText(-1, &bstr))) {
        if (bstr) {
            SysFreeString(bstr);
        }
        return false;
    }
    if (!bstr) {
        return false;
    }
    out.assign(bstr, SysStringLen(bstr));
    SysFreeString(bstr);
    return true;
}

bool set_focus(IUIAutomationElement* element) {
    if (!element) {
        return false;
    }
    return SUCCEEDED(element->SetFocus());
}

int element_control_type(IUIAutomationElement* element) {
    if (!element) {
        return 0;
    }
    VARIANT value;
    VariantInit(&value);
    if (FAILED(element->GetCurrentPropertyValue(UIA_ControlTypePropertyId,
                                                &value))) {
        return 0;
    }
    int result = value.vt == VT_I4 ? value.lVal : 0;
    VariantClear(&value);
    return result;
}

DWORD element_process_id(IUIAutomationElement* element) {
    if (!element) {
        return 0;
    }
    VARIANT value;
    VariantInit(&value);
    if (FAILED(element->GetCurrentPropertyValue(UIA_ProcessIdPropertyId,
                                                &value))) {
        return 0;
    }
    DWORD result = value.vt == VT_I4 ? static_cast<DWORD>(value.lVal) : 0;
    VariantClear(&value);
    return result;
}

int focus_control_type() {
    auto element = focused_element();
    if (!element) {
        return 0;
    }
    return element_control_type(element.Get());
}

int point_control_type() {
    auto uia = automation();
    if (!uia) {
        return 0;
    }
    POINT point = cursor_pos();
    ComPtr<IUIAutomationElement> element;
    if (FAILED(uia->ElementFromPoint(point, element.GetAddressOf())) || !element) {
        return 0;
    }
    return element_control_type(element.Get());
}

std::wstring uia_label(int control_type) {
    switch (control_type) {
        case 50000: return L"Button";
        case 50001: return L"Calendar";
        case 50002: return L"CheckBox";
        case 50003: return L"ComboBox";
        case kUiaEdit: return L"Edit";
        case 50005: return L"Hyperlink";
        case 50006: return L"Image";
        case 50007: return L"ListItem";
        case 50008: return L"List";
        case 50009: return L"Menu";
        case 50010: return L"MenuBar";
        case 50011: return L"MenuItem";
        case 50012: return L"ProgressBar";
        case 50013: return L"RadioButton";
        case 50014: return L"ScrollBar";
        case 50015: return L"Slider";
        case 50016: return L"Spinner";
        case 50017: return L"StatusBar";
        case 50018: return L"Tab";
        case 50019: return L"TabItem";
        case 50020: return L"Text";
        case 50021: return L"ToolBar";
        case 50022: return L"ToolTip";
        case 50023: return L"Tree";
        case 50024: return L"TreeItem";
        case 50025: return L"Custom";
        case 50026: return L"Group";
        case 50027: return L"Thumb";
        case 50028: return L"DataGrid";
        case 50029: return L"DataItem";
        case kUiaDocument: return L"Document";
        case 50031: return L"SplitButton";
        case 50032: return L"Window";
        case 50033: return L"Pane";
        case 50034: return L"Header";
        case 50035: return L"HeaderItem";
        case 50036: return L"Table";
        case 50037: return L"TitleBar";
        case 50038: return L"Separator";
        default: return control_type ? std::to_wstring(control_type) : L"-";
    }
}

std::wstring control_type_text(int control_type) {
    return uia_label(control_type);
}

DWORD process_id(HWND hwnd) {
    DWORD pid = 0;
    if (!hwnd) {
        return 0;
    }
    GetWindowThreadProcessId(hwnd, &pid);
    return pid;
}

std::wstring process_name(HWND hwnd) {
    DWORD pid = process_id(hwnd);
    if (!pid) {
        return {};
    }
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        return {};
    }
    wchar_t buffer[1024];
    DWORD size = static_cast<DWORD>(std::size(buffer));
    std::wstring path;
    if (QueryFullProcessImageNameW(process, 0, buffer, &size)) {
        path.assign(buffer, size);
    }
    CloseHandle(process);
    return basename_of(path);
}

std::wstring window_class(HWND hwnd) {
    wchar_t buffer[256] = {};
    if (!hwnd || !GetClassNameW(hwnd, buffer, static_cast<int>(std::size(buffer)))) {
        return {};
    }
    return buffer;
}

HWND resolve_uwp(HWND hwnd) {
    if (!hwnd || lower_w(window_class(hwnd)) != L"applicationframewindow") {
        return hwnd;
    }
    struct Search {
        HWND found = nullptr;
    } search;
    EnumChildWindows(
        hwnd,
        [](HWND child, LPARAM param) -> BOOL {
            auto* state = reinterpret_cast<Search*>(param);
            if (lower_w(window_class(child)) == L"windows.ui.core.corewindow") {
                state->found = child;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.found ? search.found : hwnd;
}

bool is_fullscreen(HWND hwnd) {
    if (!hwnd) {
        return false;
    }
    RECT rect = {};
    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    if (!GetWindowRect(hwnd, &rect) || !monitor ||
        !GetMonitorInfoW(monitor, &info)) {
        return false;
    }
    const RECT& full = info.rcMonitor;
    return std::abs(rect.left - full.left) <= 2 &&
           std::abs(rect.top - full.top) <= 2 &&
           std::abs(rect.right - full.right) <= 2 &&
           std::abs(rect.bottom - full.bottom) <= 2;
}

bool caret_present(HWND foreground) {
    GUITHREADINFO info = {};
    info.cbSize = sizeof(info);
    if (!GetGUIThreadInfo(0, &info) || !info.hwndCaret) {
        return false;
    }
    if (!IsWindow(info.hwndCaret)) {
        return false;
    }
    HWND root = GetAncestor(info.hwndCaret, GA_ROOT);
    return !(foreground && root && root != foreground);
}

bool focus_is_edit(HWND foreground) {
    GUITHREADINFO info = {};
    info.cbSize = sizeof(info);
    HWND focus = foreground;
    if (GetGUIThreadInfo(0, &info) && info.hwndFocus) {
        focus = info.hwndFocus;
    }
    std::wstring name = lower_w(window_class(focus));
    return contains_any(name, kEditTokens, std::size(kEditTokens));
}

bool ime_composing(HWND hwnd) {
    if (!hwnd) {
        hwnd = GetForegroundWindow();
    }
    if (!hwnd) {
        return false;
    }
    HIMC context = ImmGetContext(hwnd);
    if (!context) {
        return false;
    }
    LONG length = ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0);
    ImmReleaseContext(hwnd, context);
    return length > 0;
}

std::optional<CaretBounds> caret_bounds(HWND hwnd) {
    auto uia = automation();
    if (!uia) {
        return std::nullopt;
    }
    HWND target = hwnd ? hwnd : GetForegroundWindow();
    DWORD pid = target ? process_id(resolve_uwp(target)) : 0;
    auto element = focused_element();
    if (element) {
        auto bounds = caret_from_element(element.Get(), pid);
        if (bounds) {
            return bounds;
        }
    }
    POINT point = cursor_pos();
    ComPtr<IUIAutomationElement> under;
    if (FAILED(uia->ElementFromPoint(point, under.GetAddressOf())) || !under) {
        return std::nullopt;
    }
    return caret_from_element(under.Get(), pid);
}

bool process_matches(HWND hwnd, const std::wstring& expected) {
    std::wstring name = process_name(resolve_uwp(hwnd));
    std::wstring wanted = lower_w(expected);
    return !name.empty() && !wanted.empty() &&
           (name == wanted || name.starts_with(wanted));
}

std::wstring classify(const std::wstring& process,
                      const std::wstring& class_name, bool fullscreen,
                      bool caret, bool edit, int uia) {
    std::wstring name = basename_of(process);
    if (name.starts_with(kOnenoteProcess)) {
        return L"note";
    }
    if (equals_any(name, kSlideProcesses, std::size(kSlideProcesses)) &&
        (equals_any(lower_w(class_name), kShowClasses, std::size(kShowClasses)) ||
         fullscreen)) {
        return L"ppt";
    }
    std::wstring cls = lower_w(class_name);
    if (equals_any(name, kChatProcesses, std::size(kChatProcesses)) &&
        cls == L"chrome_widgetwin_1") {
        return L"typing";
    }
    if (name == kWechatProcess && cls.starts_with(L"qt") &&
        cls.ends_with(kQtSuffix)) {
        return L"typing";
    }
    if (caret || edit || uia == kUiaEdit) {
        return L"typing";
    }
    if (uia == kUiaDocument &&
        !equals_any(name, kBrowserProcesses, std::size(kBrowserProcesses))) {
        return L"typing";
    }
    return {};
}

std::wstring foreground_kind(ForegroundInfo* details, bool quiet) {
    HWND hwnd = GetForegroundWindow();
    if (!hwnd || IsIconic(hwnd)) {
        return {};
    }
    HWND target = resolve_uwp(hwnd);
    DWORD pid = process_id(target);
    if (pid && pid == GetCurrentProcessId()) {
        return {};
    }
    std::wstring process = process_name(target);
    std::wstring cls = window_class(target);
    bool fullscreen = is_fullscreen(hwnd);
    std::wstring kind = classify(process, cls, fullscreen);
    bool caret = false;
    bool edit = false;
    int uia = 0;
    std::wstring source;
    if (kind.empty()) {
        caret = caret_present(target);
        edit = focus_is_edit(target);
        if (!caret && !edit) {
            uia = focus_control_type();
            source = L"focus";
            if (uia != kUiaEdit && uia != kUiaDocument) {
                int pointed = point_control_type();
                if (pointed) {
                    uia = pointed;
                    source = L"point";
                }
            }
        }
        kind = classify(process, cls, fullscreen, caret, edit, uia);
    }
    if (details) {
        details->process = process;
        details->class_name = cls;
        details->fullscreen = fullscreen;
        details->caret = caret;
        details->edit = edit;
        details->uia = uia;
        details->source = source;
    }
    if (!quiet) {
        std::wstring line =
            L"auto: " + (process.empty() ? std::wstring(L"-") : process) +
            L" / " + (cls.empty() ? std::wstring(L"-") : cls) +
            L" fullscreen=" + (fullscreen ? L"True" : L"False") +
            L" caret=" + (caret ? L"True" : L"False") +
            L" edit=" + (edit ? L"True" : L"False") +
            L" uia=" + uia_label(uia) +
            (source.empty() ? L"" : L"@" + source) + L" -> " +
            (kind.empty() ? std::wstring(L"no view") : kind);
        log_auto(line);
    }
    return kind;
}

std::wstring describe_window(HWND hwnd, bool probe_uia) {
    if (!hwnd || !IsWindow(hwnd)) {
        wchar_t buffer[64];
        swprintf_s(buffer, L"hwnd=%llu gone",
                   static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(hwnd)));
        return buffer;
    }
    DWORD pid = 0;
    DWORD thread = GetWindowThreadProcessId(hwnd, &pid);
    wchar_t buffer[1024];
    swprintf_s(buffer,
               L"hwnd=%llu pid=%lu %s/%s",
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(hwnd)),
               pid, process_name(hwnd).c_str(), window_class(hwnd).c_str());
    std::wstring line = buffer;
    if (thread) {
        GUITHREADINFO info = {};
        info.cbSize = sizeof(info);
        if (GetGUIThreadInfo(thread, &info)) {
            swprintf_s(buffer, L"focus=%llu/%s",
                       static_cast<unsigned long long>(
                           reinterpret_cast<uintptr_t>(info.hwndFocus)),
                       window_class(info.hwndFocus).c_str());
            line += L" ";
            line += buffer;
        }
    }
    line += L" composing=";
    line += ime_composing(hwnd) ? L"True" : L"False";
    if (probe_uia) {
        line += L" uia=";
        line += uia_label(focus_control_type());
    }
    return line;
}

}  // namespace tpk
