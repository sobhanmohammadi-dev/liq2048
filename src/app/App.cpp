#include "app/App.hpp"
#include "ui/Pointer.hpp"

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>
#include <memory>

#include "core/Config.hpp"
#include "core/Platform.hpp"
#include "scenes/Scenes.hpp"

namespace liq {

namespace {

SceneId sceneFromName(const std::string& n, Ctx& c) {
    if (n == "modes") return SceneId::ModeSelect;
    if (n == "progress") return SceneId::Progress;
    if (n == "puzzles") return SceneId::Puzzle;
    if (n == "settings") return SceneId::Settings;
    if (n == "game") return SceneId::Game;
    if (n == "credits") return SceneId::Credits;
    if (n == "battle") return SceneId::Battle;
    if (n == "bigbox") {  // dev: the party mode
        c.mode = ModeId::BigBox;
        return SceneId::Party;
    }
    if (n == "tilt") return SceneId::Tilt;  // dev
    if (n == "modeinfo") return SceneId::ModeInfo;  // dev: pick the mode with --set mode=N
    if (n == "hotseat") {
        c.mode = ModeId::Classic;
        c.hotseat = true;
        return SceneId::Game;
    }
    if (n == "modes") return SceneId::ModeSelect;
    if (n == "extras") return SceneId::Extras;
    if (n == "card") return SceneId::Card;
    if (n == "themeeditor") return SceneId::ThemeEditor;
    if (n == "replaygame") {  // dev: watch a made-up run code
        Replay r;
        r.mode = int(ModeId::Classic);
        r.seed = 5;
        r.gravity = cfg::kGravity;
        r.endStep = 1500;
        r.outcome = 3;
        for (uint32_t i = 0; i < 30; ++i) r.drops.push_back({i * 40u + 10u, 40.f + float((i * 53u) % 180u), int(i % 3u)});
        c.pendingReplay = r;
        c.hasPendingReplay = true;
        return SceneId::Game;
    }
    if (n == "battlegame") {  // dev: a bot match with scripted input
        c.mode = ModeId::Battle;
        c.battle.cfg.seed = 7;
        c.battle.cfg.myName = "You";
        c.battle.cfg.oppName = "Medium";
        return SceneId::Game;
    }
    if (n == "logo" || n == "banner" || n == "social") {
        c.brandVariant = n;
        return SceneId::Brand;
    }
    return SceneId::Menu;
}

// SDL's renderer has an event watcher that rewrites SDL_FINGER* coordinates into fractions of the logical
// viewport (clamped at its edges) as soon as a logical size is set (SDL_RenderSetLogicalSize, which the game
// uses every frame). Mapping those values again shifted every touch away from the screen centre - on a tall
// phone a touch at the top of the logical screen landed above it, so the pause button could not be hit, and
// touches in the letterbox bars were lost. The untouched finger position (a fraction of the whole window) is
// still in SDL's touch state when the event is pushed, so this watcher copies it out before the event is read.
struct RawTouch {
    Uint32 type;
    int64_t fingerId;
    float nx, ny;
    bool valid;
};

std::mutex gRawMutex;
std::deque<RawTouch> gRawQueue;
std::unordered_map<int64_t, std::pair<float, float>> gRawLast;

const SDL_Finger* findFinger(SDL_TouchID touch, int64_t fingerId) {
    for (int k = 0, n = SDL_GetNumTouchFingers(touch); k < n; ++k)
        if (const SDL_Finger* f = SDL_GetTouchFinger(touch, k))
            if (f->id == fingerId) return f;
    return nullptr;
}

int SDLCALL rawTouchWatch(void*, SDL_Event* e) {
    if (e->type != SDL_FINGERDOWN && e->type != SDL_FINGERMOTION && e->type != SDL_FINGERUP) return 1;
    RawTouch r{e->type, e->tfinger.fingerId, e->tfinger.x, e->tfinger.y, false};
    if (const SDL_Finger* f = findFinger(e->tfinger.touchId, e->tfinger.fingerId)) {
        r.nx = f->x;
        r.ny = f->y;
        r.valid = true;
    }
    std::lock_guard<std::mutex> lock(gRawMutex);
    if (gRawQueue.size() >= 64) gRawQueue.pop_front();
    gRawQueue.push_back(r);
    if (r.valid) gRawLast[r.fingerId] = {r.nx, r.ny};
    return 1;
}

// Raw window-fraction position of a finger event, in the order the events were pushed.
bool rawTouchFor(const SDL_Event& e, float& nx, float& ny) {
    {
        std::lock_guard<std::mutex> lock(gRawMutex);
        for (size_t i = 0; i < gRawQueue.size(); ++i) {
            const RawTouch& r = gRawQueue[i];
            if (r.type != e.type || r.fingerId != e.tfinger.fingerId) continue;
            gRawQueue.erase(gRawQueue.begin(), gRawQueue.begin() + long(i) + 1);
            if (r.valid) {
                nx = r.nx;
                ny = r.ny;
                return true;
            }
            break;
        }
        const auto it = gRawLast.find(e.tfinger.fingerId);
        if (it != gRawLast.end()) {
            nx = it->second.first;
            ny = it->second.second;
            return true;
        }
    }
    if (const SDL_Finger* f = findFinger(e.tfinger.touchId, e.tfinger.fingerId)) {
        nx = f->x;
        ny = f->y;
        return true;
    }
    nx = e.tfinger.x;  // last resort: may already be viewport-relative
    ny = e.tfinger.y;
    return false;
}

// Scripted input for headless captures: a drop every half second at varying x.
void scriptedInput(Input& in, int frame) {
    if (frame % 30 == 5) {
        in.mx = 60.f + float((frame / 30) * 83 % 150);
        in.my = 300.f;
        in.down = in.pressed = true;
    } else if (frame % 30 == 6) {
        in.down = false;
        in.released = true;
    }
}

}  // namespace

int App::run(const AppOptions& opt) {
    const bool shot = !opt.shotPath.empty();
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");  // nearest: crisp pixels
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");  // fingers are handled directly (see the pointer queue below)
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
    if (platform::isMobile()) SDL_SetHint(SDL_HINT_ORIENTATIONS, "Portrait");
    if (shot && !SDL_getenv("SDL_VIDEODRIVER")) SDL_setenv("SDL_VIDEODRIVER", "dummy", 0);
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }
    SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);  // optional: no gamepad support is not an error
    SDL_AddEventWatch(rawTouchWatch, nullptr);    // keep the raw finger positions (see RawTouch above)
    Uint32 flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
    if (platform::isMobile()) flags |= SDL_WINDOW_FULLSCREEN;
    int ww = shot ? cfg::kW * 2 : cfg::kW * 3, wh = shot ? cfg::kH * 2 : cfg::kH * 3 / 2 * 2;
    if (shot)  // dev: LIQ_SHOT_SIZE=720x1600 previews phones with a different aspect ratio
        if (const char* sz = SDL_getenv("LIQ_SHOT_SIZE")) std::sscanf(sz, "%dx%d", &ww, &wh);
    SDL_Window* window = SDL_CreateWindow("Liq2048", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, ww, wh, flags);
    if (!window) {
        SDL_Log("Window failed: %s", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    if (!platform::isMobile()) {  // window/taskbar icon from assets/icon.bmp
        const auto icon = platform::readAsset("icon.bmp");
        if (!icon.empty()) {
            if (SDL_Surface* s = SDL_LoadBMP_RW(SDL_RWFromConstMem(icon.data(), int(icon.size())), 1)) {
                SDL_SetWindowIcon(window, s);
                SDL_FreeSurface(s);
            }
        }
    }

    int exitCode = 0;
    {
        Ctx c;
        c.window = window;
        if (!c.gfx.init(window, !platform::isMobile())) {
            SDL_Log("Renderer failed: %s", SDL_GetError());
            SDL_DestroyWindow(window);
            SDL_Quit();
            return 1;
        }
        c.gfx.loadFonts();
        if (!shot) {  // captures must not read or write the player's save
            c.save.load();
            c.save.touchDay(platform::dayNumber());
        } else {
            c.save.tutorialDone = true;
        }

        std::string lang = !opt.shotLang.empty() ? opt.shotLang
                           : c.save.lang.empty() ? platform::systemLanguage() : c.save.lang;
        if (!langInfo(lang) || !c.setLanguage(lang)) c.setLanguage("en");
        if (c.save.altLang.empty() || !langInfo(c.save.altLang)) c.save.altLang = langInfo(lang) && lang != "en" ? lang : "fa";
        if (shot && !opt.shotSet.empty()) {  // dev overrides for screenshots
            std::string rest = opt.shotSet + ",";
            for (size_t p; (p = rest.find(',')) != std::string::npos; rest.erase(0, p + 1)) {
                const std::string kv = rest.substr(0, p);
                const size_t eq = kv.find('=');
                if (eq == std::string::npos) continue;
                const std::string k = kv.substr(0, eq);
                const int v = std::atoi(kv.c_str() + eq + 1);
                Save& s = c.save;
                if (k == "colorVision") s.colorVision = v;
                else if (k == "highContrast") s.highContrast = v != 0;
                else if (k == "leftHand") s.leftHand = v != 0;
                else if (k == "reduceMotion") s.reduceMotion = v != 0;
                else if (k == "theme") s.theme = v;
                else if (k == "mode") c.mode = ModeId(std::min(std::max(v, 0), kModeCount - 1));
                else if (k == "puzzle") c.puzzleLevel = v;
                else if (k == "modifier") s.modifier = v;
                else if (k == "liquid") s.liquid = v;
                else if (k == "pot") s.pot = v;
                else if (k == "coachstep") s.tutorialDone = false, s.coachStep = v;
            }
        }
        if (shot) setSettingsPage(opt.shotPage);
        c.loadCustom();
        c.setTheme(c.save.theme);
        if (!shot) {
            c.audio.init();
            c.applySettings();
            c.save.store();
        }

        const SceneId first = shot ? sceneFromName(opt.shotScene, c) : SceneId::Menu;
        std::unique_ptr<Scene> scene = makeScene(first, c);
        c.audio.setMood(first == SceneId::Game ? MusicMood::Game : MusicMood::Menu);
        float cover = shot ? 0.f : 1.f;  // blinds transition: 1 = fully covered
        bool closing = false;
        // Armed by the first input event: a real focus loss (app in the background, window hidden) then pauses the run,
        // while a spurious FOCUS_LOST during start-up cannot pause a game that has not been touched yet.
        bool hadFocus = false;
        int frame = 0;
        Uint64 last = SDL_GetPerformanceCounter();
        const double freq = double(SDL_GetPerformanceFrequency());
        constexpr float kBlinds = 0.22f;

        std::vector<SDL_GameController*> pads;
        // Pointer queue (v1.9.0): every press / release / move of the mouse or the first finger is queued with its own
        // position. One press or release is handed to the game per frame, so a quick tap is always seen as two separate
        // frames (never a lost or merged click), and each edge carries the exact spot where it happened.
        SDL_TouchID touchDev = 0;
        Pointer ptr{float(cfg::kW), float(cfg::kH)};
        // One physical touch must produce one pointer event. Touch-mouse events are filtered by their device id, and on
        // a phone a (real) mouse cannot move the pointer while a finger is down, so the two paths never fight.
        auto mouseAllowed = [&](Uint32 which) { return which != SDL_TOUCH_MOUSEID && !(platform::isMobile() && ptr.tracking()); };
        bool perfOverlay = false;
        float frameMs[90] = {};
        int frameIdx = 0;
        while (!c.quit) {
            c.in.beginFrame();
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                switch (e.type) {
                    case SDL_QUIT: c.quit = true; break;
                    case SDL_TEXTINPUT: c.in.text += e.text.text; break;
                    case SDL_DROPFILE:
                        if (e.drop.file) {
                            if (c.in.dropped.size() < 8) c.in.dropped.push_back(e.drop.file);
                            SDL_free(e.drop.file);
                        }
                        break;
                    case SDL_MOUSEWHEEL: c.in.wheel += float(e.wheel.y) * (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.f : 1.f); break;
                    case SDL_CONTROLLERDEVICEADDED:
                        if (SDL_IsGameController(e.cdevice.which))
                            if (SDL_GameController* gc = SDL_GameControllerOpen(e.cdevice.which)) pads.push_back(gc);
                        break;
                    case SDL_CONTROLLERDEVICEREMOVED:
                        for (size_t k = 0; k < pads.size(); ++k)
                            if (SDL_GameControllerFromInstanceID(e.cdevice.which) == pads[k]) {
                                SDL_GameControllerClose(pads[k]);
                                pads.erase(pads.begin() + long(k));
                                break;
                            }
                        break;
                    case SDL_CONTROLLERBUTTONDOWN:
                        switch (e.cbutton.button) {
                            case SDL_CONTROLLER_BUTTON_A: c.in.confirm = c.in.drop = true; break;
                            case SDL_CONTROLLER_BUTTON_B:
                            case SDL_CONTROLLER_BUTTON_START:
                            case SDL_CONTROLLER_BUTTON_BACK: c.in.esc = true; break;
                            case SDL_CONTROLLER_BUTTON_X: c.in.undo = true; break;
                            case SDL_CONTROLLER_BUTTON_DPAD_UP: c.in.up = true; break;
                            case SDL_CONTROLLER_BUTTON_DPAD_DOWN: c.in.dn = c.in.drop = true; break;
                            default: break;
                        }
                        break;
                    case SDL_MOUSEMOTION:
                        hadFocus = true;
                        if (mouseAllowed(e.motion.which)) ptr.mouseMove(float(e.motion.x), float(e.motion.y));
                        break;
                    case SDL_MOUSEBUTTONDOWN:
                        hadFocus = true;
                        if (e.button.button == SDL_BUTTON_LEFT && mouseAllowed(e.button.which)) ptr.mouseDown(float(e.button.x), float(e.button.y));
                        break;
                    case SDL_MOUSEBUTTONUP:
                        if (e.button.button == SDL_BUTTON_LEFT && mouseAllowed(e.button.which)) ptr.mouseUp(float(e.button.x), float(e.button.y));
                        break;
                    case SDL_FINGERDOWN:
                    case SDL_FINGERMOTION:
                    case SDL_FINGERUP: {
                        hadFocus = true;
                        float rnx = 0.f, rny = 0.f, lx = 0.f, ly = 0.f;
                        rawTouchFor(e, rnx, rny);
                        c.gfx.windowToLogical(rnx, rny, lx, ly);
                        touchDev = e.tfinger.touchId;
                        if (e.type == SDL_FINGERDOWN) ptr.fingerDown(e.tfinger.fingerId, lx, ly);
                        else if (e.type == SDL_FINGERMOTION) ptr.fingerMotion(e.tfinger.fingerId, lx, ly);
                        else ptr.fingerUp(e.tfinger.fingerId, lx, ly);
                        break;
                    }
                    case SDL_WINDOWEVENT:
                        if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) hadFocus = true;
                        if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST && hadFocus && !shot) c.in.focusLost = true;
                        if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                            hadFocus = false;
                            ptr.cancelAll(c.in.down);  // never leave a press stuck (released off-screen: no click)
                        }
                        break;
                    case SDL_KEYDOWN:
                        hadFocus = true;
                        if (e.key.repeat) break;
                        switch (e.key.keysym.scancode) {
                            case SDL_SCANCODE_ESCAPE:
                            case SDL_SCANCODE_AC_BACK: c.in.esc = true; break;
                            case SDL_SCANCODE_BACKSPACE: c.in.backspace = true; break;
                            case SDL_SCANCODE_RETURN:
                            case SDL_SCANCODE_KP_ENTER: c.in.confirm = true; break;
                            case SDL_SCANCODE_SPACE: c.in.confirm = c.in.drop = true; break;
                            case SDL_SCANCODE_U:
                            case SDL_SCANCODE_Z: c.in.undo = true; break;
                            case SDL_SCANCODE_UP:
                            case SDL_SCANCODE_W: c.in.up = true; break;
                            case SDL_SCANCODE_DOWN:
                            case SDL_SCANCODE_S: c.in.dn = c.in.drop = true; break;
                            case SDL_SCANCODE_F3: perfOverlay = !perfOverlay; break;
                            case SDL_SCANCODE_F11:
                                c.save.fullscreen = !c.save.fullscreen;
                                c.applySettings();
                                break;
                            default: break;
                        }
                        break;
                    case SDL_APP_WILLENTERBACKGROUND:
                        c.in.focusLost = true;
                        if (!shot) c.save.store();
                        c.audio.pause(true);
                        break;
                    case SDL_APP_DIDENTERFOREGROUND: c.audio.pause(false); break;
                    case SDL_APP_TERMINATING: if (!shot) c.save.store(); break;
                    default: break;
                }
            }
            // A touch the system took away without telling us (gesture, palm, shade) must not leave the pointer stuck.
            ptr.validate([&](Pointer::FingerId id) {
                if (SDL_GetTouchDeviceType(touchDev) == SDL_TOUCH_DEVICE_INVALID) return true;  // cannot tell: assume it is there
                for (int k = 0, n = SDL_GetNumTouchFingers(touchDev); k < n; ++k)
                    if (const SDL_Finger* f = SDL_GetTouchFinger(touchDev, k))
                        if (f->id == id) return true;
                return false;
            });
            ptr.apply(c.in);
            const Uint8* ks = SDL_GetKeyboardState(nullptr);
            c.in.left = ks[SDL_SCANCODE_LEFT] || ks[SDL_SCANCODE_A];
            c.in.right = ks[SDL_SCANCODE_RIGHT] || ks[SDL_SCANCODE_D];
            for (SDL_GameController* gc : pads) {  // d-pad or left stick steers the aim
                const int ax = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX);
                if (ax < -12000 || SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) c.in.left = true;
                if (ax > 12000 || SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) c.in.right = true;
            }

            float dt;
            if (shot) {
                dt = 1.f / 60.f;  // deterministic simulated time
                if (first == SceneId::Game) scriptedInput(c.in, frame);
            } else {
                const Uint64 now = SDL_GetPerformanceCounter();
                dt = std::min(0.05f, float(double(now - last) / freq));
                last = now;
            }
            c.time += dt;

            c.gfx.fillBars(*c.theme);
            c.ui.beginFrame();
            c.ui.setMirror(false);  // the game scene turns this on for the left-handed layout
            scene->frame(c, dt);
            c.ui.endFrame();

            // Blinds transition between scenes.
            if (c.hasNext && !closing && c.save.reduceMotion) {  // reduced motion: switch scenes instantly
                c.hasNext = false;
                c.ui.resetFocus();
                scene = makeScene(c.next, c);
                c.audio.setIntensity(0.f);
                c.audio.setMood(c.next == SceneId::Game ? MusicMood::Game : MusicMood::Menu);
            }
            if (c.hasNext && !closing) {
                closing = true;
                c.audio.play(Sfx::Swipe);
            }
            if (closing) {
                cover += dt / kBlinds;
                if (cover >= 1.f) {
                    cover = 1.f;
                    c.hasNext = false;
                    closing = false;
                    c.ui.resetFocus();
                    scene = makeScene(c.next, c);
                    c.audio.setIntensity(0.f);
                    c.audio.setMood(c.next == SceneId::Game ? MusicMood::Game : MusicMood::Menu);
                }
            } else if (cover > 0.f) {
                cover = std::max(0.f, cover - dt / kBlinds);
            }
            if (cover > 0.f) c.gfx.blinds(cover, c.theme->ink);

            // Smoothed FPS counter.
            static float fpsAvg = 60.f;
            if (dt > 0.f) fpsAvg += (1.f / dt - fpsAvg) * 0.05f;
            if (c.save.showFps && !shot)
                c.gfx.number(std::to_string(int(fpsAvg + 0.5f)), 4, 472, 1, c.theme->accent, Align::Left, TextFx::Outline, c.theme->ink);

            if (perfOverlay && !shot) {  // F3: frame-time graph (bars: 0..33 ms, line = 16.7 ms)
                frameMs[frameIdx % 90] = dt * 1000.f;
                for (int k = 0; k < 90; ++k) {
                    const float ms = frameMs[(frameIdx + 1 + k) % 90];
                    const int h = std::min(40, int(ms * 1.2f));
                    c.gfx.rect(4.f + float(k) * 2.f, float(440 - h), 2, float(h), ms > 20.f ? c.theme->danger : c.theme->accent);
                }
                c.gfx.rect(4.f, 440.f - 20.f, 180, 1, c.theme->text);
                c.gfx.number(std::to_string(int(dt * 1000.f + 0.5f)) + "MS", 4, 444, 1, c.theme->text, Align::Left, TextFx::Outline, c.theme->ink);
                ++frameIdx;
            }
            ++frame;
            if (shot && frame >= opt.shotFrames) {
                if (!c.gfx.screenshot(opt.shotPath)) {
                    SDL_Log("Screenshot failed: %s", SDL_GetError());
                    exitCode = 2;
                }
                c.quit = true;
            }
            c.gfx.present();

            // Frame cap (VSync handled by the renderer when the setting is VSync).
            const int cap = c.save.fpsLimit();
            if (!shot && cap > 0) {
                const double target = 1.0 / double(cap);
                for (;;) {
                    const double el = double(SDL_GetPerformanceCounter() - last) / freq;
                    if (el >= target) break;
                    if (target - el > 0.002) SDL_Delay(1);
                }
            }
        }
        if (!shot) c.save.store();
        scene.reset();
    }
    SDL_DelEventWatch(rawTouchWatch, nullptr);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return exitCode;
}

}  // namespace liq
