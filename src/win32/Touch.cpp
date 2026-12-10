/**
 * @file Touch.cpp
 * @brief Gesture recogniser on WM_POINTER* for touch; see Touch.h.
 */

#include "Touch.h"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <utility>

namespace lvw {
namespace {

constexpr UINT_PTR kSubclassId = 0x70C0;
constexpr UINT_PTR kTimerHold = 0x70C1;
constexpr UINT_PTR kTimerInertia = 0x70C2;
constexpr UINT kHoldMs = 600;          ///< Press and hold (Windows uses about the same).
constexpr double kDragDelayMs = 300;  ///< Resting this long before moving drags instead of panning.
constexpr UINT kInertiaTickMs = 10;    ///< Requested; the timer runs at its own resolution, dt is measured.
constexpr double kDecayPerMs = 0.997;  ///< Velocity factor per ms while gliding out (~1/3 s time constant).
constexpr double kMinFling = 0.25;     ///< px/ms at 96 DPI: slower lifts do not glide.
constexpr double kStopSpeed = 0.02;    ///< px/ms at 96 DPI: gliding ends below this.
constexpr double kMaxSpeed = 8.0;      ///< px/ms at 96 DPI.
constexpr double kVelocityWindowMs = 100;  ///< Movement of the last 100 ms gives the fling velocity.
constexpr double kPinchStep = 1.25;    ///< Distance ratio of the two fingers per zoom step.

double nowMs() {
    static const double freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart) / 1000.0;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) / freq;
}

double dist(POINT a, POINT b) { return std::hypot(double(a.x - b.x), double(a.y - b.y)); }

class Recognizer {
public:
    Recognizer(HWND h, TouchGestures::Callbacks cb) : hwnd_(h), cb_(std::move(cb)) {}

    /// Returns true if the message was a touch message and is handled.
    bool onMessage(UINT m, WPARAM w, LPARAM l) {
        switch (m) {
        case WM_POINTERDOWN:
        case WM_POINTERUPDATE:
        case WM_POINTERUP: {
            const UINT32 id = GET_POINTERID_WPARAM(w);
            POINTER_INPUT_TYPE type = PT_POINTER;
            if (!GetPointerType(id, &type) || type != PT_TOUCH) return false;
            const POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};   // screen
            if (m == WM_POINTERDOWN) down(id, pt);
            else if (m == WM_POINTERUPDATE) update(id, pt);
            else up(id, pt);
            return true;
        }
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MOUSEWHEEL:
        case WM_KEYDOWN:
            stopGlide();   // the mouse or keyboard takes over
            return false;
        case WM_POINTERCAPTURECHANGED:
            if (state_ != State::Idle) cancel();
            return false;
        case WM_TIMER:
            if (w == kTimerHold) {
                KillTimer(hwnd_, kTimerHold);
                if (state_ == State::Pending) state_ = State::Held;
                return true;
            }
            if (w == kTimerInertia) {
                glide();
                return true;
            }
            return false;
        }
        return false;
    }

private:
    enum class State { Idle, Pending, Pan, Drag, Held, Pinch, Grab, Done };
    enum class Axis { Free, X, Y };
    struct Contact {
        UINT32 id;
        POINT pt;
    };
    struct Sample {
        double t;
        POINT pt;
    };

    double scale() const { return GetDpiForWindow(hwnd_) / 96.0; }
    int px(int dip) const { return MulDiv(dip, static_cast<int>(GetDpiForWindow(hwnd_)), 96); }
    POINT client(POINT screen) const {
        ScreenToClient(hwnd_, &screen);
        return screen;
    }
    Contact* find(UINT32 id) {
        for (std::size_t i = 0; i < count_; ++i)
            if (contacts_[i].id == id) return &contacts_[i];
        return nullptr;
    }

    void down(UINT32 id, POINT pt) {
        if (count_ == 0) {
            stopGlide();
            contacts_[0] = {id, pt};
            count_ = 1;
            start_ = last_ = pt;
            downTime_ = nowMs();
            samples_.clear();
            if (cb_.grab && cb_.grab(pt)) {
                state_ = State::Grab;
                return;
            }
            state_ = State::Pending;
            SetTimer(hwnd_, kTimerHold, kHoldMs, nullptr);
            return;
        }
        if (count_ == 1 && (state_ == State::Pending || state_ == State::Pan || state_ == State::Held)) {
            contacts_[1] = {id, pt};
            count_ = 2;
            KillTimer(hwnd_, kTimerHold);
            state_ = State::Pinch;
            pinchBase_ = std::max(1.0, dist(contacts_[0].pt, contacts_[1].pt));
        }
        // a third finger, or a second one while dragging a splitter: ignored
    }

    void update(UINT32 id, POINT pt) {
        Contact* c = find(id);
        if (!c) return;
        c->pt = pt;
        switch (state_) {
        case State::Held:
        case State::Pending: {
            const int dx = pt.x - start_.x, dy = pt.y - start_.y;
            if (dist(pt, start_) < px(10)) return;
            KillTimer(hwnd_, kTimerHold);
            if (cb_.dragStart && (state_ == State::Held || nowMs() - downTime_ >= kDragDelayMs)) {
                // Rested before moving: drag (select) instead of scrolling; a hold menu is dropped
                state_ = State::Drag;
                cb_.dragStart(client(start_));
                if (cb_.dragMove) cb_.dragMove(client(pt));
                return;
            }
            state_ = State::Pan;
            // Mostly vertical (or horizontal) movement locks the other axis, so a log scrolls straight
            if (std::abs(dy) > 2 * std::abs(dx)) axis_ = Axis::Y;
            else if (std::abs(dx) > 2 * std::abs(dy)) axis_ = Axis::X;
            else axis_ = Axis::Free;
            last_ = start_;
            samples_.push_back({nowMs(), start_});
            [[fallthrough]];
        }
        case State::Pan: {
            int dx = pt.x - last_.x, dy = pt.y - last_.y;
            if (axis_ == Axis::Y) dx = 0;
            if (axis_ == Axis::X) dy = 0;
            last_ = pt;
            const double t = nowMs();
            samples_.push_back({t, pt});
            while (samples_.size() > 2 && t - samples_.front().t > kVelocityWindowMs) samples_.pop_front();
            if ((dx || dy) && cb_.pan) cb_.pan(dx, dy);
            break;
        }
        case State::Pinch: {
            if (count_ < 2) return;
            const double d = std::max(1.0, dist(contacts_[0].pt, contacts_[1].pt));
            const double ratio = d / pinchBase_;
            int steps = 0;
            if (ratio >= kPinchStep) steps = 1;
            else if (ratio <= 1.0 / kPinchStep) steps = -1;
            if (steps) {
                pinchBase_ = d;
                if (cb_.zoom) cb_.zoom(steps);
            }
            break;
        }
        case State::Grab:
            if (cb_.grabMove) cb_.grabMove(pt);
            break;
        case State::Drag:
            if (cb_.dragMove) cb_.dragMove(client(pt));
            break;
        default:
            break;
        }
    }

    void up(UINT32 id, POINT pt) {
        Contact* c = find(id);
        if (!c) return;
        c->pt = pt;
        *c = contacts_[count_ - 1];
        --count_;
        if (state_ == State::Pinch) {
            state_ = count_ ? State::Done : State::Idle;   // the remaining finger does nothing until lifted
            return;
        }
        if (count_) return;
        KillTimer(hwnd_, kTimerHold);
        const State s = std::exchange(state_, State::Idle);
        switch (s) {
        case State::Pending: tapAt(pt); break;
        case State::Held:
            if (cb_.press) cb_.press(client(pt));
            break;
        case State::Pan: fling(pt); break;
        case State::Drag:
            if (cb_.dragEnd) cb_.dragEnd(client(pt));
            break;
        case State::Grab:
            if (cb_.grabEnd) cb_.grabEnd();
            // Not moved: it was a tap next to the splitter after all
            if (dist(pt, start_) < px(10)) tapAt(pt);
            break;
        default: break;
        }
    }

    void cancel() {
        KillTimer(hwnd_, kTimerHold);
        if (state_ == State::Grab && cb_.grabEnd) cb_.grabEnd();
        if (state_ == State::Drag && cb_.dragEnd) cb_.dragEnd(client(last_));
        state_ = State::Idle;
        count_ = 0;
    }

    void tapAt(POINT pt) {
        const double t = nowMs();
        const bool second = lastTap_ > 0 && t - lastTap_ <= GetDoubleClickTime() && dist(pt, lastTapPt_) <= px(24);
        if (second) {
            lastTap_ = 0;
            if (cb_.doubleTap) cb_.doubleTap(client(pt));
            else if (cb_.tap) cb_.tap(client(pt));
            return;
        }
        lastTap_ = t;
        lastTapPt_ = pt;
        if (cb_.tap) cb_.tap(client(pt));
    }

    // ---------------------------------------------------------- Inertia --

    void fling(POINT pt) {
        if (!cb_.pan || samples_.empty()) return;
        const double t = nowMs();
        // Finger held still before lifting: no glide
        const Sample& first = samples_.front();
        if (t - samples_.back().t > 50 || t - first.t <= 0) return;
        const double dt = std::max(1.0, t - first.t);
        double vx = (pt.x - first.pt.x) / dt, vy = (pt.y - first.pt.y) / dt;
        if (axis_ == Axis::Y) vx = 0;
        if (axis_ == Axis::X) vy = 0;
        const double sc = scale(), speed = std::hypot(vx, vy);
        if (speed < kMinFling * sc) return;
        if (speed > kMaxSpeed * sc) {
            vx *= kMaxSpeed * sc / speed;
            vy *= kMaxSpeed * sc / speed;
        }
        vx_ = vx;
        vy_ = vy;
        accX_ = accY_ = 0;
        glideLast_ = t;
        SetTimer(hwnd_, kTimerInertia, kInertiaTickMs, nullptr);
    }

    void glide() {
        const double t = nowMs(), dt = std::min(100.0, t - glideLast_);
        glideLast_ = t;
        const double decay = std::pow(kDecayPerMs, dt);
        // distance travelled in dt with exponential decay
        const double k = std::log(kDecayPerMs);
        const double f = (decay - 1.0) / k;
        accX_ += vx_ * f;
        accY_ += vy_ * f;
        vx_ *= decay;
        vy_ *= decay;
        const int dx = static_cast<int>(accX_), dy = static_cast<int>(accY_);
        accX_ -= dx;
        accY_ -= dy;
        if ((dx || dy) && cb_.pan) cb_.pan(dx, dy);
        if (std::hypot(vx_, vy_) < kStopSpeed * scale()) stopGlide();
    }

    void stopGlide() {
        KillTimer(hwnd_, kTimerInertia);
        vx_ = vy_ = 0;
    }

    HWND hwnd_;
    TouchGestures::Callbacks cb_;
    State state_ = State::Idle;
    Axis axis_ = Axis::Free;
    std::array<Contact, 2> contacts_{};
    std::size_t count_ = 0;
    POINT start_{}, last_{};
    std::deque<Sample> samples_;
    double pinchBase_ = 1;
    double downTime_ = 0;
    double lastTap_ = 0;
    POINT lastTapPt_{};
    double vx_ = 0, vy_ = 0, accX_ = 0, accY_ = 0, glideLast_ = 0;
};

LRESULT CALLBACK subclassProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref) {
    auto* r = reinterpret_cast<Recognizer*>(ref);
    if (m == WM_NCDESTROY) {
        RemoveWindowSubclass(h, &subclassProc, id);
        delete r;
        return DefSubclassProc(h, m, w, l);
    }
    if (r->onMessage(m, w, l)) return 0;
    return DefSubclassProc(h, m, w, l);
}

} // namespace

bool systemTouchMode() {
    DWORD tablet = 0, size = sizeof(tablet);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\ImmersiveShell", L"TabletMode",
                     RRF_RT_REG_DWORD, nullptr, &tablet, &size) == ERROR_SUCCESS &&
        tablet)
        return true;
    const int digitizer = GetSystemMetrics(SM_DIGITIZER);
    return (digitizer & NID_INTEGRATED_TOUCH) && (digitizer & NID_READY) && GetSystemMetrics(SM_CONVERTIBLESLATEMODE) == 0;
}

void TouchGestures::attach(HWND h, Callbacks cb) {
    if (!h) return;
    auto* r = new Recognizer(h, std::move(cb));
    if (!SetWindowSubclass(h, &subclassProc, kSubclassId, reinterpret_cast<DWORD_PTR>(r))) delete r;
}

} // namespace lvw
