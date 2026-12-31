#include <thread>
// TTLab - development-only test bench for TitanTrainer (never shipped in packages).
// Free Play only. Plays a per-tick input script through the real game physics and
// logs the resulting car state, so lessons and the plugin itself can be tested.
//
// Control: write lines to data/TitanTrainer/lab/in.txt
//   freeplay                 enter Free Play
//   tt <notifier args>       run a TitanTrainer console command (tt_*)
//   run <script> <out.csv>   play script (see LoadScript) and log every tick
//   batch <scripts> <out.csv> [speed] [strict]  many scripts separated by 'start' lines, one log (trial column)
//   watch <out.csv> <ticks>  log ticks without touching inputs
//   frames <out.csv> <sec>   log car and camera once per rendered frame (smoothness checks)
//   cam off | cam rel|fix <x> <y> <z> <fov> [aimUp] [smooth] | cam orbit <radius> <height> <deg/s> <startDeg> <fov> [aimUp]  film angles (world axes)
//   car spawn|bot|list|dress <n>|remove   experiments with a second car
//   presets                  list the garage presets (read only)
//   actors drop | actors add <preset> <team>   other cars of a scene, dressed with a preset
//   scene <file> <out.csv> [speed]   several cars at once, real physics (see LoadScene)
//   puppet <file> <out.csv> [speed]   replays recorded trajectories on the cast, one state per tick (see LoadPuppet)
//   shot <mode> <target> <a> <b> <c> <fov> [aimUp] [smooth]   film any car of the scene (see Shoot)
//   stop
//   state                    write freeplay/online/pause state to status.txt
#include "bakkesmod/plugin/bakkesmodplugin.h"
#include "bakkesmod/wrappers/MenuStackWrapper.h"
#include "bakkesmod/core/bot_loadout_structs.h"
#include "bakkesmod/wrappers/AIControllerWrapper.h"
#include <windows.h>
#undef min
#undef max
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <map>

// Guarded reads, for exploring game objects ("obj" command).
static bool Peek(uintptr_t a, void* out, size_t n) { __try { memcpy(out, (void*)a, n); return true; } __except (1) { return false; } }
static void Poke(uintptr_t a, const void* v, size_t n) { __try { memcpy((void*)a, v, n); } __except (1) {} }
template <class T> static T At(uintptr_t a) { T v{}; if (a > 0x10000) Peek(a, &v, sizeof v); return v; }

struct Row { int ticks; ControllerInput in; };
struct Trial { std::vector<Row> rows; Vector loc, vel; float yaw = 0, boost = 1, pitch = 0, roll = 0; };

class TTLab : public BakkesMod::Plugin::BakkesModPlugin {
    std::filesystem::path dir_;
    std::vector<Row> script_;
    bool hasStart_ = false, playing_ = false, logging_ = false;
    Vector sLoc_, sVel_; float sPitch_ = 0, sRoll_ = 0, sYaw_ = 0, sBoost_ = 1;
    std::vector<Trial> trials_; size_t trial_ = 0;
    size_t row_ = 0; int inRow_ = 0, tick_ = 0, settle_ = 0, maxTicks_ = 0;
    std::ofstream out_;
    double nextPoll_ = 0;
    bool strict_ = false, wasJumped_ = false; int jumps_ = 0;

    static double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

    // Line 1: start x y z vx vy vz yawDeg boost01 ; then: ticks thr steer pitch yaw roll jump boost handbrake
    bool LoadScript(const std::filesystem::path& p) {
        std::ifstream f(p); if (!f) return false;
        trials_.clear(); trials_.emplace_back(); hasStart_ = false; std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream s(line);
            if (line.rfind("start", 0) == 0) {
                if (hasStart_) trials_.emplace_back();
                std::string k; s >> k >> sLoc_.X >> sLoc_.Y >> sLoc_.Z >> sVel_.X >> sVel_.Y >> sVel_.Z >> sYaw_ >> sBoost_;
                sPitch_ = sRoll_ = 0; s >> sPitch_ >> sRoll_; // optional: pitch/roll => airborne start, no settling
                auto& t = trials_.back(); t.loc = sLoc_; t.vel = sVel_; t.yaw = sYaw_; t.boost = sBoost_; t.pitch = sPitch_; t.roll = sRoll_; hasStart_ = true; continue;
            }
            Row r{}; int j = 0, b = 0, h = 0;
            s >> r.ticks >> r.in.Throttle >> r.in.Steer >> r.in.Pitch >> r.in.Yaw >> r.in.Roll >> j >> b >> h;
            r.in.DodgeForward = -r.in.Pitch; r.in.DodgeStrafe = std::fabs(r.in.Yaw) > std::fabs(r.in.Roll) ? r.in.Yaw : r.in.Roll; r.in.Jump = j; r.in.ActivateBoost = b; r.in.HoldingBoost = b; r.in.Handbrake = h;
            if (padRoll_ == 2 && h) { r.in.Yaw = r.in.DodgeStrafe = r.in.Steer; r.in.Roll = -1; } // 2: powerslide shares its button with air roll left
            if (padRoll_ == 1 && h && r.in.Steer) { r.in.Yaw = r.in.DodgeStrafe = 0; r.in.Roll = r.in.Steer; }
            trials_.back().rows.push_back(r);
        }
        trial_ = 0; if (hasStart_) Select(0); else script_ = trials_[0].rows;
        return !script_.empty();
    }
    void Select(size_t i) { auto& t = trials_[i]; script_ = t.rows; sLoc_ = t.loc; sVel_ = t.vel; sYaw_ = t.yaw; sBoost_ = t.boost; sPitch_ = t.pitch; sRoll_ = t.roll; }
    int speedMode_ = 0; float speedWant_ = 1.f;
    // speedMode: 0 cvar, 1 GameEvent.SetTimeDilation, 2 Server.SetGameSpeed, 3 car CustomTimeDilation
    void Speed(float v) {
        speedWant_ = v; ServerWrapper g = gameWrapper->GetCurrentGameState();
        if (speedMode_ == 0) { auto cv = cvarManager->getCvar("sv_soccar_gamespeed"); if (!cv.IsNull()) cv.setValue(v); }
        else if (!g.IsNull() && speedMode_ == 1) g.SetTimeDilation(v);
        else if (!g.IsNull() && speedMode_ == 2) g.SetGameSpeed(v);
        else if (speedMode_ == 3) { auto c = gameWrapper->GetLocalCar(); if (!c.IsNull()) c.SetCustomTimeDilation(v); }
    }
    void EndTrial() {
        if (trial_ + 1 < trials_.size()) { Select(++trial_); row_ = 0; inRow_ = 0; tick_ = 0; settle_ = Settle(); Place(); }
        else { if (trials_.size() > 1 || speedWant_ != 1.f) Speed(1.f); Finish("done"); }
    }
    // The planner's pause: game time almost stopped first, so the engine has nothing to catch up afterwards
    void Think() {
        if (slowFrames_ < 0 && ++slowFrames_ == 0) Speed(1.f);
        if (!want_ || !playing_ || !live_) return;
        if (slowFrames_ == 0) { Speed(0.0001f); slowFrames_ = 1; return; }
        CarWrapper c = gameWrapper->GetLocalCar(); if (!c.IsNull()) liveEnd_ = !Ask(c); else liveEnd_ = true;
        if (liveEnd_) row_ = script_.size(); want_ = false; slowFrames_ = -2;
    }
    void Status(const std::string& s) { std::ofstream(dir_ / "status.txt") << s << "\n"; }
    void Finish(const char* why) { playing_ = logging_ = false; if (out_.is_open()) out_.close(); Status(why); }

    double lastFrame_ = 0, minFrame_ = 0;
    // Unreal clamps the scaled frame delta to >= 0.5 ms, so uncapped FPS puts a floor under slow motion.
    void Limit() {
        if (speedWant_ < 0.95f && speedWant_ > 0.001f) { double need = 0.00055 / std::max(speedWant_, 0.02f); while (Now() - lastFrame_ < need) {} }
        while (minFrame_ > 0 && Now() - lastFrame_ < minFrame_) {}
        lastFrame_ = Now();
    }

    bool padSim_ = false;
    std::ofstream frames_; double framesEnd_ = 0; bool framesOther_ = false; // log the other car instead of the local one
    void LogFrame() {
        if (!frames_.is_open()) return;
        CarWrapper c = gameWrapper->GetLocalCar();
        if (ServerWrapper g = gameWrapper->GetCurrentGameState(); framesOther_ && !g.IsNull() && !c.IsNull()) {
            auto cars = g.GetCars(); const auto mine = c.memory_address;
            for (int i = 0; i < cars.Count(); ++i) if (cars.Get(i).memory_address != mine) c = cars.Get(i);
        }
        CameraWrapper cam = gameWrapper->GetCamera();
        if (c.IsNull() || cam.IsNull() || Now() > framesEnd_) { frames_.close(); Status("done"); return; }
        auto l = c.GetLocation(); auto r = c.GetRotation(); auto k = cam.GetLocation();
        frames_ << std::fixed << Now() << ',' << l.X << ',' << l.Y << ',' << l.Z << ',' << r.Pitch << ',' << r.Yaw << ',' << r.Roll << ',' << k.X << ',' << k.Y << ',' << k.Z << '\n';
    }
    std::string Name(uintptr_t o) { int i = At<int>(o + 0x48); return o < 0x10000 || i <= 0 || i > 3000000 ? "?" : gameWrapper->GetFNameByIndex(i); }
    // Members of an object: every class up the chain, with raw values.
    void DumpObj(std::ostream& f, uintptr_t o, const char* tag) {
        f << "== " << tag << ' ' << std::hex << o << std::dec << ' ' << Name(o) << '\n';
        for (uintptr_t c = At<uintptr_t>(o + 0x50); c > 0x10000; c = At<uintptr_t>(c + 0x80)) {
            f << "class " << Name(c) << " size " << At<int>(c + 0x90) << '\n';
            int n = 0;
            for (uintptr_t m = At<uintptr_t>(c + 0x88); m > 0x10000 && n < 4000; m = At<uintptr_t>(m + 0x60), ++n) {
                f << "  " << Name(At<uintptr_t>(m + 0x50)) << ' ' << Name(m);
                f << " [";
                for (int k = 0x70; k < 0xA8; k += 4) f << ' ' << std::hex << At<unsigned>(m + k) << std::dec;
                f << " ]\n";
            }
        }
    }
    // Offset of a named property in an object, or 0.
    int Off(uintptr_t o, const std::string& name) {
        for (uintptr_t c = At<uintptr_t>(o + 0x50); c > 0x10000; c = At<uintptr_t>(c + 0x80))
            for (uintptr_t m = At<uintptr_t>(c + 0x88); m > 0x10000; m = At<uintptr_t>(m + 0x60)) if (Name(m) == name && Name(At<uintptr_t>(m + 0x50)).find("Property") != std::string::npos) return At<int>(m + 0x98);
        return 0;
    }
    void DumpMat(std::ostream& f, uintptr_t m, int depth) {
        if (m < 0x10000 || depth > 8) return;
        const std::string cls = Name(At<uintptr_t>(m + 0x50));
        f << std::string(std::max(0, depth * 2 + 4), ' ') << cls << ' ' << Name(m);
        if (int b = Off(m, "BlendMode")) f << " blend=" << (int)At<unsigned char>(m + b);
        for (const char* arr : { "ScalarParameterValues", "VectorParameterValues", "TextureParameterValues" }) if (int o = Off(m, arr)) {
            uintptr_t d = At<uintptr_t>(m + o); int n = At<int>(m + o + 8); f << " | " << arr << ' ' << n << ':';
            const int size = arr[0] == 'V' ? 0x28 : arr[0] == 'T' ? 0x20 : 0x1C;
            for (int i = 0; i < n && i < 60; ++i) { int nm = At<int>(d + i * size); f << ' ' << (nm > 0 && nm < 3000000 ? gameWrapper->GetFNameByIndex(nm) : "?"); if (arr[0] == 'S') f << '=' << At<float>(d + i * size + 8); }
        }
        if (int e = Off(m, "Expressions")) { uintptr_t d = At<uintptr_t>(m + e); int n = At<int>(m + e + 8); f << " | expressions " << n; }
        f << '\n';
        if (int p = Off(m, "Parent")) DumpMat(f, At<uintptr_t>(m + p), depth + 1);
    }
    void DumpMesh(std::ostream& f, uintptr_t c) {
        f << Name(At<uintptr_t>(c + 0x50)) << ' ' << Name(c) << '\n';
        for (const char* arr : { "Materials", "InvisiTekMaterials" }) if (int o = Off(c, arr)) {
            uintptr_t d = At<uintptr_t>(c + o); int n = At<int>(c + o + 8); f << "  " << arr << ' ' << n << '\n';
            for (int i = 0; i < n && i < 40; ++i) DumpMat(f, At<uintptr_t>(d + i * 8), 0);
        }
    }
    // The engine's table of all objects: a {data, count, max} array in the exe's data where data[object.index] == object.
    uintptr_t GObjects(uintptr_t known) {
        const uintptr_t base = (uintptr_t)GetModuleHandleW(nullptr); const int idx = At<int>(known + 0x38);
        auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew); auto sec = IMAGE_FIRST_SECTION(nt);
        for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) if (sec[i].Characteristics & IMAGE_SCN_MEM_WRITE)
            for (uintptr_t a = base + sec[i].VirtualAddress, e = a + sec[i].Misc.VirtualSize; a + 16 < e; a += 8) {
                const uintptr_t d = At<uintptr_t>(a); const int n = At<int>(a + 8), m = At<int>(a + 12);
                if (d > 0x10000 && n > idx && m >= n && n < 5000000 && At<uintptr_t>(d + 8ull * idx) == known) return a;
            }
        return 0;
    }
    void ListMats(std::ostream& f, uintptr_t known) {
        const uintptr_t g = GObjects(known); f << "gobjects " << std::hex << g - (uintptr_t)GetModuleHandleW(nullptr) << std::dec << " count " << At<int>(g + 8) << '\n'; if (!g) return;
        const uintptr_t d = At<uintptr_t>(g); const int n = At<int>(g + 8); std::map<uintptr_t, std::string> cls; int bm = 0;
        for (int i = 0; i < n; ++i) { const uintptr_t o = At<uintptr_t>(d + 8ull * i); if (!o) continue; const uintptr_t c = At<uintptr_t>(o + 0x50); auto it = cls.find(c); if (it == cls.end()) it = cls.emplace(c, Name(c)).first;
            if (it->second == "Material" || it->second == "MaterialInstanceConstant") { f << std::hex << o << std::dec << ' ' << Name(At<uintptr_t>(o + 0x40)) << '.'; if (it->second == "Material") { if (!bm) bm = Off(o, "bUsedWithSkeletalMesh"); f << " usage " << std::hex << At<unsigned>(o + bm) << std::dec; } DumpMat(f, o, -2); } }
    }
    bool IsA(uintptr_t o, const char* cls) { for (uintptr_t c = At<uintptr_t>(o + 0x50); c > 0x10000; c = At<uintptr_t>(c + 0x80)) if (Name(c) == cls) return true; return false; }
    // Every live object of a class (or a child of it) with its bool properties. "set": address offset mask value
    void Insts(const std::string& cls) {
        std::ofstream f(dir_ / "insts.txt"); auto pc = gameWrapper->GetPlayerController(); if (pc.IsNull()) { f << "no pc"; return; }
        const uintptr_t g = GObjects(pc.memory_address), d = At<uintptr_t>(g); const int n = At<int>(g + 8);
        for (int i = 0; i < n; ++i) { const uintptr_t o = At<uintptr_t>(d + 8ull * i); if (!o || !IsA(o, cls.c_str())) continue; const std::string nm = Name(o); if (nm.rfind("Default__", 0) == 0) continue;
            f << std::hex << o << std::dec << ' ' << nm << " : " << Name(At<uintptr_t>(o + 0x50)) << " |";
            for (uintptr_t c = At<uintptr_t>(o + 0x50); c > 0x10000; c = At<uintptr_t>(c + 0x80)) for (uintptr_t m = At<uintptr_t>(c + 0x88); m > 0x10000; m = At<uintptr_t>(m + 0x60)) {
                if (Name(At<uintptr_t>(m + 0x50)) != "BoolProperty") continue; const int off = At<int>(m + 0x98); const unsigned mask = At<unsigned>(m + 0xC8);
                f << ' ' << Name(m) << '@' << std::hex << off << '/' << mask << std::dec << '=' << ((At<unsigned>(o + off) & mask) ? 1 : 0); }
            f << '\n'; }
    }
    void Meshes(uintptr_t mesh, std::vector<uintptr_t>& out) {
        if (std::find(out.begin(), out.end(), mesh) != out.end()) return;
        out.push_back(mesh);
        for (const char* arr : { "WheelMeshes", "Attachments", "Antennas" }) if (int o = Off(mesh, arr)) {
            const uintptr_t d = At<uintptr_t>(mesh + o); const int n = At<int>(mesh + o + 8); const int words = std::string(arr) == "Attachments" ? 8 : 1;
            for (int i = 0; i < n * words && i < 400; ++i) { const uintptr_t c = At<uintptr_t>(d + 8ull * i); if (c > 0x10000 && !(c & 7) && At<uintptr_t>(c + 0x50) > 0x10000 && At<int>(c + 0x48) > 0 && IsA(c, "MeshComponent")) Meshes(c, out); }
        }
    }
    void GhostMat(const std::string& want, const std::string& what) { // what: all, body (slot 1 of the body), shell (whole body, not the wheels)
        ServerWrapper g = gameWrapper->GetCurrentGameState(); CarWrapper me = gameWrapper->GetLocalCar(); std::ofstream f(dir_ / "ghost.txt"); if (g.IsNull() || me.IsNull()) { Status("error"); return; }
        const uintptr_t go = GObjects(me.memory_address), d = At<uintptr_t>(go); const int n = At<int>(go + 8); uintptr_t mat = 0; const int idx = gameWrapper->GetFNameIndexByString(want);
        for (int i = 0; i < n && !mat; ++i) { const uintptr_t o = At<uintptr_t>(d + 8ull * i); if (o && At<int>(o + 0x48) == idx && Name(At<uintptr_t>(o + 0x50)).rfind("Material", 0) == 0) mat = o; }
        f << "material " << std::hex << mat << '\n';
        auto cars = g.GetCars(); for (int i = 0; i < cars.Count(); ++i) { CarWrapper c = cars.Get(i); if (c.memory_address == me.memory_address) continue;
            std::vector<uintptr_t> ms; Meshes(c.GetCollisionComponent().memory_address, ms);
            for (auto m : ms) { DumpMesh(f, m); if (mat) if (int o = Off(m, "Materials")) { const uintptr_t a = At<uintptr_t>(m + o); const int k = At<int>(m + o + 8); for (int j = 0; j < k; ++j) if (what == "all" || (m == ms[0] && (what == "shell" || j == 1))) *(uintptr_t*)(a + 8ull * j) = mat; } }
            c.SetHidden2(1); c.SetHidden2(0); }
        Status(mat ? "done" : "no material");
    }
    void DumpExpr(const std::string& want) {
        CarWrapper me = gameWrapper->GetLocalCar(); std::ofstream f(dir_ / "expr.txt"); if (me.IsNull()) return;
        const uintptr_t go = GObjects(me.memory_address), d = At<uintptr_t>(go); const int n = At<int>(go + 8), idx = gameWrapper->GetFNameIndexByString(want);
        for (int i = 0; i < n; ++i) { const uintptr_t o = At<uintptr_t>(d + 8ull * i); if (!o || At<int>(o + 0x48) != idx || Name(At<uintptr_t>(o + 0x50)) != "Material") continue;
            f << want << " outer " << Name(At<uintptr_t>(o + 0x40)) << " / " << Name(At<uintptr_t>(At<uintptr_t>(o + 0x40) + 0x40)) << '\n';
            const int e = Off(o, "Expressions"); const uintptr_t x = At<uintptr_t>(o + e); const int k = At<int>(o + e + 8);
            for (int j = 0; j < k; ++j) { const uintptr_t q = At<uintptr_t>(x + 8ull * j); f << "  " << Name(At<uintptr_t>(q + 0x50));
                if (int pn = Off(q, "ParameterName")) { f << " param " << gameWrapper->GetFNameByIndex(At<int>(q + pn)); if (int v = Off(q, "DefaultValue")) for (int c = 0; c < 4; ++c) f << ' ' << At<float>(q + v + 4 * c); }
                if (int c = Off(q, "R")) f << " R " << At<float>(q + c);
                if (int t = Off(q, "Texture")) f << " tex " << Name(At<uintptr_t>(q + t));
                f << '\n'; } }
        Status("done");
    }
    int camOff_ = 0, viewOff_ = 0; std::map<std::string, int> camHits_; std::string cam_ = "off"; float cx_ = 0, cy_ = 0, cz_ = 0, cfov_ = 90, caim_ = 0, csmooth_ = 0, cdeg_ = 0; double camStart_ = 0, camLast_ = 0; Vector look_{ 0, 0, 0 }; bool lookSet_ = false;
    void Film() {
        if (cam_ == "off") return;
        if (!gameWrapper->IsInFreeplay()) { cam_ = "off"; return; }
        CarWrapper c = gameWrapper->GetLocalCar(); CameraWrapper k = gameWrapper->GetCamera(); if (c.IsNull() || k.IsNull()) return;
        Vector l = c.GetLocation(); l.Z += caim_; const double n = Now(); const float dt = (float)std::min(0.1, n - camLast_); camLast_ = n;
        const float a = csmooth_ > 0 && lookSet_ ? 1.f - std::exp(-dt * csmooth_) : 1.f; look_ = look_ + (l - look_) * a; look_.Y = l.Y; lookSet_ = true; // lessons run along Y: only the sway is smoothed
        Vector at{ cx_, cy_, cz_ };
        if (cam_ == "rel") at = look_ + at;
        if (cam_ == "orbit") { const float t = (cz_ + cdeg_ * (float)(n - camStart_)) * 3.14159265f / 180.f; at = look_ + Vector{ cx_ * std::cos(t), cx_ * std::sin(t), cy_ }; }
        at.Z = std::max(at.Z, 6.f);
        const Vector d = Vector{ l.X, l.Y, look_.Z } - at; // aim at the car itself, so it never leaves a vertical crop
         const float u = 32768.f / 3.14159265f;
const POV pov{ at, Rotator{ (int)(std::atan2(d.Z, std::sqrt(d.X * d.X + d.Y * d.Y)) * u), (int)(std::atan2(d.Y, d.X) * u), 0 }, cfov_ };
        const uintptr_t m = k.memory_address; if (!camOff_) { camOff_ = Off(m, "CameraCache"); viewOff_ = Off(m, "ViewTarget"); }
        k.SetPOV(pov);
        if (camOff_) Poke(m + camOff_ + 4, &pov, sizeof pov); if (viewOff_) Poke(m + viewOff_ + 16, &pov, sizeof pov);
    }
    // ---- Scenes: several cars driven together ----
    // actor <n> (0 = local car), then: start x y z vx vy vz yawDeg boost01, then rows:
    //   <ticks> thr steer pitch yaw roll jump boost handbrake   raw inputs, same as LoadScript
    //   to <x> <y> <thr> <boost> <dist> [maxTicks]              drive to a point until closer than dist
    //   chase <dx> <dy> <thr> <boost> <dist> [maxTicks]         same, aiming at the ball plus an offset
    //   dodge                                                   front flip towards the ball
    // ball x y z vx vy vz
    struct Step { char kind = 'r'; Row row{}; float x = 0, y = 0, thr = 1, dist = 0; int boost = 0, max = 600; float yaw = 0; };
    struct Actor { Vector loc{ 0,0,17 }, vel{ 0,0,0 }; float yaw = 0, boost = 1, pitch = 0, roll = 0; std::vector<Step> steps; size_t i = 0; int in = 0, settle = 0; uintptr_t car = 0; };
    std::vector<Actor> actors_; std::vector<uintptr_t> cast_; bool scene_ = false, ballSet_ = false; Vector bLoc_{ 0,0,93 }, bVel_{ 0,0,0 }; int sceneTick_ = 0; std::map<uintptr_t, int> driven_;
    // Puppets: "p <tick> <car, -1 = ball> x y z pitch yaw roll vx vy vz wx wy wz throttle steer boost handbrake" (radians).
    ControllerInput raw_{};
    int padRoll_ = 0;
    struct Pose { bool on = false; Vector l, v, w; float p = 0, y = 0, r = 0; ControllerInput in{}; };
    std::vector<std::vector<Pose>> puppet_; bool puppetOn_ = false; int puppetTick_ = 0, puppetEnd_ = 0, freeBall_ = 1 << 30, goalTick_ = 0, scorer_ = 0; // from freeBall_ on, the ball obeys the game again
    bool LoadPuppet(const std::filesystem::path& p) {
        std::ifstream f(p); if (!f) return false; puppet_.clear(); puppetEnd_ = 0; freeBall_ = 1 << 30; goalTick_ = 0; std::string k;
        while (f >> k) { if (k == "free") { f >> freeBall_; continue; } if (k == "goal") { f >> goalTick_ >> scorer_; continue; } int t, c; Pose q; float b, h; if (!(f >> t >> c >> q.l.X >> q.l.Y >> q.l.Z >> q.p >> q.y >> q.r >> q.v.X >> q.v.Y >> q.v.Z >> q.w.X >> q.w.Y >> q.w.Z >> q.in.Throttle >> q.in.Steer >> b >> h)) return false;
            if (t < 0 || t > 20000 || c < -1 || c > 8) return false;
            q.on = true; q.in.ActivateBoost = q.in.HoldingBoost = b > 0; q.in.Handbrake = h > 0; if (puppet_.size() < (size_t)c + 2) puppet_.resize((size_t)c + 2); auto& v = puppet_[c + 1]; if (v.size() <= (size_t)t) v.resize((size_t)t + 1); v[t] = q; puppetEnd_ = std::max(puppetEnd_, t); }
        return puppetEnd_ > 0;
    }
    template <class T> void Pose1(T c, const Pose& q) { const float u = 32768.f / 3.14159265f; c.SetLocation(q.l); c.SetRotation(Rotator{ (int)(q.p * u), (int)(q.y * u), (int)(q.r * u) }); c.SetVelocity(q.v); c.SetAngularVelocity(q.w, false); }
    void Goal() {
        ServerWrapper g = gameWrapper->GetCurrentGameState(); auto cast = Cast(); if (g.IsNull() || scorer_ >= (int)cast.size()) return; auto b = g.GetBall(); auto pri = cast[scorer_].GetPRI(); if (b.IsNull() || pri.IsNull()) return;
        Vector at = b.GetLocation(); auto goals = g.GetGoals(); int best = -1; float d = 1e9f; for (int i = 0; i < goals.Count(); ++i) { auto q = goals.Get(i); if (q.IsNull()) continue; const Vector l = g.GetGoalLocation(i); const float k = std::fabs(l.Y - at.Y); if (k < d) { d = k; best = i; } }
        if (best >= 0) { auto q = goals.Get(best); b.Explode(q, at, pri); }
    }
    void PuppetInput(CarWrapper c, ControllerInput* in) {
        size_t n = 0; while (n < cast_.size() && cast_[n] != c.memory_address) ++n; if (n == cast_.size()) return; *in = ControllerInput{};
        if (n == 0) { if (++puppetTick_ > puppetEnd_) { puppetOn_ = false; Speed(1.f); Finish("done"); return; }
            if (goalTick_ && puppetTick_ == goalTick_) Goal();
            if (!puppet_.empty() && puppetTick_ < freeBall_ && puppetTick_ < (int)puppet_[0].size() && puppet_[0][puppetTick_].on) { ServerWrapper g = gameWrapper->GetCurrentGameState(); if (!g.IsNull()) { auto b = g.GetBall(); if (!b.IsNull()) Pose1(b, puppet_[0][puppetTick_]); } } }
        if (n + 1 >= puppet_.size() || puppetTick_ >= (int)puppet_[n + 1].size()) return; const Pose& q = puppet_[n + 1][puppetTick_]; if (!q.on) return;
        Pose1(c, q); *in = q.in; auto b = c.GetBoostComponent(); if (!b.IsNull()) b.SetBoostAmount(1.f);
    }
    std::vector<CarWrapper> Cast() { // local car first, then the others in spawn order
        std::vector<CarWrapper> r; ServerWrapper g = gameWrapper->GetCurrentGameState(); CarWrapper me = gameWrapper->GetLocalCar(); if (g.IsNull() || me.IsNull()) return r;
        r.push_back(me); auto cars = g.GetCars(); for (int i = 0; i < cars.Count(); ++i) { auto c = cars.Get(i); if (!c.IsNull() && c.memory_address != me.memory_address) r.push_back(c); }
        return r;
    }
    bool LoadScene(const std::filesystem::path& p) {
        std::ifstream f(p); if (!f) return false; actors_.clear(); ballSet_ = false; std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue; std::istringstream s(line); std::string k; s >> k;
            if (k == "ball") { s >> bLoc_.X >> bLoc_.Y >> bLoc_.Z >> bVel_.X >> bVel_.Y >> bVel_.Z; ballSet_ = true; continue; }
            if (k == "actor") { actors_.emplace_back(); continue; }
            if (actors_.empty()) return false; auto& a = actors_.back();
            if (k == "start") { s >> a.loc.X >> a.loc.Y >> a.loc.Z >> a.vel.X >> a.vel.Y >> a.vel.Z >> a.yaw >> a.boost; s >> a.pitch >> a.roll; continue; } // pitch/roll: walls and ceiling
            Step t; if (k == "to" || k == "chase") { t.kind = k[0]; s >> t.x >> t.y >> t.thr >> t.boost >> t.dist; int m = 0; if (s >> m) t.max = m; }
            else if (k == "dodge") t.kind = 'd';
            else { int j = 0, b = 0, h = 0; auto& r = t.row; r.ticks = std::stoi(k); s >> r.in.Throttle >> r.in.Steer >> r.in.Pitch >> r.in.Yaw >> r.in.Roll >> j >> b >> h;
                r.in.DodgeForward = -r.in.Pitch; r.in.DodgeStrafe = std::fabs(r.in.Yaw) > std::fabs(r.in.Roll) ? r.in.Yaw : r.in.Roll; r.in.Jump = j; r.in.ActivateBoost = b; r.in.HoldingBoost = b; r.in.Handbrake = h; }
            a.steps.push_back(t);
        }
        return !actors_.empty();
    }
    void PutCar(CarWrapper c, const Actor& a) {
        c.SetLocation(a.loc); c.SetRotation(Rotator{ (int)(a.pitch * 32768.f / 180.f), (int)(a.yaw * 32768.f / 180.f), (int)(a.roll * 32768.f / 180.f) }); c.SetVelocity(Vector{ 0,0,0 }); c.SetAngularVelocity(Vector{ 0,0,0 }, false);
        auto b = c.GetBoostComponent(); if (!b.IsNull()) b.SetBoostAmount(a.boost);
    }
    void PutBall(bool go) { ServerWrapper g = gameWrapper->GetCurrentGameState(); if (g.IsNull() || !ballSet_) return; auto b = g.GetBall(); if (b.IsNull()) return;
        b.SetLocation(bLoc_); b.SetVelocity(go ? bVel_ : Vector{ 0,0,0 }); b.SetAngularVelocity(Vector{ 0,0,0 }, false); }
    void SceneInput(CarWrapper c, ControllerInput* in) {
        ++driven_[c.memory_address]; if (!scene_) return;
        size_t n = 0; while (n < actors_.size() && actors_[n].car != c.memory_address) ++n; if (n == actors_.size()) return;
        Actor& a = actors_[n]; *in = ControllerInput{};
        if (n == 0) { ++sceneTick_; if (a.settle > 1) PutBall(false); else if (a.settle == 1) PutBall(true); }
        if (a.settle > 0) { if (a.pitch || a.roll) PutCar(c, a); if (--a.settle == 0) c.SetVelocity(a.vel); return; }
        const Vector l = c.GetLocation();
        ServerWrapper g = gameWrapper->GetCurrentGameState(); auto ball = g.GetBall(); const Vector bl = ball.IsNull() ? Vector{ 0,0,93 } : ball.GetLocation();
        while (a.i < a.steps.size()) { // steps that end on a condition
            auto& t = a.steps[a.i]; bool over = false;
            if (t.kind == 'r') { const int k = t.row.ticks, w = c.GetNumWheelContacts();
                over = k > 0 ? a.in >= k : a.in > 0 && ((k <= -2000 ? (!c.GetbOnGround() && !c.GetbDoubleJumped() && !c.GetbJumped()) : k <= -1000 ? w == 0 : w > 0) || a.in >= (k <= -2000 ? -k - 2000 : k <= -1000 ? -k - 1000 : -k)); }
            else if (t.kind == 'd') over = a.in >= 60 || (a.in > 24 && c.GetNumWheelContacts() > 2);
            else { const float x = t.kind == 'c' ? bl.X + t.x : t.x, y = t.kind == 'c' ? bl.Y + t.y : t.y; over = std::hypot(x - l.X, y - l.Y) < t.dist || a.in >= t.max; }
            if (!over) break; ++a.i; a.in = 0;
        }
        if (a.i >= a.steps.size()) return;
        auto& t = a.steps[a.i]; const float yaw = c.GetRotation().Yaw * 3.14159265f / 32768.f;
        auto aim = [&](float x, float y) { float d = std::atan2(y - l.Y, x - l.X) - yaw; while (d > 3.14159265f) d -= 6.2831853f; while (d < -3.14159265f) d += 6.2831853f; return d; };
        if (t.kind == 'r') *in = t.row.in;
        else if (t.kind == 'd') { if (a.in == 0) t.yaw = aim(bl.X, bl.Y); in->Throttle = 1; in->Jump = a.in < 5 || (a.in >= 8 && a.in < 12);
            if (a.in >= 7 && a.in < 14) { in->Pitch = -std::cos(t.yaw); in->Yaw = std::sin(t.yaw); in->DodgeForward = std::cos(t.yaw); in->DodgeStrafe = std::sin(t.yaw); } }
        else { const float d = aim(t.kind == 'c' ? bl.X + t.x : t.x, t.kind == 'c' ? bl.Y + t.y : t.y); const Vector w = c.GetAngularVelocity();
            in->Throttle = t.thr; in->Steer = std::clamp(d * 3.5f - w.Z * 0.12f, -1.f, 1.f); in->Yaw = in->Steer; const bool b = t.boost && std::fabs(d) < 0.5f; in->ActivateBoost = b; in->HoldingBoost = b; in->Handbrake = std::fabs(d) > 1.6f; }
        ++a.in;
    }
    void SceneLog() { // once per game tick of the local car
        if (!out_.is_open()) return; auto cast = Cast(); ServerWrapper g = gameWrapper->GetCurrentGameState(); auto b = g.GetBall();
        auto put = [&](int id, const Vector& l, const Vector& v, const Rotator& r, int w) { out_ << sceneTick_ << ',' << id << ',' << l.X << ',' << l.Y << ',' << l.Z << ',' << v.X << ',' << v.Y << ',' << v.Z << ',' << r.Yaw * 180.0 / 32768 << ',' << w << ',' << r.Pitch * 180.0 / 32768 << ',' << r.Roll * 180.0 / 32768 << '\n'; };
        for (size_t i = 0; i < cast.size(); ++i) put((int)i, cast[i].GetLocation(), cast[i].GetVelocity(), cast[i].GetRotation(), cast[i].GetNumWheelContacts());
        if (!b.IsNull()) put(-1, b.GetLocation(), b.GetVelocity(), Rotator{ 0,0,0 }, 0);
        bool busy = false; for (auto& a : actors_) busy |= a.settle > 0 || a.i < a.steps.size();
        if (!busy) { scene_ = false; Speed(1.f); Finish("done"); }
    }
    BotLoadoutData Preset(int index, int team, std::string* name = nullptr) {
        BotLoadoutData d; auto save = gameWrapper->GetUserLoadoutSave(); auto items = gameWrapper->GetItemsWrapper(); if (!save || !items) return d;
        auto set = save.GetPreset(index); if (!set) return d; if (name) *name = set.GetName();
        auto both = set.GetLoadoutData(); LoadoutWrapper l = team ? both.orange : both.blue; if (!l) return d;
        auto slots = l.GetLoadout(); for (int i = 0; i < slots.Count(); ++i) if (int id = slots.Get(i); id > 0) d.products[i] = id;
        int slot = 0; for (const auto& id : l.GetOnlineLoadoutV2()) { const int at = slot++; if (!id.upper_bits && !id.lower_bits) continue;
            auto op = items.GetOnlineProduct(id); if (!op) continue; d.products[at] = op.GetProductID(); auto attrs = op.GetAttributes();
            for (int k = 0; k < attrs.Count(); ++k) { auto t = attrs.Get(k); if (!t) continue; const auto type = t.GetAttributeType(); using A = BotLoadoutData::Attribute;
                if (type == "ProductAttribute_Painted_TA") d.product_attributes[at].push_back({ A::Type::PAINT, ProductAttribute_PaintedWrapper(t.memory_address).GetPaintID() });
                else if (type == "ProductAttribute_SpecialEdition_TA") d.product_attributes[at].push_back({ A::Type::SPECIALEDITION, ProductAttribute_SpecialEditionWrapper(t.memory_address).GetEditionID() });
                else if (type == "ProductAttribute_TeamEdition_TA") d.product_attributes[at].push_back({ A::Type::ESPORTWHEEL, ProductAttribute_TeamEditionWrapper(t.memory_address).GetId() }); } }
        d.team = (unsigned char)team; d.team_color_id = l.GetPrimaryPaintColorId(); d.custom_color_id = l.GetAccentPaintColorId(); d.team_finish_id = l.GetPrimaryFinishId(); d.custom_finish_id = l.GetAccentFinishId();
        return d;
    }
    void ListPresets() {
        std::ofstream f(dir_ / "presets.txt"); auto save = gameWrapper->GetUserLoadoutSave(); if (!save) { f << "no save\n"; return; } auto items = gameWrapper->GetItemsWrapper(); auto all = save.GetPresets(); auto on = save.GetEquippedLoadout();
        for (int i = 0; i < all.Count(); ++i) { std::string n; f << i << (on && all.Get(i).memory_address == on.memory_address ? " *" : "  "); for (int team : { 0, 1 }) { auto d = Preset(i, team, &n); if (!team) f << n; f << " |";
            for (auto& [k, id] : d.products) { f << ' ' << k << ':' << id; if (k < 4) { auto p = items.GetProduct(id); if (!p.IsNull()) f << '=' << p.GetLabel().ToString(); } for (auto& a : d.product_attributes[k]) f << '/' << (int)a.type << '.' << a.value; }
            f << " col " << (int)d.team_color_id << ',' << (int)d.custom_color_id << ',' << d.team_finish_id << ',' << d.custom_finish_id; } f << '\n'; }
    }
    void Actors(std::istringstream& s) {
        std::string k; int preset = 0, team = 1; s >> k >> preset >> team; ServerWrapper g = gameWrapper->GetCurrentGameState(); if (g.IsNull() || !gameWrapper->IsInFreeplay()) { Status("error"); return; }
        if (k == "drop") { auto c = Cast(); for (size_t i = 1; i < c.size(); ++i) { auto ai = c[i].GetAIController(); if (!ai.IsNull()) g.RemovePlayer(ai); else c[i].Destroy(); } Status("done"); return; }
        auto d = Preset(preset, team); const int body = d.products.count(0) ? d.products[0] : 23; std::vector<uintptr_t> old; for (auto& c : Cast()) old.push_back(c.memory_address); g.SpawnBot(body, "Bot");
        for (auto& c : Cast()) if (std::find(old.begin(), old.end(), c.memory_address) == old.end()) { Dress(c, d); Status("done " + std::to_string(old.size() + 1)); return; } // never dress a car that is being removed
        Status("no car yet");
    }
    static bool Guarded(TTLab* t, std::istringstream* s) { __try { t->Actors(*s); return true; } __except (1) { return false; } }
    void Dress(CarWrapper c, BotLoadoutData& d) { auto pri = c.GetPRI(); if (pri.IsNull()) return; gameWrapper->SetBotLoadout(pri, d); auto t = c.GetNameplateMeshComponent(); if (!t.IsNull()) t.SetHiddenGame(1); }
    // fix: camera at a,b,c. rel: at target + a,b,c. orbit: radius a, height b, c deg/s. chase: a behind, b above, c to the side of the way the car moves.
    // between: like chase but behind the target looking at the ball. target: car number, or -1 for the ball.
    std::string shot_ = "off"; int shotOf_ = 0; float sa_ = 0, sb_ = 0, sc_ = 0; Vector dir_v{ 0,1,0 };
    bool Target(int n, Vector& l, Vector& v) { if (n < 0) { ServerWrapper g = gameWrapper->GetCurrentGameState(); if (g.IsNull()) return false; auto b = g.GetBall(); if (b.IsNull()) return false; l = b.GetLocation(); v = b.GetVelocity(); return true; }
        auto c = Cast(); if (n >= (int)c.size()) return false; l = c[n].GetLocation(); v = c[n].GetVelocity(); return true; }
    void Shoot() {
        if (shot_ == "off" || !gameWrapper->IsInFreeplay()) return; Vector l, v; if (!Target(shotOf_, l, v)) return;
        const double n = Now(); const float dt = (float)std::min(0.1, n - camLast_); camLast_ = n; l.Z += caim_;
        const float a = csmooth_ > 0 && lookSet_ ? 1.f - std::exp(-dt * csmooth_) : 1.f; if (lookSet_) look_ = look_ + v * (dt * std::max(0.02f, speedWant_)); // carried along: no lag at speed
        look_ = look_ + (l - look_) * a;
        Vector way = v; way.Z = 0; if (shot_ == "between") { Vector b, w; if (Target(-1, b, w)) { way = b - l; way.Z = 0; } }
        const float m = std::hypot(way.X, way.Y); if (m > 150.f) { const float k = lookSet_ ? 1.f - std::exp(-dt * (shot_ == "between" ? 9.f : 5.f)) : 1.f; dir_v = dir_v + (way * (1.f / m) - dir_v) * k; } lookSet_ = true;
        { auto c = Cast(); for (size_t i = 1; i < c.size(); ++i) { auto t = c[i].GetNameplateMeshComponent(); if (!t.IsNull()) c[i].DetachPrimitiveComponent(t); } }
        const float dm = std::max(0.01f, std::hypot(dir_v.X, dir_v.Y)); const Vector f{ dir_v.X / dm, dir_v.Y / dm, 0 };
        Vector at{ sa_, sb_, sc_ }, to = look_;
        if (shot_ == "rel") at = look_ + at;
        else if (shot_ == "orbit") { const float t = (sb0_ + sc_ * (float)(n - camStart_)) * 3.14159265f / 180.f; at = look_ + Vector{ sa_ * std::cos(t), sa_ * std::sin(t), sb_ }; }
        else if (shot_ == "chase" || shot_ == "between") { at = look_ + f * -sa_ + Vector{ -f.Y * sc_, f.X * sc_, sb_ }; if (shot_ == "chase") to = look_ + f * 300.f; else { Vector b, w; Target(-1, b, w); const Vector q = b - look_; const float r = std::sqrt(q.X * q.X + q.Y * q.Y + q.Z * q.Z); to = look_ + q * (std::min(0.45f * r, 700.f) / std::max(r, 1.f)); /* stay on the car, lean towards the ball */ } }
        at.Z = std::max(at.Z, 8.f); SetView(at, to);
    }
    float sb0_ = 0;
    void SetView(const Vector& at, const Vector& to) {
        CameraWrapper k = gameWrapper->GetCamera(); if (k.IsNull()) return; const Vector d = to - at; const float u = 32768.f / 3.14159265f;
        const POV pov{ at, Rotator{ (int)(std::atan2(d.Z, std::hypot(d.X, d.Y)) * u), (int)(std::atan2(d.Y, d.X) * u), 0 }, cfov_ };
        const uintptr_t m = k.memory_address; if (!camOff_) { camOff_ = Off(m, "CameraCache"); viewOff_ = Off(m, "ViewTarget"); }
        k.SetPOV(pov); if (camOff_) Poke(m + camOff_ + 4, &pov, sizeof pov); if (viewOff_) Poke(m + viewOff_ + 16, &pov, sizeof pov);
    }
    void CarCmd(std::istringstream& s) {
        std::string k; int n = 0; s >> k >> n; std::ostringstream o;
        ServerWrapper g = gameWrapper->GetCurrentGameState(); CarWrapper me = gameWrapper->GetLocalCar();
        if (g.IsNull() || me.IsNull() || !gameWrapper->IsInFreeplay()) { Status("error"); return; }
        if (k == "drop") { // remove every player but the local one
            const auto keep = me.GetPRI().memory_address; auto pris = g.GetPRIs();
            for (int i = pris.Count() - 1; i >= 0; --i) { auto p = pris.Get(i); if (p.IsNull() || p.memory_address == keep) continue;
                const uintptr_t owner = At<uintptr_t>(p.memory_address + Off(p.memory_address, "Owner")); o << " owner=" << Name(At<uintptr_t>(owner + 0x50));
                if (n == 0) g.RemovePRI(PriWrapper(p.memory_address)); else g.RemovePlayer(ControllerWrapper(owner)); } }
        if (k == "spawn") g.SpawnCar(n ? n : me.GetLoadoutBody(), "Demo");
        else if (k == "bot") g.SpawnBot(n ? n : me.GetLoadoutBody(), "Demo");
        auto cars = g.GetCars();
        o << "cars=" << cars.Count();
        for (int i = 0; i < cars.Count(); ++i) {
            CarWrapper c = cars.Get(i); if (c.IsNull()) continue;
            const bool mine = c.memory_address == me.memory_address;
            auto l = c.GetLocation(); auto pri = c.GetPRI();
            o << " [" << (mine ? "me" : "other") << " body=" << c.GetLoadoutBody() << " pos=" << l.X << '/' << l.Y << '/' << l.Z << " pri=" << (pri.IsNull() ? 0 : 1) << " loadout=" << c.GetbLoadoutSet() << "]";
            if (mine) continue;
            if (k == "dress") {
                auto p = me.GetPRI();
                if (n == 1) c.HandleLoadoutSelected(p);
                if (n == 2) { c.SetPRI(p); c.HandleLoadoutSelected(p); }
                if (n == 3) c.UpdateTeamLoadout();
                if (n == 4) c.InitTeamPaint();
                if (n == 5) { c.SetbLoadoutSet(0); c.HandleLoadoutSelected(pri); }
                if (n == 6) { c.SetbLoadoutSet(0); c.HandleLoadoutSelected(p); }
                if (n == 7) { c.SetbLoadoutSet(0); c.SetPRI(p); c.OnPRIChanged(); }
                if (n == 8) { pri.SetbLoadoutSet(0); pri.OnLoadoutsSetInternal(); pri.OnLoadoutsSet2(); pri.UpdateFromLoadout(); }
                if (n == 11) c.SetPRI(PriWrapper(0));
                if (n == 12) { auto t = c.GetNameplateMeshComponent(); if (!t.IsNull()) t.SetHiddenGame(1); }
                if (n == 13) { auto t = c.GetNameplateMeshComponent(); if (!t.IsNull()) c.DetachPrimitiveComponent(t); }
                if (n == 14) { c.SetbLoadoutSet(0); c.SetPRI(p); c.HandleLoadoutSelected(p); c.SetPRI(PriWrapper(0)); }
                if (n == 15) { c.SetbLoadoutSet(0); c.SetPRI(p); c.UpdateTeamLoadout(); c.SetPRI(PriWrapper(0)); }
                if (n == 16) { c.SetbLoadoutSet(0); c.SetPRI(p); c.OnPRIChanged(); c.SetPRI(PriWrapper(0)); c.OnPRIChanged(); }
                if (n == 9) c.RespawnInPlace();
                if (n == 10) { c.SetbLoadoutSet(0); c.UpdateTeamLoadout(); }
            }
            if (k == "nobot") { auto ai = c.GetAIController(); auto me_pri = me.GetPRI(); o << " ai=" << !ai.IsNull(); if (!ai.IsNull()) { g.RemovePlayer(ai); } if (n == 1 && !pri.IsNull()) g.RemovePRI(pri); me_pri.SetCar(me); }
            if (k == "nocol") { c.SetCollisionType(1); c.SetbCollideActors(0); c.SetbBlockActors(0); auto m = c.GetCollisionComponent(); m.SetBlockRigidBody2(0); m.SetNotifyRigidBodyCollision(0); }
            if (k == "remove") c.Destroy();
            if (k == "side") { auto m = me.GetLocation(); m.X += 260; c.SetLocation(m); c.SetRotation(me.GetRotation()); c.SetVelocity(Vector{ 0, 0, 0 }); }
        }
        Status(o.str());
    }
    struct Held { uintptr_t at; unsigned mask, old; int val; double end; }; std::vector<Held> held_;
    void Hold() { for (Held& h : held_) { unsigned w = At<unsigned>(h.at); w = (w & ~h.mask) | (Now() > h.end ? h.old : h.val ? h.mask : 0u); __try { *(unsigned*)h.at = w; } __except (1) {} }
        Drop(); }
    void Drop() { std::erase_if(held_, [](const Held& h) { return Now() > h.end; }); }
    void Poll() {
        Hold();
        double n = Now(); if (n < nextPoll_) return; nextPoll_ = n + 0.05;
        auto p = dir_ / "in.txt"; std::error_code ec;
        if (!std::filesystem::exists(p, ec)) return;
        std::vector<std::string> lines; { std::ifstream f(p); std::string l; while (std::getline(f, l)) lines.push_back(l); }
        std::filesystem::remove(p, ec);
        for (auto& l : lines) {
            std::istringstream s(l); std::string v; s >> v;
            if (v == "freeplay") {
                std::string m = "Stadium_P"; s >> m; // optional arena
                if (!gameWrapper->IsInOnlineGame() && std::all_of(m.begin(), m.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; })) gameWrapper->ExecuteUnrealCommand("start " + m + "?Game=TAGame.GameInfo_Tutorial_TA?Freeplay?");
            } else if (v == "tt") {
                std::string r; std::getline(s, r); r.erase(0, r.find_first_not_of(' '));
                if (r.rfind("tt_", 0) == 0 || r.rfind("bind ", 0) == 0 || r.rfind("unbind ", 0) == 0 || r == "writeconfig") cvarManager->executeCommand(r, false);
            } else if (v == "match") { // match: an offline match, to test what must not work there
                if (!gameWrapper->IsInOnlineGame()) gameWrapper->ExecuteUnrealCommand("start Stadium_P?Game=TAGame.GameInfo_Soccar_TA?Offline?");
            } else if (v == "menu") { cvarManager->executeCommand("togglemenu titantrainer", false); // as F2 does, wherever we are
            } else if (v == "where") { std::ostringstream o; o << "game=" << gameWrapper->IsInGame() << " online=" << gameWrapper->IsInOnlineGame() << " freeplay=" << gameWrapper->IsInFreeplay() << " training=" << gameWrapper->IsInCustomTraining() << " replay=" << gameWrapper->IsInReplay() << " speed=" << cvarManager->getCvar("sv_soccar_gamespeed").getFloatValue(); Status(o.str());
            } else if (v == "goals") { // goals <0|1>: goal scoring in Free Play, until the next arena
                int on = 0; s >> on; if (ServerWrapper g = gameWrapper->GetCurrentGameState(); gameWrapper->IsInFreeplay() && !g.IsNull()) { if (on) g.EnableGoalReset(); else g.DisableGoalReset(); }
            } else if (v == "bakkesbind") { // bakkesbind <key> [command]: without a command, removes it
                std::string k, r; s >> k; std::getline(s, r); r.erase(0, r.find_first_not_of(' '));
                r.empty() ? cvarManager->removeBind(k) : cvarManager->setBind(k, r);
                cvarManager->executeCommand("writeconfig", false);
            } else if (v == "func") { // func <address> <name>: parameters of one of an object's functions, then logs its calls in calls.txt (functions of PlayerController_TA)
                uintptr_t o; std::string n; s >> std::hex >> o >> std::dec >> n; std::ofstream f(dir_ / "func.txt");
                for (uintptr_t c = At<uintptr_t>(o + 0x50); c > 0x10000; c = At<uintptr_t>(c + 0x80)) for (uintptr_t m = At<uintptr_t>(c + 0x88); m > 0x10000; m = At<uintptr_t>(m + 0x60)) if (Name(m) == n) {
                    f << Name(c) << '.' << n << '\n';
                    for (uintptr_t q = At<uintptr_t>(m + 0x88); q > 0x10000; q = At<uintptr_t>(q + 0x60)) f << "  " << Name(At<uintptr_t>(q + 0x50)) << ' ' << Name(q) << " @" << std::hex << At<int>(q + 0x98) << std::dec << '\n';
                }
                gameWrapper->HookEventWithCaller<ActorWrapper>("Function TAGame.PlayerController_TA." + n, [this, n](ActorWrapper, void* p, std::string) {
                    std::ofstream l(dir_ / "calls.txt", std::ios::app); l << n << std::hex; for (int i = 0; p && i < 4; ++i) l << ' ' << At<unsigned>((uintptr_t)p + 4 * i); l << std::dec;
                    const int k = p ? At<int>((uintptr_t)p) : 0; if (k > 0 && k < 3000000) l << " '" << gameWrapper->GetFNameByIndex(k) << "'"; l << '\n'; });
                Status("done");
            } else if (v == "binds") { // the game's own keys, read only
                std::ofstream o(dir_ / "binds.txt"); SettingsWrapper st = gameWrapper->GetSettings();
                for (auto& [k, act] : st.GetAllPCBindings()) o << "pc " << k << ' ' << act << '\n';
                for (auto& [k, act] : st.GetAllGamepadBindings()) o << "pad " << k << ' ' << act << '\n';
            } else if (v == "padroll") { s >> padRoll_; // 1: what the game sends when powerslide and free air roll share a button
            } else if (v == "rawin") { std::ofstream o(dir_ / "rawin.txt"); auto& r = raw_; // what the game made of the real controller, last tick
                o << r.Throttle << ' ' << r.Steer << ' ' << r.Pitch << ' ' << r.Yaw << ' ' << r.Roll << ' ' << r.DodgeForward << ' ' << r.DodgeStrafe << ' ' << r.Handbrake << ' ' << r.Jump << '\n';
            } else if (v == "video") { // the graphics settings in use, read only
                std::ofstream o(dir_ / "video.txt"); auto x = gameWrapper->GetSettings().GetVideoSettings();
                o << "Vsync " << x.bVsync << "\nWeatherFX " << x.bShowWeatherFX << "\nLightShafts " << x.bShowLightShafts << "\nTranslucentArena " << x.bTranslucentArenaShaders << "\nLensFlares " << x.bShowLensFlares << "\nUncapped " << x.bUncappedFramerate << "\nWindowMode " << x.WindowMode << "\nResolution " << x.Resolution << "\nMaxFPS " << x.MaxFPS << '\n';
                for (auto& [k, val] : x.VideoOptions) o << k << ' ' << val << '\n';
            } else if (v == "ue") { // a command for the engine, offline only
                std::string rest; std::getline(s, rest); while (!rest.empty() && (rest[0] == ' ')) rest.erase(0, 1);
                if (!gameWrapper->IsInOnlineGame()) gameWrapper->ExecuteUnrealCommand(rest);
            } else if (v == "state") {
                std::ostringstream o; o << "freeplay=" << gameWrapper->IsInFreeplay() << " online=" << gameWrapper->IsInOnlineGame()
                    << " paused=" << gameWrapper->IsPaused() << " cursor=" << gameWrapper->IsCursorVisible() << " map=" << gameWrapper->GetCurrentMap();
                Status(o.str());
            } else if (v == "run" || v == "batch" || v == "watch" || v == "live") { live_ = v == "live"; liveSeq_ = 0; want_ = liveEnd_ = false; slowFrames_ = 0;
                if (!gameWrapper->IsInFreeplay()) { Status("error not in freeplay"); continue; }
                std::string a, b; float sp = 1.f; s >> a >> b >> sp; std::string opt; s >> opt; strict_ = opt == "strict"; bool play = v != "watch";
                if (play && !LoadScript(dir_ / a)) { Status("error script"); continue; }
                out_.close(); out_.clear(); out_.open(dir_ / (play ? b : a));
                out_ << "trial,tick,time,x,y,z,vx,vy,vz,pitch,yaw,roll,wx,wy,wz,contacts,onground,jumped,djumped,dodging,thr,steer,ip,iy,ir,jump,boost,hb,boostamt\n";
                row_ = 0; inRow_ = 0; tick_ = 0; settle_ = play && hasStart_ ? Settle() : 0;
                playing_ = play; logging_ = true; maxTicks_ = v == "watch" ? std::stoi(b) : 1 << 30;
                if (playing_ && hasStart_) Place();
                if (v == "batch") Speed(std::clamp(sp, 0.1f, 10.f));
                Status("running");
            } else if (v == "fps") { double n = 0; s >> n; minFrame_ = n > 0 ? 1.0 / n : 0; // cap, to test other screens
            } else if (v == "who") { // who drives what, even when the player has lost their car
                std::ostringstream o; ServerWrapper g = gameWrapper->GetCurrentGameState(); auto pc = gameWrapper->GetPlayerController();
                CarWrapper me = gameWrapper->GetLocalCar(); o << std::hex << "local=" << (me.IsNull() ? 0 : me.memory_address);
                if (!pc.IsNull()) { auto c = pc.GetCar(); auto p = pc.GetPRI(); o << " pc.car=" << (c.IsNull() ? 0 : c.memory_address);
                    if (!p.IsNull()) { auto q = p.GetCar(); o << " pri=" << p.memory_address << " pri.car=" << (q.IsNull() ? 0 : q.memory_address); } }
                if (!g.IsNull()) { auto cars = g.GetCars(); for (int i = 0; i < cars.Count(); ++i) { auto c = cars.Get(i); if (c.IsNull()) continue; auto p = c.GetPRI(); auto l = c.GetLocation();
                    o << " [" << c.memory_address << " pri=" << (p.IsNull() ? 0 : p.memory_address) << std::dec << " at " << (int)l.X << '/' << (int)l.Y << '/' << (int)l.Z << std::hex << "]"; }
                    o << std::dec << " pris=" << g.GetPRIs().Count(); if (auto b = g.GetBall(); !b.IsNull()) { auto l = b.GetLocation(); o << " ball=" << (int)l.X << '/' << (int)l.Y << '/' << (int)l.Z; } }
                Status(o.str());
            } else if (v == "mat") { std::ofstream f(dir_ / "mat.txt"); CarWrapper me = gameWrapper->GetLocalCar();
                if (!me.IsNull()) { const uintptr_t a = me.memory_address; const int o = Off(a, "Components"); uintptr_t d = At<uintptr_t>(a + o); int n = At<int>(a + o + 8); f << "components " << n << '\n';
                    for (int i = 0; i < n && i < 200; ++i) if (uintptr_t c = At<uintptr_t>(d + i * 8); c > 0x10000) DumpMesh(f, c); }
                Status("done");
            } else if (v == "mats") { std::ofstream f(dir_ / "mats.txt"); CarWrapper me = gameWrapper->GetLocalCar(); if (!me.IsNull()) {
                ListMats(f, me.memory_address);
                for (int i = 0; i < 1; ++i) { std::ofstream b(dir_ / "bools.txt"); const uintptr_t mesh = me.GetCollisionComponent().memory_address, m0 = At<uintptr_t>(At<uintptr_t>(mesh + Off(mesh, "Materials")) + 0); uintptr_t m = m0; for (int k = 0; k < 6 && Off(m, "Parent"); ++k) m = At<uintptr_t>(m + Off(m, "Parent"));
                    for (uintptr_t c = At<uintptr_t>(m + 0x50); c > 0x10000; c = At<uintptr_t>(c + 0x80)) for (uintptr_t q = At<uintptr_t>(c + 0x88); q > 0x10000; q = At<uintptr_t>(q + 0x60)) if (Name(At<uintptr_t>(q + 0x50)) == "BoolProperty") { b << Name(q) << std::hex << " off " << At<int>(q + 0x98) << " :"; for (int z = 0xA0; z < 0xE0; z += 8) b << ' ' << At<uintptr_t>(q + z); b << " val " << At<unsigned>(m + At<int>(q + 0x98)) << std::dec << '\n'; } } }
                Status("done");
            } else if (v == "ghostmat") { std::string w, k = "all"; s >> w >> k; GhostMat(w, k);
            } else if (v == "expr") { std::string w; s >> w; DumpExpr(w);
            } else if (v == "hold") { // hold <address> <offset> <mask> <0|1> <seconds>: keeps one bool property at a value, then puts it back
                uintptr_t o; unsigned off, m; int val; double sec; s >> std::hex >> o >> off >> m >> std::dec >> val >> sec; const uintptr_t at = o + off; std::erase_if(held_, [&](const Held& h) { return h.at == at && h.mask == m; }); held_.push_back({ at, m, At<unsigned>(at) & m, val, Now() + sec }); Status("holding");
            } else if (v == "classes") { std::ofstream f(dir_ / "classes.txt"); std::map<uintptr_t, std::pair<int, uintptr_t>> h; auto pc = gameWrapper->GetPlayerController(); const uintptr_t g = GObjects(pc.memory_address), d = At<uintptr_t>(g); const int n = At<int>(g + 8);
                for (int i = 0; i < n; ++i) if (const uintptr_t o = At<uintptr_t>(d + 8ull * i)) { auto& e = h[At<uintptr_t>(o + 0x50)]; ++e.first; e.second = o; }
                for (auto& [c, e] : h) { f << Name(c) << ' ' << e.first << ' ' << std::hex << e.second << std::dec << " :"; for (uintptr_t q = At<uintptr_t>(c + 0x80); q > 0x10000; q = At<uintptr_t>(q + 0x80)) f << ' ' << Name(q); f << '\n'; } Status("done");
            } else if (v == "dump") { uintptr_t o; s >> std::hex >> o >> std::dec; std::ofstream f(dir_ / "dump.txt"); // every property of one object, raw
                for (uintptr_t c = At<uintptr_t>(o + 0x50); c > 0x10000; c = At<uintptr_t>(c + 0x80)) { f << "class " << Name(c) << '\n'; for (uintptr_t m = At<uintptr_t>(c + 0x88); m > 0x10000; m = At<uintptr_t>(m + 0x60)) { const std::string t = Name(At<uintptr_t>(m + 0x50)); f << "  " << t << ' ' << Name(m);
                    if (t.find("Property") != std::string::npos) { const int off = At<int>(m + 0x98); f << " @" << std::hex << off << " = " << At<uintptr_t>(o + off) << ' ' << At<uintptr_t>(o + off + 8) << std::dec; if (t == "ObjectProperty" || t == "ClassProperty") f << " -> " << Name(At<uintptr_t>(o + off));
                        if (t == "NameProperty") f << " '" << gameWrapper->GetFNameByIndex(std::max(0, At<int>(o + off))) << "'"; if (t == "StrProperty") { const uintptr_t q = At<uintptr_t>(o + off); std::string u; for (int i = 0; q && i < 60; ++i) { wchar_t w = At<wchar_t>(q + 2 * i); if (!w) break; u += (char)w; } f << " \"" << u << '"'; } }
                    f << '\n'; } } Status("done");
            } else if (v == "stack") { std::ostringstream o; auto m = gameWrapper->GetMenuStack(); if (!m.IsNull()) { o << "top=" << m.GetTopMenu() << " all="; for (auto& n : m.GetMenuStack()) o << n << ','; } o << " ingame=" << gameWrapper->IsInGame() << " cursor=" << gameWrapper->IsCursorVisible(); Status(o.str());
            } else if (v == "peekf") { uintptr_t o; s >> std::hex >> o >> std::dec; std::ostringstream r; for (int i = 0; i < 4; ++i) r << At<float>(o + 4 * i) << ' '; Status(r.str());
            } else if (v == "pc") { std::ostringstream o; o << std::hex << gameWrapper->GetPlayerController().memory_address; Status(o.str());
            } else if (v == "blob") { // blob <file> <address>: raw memory of an object and of what it points to, two levels deep (read only)
                std::string n; uintptr_t root; s >> n >> std::hex >> root >> std::dec; std::ofstream f(dir_ / n, std::ios::binary); std::map<uintptr_t, int> seen;
                std::function<void(uintptr_t, uintptr_t, int)> go = [&](uintptr_t a, uintptr_t path, int depth) {
                    if (a < 0x10000 || (a & 7) || a > 0x7ff000000000 || seen[a]++) return; std::vector<uintptr_t> next;
                    for (int o = 0; o < (depth ? 0x3000 : 0x200); o += 0x200) { uintptr_t w[64]; if (!Peek(a + o, w, sizeof w)) break; f.write((char*)&path, 8); const uintptr_t at = o; f.write((char*)&at, 8); f.write((char*)w, sizeof w); if (o < 0x600) next.insert(next.end(), w, w + 64); }
                    if (depth < 2) for (size_t i = 0; i < next.size(); ++i) go(next[i], (path << 16) | (i * 8 + 1), depth + 1); };
                go(root, 0, 0); f.close(); Status("done");
            } else if (v == "cur") { uintptr_t o; s >> std::hex >> o >> std::dec; const uintptr_t w = At<uintptr_t>(o + 0x40); std::ostringstream r; r << std::hex << w << std::dec << ' ' << At<float>(w + 0x1228) / 20 << ' ' << At<float>(w + 0x122c) / 20 << " screen " << gameWrapper->GetScreenSize().X << ' ' << gameWrapper->GetScreenSize().Y; Status(r.str());
            } else if (v == "hide") { int h = 0; s >> h; auto me = gameWrapper->GetLocalCar(); if (!me.IsNull()) me.SetHidden2(h); Status("done");
            } else if (v == "insts") { std::string c; s >> c; Insts(c); Status("done");
            } else if (v == "pad") { s >> padSim_;
            } else if (v == "obj") { std::ofstream f(dir_ / "obj.txt"); CarWrapper me = gameWrapper->GetLocalCar();
                if (!me.IsNull()) { DumpObj(f, me.memory_address, "car"); DumpObj(f, me.GetCollisionComponent().memory_address, "collision"); }
                Status("done");
            } else if (v == "camhits") { std::ostringstream o; for (auto& [n, k] : camHits_) o << n << '=' << k << "; "; o << gameWrapper->GetCamera().GetCameraState() << std::hex << " cache " << camOff_ << " view " << viewOff_; Status(o.str());
            } else if (v == "cam") { s >> cam_; camStart_ = Now(); lookSet_ = false; caim_ = csmooth_ = 0;
                if (cam_ == "orbit") s >> cx_ >> cy_ >> cdeg_ >> cz_ >> cfov_ >> caim_; else s >> cx_ >> cy_ >> cz_ >> cfov_ >> caim_ >> csmooth_;
            } else if (v == "car") { CarCmd(s);
            } else if (v == "presets") { ListPresets(); Status("done");
            } else if (v == "ball") { ServerWrapper g = gameWrapper->GetCurrentGameState(); if (!g.IsNull() && gameWrapper->IsInFreeplay()) g.ResetBalls(); Status("done"); // a new ball after an explosion
            } else if (v == "actors") { if (!Guarded(this, &s)) Status("error actors");
            } else if (v == "wear") { int p = 0, t = 0; s >> p >> t; auto d = Preset(p, t); auto me = gameWrapper->GetLocalCar(); if (!me.IsNull() && gameWrapper->IsInFreeplay()) { auto pri = me.GetPRI(); gameWrapper->SetBotLoadout(pri, d); } Status("done");
            } else if (v == "driven") { std::ostringstream o; for (auto& [c, n] : driven_) o << std::hex << c << std::dec << '=' << n << ' '; driven_.clear(); Status(o.str());
            } else if (v == "shot") { s >> shot_ >> shotOf_ >> sa_ >> sb_ >> sc_ >> cfov_; caim_ = csmooth_ = sb0_ = 0; s >> caim_ >> csmooth_ >> sb0_; cam_ = "off"; camStart_ = Now(); lookSet_ = false;
            } else if (v == "puppet") { std::string a, b; float sp = 1; s >> a >> b >> sp; auto cast = Cast();
                if (!gameWrapper->IsInFreeplay() || !LoadPuppet(dir_ / a) || cast.size() + 1 < puppet_.size()) { Status("error puppet cars=" + std::to_string(cast.size())); continue; }
                cast_.clear(); for (auto& c : cast) cast_.push_back(c.memory_address); logging_ = playing_ = scene_ = false; puppetTick_ = 0; puppetOn_ = true; if (sp != 1.f || speedWant_ != 1.f) Speed(sp); Status("running");
            } else if (v == "scene") { std::string a, b; float sp = 1; s >> a >> b >> sp; auto cast = Cast();
                if (!gameWrapper->IsInFreeplay() || !LoadScene(dir_ / a) || cast.size() < actors_.size()) { Status("error scene cars=" + std::to_string(cast.size())); continue; }
                out_.close(); out_.clear(); out_.open(dir_ / b); out_ << "tick,id,x,y,z,vx,vy,vz,yaw,wheels,pitch,roll\n"; logging_ = playing_ = false; sceneTick_ = 0;
                for (size_t i = 0; i < actors_.size(); ++i) { actors_[i].car = cast[i].memory_address; actors_[i].settle = 40; PutCar(cast[i], actors_[i]); } PutBall(false); scene_ = true; if (sp != 1.f || speedWant_ != 1.f) Speed(sp); Status("running");
            } else if (v == "frames") { std::string a; double sec = 1; std::string who; s >> a >> sec >> who; framesOther_ = who == "other"; frames_.close(); frames_.clear(); frames_.open(dir_ / a); framesEnd_ = Now() + sec; Status("running");
            } else if (v == "speedmode") { s >> speedMode_;
            } else if (v == "stop") { scene_ = puppetOn_ = false; Finish("stopped"); }
        }
    }
    bool Air() const { return sPitch_ != 0 || sRoll_ != 0; }
    // Every trial first rests flat on the turf so no flip, spin or jump state leaks from the previous one.
    int Settle() const { return Air() ? 40 : 24; }
    void Place(bool air = false) {
        CarWrapper c = gameWrapper->GetLocalCar(); if (c.IsNull()) return;
        Vector at = sLoc_; if (Air() && !air) at.Z = 17.f;
        c.SetLocation(at); c.SetRotation(Rotator{ air ? (int)(sPitch_ * 32768.f / 180.f) : 0, (int)(sYaw_ * 32768.f / 180.f), air ? (int)(sRoll_ * 32768.f / 180.f) : 0 });
        c.SetVelocity(Vector{ 0,0,0 }); c.SetAngularVelocity(Vector{ 0,0,0 }, false);
        auto b = c.GetBoostComponent(); if (!b.IsNull()) b.SetBoostAmount(sBoost_);
    }
    int left_ = 0; bool ready_ = false, live_ = false; bool want_ = false, liveEnd_ = false; int slowFrames_ = 0; int liveSeq_ = 0, flipTick_ = 0, flips_ = 0; bool used_ = false;
    // live: the script ran out, so the game thread waits here (offline, no physics passes) until the planner answers with more rows
    bool Ask(CarWrapper c) {
        namespace fs = std::filesystem; std::error_code ec; const fs::path next = dir_ / ("next" + std::to_string(++liveSeq_) + ".txt");
        auto l = c.GetLocation(); auto v = c.GetVelocity(); auto r = c.GetRotation(); auto w = c.GetAngularVelocity(); if (l.Z < 1800.f) return false;
        { std::ofstream o(dir_ / "ask.tmp"); o << liveSeq_ << ' ' << tick_ << ' ' << l.X << ' ' << l.Y << ' ' << l.Z << ' ' << v.X << ' ' << v.Y << ' ' << v.Z << ' ' << r.Pitch * 180.0 / 32768 << ' ' << r.Yaw * 180.0 / 32768 << ' ' << r.Roll * 180.0 / 32768
            << ' ' << w.X << ' ' << w.Y << ' ' << w.Z << ' ' << c.GetNumWheelContacts() << ' ' << c.GetbOnGround() << ' ' << c.GetbDoubleJumped() << ' ' << c.IsDodging() << ' ' << flipTick_ << ' ' << flips_ << '\n'; }
        fs::rename(dir_ / "ask.tmp", dir_ / "ask.txt", ec);
        for (const double t0 = Now(); Now() - t0 < 15.0; std::this_thread::sleep_for(std::chrono::milliseconds(2))) if (fs::exists(next, ec)) {
            std::ifstream f(next); std::string line; script_.clear(); row_ = 0; inRow_ = 0;
            while (std::getline(f, line)) { std::istringstream s(line); Row q{}; int j = 0, b = 0, h = 0; if (!(s >> q.ticks >> q.in.Throttle >> q.in.Steer >> q.in.Pitch >> q.in.Yaw >> q.in.Roll >> j >> b >> h)) continue;
                q.in.DodgeForward = -q.in.Pitch; q.in.DodgeStrafe = std::fabs(q.in.Yaw) > std::fabs(q.in.Roll) ? q.in.Yaw : q.in.Roll; q.in.Jump = j; q.in.ActivateBoost = b; q.in.HoldingBoost = b; q.in.Handbrake = h; script_.push_back(q); }
            return !script_.empty();
        }
        return false;
    }
    // Same controller as the simulator's: nose along +y, raised when the car is low or falling, roof down.
    // in: Steer = lift per uu below the ceiling, Pitch = lift per uu/s of fall, Yaw = highest lift (deg), Roll = roof tilt (deg)
    ControllerInput Hang(CarWrapper c, const ControllerInput& k) {
        const float D = 3.14159265f / 180.f; auto l = c.GetLocation(); auto v = c.GetVelocity(); auto w = c.GetAngularVelocity(); auto R = c.GetRotation();
        const float e = std::clamp((2022.f - l.Z) * k.Steer - v.Z * k.Pitch, -8.f, k.Yaw), ce = cosf(e * D), se = sinf(e * D), ct = cosf(k.Roll * D), st = sinf(k.Roll * D);
        const float a = 3.14159265f / 32768.f, cp = cosf(R.Pitch * a), sp = sinf(R.Pitch * a), cy = cosf(R.Yaw * a), sy = sinf(R.Yaw * a), cr = cosf(R.Roll * a), sr = sinf(R.Roll * a);
        const Vector f{ cp * cy, cp * sy, sp }, r{ sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp }, u{ -(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp }, F{ 0, ce, se }, U{ st, se * ct, -ce * ct };
        auto cross = [](const Vector& p, const Vector& q) { return Vector{ p.Y * q.Z - p.Z * q.Y, p.Z * q.X - p.X * q.Z, p.X * q.Y - p.Y * q.X }; };
        const Vector E = cross(f, F) + cross(u, U), g{ 3.f * E.X - .55f * w.X, 3.f * E.Y - .55f * w.Y, 3.f * E.Z - .55f * w.Z };
        auto d = [&](const Vector& q, float s) { return std::clamp(s * (q.X * g.X + q.Y * g.Y + q.Z * g.Z), -1.f, 1.f); };
        ControllerInput o{}; o.Throttle = 1; o.Pitch = d(r, -1); o.Yaw = d(u, 1); o.Roll = d(f, -1); o.Handbrake = 1; o.ActivateBoost = o.HoldingBoost = k.ActivateBoost || e > 6.f; return o;
    }
    void OnInput(CarWrapper c, void* params) {
        if (params && gameWrapper->IsInFreeplay()) if (CarWrapper me = gameWrapper->GetLocalCar(); !me.IsNull() && me.memory_address == c.memory_address) raw_ = *reinterpret_cast<ControllerInput*>(params);
        if (params && puppetOn_ && gameWrapper->IsInFreeplay()) { PuppetInput(c, reinterpret_cast<ControllerInput*>(params)); return; }
        if (params && gameWrapper->IsInFreeplay()) { SceneInput(c, reinterpret_cast<ControllerInput*>(params)); if (scene_) { CarWrapper me = gameWrapper->GetLocalCar(); if (!me.IsNull() && me.memory_address == c.memory_address) SceneLog(); return; } }
        if (!logging_ || !params) return;
        CarWrapper me = gameWrapper->GetLocalCar();
        if (me.IsNull() || me.memory_address != c.memory_address) return;
        if (!gameWrapper->IsInFreeplay()) { Finish("left freeplay"); return; }
        auto* in = reinterpret_cast<ControllerInput*>(params);
        if (playing_) {
            if (settle_ > 0) { *in = ControllerInput{}; --settle_;
                if (Air() && (settle_ == 8 || settle_ == 4)) Place(true); // twice: contacts need a tick to clear
                if (settle_ == 0) { if (Air()) Place(true); c.SetVelocity(sVel_); } return; }
            if (tick_ == 0) { flips_ = 0; used_ = false; } if (c.GetbDoubleJumped() && !used_) { flipTick_ = tick_; ++flips_; } used_ = c.GetbDoubleJumped();
            if (live_ && row_ >= script_.size() && !liveEnd_) want_ = true; // answered between two frames, see Think
            if (row_ >= script_.size() && !want_) { *in = ControllerInput{}; EndTrial(); return; }
            // ticks < 0: hold until a wheel touches (max |ticks|); < -1000: until all wheels leave;
            // < -2000: until a dodge is available without jumping (flip refreshed, car not on 3+ wheels)
            // -3000 - (100 + deg): same, and roll <= deg; -3300 - (100 + deg): same, and roll >= deg (at most 60 ticks)
            // ticks <= -4000: air control along the ceiling until the flip is back, then (-ticks - 4000) more ticks (see Hang)
            if (row_ < script_.size() && script_[row_].ticks <= -4000) {
                const bool ok = !c.GetbOnGround() && !c.GetbDoubleJumped() && !c.GetbJumped(); if (inRow_ == 0) { left_ = 0; ready_ = false; }
                if (ok && !ready_) { ready_ = true; left_ = -script_[row_].ticks - 4000; }
                if (ready_ && left_ <= 0 && ok) { ++row_; inRow_ = 0; } else if ((ready_ && --left_ < -25) || inRow_ >= (live_ ? 60 : 230)) { row_ = script_.size(); }
                if (live_ && row_ >= script_.size()) want_ = true;
            }
            if (!want_) while (row_ < script_.size() && inRow_ > 0 && script_[row_].ticks < 0 && script_[row_].ticks > -4000) {
                int n = c.GetNumWheelContacts(), t = script_[row_].ticks;
                if (t <= -3000) {
                    const float roll = c.GetRotation().Roll * 180.f / 32768.f; const bool below = t > -3300; const float deg = float((below ? -t - 3000 : -t - 3300) - 100);
                    if ((!c.GetbOnGround() && !c.GetbDoubleJumped() && !c.GetbJumped() && (below ? roll <= deg : roll >= deg)) || inRow_ >= 60) { ++row_; inRow_ = 0; continue; }
                    break;
                }
                bool hit = t <= -2000 ? (!c.GetbOnGround() && !c.GetbDoubleJumped() && !c.GetbJumped()) : t <= -1000 ? n == 0 : n > 0;
                if (hit || inRow_ >= (t <= -2000 ? -t - 2000 : t <= -1000 ? -t - 1000 : -t)) { ++row_; inRow_ = 0; } else break;
            }
            if (want_) { *in = ControllerInput{}; in->Throttle = 1; in->Handbrake = 1; }
            else {
            if (row_ >= script_.size()) { *in = ControllerInput{}; EndTrial(); return; }
            *in = script_[row_].ticks <= -4000 ? Hang(c, script_[row_].in) : script_[row_].in; ++inRow_;
            if (script_[row_].ticks > 0 && inRow_ >= script_[row_].ticks) { ++row_; inRow_ = 0; }
            }
        }
        auto l = c.GetLocation(); auto v = c.GetVelocity(); auto r = c.GetRotation(); auto w = c.GetAngularVelocity();
        auto b = c.GetBoostComponent();
        out_ << trial_ << ',' << tick_ << ',' << Now() << ',' << l.X << ',' << l.Y << ',' << l.Z << ',' << v.X << ',' << v.Y << ',' << v.Z << ','
             << r.Pitch * 180.0 / 32768 << ',' << r.Yaw * 180.0 / 32768 << ',' << r.Roll * 180.0 / 32768 << ',' << w.X << ',' << w.Y << ',' << w.Z << ','
             << c.GetNumWheelContacts() << ',' << c.GetbOnGround() << ',' << c.GetbJumped() << ',' << c.GetbDoubleJumped() << ',' << c.IsDodging() << ','
             << in->Throttle << ',' << in->Steer << ',' << in->Pitch << ',' << in->Yaw << ',' << in->Roll << ',' << in->Jump << ',' << in->ActivateBoost << ',' << in->Handbrake << ','
             << (b.IsNull() ? 0.f : b.GetCurrentBoostAmount()) << '\n';
        if (playing_ && trials_.size() > 1 && sLoc_.Z > 1700.f && l.Z < 1800.f) { EndTrial(); return; } // ceiling searches: it fell off, next one
        if (strict_ && playing_ && tick_ > 40) { // chain searches: rolled over, or jumped instead of dashing
            const float roll = r.Roll * 180.f / 32768.f; jumps_ += c.GetbJumped() && !wasJumped_ && !c.GetbDoubleJumped(); wasJumped_ = c.GetbJumped();
            if (std::fabs(roll) > 100.f || jumps_ > 0) { EndTrial(); return; }
        } else { jumps_ = 0; wasJumped_ = c.GetbJumped(); }
        if (++tick_ >= maxTicks_) Finish("done");
    }
public:
    void onLoad() override {
        dir_ = gameWrapper->GetDataFolder() / "TitanTrainer" / "lab";
        std::filesystem::create_directories(dir_);
        gameWrapper->HookEvent("Function Engine.GameViewportClient.Tick", [this](std::string) { Think(); Limit(); Poll(); });
        for (const char* e : { "Function TAGame.Camera_TA.UpdateCamera", "Function TAGame.PlayerController_TA.PlayerTick" })
            gameWrapper->HookEventPost(e, [this](std::string n) { ++camHits_[n]; Film(); Shoot(); });
        // Which controller the game thinks each press comes from (pads.txt): only the player's own number drives the car.
        gameWrapper->HookEventWithCaller<CarWrapper>("Function TAGame.Car_TA.SetVehicleInput",
            [this](CarWrapper c, void* p, std::string) { OnInput(c, p); });
        gameWrapper->RegisterDrawable([this](CanvasWrapper) { LogFrame(); }); // after the world ticked: what is really shown
        gameWrapper->HookEventWithCaller<ActorWrapper>("Function TAGame.GameViewportClient_TA.HandleKeyPress", [this](ActorWrapper, void* p, std::string) {
            struct P { int controller; int key, number; unsigned char type; float amount; unsigned gamepad; }; auto* k = (P*)p; if (!k) return;
            if (padSim_ && !k->gamepad) { // numpad 8 2 4 6 5 0 1 play a controller's D-pad, A, B and R3: tests without a real one
                static const std::pair<const char*, const char*> map[] = { { "NumPadEight", "XboxTypeS_DPad_Up" }, { "NumPadTwo", "XboxTypeS_DPad_Down" }, { "NumPadFour", "XboxTypeS_DPad_Left" },
                    { "NumPadSix", "XboxTypeS_DPad_Right" }, { "NumPadFive", "XboxTypeS_A" }, { "NumPadZero", "XboxTypeS_B" }, { "NumPadOne", "XboxTypeS_RightThumbStick" } };
                for (auto& [from, to] : map) if (k->key == gameWrapper->GetFNameIndexByString(from)) { k->key = gameWrapper->GetFNameIndexByString(to); k->gamepad = 1; break; }
            }
            if (k->type == 0) std::ofstream(dir_ / "pads.txt", std::ios::app) << k->controller << ' ' << gameWrapper->GetFNameByIndex(k->key) << '\n';
            std::ofstream(dir_ / "keys.txt", std::ios::app) << gameWrapper->GetFNameByIndex(k->key) << " type " << (int)k->type << " amount " << k->amount << " pad " << k->gamepad << '\n'; });
        Status("loaded");
    }
    void onUnload() override { scene_ = puppetOn_ = false; }
};
BAKKESMOD_PLUGIN(TTLab, "TTLab (dev)", "0.1", PLUGINTYPE_FREEPLAY)
