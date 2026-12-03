/**
 * @file Watcher.h
 * @brief Background thread for loading and live tailing.
 *
 * Replaces the @c -Serve mode of the PowerShell script: instead of
 * regenerating HTML and reloading the browser, new entries simply flow in.
 *
 * The thread reads with lv::SourceReader::readNew() and posts every result
 * as lvw::WM_APP_BATCH (lParam = BatchMsg*) to the target window. The receiver
 * takes ownership (@c std::unique_ptr). A window message as transport keeps
 * the threading trivial: the model is only ever modified on the UI thread,
 * so neither the model nor the view needs a lock, and the paint code can read
 * them freely.
 */

#pragma once

#include "Util.h"
#include "core/LogModel.h"

#include <atomic>
#include <thread>
#include <vector>

/// Win32 user interface of LogViewer.
namespace lvw {

/// @brief Message carrying a BatchMsg* in lParam; the receiver owns it.
constexpr UINT WM_APP_BATCH = WM_APP + 1;

/// @brief A batch on its way from the Watcher thread to the UI thread.
struct BatchMsg {
    /**
     * @brief Generation of the reader that produced it.
     *
     * After a reload the model is new, but messages of the old Watcher may
     * still be in the queue; their source indices would hit the new model.
     * The receiver drops batches whose generation is not the current one.
     */
    unsigned generation;
    std::uint16_t source;           ///< Source index in the model.
    lv::SourceReader::Batch batch;  ///< What was read.
};

/**
 * @brief Reads all sources of one model in a thread of its own.
 *
 * Change notifications on the directories make the reaction fast; polling
 * every interval stays as fallback, because NTFS does not reliably report
 * size changes of files that are held open by their writer.
 *
 * Back pressure: at most a few batches may wait for the UI. Without that,
 * loading a large file would fill the message queue with blocks of 32 MiB
 * faster than the UI can apply them, and memory would grow by the size of
 * the file.
 */
class Watcher {
public:
    /**
     * @brief Starts the thread.
     *
     * While it runs, the readers of @p model may be used by this thread only;
     * the UI thread only calls lv::LogModel::apply().
     * @param target     Window receiving WM_APP_BATCH.
     * @param model      Model whose readers are polled.
     * @param generation Stamped into every BatchMsg, see BatchMsg::generation.
     */
    Watcher(HWND target, lv::LogModel& model, unsigned generation);
    /// @brief Stops and joins the thread; call drainBatches() afterwards.
    ~Watcher();
    Watcher(const Watcher&) = delete;
    Watcher& operator=(const Watcher&) = delete;

    /// @brief Polls right away (F5) instead of waiting for the interval.
    void kick();
    /// @brief UI thread: one WM_APP_BATCH has been processed (releases back pressure).
    void batchConsumed() { --inFlight_; }
    /// @brief Polling interval in ms (fallback for missed change notifications).
    void setIntervalMs(DWORD ms) { interval_ = ms; }

private:
    void run();

    HWND target_;
    lv::LogModel& model_;
    unsigned generation_;
    HANDLE stop_ = nullptr;
    HANDLE kick_ = nullptr;
    std::atomic<DWORD> interval_{500};
    std::atomic<int> inFlight_{0};     ///< Batches posted but not yet consumed: back pressure while loading large files.
    std::thread thread_;
};

/**
 * @brief Removes WM_APP_BATCH messages still queued after a Watcher stopped.
 *
 * They own their BatchMsg; without this they would leak (and could be
 * misapplied to a newer model).
 */
void drainBatches(HWND target);

} // namespace lvw
