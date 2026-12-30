// Lists the connected controllers as SDL describes them, one in each line. Ironveil changes these descriptions when the player has
// changed buttons, see ControllerLayout.swift. Usage: controllers <libSDL2>
//
// The library is the one of the Wine that will run the game, because each version may have other names for the same controller.
// It is only opened here. Nothing of it is changed or copied.
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct { uint8_t data[16]; } Guid;

int main(int count, char** words) {
    if (count != 2) return 2;
    void* const sdl = dlopen(words[1], RTLD_NOW);
    if (!sdl) {
        fprintf(stderr, "%s\n", dlerror());
        return 1;
    }
    int (*const init)(uint32_t) = dlsym(sdl, "SDL_Init");
    void (*const quit)(void) = dlsym(sdl, "SDL_Quit");
    void (*const delay)(uint32_t) = dlsym(sdl, "SDL_Delay");
    void (*const update)(void) = dlsym(sdl, "SDL_JoystickUpdate");
    int (*const number)(void) = dlsym(sdl, "SDL_NumJoysticks");
    Guid (*const guid_of)(int) = dlsym(sdl, "SDL_JoystickGetDeviceGUID");
    void (*const guid_text)(Guid, char*, int) = dlsym(sdl, "SDL_JoystickGetGUIDString");
    char* (*const mapping_of)(int) = dlsym(sdl, "SDL_GameControllerMappingForDeviceIndex");
    void (*const release)(void*) = dlsym(sdl, "SDL_free");
    if (!init || !quit || !delay || !update || !number || !guid_of || !guid_text || !mapping_of || !release) return 1;
    if (init(0x2000)) return 1;  // SDL_INIT_GAMECONTROLLER

    // A wireless controller shows up a moment later.
    for (int i = 0; i < 25; ++i) {
        update();
        delay(20);
    }
    for (int i = 0; i < number(); ++i) {
        char* const mapping = mapping_of(i);
        const char* rest = mapping;
        while (rest && *rest && *rest != ',') ++rest;
        if (rest && *rest) {
            char text[33];
            guid_text(guid_of(i), text, sizeof text);  // the number of this very device
            printf("%s%s\n", text, rest);
        }
        release(mapping);
    }
    quit();
    return 0;
}
