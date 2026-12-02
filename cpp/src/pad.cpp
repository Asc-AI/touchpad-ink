#include "pad.h"

#include <setupapi.h>
#include <hidsdi.h>
#include <hidpi.h>

#include <cstdio>
#include <cwchar>

#include "paths.h"

namespace tpk {
namespace {

constexpr LONG kHidStatusSuccess = 0x00110000;
constexpr int kHidpInput = 0;

const GUID kHidInterfaceGuid = {
    0x4D1E55B2, 0xF16F, 0x11CF,
    {0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}};

struct Capability {
    int page = 0;
    int usage_min = 0;
    int usage_max = 0;
    int report_id = 0;
    int count = 0;
    int data_min = 0;
    int data_max = 0;
    int logical_min = 0;
    int logical_max = 0;
    int link = 0;
    bool is_range = false;
};

std::vector<std::pair<int, int>> occurrences(const Capability& cap) {
    std::vector<std::pair<int, int>> out;
    int count = std::max(1, cap.count);
    for (int i = 0; i < count; ++i) {
        int usage = cap.is_range ? cap.usage_min + i : cap.usage_min;
        int data_index = cap.data_min + i;
        if (cap.data_max != 0 && data_index > cap.data_max) {
            break;
        }
        out.emplace_back(usage, data_index);
    }
    return out;
}

std::vector<Field> fields_from(const Capability& cap) {
    std::vector<Field> out;
    if (!cap.page) {
        return out;
    }
    for (auto [usage, data_index] : occurrences(cap)) {
        Field field;
        field.page = cap.page;
        field.usage = usage;
        field.report_id = cap.report_id;
        field.data_index = data_index;
        field.logical_min = cap.logical_min;
        field.logical_max = cap.logical_max;
        field.link = cap.link;
        out.push_back(field);
    }
    return out;
}

Capability cap_from_value(const HIDP_VALUE_CAPS& caps) {
    Capability cap;
    cap.page = caps.UsagePage;
    cap.report_id = caps.ReportID;
    cap.count = caps.ReportCount;
    cap.logical_min = caps.LogicalMin;
    cap.logical_max = caps.LogicalMax;
    cap.link = caps.LinkCollection;
    cap.is_range = caps.IsRange != 0;
    if (caps.IsRange) {
        cap.usage_min = caps.Range.UsageMin;
        cap.usage_max = caps.Range.UsageMax;
        cap.data_min = caps.Range.DataIndexMin;
        cap.data_max = caps.Range.DataIndexMax;
    } else {
        cap.usage_min = cap.usage_max = caps.NotRange.Usage;
        cap.data_min = cap.data_max = caps.NotRange.DataIndex;
    }
    return cap;
}

Capability cap_from_button(const HIDP_BUTTON_CAPS& caps) {
    Capability cap;
    cap.page = caps.UsagePage;
    cap.report_id = caps.ReportID;
    cap.count = caps.ReportCount;
    cap.logical_min = 0;
    cap.logical_max = 1;
    cap.link = caps.LinkCollection;
    cap.is_range = caps.IsRange != 0;
    if (caps.IsRange) {
        cap.usage_min = caps.Range.UsageMin;
        cap.usage_max = caps.Range.UsageMax;
        cap.data_min = caps.Range.DataIndexMin;
        cap.data_max = caps.Range.DataIndexMax;
    } else {
        cap.usage_min = cap.usage_max = caps.NotRange.Usage;
        cap.data_min = cap.data_max = caps.NotRange.DataIndex;
    }
    return cap;
}

std::vector<ContactMap> contact_maps(const std::vector<Field>& fields) {
    std::map<FieldKey, std::vector<Field>> by_key;
    for (const Field& field : fields) {
        FieldKey key{field.page, field.usage};
        if (key == FieldKey{kPageDigitizer, kUsageContactId} ||
            key == FieldKey{kPageDigitizer, kUsageTipSwitch} ||
            key == FieldKey{kPageDigitizer, kUsageConfidence} ||
            key == FieldKey{kPageDesktop, kUsageX} ||
            key == FieldKey{kPageDesktop, kUsageY}) {
            by_key[key].push_back(field);
        }
    }
    if (by_key.find(FieldKey{kPageDesktop, kUsageX}) == by_key.end() ||
        by_key.find(FieldKey{kPageDesktop, kUsageY}) == by_key.end()) {
        return {};
    }
    size_t length = 0;
    for (const auto& [key, items] : by_key) {
        length = std::max(length, items.size());
    }
    std::vector<ContactMap> maps;
    for (size_t index = 0; index < length; ++index) {
        ContactMap indices;
        for (const auto& [key, items] : by_key) {
            const Field& chosen = index < items.size() ? items[index] : items.front();
            indices[key] = chosen.data_index;
        }
        maps.push_back(std::move(indices));
    }
    return maps;
}

std::optional<ReportLayout> build_report(int report_id,
                                         const std::vector<Field>& fields) {
    std::vector<const Field*> top;
    std::map<int, std::vector<const Field*>> links;
    for (const Field& field : fields) {
        if (field.link == 0) {
            top.push_back(&field);
        } else {
            links[field.link].push_back(&field);
        }
    }

    std::vector<ContactMap> contacts;
    std::vector<std::tuple<int, int, const std::vector<const Field*>*>> contact_links;
    for (const auto& [link, items] : links) {
        bool has_x = false;
        bool has_y = false;
        int min_index = INT32_MAX;
        for (const Field* item : items) {
            if (item->page == kPageDesktop && item->usage == kUsageX) {
                has_x = true;
            }
            if (item->page == kPageDesktop && item->usage == kUsageY) {
                has_y = true;
            }
            min_index = std::min(min_index, item->data_index);
        }
        if (has_x && has_y) {
            contact_links.emplace_back(min_index, link, &items);
        }
    }
    std::sort(contact_links.begin(), contact_links.end(),
              [](const auto& a, const auto& b) {
                  if (std::get<0>(a) != std::get<0>(b)) {
                      return std::get<0>(a) < std::get<0>(b);
                  }
                  return std::get<1>(a) < std::get<1>(b);
              });
    for (const auto& [min_index, link, items] : contact_links) {
        std::vector<Field> copied;
        copied.reserve(items->size());
        for (const Field* field : *items) {
            copied.push_back(*field);
        }
        auto maps = contact_maps(copied);
        contacts.insert(contacts.end(), maps.begin(), maps.end());
    }

    if (contacts.empty()) {
        std::vector<Field> copied;
        copied.reserve(top.size());
        for (const Field* field : top) {
            copied.push_back(*field);
        }
        contacts = contact_maps(copied);
    }
    if (contacts.empty()) {
        return std::nullopt;
    }

    const Field* first_x = nullptr;
    const Field* first_y = nullptr;
    for (const Field& field : fields) {
        if (!first_x && field.page == kPageDesktop && field.usage == kUsageX) {
            first_x = &field;
        }
        if (!first_y && field.page == kPageDesktop && field.usage == kUsageY) {
            first_y = &field;
        }
    }
    if (!first_x || !first_y) {
        return std::nullopt;
    }
    if (first_x->logical_max <= first_x->logical_min ||
        first_y->logical_max <= first_y->logical_min) {
        return std::nullopt;
    }

    auto top_index = [&](int page, int usage) -> int {
        for (const Field* item : top) {
            if (item->page == page && item->usage == usage) {
                return item->data_index;
            }
        }
        return -1;
    };

    ReportLayout layout;
    layout.report_id = report_id;
    layout.contacts = std::move(contacts);
    layout.count_index = top_index(kPageDigitizer, kUsageContactCount);
    layout.scan_index = top_index(kPageDigitizer, kUsageScanTime);
    layout.button_index = top_index(kPageButton, kUsageButton1);
    layout.x_min = first_x->logical_min;
    layout.x_max = first_x->logical_max;
    layout.y_min = first_y->logical_min;
    layout.y_max = first_y->logical_max;
    return layout;
}

std::optional<PadLayout> build_layout(int input_length,
                                      const std::vector<Capability>& values,
                                      const std::vector<Capability>& buttons) {
    if (input_length <= 0) {
        return std::nullopt;
    }
    std::map<int, std::vector<Field>> by_report;
    for (const Capability& cap : values) {
        auto fields = fields_from(cap);
        auto& bucket = by_report[cap.report_id];
        bucket.insert(bucket.end(), fields.begin(), fields.end());
    }
    for (const Capability& cap : buttons) {
        auto fields = fields_from(cap);
        auto& bucket = by_report[cap.report_id];
        bucket.insert(bucket.end(), fields.begin(), fields.end());
    }
    PadLayout layout;
    layout.input_length = input_length;
    for (const auto& [report_id, fields] : by_report) {
        auto report = build_report(report_id, fields);
        if (report) {
            layout.reports[report_id] = std::move(*report);
        }
    }
    if (layout.reports.empty()) {
        return std::nullopt;
    }
    for (const auto& [report_id, report] : layout.reports) {
        if (report_id != 0) {
            layout.uses_report_ids = true;
            break;
        }
    }
    return layout;
}

HANDLE open_query(const std::wstring& path) {
    HANDLE handle = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return nullptr;
    }
    return handle;
}

bool read_caps(HANDLE handle, PHIDP_PREPARSED_DATA& preparsed, HIDP_CAPS& caps) {
    preparsed = nullptr;
    if (!HidD_GetPreparsedData(handle, &preparsed) || !preparsed) {
        return false;
    }
    if (HidP_GetCaps(preparsed, &caps) != kHidStatusSuccess) {
        HidD_FreePreparsedData(preparsed);
        preparsed = nullptr;
        return false;
    }
    return true;
}

std::vector<Capability> read_capabilities(PHIDP_PREPARSED_DATA preparsed,
                                          const HIDP_CAPS& caps, bool buttons) {
    USHORT count = buttons ? caps.NumberInputButtonCaps
                           : caps.NumberInputValueCaps;
    if (!count) {
        return {};
    }
    std::vector<Capability> out;
    if (buttons) {
        std::vector<HIDP_BUTTON_CAPS> array(count);
        USHORT length = count;
        if (HidP_GetButtonCaps(HidP_Input, array.data(), &length, preparsed) !=
            kHidStatusSuccess) {
            return {};
        }
        for (USHORT i = 0; i < length; ++i) {
            out.push_back(cap_from_button(array[i]));
        }
    } else {
        std::vector<HIDP_VALUE_CAPS> array(count);
        USHORT length = count;
        if (HidP_GetValueCaps(HidP_Input, array.data(), &length, preparsed) !=
            kHidStatusSuccess) {
            return {};
        }
        for (USHORT i = 0; i < length; ++i) {
            out.push_back(cap_from_value(array[i]));
        }
    }
    return out;
}

std::wstring hid_string(HANDLE handle, bool product) {
    wchar_t buffer[256] = {};
    BOOLEAN ok = product
                     ? HidD_GetProductString(handle, buffer, sizeof(buffer))
                     : HidD_GetManufacturerString(handle, buffer, sizeof(buffer));
    if (!ok) {
        return {};
    }
    return buffer;
}

struct HidEntry {
    std::wstring path;
    int vendor_id = 0;
    int product_id = 0;
    std::wstring product;
    std::wstring manufacturer;
};

std::vector<HidEntry> enumerate_pads() {
    std::vector<HidEntry> entries;
    HDEVINFO info = SetupDiGetClassDevsW(&kHidInterfaceGuid, nullptr, nullptr,
                                         DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (info == INVALID_HANDLE_VALUE) {
        return entries;
    }
    DWORD index = 0;
    while (true) {
        SP_DEVICE_INTERFACE_DATA iface = {};
        iface.cbSize = sizeof(iface);
        if (!SetupDiEnumDeviceInterfaces(info, nullptr, &kHidInterfaceGuid,
                                         index++, &iface)) {
            break;
        }
        DWORD needed = 0;
        SetupDiGetDeviceInterfaceDetailW(info, &iface, nullptr, 0, &needed,
                                         nullptr);
        if (needed == 0) {
            continue;
        }
        std::vector<BYTE> storage(needed);
        auto* detail =
            reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(info, &iface, detail, needed,
                                              nullptr, nullptr)) {
            continue;
        }
        std::wstring path = detail->DevicePath;
        HANDLE handle = open_query(path);
        if (!handle) {
            continue;
        }
        PHIDP_PREPARSED_DATA preparsed = nullptr;
        HIDP_CAPS caps = {};
        if (!read_caps(handle, preparsed, caps)) {
            CloseHandle(handle);
            continue;
        }
        bool is_ptp = caps.UsagePage == kPageDigitizer &&
                      caps.Usage == kUsageTouchpad;
        HidD_FreePreparsedData(preparsed);
        if (!is_ptp) {
            CloseHandle(handle);
            continue;
        }
        HIDD_ATTRIBUTES attributes = {};
        attributes.Size = sizeof(attributes);
        HidD_GetAttributes(handle, &attributes);
        HidEntry entry;
        entry.path = path;
        entry.vendor_id = attributes.VendorID;
        entry.product_id = attributes.ProductID;
        entry.product = hid_string(handle, true);
        entry.manufacturer = hid_string(handle, false);
        entries.push_back(std::move(entry));
        CloseHandle(handle);
    }
    SetupDiDestroyDeviceInfoList(info);
    return entries;
}

std::wstring env_override() {
    DWORD size = GetEnvironmentVariableW(L"TOUCHPAD_INK_DEVICE", nullptr, 0);
    if (!size) {
        return {};
    }
    std::wstring value(size, L'\0');
    DWORD written = GetEnvironmentVariableW(L"TOUCHPAD_INK_DEVICE", value.data(), size);
    value.resize(written);
    return value;
}

bool matches_override(const PadDevice& device, const std::wstring& override_tag) {
    if (override_tag.empty()) {
        return true;
    }
    std::wstring wanted = lower_w(override_tag);
    wchar_t tag[32];
    swprintf_s(tag, L"%04x:%04x", device.vendor_id, device.product_id);
    if (wanted == tag) {
        return true;
    }
    return lower_w(device.path).find(wanted) != std::wstring::npos;
}

PadInfo g_info;
std::optional<PadDevice> g_pad;
std::vector<std::wstring> g_errors;
std::wstring g_label;
bool g_configured = false;

}  // namespace

std::optional<Frame> ReportLayout::parse(
    const std::unordered_map<int, uint32_t>& values,
    const std::vector<uint8_t>& raw) const {
    int count = 0;
    if (count_index < 0) {
        count = 1;
    } else {
        auto it = values.find(count_index);
        count = it == values.end() ? 0 : static_cast<int>(it->second);
    }
    count = std::max(0, std::min(count, static_cast<int>(contacts.size())));
    Frame frame;
    frame.t = 0.0;
    frame.scan = 0;
    frame.count = count;
    frame.buttons = 0;
    frame.hex = bytes_hex(raw);
    for (int slot = 0; slot < count; ++slot) {
        const ContactMap& indices = contacts[slot];
        auto value_of = [&](const FieldKey& key, int fallback) {
            auto index = indices.find(key);
            if (index == indices.end()) {
                return fallback;
            }
            auto value = values.find(index->second);
            return value == values.end() ? fallback : static_cast<int>(value->second);
        };
        bool has_tip = indices.find(FieldKey{kPageDigitizer, kUsageTipSwitch}) !=
                       indices.end();
        bool has_confidence =
            indices.find(FieldKey{kPageDigitizer, kUsageConfidence}) != indices.end();
        Contact contact;
        contact.slot = slot;
        contact.id = value_of({kPageDigitizer, kUsageContactId}, 0);
        int tip_value = has_tip ? value_of({kPageDigitizer, kUsageTipSwitch}, 0) : 1;
        int confidence_value =
            has_confidence ? value_of({kPageDigitizer, kUsageConfidence}, 0) : 1;
        contact.tip = tip_value != 0;
        contact.confidence = confidence_value != 0;
        contact.x = value_of({kPageDesktop, kUsageX}, x_min) - x_min;
        contact.y = value_of({kPageDesktop, kUsageY}, y_min) - y_min;
        contact.flags = ((contact.id & 7) << 2) | (contact.tip ? 2 : 0) |
                        (contact.confidence ? 1 : 0);
        frame.contacts.push_back(contact);
    }
    if (scan_index >= 0) {
        auto it = values.find(scan_index);
        frame.scan = it == values.end() ? 0 : static_cast<int>(it->second);
    }
    if (button_index >= 0) {
        auto it = values.find(button_index);
        frame.buttons = it == values.end() ? 0 : static_cast<int>(it->second);
    }
    return frame;
}

const ReportLayout& PadLayout::primary() const {
    auto best = reports.begin();
    for (auto it = reports.begin(); it != reports.end(); ++it) {
        if (it->second.max_contacts() > best->second.max_contacts()) {
            best = it;
        }
    }
    return best->second;
}

int PadLayout::max_contacts() const {
    return reports.empty() ? 0 : primary().max_contacts();
}
int PadLayout::x_min() const { return reports.empty() ? 0 : primary().x_min; }
int PadLayout::x_max() const { return reports.empty() ? 0 : primary().x_max; }
int PadLayout::y_min() const { return reports.empty() ? 0 : primary().y_min; }
int PadLayout::y_max() const { return reports.empty() ? 0 : primary().y_max; }
int PadLayout::width() const { return x_max() - x_min(); }
int PadLayout::height() const { return y_max() - y_min(); }

std::wstring PadDevice::describe() const {
    std::wstring label = product.empty() ? L"touchpad" : product;
    size_t hash = path.find_last_of(L'#');
    std::wstring tail = hash == std::wstring::npos ? path : path.substr(hash + 1);
    wchar_t buffer[512];
    swprintf_s(buffer, L"%s %04X:%04X %s report=%d contacts=%d range=%dx%d",
               label.c_str(), vendor_id, product_id, tail.c_str(),
               layout.input_length, max_contacts(), max_x(), max_y());
    return buffer;
}

HidReader::HidReader(const PadDevice& device) : device_(device) {
    handle_ = open_query(device_.path);
    if (!handle_) {
        return;
    }
    HIDP_CAPS caps = {};
    if (!read_caps(handle_, preparsed_, caps)) {
        CloseHandle(handle_);
        handle_ = nullptr;
        return;
    }
    int limit = std::max(64, static_cast<int>(caps.NumberInputDataIndices) + 8);
    limit_ = static_cast<USHORT>(std::min(limit, 4096));
}

HidReader::~HidReader() {
    if (preparsed_) {
        HidD_FreePreparsedData(preparsed_);
    }
    if (handle_) {
        CloseHandle(handle_);
    }
}

std::optional<Frame> HidReader::read(const std::vector<uint8_t>& report) {
    if (!ok() || report.empty() ||
        static_cast<int>(report.size()) != device_.layout.input_length) {
        return std::nullopt;
    }
    int report_id = 0;
    if (device_.layout.uses_report_ids) {
        report_id = report[0];
    }
    auto layout_it = device_.layout.reports.find(report_id);
    if (layout_it == device_.layout.reports.end()) {
        return std::nullopt;
    }
    std::vector<HIDP_DATA> data(limit_);
    ULONG length = limit_;
    std::vector<uint8_t> buffer = report;
    NTSTATUS status = HidP_GetData(
        HidP_Input, data.data(), &length, preparsed_,
        reinterpret_cast<PCHAR>(buffer.data()), static_cast<ULONG>(buffer.size()));
    if (status != kHidStatusSuccess) {
        return std::nullopt;
    }
    std::unordered_map<int, uint32_t> values;
    for (ULONG i = 0; i < length; ++i) {
        values[data[i].DataIndex] = data[i].RawValue;
    }
    return layout_it->second.parse(values, report);
}

std::optional<PadDevice> load_device(const std::wstring& path,
                                     const std::wstring& product,
                                     int vendor_id, int product_id,
                                     std::wstring& error) {
    if (path.empty()) {
        error = L"设备没有路径";
        return std::nullopt;
    }
    HANDLE handle = open_query(path);
    if (!handle) {
        error = L"无法打开设备";
        return std::nullopt;
    }
    PHIDP_PREPARSED_DATA preparsed = nullptr;
    HIDP_CAPS caps = {};
    if (!read_caps(handle, preparsed, caps)) {
        CloseHandle(handle);
        error = L"无法读取 HID caps";
        return std::nullopt;
    }
    bool is_ptp = caps.UsagePage == kPageDigitizer && caps.Usage == kUsageTouchpad;
    if (!is_ptp) {
        HidD_FreePreparsedData(preparsed);
        CloseHandle(handle);
        error = L"不是 0x0D/0x05 触控板集合";
        return std::nullopt;
    }
    auto values = read_capabilities(preparsed, caps, false);
    auto buttons = read_capabilities(preparsed, caps, true);
    auto layout = build_layout(caps.InputReportByteLength, values, buttons);
    HidD_FreePreparsedData(preparsed);
    CloseHandle(handle);
    if (!layout) {
        error = L"报告里没有可用的触点字段";
        return std::nullopt;
    }
    PadDevice device;
    device.path = path;
    device.layout = std::move(*layout);
    device.vendor_id = vendor_id;
    device.product_id = product_id;
    device.product = product;
    return device;
}

std::optional<PadDevice> discover_pad(std::vector<std::wstring>& errors,
                                      std::wstring override_tag) {
    errors.clear();
    auto entries = enumerate_pads();
    std::vector<PadDevice> candidates;
    std::unordered_set<std::wstring> seen;
    for (const HidEntry& entry : entries) {
        if (!seen.insert(entry.path).second) {
            continue;
        }
        std::wstring error;
        auto device = load_device(entry.path, entry.product, entry.vendor_id,
                                  entry.product_id, error);
        if (!device) {
            errors.push_back((entry.product.empty() ? L"touchpad" : entry.product) +
                             L": " + error);
            continue;
        }
        device->manufacturer = entry.manufacturer;
        candidates.push_back(std::move(*device));
    }
    if (!override_tag.empty()) {
        std::vector<PadDevice> filtered;
        for (auto& device : candidates) {
            if (matches_override(device, override_tag)) {
                filtered.push_back(std::move(device));
            }
        }
        candidates = std::move(filtered);
    }
    if (candidates.empty()) {
        return std::nullopt;
    }
    return candidates.front();
}

const PadInfo& pad_info() {
    return g_info;
}

void configure_pad() {
    if (g_configured) {
        return;
    }
    g_configured = true;
    std::vector<std::wstring> errors;
    auto device = discover_pad(errors, env_override());
    g_errors = std::move(errors);
    if (device) {
        g_pad = std::move(*device);
        g_info.max_x = g_pad->max_x();
        g_info.max_y = g_pad->max_y();
        g_info.max_contacts = std::max(1, g_pad->max_contacts());
        g_label = g_pad->describe();
    } else {
        g_label = L"touchpad";
    }
}

const std::optional<PadDevice>& configured_pad() {
    return g_pad;
}

const std::vector<std::wstring>& configured_errors() {
    return g_errors;
}

std::wstring configured_device_label() {
    return g_label;
}

}  // namespace tpk
