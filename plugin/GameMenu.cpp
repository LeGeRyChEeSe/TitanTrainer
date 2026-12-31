#include "GameMenu.h"
#include "Reflect.h"

#include "bakkesmod/wrappers/MenuStackWrapper.h"

#include <cmath>
#include <vector>

using namespace Reflect;

namespace {

// Address of a named property of an object, 0 if there is none.
uintptr_t Field(GameWrapper& game, uintptr_t object, const char* name) {
    if (!object) return 0;
    const int offset = PropertyOffset(game, object, name);
    return offset ? object + offset : 0;
}

// The object that owns the menu screens.
uintptr_t Shell(GameWrapper& game) {
    MenuStackWrapper stack = game.GetMenuStack();
    return stack.IsNull() ? 0 : At<uintptr_t>(Field(game, stack.memory_address, "Shell"));
}

// One line of the game's list of keys: an action, then the key at kBindKey.
constexpr int kBindSize = 0x2C, kBindKey = 8;
struct Taken { uintptr_t input; const char* list; uintptr_t data; int offset, name; };
std::vector<Taken> taken;

} // namespace

bool GameMenu::AtRoot(GameWrapper& game) {
    if (game.IsInGame() || game.IsInFreeplay() || game.IsInOnlineGame() || game.IsInReplay()) return false;
    MenuStackWrapper stack = game.GetMenuStack();
    if (stack.IsNull() || stack.GetTopMenu() != "RootMenuMovie") return false;
    // Dialogs and side panels add a scene to the same screen.
    const Array movies = At<Array>(Field(game, Shell(game), "Movies"));
    if (movies.count < 1) return false;
    const uintptr_t movie = At<uintptr_t>(movies.data), input = Field(game, movie, "InputScenes"), capture = Field(game, movie, "CaptureScenes");
    if (!input || !capture || At<Array>(input).count > 1 || At<Array>(capture).count) return false;
    // Pages that open over the list without being menus (news) switch some of its actions off.
    PlayerControllerWrapper pc = game.GetPlayerController();
    if (pc.IsNull()) return false;
    const uintptr_t disabled = Field(game, At<uintptr_t>(Field(game, pc.memory_address, "PlayerInput")), "DisabledActions");
    return disabled && At<Array>(disabled).count == 0;
}

bool GameMenu::Any(GameWrapper& game) {
    MenuStackWrapper stack = game.GetMenuStack();
    if (stack.IsNull()) return false;
    const std::string top = stack.GetTopMenu();
    return !top.empty() && top != "None";
}

// A menu only listens to the local player it belongs to: it is handed to the second one, who does not exist.
void GameMenu::Block(GameWrapper& game, bool blocked) {
    const Array movies = At<Array>(Field(game, Shell(game), "Movies"));
    if (movies.count < 1 || movies.count > 16) return;
    for (int i = 0; i < movies.count; ++i) {
        const uintptr_t owner = Field(game, At<uintptr_t>(movies.data + 8ull * i), "LocalPlayerOwnerIndex");
        if (owner && At<int>(owner) == (blocked ? 0 : 1)) Poke<int>(owner, blocked ? 1 : 0);
    }
}

void GameMenu::TakeKey(GameWrapper& game, const std::string& key) {
    PlayerControllerWrapper pc = game.GetPlayerController();
    if (pc.IsNull()) return;
    const uintptr_t input = At<uintptr_t>(Field(game, pc.memory_address, "PlayerInput"));
    for (const char* list : { "GamepadBindings", "PCBindings", "SteamInputBindings" }) {
        const Array binds = At<Array>(Field(game, input, list));
        if (binds.count < 1 || binds.count > 1000) continue;
        for (int i = 0; i < binds.count; ++i) {
            const int offset = i * kBindSize + kBindKey, name = At<int>(binds.data + offset);
            if (name <= 0 || name > 5000000 || _stricmp(game.GetFNameByIndex(name).c_str(), key.c_str()) != 0) continue;
            if (Poke<int>(binds.data + offset, 0)) taken.push_back({ input, list, binds.data, offset, name });
        }
    }
}

void GameMenu::ReturnKeys(GameWrapper& game) {
    if (taken.empty()) return;
    PlayerControllerWrapper pc = game.GetPlayerController();
    const uintptr_t input = pc.IsNull() ? 0 : At<uintptr_t>(Field(game, pc.memory_address, "PlayerInput"));
    for (const Taken& t : taken) { // a list that was made again meanwhile has all its keys
        if (t.input != input) continue;
        const Array binds = At<Array>(Field(game, input, t.list));
        if (binds.data == t.data && t.offset < binds.count * kBindSize && At<int>(t.data + t.offset) == 0) Poke<int>(t.data + t.offset, t.name);
    }
    taken.clear();
}

// No property holds it: this is inside the Flash player, in twentieths of a pixel. Found by measuring (docs/ARCHITECTURE.md).
bool GameMenu::Mouse(GameWrapper& game, float& x, float& y) {
    constexpr uintptr_t kView = 0x40, kCursor = 0x1228;
    const Array movies = At<Array>(Field(game, Shell(game), "Movies"));
    if (movies.count < 1) return false;
    const uintptr_t view = At<uintptr_t>(At<uintptr_t>(Field(game, At<uintptr_t>(movies.data), "pMovie")) + kView);
    float at[2];
    if (!Peek(view + kCursor, at, sizeof(at))) return false;
    const Vector2 screen = game.GetScreenSize();
    x = at[0] / 20.0f;
    y = at[1] / 20.0f;
    return x >= 0 && y >= 0 && x <= screen.X && y <= screen.Y && (x > 0 || y > 0);
}

bool GameMenu::AnyStick(GameWrapper& game, float least) {
    const uintptr_t shell = Shell(game);
    for (const char* name : { "LeftX", "LeftY", "RightX", "RightY" })
        if (const uintptr_t at = Field(game, shell, name)) if (const float v = std::fabs(At<float>(at)); v >= least && v < 1.5f) return true;
    return false;
}

bool GameMenu::Stick(GameWrapper& game, float& x, float& y) {
    const uintptr_t shell = Shell(game), ax = Field(game, shell, "LeftX"), ay = Field(game, shell, "LeftY");
    if (!ax || !ay) return false;
    x = At<float>(ax);
    y = At<float>(ay);
    return true;
}
