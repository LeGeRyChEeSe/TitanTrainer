// The SDK has no access to materials, so the car's material list is found through Unreal's own reflection data
// and its paint replaced with the clear plastic every car uses for its lights. All reads are guarded and the
// layout is checked before anything is written.
#include <windows.h>

#include "GhostLook.h"
#include "Reflect.h"

#include <string>

using namespace Reflect;

namespace {

constexpr const char* kGlass = "MAT_PlasticLens_VertColor";

// The engine's list of all objects: the array in the exe's data whose entry number "index of known" is known.
uintptr_t FindObjectList(uintptr_t known) {
    const int index = At<int>(known + kIndex);
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const auto* section = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        if (!(section->Characteristics & IMAGE_SCN_MEM_WRITE)) continue;
        const uintptr_t from = base + section->VirtualAddress, to = from + section->Misc.VirtualSize;
        for (uintptr_t at = from; at + sizeof(Array) <= to; at += 8) {
            const Array a = At<Array>(at);
            if (index > 0 && a.count > index && a.max >= a.count && a.count < 5000000 && At<uintptr_t>(a.data + 8ull * index) == known) return at;
        }
    }
    return 0;
}

uintptr_t FindMaterial(GameWrapper& game, uintptr_t list, const std::string& name) {
    std::map<uintptr_t, bool> isMaterial; // by class: there are far fewer classes than objects
    const Array all = At<Array>(list);
    for (int i = 0; i < all.count; ++i) {
        const uintptr_t o = At<uintptr_t>(all.data + 8ull * i);
        if (!o) continue;
        const uintptr_t c = At<uintptr_t>(o + kClass);
        const auto [it, added] = isMaterial.try_emplace(c, false);
        if (added) it->second = IsNamed(game, c, "Material");
        if (it->second && IsNamed(game, o, name)) return o;
    }
    return 0;
}

bool failed = false;

} // namespace

void GhostLook::MakeGlass(GameWrapper& game, CarWrapper car) {
    if (failed) return;
    const uintptr_t mesh = car.GetCollisionComponent().memory_address;
    if (!mesh) return;
    if (!IsClass(game, mesh, "CarMeshComponent_TA")) return; // a new car only has a placeholder cylinder until its body is loaded
    const int offset = PropertyOffset(game, mesh, "Materials");
    if (!offset) { failed = true; return; }
    const Array slots = At<Array>(mesh + offset);
    if (slots.count < 1) return; // the look is still loading
    if (slots.count > 16) { failed = true; return; }

    bool changed = false;
    uintptr_t want = 0;
    for (int i = 0; i < slots.count; ++i) {
        // Follow the instances up to the real material. The chassis (lights, bumpers) keeps its own look.
        bool isGlass = false, chassis = false;
        uintptr_t m = At<uintptr_t>(slots.data + 8ull * i);
        if (!m) continue;
        for (int depth = 0; m && depth < 10; ++depth) {
            const int name = NameOf(m);
            const std::string text = name > 0 && name < 5000000 ? game.GetFNameByIndex(name) : "";
            if (text == kGlass) isGlass = true;
            else if (text.find("hassis") != std::string::npos) chassis = true;
            if (IsClass(game, m, "Material")) break;
            const int parent = PropertyOffset(game, m, "Parent");
            m = parent ? At<uintptr_t>(m + parent) : 0;
        }
        if (isGlass || chassis) continue;
        if (!want) {
            // Looked up again for every new car: the game may have unloaded it with the previous map.
            static uintptr_t list = 0;
            if (!list) list = FindObjectList(mesh);
            want = list ? FindMaterial(game, list, kGlass) : 0;
            if (!want) { failed = true; return; }
        }
        changed |= Poke(slots.data + 8ull * i, want);
    }
    if (changed) { car.SetHidden2(1); car.SetHidden2(0); } // makes the renderer pick up the new materials
}
