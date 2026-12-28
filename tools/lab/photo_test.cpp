// Runs the lean icon's drawing (plugin/CarPhoto.cpp) on saved pictures, outside the game.
// photo_test <pictures> <out>: pictures = two 400x400 RGB float images (with, without the car);
// out = the 400x400 cut-out, then the drawing if there is one.
#include "../../plugin/CarPhoto.cpp"

#include <cstdio>

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    Picture a(kWork * kWork), b(kWork * kWork);
    std::ifstream in(argv[1], std::ios::binary);
    in.read(reinterpret_cast<char*>(a.data()), a.size() * sizeof(Rgb));
    in.read(reinterpret_cast<char*>(b.data()), b.size() * sizeof(Rgb));
    if (!in) return 2;
    std::ofstream out(argv[2], std::ios::binary);
    const Mask m = CutOut(a, b);
    out.write(reinterpret_cast<const char*>(m.data()), m.size());
    const Pixels p = Draw(a, b);
    out.write(reinterpret_cast<const char*>(p.data()), p.size());
    std::printf("%s: %s\n", argv[1], p.empty() ? "REJECTED" : "ok");
    return p.empty();
}
