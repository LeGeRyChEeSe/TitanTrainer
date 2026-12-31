#include "VideoExport.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <codecapi.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "mfuuid.lib")

using Microsoft::WRL::ComPtr;
using VideoExport::State;

namespace {

constexpr int kRing = 8;          // pictures on their way from the graphics card to the encoder
constexpr int kRate = 48000;      // sound samples per second
constexpr int kJump = kRate / 125; // a sound packet lost (10 ms) is replaced by silence, a smaller distance is clock drift
// Windows stamps this kind of recording later than the speakers play it: 23 to 43 ms, measured. Not all is taken
// off, because sound that is early is more noticeable than sound that is late.
constexpr LONGLONG kSoundLate = 250'000;
constexpr LONGLONG kSecond = 10'000'000; // in the 100 ns units of Media Foundation

LONGLONG Now() {
    static const LONGLONG rate = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f.QuadPart; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return c.QuadPart / rate * kSecond + c.QuadPart % rate * kSecond / rate;
}

std::string Hex(const char* what, HRESULT hr) {
    char text[160];
    std::snprintf(text, sizeof text, "%s (0x%08lX)", what, static_cast<unsigned long>(hr));
    return text;
}

// Found at run time: linked directly, the plugin would not load on a Windows without them. Never freed, because
// their own threads can outlive the last call.
template <class T> T Find(const wchar_t* dll, const char* name) {
    const HMODULE module = LoadLibraryW(dll);
    return module ? reinterpret_cast<T>(GetProcAddress(module, name)) : nullptr;
}

struct MediaFoundation {
    decltype(&MFStartup) startup = Find<decltype(&MFStartup)>(L"mfplat.dll", "MFStartup");
    decltype(&MFShutdown) shutdown = Find<decltype(&MFShutdown)>(L"mfplat.dll", "MFShutdown");
    decltype(&MFCreateAttributes) attributes = Find<decltype(&MFCreateAttributes)>(L"mfplat.dll", "MFCreateAttributes");
    decltype(&MFCreateMediaType) mediaType = Find<decltype(&MFCreateMediaType)>(L"mfplat.dll", "MFCreateMediaType");
    decltype(&MFCreateFile) file = Find<decltype(&MFCreateFile)>(L"mfplat.dll", "MFCreateFile");
    decltype(&MFCreateSample) sample = Find<decltype(&MFCreateSample)>(L"mfplat.dll", "MFCreateSample");
    decltype(&MFCreateMemoryBuffer) buffer = Find<decltype(&MFCreateMemoryBuffer)>(L"mfplat.dll", "MFCreateMemoryBuffer");
    decltype(&MFCreateSinkWriterFromURL) sinkWriter = Find<decltype(&MFCreateSinkWriterFromURL)>(L"mfreadwrite.dll", "MFCreateSinkWriterFromURL");
    bool ok = startup && shutdown && attributes && mediaType && file && sample && buffer && sinkWriter && SUCCEEDED(startup(MF_VERSION, MFSTARTUP_LITE));
    ~MediaFoundation() { if (ok) shutdown(); }
};

struct Com {
    bool ok = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    ~Com() { if (ok) CoUninitialize(); }
};

struct Event {
    HANDLE handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ~Event() { if (handle) CloseHandle(handle); }
};

struct Activated : Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, Microsoft::WRL::FtmBase, IActivateAudioInterfaceCompletionHandler> {
    Event done;
    STDMETHOD(ActivateCompleted)(IActivateAudioInterfaceAsyncOperation*) override { SetEvent(done.handle); return S_OK; }
};

// RGB to NV12 (BT.709, limited range), scaled down by averaging. Two by two pixels at a time: four brightnesses at the
// top of the texture, one colour below. H.264 players expect the colour at the left pixel, not between the two.
constexpr char kShader[] = R"(
Texture2D<float4> src : register(t120);
SamplerState lin : register(s15);
RWTexture2D<unorm float> dst : register(u7);
float3 Px(int2 p) {
    float3 c = 0;
    p.x = max(p.x, 0);
    [unroll] for (int j = 0; j < TAPS; ++j) [unroll] for (int i = 0; i < TAPS; ++i)
        c += src.SampleLevel(lin, (p + (float2(i, j) + 0.5) / TAPS) * float2(USEDW, USEDH) / float2(OUTW, OUTH) / float2(SRCW, SRCH), 0).rgb;
    return c / (TAPS * TAPS);
}
static const float3 kLuma = float3(0.2126, 0.7152, 0.0722);
[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) {
    int2 p = id.xy * 2;
    if (p.x >= OUTW || p.y >= OUTH) return;
    float3 colour = 0;
    [unroll] for (int y = 0; y < 2; ++y) {
        float3 a = Px(p + int2(0, y)), b = Px(p + int2(1, y));
        dst[p + int2(0, y)] = dot(a, kLuma) * 219 / 255 + 16.0 / 255;
        dst[p + int2(1, y)] = dot(b, kLuma) * 219 / 255 + 16.0 / 255;
        colour += (Px(p + int2(-1, y)) + 2 * a + b) / 8;
    }
    float luma = dot(colour, kLuma);
    dst[int2(p.x, OUTH + p.y / 2)] = (colour.b - luma) / 1.8556 * 224 / 255 + 128.0 / 255;
    dst[int2(p.x + 1, OUTH + p.y / 2)] = (colour.r - luma) / 1.5748 * 224 / 255 + 128.0 / 255;
})";

struct Formats { DXGI_FORMAT copy, read; }; // readable as plain numbers, whatever the back buffer calls them
Formats Readable(DXGI_FORMAT f) {
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        return { DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM };
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        return { DXGI_FORMAT_B8G8R8A8_TYPELESS, DXGI_FORMAT_B8G8R8A8_UNORM };
    case DXGI_FORMAT_B8G8R8X8_TYPELESS: case DXGI_FORMAT_B8G8R8X8_UNORM: case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        return { DXGI_FORMAT_B8G8R8X8_TYPELESS, DXGI_FORMAT_B8G8R8X8_UNORM };
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: case DXGI_FORMAT_R10G10B10A2_UNORM:
        return { DXGI_FORMAT_R10G10B10A2_TYPELESS, DXGI_FORMAT_R10G10B10A2_UNORM };
    default: return { DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN };
    }
}

bool Same(const D3D11_TEXTURE2D_DESC& a, const D3D11_TEXTURE2D_DESC& b) {
    return a.Width == b.Width && a.Height == b.Height && a.Format == b.Format && a.SampleDesc.Count == b.SampleDesc.Count;
}

ComPtr<ID3D11Texture2D> Screen(ID3D11DeviceContext* context, D3D11_TEXTURE2D_DESC& desc) {
    ComPtr<ID3D11RenderTargetView> target;
    context->OMGetRenderTargets(1, &target, nullptr);
    ComPtr<ID3D11Texture2D> screen;
    if (!target) return screen;
    ComPtr<ID3D11Resource> resource;
    target->GetResource(&resource);
    if (SUCCEEDED(resource.As(&screen))) screen->GetDesc(&desc);
    return screen;
}

// One video. Three threads: the game's render thread (Render), the worker (Run) and the sound (Listen).
struct Session {
    enum class Setup { Screen, Compile, Build, Ready }; // of the graphics part
    enum class Use { Free, Copying, Reading, Read };    // Reading: by the worker
    struct Picture {
        ComPtr<ID3D11Texture2D> texture;
        Use use = Use::Free;
        LONGLONG slot = 0; // its place in the video
        D3D11_MAPPED_SUBRESOURCE map{};
    };

    VideoExport::Settings settings;
    std::filesystem::path part;
    std::thread worker, listener;

    std::mutex mutex; // for all that follows, unless noted
    std::condition_variable wake;
    VideoExport::Info info;
    std::string failure;              // tells the worker to give up
    std::atomic<bool> abandon{ false };
    std::atomic<LONGLONG> began{ 0 }; // time of the first picture
    std::atomic<LONGLONG> ended{ 0 };

    Setup setup = Setup::Screen;
    D3D11_TEXTURE2D_DESC screen{};
    int usedWidth = 0, usedHeight = 0; // part of the screen that is recorded
    ComPtr<ID3DBlob> code;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> copy, planes;
    ComPtr<ID3D11ShaderResourceView> copyView;
    ComPtr<ID3D11UnorderedAccessView> planesView;
    ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11SamplerState> sampler;
    Picture ring[kRing];
    LONGLONG lastSlot = -1, lastFrame = 0; // render thread only
    double pace = 0.0;                     // slots per rendered frame, render thread only

    enum class Sound { Waiting, On, Off } soundState = Sound::Waiting;
    std::vector<int16_t> heard; // stereo, not yet taken by the worker
    LONGLONG soundAt = 0;       // samples since the first picture, listener only
    double soundOff = 0.0;      // average distance to where the clock says it should be, listener only

    // Worker only
    ComPtr<IMFByteStream> bytes;
    ComPtr<IMFSinkWriter> writer;
    ComPtr<IMFMediaBuffer> last; // the last picture, to write it again
    DWORD videoStream = 0, soundStream = 0;
    LONGLONG written = 0, soundWritten = 0;
    std::vector<int16_t> sound;

    void Fail(const std::string& why) { // with the mutex
        if (failure.empty()) failure = why;
        wake.notify_all();
    }

    // ---- Render thread

    void Render(ID3D11Device* from) {
        std::unique_lock<std::mutex> lock(mutex);
        if (info.state == State::Done || info.state == State::Failed) { lock.unlock(); FreeGraphics(); return; }
        if (!failure.empty() || abandon) return;
        if (setup != Setup::Ready) {
            if (setup == Setup::Screen && from) {
                from->GetImmediateContext(&context);
                if (Screen(context.Get(), screen)) { device = from; setup = Setup::Compile; wake.notify_all(); }
            } else if (setup == Setup::Build) Build();
            return;
        }
        if (from != device.Get()) return Fail("The game changed its graphics device during the recording");
        Collect();
        if (info.state == State::Recording) Take();
    }

    void Collect() {
        // Finished copies are taken in the order they were made.
        for (Picture& p : ring) if (p.use == Use::Read) { context->Unmap(p.texture.Get(), 0); p.use = Use::Free; }
        for (;;) {
            Picture* next = nullptr;
            for (Picture& p : ring) if (p.use == Use::Copying && (!next || p.slot < next->slot)) next = &p;
            if (!next) return;
            const HRESULT hr = context->Map(next->texture.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &next->map);
            if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return;
            if (FAILED(hr)) return Fail(Hex("The graphics card did not give the picture", hr));
            next->use = Use::Reading;
            wake.notify_all();
        }
    }

    void Take() {
        const LONGLONG now = Now();
        if (!began) began = now;
        const double step = double(settings.fps) / kSecond;
        if (lastFrame) pace += (std::min((now - lastFrame) * step, 1.0) - pace) * 0.1;
        lastFrame = now;
        // The rendered frame nearest to each slot. When the game is about as fast as the video, a small
        // irregularity must not skip a slot and then fill two.
        const double at = (now - began) * step + pace / 2;
        LONGLONG slot = static_cast<LONGLONG>(settings.clock ? *settings.clock * settings.fps : at);
        if (!settings.clock && slot == lastSlot && pace > 0.8 && at - slot > 0.75) ++slot;
        if (slot <= lastSlot) return;

        D3D11_TEXTURE2D_DESC desc{};
        const ComPtr<ID3D11Texture2D> source = Screen(context.Get(), desc);
        if (!source) return;
        if (!Same(desc, screen)) return Fail("The size of the game's picture changed during the recording");
        lastSlot = slot;
        Picture* free = nullptr;
        for (Picture& p : ring) if (p.use == Use::Free) { free = &p; break; }
        if (!free) { ++info.dropped; return; }

        ComPtr<ID3D11Predicate> predicate;
        BOOL predicateValue = FALSE;
        context->GetPredication(&predicate, &predicateValue);
        if (predicate) context->SetPredication(nullptr, FALSE);
        if (screen.SampleDesc.Count > 1) {
            const Formats f = Readable(screen.Format);
            context->ResolveSubresource(copy.Get(), 0, source.Get(), 0, screen.Format == f.copy ? f.read : screen.Format);
        } else context->CopySubresourceRegion(copy.Get(), 0, 0, 0, 0, source.Get(), 0, nullptr);

        // Only the compute stage is used, in its last places, and it is put back as it was.
        ComPtr<ID3D11ComputeShader> oldShader;
        ComPtr<ID3D11ShaderResourceView> oldView;
        ComPtr<ID3D11SamplerState> oldSampler;
        ComPtr<ID3D11UnorderedAccessView> oldTarget;
        context->CSGetShader(&oldShader, nullptr, nullptr);
        context->CSGetShaderResources(120, 1, &oldView);
        context->CSGetSamplers(15, 1, &oldSampler);
        context->CSGetUnorderedAccessViews(7, 1, &oldTarget);
        const UINT keep = UINT(-1);
        context->CSSetShader(shader.Get(), nullptr, 0);
        context->CSSetShaderResources(120, 1, copyView.GetAddressOf());
        context->CSSetSamplers(15, 1, sampler.GetAddressOf());
        context->CSSetUnorderedAccessViews(7, 1, planesView.GetAddressOf(), &keep);
        context->Dispatch((info.width + 15) / 16, (info.height + 15) / 16, 1);
        context->CSSetUnorderedAccessViews(7, 1, oldTarget.GetAddressOf(), &keep);
        context->CSSetSamplers(15, 1, oldSampler.GetAddressOf());
        context->CSSetShaderResources(120, 1, oldView.GetAddressOf());
        context->CSSetShader(oldShader.Get(), nullptr, 0);

        context->CopyResource(free->texture.Get(), planes.Get());
        if (predicate) context->SetPredication(predicate.Get(), predicateValue);
        free->slot = slot;
        free->use = Use::Copying;
    }

    void FreeGraphics() {
        if (!device) return;
        for (Picture& p : ring) {
            if (p.use == Use::Reading || p.use == Use::Read) context->Unmap(p.texture.Get(), 0);
            p = {};
        }
        copyView.Reset(); planesView.Reset(); copy.Reset(); planes.Reset(); shader.Reset(); sampler.Reset();
        context.Reset();
        device.Reset();
    }

    // ---- Graphics setup, on the worker unless the game's device belongs to a single thread

    bool Compile() {
        const auto compile = Find<pD3DCompile>(L"d3dcompiler_47.dll", "D3DCompile");
        if (!compile) return Fail("d3dcompiler_47.dll is missing"), false;
        const int width = info.width, height = info.height, taps = std::max(1, (usedHeight + height - 1) / height);
        const std::string n[] = { std::to_string(screen.Width), std::to_string(screen.Height), std::to_string(usedWidth), std::to_string(usedHeight), std::to_string(width), std::to_string(height), std::to_string(taps) };
        const D3D_SHADER_MACRO macros[] = { { "SRCW", n[0].c_str() }, { "SRCH", n[1].c_str() }, { "USEDW", n[2].c_str() }, { "USEDH", n[3].c_str() }, { "OUTW", n[4].c_str() }, { "OUTH", n[5].c_str() }, { "TAPS", n[6].c_str() }, {} };
        const HRESULT hr = compile(kShader, sizeof kShader - 1, nullptr, macros, nullptr, "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, nullptr);
        if (FAILED(hr)) return Fail(Hex("The picture converter could not be built", hr)), false;
        return true;
    }

    void Build() { // with the mutex
        D3D11_TEXTURE2D_DESC d{};
        d.Width = screen.Width; d.Height = screen.Height;
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.Format = Readable(screen.Format).copy;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (screen.SampleDesc.Count > 1 ? D3D11_BIND_RENDER_TARGET : 0);
        HRESULT hr = device->CreateTexture2D(&d, nullptr, &copy);
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = Readable(screen.Format).read;
        view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipLevels = 1;
        if (SUCCEEDED(hr)) hr = device->CreateShaderResourceView(copy.Get(), &view, &copyView);
        d.Width = info.width; d.Height = info.height * 3 / 2;
        d.Format = DXGI_FORMAT_R8_UNORM;
        d.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        if (SUCCEEDED(hr)) hr = device->CreateTexture2D(&d, nullptr, &planes);
        if (SUCCEEDED(hr)) hr = device->CreateUnorderedAccessView(planes.Get(), nullptr, &planesView);
        d.BindFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        for (Picture& p : ring) if (SUCCEEDED(hr)) hr = device->CreateTexture2D(&d, nullptr, &p.texture);
        D3D11_SAMPLER_DESC s{};
        s.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        s.ComparisonFunc = D3D11_COMPARISON_NEVER;
        if (SUCCEEDED(hr)) hr = device->CreateSamplerState(&s, &sampler);
        if (SUCCEEDED(hr)) hr = device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader);
        if (FAILED(hr)) return Fail(Hex("The graphics card could not prepare the recording", hr));
        setup = Setup::Ready;
        wake.notify_all();
    }

    bool Shape() { // the size of the video; with the mutex
        if (Readable(screen.Format).copy == DXGI_FORMAT_UNKNOWN) return Fail("The game's picture format is not supported (" + std::to_string(screen.Format) + ")"), false;
        if (device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) return Fail("The game's graphics device is too old for the recording"), false;
        int width = screen.Width & ~1, height = screen.Height & ~1;
        usedWidth = width; usedHeight = height;
        const double shape = double(screen.Width) / screen.Height;
        auto resize = [&](double h) {
            usedWidth = screen.Width; usedHeight = screen.Height;
            height = static_cast<int>(std::lround(h / 2)) * 2;
            width = static_cast<int>(std::lround(h * shape / 2)) * 2;
        };
        if (settings.height > 0 && settings.height != static_cast<int>(screen.Height)) resize(settings.height);
        if (width > 4096) resize(4096 / shape); // the most H.264 encoders take
        if (width < 64 || height < 64) return Fail("The game's picture is too small"), false;
        info.width = width; info.height = height;
        return true;
    }

    // ---- Sound

    bool SoundOver() const { return abandon || (ended && Now() > ended + kSecond / 10); }

    HRESULT OpenSound(ComPtr<IAudioClient>& client, ComPtr<IAudioCaptureClient>& capture, HANDLE ready) {
        const auto activate = Find<decltype(&ActivateAudioInterfaceAsync)>(L"mmdevapi.dll", "ActivateAudioInterfaceAsync");
        const auto handler = Microsoft::WRL::Make<Activated>();
        if (!activate || !handler) return E_NOTIMPL;
        AUDIOCLIENT_ACTIVATION_PARAMS params{};
        params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
        params.ProcessLoopbackParams.TargetProcessId = GetCurrentProcessId();
        params.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
        PROPVARIANT blob{};
        blob.vt = VT_BLOB;
        blob.blob.cbSize = sizeof params;
        blob.blob.pBlobData = reinterpret_cast<BYTE*>(&params);
        ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
        HRESULT hr = activate(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &blob, handler.Get(), &operation);
        if (FAILED(hr)) return hr;
        DWORD wait = WAIT_TIMEOUT;
        for (int i = 0; i < 60 && wait == WAIT_TIMEOUT && !abandon; ++i) wait = WaitForSingleObject(handler->done.handle, 50);
        if (wait != WAIT_OBJECT_0) { // it can still answer later: the plugin's code has to stay for that
            HMODULE self;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&Now), &self);
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        }
        ComPtr<IUnknown> unknown;
        HRESULT result = E_FAIL;
        if (FAILED(hr = operation->GetActivateResult(&result, &unknown)) || FAILED(hr = result) || FAILED(hr = unknown.As(&client))) return hr;
        WAVEFORMATEX format{ WAVE_FORMAT_PCM, 2, kRate, kRate * 4, 4, 16, 0 };
        if (FAILED(hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, kSecond / 5, 0, &format, nullptr)) ||
            FAILED(hr = client->GetService(IID_PPV_ARGS(&capture))) || FAILED(hr = client->SetEventHandle(ready))) return hr;
        return client->Start();
    }

    void Add(const int16_t* from, size_t samples) { // null: silence
        std::lock_guard<std::mutex> lock(mutex);
        if (from) {
            heard.insert(heard.end(), from, from + samples * 2);
            if (!info.heard) info.heard = std::any_of(from, from + samples * 2, [](int16_t v) { return v > 1 || v < -1; });
        } else heard.resize(heard.size() + samples * 2);
        soundAt += samples;
    }

    // Puts a packet where its time says.
    void Place(const int16_t* data, LONGLONG samples, DWORD flags, LONGLONG time) {
        if (!began) return;
        const LONGLONG off = flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR ? 0 : (time - kSoundLate - began) * kRate / kSecond - soundAt;
        LONGLONG skip = 0;
        if (std::llabs(off) > kJump || !soundAt || (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY && std::llabs(off) > kRate / 200)) {
            if (off > 0) Add(nullptr, off);
            else skip = std::min(samples, -off);
            soundOff = 0;
        } else {
            // The sound card's clock is not exactly the PC's: one sample more or less now and then, too little to hear.
            soundOff += (off - soundOff) * 0.05;
            if (soundOff > kRate / 1000) { Add(flags & AUDCLNT_BUFFERFLAGS_SILENT ? nullptr : data, 1); soundOff -= 1; }
            else if (soundOff < -kRate / 1000) { skip = 1; soundOff += 1; }
        }
        if (samples > skip) Add(flags & AUDCLNT_BUFFERFLAGS_SILENT ? nullptr : data + skip * 2, samples - skip);
    }

    void Listen() {
        for (bool first = true; !SoundOver(); first = false) {
            Event ready;
            ComPtr<IAudioClient> client;
            ComPtr<IAudioCaptureClient> capture;
            HRESULT hr = OpenSound(client, capture, ready.handle);
            if (first) {
                std::lock_guard<std::mutex> lock(mutex);
                soundState = SUCCEEDED(hr) ? Sound::On : Sound::Off;
                info.sound = SUCCEEDED(hr);
                info.soundMethod = SUCCEEDED(hr) ? "game only (process loopback)" : Hex("unavailable: Windows cannot record the game alone", hr);
                wake.notify_all();
                if (FAILED(hr)) return;
            }
            if (FAILED(hr)) Sleep(200); // the sound device went away: try again, with silence meanwhile
            while (!SoundOver()) {
                if (SUCCEEDED(hr)) WaitForSingleObject(ready.handle, 20);
                UINT32 samples = 0;
                while (SUCCEEDED(hr) && SUCCEEDED(hr = capture->GetNextPacketSize(&samples)) && samples) {
                    BYTE* data;
                    DWORD flags;
                    UINT64 position, time;
                    if (FAILED(hr = capture->GetBuffer(&data, &samples, &flags, &position, &time))) break;
                    Place(reinterpret_cast<const int16_t*>(data), samples, flags, static_cast<LONGLONG>(time));
                    hr = capture->ReleaseBuffer(samples);
                }
                // No packets come when nothing plays.
                const LONGLONG behind = began ? (Now() - began) * kRate / kSecond - soundAt : 0;
                if (behind > kRate / 2) Add(nullptr, behind - kRate / 4);
                if (FAILED(hr)) break;
            }
            if (client) client->Stop();
        }
    }

    // ---- Worker

    HRESULT OpenWriter(const MediaFoundation& mf, bool hardware) {
        writer.Reset();
        if (bytes) bytes->Close();
        bytes.Reset();
        const UINT32 fps = settings.fps, width = info.width, height = info.height;
        const UINT32 bitrate = settings.bitrate > 0 ? settings.bitrate : static_cast<UINT32>(double(width) * height * fps * (fps > 30 ? 0.13 : 0.17));
        ComPtr<IMFAttributes> options, encoder;
        ComPtr<IMFMediaType> out, in;
        HRESULT hr;
        auto set = [&hr](IMFAttributes* to, REFGUID key, UINT32 value) { if (SUCCEEDED(hr)) hr = to->SetUINT32(key, value); };
        auto guid = [&hr](IMFAttributes* to, REFGUID key, REFGUID value) { if (SUCCEEDED(hr)) hr = to->SetGUID(key, value); };
        if (FAILED(hr = mf.attributes(&options, 4)) || FAILED(hr = mf.attributes(&encoder, 5)) || FAILED(hr = mf.mediaType(&out)) || FAILED(hr = mf.mediaType(&in))) return hr;
        set(options.Get(), MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, hardware);
        guid(options.Get(), MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
        if (FAILED(hr) || FAILED(hr = mf.file(MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE, part.c_str(), &bytes)) ||
            FAILED(hr = mf.sinkWriter(nullptr, bytes.Get(), options.Get(), &writer))) return hr;
        for (IMFMediaType* type : { out.Get(), in.Get() }) {
            guid(type, MF_MT_MAJOR_TYPE, MFMediaType_Video);
            guid(type, MF_MT_SUBTYPE, type == out.Get() ? MFVideoFormat_H264 : MFVideoFormat_NV12);
            if (SUCCEEDED(hr)) hr = MFSetAttributeSize(type, MF_MT_FRAME_SIZE, width, height);
            if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(type, MF_MT_FRAME_RATE, fps, 1);
            if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(type, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
            set(type, MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            set(type, MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
            set(type, MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
            set(type, MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
            set(type, MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        }
        set(out.Get(), MF_MT_AVG_BITRATE, bitrate);
        set(out.Get(), MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
        set(out.Get(), MF_MT_MAX_KEYFRAME_SPACING, fps * 2);
        set(in.Get(), MF_MT_DEFAULT_STRIDE, width);
        set(encoder.Get(), CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_PeakConstrainedVBR);
        set(encoder.Get(), CODECAPI_AVEncCommonMeanBitRate, bitrate);
        set(encoder.Get(), CODECAPI_AVEncCommonMaxBitRate, bitrate + bitrate / 2);
        set(encoder.Get(), CODECAPI_AVEncMPVGOPSize, fps * 2);
        set(encoder.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, 0); // with them the software encoder starts a picture late
        if (SUCCEEDED(hr)) hr = writer->AddStream(out.Get(), &videoStream);
        if (SUCCEEDED(hr)) hr = writer->SetInputMediaType(videoStream, in.Get(), encoder.Get());
        if (SUCCEEDED(hr) && soundState == Sound::On) {
            ComPtr<IMFMediaType> aac, pcm;
            if (FAILED(hr = mf.mediaType(&aac)) || FAILED(hr = mf.mediaType(&pcm))) return hr;
            for (IMFMediaType* type : { aac.Get(), pcm.Get() }) {
                guid(type, MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                guid(type, MF_MT_SUBTYPE, type == aac.Get() ? MFAudioFormat_AAC : MFAudioFormat_PCM);
                set(type, MF_MT_AUDIO_NUM_CHANNELS, 2);
                set(type, MF_MT_AUDIO_SAMPLES_PER_SECOND, kRate);
                set(type, MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
                set(type, MF_MT_AUDIO_AVG_BYTES_PER_SECOND, type == aac.Get() ? 192000 / 8 : kRate * 4);
            }
            set(pcm.Get(), MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
            if (SUCCEEDED(hr)) hr = writer->AddStream(aac.Get(), &soundStream);
            if (SUCCEEDED(hr)) hr = writer->SetInputMediaType(soundStream, pcm.Get(), nullptr);
        }
        if (SUCCEEDED(hr)) hr = writer->BeginWriting();
        // Hardware encoders are the ones that work on their own time.
        ComPtr<IMFTransform> transform;
        ComPtr<IMFAttributes> about;
        UINT32 async = FALSE;
        if (SUCCEEDED(hr) && SUCCEEDED(writer->GetServiceForStream(videoStream, GUID_NULL, IID_PPV_ARGS(&transform))) && SUCCEEDED(transform->GetAttributes(&about))) about->GetUINT32(MF_TRANSFORM_ASYNC, &async);
        info.hardware = async != FALSE;
        return hr;
    }

    HRESULT Write(const MediaFoundation& mf, DWORD stream, IMFMediaBuffer* buffer, LONGLONG from, LONGLONG to) {
        ComPtr<IMFSample> sample;
        HRESULT hr;
        if (FAILED(hr = mf.sample(&sample)) || FAILED(hr = sample->AddBuffer(buffer)) || FAILED(hr = sample->SetSampleTime(from)) || FAILED(hr = sample->SetSampleDuration(to - from))) return hr;
        return writer->WriteSample(stream, sample.Get());
    }

    // The last picture, until the video has this many.
    HRESULT WriteVideo(const MediaFoundation& mf, LONGLONG until, bool repeated) {
        HRESULT hr = S_OK;
        while (SUCCEEDED(hr) && last && written < until && !abandon) {
            hr = Write(mf, videoStream, last.Get(), written * kSecond / settings.fps, (written + 1) * kSecond / settings.fps);
            if (FAILED(hr)) break;
            ++written;
            {
                std::lock_guard<std::mutex> lock(mutex);
                info.frames = static_cast<int>(written);
                info.repeated += repeated;
                info.seconds = double(written) / settings.fps;
            }
            hr = WriteSound(mf, false);
        }
        return hr;
    }

    // Never ahead of the video: the file writer would make us wait for a picture that only we can give.
    HRESULT WriteSound(const MediaFoundation& mf, bool all) {
        if (!info.sound) return S_OK;
        {
            std::lock_guard<std::mutex> lock(mutex);
            sound.insert(sound.end(), heard.begin(), heard.end());
            heard.clear();
        }
        const LONGLONG due = written * kRate / settings.fps + (all ? 0 : -kRate / 50);
        if (all && static_cast<LONGLONG>(sound.size() / 2) < due - soundWritten) sound.resize((due - soundWritten) * 2);
        const LONGLONG samples = std::min(due - soundWritten, static_cast<LONGLONG>(sound.size() / 2));
        if (samples <= 0 || (!all && samples < 1024)) return S_OK;
        ComPtr<IMFMediaBuffer> buffer;
        const DWORD size = static_cast<DWORD>(samples * 4);
        BYTE* to;
        HRESULT hr;
        if (FAILED(hr = mf.buffer(size, &buffer)) || FAILED(hr = buffer->Lock(&to, nullptr, nullptr))) return hr;
        std::memcpy(to, sound.data(), size);
        buffer->Unlock();
        buffer->SetCurrentLength(size);
        sound.erase(sound.begin(), sound.begin() + samples * 2);
        hr = Write(mf, soundStream, buffer.Get(), soundWritten * kSecond / kRate, (soundWritten + samples) * kSecond / kRate);
        soundWritten += samples;
        return hr;
    }

    HRESULT Copy(const MediaFoundation& mf, const D3D11_MAPPED_SUBRESOURCE& map) {
        const size_t width = info.width, rows = size_t(info.height) * 3 / 2;
        ComPtr<IMFMediaBuffer> buffer; // a new one each time: the encoder may still be reading the others
        BYTE* to;
        HRESULT hr;
        if (FAILED(hr = mf.buffer(static_cast<DWORD>(width * rows), &buffer)) || FAILED(hr = buffer->Lock(&to, nullptr, nullptr))) return hr;
        if (map.RowPitch == width) std::memcpy(to, map.pData, width * rows);
        else for (size_t y = 0; y < rows; ++y) std::memcpy(to + y * width, static_cast<const BYTE*>(map.pData) + y * map.RowPitch, width);
        buffer->Unlock();
        buffer->SetCurrentLength(static_cast<DWORD>(width * rows));
        last = buffer;
        return S_OK;
    }

    bool Stopped() const { return abandon || !failure.empty(); } // with the mutex

    // Everything until the first picture can be taken.
    bool Prepare(const MediaFoundation& mf) {
        std::unique_lock<std::mutex> lock(mutex);
        auto over = [&] { return Stopped() || info.state != State::Starting; };
        wake.wait(lock, [&] { return over() || setup == Setup::Compile; });
        if (over() || !Shape()) return false;
        lock.unlock();
        const bool compiled = Compile();
        lock.lock();
        if (!compiled || over()) return false;
        if (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) setup = Setup::Build;
        else Build();
        wake.wait(lock, [&] { return over() || (setup == Setup::Ready && soundState != Sound::Waiting); });
        if (over()) return false;
        lock.unlock();
        HRESULT hr = OpenWriter(mf, true);
        if (FAILED(hr)) hr = OpenWriter(mf, false);
        lock.lock();
        if (FAILED(hr)) return Fail(Hex("The video encoder could not be started", hr)), false;
        if (over()) return false;
        info.state = State::Recording;
        return true;
    }

    void Record(const MediaFoundation& mf) {
        HRESULT hr = S_OK;
        for (;;) {
            Picture* next = nullptr;
            {
                std::unique_lock<std::mutex> lock(mutex);
                auto find = [&] {
                    bool copying = false;
                    for (Picture& p : ring) {
                        if (p.use == Use::Reading && (!next || p.slot < next->slot)) next = &p;
                        copying = copying || p.use == Use::Copying;
                    }
                    // The last pictures need the game to go on drawing; if it does not, do without them.
                    return next || Stopped() || (ended && (!copying || Now() > ended + kSecond / 2));
                };
                const bool woken = wake.wait_for(lock, std::chrono::milliseconds(50), find);
                if (Stopped()) return;
                if (!next && woken) break;
            }
            if (next) {
                if (next->slot >= written) { // else the game had stopped for so long that its place was filled
                    if (SUCCEEDED(hr = WriteVideo(mf, next->slot, true))) hr = Copy(mf, next->map);
                    if (SUCCEEDED(hr)) hr = WriteVideo(mf, next->slot + 1, false);
                }
                std::lock_guard<std::mutex> lock(mutex);
                next->use = Use::Read;
            } else if (began && !settings.clock) {
                // The game is not drawing (loading, minimised): do not leave it all for later.
                hr = WriteVideo(mf, (Now() - began - kSecond) * settings.fps / kSecond, true);
            }
            if (FAILED(hr)) break;
        }
        if (SUCCEEDED(hr)) hr = WriteVideo(mf, settings.clock ? static_cast<LONGLONG>(*settings.clock * settings.fps) : ((ended - began) * settings.fps + kSecond / 2) / kSecond, true);
        if (listener.joinable()) listener.join();
        if (SUCCEEDED(hr) && written) hr = WriteSound(mf, true);
        if (SUCCEEDED(hr) && written && !abandon) hr = writer->Finalize();
        std::lock_guard<std::mutex> lock(mutex);
        if (FAILED(hr)) Fail(Hex("The video could not be written", hr));
        else if (!written) Fail("Stopped before the first picture");
    }

    void Run() {
        const Com com;
        const MediaFoundation mf;
        try {
            if (mf.ok) {
                if (settings.sound) listener = std::thread([this] {
                    const Com inner;
                    try { Listen(); }
                    catch (...) { std::lock_guard<std::mutex> lock(mutex); Fail("Out of memory"); }
                });
                else { std::lock_guard<std::mutex> lock(mutex); soundState = Sound::Off; info.soundMethod = "not asked for"; }
                if (Prepare(mf)) Record(mf);
            } else { std::lock_guard<std::mutex> lock(mutex); Fail("Windows' media features are missing (Media Feature Pack)"); }
        } catch (...) { std::lock_guard<std::mutex> lock(mutex); Fail("Out of memory"); }
        Close();
    }

    void Close() {
        LONGLONG none = 0;
        ended.compare_exchange_strong(none, 1); // lets the listener go
        if (listener.joinable()) listener.join();
        last.Reset();
        writer.Reset();
        if (bytes) bytes->Close();
        bytes.Reset();
        std::unique_lock<std::mutex> lock(mutex);
        if (failure.empty() && (abandon || !written)) failure = abandon ? "Abandoned" : "Stopped before the first picture";
        if (failure.empty() && !MoveFileExW(part.c_str(), settings.file.c_str(), MOVEFILE_REPLACE_EXISTING)) failure = Hex("The video could not be renamed", HRESULT_FROM_WIN32(GetLastError()));
        if (!failure.empty()) DeleteFileW(part.c_str());
        info.error = failure;
        info.state = failure.empty() ? State::Done : State::Failed;
    }
};

// Never destroyed by themselves: if the game closes without Shutdown, its threads are already gone.
std::mutex& control = *new std::mutex; // Start and Shutdown, one at a time
std::mutex& gate = *new std::mutex;    // which session is the current one; Frame holds it, so never wait with it
std::shared_ptr<Session>& current = *new std::shared_ptr<Session>;

std::shared_ptr<Session> Current() { std::lock_guard<std::mutex> lock(gate); return current; }

} // namespace

namespace VideoExport {

bool Start(const Settings& settings, std::string& error) try {
    std::lock_guard<std::mutex> one(control);
    if (const auto old = Current()) {
        const State state = Status().state;
        if (state == State::Finishing) { error = "The previous video is still being saved"; return false; }
        if (state != State::Done && state != State::Failed) { error = "A video is already being recorded"; return false; }
        if (old->worker.joinable()) old->worker.join();
    }
    if (settings.fps < 1 || settings.fps > 240 || settings.height < 0 || (settings.sound && settings.clock)) { error = "Wrong settings"; return false; }
    auto session = std::make_shared<Session>();
    session->settings = settings;
    session->part = settings.file;
    session->part += L".part";
    const HANDLE file = CreateFileW(session->part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) { error = Hex("The video cannot be saved there", HRESULT_FROM_WIN32(GetLastError())); return false; }
    CloseHandle(file);
    session->info.state = State::Starting;
    Session* s = session.get();
    try {
        session->worker = std::thread([s] { s->Run(); });
    } catch (...) { DeleteFileW(session->part.c_str()); throw; }
    std::lock_guard<std::mutex> lock(gate);
    current.swap(session);
    return true;
} catch (...) {
    error = "Out of memory";
    return false;
}

void Frame(ID3D11Device* device) try {
    std::lock_guard<std::mutex> lock(gate);
    if (current) current->Render(device);
} catch (...) {}

void Stop() {
    const auto s = Current();
    if (!s) return;
    std::lock_guard<std::mutex> lock(s->mutex);
    if (s->info.state != State::Starting && s->info.state != State::Recording) return;
    s->info.state = State::Finishing;
    s->ended = Now();
    s->wake.notify_all();
}

Info Status() {
    const auto s = Current();
    if (!s) return {};
    std::lock_guard<std::mutex> lock(s->mutex);
    return s->info;
}

void Shutdown() {
    std::lock_guard<std::mutex> one(control);
    const auto s = Current();
    if (!s) return;
    {
        std::lock_guard<std::mutex> lock(s->mutex);
        if (s->info.state != State::Finishing) s->abandon = true;
        s->wake.notify_all();
    }
    if (s->worker.joinable()) s->worker.join();
    std::lock_guard<std::mutex> lock(gate);
    current.reset();
}

} // namespace VideoExport
