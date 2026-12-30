#include "GameMenu.h"
#include "Reflect.h"

#include "bakkesmod/wrappers/MenuStackWrapper.h"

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

bool GameMenu::Stick(GameWrapper& game, float& x, float& y) {
    const uintptr_t shell = Shell(game), ax = Field(game, shell, "LeftX"), ay = Field(game, shell, "LeftY");
    if (!ax || !ay) return false;
    x = At<float>(ax);
    y = At<float>(ay);
    return true;
}
