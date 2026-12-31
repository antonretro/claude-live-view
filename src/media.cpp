#include "media.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfplay.h>
#include <mfreadwrite.h>
#include <objidl.h>
#include <propvarutil.h>
#include <shlwapi.h>
#include <wincodec.h>

// in mfplat.dll, but missing from this compiler's headers
extern "C" HRESULT WINAPI MFCreateMFByteStreamOnStream(IStream* stream, IMFByteStream** out);
static const GUID NOGUID = {};

template <class T> struct Ptr {
    T* p = nullptr;
    ~Ptr() { if (p) p->Release(); }
    T** operator&() { return &p; }
    T* operator->() { return p; }
    explicit operator bool() const { return p != nullptr; }
};

// A read-only stream over a file that never blocks other programs.
struct FileStream : IStream {
    std::atomic<long> refs{1};
    HANDLE h;
    explicit FileStream(HANDLE f) : h(f) {}
    virtual ~FileStream() { CloseHandle(h); }
    STDMETHODIMP QueryInterface(REFIID r, void** o) override {
        if (r == IID_IUnknown || r == IID_IStream || r == IID_ISequentialStream) { *o = this; AddRef(); return S_OK; }
        *o = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs; }
    STDMETHODIMP_(ULONG) Release() override { long n = --refs; if (!n) delete this; return n; }
    STDMETHODIMP Read(void* b, ULONG n, ULONG* got) override { DWORD g = 0; BOOL ok = ReadFile(h, b, n, &g, nullptr); if (got) *got = g; return !ok ? E_FAIL : g < n ? S_FALSE : S_OK; }
    STDMETHODIMP Seek(LARGE_INTEGER m, DWORD o, ULARGE_INTEGER* np) override { LARGE_INTEGER r; if (!SetFilePointerEx(h, m, &r, o)) return E_FAIL; if (np) np->QuadPart = r.QuadPart; return S_OK; }
    STDMETHODIMP Stat(STATSTG* s, DWORD) override { ZeroMemory(s, sizeof *s); s->type = STGTY_STREAM; LARGE_INTEGER z; GetFileSizeEx(h, &z); s->cbSize.QuadPart = z.QuadPart; return S_OK; }
    STDMETHODIMP Write(const void*, ULONG, ULONG*) override { return STG_E_ACCESSDENIED; }
    STDMETHODIMP SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
    STDMETHODIMP CopyTo(IStream*, ULARGE_INTEGER, ULARGE_INTEGER*, ULARGE_INTEGER*) override { return E_NOTIMPL; }
    STDMETHODIMP Commit(DWORD) override { return S_OK; }
    STDMETHODIMP Revert() override { return S_OK; }
    STDMETHODIMP LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP Clone(IStream**) override { return E_NOTIMPL; }
};

static IWICImagingFactory* wic() {
    static thread_local IWICImagingFactory* f = nullptr;
    if (!f) {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory, (void**)&f);
    }
    return f;
}
bool decodeImage(const void* data, size_t n, int maxSide, Image& out) {
    IWICImagingFactory* f = wic();
    if (!f || !n || n > 0x7fffffff) return false;
    Ptr<IWICStream> st;
    Ptr<IWICBitmapDecoder> d;
    Ptr<IWICBitmapFrameDecode> fr;
    if (FAILED(f->CreateStream(&st)) || FAILED(st->InitializeFromMemory((BYTE*)data, (DWORD)n))) return false;
    if (FAILED(f->CreateDecoderFromStream(st.p, nullptr, WICDecodeMetadataCacheOnDemand, &d)) || FAILED(d->GetFrame(0, &fr))) return false;
    UINT w = 0, h = 0;
    fr->GetSize(&w, &h);
    if (!w || !h || (u64)w * h > 200000000ull) return false;
    double k = std::min(1.0, (double)maxSide / std::max(w, h));
    UINT W2 = std::max(1u, (UINT)(w * k + 0.5)), H2 = std::max(1u, (UINT)(h * k + 0.5));
    IWICBitmapSource* src = fr.p;
    Ptr<IWICBitmapScaler> sc;
    if (k < 1) {
        if (FAILED(f->CreateBitmapScaler(&sc)) || FAILED(sc->Initialize(fr.p, W2, H2, WICBitmapInterpolationModeFant))) return false;
        src = sc.p;
    }
    Ptr<IWICFormatConverter> cv;
    if (FAILED(f->CreateFormatConverter(&cv)) ||
        FAILED(cv->Initialize(src, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return false;
    out.w = W2; out.h = H2;
    out.px.resize((size_t)W2 * H2);
    return SUCCEEDED(cv->CopyPixels(nullptr, W2 * 4, W2 * 4 * H2, (BYTE*)out.px.data()));
}
bool loadPicture(const std::string& p, int maxSide, Image& out) {
    std::string d;
    return readWhole(p, 120u << 20, d) && decodeImage(d.data(), d.size(), maxSide, out);
}

static bool mf() {
    static bool ok = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    return ok;
}
static bool reader(const std::string& path, IMFSourceReader** r, bool convert) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (!mf()) return false;
    HANDLE h = openShared(path);
    if (h == INVALID_HANDLE_VALUE) return false;
    Ptr<IStream> st;
    st.p = new FileStream(h);
    Ptr<IMFByteStream> bs;
    if (FAILED(MFCreateMFByteStreamOnStream(st.p, &bs))) return false;
    Ptr<IMFAttributes> ba;
    if (SUCCEEDED(bs->QueryInterface(IID_IMFAttributes, (void**)&ba))) ba->SetString(MF_BYTESTREAM_ORIGIN_NAME, W(fileName(path)).c_str());
    Ptr<IMFAttributes> at;
    MFCreateAttributes(&at, 1);
    if (convert) at->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    return SUCCEEDED(MFCreateSourceReaderFromByteStream(bs.p, at.p, r));
}
static double lengthOf(IMFSourceReader* r) {
    PROPVARIANT v;
    PropVariantInit(&v);
    double s = 0;
    if (SUCCEEDED(r->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &v))) s = v.uhVal.QuadPart / 1e7;
    PropVariantClear(&v);
    return s;
}
bool clipFrame(const std::string& path, int maxSide, Image& out, double* sec) {
    Ptr<IMFSourceReader> r;
    if (!reader(path, &r, true)) return false;
    if (sec) *sec = lengthOf(r.p);
    const DWORD V = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;
    Ptr<IMFMediaType> t;
    MFCreateMediaType(&t);
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    t->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    r->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    r->SetStreamSelection(V, TRUE);
    if (FAILED(r->SetCurrentMediaType(V, nullptr, t.p))) return false;
    if (sec && *sec > 2) {
        PROPVARIANT v;
        PropVariantInit(&v);
        v.vt = VT_I8;
        v.hVal.QuadPart = (LONGLONG)(*sec * 0.25 * 1e7);
        r->SetCurrentPosition(NOGUID, v);
    }
    Ptr<IMFMediaType> c;
    UINT32 w = 0, h = 0;
    LONG stride = 0;
    if (FAILED(r->GetCurrentMediaType(V, &c)) || FAILED(MFGetAttributeSize(c.p, MF_MT_FRAME_SIZE, &w, &h)) || !w || !h) return false;
    if (FAILED(c->GetUINT32(MF_MT_DEFAULT_STRIDE, (UINT32*)&stride))) stride = (LONG)w * 4;
    for (int i = 0; i < 40; i++) {
        DWORD fl = 0;
        LONGLONG ts;
        Ptr<IMFSample> s;
        if (FAILED(r->ReadSample(V, 0, nullptr, &fl, &ts, &s)) || (fl & MF_SOURCE_READERF_ENDOFSTREAM)) return false;
        if (!s) continue;
        Ptr<IMFMediaBuffer> b;
        BYTE* d;
        DWORD n;
        if (FAILED(s->ConvertToContiguousBuffer(&b)) || FAILED(b->Lock(&d, nullptr, &n))) return false;
        UINT ps = (UINT)abs(stride);
        bool ok = n >= (u64)ps * h;
        if (ok) {
            int k = std::max(1, (int)std::max((w + maxSide - 1) / maxSide, (h + maxSide - 1) / maxSide));
            out.w = w / k; out.h = h / k;
            out.px.resize((size_t)out.w * out.h);
            for (int y = 0; y < out.h; y++) for (int x = 0; x < out.w; x++) {
                unsigned a[3] = {0, 0, 0};
                for (int yy = 0; yy < k; yy++) for (int xx = 0; xx < k; xx++) {
                    UINT row = y * k + yy;
                    if (stride < 0) row = h - 1 - row;
                    const BYTE* q = d + (size_t)row * ps + (x * k + xx) * 4;
                    a[0] += q[0]; a[1] += q[1]; a[2] += q[2];
                }
                unsigned kk = k * k;
                out.px[(size_t)y * out.w + x] = 0xFF000000u | (a[2] / kk) << 16 | (a[1] / kk) << 8 | a[0] / kk;
            }
        }
        b->Unlock();
        return ok;
    }
    return false;
}
bool soundShape(const std::string& path, int n, std::vector<float>& out, double* sec) {
    Ptr<IMFSourceReader> r;
    if (!reader(path, &r, false)) return false;
    double len = lengthOf(r.p);
    if (sec) *sec = len;
    if (len <= 0 || len > 1200) return false;
    const DWORD A = (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;
    Ptr<IMFMediaType> t, c;
    MFCreateMediaType(&t);
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    t->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    if (FAILED(r->SetCurrentMediaType(A, nullptr, t.p)) || FAILED(r->GetCurrentMediaType(A, &c))) return false;
    UINT32 ch = 2, rate = 44100;
    c->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch);
    c->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
    out.assign(n, 0);
    u64 pos = 0, total = (u64)(len * rate) + 1;
    for (;;) {
        DWORD fl = 0;
        Ptr<IMFSample> s;
        if (FAILED(r->ReadSample(A, 0, nullptr, &fl, nullptr, &s)) || (fl & MF_SOURCE_READERF_ENDOFSTREAM)) break;
        if (!s) continue;
        Ptr<IMFMediaBuffer> b;
        BYTE* d;
        DWORD m;
        if (FAILED(s->ConvertToContiguousBuffer(&b)) || FAILED(b->Lock(&d, nullptr, &m))) break;
        const int16_t* q = (const int16_t*)d;
        for (DWORD i = 0; i < m / 2 / ch; i += 4) {
            size_t k = (size_t)((pos + i) * n / total);
            if (k < (size_t)n) out[k] = std::max(out[k], std::abs((int)q[i * ch]) / 32768.f);
        }
        pos += m / 2 / ch;
        b->Unlock();
    }
    return pos > 0;
}

// ----------------------------------------------------------------- playing

struct Player : IMFPMediaPlayerCallback {
    std::atomic<long> refs{1};
    IMFPMediaPlayer* mp = nullptr;
    HWND notify = nullptr;
    UINT msg = 0;
    std::atomic<bool> playing{false}, failed{false}, ended{false};
    STDMETHODIMP QueryInterface(REFIID r, void** o) override {
        if (r == IID_IUnknown || r == __uuidof(IMFPMediaPlayerCallback)) { *o = this; AddRef(); return S_OK; }
        *o = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs; }
    STDMETHODIMP_(ULONG) Release() override { long n = --refs; if (!n) delete this; return n; }
    virtual ~Player() {}
    STDMETHODIMP_(void) OnMediaPlayerEvent(MFP_EVENT_HEADER* e) override {
        if (FAILED(e->hrEvent)) failed = true;
        else if (e->eEventType == MFP_EVENT_TYPE_MEDIAITEM_CREATED) mp->SetMediaItem(((MFP_MEDIAITEM_CREATED_EVENT*)e)->pMediaItem);
        else if (e->eEventType == MFP_EVENT_TYPE_MEDIAITEM_SET) { mp->SetAspectRatioMode(MFVideoARMode_PreservePicture); mp->UpdateVideo(); mp->Play(); }
        else if (e->eEventType == MFP_EVENT_TYPE_PLAY) { playing = true; ended = false; }
        else if (e->eEventType == MFP_EVENT_TYPE_PAUSE || e->eEventType == MFP_EVENT_TYPE_STOP) playing = false;
        else if (e->eEventType == MFP_EVENT_TYPE_PLAYBACK_ENDED) { playing = false; ended = true; }
        PostMessageW(notify, msg, 0, 0);
    }
};
Player* playerOpen(const std::string& path, HWND video, HWND notify, UINT msg) {
    auto* p = new Player;
    p->notify = notify;
    p->msg = msg;
    HANDLE h = openShared(path);
    if (!mf() || h == INVALID_HANDLE_VALUE || FAILED(MFPCreateMediaPlayer(nullptr, FALSE, 0, p, video, &p->mp))) {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        p->failed = true;
        return p;
    }
    Ptr<IStream> st;
    st.p = new FileStream(h);
    Ptr<IMFByteStream> bs;
    Ptr<IMFAttributes> ba;
    if (FAILED(MFCreateMFByteStreamOnStream(st.p, &bs))) { p->failed = true; return p; }
    if (SUCCEEDED(bs->QueryInterface(IID_IMFAttributes, (void**)&ba))) ba->SetString(MF_BYTESTREAM_ORIGIN_NAME, W(fileName(path)).c_str());
    if (FAILED(p->mp->CreateMediaItemFromObject(bs.p, FALSE, 0, nullptr))) p->failed = true;
    return p;
}
void playerClose(Player* p) {
    if (!p) return;
    if (p->mp) { p->mp->Shutdown(); p->mp->Release(); p->mp = nullptr; }
    p->Release();
}
void playerToggle(Player* p) {
    if (!p || !p->mp) return;
    if (p->playing) p->mp->Pause();
    else { if (p->ended) playerSeek(p, 0); p->mp->Play(); }
}
bool playerPlaying(Player* p) { return p && p->playing; }
bool playerFailed(Player* p) { return !p || p->failed; }
static double sec(PROPVARIANT& v) { double s = v.vt == VT_I8 ? v.hVal.QuadPart / 1e7 : 0; PropVariantClear(&v); return s; }
double playerPos(Player* p) { PROPVARIANT v; PropVariantInit(&v); if (!p || !p->mp || FAILED(p->mp->GetPosition(MFP_POSITIONTYPE_100NS, &v))) return 0; return sec(v); }
double playerLen(Player* p) { PROPVARIANT v; PropVariantInit(&v); if (!p || !p->mp || FAILED(p->mp->GetDuration(MFP_POSITIONTYPE_100NS, &v))) return 0; return sec(v); }
void playerSeek(Player* p, double s) {
    if (!p || !p->mp) return;
    PROPVARIANT v;
    PropVariantInit(&v);
    v.vt = VT_I8;
    v.hVal.QuadPart = (LONGLONG)(s * 1e7);
    p->mp->SetPosition(MFP_POSITIONTYPE_100NS, &v);
}
void playerResize(Player* p) { if (p && p->mp) p->mp->UpdateVideo(); }
