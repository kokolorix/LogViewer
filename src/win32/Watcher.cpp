/**
 * @file Watcher.cpp
 * @brief Reader thread with change notifications, polling and back pressure.
 */

#include "Watcher.h"

#include <memory>
#include <set>

namespace lvw {

Watcher::Watcher(HWND target, lv::LogModel& model, unsigned generation)
    : target_(target), model_(model), generation_(generation) {
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    kick_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    thread_ = std::thread([this] { run(); });
}

Watcher::~Watcher() {
    SetEvent(stop_);
    if (thread_.joinable()) thread_.join();
    CloseHandle(stop_);
    CloseHandle(kick_);
}

void Watcher::kick() { SetEvent(kick_); }

void Watcher::run() {
    // Directory notifications speed up the reaction; polling stays as fallback,
    // because NTFS does not reliably report size changes of open files.
    std::vector<HANDLE> waits{stop_, kick_};
    std::set<std::wstring> dirs;
    for (std::uint16_t i = 0; i < model_.sourceCount(); ++i) {
        auto dir = std::filesystem::absolute(model_.source(i).path).parent_path().wstring();
        if (!dirs.insert(dir).second || waits.size() >= MAXIMUM_WAIT_OBJECTS) continue;
        HANDLE h = FindFirstChangeNotificationW(
            dir.c_str(), FALSE, FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME);
        if (h != INVALID_HANDLE_VALUE) waits.push_back(h);
    }

    // Kept locally: LogModel::source(i).encoding is written by the UI thread.
    std::vector<char> announced(model_.sourceCount(), 0);
    std::vector<std::string> lastError(model_.sourceCount());
    constexpr int kMaxInFlight = 3;    // this many blocks may wait for the UI
    for (;;) {
        bool anyMore = false;
        // Round robin, one block per source, so several large files progress in parallel.
        for (std::uint16_t i = 0; i < model_.sourceCount(); ++i) {
            if (WaitForSingleObject(stop_, 0) == WAIT_OBJECT_0) goto done;
            while (inFlight_ >= kMaxInFlight)
                if (WaitForSingleObject(stop_, 5) == WAIT_OBJECT_0) goto done;
            auto msg = std::make_unique<BatchMsg>();
            msg->generation = generation_;
            msg->source = i;
            msg->batch = model_.reader(i).readNew();
            if (msg->batch.more()) anyMore = true;
            // Send empty batches only if they tell something (error, encoding).
            const bool errorChanged = msg->batch.error != lastError[i];
            lastError[i] = msg->batch.error;
            if (!msg->batch.hasChanges() && !errorChanged &&
                (announced[i] || !msg->batch.encoding))
                continue;
            if (msg->batch.encoding) announced[i] = 1;
            ++inFlight_;
            if (PostMessageW(target_, WM_APP_BATCH, 0, reinterpret_cast<LPARAM>(msg.get()))) msg.release();
            else --inFlight_;
        }
        if (anyMore) continue; // file not completely read yet: go on without pause
        DWORD r = WaitForMultipleObjects(static_cast<DWORD>(waits.size()), waits.data(), FALSE, interval_);
        if (r == WAIT_OBJECT_0) break;
        if (r >= WAIT_OBJECT_0 + 2 && r < WAIT_OBJECT_0 + waits.size()) {
            FindNextChangeNotification(waits[r - WAIT_OBJECT_0]);
            Sleep(30); // short debounce: writers often flush in several steps
        }
    }
done:
    for (std::size_t i = 2; i < waits.size(); ++i) FindCloseChangeNotification(waits[i]);
}

void drainBatches(HWND target) {
    MSG m;
    while (PeekMessageW(&m, target, WM_APP_BATCH, WM_APP_BATCH, PM_REMOVE))
        delete reinterpret_cast<BatchMsg*>(m.lParam);
}

} // namespace lvw
