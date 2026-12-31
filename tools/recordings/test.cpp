// Used by test.py: writes a made-up recording, reads one back (test read <file> prints a checksum per file or "refused").
#include "../../plugin/Recording.h"
#include <iostream>
#include <iterator>

int main(int argc, char** argv) {
    if (argc < 3) return 1;
    const std::string mode = argv[1];
    if (mode == "write") {
        Rec::Take t;
        t.name = "Ess\"ai \\ \xC3\xA9t\xC3\xA9";
        t.map = "Stadium_P"; t.device = "controller"; t.body = 23;
        unsigned seed = 7;
        auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return static_cast<int>(seed >> 8); };
        for (int i = 0; i < 3600; ++i) {
            Rec::Sample s;
            for (int c = 0; c < Rec::kCols; ++c) s.v[c] = c % 5 == 0 ? rnd() * (i % 2 ? 1 : -1) : c % 5 == 1 ? i * i * c : c % 5 == 2 ? 0 : i % 100 == c ? 1 : static_cast<int>(50 * std::sin(i * 0.01 * c));
            if (i == 9) s.v[0] = INT32_MAX;
            if (i == 10) s.v[0] = INT32_MIN;
            t.samples.push_back(s);
        }
        t.from = 12; t.to = 3000;
        const std::string f = Rec::Encode(t);
        std::ofstream(argv[2], std::ios::binary) << f;
        Rec::Take back;
        bool ok = Rec::Decode(f, back) && back.name == t.name && back.from == 12 && back.to == 3000 && back.samples.size() == t.samples.size();
        for (size_t i = 0; ok && i < t.samples.size(); ++i) ok = back.samples[i].v == t.samples[i].v;
        std::cout << (ok ? "same" : "DIFFERENT") << std::endl;
        return !ok;
    }
    for (int i = 2; i < argc; ++i) {
        std::ifstream in(argv[i], std::ios::binary);
        const std::string f((std::istreambuf_iterator<char>(in)), {});
        Rec::Take t;
        if (!Rec::Decode(f, t)) { std::cout << "refused\n"; continue; }
        uint64_t sum = 0;
        for (const auto& s : t.samples) for (int32_t v : s.v) sum = sum * 31 + static_cast<uint32_t>(v);
        std::cout << sum << '\n';
    }
}
