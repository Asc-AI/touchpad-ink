#pragma once

#include "common.h"

namespace tpk {

constexpr double kTapMax = 0.22;
constexpr double kDoubleWindow = 0.45;
constexpr double kStartGate = 0.28;  // longer than kTapMax: a tap never starts

class TapDetector {
public:
    void reset() {
        down_ = false;
        since_ = 0.0;
        last_tap_ = 0.0;
    }

    const wchar_t* update(bool down, double now) {
        if (down && !down_) {
            down_ = true;
            since_ = now;
            return nullptr;
        }
        if (down || !down_) {
            return nullptr;
        }
        down_ = false;
        if (now - since_ > kTapMax) {
            last_tap_ = 0.0;
            return nullptr;
        }
        if (last_tap_ != 0.0 && now - last_tap_ <= kDoubleWindow) {
            last_tap_ = 0.0;
            return L"double";
        }
        last_tap_ = now;
        return L"tap";
    }

private:
    bool down_ = false;
    double since_ = 0.0;
    double last_tap_ = 0.0;
};

class DoublePress {
public:
    void reset() {
        down_ = false;
        last_ = 0.0;
    }

    const wchar_t* update(bool down, double now) {
        if (down && !down_) {
            down_ = true;
            if (last_ != 0.0 && now - last_ <= kDoubleWindow) {
                last_ = 0.0;
                return L"double";
            }
            last_ = now;
            return nullptr;
        }
        if (!down) {
            down_ = false;
        }
        return nullptr;
    }

private:
    bool down_ = false;
    double last_ = 0.0;
};

class AutoSelector {
public:
    static constexpr double kHold = 0.28;
    static constexpr int kBlockKeys[] = {0x11, 0x10, 0x5B, 0x5C, 0x09, 0x20, 0x73};

    void reset() {
        held_ = false;
        blocked_ = false;
        since_ = 0.0;
    }

    bool poll(double now, bool down, bool blocked) {
        if (!down) {
            held_ = blocked_ = false;
            return false;
        }
        if (!held_) {
            held_ = true;
            since_ = now;
            blocked_ = blocked;
            return false;
        }
        if (blocked) {
            blocked_ = true;
            return false;
        }
        if (blocked_ || now - since_ < kHold) {
            return false;
        }
        blocked_ = true;
        return true;
    }

private:
    bool held_ = false;
    bool blocked_ = false;
    double since_ = 0.0;
};

inline bool any_key_down(const int* keys, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (key_down(keys[i])) {
            return true;
        }
    }
    return false;
}

}  // namespace tpk
