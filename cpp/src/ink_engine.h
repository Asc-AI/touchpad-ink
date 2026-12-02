#pragma once

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include "common.h"

namespace tpk {

struct InkStroke {
    std::vector<std::pair<double, double>> points;
};

// Serialized Windows Ink recognition on one long-lived MTA thread with one
// cached InkRecognizerContainer (creating one per call crashes after ~10).
void recognize_async(std::vector<InkStroke> strokes, int max_candidates,
                     uint64_t token, std::shared_ptr<EventQueue> queue);

bool ink_available();
int ink_self_check();

}  // namespace tpk
