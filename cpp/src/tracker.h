#pragma once

#include "common.h"
#include "pad.h"

namespace tpk {

struct StrokeSegment {
    int contact = 0;
    bool has_previous = false;
    double previous_x = 0.0;
    double previous_y = 0.0;
    double x = 0.0;
    double y = 0.0;
};

class StrokeTracker {
public:
    double gap = 0.15;
    double grace = 0.0;
    std::unordered_map<int, std::pair<double, std::pair<double, double>>> active;
    int strokes = 0;

    void clear_active() { active.clear(); }

    void reset() {
        active.clear();
        strokes = 0;
    }

    std::vector<StrokeSegment> update(const Frame& frame) {
        const PadInfo& info = pad_info();
        std::vector<StrokeSegment> segments;
        std::unordered_set<int> present;
        std::unordered_set<int> lifted;
        for (const Contact& contact : frame.contacts) {
            int cid = contact.id;
            if (!contact.tip || !contact.confidence) {
                if (!contact.tip) {
                    lifted.insert(cid);
                }
                continue;
            }
            if (!(0 <= contact.x && contact.x <= info.max_x &&
                  0 <= contact.y && contact.y <= info.max_y)) {
                continue;
            }
            present.insert(cid);
            StrokeSegment segment;
            segment.contact = cid;
            segment.x = contact.x;
            segment.y = contact.y;
            auto found = active.find(cid);
            if (found == active.end() ||
                frame.t - found->second.first > gap) {
                ++strokes;
            } else {
                segment.has_previous = true;
                segment.previous_x = found->second.second.first;
                segment.previous_y = found->second.second.second;
            }
            segments.push_back(segment);
            active[cid] = {frame.t, {contact.x, contact.y}};
        }
        for (auto it = active.begin(); it != active.end();) {
            int cid = it->first;
            if (lifted.count(cid)) {
                it = active.erase(it);
                continue;
            }
            if (!present.count(cid)) {
                if (grace && frame.t - it->second.first <= grace) {
                    ++it;
                    continue;
                }
                it = active.erase(it);
                continue;
            }
            ++it;
        }
        return segments;
    }
};

}  // namespace tpk
