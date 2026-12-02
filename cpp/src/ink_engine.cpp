#include "ink_engine.h"

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Input.Inking.h>

#include <atomic>

namespace tpk {
namespace {

using winrt::Windows::Foundation::Point;
using winrt::Windows::UI::Input::Inking::InkRecognitionTarget;
using winrt::Windows::UI::Input::Inking::InkRecognizerContainer;
using winrt::Windows::UI::Input::Inking::InkStrokeBuilder;
using winrt::Windows::UI::Input::Inking::InkStrokeContainer;

constexpr int kDefaultMaxCandidates = 5;

struct WorkItem {
    std::vector<InkStroke> strokes;
    int max_candidates = kDefaultMaxCandidates;
    uint64_t token = 0;
    std::shared_ptr<EventQueue> queue;
};

std::mutex g_mutex;
std::condition_variable g_cv;
std::deque<WorkItem> g_work;
std::thread g_thread;
bool g_started = false;
bool g_stop = false;

std::wstring g_init_error;
bool g_init_failed = false;

struct WorkerGuard {
    ~WorkerGuard() {
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_stop = true;
        }
        g_cv.notify_all();
        if (g_thread.joinable()) {
            g_thread.join();
        }
    }
};
WorkerGuard g_guard;

void deliver(const WorkItem& item, RecognitionResult result) {
    if (!item.queue) {
        return;
    }
    Event event;
    event.type = EventType::Recognized;
    event.recog = std::move(result);
    item.queue->push(std::move(event));
}

void run_worker() {
    InkRecognizerContainer recognizer = nullptr;
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        recognizer = InkRecognizerContainer();
    } catch (const winrt::hresult_error& error) {
        g_init_failed = true;
        g_init_error = error.message().c_str();
    } catch (...) {
        g_init_failed = true;
        g_init_error = L"\u672a\u77e5\u9519\u8bef";
    }
    for (;;) {
        WorkItem item;
        {
            std::unique_lock<std::mutex> lock(g_mutex);
            g_cv.wait(lock, [] { return g_stop || !g_work.empty(); });
            if (g_stop && g_work.empty()) {
                break;
            }
            item = std::move(g_work.front());
            g_work.pop_front();
        }
        RecognitionResult result;
        result.token = item.token;
        if (g_init_failed) {
            result.error =
                L"Windows Ink \u8bc6\u522b\u5931\u8d25\uff1a" + g_init_error;
            deliver(item, std::move(result));
            continue;
        }
        try {
            InkStrokeBuilder builder = InkStrokeBuilder();
            InkStrokeContainer container = InkStrokeContainer();
            int drawn = 0;
            for (const InkStroke& stroke : item.strokes) {
                if (stroke.points.empty()) {
                    continue;
                }
                std::vector<Point> points;
                points.reserve(stroke.points.size());
                for (const auto& point : stroke.points) {
                    points.push_back(Point{static_cast<float>(point.first),
                                           static_cast<float>(point.second)});
                }
                auto built = builder.CreateStroke(points);
                container.AddStroke(built);
                ++drawn;
            }
            if (!drawn) {
                result.error = L"Windows Ink \u8bc6\u522b\u5931\u8d25\uff1a"
                               L"\u6ca1\u6709\u7b14\u8ff9";
                deliver(item, std::move(result));
                continue;
            }
            auto operation = recognizer.RecognizeAsync(
                container, InkRecognitionTarget::All);
            auto raw_results = operation.get();
            for (auto raw : raw_results) {
                InkLine line;
                for (auto candidate : raw.GetTextCandidates()) {
                    if (static_cast<int>(line.candidates.size()) >=
                        item.max_candidates) {
                        break;
                    }
                    line.candidates.push_back(candidate.c_str());
                }
                if (!line.candidates.empty()) {
                    line.top = line.candidates.front();
                    result.text += line.top;
                    result.results.push_back(std::move(line));
                }
            }
            if (!result.results.empty()) {
                result.candidates = result.results.front().candidates;
            }
        } catch (const winrt::hresult_error& error) {
            result.error =
                L"Windows Ink \u8bc6\u522b\u5931\u8d25\uff1a" + error.message();
        } catch (...) {
            result.error = L"Windows Ink \u8bc6\u522b\u5931\u8d25";
        }
        deliver(item, std::move(result));
    }
}

}  // namespace

void recognize_async(std::vector<InkStroke> strokes, int max_candidates,
                     uint64_t token, std::shared_ptr<EventQueue> queue) {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_started) {
            g_started = true;
            g_thread = std::thread(run_worker);
        }
        WorkItem item;
        item.strokes = std::move(strokes);
        item.max_candidates = max_candidates;
        item.token = token;
        item.queue = std::move(queue);
        g_work.push_back(std::move(item));
    }
    g_cv.notify_one();
}

bool ink_available() {
    return !g_init_failed;
}

int ink_self_check() {
    auto queue = std::make_shared<EventQueue>();
    std::vector<InkStroke> strokes;
    InkStroke stroke;
    const double points[][2] = {{40.0, 90.0}, {60.0, 40.0}, {82.0, 92.0},
                                {104.0, 42.0}, {126.0, 88.0}};
    for (const auto& point : points) {
        stroke.points.emplace_back(point[0], point[1]);
    }
    strokes.push_back(stroke);
    recognize_async(std::move(strokes), kDefaultMaxCandidates, 1, queue);
    for (int attempt = 0; attempt < 400; ++attempt) {
        Event event;
        if (queue->pop(event)) {
            if (!event.recog.error.empty()) {
                wprintf(L"ink self-check failed: %ls\n",
                        event.recog.error.c_str());
                return 1;
            }
            wprintf(L"ink self-check ok: results=%zu text=%ls\n",
                    event.recog.results.size(), event.recog.text.c_str());
            return 0;
        }
        Sleep(10);
    }
    wprintf(L"ink self-check failed: timeout\n");
    return 1;
}

}  // namespace tpk
