/**
 * @file DragDrop.cpp
 * @brief OLE drop target and drag start, see DragDrop.h.
 */

#include "DragDrop.h"

#include <shellapi.h>

#include <atomic>
#include <cstring>

namespace lvw::dnd {

namespace {

/**
 * @brief IDropTarget forwarding to DropCallbacks.
 *
 * Reference counted as COM requires; RegisterDragDrop holds one reference
 * until RevokeDragDrop.
 */
class DropTarget final : public IDropTarget {
public:
    DropTarget(HWND hwnd, DropCallbacks cb) : hwnd_(hwnd), cb_(std::move(cb)) {
        // Optional: shows the drag image of the source (e.g. Explorer) over our window
        CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&helper_));
    }
    ~DropTarget() {
        if (helper_) helper_->Release();
    }

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *ppv = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG n = --refs_;
        if (!n) delete this;
        return n;
    }

    // IDropTarget
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD keys, POINTL pt, DWORD* effect) override {
        allowed_ = *effect;
        if (cb_.enter) cb_.enter(data);
        *effect = cb_.over ? cb_.over({pt.x, pt.y}, keys, allowed_) : DROPEFFECT_NONE;
        if (helper_) {
            POINT p{pt.x, pt.y};
            helper_->DragEnter(hwnd_, data, &p, *effect);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD keys, POINTL pt, DWORD* effect) override {
        allowed_ = *effect;
        *effect = cb_.over ? cb_.over({pt.x, pt.y}, keys, allowed_) : DROPEFFECT_NONE;
        if (helper_) {
            POINT p{pt.x, pt.y};
            helper_->DragOver(&p, *effect);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override {
        if (helper_) helper_->DragLeave();
        if (cb_.leave) cb_.leave();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD keys, POINTL pt, DWORD* effect) override {
        allowed_ = *effect;
        *effect = cb_.drop ? cb_.drop({pt.x, pt.y}, keys, allowed_) : DROPEFFECT_NONE;
        if (helper_) {
            POINT p{pt.x, pt.y};
            helper_->Drop(data, &p, *effect);
        }
        if (cb_.leave) cb_.leave();
        return S_OK;
    }

private:
    std::atomic<ULONG> refs_{1};
    HWND hwnd_;
    DropCallbacks cb_;
    IDropTargetHelper* helper_ = nullptr;
    DWORD allowed_ = 0;
};

} // namespace

bool registerTarget(HWND hwnd, DropCallbacks callbacks) {
    auto* t = new DropTarget(hwnd, std::move(callbacks));
    const HRESULT hr = RegisterDragDrop(hwnd, t);
    t->Release();   // RegisterDragDrop holds its own reference
    return SUCCEEDED(hr);
}

void revokeTarget(HWND hwnd) { RevokeDragDrop(hwnd); }

DWORD doDrag(HWND source, const std::wstring& text, DWORD allowed) {
    IDataObject* data = nullptr;
    if (FAILED(SHCreateDataObject(nullptr, 0, nullptr, nullptr, IID_PPV_ARGS(&data)))) return DROPEFFECT_NONE;
    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        if (void* p = GlobalLock(h)) {
            memcpy(p, text.c_str(), bytes);
            GlobalUnlock(h);
            FORMATETC fmt{CF_UNICODETEXT, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
            STGMEDIUM med{};
            med.tymed = TYMED_HGLOBAL;
            med.hGlobal = h;
            if (FAILED(data->SetData(&fmt, &med, TRUE))) GlobalFree(h);   // on success the object owns it
        } else {
            GlobalFree(h);
        }
    }
    // SHDoDragDrop: default drop source (Esc, mouse buttons) and the drag image from the window
    DWORD effect = DROPEFFECT_NONE;
    if (SHDoDragDrop(source, data, nullptr, allowed, &effect) != DRAGDROP_S_DROP) effect = DROPEFFECT_NONE;
    data->Release();
    return effect;
}

std::vector<std::filesystem::path> filesOf(IDataObject* data) {
    std::vector<std::filesystem::path> files;
    FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM med{};
    if (!data || FAILED(data->GetData(&fmt, &med))) return files;
    if (auto drop = static_cast<HDROP>(GlobalLock(med.hGlobal))) {
        const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < n; ++i) {
            const UINT len = DragQueryFileW(drop, i, nullptr, 0);
            std::wstring f(len + 1, L'\0');
            DragQueryFileW(drop, i, f.data(), len + 1);
            f.resize(len);
            if (!f.empty()) files.emplace_back(std::move(f));
        }
        GlobalUnlock(med.hGlobal);
    }
    ReleaseStgMedium(&med);
    return files;
}

std::optional<std::wstring> textOf(IDataObject* data) {
    FORMATETC fmt{CF_UNICODETEXT, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM med{};
    if (!data || FAILED(data->GetData(&fmt, &med))) return std::nullopt;
    std::optional<std::wstring> text;
    if (auto* p = static_cast<const wchar_t*>(GlobalLock(med.hGlobal))) {
        text = std::wstring(p, wcsnlen(p, GlobalSize(med.hGlobal) / sizeof(wchar_t)));
        GlobalUnlock(med.hGlobal);
    }
    ReleaseStgMedium(&med);
    return text;
}

DWORD chooseEffect(DWORD keys, DWORD allowed, bool preferCopy) {
    if ((keys & MK_CONTROL) && (allowed & DROPEFFECT_COPY)) return DROPEFFECT_COPY;
    if ((keys & MK_SHIFT) && (allowed & DROPEFFECT_MOVE)) return DROPEFFECT_MOVE;
    if (preferCopy && (allowed & DROPEFFECT_COPY)) return DROPEFFECT_COPY;
    if (allowed & DROPEFFECT_MOVE) return DROPEFFECT_MOVE;
    if (allowed & DROPEFFECT_COPY) return DROPEFFECT_COPY;
    return DROPEFFECT_NONE;
}

} // namespace lvw::dnd
