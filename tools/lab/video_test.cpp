// Runs the recorder (plugin/VideoExport.cpp) outside the game, on pictures that carry their own time and with quiet beeps.
// video_test <folder> <long|slow|formats|robust>: the videos and <mode>.txt go in the folder. The time is written
// in black and white squares at the bottom, to be compared with the sound. Needs a desktop session (graphics card, sound).
// Built with /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup, it shows nothing.
#include "../../plugin/VideoExport.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <share.h>
#include <audioclient.h>
#include <d3d11_1.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "winmm.lib")

using Microsoft::WRL::ComPtr;
using VideoExport::State;

namespace {

std::filesystem::path folder;
FILE* report = nullptr;
int failures = 0;

void Log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    std::vfprintf(report, format, args);
    va_end(args);
    std::fputc('\n', report);
    std::fflush(report);
}
void Check(bool ok, const char* what) { Log("%s: %s", ok ? "ok" : "FAILED", what); failures += !ok; }

double Ms() { // since the start
    static LARGE_INTEGER f, begin;
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    if (!f.QuadPart) { QueryPerformanceFrequency(&f); begin = c; }
    return (c.QuadPart - begin.QuadPart) * 1000.0 / f.QuadPart;
}
double AtQpc(UINT64 hundredNs) { // a WASAPI time on the same clock
    LARGE_INTEGER c, f;
    const double now = Ms();
    QueryPerformanceCounter(&c);
    QueryPerformanceFrequency(&f);
    return now + (double(hundredNs) - c.QuadPart * 1e7 / f.QuadPart) / 1e4;
}

// ---- Beeps: at 1500 ms, then every 3 s; 30 ms, very quiet
constexpr double kPeriod = 3000, kFirst = 1500, kBeep = 30;
std::atomic<int> beeps{ 0 }; // 0: none, 1: a stream that always plays, 2: one that stops between the beeps
std::atomic<bool> quit{ false };

void Beeps() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return;
    ComPtr<IMMDeviceEnumerator> all;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioRenderClient> render;
    ComPtr<IAudioClock> clock;
    WAVEFORMATEX* mix = nullptr;
    UINT32 size = 0;
    UINT64 unit = 0;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all));
    if (SUCCEEDED(hr)) hr = all->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    if (SUCCEEDED(hr)) hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client);
    if (SUCCEEDED(hr)) hr = client->GetMixFormat(&mix);
    if (SUCCEEDED(hr)) hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 1'000'000, 0, mix, nullptr);
    if (SUCCEEDED(hr)) hr = client->GetBufferSize(&size);
    if (SUCCEEDED(hr)) hr = client->GetService(IID_PPV_ARGS(&render));
    if (SUCCEEDED(hr)) hr = client->GetService(IID_PPV_ARGS(&clock));
    if (SUCCEEDED(hr)) hr = clock->GetFrequency(&unit);
    if (FAILED(hr)) { Log("NO SOUND DEVICE 0x%08lX", hr); return; }
    Log("sound device: %lu Hz, %d channels", mix->nSamplesPerSec, mix->nChannels);
    const double rate = mix->nSamplesPerSec / 1000.0;
    UINT64 put = 0;
    bool playing = false;
    while (!quit) {
        const double now = Ms(), phase = std::fmod(now - kFirst + kPeriod * 100, kPeriod);
        const bool want = beeps == 1 || (beeps == 2 && (phase > kPeriod - 400 || phase < 300));
        if (want != playing) { if (want) client->Start(); else client->Stop(); playing = want; }
        UINT32 padding = 0;
        client->GetCurrentPadding(&padding);
        BYTE* data;
        if (playing && size > padding && SUCCEEDED(render->GetBuffer(size - padding, &data))) {
            UINT64 position = 0, qpc = 0;
            clock->GetPosition(&position, &qpc);
            const double at = qpc ? AtQpc(qpc) : now, heard = double(position) / unit * 1000; // ms of the stream
            for (UINT32 i = 0; i < size - padding; ++i, ++put) {
                const double t = std::fmod(at + put / rate - heard - kFirst + kPeriod * 100, kPeriod);
                const float v = t < kBeep && position ? 0.01f * float(std::sin(t * 6.2831853)) : 0.0f;
                for (int c = 0; c < mix->nChannels; ++c) reinterpret_cast<float*>(data)[i * mix->nChannels + c] = v;
            }
            render->ReleaseBuffer(size - padding, 0);
        }
        Sleep(5);
    }
    client->Stop();
    CoTaskMemFree(mix);
}

// ---- Pictures
struct Rig {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11DeviceContext1> clear;
    ComPtr<ID3D11Texture2D> target;
    ComPtr<ID3D11RenderTargetView> view;
    ComPtr<ID3D11SamplerState> sampler; // bound where the recorder puts its own
    int width = 0, height = 0;
    bool srgb = false;

    bool make() {
        const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &device, nullptr, &context);
        if (FAILED(hr) || FAILED(context.As(&clear))) { Log("NO GRAPHICS CARD 0x%08lX", hr); return false; }
        D3D11_SAMPLER_DESC s{ D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP };
        s.ComparisonFunc = D3D11_COMPARISON_NEVER;
        device->CreateSamplerState(&s, &sampler);
        context->CSSetSamplers(15, 1, sampler.GetAddressOf());
        return true;
    }
    bool size(int w, int h, DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT seen = DXGI_FORMAT_UNKNOWN, int samples = 1) {
        width = w; height = h;
        if (!seen) seen = format;
        srgb = seen == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || seen == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1; d.Format = format; d.SampleDesc.Count = samples; d.BindFlags = D3D11_BIND_RENDER_TARGET;
        D3D11_RENDER_TARGET_VIEW_DESC v{};
        v.Format = seen;
        v.ViewDimension = samples > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
        view.Reset(); target.Reset();
        return SUCCEEDED(device->CreateTexture2D(&d, nullptr, &target)) && SUCCEEDED(device->CreateRenderTargetView(target.Get(), &v, &view));
    }
    void box(double x, double y, double w, double h, int r, int g, int b) {
        auto level = [&](int c) { const float f = c / 255.0f; return !srgb ? f : f <= 0.04045f ? f / 12.92f : std::pow((f + 0.055f) / 1.055f, 2.4f); };
        const float colour[4] = { level(r), level(g), level(b), 1 };
        const D3D11_RECT rect{ LONG(x * width), LONG(y * height), LONG((x + w) * width), LONG((y + h) * height) };
        clear->ClearView(view.Get(), colour, &rect, 1);
    }
    void draw() {
        const double now = Ms(), since = std::fmod(now - kFirst + kPeriod * 100, kPeriod);
        box(0, 0, 1, 1, 60, 60, 60);
        for (int i = 0; i < 16; ++i) { // 16 colours on the left half
            static const int c[16][3] = { {255,0,0},{0,255,0},{0,0,255},{255,255,255},{0,0,0},{255,255,0},{0,255,255},{255,0,255},{128,128,128},{200,100,50},{30,90,160},{90,160,30},{16,16,16},{240,240,240},{120,40,90},{250,180,140} };
            box(i % 4 * 0.125, i / 4 * 0.2, 0.125, 0.2, c[i][0], c[i][1], c[i][2]);
        }
        if (since < 100) box(0.75, 0, 0.25, 0.4, 255, 255, 255);
        box(0.5 + 0.45 * std::fmod(now / 2000, 1.0), 0.5, 0.05, 0.2, 255, 128, 0);
        for (int i = 0; i < 16; ++i) { const int v = static_cast<int>(now) >> i & 1 ? 255 : 0; box(i / 16.0, 0.9, 1 / 16.0, 0.1, v, v, v); } // the time in ms
        context->OMSetRenderTargets(1, view.GetAddressOf(), nullptr);
    }
};

struct Pace { double next = Ms(); void wait(double fps) { next = std::max(next + 1000 / fps, Ms() - 50); while (Ms() < next) { if (next - Ms() > 2) Sleep(1); else YieldProcessor(); } } };

// Draws at that pace for so long, or until the state is not this one any more. Gives the time spent in Frame.
void Play(Rig& rig, double fps, double ms, std::vector<double>* cost = nullptr, State until = State::Idle) {
    Pace pace;
    const double end = Ms() + ms;
    while (Ms() < end && (until == State::Idle || VideoExport::Status().state == until)) {
        rig.draw();
        const double a = Ms();
        VideoExport::Frame(rig.device.Get());
        if (cost) cost->push_back(Ms() - a);
        rig.context->Flush();
        pace.wait(fps);
    }
}

VideoExport::Info Film(Rig& rig, const char* name, double fps, double ms, int height, int videoFps, bool sound = true) {
    std::string error;
    if (!VideoExport::Start({ folder / (std::string(name) + ".mp4"), height, videoFps, 0, sound }, error)) { Log("%s: %s", name, error.c_str()); ++failures; return {}; }
    const double asked = Ms();
    Play(rig, fps, 8000, nullptr, State::Starting);
    const double start = Ms() - asked;
    std::vector<double> cost;
    Play(rig, fps, ms, &cost, State::Recording);
    VideoExport::Stop();
    const double stopped = Ms();
    Play(rig, fps, 20000, nullptr, State::Finishing);
    const auto i = VideoExport::Status();
    const double save = Ms() - stopped;
    Play(rig, fps, 30);
    std::sort(cost.begin(), cost.end());
    double sum = 0;
    for (double c : cost) sum += c;
    Log("%s: state %d %s| %dx%d frames %d repeated %d dropped %d %.2f s hardware %d | sound %d heard %d %s | ready after %.0f ms, saved in %.0f ms", name, int(i.state), i.error.c_str(), i.width, i.height, i.frames, i.repeated, i.dropped, i.seconds, i.hardware, i.sound, i.heard, i.soundMethod.c_str(), start, save);
    if (!cost.empty()) Log("   Frame(): %zu calls, mean %.4f ms, 99%% %.4f ms, max %.4f ms", cost.size(), sum / cost.size(), cost[cost.size() * 99 / 100], cost.back());
    ComPtr<ID3D11SamplerState> bound;
    rig.context->CSGetSamplers(15, 1, &bound);
    if (i.state != State::Done || bound != rig.sampler) { ++failures; Log("FAILED: %s", bound != rig.sampler ? "state not restored" : "not done"); }
    return i;
}

bool Empty(const char* name) { return !std::filesystem::exists(folder / name) && !std::filesystem::exists(folder / (std::string(name) + ".part")); }

void Robust(Rig& rig) {
    std::string error;
    VideoExport::Stop(); VideoExport::Shutdown(); VideoExport::Shutdown(); VideoExport::Frame(rig.device.Get());
    Check(VideoExport::Status().state == State::Idle, "calls with nothing started");
    bool started = VideoExport::Start({ folder / "nowhere" / "a.mp4" }, error);
    Check(!started && !error.empty(), ("bad path: " + error).c_str());
    rig.size(1280, 720);
    Film(rig, "first", 144, 1000, 0, 60);
    Film(rig, "second", 144, 1000, 0, 60);

    VideoExport::Start({ folder / "now.mp4" }, error); VideoExport::Stop(); VideoExport::Stop();
    Play(rig, 144, 5000, nullptr, State::Finishing);
    auto i = VideoExport::Status();
    Check(i.state == State::Failed && Empty("now.mp4"), ("stopped at once: " + i.error).c_str());

    VideoExport::Start({ folder / "twice.mp4" }, error);
    started = VideoExport::Start({ folder / "other.mp4" }, error);
    Check(!started && Empty("other.mp4"), ("started twice: " + error).c_str());
    Play(rig, 144, 700);
    double t = Ms();
    VideoExport::Shutdown();
    Check(Empty("twice.mp4") && VideoExport::Status().state == State::Idle, "shutdown while recording");
    Log("   in %.0f ms", Ms() - t);

    VideoExport::Start({ folder / "early.mp4" }, error);
    Play(rig, 144, 30);
    VideoExport::Shutdown();
    Check(Empty("early.mp4"), "shutdown while starting");

    VideoExport::Start({ folder / "kept.mp4" }, error);
    Play(rig, 144, 8000, nullptr, State::Starting);
    Play(rig, 144, 500);
    VideoExport::Stop();
    t = Ms();
    VideoExport::Shutdown(); // and nothing is drawn any more
    Check(std::filesystem::exists(folder / "kept.mp4"), "shutdown while finishing keeps the video");
    Log("   in %.0f ms", Ms() - t);

    VideoExport::Start({ folder / "size.mp4" }, error);
    Play(rig, 144, 8000, nullptr, State::Starting);
    Play(rig, 144, 300);
    rig.size(1600, 900);
    Play(rig, 144, 3000, nullptr, State::Recording);
    i = VideoExport::Status();
    Check(i.state == State::Failed && Empty("size.mp4"), ("size changed: " + i.error).c_str());

    rig.size(640, 480, DXGI_FORMAT_R16G16B16A16_FLOAT);
    VideoExport::Start({ folder / "float.mp4" }, error);
    Play(rig, 144, 3000, nullptr, State::Starting);
    i = VideoExport::Status();
    Check(i.state == State::Failed && Empty("float.mp4"), ("format: " + i.error).c_str());

    rig.size(1280, 720);
    VideoExport::Start({ folder / "stall.mp4", 0, 60, 0, false }, error); // the game stops drawing for 3 s
    Play(rig, 144, 8000, nullptr, State::Starting);
    t = Ms();
    Play(rig, 144, 500);
    Sleep(3000);
    Play(rig, 144, 500);
    VideoExport::Stop();
    const double lasted = (Ms() - t) / 1000;
    Play(rig, 144, 8000, nullptr, State::Finishing);
    i = VideoExport::Status();
    Log("stall: %.2f s for %.2f s, repeated %d, dropped %d, sound %d (%s)", i.seconds, lasted, i.repeated, i.dropped, i.sound, i.soundMethod.c_str());
    Check(i.state == State::Done && std::fabs(i.seconds - lasted) < 0.05, "a stop of 3 s keeps the time");

    std::atomic<bool> over{ false }; // every call from everywhere
    std::thread other([&] { std::string e; unsigned n = 1; while (!over) { n = n * 1103515245 + 12345; switch (n >> 16 & 7) { case 0: case 1: case 2: VideoExport::Start({ folder / "storm.mp4", 0, 60, 0, (n >> 20 & 1) != 0 }, e); break; case 3: VideoExport::Stop(); break; case 4: VideoExport::Shutdown(); break; default: VideoExport::Status(); } Sleep(n >> 21 & 255); } });
    Play(rig, 144, 12000);
    over = true;
    other.join();
    VideoExport::Shutdown();
    Check(!std::filesystem::exists(folder / "storm.mp4.part"), "calls at random");
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    folder = argv[1];
    const std::string mode = argv[2];
    std::filesystem::create_directories(folder);
    report = _wfsopen((folder / (mode + ".txt")).c_str(), L"w", _SH_DENYNO);
    if (!report) return 2;
    timeBeginPeriod(1);
    Ms();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); // as a game may
    Rig rig;
    if (!rig.make()) return 3;
    std::thread sound(Beeps);
    if (mode == "long") { beeps = 1; rig.size(2560, 1440); Film(rig, "long", 144, 32000, 1080, 60); }
    else if (mode == "slow") { beeps = 2; rig.size(2560, 1440, DXGI_FORMAT_B8G8R8A8_UNORM); Film(rig, "slow", 40, 13000, 0, 60); Film(rig, "same", 60, 6000, 1080, 60); Film(rig, "thirty", 144, 4000, 720, 30); }
    else if (mode == "formats") {
        const struct { const char* name; int w, h; DXGI_FORMAT format, seen; int samples, height; } all[] = {
            { "rgba", 1920, 1080, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 0 },
            { "rgba_srgb", 1920, 1080, DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 1, 0 },
            { "bgra", 1920, 1080, DXGI_FORMAT_B8G8R8A8_TYPELESS, DXGI_FORMAT_B8G8R8A8_UNORM, 1, 720 },
            { "bgra_srgb", 1920, 1080, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, 1, 0 },
            { "ten", 2560, 1440, DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM, 1, 1080 },
            { "ten_typeless", 1920, 1080, DXGI_FORMAT_R10G10B10A2_TYPELESS, DXGI_FORMAT_R10G10B10A2_UNORM, 1, 0 },
            { "msaa", 1920, 1080, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, 4, 0 },
            { "msaa_srgb", 1920, 1080, DXGI_FORMAT_B8G8R8A8_TYPELESS, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, 4, 0 },
            { "odd", 1367, 769, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 0 },
            { "wide", 5120, 1440, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 0 },
        };
        for (const auto& f : all) if (rig.size(f.w, f.h, f.format, f.seen, f.samples)) Film(rig, f.name, 144, 1500, f.height, 60, false); else Log("%s: target not possible", f.name);
    } else Robust(rig);
    VideoExport::Shutdown();
    quit = true;
    sound.join();
    Log("END, %d failures", failures);
    std::fclose(report);
    return failures;
}
