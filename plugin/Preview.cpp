#include "Preview.h"

#include <windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <list>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "mfuuid.lib")

using Microsoft::WRL::ComPtr;

namespace {

constexpr int kVideoOffset = 100; // from the still to its video
constexpr size_t kAhead = 8;      // pictures decoded in advance: enough to go back to the start unnoticed
constexpr size_t kMaxVideos = 4;  // the one that plays and those that are stopping
constexpr size_t kMaxFiles = 10;  // the same for the player's own, that play together
constexpr size_t kMaxFileSize = 32 << 20;
constexpr double kForget = 0.4;   // seconds without being drawn

struct Texture {
    UINT width = 0, height = 0;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;

    // Pixels are BGRX.
    void set(const std::vector<uint8_t>& pixels, UINT w, UINT h) {
        ComPtr<ID3D11Device> device;
        if (auto* font = static_cast<ID3D11ShaderResourceView*>(ImGui::GetIO().Fonts->TexID)) font->GetDevice(&device);
        if (!device || pixels.size() < size_t(w) * h * 4 || !w) return;
        if (!view || w != width || h != height) {
            view.Reset();
            texture.Reset();
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = width = w;
            desc.Height = height = h;
            desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
            desc.Format = DXGI_FORMAT_B8G8R8X8_UNORM;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            const D3D11_SUBRESOURCE_DATA data{ pixels.data(), w * 4, 0 };
            if (SUCCEEDED(device->CreateTexture2D(&desc, &data, &texture))) device->CreateShaderResourceView(texture.Get(), nullptr, &view);
            return;
        }
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        context->UpdateSubresource(texture.Get(), 0, nullptr, pixels.data(), w * 4, 0);
    }
};

struct Still {
    UINT width = 0, height = 0;
    std::vector<uint8_t> pixels; // written by the worker, read once ready
    std::atomic<bool> ready{ false };
    std::thread worker;
    Texture picture;
};

struct Frame { double at = 0.0; std::vector<uint8_t> pixels; };

struct Video {
    int id = 0;
    std::filesystem::path file; // instead of the id
    double asked = 0.0;
    UINT width = 0, height = 0;
    std::mutex mutex;
    std::condition_variable room;
    std::deque<Frame> frames; // in order; the time goes on when the video starts again
    std::vector<std::vector<uint8_t>> spare;
    bool stop = false;
    std::atomic<bool> done{ false };
    std::thread worker;
    double began = -1.0;
    Texture picture;
};

// Never destroyed: when the game closes, BakkesMod does not unload the plugins, and a thread object that is destroyed
// without having been joined ends the process with a crash. Shutdown empties them.
std::map<int, Still>& stills = *new std::map<int, Still>;
std::list<Video>& videos = *new std::list<Video>; // the last one plays, the others are stopping
std::list<Video>& files = *new std::list<Video>;

double Seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

bool Resource(int id, const BYTE*& data, UINT& size) {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&Seconds), &self);
    const HRSRC res = FindResourceW(self, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!res) return false;
    data = static_cast<const BYTE*>(LockResource(LoadResource(self, res)));
    size = SizeofResource(self, res);
    return data != nullptr;
}

void ReadStill(Still& still, int id) {
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    {
        const BYTE* data;
        UINT size;
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> bgr;
        if (Resource(id, data, size) && SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(data), size)) &&
            SUCCEEDED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) && SUCCEEDED(decoder->GetFrame(0, &frame)) &&
            SUCCEEDED(factory->CreateFormatConverter(&bgr)) &&
            SUCCEEDED(bgr->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(bgr->GetSize(&still.width, &still.height))) {
            still.pixels.resize(size_t(still.width) * still.height * 4);
            if (FAILED(bgr->CopyPixels(nullptr, still.width * 4, static_cast<UINT>(still.pixels.size()), still.pixels.data()))) still.pixels.clear();
        }
    }
    if (com) CoUninitialize();
    still.ready = true;
}

// Found at run time: linked directly, the plugin would not load on a Windows without them.
struct MediaFoundation {
    HMODULE platform = LoadLibraryW(L"mfplat.dll"), reader = LoadLibraryW(L"mfreadwrite.dll");
    decltype(&MFStartup) startup = find<decltype(&MFStartup)>(platform, "MFStartup");
    decltype(&MFShutdown) shutdown = find<decltype(&MFShutdown)>(platform, "MFShutdown");
    decltype(&MFCreateAttributes) attributes = find<decltype(&MFCreateAttributes)>(platform, "MFCreateAttributes");
    decltype(&MFCreateMediaType) mediaType = find<decltype(&MFCreateMediaType)>(platform, "MFCreateMediaType");
    decltype(&MFCreateMFByteStreamOnStream) byteStream = find<decltype(&MFCreateMFByteStreamOnStream)>(platform, "MFCreateMFByteStreamOnStream");
    decltype(&MFCreateSourceReaderFromByteStream) sourceReader = find<decltype(&MFCreateSourceReaderFromByteStream)>(reader, "MFCreateSourceReaderFromByteStream");
    bool ok = startup && shutdown && attributes && mediaType && byteStream && sourceReader && SUCCEEDED(startup(MF_VERSION, MFSTARTUP_LITE));

    ~MediaFoundation() {
        if (ok) shutdown();
        if (reader) FreeLibrary(reader);
        if (platform) FreeLibrary(platform);
    }
    template <class T> static T find(HMODULE dll, const char* name) { return dll ? reinterpret_cast<T>(GetProcAddress(dll, name)) : nullptr; }
};

bool CopyRows(IMFSample* sample, UINT width, UINT height, std::vector<uint8_t>& out) {
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) return false;
    const size_t row = size_t(width) * 4;
    out.resize(row * height);
    ComPtr<IMF2DBuffer> flat;
    BYTE* from;
    if (SUCCEEDED(buffer.As(&flat))) { // tells where the top line is
        LONG pitch;
        if (FAILED(flat->Lock2D(&from, &pitch))) return false;
        for (UINT y = 0; y < height; ++y) std::memcpy(&out[y * row], from + static_cast<ptrdiff_t>(pitch) * y, row);
        flat->Unlock2D();
        return true;
    }
    DWORD size;
    if (FAILED(buffer->Lock(&from, nullptr, &size))) return false;
    const bool enough = size >= out.size();
    if (enough) std::memcpy(out.data(), from, out.size());
    buffer->Unlock();
    return enough;
}

void Play(Video& video) {
    MediaFoundation mf;
    const BYTE* data;
    UINT size;
    std::vector<char> own; // read at once: the file can be deleted while it plays
    if (!mf.ok) return;
    if (!video.file.empty()) {
        std::ifstream in(video.file, std::ios::binary);
        own.assign(std::istreambuf_iterator<char>(in), {});
        if (own.empty() || own.size() > kMaxFileSize) return;
        data = reinterpret_cast<const BYTE*>(own.data());
        size = static_cast<UINT>(own.size());
    } else if (!Resource(video.id + kVideoOffset, data, size)) return;
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(data, size)); // a copy
    std::vector<char>().swap(own);
    ComPtr<IMFByteStream> bytes;
    ComPtr<IMFAttributes> options;
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFMediaType> want, got;
    constexpr DWORD kVideo = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    if (!stream || FAILED(mf.byteStream(stream.Get(), &bytes)) || FAILED(mf.attributes(&options, 1)) || FAILED(options->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE)) ||
        FAILED(mf.sourceReader(bytes.Get(), options.Get(), &reader)) || FAILED(mf.mediaType(&want)) || FAILED(want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
        FAILED(want->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32)) || FAILED(reader->SetCurrentMediaType(kVideo, nullptr, want.Get())) ||
        FAILED(reader->GetCurrentMediaType(kVideo, &got)) || FAILED(MFGetAttributeSize(got.Get(), MF_MT_FRAME_SIZE, &video.width, &video.height))) return;

    double offset = 0.0, last = 0.0, step = 1.0 / 60.0;
    bool any = false; // since the start: a file that gives nothing must not be read forever
    for (;;) {
        DWORD flags = 0;
        LONGLONG time = 0;
        ComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample(kVideo, 0, nullptr, &flags, &time, &sample))) return;
        if (sample) {
            Frame frame;
            {
                std::lock_guard<std::mutex> lock(video.mutex);
                if (!video.spare.empty()) { frame.pixels = std::move(video.spare.back()); video.spare.pop_back(); }
            }
            if (!CopyRows(sample.Get(), video.width, video.height, frame.pixels)) return;
            frame.at = offset + time / 1e7;
            if (any) step = frame.at - last;
            last = frame.at;
            any = true;
            std::unique_lock<std::mutex> lock(video.mutex);
            video.room.wait(lock, [&] { return video.stop || video.frames.size() < kAhead; });
            if (video.stop) return;
            video.frames.push_back(std::move(frame));
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            if (!any) return;
            any = false;
            offset = last + step;
            PROPVARIANT start{};
            start.vt = VT_I8;
            if (FAILED(reader->SetCurrentPosition(GUID_NULL, start))) return;
        }
    }
}

void End(Video& v) {
    { std::lock_guard<std::mutex> lock(v.mutex); v.stop = true; }
    v.room.notify_all();
}

void Begin(Video& video) {
    video.worker = std::thread([&video] {
        const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        Play(video);
        if (com) CoUninitialize();
        video.done = true;
    });
}

// The picture for now, from those decoded in advance.
ImTextureID Picture(Video& video) {
    const double now = Seconds();
    Frame next;
    {
        std::lock_guard<std::mutex> lock(video.mutex);
        auto& frames = video.frames;
        if (!frames.empty()) {
            // The first picture, or back after a while: carry on from here
            if (video.began < 0.0 || now - video.began - frames.front().at > 0.25) video.began = now - frames.front().at;
            while (!frames.empty() && frames.front().at <= now - video.began + 0.002) {
                if (!next.pixels.empty()) video.spare.push_back(std::move(next.pixels));
                next = std::move(frames.front());
                frames.pop_front();
            }
        }
    }
    video.room.notify_all();
    if (!next.pixels.empty()) {
        video.picture.set(next.pixels, video.width, video.height);
        std::lock_guard<std::mutex> lock(video.mutex);
        video.spare.push_back(std::move(next.pixels));
    }
    return video.picture.view.Get();
}

ImTextureID Moving(int id) {
    for (auto it = videos.begin(); it != videos.end();) { // never wait for one that is still stopping
        if (std::next(it) != videos.end() && it->done) { it->worker.join(); it = videos.erase(it); }
        else ++it;
    }
    // One video at a time: two asked in the same frame would replace each other for ever, a thread each time.
    static int frame = -1, playing = 0;
    if (frame == ImGui::GetFrameCount() && playing != id) return nullptr;
    frame = ImGui::GetFrameCount();
    playing = id;
    if (videos.empty() || videos.back().id != id) {
        if (videos.size() >= kMaxVideos) return nullptr; // the picture, until the others have stopped
        for (Video& v : videos) End(v);
        Video& video = videos.emplace_back();
        video.id = id;
        Begin(video);
    }
    return Picture(videos.back());
}

} // namespace

namespace Preview {

ImTextureID Get(int id, bool moving) {
    if (id <= 0) return nullptr;
    if (moving) if (ImTextureID picture = Moving(id)) return picture;
    const auto [it, added] = stills.try_emplace(id);
    Still& still = it->second;
    if (added) still.worker = std::thread([&still, id] { ReadStill(still, id); });
    if (!still.picture.view && still.ready && !still.pixels.empty()) {
        still.picture.set(still.pixels, still.width, still.height);
        std::vector<uint8_t>().swap(still.pixels);
    }
    return still.picture.view.Get();
}

ImTextureID File(const std::filesystem::path& file, float& shape) {
    const double now = Seconds();
    Video* found = nullptr;
    for (auto it = files.begin(); it != files.end();) {
        if (it->file == file && !it->stop) { found = &*it; it->asked = now; }
        else if (now - it->asked > kForget && !it->stop) End(*it);
        if (it->stop && it->done) { it->worker.join(); it = files.erase(it); } // never wait for one that is still stopping
        else ++it;
    }
    if (!found) {
        if (files.size() >= kMaxFiles) return nullptr;
        found = &files.emplace_back();
        found->file = file;
        found->asked = now;
        Begin(*found);
    }
    const ImTextureID picture = Picture(*found);
    if (picture) shape = static_cast<float>(found->picture.width) / found->picture.height;
    return picture;
}

void Shutdown() {
    for (auto* list : { &videos, &files }) {
        for (Video& v : *list) End(v);
        for (Video& v : *list) if (v.worker.joinable()) v.worker.join();
        list->clear();
    }
    for (auto& [id, still] : stills) if (still.worker.joinable()) still.worker.join();
    stills.clear();
}

} // namespace Preview
