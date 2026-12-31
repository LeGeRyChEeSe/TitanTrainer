#include "CarPhoto.h"

#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

constexpr int kWork = 400; // side of the pictures the car is cut out from
constexpr int kSide = 256; // side of the drawing
constexpr uint32_t kMagic = 0x32505454; // "TTP2"

struct Rgb { float r = 0, g = 0, b = 0; };
using Picture = std::vector<Rgb>;       // kWork x kWork
using Mask = std::vector<uint8_t>;
using Pixels = std::vector<uint8_t>;    // 2 * kSide x kSide, RGBA

std::filesystem::path file;
Picture with, without;
Pixels drawing;                         // written by the worker, read once it is done
std::thread& worker = *new std::thread;  // never destroyed, as in Preview.cpp
std::atomic<bool> developed{ false };
ComPtr<ID3D11ShaderResourceView> texture, previous; // the previous one may still be in the frame being drawn

ComPtr<ID3D11Device> Device() {
    ComPtr<ID3D11Device> device;
    if (auto* font = static_cast<ID3D11ShaderResourceView*>(ImGui::GetIO().Fonts->TexID)) font->GetDevice(&device);
    return device;
}

// Squared distance from every pixel to the nearest one that is set (Felzenszwalb).
std::vector<float> Distance(const Mask& m, int n) {
    constexpr float kFar = 1e9f;
    std::vector<float> d(m.size());
    for (size_t i = 0; i < m.size(); ++i) d[i] = m[i] ? 0.0f : kFar;
    std::vector<float> f(n), z(n + 1);
    std::vector<int> v(n);
    auto pass = [&](size_t start, size_t step) {
        for (int i = 0; i < n; ++i) f[i] = d[start + i * step];
        int k = 0;
        v[0] = 0; z[0] = -kFar; z[1] = kFar;
        for (int q = 1; q < n; ++q) {
            float s;
            for (;; --k) {
                s = ((f[q] + float(q) * q) - (f[v[k]] + float(v[k]) * v[k])) / (2.0f * (q - v[k]));
                if (s > z[k] || k == 0) break;
            }
            if (s <= z[k]) s = z[k];
            else ++k;
            v[k] = q; z[k] = s; z[k + 1] = kFar;
        }
        k = 0;
        for (int q = 0; q < n; ++q) {
            while (z[k + 1] < q) ++k;
            d[start + q * step] = float(q - v[k]) * (q - v[k]) + f[v[k]];
        }
    };
    for (int x = 0; x < n; ++x) pass(x, n);
    for (int y = 0; y < n; ++y) pass(size_t(y) * n, 1);
    return d;
}

Mask Grow(const Mask& m, int n, float r) {
    const auto d = Distance(m, n);
    Mask out(m.size());
    for (size_t i = 0; i < m.size(); ++i) out[i] = d[i] <= r * r;
    return out;
}

Mask Invert(Mask m) { for (auto& v : m) v = !v; return m; }
Mask Shrink(const Mask& m, int n, float r) { return Invert(Grow(Invert(m), n, r)); }

// Keeps the largest group of connected pixels.
Mask Largest(const Mask& m, int n) {
    std::vector<int> label(m.size(), 0), stack;
    int best = 0, bestCount = 0, labels = 0;
    for (size_t i = 0; i < m.size(); ++i) {
        if (!m[i] || label[i]) continue;
        int count = 0;
        label[i] = ++labels;
        stack.push_back(static_cast<int>(i));
        while (!stack.empty()) {
            const int p = stack.back(), x = p % n, y = p / n;
            stack.pop_back();
            ++count;
            const int near4[4] = { x ? p - 1 : -1, x < n - 1 ? p + 1 : -1, y ? p - n : -1, y < n - 1 ? p + n : -1 };
            for (int q : near4) if (q >= 0 && m[q] && !label[q]) { label[q] = labels; stack.push_back(q); }
        }
        if (count > bestCount) { bestCount = count; best = labels; }
    }
    Mask out(m.size());
    for (size_t i = 0; i < m.size(); ++i) out[i] = best && label[i] == best;
    return out;
}

// How the ground changed: its brightness multiplied by mid, the same for every colour if off is small.
struct Change { float mid, off; };
Change Compare(const Rgb& a, const Rgb& b) {
    float lo = 1e9f, hi = 0;
    auto add = [&](float x, float y) {
        if (y > 245) return; // too bright for the screen: says nothing about how much light there was
        const float r = (x + 4) / (y + 4);
        lo = std::min(lo, r); hi = std::max(hi, r);
    };
    add(a.r, b.r); add(a.g, b.g); add(a.b, b.b);
    return hi > 0 ? Change{ (lo + hi) / 2, hi - lo } : Change{ 1, 0 };
}

float Apart(const Rgb& a, const Rgb& b) { return std::max({ std::fabs(a.r - b.r), std::fabs(a.g - b.g), std::fabs(a.b - b.b) }); }

// Keeps one solid shape, the car. Anything not taller than flat is taken for a line on the
// ground, and anything not wider than twice thin is dropped.
Mask Clean(Mask m, int flat, float thin) {
    const int n = kWork;
    m = Grow(Shrink(m, n, 2), n, 2);
    m = Shrink(Grow(m, n, 5), n, 5);
    // Holes are the background that cannot be reached from the edge of the picture.
    Mask outside(m.size());
    std::vector<int> todo;
    auto reach = [&](int x, int y) { const int i = y * n + x; if (x >= 0 && y >= 0 && x < n && y < n && !m[i] && !outside[i]) { outside[i] = 1; todo.push_back(i); } };
    for (int k = 0; k < n; ++k) { reach(k, 0); reach(k, n - 1); reach(0, k); reach(n - 1, k); }
    while (!todo.empty()) {
        const int x = todo.back() % n, y = todo.back() / n;
        todo.pop_back();
        reach(x - 1, y); reach(x + 1, y); reach(x, y - 1); reach(x, y + 1);
    }
    m = Invert(outside);
    // Lines on the ground that cross behind the tyres: too flat to be part of the car.
    for (int x = 0; x < n; ++x) for (int y = 0; y < n;) {
        int end = y;
        while (end < n && m[end * n + x]) ++end;
        if (end - y < flat) for (int k = y; k < end; ++k) m[k * n + x] = 0;
        y = end + 1;
    }
    return Largest(Grow(Shrink(m, n, thin), n, thin), n);
}

constexpr float kNoise = 5; // how much the same ground differs between the two pictures

Mask CutOut(const Picture& a, const Picture& b) {
    const int n = kWork;
    // How dark the car's shadow is, measured beside the car.
    std::vector<float> dark;
    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
        if (x > n / 5 && x < n - n / 5) continue;
        const Change c = Compare(a[y * n + x], b[y * n + x]);
        if (Apart(a[y * n + x], b[y * n + x]) > 20 && c.off < 0.1f && c.mid < 0.9f) dark.push_back(c.mid);
    }
    float shade = -1;
    if (dark.size() > size_t(n)) { std::nth_element(dark.begin(), dark.begin() + dark.size() / 2, dark.end()); shade = dark[dark.size() / 2]; }

    // On coloured ground (painted grass) the shadow is recognised by its colour instead: darker, and losing more red
    // than blue, because only the light of the sky is left. It can be soft, so how dark does not matter. Averaged over a few pixels, because grass blades move.
    auto average = [n](const Picture& p, int x, int y) {
        Rgb sum;
        for (int j = -2; j <= 2; ++j) for (int i = -2; i <= 2; ++i) {
            const Rgb& c = p[std::clamp(y + j, 0, n - 1) * n + std::clamp(x + i, 0, n - 1)];
            sum.r += c.r / 25; sum.g += c.g / 25; sum.b += c.b / 25;
        }
        return sum;
    };
    auto tinted = [&](int x, int y) {
        const Rgb g = average(b, x, y);
        const float mx = std::max({ g.r, g.g, g.b });
        if (mx < 20 || std::min({ g.r, g.g, g.b }) > 0.5f * mx) return false;
        const Rgb c = average(a, x, y);
        const float red = (c.r + 4) / (g.r + 4), green = (c.g + 4) / (g.g + 4), blue = (c.b + 4) / (g.b + 4);
        return red > 0.2f && red < green + 0.05f && green < blue + 0.05f && blue < 1.02f;
    };

    Mask m(a.size()), changed(a.size());
    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
        const Rgb& c = a[y * n + x];
        bool shadow = false;
        Rgb lo{ 1e9f, 1e9f, 1e9f }, hi{ -1e9f, -1e9f, -1e9f };
        // Thin lines on the ground shimmer by a pixel or two from one picture to the next.
        for (int k = -2; k <= 2; ++k) {
            const Rgb& g = b[std::clamp(y + k, 0, n - 1) * n + x];
            const Change d = Compare(c, g);
            shadow = shadow || (std::fabs(d.mid - shade) < 0.09f && d.off < 0.16f);
            lo = { std::min(lo.r, g.r), std::min(lo.g, g.g), std::min(lo.b, g.b) };
            hi = { std::max(hi.r, g.r), std::max(hi.g, g.g), std::max(hi.b, g.b) };
        }
        auto within = [](float v, float from, float to) { return v >= from - kNoise && v <= to + kNoise; };
        shadow = shadow || tinted(x, y);
        const bool same = within(c.r, lo.r, hi.r) && within(c.g, lo.g, hi.g) && within(c.b, lo.b, hi.b);
        m[y * n + x] = !same && !shadow;
        changed[y * n + x] = !same;
    }
    m = Clean(std::move(m), 26, 9);
    // A grey car can look just like its own shadow. The shadow falls on one side only, the car is on both:
    // what changed on both sides is the car (the camera is right behind it).
    Mask both(a.size());
    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) both[y * n + x] = changed[y * n + x] && changed[y * n + n - 1 - x];
    both = Grow(Shrink(both, n, 1), n, 1); // the grain of the ground
    both = Clean(Shrink(Grow(both, n, 9), n, 9), 60, 22); // the shadow under the middle of the car is on both sides too
    bool wide = false; // lines on the ground from side to side
    for (int y = 0; y < n; ++y) wide = wide || both[y * n + n / 8];
    if (!wide && std::count(m.begin(), m.end(), 1) < 0.75 * std::count(both.begin(), both.end(), 1)) m = std::move(both);
    // A dark tyre on dark ground can go missing: a car is symmetrical, so take it from the other side.
    int axis = n / 2, bestScore = -1;
    for (int c = n / 4; c < n * 3 / 4; ++c) {
        int score = 0;
        for (int y = 0; y < n; y += 2) for (int k = 0; k < std::min(c, n - c); ++k) score += m[y * n + c - 1 - k] && m[y * n + c + k];
        if (score > bestScore) { bestScore = score; axis = c; }
    }
    for (int y = 0; y < n; ++y) for (int k = 0; k < std::min(axis, n - axis); ++k) {
        uint8_t &l = m[y * n + axis - 1 - k], &r = m[y * n + axis + k];
        l = r = l || r;
    }
    return m;
}

float Lum(const Rgb& c) { return 0.3f * c.r + 0.59f * c.g + 0.11f * c.b; }

Pixels Draw(const Picture& a, const Picture& b) {
    const Mask cut = CutOut(a, b);
    int x0 = kWork, x1 = 0, y0 = kWork, y1 = 0;
    for (int y = 0; y < kWork; ++y) for (int x = 0; x < kWork; ++x) if (cut[y * kWork + x]) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
    const int w = x1 - x0 + 1, h = y1 - y0 + 1;
    // Not a car: something else moved, or it was not the right moment.
    if (w < kWork / 4 || h < kWork / 6 || x0 < 2 || y0 < 2 || x1 > kWork - 3 || y1 > kWork - 3) return {};

    const int n = kSide;
    const float scale = std::max(w, h) / (n * CarPhoto::kCarPart), left = (x0 + x1 + 1) / 2.0f - n / 2 * scale, top = (y0 + y1 + 1) / 2.0f - n / 2 * scale;
    Picture p(size_t(n) * n);
    std::vector<float> in(p.size());
    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
        Rgb sum; float inside = 0; int count = 0;
        for (int j = 0; j < 4; ++j) for (int i = 0; i < 4; ++i) {
            const int sx = static_cast<int>(std::floor(left + (x + (i + 0.5f) / 4) * scale)), sy = static_cast<int>(std::floor(top + (y + (j + 0.5f) / 4) * scale));
            if (sx < 0 || sy < 0 || sx >= kWork || sy >= kWork) continue;
            const Rgb& c = a[sy * kWork + sx];
            sum.r += c.r; sum.g += c.g; sum.b += c.b; inside += cut[sy * kWork + sx]; ++count;
        }
        if (count) p[y * n + x] = { sum.r / count, sum.g / count, sum.b / count };
        in[y * n + x] = inside / 16;
    }
    // Median: removes small details and keeps the edges.
    for (int turn = 0; turn < 2; ++turn) {
        const Picture src = p;
        for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
            std::array<float, 37> v[3]; // a disc of radius 3
            int k = 0;
            for (int j = -3; j <= 3; ++j) for (int i = -3; i <= 3; ++i) {
                if (i * i + j * j > 10) continue;
                const Rgb& c = src[std::clamp(y + j, 0, n - 1) * n + std::clamp(x + i, 0, n - 1)];
                v[0][k] = c.r; v[1][k] = c.g; v[2][k++] = c.b;
            }
            for (auto& c : v) std::nth_element(c.begin(), c.begin() + 18, c.end());
            p[y * n + x] = { v[0][18], v[1][18], v[2][18] };
        }
    }
    auto blur = [n](std::vector<float>& f, float s) {
        const int r = static_cast<int>(std::ceil(s * 3));
        std::vector<float> k(r + 1), t(f.size());
        float total = 0;
        for (int i = 0; i <= r; ++i) { k[i] = std::exp(-i * i / (2 * s * s)); total += i ? 2 * k[i] : k[i]; }
        for (int dir = 0; dir < 2; ++dir) {
            for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
                float v = 0;
                for (int i = -r; i <= r; ++i) v += k[std::abs(i)] * f[dir ? std::clamp(y + i, 0, n - 1) * n + x : y * n + std::clamp(x + i, 0, n - 1)];
                t[y * n + x] = v / total;
            }
            f.swap(t);
        }
    };
    auto step = [](float v, float at, float width) { return std::clamp((v - at) / width + 0.5f, 0.0f, 1.0f); };
    blur(in, 2.0f); // a smooth outline
    for (auto& v : in) v = step(v, 0.5f, 0.33f);
    // Lines where the brightness changes sharply.
    std::vector<float> lum(p.size()), line(p.size(), 0.0f), thick(p.size(), 0.0f);
    for (size_t i = 0; i < p.size(); ++i) lum[i] = 255 * std::pow(Lum(p[i]) / 255, 0.7f);
    blur(lum, 1.8f);
    for (int y = 1; y < n - 1; ++y) for (int x = 1; x < n - 1; ++x) {
        auto at = [&](int i, int j) { return lum[(y + j) * n + x + i]; };
        const float gx = at(1, -1) + 2 * at(1, 0) + at(1, 1) - at(-1, -1) - 2 * at(-1, 0) - at(-1, 1), gy = at(-1, 1) + 2 * at(0, 1) + at(1, 1) - at(-1, -1) - 2 * at(0, -1) - at(1, -1);
        if (in[y * n + x] > 0.5f) line[y * n + x] = std::clamp((std::hypot(gx, gy) / 4 - 14) / 5, 0.0f, 1.0f);
    }
    for (int y = 1; y < n - 1; ++y) for (int x = 1; x < n - 1; ++x)
        for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i) thick[y * n + x] = std::max(thick[y * n + x], line[(y + j) * n + x + i]);
    blur(thick, 0.8f);

    Mask solid(p.size());
    for (size_t i = 0; i < p.size(); ++i) solid[i] = in[i] >= 0.5f;
    const std::vector<float> out = Distance(solid, n);

    constexpr float kLine = 9, kRim = 5; // widths of the outline and of the light rim around it
    constexpr float ink[3] = { 0.07f, 0.05f, 0.12f };
    const float bottom = n / 2 + h / scale / 2 - n * 0.09f;
    std::vector<float> light(p.size()), boosts(p.size());
    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
        const Rgb& c = p[y * n + x];
        const float mx = std::max({ c.r, c.g, c.b, 1.0f });
        float sat = 1 - std::min({ c.r, c.g, c.b }) / mx;
        if (c.b < c.r && c.b < c.g && std::min(c.r, c.g) > 0.8f * mx) sat -= 0.2f; // sunlight turns greys a little yellow
        const bool ground = y > bottom && c.g >= c.r && c.g > c.b; // grass reflected on the tyres
        light[y * n + x] = mx / 255;
        boosts[y * n + x] = ground ? 0.0f : sat > 0.30f ? 1.3f : sat > 0.16f ? 0.55f : 0.2f; // greys stay grey, colours get stronger
    }
    blur(light, 1.0f);
    blur(boosts, 1.0f);
    Pixels px(size_t(n) * n * 8);
    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) {
        const size_t i = size_t(y) * n + x;
        const Rgb& c = p[i];
        const float mx = std::max({ c.r, c.g, c.b, 1.0f }), v = light[i], boost = boosts[i];
        const float level = 0.28f + 0.24f * step(v, 0.17f, 0.02f) + 0.26f * step(v, 0.34f, 0.02f) + 0.22f * step(v, 0.58f, 0.02f); // flat steps of light
        const float tint[3] = { 0.93f, 0.95f, 1.0f }, rgb[3] = { c.r, c.g, c.b };
        const float inside = std::clamp(in[i] * 2 - 0.5f, 0.0f, 1.0f), dist = std::sqrt(out[i]);
        uint8_t* q = &px[(size_t(y) * n * 2 + x) * 4];
        for (int k = 0; k < 3; ++k) {
            float f = std::clamp(1 - (1 - rgb[k] / mx) * boost, 0.0f, 1.0f) * (boost < 1 ? tint[k] : 1.0f) * level;
            f = f * (1 - thick[i]) + ink[k] * thick[i];
            f = f * inside + ink[k] * (1 - inside);
            q[k] = static_cast<uint8_t>(std::lround(std::clamp(f, 0.0f, 1.0f) * 255));
        }
        q[3] = static_cast<uint8_t>(std::lround(std::max(in[i], std::clamp(kLine + 0.5f - dist, 0.0f, 1.0f)) * 255));
        uint8_t* halo = q + size_t(n) * 4;
        halo[0] = halo[1] = halo[2] = 255;
        halo[3] = static_cast<uint8_t>(std::lround(std::clamp(kLine + kRim + 0.5f - dist, 0.0f, 1.0f) * 255));
    }
    return px;
}

void MakeTexture(const Pixels& px) {
    const auto device = Device();
    if (!device || px.size() != size_t(kSide) * kSide * 8) return;
    // Smaller and smaller versions, so that it stays clean as a small icon.
    std::vector<Pixels> levels{ px };
    std::vector<D3D11_SUBRESOURCE_DATA> data;
    int w = kSide * 2, h = kSide;
    std::vector<int> widths{ w };
    while (h > 8) {
        const Pixels& big = levels.back();
        Pixels half(size_t(w / 2) * (h / 2) * 4);
        for (int y = 0; y < h / 2; ++y) for (int x = 0; x < w / 2; ++x) for (int k = 0; k < 4; ++k) {
            auto at = [&](int i, int j) { return static_cast<int>(big[(size_t(y * 2 + j) * w + x * 2 + i) * 4 + k]); };
            half[(size_t(y) * (w / 2) + x) * 4 + k] = static_cast<uint8_t>((at(0, 0) + at(1, 0) + at(0, 1) + at(1, 1) + 2) / 4);
        }
        w /= 2; h /= 2;
        levels.push_back(std::move(half));
        widths.push_back(w);
    }
    for (size_t i = 0; i < levels.size(); ++i) data.push_back({ levels[i].data(), static_cast<UINT>(widths[i] * 4), 0 });
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = kSide * 2; desc.Height = kSide;
    desc.MipLevels = static_cast<UINT>(levels.size());
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11ShaderResourceView> view;
    if (FAILED(device->CreateTexture2D(&desc, data.data(), &tex)) || FAILED(device->CreateShaderResourceView(tex.Get(), nullptr, &view))) return;
    previous = texture;
    texture = view;
}

// One pixel of the screen, 0..255. False for a format that is not handled.
bool Decode(const uint8_t* p, DXGI_FORMAT f, Rgb& out) {
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        out = { float(p[0]), float(p[1]), float(p[2]) }; return true;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8X8_UNORM:
        out = { float(p[2]), float(p[1]), float(p[0]) }; return true;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: case DXGI_FORMAT_R10G10B10A2_UNORM: {
        uint32_t v; std::memcpy(&v, p, 4);
        out = { (v & 1023) / 4.0f, (v >> 10 & 1023) / 4.0f, (v >> 20 & 1023) / 4.0f }; return true;
    }
    default: return false;
    }
}

} // namespace

void CarPhoto::Load(const std::filesystem::path& path) {
    file = path;
    std::ifstream in(file, std::ios::binary);
    uint32_t magic = 0;
    Pixels px(size_t(kSide) * kSide * 8);
    if (in.read(reinterpret_cast<char*>(&magic), 4) && magic == kMagic && in.read(reinterpret_cast<char*>(px.data()), px.size())) {
        drawing = std::move(px);
        developed = true;
    }
}

bool CarPhoto::Grab(const Region& region, bool first) {
    if (first && worker.joinable()) { if (!developed) return false; worker.join(); }
    const auto device = Device();
    if (!device) return false;
    ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    ComPtr<ID3D11RenderTargetView> target;
    context->OMGetRenderTargets(1, &target, nullptr);
    if (!target) return false;
    ComPtr<ID3D11Resource> resource;
    target->GetResource(&resource);
    ComPtr<ID3D11Texture2D> screen;
    if (FAILED(resource.As(&screen))) return false;
    D3D11_TEXTURE2D_DESC desc{};
    screen->GetDesc(&desc);
    const float height = static_cast<float>(desc.Height);
    const int side = static_cast<int>(region.size * height), x0 = static_cast<int>(region.x * height), y0 = static_cast<int>(region.y * height);
    if (desc.SampleDesc.Count != 1 || side < 64 || x0 < 0 || y0 < 0 || x0 + side > static_cast<int>(desc.Width) || y0 + side > static_cast<int>(desc.Height)) return false;

    D3D11_TEXTURE2D_DESC copy{};
    copy.Width = copy.Height = side;
    copy.MipLevels = copy.ArraySize = copy.SampleDesc.Count = 1;
    copy.Format = desc.Format;
    copy.Usage = D3D11_USAGE_STAGING;
    copy.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(device->CreateTexture2D(&copy, nullptr, &staging))) return false;
    const D3D11_BOX box{ UINT(x0), UINT(y0), 0, UINT(x0 + side), UINT(y0 + side), 1 };
    context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, screen.Get(), 0, &box);
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
    Picture& out = first ? with : without;
    out.assign(size_t(kWork) * kWork, {});
    bool ok = true;
    const int samples = side > kWork ? 2 : 1;
    for (int y = 0; y < kWork && ok; ++y) for (int x = 0; x < kWork && ok; ++x) {
        Rgb sum;
        for (int j = 0; j < samples; ++j) for (int i = 0; i < samples; ++i) {
            const int sx = static_cast<int>((x + (i + 0.5f) / samples) * side / kWork), sy = static_cast<int>((y + (j + 0.5f) / samples) * side / kWork);
            Rgb c;
            ok = Decode(static_cast<const uint8_t*>(map.pData) + size_t(sy) * map.RowPitch + size_t(sx) * 4, desc.Format, c);
            sum.r += c.r; sum.g += c.g; sum.b += c.b;
        }
        const float k = float(samples * samples);
        out[y * kWork + x] = { sum.r / k, sum.g / k, sum.b / k };
    }
    context->Unmap(staging.Get(), 0);
    return ok;
}

void CarPhoto::Develop() {
    if (worker.joinable()) return;
    developed = false;
    worker = std::thread([] {
        drawing = Draw(with, without);
        if (!drawing.empty()) {
            std::ofstream out(file, std::ios::binary);
            out.write(reinterpret_cast<const char*>(&kMagic), 4);
            out.write(reinterpret_cast<const char*>(drawing.data()), drawing.size());
        }
        developed = true;
    });
}

ImTextureID CarPhoto::Texture() {
    if (developed) {
        if (worker.joinable()) worker.join();
        if (!drawing.empty()) MakeTexture(drawing);
        drawing.clear();
        developed = false;
    }
    return texture.Get();
}

void CarPhoto::Shutdown() {
    if (worker.joinable()) worker.join();
    texture.Reset();
    previous.Reset();
}
