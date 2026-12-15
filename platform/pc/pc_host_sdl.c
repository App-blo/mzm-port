/*
 * SDL2 host: window, keyboard / gamepad input, 60 fps pacing, display filters and the options
 * menu loop.
 *
 * Keyboard:   arrows = d-pad, X = A, Z = B, Enter = Start, Backspace = Select, A = L, S = R
 *             Esc / F1 = options menu, F11 / Alt+Enter = fullscreen, Tab (hold) = fast forward
 * Gamepad:    standard SDL mapping (south = A, east = B... see PcPadKeys),
 *             Guide or left stick click = options menu
 */
#ifndef PC_NO_SDL
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL.h>
#include "pc_platform.h"

/* GBA refresh rate: 16.78 MHz / 280896 cycles per frame */
#define GBA_FPS 59.7275

static SDL_Window* sWindow;
static SDL_Renderer* sRenderer;
static SDL_GameController* sController;
static int sQuit;
static uint64_t sNextFrameTime;
static SDL_AudioDeviceID sAudioDevice;

/* Texture, recreated when its size or scaling changes */
static SDL_Texture* sTexture;
static int sTexW, sTexH, sTexLinear;
/* Width the renderer's logical size was set for */
static int sLogicalW;

/* Window state applied so far */
static int sFullscreen;
static int sAppliedResW, sAppliedResH;
static int sAppliedScreenW;

/* Resolutions of the screen, smallest first */
#define MAX_RESOLUTIONS 64
static int sResolutions[MAX_RESOLUTIONS][2];
static int sResolutionCount;

/* Filtered frame (color corrected and / or upscaled) */
static uint32_t* sFilterBuffer;
static size_t sFilterBufferSize;

/* Menu: the frame the game was paused on, and the frame shown */
static uint32_t sMenuBase[PC_MAX_SCREEN_W * GBA_SCREEN_H];
static int sMenuBaseW;
static uint32_t sMenuFrame[PC_MAX_SCREEN_W * GBA_SCREEN_H];
static int sOpenMenuRequested;
/* GBA keys still held from the menu, hidden from the game until released */
static uint16_t sSuppressedKeys;
/* Left stick direction last frame in the menu, for edge detection */
static int sMenuStickX, sMenuStickY;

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

const char* PcHostBaseDir(void)
{
    static char* sBasePath;

    if (sBasePath == NULL)
        sBasePath = SDL_GetBasePath();
    return sBasePath != NULL ? sBasePath : "";
}

static void PcListResolutions(void)
{
    int count = SDL_GetNumDisplayModes(0);
    int i, j;

    sResolutionCount = 0;
    for (i = 0; i < count; i++)
    {
        SDL_DisplayMode mode;
        int known = 0;

        if (SDL_GetDisplayMode(0, i, &mode) != 0 || mode.w < 640 || mode.h < 360)
            continue;
        for (j = 0; j < sResolutionCount; j++)
            if (sResolutions[j][0] == mode.w && sResolutions[j][1] == mode.h)
                known = 1;
        if (known || sResolutionCount == MAX_RESOLUTIONS)
            continue;

        /* Keep the list sorted, smallest first */
        for (j = sResolutionCount; j > 0 &&
            (sResolutions[j - 1][0] > mode.w || (sResolutions[j - 1][0] == mode.w && sResolutions[j - 1][1] > mode.h)); j--)
        {
            sResolutions[j][0] = sResolutions[j - 1][0];
            sResolutions[j][1] = sResolutions[j - 1][1];
        }
        sResolutions[j][0] = mode.w;
        sResolutions[j][1] = mode.h;
        sResolutionCount++;
    }
}

int PcHostResolutionCount(void)
{
    return sResolutionCount;
}

void PcHostGetResolution(int index, int* w, int* h)
{
    *w = sResolutions[index][0];
    *h = sResolutions[index][1];
}

/* Automatic window size: the largest whole multiple of the game's size that fits the desktop */
static void PcAutoWindowSize(int* w, int* h)
{
    SDL_Rect usable;
    int scale = 1;

    if (SDL_GetDisplayUsableBounds(0, &usable) != 0)
    {
        usable.w = 1280;
        usable.h = 720;
    }
    while (gPcScreenW * (scale + 1) <= usable.w * 9 / 10 && GBA_SCREEN_H * (scale + 1) <= usable.h * 9 / 10)
        scale++;
    *w = gPcScreenW * scale;
    *h = GBA_SCREEN_H * scale;
}

/* Brings the window in line with gPcConfig and the current output width */
void PcHostApplyConfig(void)
{
    const int resW = gPcConfig.resolutionW;
    const int resH = gPcConfig.resolutionH;
    int modeChanged = gPcConfig.fullscreen != sFullscreen;
    int resChanged = resW != sAppliedResW || resH != sAppliedResH;

    if (sWindow == NULL)
        return;

    if (gPcConfig.fullscreen)
    {
        if (!modeChanged && !resChanged)
            return;

        if (resW == 0)
        {
            /* Automatic: borderless at the desktop resolution */
            SDL_SetWindowFullscreen(sWindow, SDL_WINDOW_FULLSCREEN_DESKTOP);
        }
        else
        {
            SDL_DisplayMode want, mode;

            SDL_zero(want);
            want.w = resW;
            want.h = resH;
            if (SDL_GetClosestDisplayMode(0, &want, &mode) == NULL)
                SDL_GetDesktopDisplayMode(0, &mode);
            /* Switching modes only takes effect when entering fullscreen */
            SDL_SetWindowFullscreen(sWindow, 0);
            SDL_SetWindowDisplayMode(sWindow, &mode);
            SDL_SetWindowFullscreen(sWindow, SDL_WINDOW_FULLSCREEN);
        }
    }
    else
    {
        int w = resW, h = resH;

        /*
         * An automatic window follows the screen width (fixed widescreen setting). With the
         * automatic setting it is the other way round: the window's size sets the width, so a
         * new width must not resize the window again
         */
        if (!modeChanged && !resChanged && (resW != 0 || gPcScreenW == sAppliedScreenW || PcWideIsAuto()))
            return;

        if (modeChanged)
            SDL_SetWindowFullscreen(sWindow, 0);
        if (w == 0)
            PcAutoWindowSize(&w, &h);
        SDL_SetWindowSize(sWindow, w, h);
        SDL_SetWindowPosition(sWindow, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    }

    sFullscreen = gPcConfig.fullscreen;
    sAppliedResW = resW;
    sAppliedResH = resH;
    sAppliedScreenW = gPcScreenW;
}

void PcHostRequestQuit(void)
{
    sQuit = 1;
}

int PcHostSystemLanguage(void)
{
    static const char* const codes[] = { "en", "de", "fr", "it", "es" };
    SDL_Locale* locales = SDL_GetPreferredLocales();
    int language = 1;
    int i, j;

    if (locales == NULL)
        return 1;

    /* The first preferred language the game has */
    for (i = 0; locales[i].language != NULL && language == 1; i++)
    {
        for (j = 0; j < 5; j++)
        {
            if (SDL_strncasecmp(locales[i].language, codes[j], 2) == 0)
            {
                language = j + 1;
                break;
            }
        }
        if (j == 0)
            break;
    }
    SDL_free(locales);
    return language;
}

static void PcToggleFullscreen(void)
{
    gPcConfig.fullscreen = !gPcConfig.fullscreen;
    PcHostApplyConfig();
    PcConfigSave();
}

int PcHostInit(void)
{
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0)
    {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 0;
    }

    PcListResolutions();

    /* Automatic widescreen: start with the screen's shape, so the first window already has it */
    {
        SDL_DisplayMode desktop;

        if (SDL_GetDesktopDisplayMode(0, &desktop) == 0)
            PcWideSetOutputSize(desktop.w, desktop.h);
    }

    /* Created as a window, PcHostApplyConfig then sets the configured mode */
    sWindow = SDL_CreateWindow("Metroid Zero Mission PC",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        gPcScreenW * 4, GBA_SCREEN_H * 4, SDL_WINDOW_RESIZABLE);
    if (sWindow == NULL)
    {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        return 0;
    }
    sFullscreen = 0;
    sAppliedResW = -1;
    PcHostApplyConfig();

    sRenderer = SDL_CreateRenderer(sWindow, -1, SDL_RENDERER_ACCELERATED);
    if (sRenderer == NULL)
        sRenderer = SDL_CreateRenderer(sWindow, -1, 0);
    if (sRenderer == NULL)
    {
        fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        return 0;
    }

    PcOpenController();
    PcOpenAudio();
    sNextFrameTime = SDL_GetPerformanceCounter();
    return 1;
}

/* ---------------------------------------------------------------- Drawing */

static int PcEnsureTexture(int w, int h, int linear)
{
    if (sTexture != NULL && w == sTexW && h == sTexH && linear == sTexLinear)
        return 1;

    if (sTexture != NULL)
        SDL_DestroyTexture(sTexture);

    /* The scale quality hint is read when a texture is created */
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, linear ? "1" : "0");
    sTexture = SDL_CreateTexture(sRenderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, w, h);
    if (sTexture == NULL)
    {
        fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError());
        return 0;
    }
    sTexW = w;
    sTexH = h;
    sTexLinear = linear;
    return 1;
}

/* Upscale factor for the filters: about one block of output pixels per source pixel */
static int PcPatternScale(int w)
{
    int outW, outH;
    double fit;
    int scale;

    if (SDL_GetRendererOutputSize(sRenderer, &outW, &outH) != 0)
        return 4;

    fit = (double)outH / GBA_SCREEN_H;
    if ((double)outW / w < fit)
        fit = (double)outW / w;
    scale = (int)(fit + 0.5);
    if (scale < 2)
        scale = 2;
    if (scale > 8)
        scale = 8;
    return scale;
}

static void PcDrawFrame(const uint32_t* frame)
{
    const int w = gPcScreenW;
    const int filter = gPcConfig.filter;
    const uint32_t* pixels = frame;
    int scale = 1;

    if (sLogicalW != w)
    {
        /* Keep the aspect ratio with black bars */
        SDL_RenderSetLogicalSize(sRenderer, w, GBA_SCREEN_H);
        sLogicalW = w;
    }

    if (filter != PC_FILTER_NONE)
        scale = PcPatternScale(w);

    if (scale > 1 || gPcConfig.colorCorrection)
    {
        size_t needed = (size_t)w * scale * GBA_SCREEN_H * scale;

        if (needed > sFilterBufferSize)
        {
            uint32_t* buffer = realloc(sFilterBuffer, needed * sizeof(uint32_t));

            if (buffer == NULL)
                return;
            sFilterBuffer = buffer;
            sFilterBufferSize = needed;
        }
        PcFilterApply(frame, w, GBA_SCREEN_H, scale, filter, gPcConfig.colorCorrection, sFilterBuffer);
        pixels = sFilterBuffer;
    }

    /* Filtered frames are already upscaled: bilinear only evens out the last fraction */
    if (!PcEnsureTexture(w * scale, GBA_SCREEN_H * scale, filter != PC_FILTER_NONE))
        return;

    SDL_UpdateTexture(sTexture, NULL, pixels, w * scale * (int)sizeof(uint32_t));
    SDL_SetRenderDrawColor(sRenderer, 0, 0, 0, 255);
    SDL_RenderClear(sRenderer);
    SDL_RenderCopy(sRenderer, sTexture, NULL, NULL);
    SDL_RenderPresent(sRenderer);
}

/* ---------------------------------------------------------------- Input */

static uint16_t PcKeyboardKeys(void)
{
    int count;
    const Uint8* state = SDL_GetKeyboardState(&count);
    uint16_t keys = 0;
    int i;

    for (i = 0; i < PC_KEY_COUNT; i++)
    {
        int code = gPcConfig.keyBind[i];

        if (code > 0 && code < count && state[code])
            keys |= 1 << i;
    }

    return keys;
}

void PcHostInputName(int device, int code, char* name, size_t size)
{
    static const char* const buttons[SDL_CONTROLLER_BUTTON_MAX] = {
        [SDL_CONTROLLER_BUTTON_A] = "A",
        [SDL_CONTROLLER_BUTTON_B] = "B",
        [SDL_CONTROLLER_BUTTON_X] = "X",
        [SDL_CONTROLLER_BUTTON_Y] = "Y",
        [SDL_CONTROLLER_BUTTON_BACK] = "BACK",
        [SDL_CONTROLLER_BUTTON_GUIDE] = "GUIDE",
        [SDL_CONTROLLER_BUTTON_START] = "START",
        [SDL_CONTROLLER_BUTTON_LEFTSTICK] = "LS",
        [SDL_CONTROLLER_BUTTON_RIGHTSTICK] = "RS",
        [SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = "LB",
        [SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = "RB",
        [SDL_CONTROLLER_BUTTON_DPAD_UP] = "D-ARR",
        [SDL_CONTROLLER_BUTTON_DPAD_DOWN] = "D-ABA",
        [SDL_CONTROLLER_BUTTON_DPAD_LEFT] = "D-IZQ",
        [SDL_CONTROLLER_BUTTON_DPAD_RIGHT] = "D-DER",
    };

    if (device == PC_INPUT_KEYBOARD)
    {
        const char* key = SDL_GetScancodeName((SDL_Scancode)code);

        snprintf(name, size, "%s", key[0] != '\0' ? key : "?");
    }
    else if (code == PC_PAD_TRIGGER_LEFT)
        snprintf(name, size, "LT");
    else if (code == PC_PAD_TRIGGER_RIGHT)
        snprintf(name, size, "RT");
    else if (code >= 0 && code < SDL_CONTROLLER_BUTTON_MAX && buttons[code] != NULL)
        snprintf(name, size, "%s", buttons[code]);
    else
        snprintf(name, size, "BOTON %d", code);
}

static uint16_t PcPadKeys(void)
{
    uint16_t keys = 0;
    Sint16 axisX, axisY;
    const Sint16 deadZone = 12000;
    int i;

    if (sController == NULL)
        return 0;

    for (i = 0; i < PC_KEY_COUNT; i++)
    {
        int code = gPcConfig.padBind[i];
        int pressed;

        if (code == PC_PAD_TRIGGER_LEFT)
            pressed = SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 16000;
        else if (code == PC_PAD_TRIGGER_RIGHT)
            pressed = SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16000;
        else
            pressed = code >= 0 && code < SDL_CONTROLLER_BUTTON_MAX &&
                SDL_GameControllerGetButton(sController, (SDL_GameControllerButton)code);

        if (pressed)
            keys |= 1 << i;
    }

    /* The left stick always moves too */

    axisX = SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_LEFTX);
    axisY = SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_LEFTY);
    if (axisX < -deadZone) keys |= PC_KEY_LEFT;
    if (axisX > deadZone) keys |= PC_KEY_RIGHT;
    if (axisY < -deadZone) keys |= PC_KEY_UP;
    if (axisY > deadZone) keys |= PC_KEY_DOWN;

    return keys;
}

static void PcMenuKey(SDL_Keycode key)
{
    switch (key)
    {
        case SDLK_UP: PcMenuInput(PC_MENU_UP); break;
        case SDLK_DOWN: PcMenuInput(PC_MENU_DOWN); break;
        case SDLK_LEFT: PcMenuInput(PC_MENU_LEFT); break;
        case SDLK_RIGHT: PcMenuInput(PC_MENU_RIGHT); break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
        case SDLK_SPACE:
        case SDLK_x:
            PcMenuInput(PC_MENU_ACCEPT);
            break;
        case SDLK_ESCAPE:
        case SDLK_F1:
        case SDLK_BACKSPACE:
        case SDLK_z:
            PcMenuInput(PC_MENU_BACK);
            break;
    }
}

static void PcMenuButton(Uint8 button)
{
    switch (button)
    {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: PcMenuInput(PC_MENU_UP); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: PcMenuInput(PC_MENU_DOWN); break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: PcMenuInput(PC_MENU_LEFT); break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: PcMenuInput(PC_MENU_RIGHT); break;
        case SDL_CONTROLLER_BUTTON_A: PcMenuInput(PC_MENU_ACCEPT); break;
        case SDL_CONTROLLER_BUTTON_B:
        case SDL_CONTROLLER_BUTTON_START:
        case SDL_CONTROLLER_BUTTON_GUIDE:
        case SDL_CONTROLLER_BUTTON_LEFTSTICK:
            PcMenuInput(PC_MENU_BACK);
            break;
    }
}

/* The left stick moves through the menu once per push */
static void PcMenuStick(void)
{
    const Sint16 threshold = 20000;
    int x = 0, y = 0;

    if (sController == NULL)
        return;

    if (SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_LEFTX) < -threshold) x = -1;
    if (SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_LEFTX) > threshold) x = 1;
    if (SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_LEFTY) < -threshold) y = -1;
    if (SDL_GameControllerGetAxis(sController, SDL_CONTROLLER_AXIS_LEFTY) > threshold) y = 1;

    if (x != sMenuStickX && x != 0)
        PcMenuInput(x < 0 ? PC_MENU_LEFT : PC_MENU_RIGHT);
    if (y != sMenuStickY && y != 0)
        PcMenuInput(y < 0 ? PC_MENU_UP : PC_MENU_DOWN);
    sMenuStickX = x;
    sMenuStickY = y;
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

            case SDL_WINDOWEVENT:
                /* Resized, maximized, fullscreen: the automatic widescreen fills the new shape */
                if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
                    PcWideSetOutputSize(event.window.data1, event.window.data2);
                break;

            case SDL_KEYDOWN:
                /* Assigning a control: the next key (Esc cancels, the menu keys stay) */
                if (PcMenuIsWaitingBind())
                {
                    if (event.key.repeat)
                        break;
                    if (event.key.keysym.sym == SDLK_ESCAPE)
                        PcMenuBind(PC_INPUT_KEYBOARD, -1);
                    else if (event.key.keysym.sym != SDLK_F1 && event.key.keysym.sym != SDLK_F11 &&
                        event.key.keysym.sym != SDLK_TAB)
                        PcMenuBind(PC_INPUT_KEYBOARD, event.key.keysym.scancode);
                    break;
                }
                if (event.key.keysym.sym == SDLK_F11 ||
                    (event.key.keysym.sym == SDLK_RETURN && (event.key.keysym.mod & KMOD_ALT)))
                {
                    if (!event.key.repeat)
                        PcToggleFullscreen();
                }
                else if (PcMenuIsOpen())
                {
                    PcMenuKey(event.key.keysym.sym);
                }
                else if (!event.key.repeat &&
                    (event.key.keysym.sym == SDLK_ESCAPE || event.key.keysym.sym == SDLK_F1))
                {
                    sOpenMenuRequested = 1;
                }
                break;

            case SDL_CONTROLLERAXISMOTION:
                /* Assigning a control: a trigger pulled */
                if (PcMenuIsWaitingBind() && event.caxis.value > 16000)
                {
                    if (event.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT)
                        PcMenuBind(PC_INPUT_GAMEPAD, PC_PAD_TRIGGER_LEFT);
                    else if (event.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)
                        PcMenuBind(PC_INPUT_GAMEPAD, PC_PAD_TRIGGER_RIGHT);
                }
                break;

            case SDL_CONTROLLERBUTTONDOWN:
                /* Assigning a control: the next button (Guide cancels, it opens the menu) */
                if (PcMenuIsWaitingBind())
                {
                    if (event.cbutton.button == SDL_CONTROLLER_BUTTON_GUIDE)
                        PcMenuBind(PC_INPUT_GAMEPAD, -1);
                    else if (event.cbutton.button != SDL_CONTROLLER_BUTTON_LEFTSTICK)
                        PcMenuBind(PC_INPUT_GAMEPAD, event.cbutton.button);
                    break;
                }
                if (PcMenuIsOpen())
                    PcMenuButton(event.cbutton.button);
                else if (event.cbutton.button == SDL_CONTROLLER_BUTTON_GUIDE ||
                    event.cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSTICK)
                    sOpenMenuRequested = 1;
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

static void PcWaitForNextFrame(int allowFastForward)
{
    const uint64_t frequency = SDL_GetPerformanceFrequency();
    const uint64_t frameTicks = (uint64_t)(frequency / GBA_FPS);
    const Uint8* state = SDL_GetKeyboardState(NULL);
    uint64_t now;

    /* Fast forward while Tab is held */
    if (allowFastForward && state[SDL_SCANCODE_TAB])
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

/* ---------------------------------------------------------------- Menu loop */

/* The paused frame, centered (or cropped) if the screen width changed meanwhile */
static void PcComposeMenuFrame(void)
{
    const int w = gPcScreenW;
    const int offset = (w - sMenuBaseW) / 2;
    int x, y;

    for (y = 0; y < GBA_SCREEN_H; y++)
    {
        for (x = 0; x < w; x++)
        {
            int srcX = x - offset;

            sMenuFrame[y * w + x] = srcX >= 0 && srcX < sMenuBaseW ? sMenuBase[y * sMenuBaseW + srcX] : 0xFF000000;
        }
    }
    PcMenuDraw(sMenuFrame);
}

/* Runs the options menu until it closes; the game stays paused meanwhile */
static void PcRunMenu(const uint32_t* frame)
{
    memcpy(sMenuBase, frame, (size_t)gPcScreenW * GBA_SCREEN_H * sizeof(uint32_t));
    sMenuBaseW = gPcScreenW;
    sMenuStickX = sMenuStickY = 0;
    /* The game's options screen opens a section itself */
    if (!PcMenuIsOpen())
        PcMenuOpen();

    /* Silence: the game's audio stops with the game */
    if (sAudioDevice != 0)
        SDL_ClearQueuedAudio(sAudioDevice);

    while (PcMenuIsOpen() && !sQuit)
    {
        PcPollEvents();
        PcMenuStick();
        PcComposeMenuFrame();
        PcDrawFrame(sMenuFrame);
        PcWaitForNextFrame(0);
    }

    /* Whatever closed the menu may still be held: keep it from reaching the game */
    sSuppressedKeys = PcKeyboardKeys() | PcPadKeys();
    sNextFrameTime = SDL_GetPerformanceCounter();
}

uint16_t PcHostPresent(const uint32_t* frame)
{
    uint16_t keys;

    PcDrawFrame(frame);
    PcPollEvents();

    if (sOpenMenuRequested || PcMenuIsOpen())
    {
        sOpenMenuRequested = 0;
        PcRunMenu(frame);
    }
    else
    {
        PcWaitForNextFrame(1);
    }

    keys = PcKeyboardKeys() | PcPadKeys();
    sSuppressedKeys &= keys;
    return keys & ~sSuppressedKeys;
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
    if (sTexture != NULL)
        SDL_DestroyTexture(sTexture);
    free(sFilterBuffer);
    SDL_DestroyRenderer(sRenderer);
    SDL_DestroyWindow(sWindow);
    SDL_Quit();
}
#endif /* !PC_NO_SDL */
