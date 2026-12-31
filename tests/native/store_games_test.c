// Checks which name a game from a store gets, see tools/store_games.h.
#include "store_games.h"

static int failures;
static void expect(const char* program, const char* wanted) {
    char name[64] = "";
    const bool found = name_from_store(program, name, sizeof name), good = wanted ? found && !strcmp(name, wanted) : !found;
    failures += !good;
    printf("%s %s: %s\n", good ? "PASS" : "FAIL", program, found ? name : "none");
}

int main(void) {
    expect("C:\\Program Files (x86)\\Steam\\steamapps\\common\\Half-Life\\hl.exe", "Half-Life");
    expect("C:\\Program Files\\Epic Games\\MyGame\\Binaries\\Win64\\Game.exe", "MyGame");
    expect("C:/Program Files/Epic Games/My Game/game.exe", "My Game");
    expect("C:/Program Files\\Epic Games/Other\\game.exe", "Other");
    // The launcher itself, and parts of Windows, are no games.
    expect("C:/Program Files/Epic Games/Launcher/Portal/Binaries/Win64/EpicGamesLauncher.exe", NULL);
    expect("C:\\Program Files\\Epic Games\\DirectXRedist\\setup.exe", NULL);
    expect("C:\\Program Files (x86)\\Steam\\steam.exe", NULL);
    expect("C:\\Program Files\\Epic Games\\loose.exe", NULL);
    expect("C:\\Program Files\\Epic Games\\..\\x\\y.exe", NULL);
    expect(NULL, NULL);
    return failures != 0;
}
