// Explorer's thumbnails of parts, assemblies and drawings: the picture each file keeps of itself
// (thumb.png, ADR 0008). The installer registers it for .blpart, .blasm and .bldraw
// (installer/BrokenLiquid.iss) and Windows hands it the file as a stream. It is loaded into Explorer
// itself (isolation is off: Windows' isolated thumbnail process does not see classes registered for
// one user) and into other programs' file dialogs, none of which look for DLLs beside this one, so
// it has nothing in it but Windows and the C++ library, which is linked in.

#include "shell/ZipEntry.h"

#include <windows.h>

#include <shlwapi.h>
#include <thumbcache.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <new>

using Microsoft::WRL::ComPtr;

namespace {

// {2B3D2684-8275-4D90-BB6D-3B479934CE60}, as the installer registers it.
constexpr CLSID kProviderId = {0x2b3d2684, 0x8275, 0x4d90, {0xbb, 0x6d, 0x3b, 0x47, 0x99, 0x34, 0xce, 0x60}};

constexpr const char* kPictureEntry = "thumb.png"; // doc::kThumbnailEntry
constexpr std::size_t kPictureLimit = 8u << 20;    // a thumb.png of 256 × 256 is far smaller
constexpr UINT kPictureSideLimit = 4096;

std::atomic<long> g_objects{0};
std::atomic<long> g_locks{0};

class Provider final : public IInitializeWithStream, public IThumbnailProvider {
public:
    Provider() { ++g_objects; }
    Provider(const Provider&) = delete;
    Provider& operator=(const Provider&) = delete;

    IFACEMETHODIMP QueryInterface(REFIID iid, void** out) override {
        static const QITAB kInterfaces[] = {
            QITABENT(Provider, IInitializeWithStream),
            QITABENT(Provider, IThumbnailProvider),
            {nullptr, 0},
        };
        return QISearch(this, kInterfaces, iid, out);
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(++m_references); }
    IFACEMETHODIMP_(ULONG) Release() override {
        const long left = --m_references;
        if (left == 0) {
            delete this;
        }
        return static_cast<ULONG>(left);
    }

    IFACEMETHODIMP Initialize(IStream* stream, DWORD /*mode*/) override {
        if (!stream) {
            return E_INVALIDARG;
        }
        if (m_stream) {
            return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        }
        m_stream = stream;
        return S_OK;
    }

    IFACEMETHODIMP GetThumbnail(UINT size, HBITMAP* bitmap, WTS_ALPHATYPE* alpha) override {
        if (!bitmap || !alpha) {
            return E_POINTER;
        }
        *bitmap = nullptr;
        if (!m_stream) {
            return E_UNEXPECTED;
        }
        if (size == 0) {
            return E_INVALIDARG;
        }
        try {
            return draw(size, bitmap, alpha);
        } catch (...) { // nothing may leave for Explorer
            return E_OUTOFMEMORY;
        }
    }

private:
    ~Provider() { --g_objects; }

    bool read(std::uint64_t offset, void* into, std::size_t size) const {
        LARGE_INTEGER to{};
        to.QuadPart = static_cast<LONGLONG>(offset);
        if (FAILED(m_stream->Seek(to, STREAM_SEEK_SET, nullptr))) {
            return false;
        }
        auto* at = static_cast<BYTE*>(into);
        while (size > 0) {
            ULONG got = 0;
            const auto ask = static_cast<ULONG>(std::min<std::size_t>(size, 1u << 30));
            if (FAILED(m_stream->Read(at, ask, &got)) || got == 0) {
                return false;
            }
            at += got;
            size -= got;
        }
        return true;
    }

    HRESULT draw(UINT size, HBITMAP* bitmap, WTS_ALPHATYPE* alpha) const {
        STATSTG stat{};
        HRESULT hr = m_stream->Stat(&stat, STATFLAG_NONAME);
        if (FAILED(hr)) {
            return hr;
        }
        const auto png = bl::shell::readZipEntry(
            stat.cbSize.QuadPart, [this](std::uint64_t offset, void* into, std::size_t count) { return read(offset, into, count); },
            kPictureEntry, kPictureLimit);
        if (!png || png->empty()) {
            return E_FAIL; // an older file, or a damaged one: Explorer shows the icon of its type
        }

        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICStream> source;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
            FAILED(hr = factory->CreateStream(&source)) ||
            FAILED(hr = source->InitializeFromMemory(const_cast<BYTE*>(png->data()), static_cast<DWORD>(png->size()))) ||
            FAILED(hr = factory->CreateDecoderFromStream(source.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
            FAILED(hr = decoder->GetFrame(0, &frame))) {
            return hr;
        }
        UINT width = 0;
        UINT height = 0;
        if (FAILED(hr = frame->GetSize(&width, &height))) {
            return hr;
        }
        if (width == 0 || height == 0 || width > kPictureSideLimit || height > kPictureSideLimit) {
            return E_FAIL; // nothing, or a picture no BrokenLiquid made
        }
        // Never larger than asked: Explorer makes it larger itself where it needs to.
        ComPtr<IWICBitmapSource> picture = frame;
        if (width > size || height > size) {
            const double scale = static_cast<double>(size) / std::max(width, height);
            width = std::max(1u, static_cast<UINT>(width * scale + 0.5));
            height = std::max(1u, static_cast<UINT>(height * scale + 0.5));
            ComPtr<IWICBitmapScaler> scaler;
            if (FAILED(hr = factory->CreateBitmapScaler(&scaler)) ||
                FAILED(hr = scaler->Initialize(picture.Get(), width, height, WICBitmapInterpolationModeHighQualityCubic))) {
                return hr;
            }
            picture = scaler;
        }
        ComPtr<IWICBitmapSource> pixels;
        if (FAILED(hr = WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, picture.Get(), &pixels))) {
            return hr;
        }

        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = static_cast<LONG>(width);
        info.bmiHeader.biHeight = -static_cast<LONG>(height); // top row first
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP made = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!made) {
            return E_OUTOFMEMORY;
        }
        if (FAILED(hr = pixels->CopyPixels(nullptr, width * 4, width * 4 * height, static_cast<BYTE*>(bits)))) {
            DeleteObject(made);
            return hr;
        }
        *bitmap = made;
        *alpha = WTSAT_ARGB;
        return S_OK;
    }

    std::atomic<long> m_references{1};
    ComPtr<IStream> m_stream;
};

class Factory final : public IClassFactory {
public:
    IFACEMETHODIMP QueryInterface(REFIID iid, void** out) override {
        static const QITAB kInterfaces[] = {
            QITABENT(Factory, IClassFactory),
            {nullptr, 0},
        };
        return QISearch(this, kInterfaces, iid, out);
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return 2; } // lives as long as the DLL
    IFACEMETHODIMP_(ULONG) Release() override { return 1; }

    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID iid, void** out) override {
        if (!out) {
            return E_POINTER;
        }
        *out = nullptr;
        if (outer) {
            return CLASS_E_NOAGGREGATION;
        }
        auto* provider = new (std::nothrow) Provider;
        if (!provider) {
            return E_OUTOFMEMORY;
        }
        const HRESULT hr = provider->QueryInterface(iid, out);
        provider->Release();
        return hr;
    }
    IFACEMETHODIMP LockServer(BOOL lock) override {
        if (lock) {
            ++g_locks;
        } else {
            --g_locks;
        }
        return S_OK;
    }
};

Factory g_factory;

} // namespace

// As declared by Windows (combaseapi.h).
_Use_decl_annotations_ STDAPI DllGetClassObject(REFCLSID id, REFIID iid, void** out) {
    if (!out) {
        return E_POINTER;
    }
    *out = nullptr;
    if (!IsEqualCLSID(id, kProviderId)) {
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    return g_factory.QueryInterface(iid, out);
}

_Use_decl_annotations_ STDAPI DllCanUnloadNow() { return g_objects == 0 && g_locks == 0 ? S_OK : S_FALSE; }
