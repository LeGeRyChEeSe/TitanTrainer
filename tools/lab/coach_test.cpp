// Replays TTLab logs (real game physics) through the plugin's DashCoach.
// usage: coach_test <batch.csv> <plan;plan;...> [turn]   plan = comma separated dirs, e.g. F,R,L; turn = degrees asked by a turning lesson
#include "../../plugin/DashCoach.h"
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>

using namespace DashCoach;

static std::vector<std::string> split(const std::string& s, char c) {
    std::vector<std::string> o; std::stringstream ss(s); std::string x;
    while (std::getline(ss, x, c)) o.push_back(x);
    return o;
}

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    std::ifstream f(argv[1]);
    std::string line; std::getline(f, line);
    std::map<std::string, size_t> col; { auto h = split(line, ','); for (size_t i = 0; i < h.size(); ++i) col[h[i]] = i; }
    std::map<int, std::vector<std::vector<float>>> trials;
    while (std::getline(f, line)) { std::vector<float> v; for (auto& x : split(line, ',')) v.push_back(std::stof(x)); trials[(int)v[0]].push_back(v); }
    auto plans = split(argv[2], ';');
    for (auto& [n, rows] : trials) {
        std::vector<Dir> plan; for (auto& d : split(plans[n % plans.size()], ',')) plan.push_back(DirFromCode(d));
        Coach c; c.reset(plan, argc > 3 ? std::stof(argv[3]) : 0.0f);
        std::string cues;
        for (auto& r : rows) { // a trial ends where the lab stopped it
            auto g = [&](const char* k) { return r[col[k]]; };
            Tick t; t.contacts = (int)g("contacts"); t.onGround = g("onground") > 0; t.jumped = g("jumped") > 0; t.doubleJumped = g("djumped") > 0;
            t.dodging = g("dodging") > 0; t.pitchDeg = g("pitch"); t.rollDeg = g("roll"); t.z = g("z"); t.speed = std::hypot(g("vx"), g("vy"));
            t.stickFwd = -g("ip"); t.stickSide = g("iy") != 0 ? g("iy") : g("ir");
            t.yawDeg = g("yaw"); t.slide = g("hb") > 0;
            const bool cue = c.cue; const size_t before = c.dashes.size();
            c.update(t);
            if (c.dashes.size() > before) cues += cue ? 'Y' : 'n';
        }
        printf("trial %d: cue=%s %s fault=%d dashes=%zu good=%d \"%s\"", n, cues.c_str(), c.succeeded() ? "PASS" : "----", (int)c.fault, c.dashes.size(), c.goodDashes(), c.message.c_str());
        for (auto& d : c.dashes) printf(" [%s %+.0f wait%d %s]", DirName(d.dir), d.gain, d.waitTicks, d.grounded ? "g" : "AIR");
        for (int m : c.slidesMissed()) printf(" noslide%d", m);
        if (c.minTurn > 0) printf(" turned %.0f", c.turned);
        printf("%s\n", c.finished ? "" : " (unfinished)");
    }
}
