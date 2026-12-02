#pragma once

#include <fstream>

#include "common.h"

namespace tpk {

class Session {
public:
    Session(const std::wstring& device, const std::wstring& prefix,
            int max_x, int max_y);
    ~Session();

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    bool active() const { return active_; }
    const std::wstring& base_path() const { return base_; }
    const std::wstring& device() const { return device_; }
    int frames() const { return frames_; }
    void write(const Frame& frame);
    void close(const std::wstring& reason);

private:
    void write_meta(const std::wstring& reason);
    void write_line(const std::wstring& text);

    bool active_ = false;
    bool closed_ = false;
    std::wstring device_;
    std::wstring prefix_;
    std::wstring base_;
    int max_x_ = 0;
    int max_y_ = 0;
    int frames_ = 0;
    int rows_ = 0;
    std::ofstream json_;
    std::ofstream csv_;
    std::wstring created_at_;
};

}  // namespace tpk
