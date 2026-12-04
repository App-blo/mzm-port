/*
 * SDL2 host: window, keyboard / gamepad input and 60 fps pacing.
 *
 * Keyboard:   arrows = d-pad, X = A, Z = B, Enter = Start, Backspace = Select, A = L, S = R
 *             F11 / Alt+Enter = fullscreen, Tab (hold) = fast forward, Esc = quit
 * Gamepad:    standard SDL mapping (south = A, east = B... see PcPadKeys)
 */
#ifndef PC_NO_SDL
#include <stdio.h>
#include <SDL.h>
#include "pc_platform.h"

#define WINDOW_SCALE 4
/* GBA refresh rate: 16.78 MHz / 280896 cycles per frame */
#define GBA_FPS 59.7275

static SDL_Window* sWindow;
static SDL_Renderer* sRenderer;
static SDL_Texture* sTexture;
static SDL_GameController* sController;
static int sQuit;
static int sFullscreen;
static uint64_t sNextFrameTime;
static SDL_AudioDeviceID sAudioDevice;

#define AUDIO_RATE 48000
/* Queued audio above this many bytes (~6 frames) is dropped, so latency stays low */
#define AUDIO_MAX_QUEUED (AUDIO_RATE / 60 * 4 * 6)

static void PcOpenAudio(void)
{
    SDL_AudioSpec want, have;

    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
    {
        fprintf(stderr, "audio: SDL_INIT_AUDIO failed: %s\n", SDL_GetError());
        return;
    }

    SDL_zero(want);
    want.freq = AUDIO_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 512;
    sAudioDevice = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (sAudioDevice == 0)
    {
        fprintf(stderr, "audio: could not open a device: %s\n", SDL_GetError());
        return;
    }
    SDL_PauseAudioDevice(sAudioDevice, 0);
}

void PcHostQueueAudio(const int16_t* samples, int frames)
{
    if (sAudioDevice == 0)
        return;

    /* Fast forward or a hitch piled up audio: drop it instead of lagging behind */
    if (SDL_GetQueuedAudioSize(sAudioDevice) > AUDIO_MAX_QUEUED)
        SDL_ClearQueuedAudio(sAudioDevice);

    SDL_QueueAudio(sAudioDevice, samples, (Uint32)frames * 4);
}

static void PcOpenController(void)
{
    int i;

    if (sController != NULL)
        return;

    for (i = 0; i < SDL_NumJoysticks(); i++)
    {
        if (SDL_IsGameController(i))
        {
            sController = SDL_GameControllerOpen(i);
            if (sController != NULL)
                return;
        }
    }
}

static void PcToggleFullscreen(void)
{
    sFullscreen = !sFullscreen;
    SDL_SetWindowFullscreen(sWindow, sFullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
}

const char* PcHostBaseDir(void)
{
    static char* sBasePath;

    if (sBasePath == NULL)
        sBasePath = SDL_GetBasePath();
    return sBasePath != NULL ? sBasePath : "";
}

int PcHostInit(void)
{
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0)
    {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 0;
    }

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");

    sWindow = SDL_CreateWindow("Metroid Zero Mission PC",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        GBA_SCREEN_W * WINDOW_SCALE, GBA_SCREEN_H * WINDOW_SCALE,
        SDL_WINDOW_RESIZABLE);
    if (sWindow == NULL)
    {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        return 0;
    }

    sRenderer = SDL_CreateRenderer(sWindow, -1, SDL_RENDERER_ACCELERATED);
    if (sRenderer == NULL)
        sRenderer = SDL_CreateRenderer(sWindow, -1, 0);
    if (sRenderer == NULL)
    {
        fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        return 0;
    }

    /* Keep the 3:2 aspect ratio with black bars, integer-ish scaling */
    SDL_RenderSetLogicalSize(sRenderer, GBA_SCREEN_W, GBA_SCREEN_H);

    sTexture = SDL_CreateTexture(sRenderer, SDL_PIXELFORMAT_ABGR8888,
        SDL_TEXTUREACCESS_STREAMING, GBA_SCREEN_W, GBA_SCREEN_H);
    if (sTexture == NULL)
    {
        fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError());
        return 0;
    }

    PcOpenController();
    PcOpenAudio();
    sNextFrameTime = SDL_GetPerformanceCounter();
    return 1;
}

static uint16_t PcKeyboardKeys(void)
{
    const Uint8* state = SDL_GetKeyboardState(NULL);
    uint16_t keys = 0;

    if (state[SDL_SCANCODE_X]) keys |= PC_KEY_A;
    if (state[SDL_SCANCODE_Z]) keys |= PC_KEY_B;
    if (state[SDL_SCANCODE_RETURN]) keys |= PC_KEY_START;
    if (state[SDL_SCANCODE_BACKSPACE]) keys |= PC_KEY_SELECT;
    if (state[SDL_SCANCODE_RIGHT]) keys |= PC_KEY_RIGHT;
    if (state[SDL_SCANCODE_LEFT]) keys |= PC_KEY_LEFT;
    if (state[SDL_SCANCODE_UP]) keys |= PC_KEY_UP;
    if (state[SDL_SCANCODE_DOWN]) keys |= PC_KEY_DOWN;
    if (state[SDL_SCANCODE_A]) keys |= PC_KEY_L;
    if (state[SDL_SCANCODE_S]) keys |= PC_KEY_R;

    return keys;
}

static uint16_t PcPadKeys(void)
{
    uint16_t keys = 0;
    Sint16 axisX, axisY;
    const Sint16 deadZone = 12000;

    if (sController == NULL)
        return 0;

    if (SDL_GameControllerGetButton(sController, SDL_CONTROLLER_BUTTON_A)) keys |= PC_KEY_A;
    if (SDL_GameControllerGetButton(sController, SDL_CONTROLLER_BUTTON_B)) keys |= PC_KEY_B;
    if (SDL_GameControllerGetButton(sController, SDL_CONTROLLER_BUTTON_X)) keys |= PC_KEY_B;
    if (SDL_GameControllerGetButton(sController, SDL_CONTROLLER_BUTTON_Y)) keys |= PC_KEY_A;
    if (SDL_GameControllerGetButton(sController, SDL_CONTROLLER_BUTTON_START)) keys |= PC_KEY_START;
    if (SDL_GameControllerGetButton(sController, SDL_CONTROLLER_BUTTON_BACK)) keys |= PC_KEY_SELECT;
    if (SDL_GameControllerGetButton(sController, SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) keys |= PC_KEY_L;
    if (SDL_GameControllerGetButton(sController, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) keys |= PC_KEY_R;
    if (SDL_GameControllerGetButton(sController, SDL_CONTROLLER_BUTTON_DPAD_UP)) keys |= PC_KEY_UP;
    if (SDL_GameControllerGetButton(sController, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) keys |= PC_KEY_DOWN;
    if (SDL_GameControllerGetButton(sController, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) keys |= PC_KEY_LEFT;
    if (SDL_GameControllerGetButton(sController, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) keys |= PC_KEY_RIGHT;

    if (SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 16000) keys |= PC_KEY_L;
    if (SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16000) keys |= PC_KEY_R;

    axisX = SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_LEFTX);
    axisY = SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_LEFTY);
    if (axisX < -deadZone) keys |= PC_KEY_LEFT;
    if (axisX > deadZone) keys |= PC_KEY_RIGHT;
    if (axisY < -deadZone) keys |= PC_KEY_UP;
    if (axisY > deadZone) keys |= PC_KEY_DOWN;

    return keys;
}

static void PcPollEvents(void)
{
    SDL_Event event;

    while (SDL_PollEvent(&event))
    {
        switch (event.type)
        {
            case SDL_QUIT:
                sQuit = 1;
                break;

            case SDL_KEYDOWN:
                if (event.key.repeat)
                    break;
                if (event.key.keysym.sym == SDLK_ESCAPE)
                    sQuit = 1;
                else if (event.key.keysym.sym == SDLK_F11)
                    PcToggleFullscreen();
                else if (event.key.keysym.sym == SDLK_RETURN && (event.key.keysym.mod & KMOD_ALT))
                    PcToggleFullscreen();
                break;

            case SDL_CONTROLLERDEVICEADDED:
                PcOpenController();
                break;

            case SDL_CONTROLLERDEVICEREMOVED:
                if (sController != NULL &&
                    event.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(sController)))
                {
                    SDL_GameControllerClose(sController);
                    sController = NULL;
                    PcOpenController();
                }
                break;
        }
    }
}

static void PcWaitForNextFrame(void)
{
    const uint64_t frequency = SDL_GetPerformanceFrequency();
    const uint64_t frameTicks = (uint64_t)(frequency / GBA_FPS);
    const Uint8* state = SDL_GetKeyboardState(NULL);
    uint64_t now;

    /* Fast forward while Tab is held */
    if (state[SDL_SCANCODE_TAB])
    {
        sNextFrameTime = SDL_GetPerformanceCounter();
        return;
    }

    sNextFrameTime += frameTicks;
    now = SDL_GetPerformanceCounter();

    /* Too far behind (window dragged, debugger...): resync instead of rushing */
    if (now > sNextFrameTime + frameTicks * 4)
    {
        sNextFrameTime = now;
        return;
    }

    while (now < sNextFrameTime)
    {
        uint64_t remaining = sNextFrameTime - now;
        uint32_t ms = (uint32_t)(remaining * 1000 / frequency);

        if (ms > 2)
            SDL_Delay(ms - 1);
        now = SDL_GetPerformanceCounter();
    }
}

uint16_t PcHostPresent(const uint32_t* frame)
{
    SDL_UpdateTexture(sTexture, NULL, frame, GBA_SCREEN_W * sizeof(uint32_t));
    SDL_SetRenderDrawColor(sRenderer, 0, 0, 0, 255);
    SDL_RenderClear(sRenderer);
    SDL_RenderCopy(sRenderer, sTexture, NULL, NULL);
    SDL_RenderPresent(sRenderer);

    PcPollEvents();
    PcWaitForNextFrame();

    return PcKeyboardKeys() | PcPadKeys();
}

int PcHostShouldQuit(void)
{
    return sQuit;
}

void PcHostShutdown(void)
{
    if (sController != NULL)
        SDL_GameControllerClose(sController);
    if (sAudioDevice != 0)
        SDL_CloseAudioDevice(sAudioDevice);
    SDL_DestroyTexture(sTexture);
    SDL_DestroyRenderer(sRenderer);
    SDL_DestroyWindow(sWindow);
    SDL_Quit();
}
#endif /* !PC_NO_SDL */
