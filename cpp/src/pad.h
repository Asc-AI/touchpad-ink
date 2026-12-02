#pragma once

#include "common.h"

#include <hidsdi.h>

namespace tpk {

constexpr int kPageDigitizer = 0x0D;
constexpr int kPageDesktop = 0x01;
constexpr int kPageButton = 0x09;
constexpr int kUsageTouchpad = 0x05;
constexpr int kUsageContactId = 0x51;
constexpr int kUsageTipSwitch = 0x42;
constexpr int kUsageConfidence = 0x47;
constexpr int kUsageContactCount = 0x54;
constexpr int kUsageScanTime = 0x56;
constexpr int kUsageX = 0x30;
constexpr int kUsageY = 0x31;
constexpr int kUsageButton1 = 0x01;

constexpr int kDefaultMaxX = 1332;
constexpr int kDefaultMaxY = 828;
constexpr int kDefaultMaxContacts = 5;

struct PadInfo {
    int max_x = kDefaultMaxX;
    int max_y = kDefaultMaxY;
    int max_contacts = kDefaultMaxContacts;
};

struct Field {
    int page = 0;
    int usage = 0;
    int report_id = 0;
    int data_index = 0;
    int logical_min = 0;
    int logical_max = 0;
    int link = 0;
};

using FieldKey = std::pair<int, int>;

using ContactMap = std::map<FieldKey, int>;

struct ReportLayout {
    int report_id = 0;
    std::vector<ContactMap> contacts;
    int count_index = -1;
    int scan_index = -1;
    int button_index = -1;
    int x_min = 0;
    int x_max = 0;
    int y_min = 0;
    int y_max = 0;

    int max_contacts() const { return static_cast<int>(contacts.size()); }
    int width() const { return x_max - x_min; }
    int height() const { return y_max - y_min; }
    std::optional<Frame> parse(const std::unordered_map<int, uint32_t>& values,
                               const std::vector<uint8_t>& raw) const;
};

class PadLayout {
public:
    std::map<int, ReportLayout> reports;
    int input_length = 0;
    bool uses_report_ids = false;

    bool empty() const { return reports.empty(); }
    const ReportLayout& primary() const;
    int max_contacts() const;
    int x_min() const;
    int x_max() const;
    int y_min() const;
    int y_max() const;
    int width() const;
    int height() const;
};

struct PadDevice {
    std::wstring path;
    PadLayout layout;
    int vendor_id = 0;
    int product_id = 0;
    std::wstring product;
    std::wstring manufacturer;

    int max_x() const { return layout.width(); }
    int max_y() const { return layout.height(); }
    int max_contacts() const { return layout.max_contacts(); }
    std::wstring describe() const;
};

class HidReader {
public:
    explicit HidReader(const PadDevice& device);
    ~HidReader();
    HidReader(const HidReader&) = delete;
    HidReader& operator=(const HidReader&) = delete;

    bool ok() const { return preparsed_ != nullptr; }
    std::optional<Frame> read(const std::vector<uint8_t>& report);

private:
    PadDevice device_;
    HANDLE handle_ = nullptr;
    PHIDP_PREPARSED_DATA preparsed_ = nullptr;
    USHORT limit_ = 0;
};

std::optional<PadDevice> load_device(const std::wstring& path,
                                     const std::wstring& product,
                                     int vendor_id, int product_id,
                                     std::wstring& error);

std::optional<PadDevice> discover_pad(std::vector<std::wstring>& errors,
                                      std::wstring override_tag = L"");

const PadInfo& pad_info();
void configure_pad();
const std::optional<PadDevice>& configured_pad();
const std::vector<std::wstring>& configured_errors();
std::wstring configured_device_label();

}  // namespace tpk
