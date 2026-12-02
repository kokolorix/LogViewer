#pragma once
// Kleine Win32-Helfer: UTF-8/UTF-16, DPI, GDI-RAII, Fenster-Basisklasse.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>
#include <windowsx.h>

#include <string>
#include <string_view>

namespace lvw {

inline std::wstring widen(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

inline std::string narrow(std::wstring_view w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// Fuer Tabellenzellen: Zeilenumbrueche/Tabs -> Leerzeichen.
inline std::wstring widenCell(std::string_view s) {
    std::wstring w = widen(s);
    for (auto& c : w)
        if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
    return w;
}

// Fuer EDIT-Controls: CR, LF und CRLF -> CRLF.
inline std::wstring widenMultiline(std::string_view s) {
    std::wstring w = widen(s), out;
    out.reserve(w.size() + 16);
    for (std::size_t i = 0; i < w.size(); ++i) {
        if (w[i] == L'\r') {
            out += L"\r\n";
            if (i + 1 < w.size() && w[i + 1] == L'\n') ++i;
        } else if (w[i] == L'\n') {
            out += L"\r\n";
        } else {
            out += w[i];
        }
    }
    return out;
}

inline COLORREF hex(unsigned rgb) { return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF); }

inline UINT dpiOf(HWND h) {
    UINT d = h ? GetDpiForWindow(h) : 0;
    return d ? d : 96;
}

// GDI-Objekt mit automatischem DeleteObject
template <class H>
class GdiObj {
public:
    GdiObj() = default;
    explicit GdiObj(H h) : h_(h) {}
    ~GdiObj() { reset(); }
    GdiObj(const GdiObj&) = delete;
    GdiObj& operator=(const GdiObj&) = delete;
    void reset(H h = nullptr) {
        if (h_) DeleteObject(h_);
        h_ = h;
    }
    H get() const { return h_; }
    operator H() const { return h_; }

private:
    H h_ = nullptr;
};

// Fensterbasisklasse: T muss `LRESULT handle(UINT, WPARAM, LPARAM)` implementieren.
template <class T>
class Window {
public:
    HWND hwnd() const { return hwnd_; }

protected:
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        T* self;
        if (m == WM_NCCREATE) {
            self = static_cast<T*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->hwnd_ = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<T*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        }
        if (!self) return DefWindowProcW(h, m, w, l);
        LRESULT r = self->handle(m, w, l);
        if (m == WM_NCDESTROY) {
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            self->hwnd_ = nullptr;
            self->onFinalDestroy();
        }
        return r;
    }

    static void registerClass(const wchar_t* name, UINT style = CS_HREDRAW | CS_VREDRAW,
                              HBRUSH bg = nullptr) {
        WNDCLASSEXW wc{sizeof(wc)};
        if (GetClassInfoExW(GetModuleHandleW(nullptr), name, &wc)) return;
        wc.cbSize = sizeof(wc);
        wc.style = style;
        wc.lpfnWndProc = &Window::proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = bg;
        wc.lpszClassName = name;
        wc.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
        RegisterClassExW(&wc);
    }

    virtual void onFinalDestroy() {}
    virtual ~Window() = default;

    HWND hwnd_ = nullptr;
};

} // namespace lvw
