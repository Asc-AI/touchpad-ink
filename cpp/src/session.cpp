#include "session.h"

#include <filesystem>
#include <sstream>

#include "paths.h"

namespace tpk {
namespace {

std::wstring time_stamp() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t buffer[64];
    swprintf_s(buffer, L"%04d%02d%02d_%02d%02d%02d_%03d", st.wYear, st.wMonth,
               st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buffer;
}

std::wstring created_iso() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    TIME_ZONE_INFORMATION tz = {};
    DWORD zone = GetTimeZoneInformation(&tz);
    LONG bias = tz.Bias;
    if (zone == TIME_ZONE_ID_DAYLIGHT) {
        bias += tz.DaylightBias;
    } else if (zone == TIME_ZONE_ID_STANDARD) {
        bias += tz.StandardBias;
    }
    int offset_minutes = -bias;
    wchar_t zone_buffer[16];
    swprintf_s(zone_buffer, L"%+03d:%02d", offset_minutes / 60,
               std::abs(offset_minutes % 60));
    wchar_t buffer[96];
    swprintf_s(buffer, L"%04d-%02d-%02dT%02d:%02d:%02d%s", st.wYear, st.wMonth,
               st.wDay, st.wHour, st.wMinute, st.wSecond, zone_buffer);
    return buffer;
}

}  // namespace

Session::Session(const std::wstring& device, const std::wstring& prefix,
                 int max_x, int max_y)
    : device_(device), prefix_(prefix), max_x_(max_x), max_y_(max_y) {
    try {
        std::filesystem::path base(data_dir());
        std::wstring stem = prefix_ + L"_" + time_stamp();
        base /= stem;
        int suffix = 2;
        while (std::filesystem::exists(base.wstring() + L".jsonl")) {
            base = std::filesystem::path(data_dir());
            base /= stem + L"_" + std::to_wstring(suffix);
            ++suffix;
        }
        base_ = base.wstring();
        json_.open(base_ + L".jsonl", std::ios::binary | std::ios::trunc);
        csv_.open(base_ + L".csv", std::ios::binary | std::ios::trunc);
        if (!json_ || !csv_) {
            active_ = false;
            return;
        }
        created_at_ = created_iso();
        csv_ << "frame,t,scan,slot,contact_id,x,y,tip,confidence,flags\n";
        active_ = true;
    } catch (...) {
        active_ = false;
    }
}

Session::~Session() {
    close(L"closed");
}

void Session::write_line(const std::wstring& text) {
    std::string data = to_utf8(text);
    json_.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!data.empty() && data.back() != '\n') {
        json_.put('\n');
    }
}

void Session::write(const Frame& frame) {
    if (!active_) {
        return;
    }
    try {
        write_line(L"{\"t\": " + format_seconds(frame.t) +
                   L", \"scan\": " + std::to_wstring(frame.scan) +
                   L", \"count\": " + std::to_wstring(frame.count) +
                   L", \"buttons\": " + std::to_wstring(frame.buttons) +
                   L", \"hex\": \"" + frame.hex + L"\", \"contacts\": [");

        std::wstring contacts;
        for (size_t i = 0; i < frame.contacts.size(); ++i) {
            const Contact& contact = frame.contacts[i];
            if (i) {
                contacts += L", ";
            }
            contacts += L"{\"slot\": " + std::to_wstring(contact.slot) +
                        L", \"id\": " + std::to_wstring(contact.id) +
                        L", \"x\": " + std::to_wstring(contact.x) +
                        L", \"y\": " + std::to_wstring(contact.y) +
                        L", \"tip\": " + (contact.tip ? L"true" : L"false") +
                        L", \"confidence\": " +
                        (contact.confidence ? L"true" : L"false") +
                        L", \"flags\": " + std::to_wstring(contact.flags) + L"}";
        }
        write_line(contacts + L"]}");

        std::wostringstream rows;
        for (const Contact& contact : frame.contacts) {
            rows << frames_ << ',' << format_seconds(frame.t) << ','
                 << frame.scan << ',' << contact.slot << ',' << contact.id
                 << ',' << contact.x << ',' << contact.y << ','
                 << (contact.tip ? 1 : 0) << ','
                 << (contact.confidence ? 1 : 0) << ',' << contact.flags
                 << '\n';
            ++rows_;
        }
        std::string data = to_utf8(rows.str());
        csv_.write(data.data(), static_cast<std::streamsize>(data.size()));
        ++frames_;
    } catch (...) {
    }
}

static void replace_file(const std::filesystem::path& from,
                         const std::filesystem::path& to) {
    std::error_code error;
    std::filesystem::remove(to, error);
    std::filesystem::rename(from, to, error);
}

void Session::write_meta(const std::wstring& reason) {
    try {
        std::wstringstream out;
        out << L"{\n"
            << L"  \"schema_version\": 2,\n"
            << L"  \"device\": \"" << json_escape(device_) << L"\",\n"
            << L"  \"created_at\": \"" << created_at_ << L"\",\n"
            << L"  \"frames\": " << frames_ << L",\n"
            << L"  \"contact_rows\": " << rows_ << L",\n"
            << L"  \"stop_reason\": \"" << json_escape(reason) << L"\",\n"
            << L"  \"x_range\": [0, " << max_x_ << L"],\n"
            << L"  \"y_range\": [0, " << max_y_ << L"],\n"
            << L"  \"pressure_available\": false,\n"
            << L"  \"confidence_usage\": \"0x0D/0x47\",\n"
            << L"  \"tip_usage\": \"0x0D/0x42\",\n"
            << L"  \"raw_data\": \"" << std::filesystem::path(base_).filename().wstring()
            << L".jsonl\",\n"
            << L"  \"contacts_csv\": \"" << std::filesystem::path(base_).filename().wstring()
            << L".csv\"\n"
            << L"}\n";
        std::filesystem::path path(base_ + L".json.tmp");
        {
            std::ofstream stream(path, std::ios::binary | std::ios::trunc);
            std::string data = to_utf8(out.str());
            stream.write(data.data(), static_cast<std::streamsize>(data.size()));
        }
        replace_file(path, std::filesystem::path(base_ + L".json"));
    } catch (...) {
    }
}

void Session::close(const std::wstring& reason) {
    if (closed_ || !active_) {
        return;
    }
    closed_ = true;
    try {
        if (json_.is_open()) {
            json_.flush();
            json_.close();
        }
        if (csv_.is_open()) {
            csv_.flush();
            csv_.close();
        }
    } catch (...) {
    }
    write_meta(reason);
}

}  // namespace tpk
