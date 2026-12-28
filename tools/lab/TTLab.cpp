// TTLab - development-only test bench for TitanTrainer (never shipped in packages).
// Free Play only. Plays a per-tick input script through the real game physics and
// logs the resulting car state, so lessons and the plugin itself can be tested.
//
// Control: write lines to data/TitanTrainer/lab/in.txt
//   freeplay                 enter Free Play
//   tt <notifier args>       run a TitanTrainer console command (tt_*)
//   run <script> <out.csv>   play script (see LoadScript) and log every tick
//   batch <scripts> <out.csv> [speed]  many scripts separated by 'start' lines, one log (trial column)
//   watch <out.csv> <ticks>  log ticks without touching inputs
//   frames <out.csv> <sec>   log car and camera once per rendered frame (smoothness checks)
//   car spawn|bot|list|dress <n>|remove   experiments with a second car
//   stop
//   state                    write freeplay/online/pause state to status.txt
#include "bakkesmod/plugin/bakkesmodplugin.h"
#include "bakkesmod/wrappers/MenuStackWrapper.h"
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
        else { if (trials_.size() > 1) Speed(1.f); Finish("done"); }
    }
    void Status(const std::string& s) { std::ofstream(dir_ / "status.txt") << s << "\n"; }
    void Finish(const char* why) { playing_ = logging_ = false; if (out_.is_open()) out_.close(); Status(why); }

    double lastFrame_ = 0, minFrame_ = 0;
    // Unreal clamps the scaled frame delta to >= 0.5 ms, so uncapped FPS puts a floor under slow motion.
    void Limit() {
        if (speedWant_ < 0.95f) { double need = 0.00055 / std::max(speedWant_, 0.02f); while (Now() - lastFrame_ < need) {} }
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
    uintptr_t holdAt_ = 0; unsigned holdMask_ = 0, holdOld_ = 0; int holdVal_ = 0; double holdEnd_ = 0;
    void Hold() { if (!holdAt_) return; unsigned w = At<unsigned>(holdAt_); const bool over = Now() > holdEnd_; w = (w & ~holdMask_) | (over ? holdOld_ : holdVal_ ? holdMask_ : 0u);
        __try { *(unsigned*)holdAt_ = w; } __except (1) {} if (over) holdAt_ = 0; }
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
                if (!gameWrapper->IsInOnlineGame()) gameWrapper->ExecuteUnrealCommand("start Stadium_P?Game=TAGame.GameInfo_Tutorial_TA?Freeplay?");
            } else if (v == "tt") {
                std::string r; std::getline(s, r); r.erase(0, r.find_first_not_of(' '));
                if (r.rfind("tt_", 0) == 0) cvarManager->executeCommand(r, false);
            } else if (v == "state") {
                std::ostringstream o; o << "freeplay=" << gameWrapper->IsInFreeplay() << " online=" << gameWrapper->IsInOnlineGame()
                    << " paused=" << gameWrapper->IsPaused() << " cursor=" << gameWrapper->IsCursorVisible() << " map=" << gameWrapper->GetCurrentMap();
                Status(o.str());
            } else if (v == "run" || v == "batch" || v == "watch") {
                if (!gameWrapper->IsInFreeplay()) { Status("error not in freeplay"); continue; }
                std::string a, b; float sp = 1.f; s >> a >> b >> sp; bool play = v != "watch";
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
                uintptr_t o; unsigned off, m; int val; double sec; s >> std::hex >> o >> off >> m >> std::dec >> val >> sec; holdAt_ = o + off; holdMask_ = m; holdVal_ = val; holdOld_ = At<unsigned>(holdAt_) & m; holdEnd_ = Now() + sec; Status("holding");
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
            } else if (v == "car") { CarCmd(s);
            } else if (v == "frames") { std::string a; double sec = 1; std::string who; s >> a >> sec >> who; framesOther_ = who == "other"; frames_.close(); frames_.clear(); frames_.open(dir_ / a); framesEnd_ = Now() + sec; Status("running");
            } else if (v == "speedmode") { s >> speedMode_;
            } else if (v == "stop") Finish("stopped");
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
    void OnInput(CarWrapper c, void* params) {
        if (!logging_ || !params) return;
        CarWrapper me = gameWrapper->GetLocalCar();
        if (me.IsNull() || me.memory_address != c.memory_address) return;
        if (!gameWrapper->IsInFreeplay()) { Finish("left freeplay"); return; }
        auto* in = reinterpret_cast<ControllerInput*>(params);
        if (playing_) {
            if (settle_ > 0) { *in = ControllerInput{}; --settle_;
                if (Air() && (settle_ == 8 || settle_ == 4)) Place(true); // twice: contacts need a tick to clear
                if (settle_ == 0) { if (Air()) Place(true); c.SetVelocity(sVel_); } return; }
            if (row_ >= script_.size()) { *in = ControllerInput{}; EndTrial(); return; }
            // ticks < 0: hold until a wheel touches (max |ticks|); < -1000: until all wheels leave;
            // < -2000: until a dodge is available without jumping (flip refreshed, car not on 3+ wheels)
            while (row_ < script_.size() && inRow_ > 0 && script_[row_].ticks < 0) {
                int n = c.GetNumWheelContacts(), t = script_[row_].ticks;
                bool hit = t <= -2000 ? (!c.GetbOnGround() && !c.GetbDoubleJumped() && !c.GetbJumped()) : t <= -1000 ? n == 0 : n > 0;
                if (hit || inRow_ >= (t <= -2000 ? -t - 2000 : t <= -1000 ? -t - 1000 : -t)) { ++row_; inRow_ = 0; } else break;
            }
            if (row_ >= script_.size()) { *in = ControllerInput{}; EndTrial(); return; }
            *in = script_[row_].in; ++inRow_;
            if (script_[row_].ticks > 0 && inRow_ >= script_[row_].ticks) { ++row_; inRow_ = 0; }
        }
        auto l = c.GetLocation(); auto v = c.GetVelocity(); auto r = c.GetRotation(); auto w = c.GetAngularVelocity();
        auto b = c.GetBoostComponent();
        out_ << trial_ << ',' << tick_ << ',' << Now() << ',' << l.X << ',' << l.Y << ',' << l.Z << ',' << v.X << ',' << v.Y << ',' << v.Z << ','
             << r.Pitch * 180.0 / 32768 << ',' << r.Yaw * 180.0 / 32768 << ',' << r.Roll * 180.0 / 32768 << ',' << w.X << ',' << w.Y << ',' << w.Z << ','
             << c.GetNumWheelContacts() << ',' << c.GetbOnGround() << ',' << c.GetbJumped() << ',' << c.GetbDoubleJumped() << ',' << c.IsDodging() << ','
             << in->Throttle << ',' << in->Steer << ',' << in->Pitch << ',' << in->Yaw << ',' << in->Roll << ',' << in->Jump << ',' << in->ActivateBoost << ',' << in->Handbrake << ','
             << (b.IsNull() ? 0.f : b.GetCurrentBoostAmount()) << '\n';
        if (++tick_ >= maxTicks_) Finish("done");
    }
public:
    void onLoad() override {
        dir_ = gameWrapper->GetDataFolder() / "TitanTrainer" / "lab";
        std::filesystem::create_directories(dir_);
        gameWrapper->HookEvent("Function Engine.GameViewportClient.Tick", [this](std::string) { Limit(); Poll(); });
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
            std::ofstream(dir_ / "keys.txt", std::ios::app) << gameWrapper->GetFNameByIndex(k->key) << " type " << (int)k->type << " amount " << k->amount << " pad " << k->gamepad << '\n'; });
        Status("loaded");
    }
    void onUnload() override {}
};
BAKKESMOD_PLUGIN(TTLab, "TTLab (dev)", "0.1", PLUGINTYPE_FREEPLAY)
