#include "ui/OsFileDrag.h"

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <ole2.h>
#include <shlobj.h>

#include <atomic>
#include <cstring>
#include <string>
#include <vector>

namespace retrocap {

namespace {

std::wstring utf8ToWidePath(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, out.data(), needed);
    if (!out.empty() && out.back() == L'\0') {
        out.pop_back();
    }
    for (wchar_t& ch : out) {
        if (ch == L'/') {
            ch = L'\\';
        }
    }
    return out;
}

HGLOBAL buildHdropGlobal(const std::vector<std::string>& utf8Paths) {
    std::vector<std::wstring> widePaths;
    widePaths.reserve(utf8Paths.size());
    size_t totalChars = 1; // final double-null terminator
    for (const std::string& p : utf8Paths) {
        std::wstring wp = utf8ToWidePath(p);
        if (!wp.empty()) {
            totalChars += wp.size() + 1;
            widePaths.push_back(std::move(wp));
        }
    }
    if (widePaths.empty()) {
        return nullptr;
    }

    const size_t totalBytes = sizeof(DROPFILES) + totalChars * sizeof(wchar_t);
    HGLOBAL hGlobal = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, totalBytes);
    if (!hGlobal) {
        return nullptr;
    }
    void* mem = GlobalLock(hGlobal);
    if (!mem) {
        GlobalFree(hGlobal);
        return nullptr;
    }

    auto* df = static_cast<DROPFILES*>(mem);
    df->pFiles = sizeof(DROPFILES);
    df->pt.x = 0;
    df->pt.y = 0;
    df->fNC = FALSE;
    df->fWide = TRUE;

    wchar_t* dst = reinterpret_cast<wchar_t*>(static_cast<BYTE*>(mem) + sizeof(DROPFILES));
    for (const std::wstring& wp : widePaths) {
        const size_t copyBytes = (wp.size() + 1) * sizeof(wchar_t);
        std::memcpy(dst, wp.c_str(), copyBytes);
        dst += wp.size() + 1;
    }
    *dst = L'\0';

    GlobalUnlock(hGlobal);
    return hGlobal;
}

class SingleFormatEtcEnum final : public IEnumFORMATETC {
public:
    explicit SingleFormatEtcEnum(const FORMATETC& fmt, ULONG index = 0)
        : fmt_(fmt), index_(index) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) {
            return E_POINTER;
        }
        if (riid == IID_IUnknown || riid == IID_IEnumFORMATETC) {
            *ppv = static_cast<IEnumFORMATETC*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++refCount_;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refCount_;
        if (n == 0) {
            delete this;
        }
        return n;
    }

    HRESULT STDMETHODCALLTYPE Next(ULONG celt, FORMATETC* rgelt, ULONG* pceltFetched) override {
        if (!rgelt) {
            return E_POINTER;
        }
        if (celt == 0) {
            if (pceltFetched) {
                *pceltFetched = 0;
            }
            return S_OK;
        }
        if (index_ == 0) {
            rgelt[0] = fmt_;
            index_ = 1;
            if (pceltFetched) {
                *pceltFetched = 1;
            }
            return (celt == 1) ? S_OK : S_FALSE;
        }
        if (pceltFetched) {
            *pceltFetched = 0;
        }
        return S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE Skip(ULONG celt) override {
        index_ += celt;
        return (index_ <= 1) ? S_OK : S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE Reset() override {
        index_ = 0;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Clone(IEnumFORMATETC** ppEnum) override {
        if (!ppEnum) {
            return E_POINTER;
        }
        *ppEnum = new SingleFormatEtcEnum(fmt_, index_);
        return S_OK;
    }

private:
    std::atomic<ULONG> refCount_{ 1 };
    FORMATETC fmt_{};
    ULONG index_ = 0;
};

class FileDropDataObject final : public IDataObject {
public:
    explicit FileDropDataObject(std::vector<std::string> paths)
        : paths_(std::move(paths)) {
        fmt_.cfFormat = CF_HDROP;
        fmt_.ptd = nullptr;
        fmt_.dwAspect = DVASPECT_CONTENT;
        fmt_.lindex = -1;
        fmt_.tymed = TYMED_HGLOBAL;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) {
            return E_POINTER;
        }
        if (riid == IID_IUnknown || riid == IID_IDataObject) {
            *ppv = static_cast<IDataObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++refCount_;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refCount_;
        if (n == 0) {
            delete this;
        }
        return n;
    }

    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* pformatetcIn, STGMEDIUM* pmedium) override {
        if (!pformatetcIn || !pmedium) {
            return E_POINTER;
        }
        const HRESULT q = QueryGetData(pformatetcIn);
        if (FAILED(q)) {
            return q;
        }
        HGLOBAL hDrop = buildHdropGlobal(paths_);
        if (!hDrop) {
            return E_OUTOFMEMORY;
        }
        pmedium->tymed = TYMED_HGLOBAL;
        pmedium->hGlobal = hDrop;
        pmedium->pUnkForRelease = nullptr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* pformatetc) override {
        if (!pformatetc) {
            return E_POINTER;
        }
        if (pformatetc->cfFormat != CF_HDROP) {
            return DV_E_FORMATETC;
        }
        if ((pformatetc->tymed & TYMED_HGLOBAL) == 0) {
            return DV_E_TYMED;
        }
        if (pformatetc->dwAspect != DVASPECT_CONTENT) {
            return DV_E_DVASPECT;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* pformatetcOut) override {
        if (!pformatetcOut) {
            return E_POINTER;
        }
        pformatetcOut->ptd = nullptr;
        return DATA_S_SAMEFORMATETC;
    }

    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD dwDirection, IEnumFORMATETC** ppenumFormatEtc) override {
        if (!ppenumFormatEtc) {
            return E_POINTER;
        }
        if (dwDirection != DATADIR_GET) {
            *ppenumFormatEtc = nullptr;
            return E_NOTIMPL;
        }
        *ppenumFormatEtc = new SingleFormatEtcEnum(fmt_);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }

    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }

    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }

private:
    std::atomic<ULONG> refCount_{ 1 };
    std::vector<std::string> paths_;
    FORMATETC fmt_{};
};

class SimpleDropSource final : public IDropSource {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) {
            return E_POINTER;
        }
        if (riid == IID_IUnknown || riid == IID_IDropSource) {
            *ppv = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++refCount_;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refCount_;
        if (n == 0) {
            delete this;
        }
        return n;
    }

    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL fEscapePressed, DWORD grfKeyState) override {
        if (fEscapePressed) {
            return DRAGDROP_S_CANCEL;
        }
        if ((grfKeyState & MK_LBUTTON) == 0) {
            return DRAGDROP_S_DROP;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override {
        return DRAGDROP_S_USEDEFAULTCURSORS;
    }

private:
    std::atomic<ULONG> refCount_{ 1 };
};

} // namespace

FileDragOutcome startOsFileDragWin32(const std::vector<std::string>& utf8FilePaths) noexcept {
    if (utf8FilePaths.empty()) {
        return FileDragOutcome::Failed;
    }

    try {
        const HRESULT oleHr = OleInitialize(nullptr);
        const bool needUninit = SUCCEEDED(oleHr);

        auto* dataObj = new FileDropDataObject(utf8FilePaths);
        auto* dropSrc = new SimpleDropSource();

        DWORD effect = DROPEFFECT_NONE;
        const HRESULT hr = DoDragDrop(dataObj, dropSrc, DROPEFFECT_COPY, &effect);

        dropSrc->Release();
        dataObj->Release();

        if (needUninit) {
            OleUninitialize();
        }

        if (hr == DRAGDROP_S_DROP && effect != DROPEFFECT_NONE) {
            return FileDragOutcome::Dropped;
        }
        if (hr == DRAGDROP_S_CANCEL || hr == DRAGDROP_S_DROP) {
            return FileDragOutcome::Cancelled;
        }
        return FileDragOutcome::Failed;
    } catch (...) {
        return FileDragOutcome::Failed;
    }
}

} // namespace retrocap

#endif // _WIN32
