#pragma once
// Hintergrund-Thread fuer Laden + Live-Tailing.
// Liest per SourceReader::readNew() und schickt jedes Ergebnis als
// WM_APP_BATCH (lParam = BatchMsg*) an das Zielfenster. Der Empfaenger
// uebernimmt den Besitz (std::unique_ptr). Ersetzt den -Serve-Modus des Skripts.

#include "Util.h"
#include "core/LogModel.h"

#include <atomic>
#include <thread>
#include <vector>

namespace lvw {

constexpr UINT WM_APP_BATCH = WM_APP + 1;

struct BatchMsg {
    unsigned generation;        // zum Verwerfen von Nachzueglern nach einem Neuladen
    std::uint16_t source;
    lv::SourceReader::Batch batch;
};

class Watcher {
public:
    // Die Reader des Modells duerfen waehrend der Laufzeit nur von diesem Thread benutzt werden.
    Watcher(HWND target, lv::LogModel& model, unsigned generation);
    ~Watcher();
    Watcher(const Watcher&) = delete;
    Watcher& operator=(const Watcher&) = delete;

    void kick();                       // sofort pollen (F5)
    void batchConsumed() { --inFlight_; } // UI-Thread: ein WM_APP_BATCH wurde verarbeitet
    void setIntervalMs(DWORD ms) { interval_ = ms; }

private:
    void run();

    HWND target_;
    lv::LogModel& model_;
    unsigned generation_;
    HANDLE stop_ = nullptr;
    HANDLE kick_ = nullptr;
    std::atomic<DWORD> interval_{500};
    std::atomic<int> inFlight_{0};     // Gegendruck beim Laden grosser Dateien
    std::thread thread_;
};

// Entfernt nach dem Stoppen noch wartende WM_APP_BATCH-Nachrichten (Speicher freigeben).
void drainBatches(HWND target);

} // namespace lvw
