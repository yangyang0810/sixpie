#define UNICODE
#define _UNICODE
#define NOMINMAX

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <mmsystem.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "sprites_data.h"
#include "sounds_data.h"

using namespace Gdiplus;

static constexpr UINT WM_TRAYICON = WM_APP + 1;
static constexpr UINT_PTR TIMER_TICK = 1;
static constexpr int FPS = 30; // Smooth 30 FPS -> ultra-low CPU (<1%) and silky motion
static constexpr float DT = 1.0f / FPS;
static constexpr int BASE_WIN_W = 248;
static constexpr int BASE_WIN_H = 264;
static constexpr int TOY_WIN_SIZE = 128;
static constexpr float MANUAL_HOLD_SEC = 30.0f * 60.0f; // 30 minutes for right-click selected states

// Menu command IDs
enum MenuCmd : UINT {
    CMD_FEED_FISH = 1001,
    CMD_FEED_TREAT,
    CMD_PET,
    CMD_MEOW,
    CMD_LASER,
    CMD_YARN,
    CMD_WAND,
    CMD_GROOM,
    CMD_STRETCH,
    CMD_LOAF,
    CMD_JUDGE,
    CMD_WATCH_MOUSE,
    CMD_TYPING,
    CMD_SLEEP,
    CMD_ZOOMIES,
    CMD_FREE_ROAM,
    CMD_SIZE_SMALL,
    CMD_SIZE_MED,
    CMD_SIZE_LARGE,
    CMD_TOPMOST,
    CMD_SOUND,
    CMD_RESET_POS,
    CMD_EXIT
};

enum class PetState {
    IDLE_SIT,
    WALK,
    ZOOMIES,
    LOAF,
    SLEEP,
    GROOM,
    STRETCH,
    JUDGE,
    WATCH_MOUSE,
    TYPING,
    PETTED,
    MEOW,
    CHASE_FISH,
    EAT_FISH,
    EAT_TREAT,
    CHASE_LASER,
    CHASE_YARN,
    PLAY_WAND,
    DRAGGED,
    FALLING
};

enum class ToyType {
    NONE,
    LASER,
    FISH,
    YARN,
    WAND
};

enum class ParticleKind {
    HEART,
    ZZZ,
    SPARKLE,
    CRUMB,
    NOTE
};

struct Particle {
    ParticleKind kind;
    float x, y;       // relative to pet window center-bottom (unscaled)
    float vx, vy;
    float life, maxLife;
    float size;
    Color color;
};

struct LayeredSurface {
    HDC memDC = nullptr;
    HBITMAP bmp = nullptr;
    HBITMAP oldBmp = nullptr;
    void* bits = nullptr;
    int w = 0, h = 0;

    void destroy() {
        if (memDC) {
            if (oldBmp) SelectObject(memDC, oldBmp);
            if (bmp) DeleteObject(bmp);
            DeleteDC(memDC);
        }
        memDC = nullptr;
        bmp = nullptr;
        oldBmp = nullptr;
        bits = nullptr;
        w = h = 0;
    }

    bool ensure(int nw, int nh) {
        if (w == nw && h == nh && memDC && bits) return true;
        destroy();
        HDC screen = GetDC(nullptr);
        memDC = CreateCompatibleDC(screen);
        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = nw;
        bmi.bmiHeader.biHeight = -nh; // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        bmp = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        ReleaseDC(nullptr, screen);
        if (!bmp || !bits) {
            destroy();
            return false;
        }
        oldBmp = (HBITMAP)SelectObject(memDC, bmp);
        w = nw;
        h = nh;
        return true;
    }

    ~LayeredSurface() { destroy(); }
};

struct App {
    HINSTANCE hInst = nullptr;
    HWND hwndPet = nullptr;
    HWND hwndToy = nullptr;
    NOTIFYICONDATAW nid = {};
    bool trayAdded = false;

    std::unique_ptr<Bitmap> sprites[SPR_COUNT];
    LayeredSurface petSurf;
    LayeredSurface toySurf;

    // Settings
    float scale = 1.0f; // 0.75, 1.0, 1.3
    bool alwaysOnTop = true;
    bool soundEnabled = true;

    // Position & Physics (screen coordinates of pet's ground-center anchor!)
    float posX = 0.0f;
    float posY = 0.0f;
    float velX = 0.0f;
    float velY = 0.0f;
    float jumpOffset = 0.0f; // positive = above ground
    float jumpVel = 0.0f;
    bool facingRight = true;

    // Procedural squash/stretch & tilt
    float squashX = 1.0f;
    float squashY = 1.0f;
    float tiltDeg = 0.0f;
    float tiltVel = 0.0f;
    float globalTime = 0.0f;

    // State machine
    PetState state = PetState::IDLE_SIT;
    float stateTimer = 0.0f;
    float stateDuration = 22.0f;
    float animTimer = 0.0f;
    float blinkTimer = 2.5f;
    bool blinking = false;
    float walkTargetX = 0.0f;
    int zoomiesLegs = 0;
    bool manualLocked = false;

    // Typing-sensing state (Bongo Cat style)
    int typePose = 0; // 0=idle, 1=left paw, 2=right paw, 3=both paws
    float typeHoldTimer = 0.0f;
    bool prevKeyDown[256] = {};
    int typeStrokeCount = 0;

    // Speech bubble
    std::wstring bubbleText;
    float bubbleTimer = 0.0f;
    float bubbleMax = 2.5f;

    // Particles
    std::vector<Particle> particles;

    // Interaction / Mouse
    bool mouseDown = false;
    bool isDragging = false;
    POINT dragStartScreen = {};
    POINT lastMouseScreen = {};
    float dragGrabOffsetX = 0.0f;
    float dragGrabOffsetY = 0.0f;
    float petRubAccum = 0.0f;
    float petRubDecay = 0.0f;
    POINT lastHoverPt = { -9999, -9999 };
    float soundCooldown = 0.0f;

    // Toy state
    ToyType toy = ToyType::NONE;
    float toyX = 0.0f, toyY = 0.0f;
    float toyVx = 0.0f, toyVy = 0.0f;
    float toyRot = 0.0f;
    float toyTimer = 0.0f;
    int yarnHits = 0;

    std::mt19937 rng{ std::random_device{}() };

    float randf(float a, float b) {
        std::uniform_real_distribution<float> d(a, b);
        return d(rng);
    }
    int randi(int a, int b) {
        std::uniform_int_distribution<int> d(a, b);
        return d(rng);
    }

    RECT getWorkArea() const {
        RECT r = { 0, 0, 1920, 1040 };
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &r, 0);
        return r;
    }

    int petWinW() const { return (int)std::round(BASE_WIN_W * scale); }
    int petWinH() const { return (int)std::round(BASE_WIN_H * scale); }

    void playSound(const uint8_t* wav, float minGap = 0.35f) {
        if (!soundEnabled || soundCooldown > 0.0f) return;
        PlaySoundW((LPCWSTR)wav, nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
        soundCooldown = minGap;
    }

    void say(const std::wstring& msg, float dur = 2.4f) {
        bubbleText = msg;
        bubbleTimer = dur;
        bubbleMax = dur;
    }

    void spawnParticle(ParticleKind kind, float x, float y, float vx, float vy, float life, float sz, Color col) {
        if (particles.size() > 36) particles.erase(particles.begin());
        particles.push_back({ kind, x, y, vx, vy, life, life, sz, col });
    }

    void spawnHearts(int count = 3) {
        for (int i = 0; i < count; ++i) {
            spawnParticle(
                ParticleKind::HEART,
                randf(-32.0f, 32.0f),
                randf(-125.0f, -85.0f),
                randf(-18.0f, 18.0f),
                randf(-42.0f, -24.0f),
                randf(1.1f, 1.7f),
                randf(11.0f, 16.0f),
                Color(255, 255, 105, 145)
            );
        }
    }

    void spawnSparkles(int count = 3) {
        for (int i = 0; i < count; ++i) {
            spawnParticle(
                ParticleKind::SPARKLE,
                randf(-45.0f, 45.0f),
                randf(-135.0f, -55.0f),
                randf(-22.0f, 22.0f),
                randf(-30.0f, -10.0f),
                randf(0.7f, 1.2f),
                randf(8.0f, 13.0f),
                Color(255, 255, 215, 70)
            );
        }
    }

    void spawnZzz() {
        spawnParticle(
            ParticleKind::ZZZ,
            facingRight ? 26.0f : -26.0f,
            -82.0f,
            facingRight ? 12.0f : -12.0f,
            -26.0f,
            2.1f,
            15.0f,
            Color(255, 110, 165, 235)
        );
    }

    void spawnCrumbs(int count = 3) {
        for (int i = 0; i < count; ++i) {
            spawnParticle(
                ParticleKind::CRUMB,
                (facingRight ? 22.0f : -22.0f) + randf(-10.0f, 10.0f),
                -42.0f + randf(-8.0f, 8.0f),
                randf(-38.0f, 38.0f),
                randf(-55.0f, -20.0f),
                randf(0.45f, 0.75f),
                randf(3.5f, 5.5f),
                Color(255, 228, 175, 105)
            );
        }
    }

    void clearToy() {
        toy = ToyType::NONE;
        if (hwndToy) ShowWindow(hwndToy, SW_HIDE);
    }

    void setState(PetState ns, float dur = 4.0f, bool lockManual = false) {
        manualLocked = lockManual;
        state = ns;
        stateTimer = 0.0f;
        stateDuration = dur;
        animTimer = 0.0f;
    }

    void triggerSquash(float sx, float sy) {
        squashX = sx;
        squashY = sy;
    }

    // Interactions
    void startPetting(bool withSpeech = true, bool lockManual = false) {
        if (toy == ToyType::LASER || toy == ToyType::WAND) clearToy();
        setState(PetState::PETTED, lockManual ? MANUAL_HOLD_SEC : 4.2f, lockManual);
        triggerSquash(1.08f, 0.92f);
        spawnHearts(4);
        playSound(SOUND_PURR, 0.7f);
        if (withSpeech) {
            static const wchar_t* msgs[] = { L"呼噜呼噜~", L"好舒服喵♥", L"再挠挠下巴~", L"咪呜~" };
            say(msgs[randi(0, 3)], 2.2f);
        }
    }

    void startMeow(bool lockManual = false) {
        setState(PetState::MEOW, lockManual ? MANUAL_HOLD_SEC : 2.0f, lockManual);
        jumpVel = 160.0f;
        triggerSquash(0.92f, 1.10f);
        playSound(SOUND_MEOW, 0.4f);
        spawnParticle(ParticleKind::NOTE, facingRight ? 28.0f : -28.0f, -120.0f,
                      facingRight ? 18.0f : -18.0f, -35.0f, 1.2f, 16.0f, Color(255, 95, 170, 240));
        static const wchar_t* msgs[] = { L"喵~!", L"咪呜~", L"铲屎官看我!", L"喵嗷~" };
        say(msgs[randi(0, 3)], 2.0f);
    }

    void startFeedFish(bool lockManual = true) {
        clearToy();
        RECT wa = getWorkArea();
        toy = ToyType::FISH;
        float offset = (posX > (wa.left + wa.right) * 0.5f) ? -randf(140.0f, 240.0f) : randf(140.0f, 240.0f);
        toyX = std::clamp(posX + offset, (float)wa.left + 80.0f, (float)wa.right - 80.0f);
        toyY = std::max((float)wa.top + 60.0f, posY - 260.0f);
        toyVx = 0.0f;
        toyVy = 0.0f;
        toyRot = randf(-25.0f, 25.0f);
        toyTimer = 0.0f;
        ShowWindow(hwndToy, SW_SHOWNOACTIVATE);
        setState(PetState::CHASE_FISH, 10.0f, lockManual);
        playSound(SOUND_CHIRP, 0.3f);
        say(L"小鱼干!!", 2.0f);
    }

    void startFeedTreat(bool lockManual = true) {
        clearToy();
        setState(PetState::EAT_TREAT, lockManual ? MANUAL_HOLD_SEC : 5.0f, lockManual);
        playSound(SOUND_MUNCH, 0.35f);
        spawnHearts(3);
        say(L"炫猫条真香~!", 2.6f);
    }

    void toggleLaser() {
        if (toy == ToyType::LASER) {
            clearToy();
            setState(PetState::IDLE_SIT, randf(18.0f, 30.0f));
            say(L"红点去哪了?", 1.8f);
            return;
        }
        clearToy();
        toy = ToyType::LASER;
        POINT pt;
        GetCursorPos(&pt);
        toyX = (float)pt.x;
        toyY = (float)pt.y;
        toyTimer = 0.0f;
        ShowWindow(hwndToy, SW_SHOWNOACTIVATE);
        setState(PetState::CHASE_LASER, MANUAL_HOLD_SEC, true);
        playSound(SOUND_CHIRP, 0.3f);
        say(L"锁定红点! (右键/ESC关闭)", 2.8f);
    }

    void startYarn(bool lockManual = true) {
        clearToy();
        RECT wa = getWorkArea();
        toy = ToyType::YARN;
        float dir = (posX > (wa.left + wa.right) * 0.5f) ? -1.0f : 1.0f;
        toyX = std::clamp(posX + dir * 160.0f, (float)wa.left + 60.0f, (float)wa.right - 60.0f);
        toyY = posY - 180.0f;
        toyVx = dir * 140.0f;
        toyVy = -120.0f;
        toyRot = 0.0f;
        toyTimer = 0.0f;
        yarnHits = 0;
        ShowWindow(hwndToy, SW_SHOWNOACTIVATE);
        setState(PetState::CHASE_YARN, lockManual ? MANUAL_HOLD_SEC : 14.0f, lockManual);
        playSound(SOUND_CHIRP, 0.3f);
        say(L"毛线球! 冲呀!", 2.0f);
    }

    void startWand(bool lockManual = true) {
        clearToy();
        toy = ToyType::WAND;
        toyX = posX + (facingRight ? 36.0f : -36.0f);
        toyY = posY - 165.0f * scale;
        toyTimer = 0.0f;
        ShowWindow(hwndToy, SW_SHOWNOACTIVATE);
        setState(PetState::PLAY_WAND, lockManual ? MANUAL_HOLD_SEC : 7.0f, lockManual);
        playSound(SOUND_CHIRP, 0.3f);
        say(L"抓羽毛!!", 2.0f);
    }

    void startGroom(bool lockManual = true) {
        clearToy();
        setState(PetState::GROOM, lockManual ? MANUAL_HOLD_SEC : 14.0f, lockManual);
        say(L"洗洗脸~", 2.0f);
    }

    void startStretch(bool lockManual = true) {
        clearToy();
        setState(PetState::STRETCH, lockManual ? MANUAL_HOLD_SEC : 9.0f, lockManual);
        say(L"伸个大懒腰~", 2.2f);
    }

    void startLoaf(bool lockManual = true) {
        clearToy();
        setState(PetState::LOAF, lockManual ? MANUAL_HOLD_SEC : 30.0f, lockManual);
        say(L"揣手手~", 2.0f);
    }

    void startJudge(bool lockManual = true) {
        clearToy();
        setState(PetState::JUDGE, lockManual ? MANUAL_HOLD_SEC : 22.0f, lockManual);
        static const wchar_t* msgs[] = { L"暗中观察...", L"两脚兽在摸鱼?", L"就这...?" };
        say(msgs[randi(0, 2)], 2.8f);
    }

    void startWatchMouse(bool lockManual = true) {
        clearToy();
        setState(PetState::WATCH_MOUSE, lockManual ? MANUAL_HOLD_SEC : randf(18.0f, 32.0f), lockManual);
        say(L"盯——鼠标在动!", 2.2f);
    }

    void flushKeyboardState() {
        for (int vk = 0; vk < 256; ++vk) {
            SHORT st = GetAsyncKeyState(vk);
            prevKeyDown[vk] = ((st & 0x8000) != 0);
        }
    }

    void startTyping(bool lockManual = true) {
        clearToy();
        typePose = 0;
        typeHoldTimer = 0.0f;
        typeStrokeCount = 0;
        flushKeyboardState();
        setState(PetState::TYPING, lockManual ? MANUAL_HOLD_SEC : 24.0f, lockManual);
        say(L"键盘就位! 你打字我跟着敲~", 2.6f);
    }

    void startSleep() {
        clearToy();
        setState(PetState::SLEEP, MANUAL_HOLD_SEC, true);
        say(L"晚安喵~ (拖动可叫醒)", 2.4f);
    }

    void startZoomies(bool lockManual = false) {
        clearToy();
        RECT wa = getWorkArea();
        zoomiesLegs = randi(2, 3);
        walkTargetX = (posX > (wa.left + wa.right) * 0.5f)
            ? randf((float)wa.left + 90.0f, (float)wa.left + 320.0f)
            : randf((float)wa.right - 320.0f, (float)wa.right - 90.0f);
        setState(PetState::ZOOMIES, lockManual ? MANUAL_HOLD_SEC : 8.0f, lockManual);
        playSound(SOUND_CHIRP, 0.3f);
        spawnSparkles(4);
        say(L"猫猫跑酷起飞!!", 2.0f);
    }

    void pickNextAutonomousState() {
        RECT wa = getWorkArea();
        int roll = randi(0, 99);
        if (roll < 22) {
            // Walk somewhere nearby on the taskbar
            float target = posX + randf(-380.0f, 380.0f);
            target = std::clamp(target, (float)wa.left + 90.0f, (float)wa.right - 90.0f);
            if (std::abs(target - posX) < 80.0f) {
                target = (posX > (wa.left + wa.right) * 0.5f) ? posX - 200.0f : posX + 200.0f;
                target = std::clamp(target, (float)wa.left + 90.0f, (float)wa.right - 90.0f);
            }
            walkTargetX = target;
            setState(PetState::WALK, 10.0f);
        } else if (roll < 46) {
            setState(PetState::IDLE_SIT, randf(20.0f, 38.0f));
        } else if (roll < 62) {
            setState(PetState::LOAF, randf(28.0f, 48.0f));
        } else if (roll < 72) {
            setState(PetState::GROOM, randf(12.0f, 20.0f));
        } else if (roll < 80) {
            setState(PetState::STRETCH, randf(8.0f, 12.0f));
        } else if (roll < 90) {
            setState(PetState::SLEEP, randf(22.0f, 36.0f));
        } else if (roll < 96) {
            setState(PetState::JUDGE, randf(18.0f, 30.0f));
            if (randi(0, 1) == 0) say(L"暗中观察...", 2.2f);
        } else {
            startZoomies(false);
        }
    }

    bool loadSprites() {
        for (int i = 0; i < SPR_COUNT; ++i) {
            HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, EMBEDDED_SPRITES[i].len);
            if (!hMem) return false;
            void* p = GlobalLock(hMem);
            std::memcpy(p, EMBEDDED_SPRITES[i].data, EMBEDDED_SPRITES[i].len);
            GlobalUnlock(hMem);

            IStream* stream = nullptr;
            if (FAILED(CreateStreamOnHGlobal(hMem, TRUE, &stream))) {
                GlobalFree(hMem);
                return false;
            }

            std::unique_ptr<Bitmap> decoded(Bitmap::FromStream(stream));
            if (!decoded || decoded->GetLastStatus() != Ok) {
                stream->Release();
                return false;
            }

            // Copy into standalone premultiplied 32-bit ARGB bitmap so stream can be freed immediately
            auto clean = std::make_unique<Bitmap>(SPRITE_SIZE, SPRITE_SIZE, PixelFormat32bppPARGB);
            {
                Graphics g(clean.get());
                g.SetCompositingMode(CompositingModeSourceCopy);
                g.DrawImage(decoded.get(), 0, 0, SPRITE_SIZE, SPRITE_SIZE);
            }
            sprites[i] = std::move(clean);
            stream->Release();
        }
        return true;
    }

    void update(float dt) {
        globalTime += dt;
        stateTimer += dt;
        animTimer += dt;
        if (soundCooldown > 0.0f) soundCooldown = std::max(0.0f, soundCooldown - dt);
        if (bubbleTimer > 0.0f) bubbleTimer = std::max(0.0f, bubbleTimer - dt);
        if (petRubDecay > 0.0f) {
            petRubDecay -= dt;
            if (petRubDecay <= 0.0f) petRubAccum = 0.0f;
        }

        // Smooth squash/stretch recovery
        squashX += (1.0f - squashX) * std::min(1.0f, dt * 11.0f);
        squashY += (1.0f - squashY) * std::min(1.0f, dt * 11.0f);

        // Smooth pendulum tilt recovery when not dragged
        if (state != PetState::DRAGGED) {
            tiltDeg += (0.0f - tiltDeg) * std::min(1.0f, dt * 10.0f);
            tiltVel = 0.0f;
        }

        // Jump arc physics
        if (jumpOffset > 0.0f || jumpVel > 0.0f) {
            jumpOffset += jumpVel * dt;
            jumpVel -= 760.0f * dt;
            if (jumpOffset <= 0.0f) {
                jumpOffset = 0.0f;
                jumpVel = 0.0f;
                triggerSquash(1.12f, 0.88f);
            }
        }

        // Blink timer
        blinkTimer -= dt;
        if (blinkTimer <= 0.0f) {
            blinking = !blinking;
            blinkTimer = blinking ? 0.16f : randf(2.4f, 5.2f);
        }

        // Update particles
        for (auto it = particles.begin(); it != particles.end();) {
            it->life -= dt;
            if (it->life <= 0.0f) {
                it = particles.erase(it);
                continue;
            }
            it->x += it->vx * dt;
            it->y += it->vy * dt;
            if (it->kind == ParticleKind::CRUMB) {
                it->vy += 190.0f * dt;
            } else if (it->kind == ParticleKind::ZZZ) {
                it->x += std::sin(globalTime * 3.0f + it->life * 4.0f) * 8.0f * dt;
            }
            ++it;
        }

        RECT wa = getWorkArea();
        float groundY = (float)wa.bottom;
        float minX = (float)wa.left + 72.0f * scale;
        float maxX = (float)wa.right - 72.0f * scale;

        // ESC key cancels laser pointer cleanly
        if (toy == ToyType::LASER && (GetAsyncKeyState(VK_ESCAPE) & 0x8000)) {
            clearToy();
            setState(PetState::IDLE_SIT, 3.0f);
            say(L"红点收起来啦", 1.6f);
        }

        // State machine logic
        switch (state) {
        case PetState::IDLE_SIT: {
            posY = groundY;
            // Look toward nearby cursor curiously
            POINT cp;
            if (GetCursorPos(&cp)) {
                float dx = (float)cp.x - posX;
                float dy = (float)cp.y - (posY - 70.0f * scale);
                if (std::abs(dx) < 260.0f && std::abs(dy) < 220.0f && std::abs(dx) > 25.0f) {
                    facingRight = (dx > 0.0f);
                }
            }
            if (stateTimer >= stateDuration) pickNextAutonomousState();
            break;
        }

        case PetState::WALK: {
            posY = groundY;
            float dx = walkTargetX - posX;
            if (std::abs(dx) < 8.0f || stateTimer >= stateDuration) {
                setState(PetState::IDLE_SIT, randf(18.0f, 34.0f));
            } else {
                facingRight = (dx > 0.0f);
                float speed = 95.0f * scale;
                posX += (facingRight ? 1.0f : -1.0f) * speed * dt;
                posX = std::clamp(posX, minX, maxX);
            }
            break;
        }

        case PetState::ZOOMIES: {
            posY = groundY;
            float dx = walkTargetX - posX;
            if (std::abs(dx) < 24.0f) {
                if (!manualLocked) --zoomiesLegs;
                if (!manualLocked && zoomiesLegs <= 0) {
                    triggerSquash(1.14f, 0.86f);
                    setState(PetState::IDLE_SIT, randf(20.0f, 34.0f));
                    say(L"呼呼~跑累了", 1.8f);
                } else {
                    walkTargetX = (posX > (wa.left + wa.right) * 0.5f)
                        ? randf(minX + 20.0f, minX + 260.0f)
                        : randf(maxX - 260.0f, maxX - 20.0f);
                    jumpVel = 220.0f;
                    spawnSparkles(2);
                }
            } else {
                facingRight = (dx > 0.0f);
                float speed = 340.0f * scale;
                posX += (facingRight ? 1.0f : -1.0f) * speed * dt;
                posX = std::clamp(posX, minX, maxX);
                if (randi(0, 22) == 0 && jumpOffset == 0.0f) {
                    jumpVel = 180.0f;
                    spawnSparkles(1);
                }
            }
            if (stateTimer >= stateDuration) setState(PetState::IDLE_SIT, randf(18.0f, 32.0f));
            break;
        }

        case PetState::LOAF:
        case PetState::JUDGE:
        case PetState::MEOW: {
            posY = groundY;
            if (state == PetState::MEOW && manualLocked && std::fmod(stateTimer, 2.8f) < dt && stateTimer > 1.0f) {
                spawnParticle(ParticleKind::NOTE, facingRight ? 28.0f : -28.0f, -120.0f,
                              facingRight ? 18.0f : -18.0f, -35.0f, 1.2f, 16.0f, Color(255, 95, 170, 240));
            }
            if (stateTimer >= stateDuration) pickNextAutonomousState();
            break;
        }

        case PetState::WATCH_MOUSE: {
            posY = groundY;
            POINT cp;
            if (GetCursorPos(&cp)) {
                float dx = (float)cp.x - posX;
                if (std::abs(dx) > 12.0f) {
                    facingRight = (dx > 0.0f);
                }
            }
            if (stateTimer >= stateDuration) pickNextAutonomousState();
            break;
        }

        case PetState::TYPING: {
            posY = groundY;
            if (typeHoldTimer > 0.0f) {
                typeHoldTimer -= dt;
                if (typeHoldTimer <= 0.0f) typePose = 0;
            }

            static const int LEFT_KEYS[] = {
                'Q','W','E','R','T','A','S','D','F','G','Z','X','C','V','B',
                '1','2','3','4','5', VK_TAB, VK_OEM_3
            };
            static const int RIGHT_KEYS[] = {
                'Y','U','I','O','P','H','J','K','L','N','M',
                '6','7','8','9','0', VK_BACK,
                VK_OEM_MINUS, VK_OEM_PLUS, VK_OEM_4, VK_OEM_6,
                VK_OEM_1, VK_OEM_7, VK_OEM_COMMA, VK_OEM_PERIOD, VK_OEM_2
            };
            static const int BOTH_KEYS[] = { VK_SPACE, VK_RETURN };

            auto checkGroup = [&](const int* keys, int count) -> bool {
                bool hit = false;
                for (int i = 0; i < count; ++i) {
                    int vk = keys[i];
                    SHORT st = GetAsyncKeyState(vk);
                    bool down = (st & 0x8000) != 0;
                    if ((st & 0x0001) != 0 || (down && !prevKeyDown[vk])) {
                        hit = true;
                    }
                    prevKeyDown[vk] = down;
                }
                return hit;
            };

            bool hitBoth = checkGroup(BOTH_KEYS, (int)(sizeof(BOTH_KEYS) / sizeof(int)));
            bool hitLeft = checkGroup(LEFT_KEYS, (int)(sizeof(LEFT_KEYS) / sizeof(int)));
            bool hitRight = checkGroup(RIGHT_KEYS, (int)(sizeof(RIGHT_KEYS) / sizeof(int)));

            int newPose = 0;
            if (hitBoth || (hitLeft && hitRight)) newPose = 3;
            else if (hitLeft) newPose = 1;
            else if (hitRight) newPose = 2;

            if (newPose != 0) {
                if (newPose != 3 && newPose == typePose && typeHoldTimer > 0.02f) {
                    newPose = (newPose == 1) ? 2 : 1;
                }
                typePose = newPose;
                typeHoldTimer = 0.14f;
                ++typeStrokeCount;
                if (newPose == 3) {
                    triggerSquash(1.06f, 0.94f);
                    spawnSparkles(1);
                } else {
                    triggerSquash(1.03f, 0.97f);
                    if (typeStrokeCount % 16 == 0) {
                        spawnParticle(ParticleKind::NOTE, randf(-22.0f, 22.0f), -122.0f,
                                      randf(-16.0f, 16.0f), -34.0f, 1.0f, 14.0f, Color(255, 95, 170, 240));
                    }
                }
            }
            if (stateTimer >= stateDuration) pickNextAutonomousState();
            break;
        }

        case PetState::GROOM: {
            posY = groundY;
            if (stateTimer >= stateDuration) {
                spawnSparkles(3);
                pickNextAutonomousState();
            }
            break;
        }

        case PetState::STRETCH: {
            posY = groundY;
            if (stateTimer >= stateDuration) pickNextAutonomousState();
            break;
        }

        case PetState::SLEEP: {
            posY = groundY;
            if (std::fmod(stateTimer, 1.45f) < dt) {
                spawnZzz();
            }
            if (stateTimer >= stateDuration) {
                setState(PetState::STRETCH, 9.0f);
                say(L"睡醒啦~", 1.8f);
            }
            break;
        }

        case PetState::PETTED: {
            posY = groundY;
            if (std::fmod(stateTimer, 1.15f) < dt) {
                spawnHearts(1);
            }
            if (stateTimer >= stateDuration) {
                setState(PetState::IDLE_SIT, randf(18.0f, 32.0f));
            }
            break;
        }

        case PetState::CHASE_FISH: {
            posY = groundY;
            // Fish falls onto taskbar
            toyTimer += dt;
            if (toyY < groundY - 22.0f) {
                toyVy += 680.0f * dt;
                toyY += toyVy * dt;
                if (toyY >= groundY - 22.0f) {
                    toyY = groundY - 22.0f;
                    toyVy = -toyVy * 0.35f;
                    if (std::abs(toyVy) < 40.0f) toyVy = 0.0f;
                }
            }
            float dx = toyX - posX;
            facingRight = (dx > 0.0f);
            if (std::abs(dx) > 48.0f * scale) {
                posX += (facingRight ? 1.0f : -1.0f) * 230.0f * scale * dt;
                posX = std::clamp(posX, minX, maxX);
            } else if (toyY >= groundY - 34.0f) {
                bool keepLock = manualLocked;
                setState(PetState::EAT_FISH, keepLock ? MANUAL_HOLD_SEC : 5.0f, keepLock);
                playSound(SOUND_MUNCH, 0.35f);
                say(L"咔嚓咔嚓~真香!", 2.4f);
            }
            if (stateTimer >= stateDuration) {
                clearToy();
                setState(PetState::IDLE_SIT, randf(18.0f, 30.0f));
            }
            break;
        }

        case PetState::EAT_FISH: {
            posY = groundY;
            if (stateTimer > 1.2f && toy == ToyType::FISH) {
                // Cat picked up the fish into its paws (eat_fish sprite shows it!)
                clearToy();
            }
            if (std::fmod(stateTimer, 0.75f) < dt) {
                spawnCrumbs(2);
                if (stateTimer < 3.2f) playSound(SOUND_MUNCH, 0.45f);
            }
            if (std::fmod(stateTimer, 1.5f) < dt) spawnHearts(1);
            if (stateTimer >= stateDuration) {
                clearToy();
                spawnHearts(3);
                setState(PetState::GROOM, 12.0f);
                say(L"吃饱舔舔嘴~", 2.0f);
            }
            break;
        }

        case PetState::EAT_TREAT: {
            posY = groundY;
            if (std::fmod(stateTimer, 1.0f) < dt) {
                spawnHearts(1);
                if (stateTimer < 3.4f) playSound(SOUND_MUNCH, 0.55f);
            }
            if (stateTimer >= stateDuration) {
                setState(PetState::GROOM, 12.0f);
                say(L"还想再吃一根~", 2.2f);
            }
            break;
        }

        case PetState::CHASE_LASER: {
            posY = groundY;
            toyTimer += dt;
            POINT cp;
            if (GetCursorPos(&cp)) {
                toyX += ((float)cp.x - toyX) * std::min(1.0f, dt * 22.0f);
                toyY += ((float)cp.y - toyY) * std::min(1.0f, dt * 22.0f);
            }
            float dx = toyX - posX;
            if (std::abs(dx) > 12.0f) facingRight = (dx > 0.0f);
            if (std::abs(dx) > 38.0f * scale) {
                float speed = (std::abs(dx) > 160.0f) ? 310.0f * scale : 190.0f * scale;
                posX += (facingRight ? 1.0f : -1.0f) * speed * dt;
                posX = std::clamp(posX, minX, maxX);
            } else if (jumpOffset == 0.0f && randi(0, 26) == 0) {
                jumpVel = 240.0f;
                spawnSparkles(2);
                playSound(SOUND_CHIRP, 0.8f);
            }
            if (stateTimer >= stateDuration) {
                clearToy();
                setState(PetState::IDLE_SIT, randf(18.0f, 32.0f));
            }
            break;
        }

        case PetState::CHASE_YARN: {
            posY = groundY;
            toyTimer += dt;
            // Yarn ball physics
            toyVy += 680.0f * dt;
            toyX += toyVx * dt;
            toyY += toyVy * dt;
            toyRot += toyVx * dt * 1.4f;
            if (toyY >= groundY - 26.0f) {
                toyY = groundY - 26.0f;
                toyVy = -toyVy * 0.58f;
                if (std::abs(toyVy) < 45.0f) toyVy = 0.0f;
                toyVx *= (1.0f - 1.3f * dt);
            }
            if (toyX < wa.left + 32.0f) {
                toyX = (float)wa.left + 32.0f;
                toyVx = std::abs(toyVx) * 0.8f;
            } else if (toyX > wa.right - 32.0f) {
                toyX = (float)wa.right - 32.0f;
                toyVx = -std::abs(toyVx) * 0.8f;
            }

            float dx = toyX - posX;
            facingRight = (dx > 0.0f);
            if (std::abs(dx) > 46.0f * scale) {
                posX += (facingRight ? 1.0f : -1.0f) * 265.0f * scale * dt;
                posX = std::clamp(posX, minX, maxX);
            } else if (toyY > groundY - 95.0f) {
                // Bat the yarn ball!
                float batDir = (posX > (wa.left + wa.right) * 0.5f) ? -1.0f : 1.0f;
                if (randi(0, 2) == 0) batDir = -batDir;
                toyVx = batDir * randf(260.0f, 410.0f);
                toyVy = -randf(240.0f, 360.0f);
                jumpVel = 175.0f;
                spawnSparkles(3);
                if (stateTimer < 8.0f) playSound(SOUND_CHIRP, 0.7f);
                ++yarnHits;
                if (!manualLocked && yarnHits >= 5) {
                    clearToy();
                    setState(PetState::IDLE_SIT, randf(18.0f, 32.0f));
                    say(L"毛线球被我打飞啦!", 2.2f);
                }
            }
            if (stateTimer >= stateDuration) {
                clearToy();
                setState(PetState::IDLE_SIT, randf(18.0f, 32.0f));
            }
            break;
        }

        case PetState::PLAY_WAND: {
            posY = groundY;
            toyTimer += dt;
            toyX = posX + std::sin(toyTimer * 4.2f) * 52.0f * scale;
            toyY = posY - (168.0f + std::cos(toyTimer * 6.0f) * 18.0f) * scale;
            facingRight = (toyX >= posX);
            if (jumpOffset == 0.0f && std::fmod(toyTimer, 1.35f) < dt) {
                jumpVel = 195.0f;
                spawnSparkles(2);
                if (stateTimer < 6.0f) playSound(SOUND_CHIRP, 0.8f);
            }
            if (stateTimer >= stateDuration) {
                clearToy();
                spawnHearts(2);
                setState(PetState::IDLE_SIT, randf(18.0f, 32.0f));
                say(L"抓到了抓到了!", 2.0f);
            }
            break;
        }

        case PetState::DRAGGED: {
            // Damped spring pendulum based on horizontal drag velocity
            float springK = 85.0f;
            float damp = 9.0f;
            float acc = -springK * tiltDeg - damp * tiltVel;
            tiltVel += acc * dt;
            tiltDeg += tiltVel * dt;
            tiltDeg = std::clamp(tiltDeg, -34.0f, 34.0f);
            break;
        }

        case PetState::FALLING: {
            velY += 1350.0f * dt;
            posX += velX * dt;
            posY += velY * dt;
            velX *= (1.0f - 2.0f * dt);
            posX = std::clamp(posX, minX, maxX);
            if (posY >= groundY) {
                posY = groundY;
                velX = 0.0f;
                velY = 0.0f;
                triggerSquash(1.18f, 0.82f);
                setState(PetState::IDLE_SIT, randf(18.0f, 32.0f));
                say(L"稳稳落地!", 1.6f);
            }
            break;
        }
        }
    }

    SpriteId currentSprite() const {
        switch (state) {
        case PetState::IDLE_SIT: {
            if (blinking) return SPR_SIT_BLINK;
            // Look up if cursor is above and near Sixpie
            POINT cp;
            if (GetCursorPos(&cp)) {
                float dx = (float)cp.x - posX;
                float dy = (float)cp.y - (posY - 85.0f * scale);
                if (std::abs(dx) < 220.0f && dy < -35.0f && dy > -260.0f) {
                    return SPR_SIT_LOOKUP;
                }
            }
            return SPR_SIT_IDLE;
        }
        case PetState::WALK: {
            static const SpriteId wf[4] = { SPR_WALK_1, SPR_WALK_2, SPR_WALK_3, SPR_WALK_4 };
            return wf[((int)(animTimer * 7.5f)) % 4];
        }
        case PetState::ZOOMIES: {
            if (jumpOffset > 10.0f) return SPR_POUNCE;
            return (((int)(animTimer * 10.0f)) % 2 == 0) ? SPR_RUN : SPR_WALK_1;
        }
        case PetState::LOAF:
            return SPR_LOAF;
        case PetState::SLEEP:
            return (((int)(animTimer * 1.1f)) % 2 == 0) ? SPR_SLEEP_1 : SPR_SLEEP_2;
        case PetState::GROOM: {
            float cyc = std::fmod(animTimer, 4.8f);
            if (cyc > 3.6f) return SPR_GROOM_PROUD;
            return (((int)(animTimer * 2.2f)) % 2 == 0) ? SPR_GROOM_PAW : SPR_GROOM_FACE;
        }
        case PetState::STRETCH: {
            float cyc = std::fmod(animTimer, 5.2f);
            return (cyc < 2.8f) ? SPR_STRETCH : SPR_YAWN;
        }
        case PetState::JUDGE:
            return SPR_JUDGE;
        case PetState::WATCH_MOUSE:
            return blinking ? SPR_SIT_BLINK : SPR_SIT_LOOKUP;
        case PetState::TYPING:
            if (typePose == 1) return SPR_TYPE_LEFT;
            if (typePose == 2) return SPR_TYPE_RIGHT;
            if (typePose == 3) return SPR_TYPE_BOTH;
            return SPR_TYPE_IDLE;
        case PetState::PETTED:
            return (((int)(animTimer * 2.8f)) % 2 == 0) ? SPR_PET_HAPPY : SPR_PET_PURR;
        case PetState::MEOW:
            return SPR_MEOW;
        case PetState::CHASE_FISH: {
            static const SpriteId wf[4] = { SPR_WALK_1, SPR_WALK_2, SPR_WALK_3, SPR_WALK_4 };
            return (std::abs(toyX - posX) > 120.0f) ? SPR_RUN : wf[((int)(animTimer * 9.0f)) % 4];
        }
        case PetState::EAT_FISH: {
            if (stateTimer < 1.1f) return SPR_EAT_SNIFF;
            return (((int)(animTimer * 3.0f)) % 2 == 0) ? SPR_EAT_FISH : SPR_EAT_CHEW;
        }
        case PetState::EAT_TREAT:
            return (((int)(animTimer * 3.0f)) % 2 == 0) ? SPR_EAT_FISH : SPR_EAT_CHEW;
        case PetState::CHASE_LASER: {
            if (jumpOffset > 8.0f) return SPR_POUNCE;
            if (std::abs(toyX - posX) > 42.0f * scale) {
                return (((int)(animTimer * 9.0f)) % 2 == 0) ? SPR_RUN : SPR_WALK_3;
            }
            return (toyY < posY - 120.0f * scale) ? SPR_SWAT : SPR_POUNCE;
        }
        case PetState::CHASE_YARN: {
            if (jumpOffset > 8.0f) return SPR_POUNCE;
            return (((int)(animTimer * 9.0f)) % 2 == 0) ? SPR_RUN : SPR_WALK_1;
        }
        case PetState::PLAY_WAND:
            return (jumpOffset > 12.0f || ((int)(animTimer * 3.6f)) % 2 == 0) ? SPR_SWAT : SPR_SIT_LOOKUP;
        case PetState::DRAGGED:
            return (((int)(animTimer * 4.5f)) % 2 == 0) ? SPR_SCRUFF_1 : SPR_SCRUFF_2;
        case PetState::FALLING:
            return SPR_SCRUFF_2;
        }
        return SPR_SIT_IDLE;
    }

    void drawHeart(Graphics& g, float cx, float cy, float sz, Color col) {
        GraphicsPath path;
        float r = sz * 0.5f;
        path.AddBezier(cx, cy + r * 0.9f, cx - r * 1.4f, cy + r * 0.1f, cx - r * 1.1f, cy - r * 0.95f, cx, cy - r * 0.25f);
        path.AddBezier(cx, cy - r * 0.25f, cx + r * 1.1f, cy - r * 0.95f, cx + r * 1.4f, cy + r * 0.1f, cx, cy + r * 0.9f);
        SolidBrush br(col);
        g.FillPath(&br, &path);
    }

    void drawSparkle(Graphics& g, float cx, float cy, float sz, Color col) {
        PointF pts[8];
        for (int i = 0; i < 8; ++i) {
            float a = i * 3.1415926f * 0.25f;
            float rad = (i % 2 == 0) ? sz * 0.65f : sz * 0.22f;
            pts[i] = PointF(cx + std::cos(a) * rad, cy + std::sin(a) * rad);
        }
        SolidBrush br(col);
        g.FillPolygon(&br, pts, 8);
    }

    void drawRoundedRect(Graphics& g, RectF r, float rad, const Brush* fill, const Pen* stroke) {
        GraphicsPath p;
        float d = rad * 2.0f;
        p.AddArc(r.X, r.Y, d, d, 180, 90);
        p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
        p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
        p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
        p.CloseFigure();
        if (fill) g.FillPath(fill, &p);
        if (stroke) g.DrawPath(stroke, &p);
    }

    void renderPet() {
        int W = petWinW();
        int H = petWinH();
        if (!petSurf.ensure(W, H)) return;
        std::memset(petSurf.bits, 0, (size_t)W * H * 4);

        Graphics g(petSurf.memDC);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);

        float cx = W * 0.5f;
        float baseY = H - 14.0f * scale;

        // 1. Soft ground shadow (hidden while dragged or high falling)
        if (state != PetState::DRAGGED && state != PetState::FALLING) {
            float shScale = std::max(0.45f, 1.0f - jumpOffset / 160.0f);
            float sw = 96.0f * scale * shScale;
            float sh = 18.0f * scale * shScale;
            int shAlpha = (int)(58.0f * shScale);
            SolidBrush shBrush(Color(shAlpha, 40, 28, 22));
            g.FillEllipse(&shBrush, cx - sw * 0.5f, baseY - sh * 0.5f, sw, sh);
        }

        // 2. Compute lively breathing + purr vibration + squash-stretch transform
        SpriteId sid = currentSprite();
        float breathRate = (state == PetState::SLEEP) ? 1.8f : 3.2f;
        float breathAmp = (state == PetState::SLEEP) ? 0.032f : 0.018f;
        float bWave = std::sin(globalTime * breathRate);
        float sx = squashX * (1.0f - bWave * breathAmp * 0.6f);
        float sy = squashY * (1.0f + bWave * breathAmp);

        float purrShakeX = (state == PetState::PETTED) ? std::sin(globalTime * 42.0f) * 1.4f * scale : 0.0f;

        // Sprites are authored facing right (except front-facing / keyboard poses)
        bool flip = !facingRight;
        if (sid == SPR_JUDGE || sid == SPR_SCRUFF_1 || sid == SPR_SCRUFF_2 ||
            sid == SPR_TYPE_IDLE || sid == SPR_TYPE_LEFT || sid == SPR_TYPE_RIGHT || sid == SPR_TYPE_BOTH) {
            flip = false;
        }

        float drawSize = SPRITE_SIZE * scale;
        GraphicsState gs = g.Save();
        if (state == PetState::DRAGGED) {
            // Pivot near top scruff
            g.TranslateTransform(cx + purrShakeX, baseY - drawSize * 0.86f);
            g.RotateTransform(tiltDeg);
            g.ScaleTransform(flip ? -sx : sx, sy);
            g.DrawImage(sprites[sid].get(), -drawSize * 0.5f, -drawSize * 0.08f, drawSize, drawSize);
        } else {
            // Pivot at ground paws
            g.TranslateTransform(cx + purrShakeX, baseY - jumpOffset * scale);
            g.RotateTransform(tiltDeg);
            g.ScaleTransform(flip ? -sx : sx, sy);
            g.DrawImage(sprites[sid].get(), -drawSize * 0.5f, -drawSize + 8.0f * scale, drawSize, drawSize);
        }
        g.Restore(gs);

        // 3. Draw floating particles
        FontFamily ff(L"Microsoft YaHei UI");
        for (const auto& p : particles) {
            float t = std::clamp(p.life / p.maxLife, 0.0f, 1.0f);
            BYTE a = (BYTE)(std::min(1.0f, t * 2.2f) * 245.0f);
            Color c(a, p.color.GetR(), p.color.GetG(), p.color.GetB());
            float px = cx + p.x * scale;
            float py = baseY + p.y * scale;
            float psz = p.size * scale * (0.75f + 0.35f * (1.0f - t));
            if (p.kind == ParticleKind::HEART) {
                drawHeart(g, px, py, psz, c);
            } else if (p.kind == ParticleKind::SPARKLE) {
                drawSparkle(g, px, py, psz, c);
            } else if (p.kind == ParticleKind::CRUMB) {
                SolidBrush br(c);
                g.FillEllipse(&br, px - psz * 0.5f, py - psz * 0.5f, psz, psz);
            } else if (p.kind == ParticleKind::ZZZ) {
                Font f(&ff, psz, FontStyleBold, UnitPixel);
                SolidBrush br(c);
                g.DrawString(L"Z", -1, &f, PointF(px, py), &br);
            } else if (p.kind == ParticleKind::NOTE) {
                Font f(&ff, psz, FontStyleBold, UnitPixel);
                SolidBrush br(c);
                g.DrawString(L"♪", -1, &f, PointF(px, py), &br);
            }
        }

        // 4. Draw cute speech bubble at top
        if (bubbleTimer > 0.0f && !bubbleText.empty()) {
            float fade = std::min(1.0f, bubbleTimer * 2.5f);
            BYTE ba = (BYTE)(fade * 240.0f);
            BYTE ta = (BYTE)(fade * 255.0f);
            Font font(&ff, 13.0f * scale, FontStyleBold, UnitPixel);
            RectF layout(0, 0, (float)W - 16.0f, 40.0f);
            RectF bounds;
            g.MeasureString(bubbleText.c_str(), -1, &font, layout, &bounds);

            float padX = 11.0f * scale;
            float padY = 6.0f * scale;
            float bw = std::min((float)W - 10.0f, bounds.Width + padX * 2.0f);
            float bh = bounds.Height + padY * 2.0f;
            float bx = (W - bw) * 0.5f;
            float by = 8.0f * scale;

            SolidBrush bg(Color(ba, 255, 250, 240));
            Pen border(Color(ba, 96, 66, 50), 1.6f * scale);
            drawRoundedRect(g, RectF(bx, by, bw, bh), 10.0f * scale, &bg, &border);

            // Little pointer triangle
            PointF tri[3] = {
                PointF(cx - 5.0f * scale, by + bh - 1.0f),
                PointF(cx + 5.0f * scale, by + bh - 1.0f),
                PointF(cx, by + bh + 6.0f * scale)
            };
            g.FillPolygon(&bg, tri, 3);

            SolidBrush textBr(Color(ta, 74, 48, 36));
            StringFormat sf;
            sf.SetAlignment(StringAlignmentCenter);
            sf.SetLineAlignment(StringAlignmentCenter);
            g.DrawString(bubbleText.c_str(), -1, &font, RectF(bx, by, bw, bh), &sf, &textBr);
        }

        // Push to layered window
        int winX = (int)std::round(posX - W * 0.5f);
        int winY = (int)std::round(posY - (H - 14.0f * scale));
        POINT ptDst = { winX, winY };
        SIZE sz = { W, H };
        POINT ptSrc = { 0, 0 };
        BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        HDC screenDC = GetDC(nullptr);
        UpdateLayeredWindow(hwndPet, screenDC, &ptDst, &sz, petSurf.memDC, &ptSrc, 0, &blend, ULW_ALPHA);
        ReleaseDC(nullptr, screenDC);
    }

    void renderToy() {
        if (toy == ToyType::NONE || !hwndToy) return;
        const int S = TOY_WIN_SIZE;
        if (!toySurf.ensure(S, S)) return;
        std::memset(toySurf.bits, 0, (size_t)S * S * 4);

        Graphics g(toySurf.memDC);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        float c = S * 0.5f;

        if (toy == ToyType::LASER) {
            float pulse = 1.0f + 0.16f * std::sin(globalTime * 16.0f);
            SolidBrush glow1(Color(45, 255, 30, 30));
            SolidBrush glow2(Color(115, 255, 45, 45));
            SolidBrush core(Color(245, 255, 220, 220));
            float r1 = 22.0f * pulse;
            float r2 = 11.0f * pulse;
            float r3 = 4.5f;
            g.FillEllipse(&glow1, c - r1, c - r1, r1 * 2, r1 * 2);
            g.FillEllipse(&glow2, c - r2, c - r2, r2 * 2, r2 * 2);
            g.FillEllipse(&core, c - r3, c - r3, r3 * 2, r3 * 2);
        } else if (toy == ToyType::FISH) {
            GraphicsState gs = g.Save();
            g.TranslateTransform(c, c);
            g.RotateTransform(toyRot);
            // Cute golden dried fish (小鱼干)
            SolidBrush body(Color(255, 232, 178, 108));
            SolidBrush fin(Color(255, 210, 145, 82));
            Pen outline(Color(255, 92, 58, 36), 2.2f);
            PointF tail[3] = { PointF(-15, 0), PointF(-28, -11), PointF(-28, 11) };
            g.FillPolygon(&fin, tail, 3);
            g.DrawPolygon(&outline, tail, 3);
            g.FillEllipse(&body, -18.0f, -10.0f, 38.0f, 20.0f);
            g.DrawEllipse(&outline, -18.0f, -10.0f, 38.0f, 20.0f);
            SolidBrush eye(Color(255, 60, 40, 30));
            g.FillEllipse(&eye, 10.0f, -4.0f, 4.0f, 4.0f);
            g.DrawArc(&outline, -4.0f, -5.0f, 8.0f, 10.0f, -60, 120);
            g.DrawArc(&outline, -11.0f, -4.0f, 7.0f, 8.0f, -60, 120);
            g.Restore(gs);
        } else if (toy == ToyType::YARN) {
            GraphicsState gs = g.Save();
            g.TranslateTransform(c, c);
            g.RotateTransform(toyRot);
            float r = 22.0f;
            SolidBrush ball(Color(255, 238, 108, 132));
            Pen dark(Color(255, 138, 42, 62), 2.2f);
            Pen thread(Color(200, 255, 185, 198), 2.0f);
            g.FillEllipse(&ball, -r, -r, r * 2, r * 2);
            g.DrawArc(&thread, -16.0f, -18.0f, 32.0f, 24.0f, 15, 150);
            g.DrawArc(&thread, -18.0f, -6.0f, 34.0f, 22.0f, 190, 150);
            g.DrawArc(&thread, -10.0f, -20.0f, 22.0f, 38.0f, -70, 140);
            g.DrawEllipse(&dark, -r, -r, r * 2, r * 2);
            g.Restore(gs);
        } else if (toy == ToyType::WAND) {
            // Dangling colorful feather teaser wand
            Pen stringPen(Color(210, 180, 150, 115), 2.0f);
            g.DrawLine(&stringPen, c, 0.0f, c, c - 8.0f);
            SolidBrush bell(Color(255, 250, 208, 70));
            Pen bellOut(Color(255, 145, 95, 25), 1.8f);
            g.FillEllipse(&bell, c - 6.0f, c - 10.0f, 12.0f, 12.0f);
            g.DrawEllipse(&bellOut, c - 6.0f, c - 10.0f, 12.0f, 12.0f);
            // 3 colorful feathers
            float sway = std::sin(globalTime * 8.0f) * 10.0f;
            Color fcols[3] = { Color(240, 255, 115, 155), Color(240, 105, 205, 250), Color(240, 255, 205, 95) };
            float angs[3] = { -26.0f + sway, sway * 0.6f, 26.0f + sway };
            for (int i = 0; i < 3; ++i) {
                GraphicsState gs = g.Save();
                g.TranslateTransform(c, c + 2.0f);
                g.RotateTransform(angs[i]);
                SolidBrush fb(fcols[i]);
                g.FillEllipse(&fb, -7.0f, 0.0f, 14.0f, 34.0f);
                Pen stem(Color(180, 255, 255, 255), 1.3f);
                g.DrawLine(&stem, 0.0f, 2.0f, 0.0f, 30.0f);
                g.Restore(gs);
            }
        }

        POINT ptDst = { (int)std::round(toyX - S * 0.5f), (int)std::round(toyY - S * 0.5f) };
        SIZE sz = { S, S };
        POINT ptSrc = { 0, 0 };
        BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        HDC screenDC = GetDC(nullptr);
        UpdateLayeredWindow(hwndToy, screenDC, &ptDst, &sz, toySurf.memDC, &ptSrc, 0, &blend, ULW_ALPHA);
        ReleaseDC(nullptr, screenDC);
    }

    void applyTopMost() {
        HWND insertAfter = alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST;
        SetWindowPos(hwndPet, insertAfter, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        if (hwndToy) {
            SetWindowPos(hwndToy, insertAfter, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }

    void showContextMenu(HWND owner) {
        HMENU hMenu = CreatePopupMenu();
        HMENU hInteract = CreatePopupMenu();
        HMENU hToys = CreatePopupMenu();
        HMENU hPoses = CreatePopupMenu();
        HMENU hSettings = CreatePopupMenu();
        HMENU hSize = CreatePopupMenu();

        // 1. 喂食与互动
        AppendMenuW(hInteract, MF_STRING | (manualLocked && (state == PetState::CHASE_FISH || state == PetState::EAT_FISH) ? MF_CHECKED : 0), CMD_FEED_FISH, L"🐟 喂小鱼干");
        AppendMenuW(hInteract, MF_STRING | (manualLocked && state == PetState::EAT_TREAT ? MF_CHECKED : 0), CMD_FEED_TREAT, L"🥫 喂猫条");
        AppendMenuW(hInteract, MF_STRING | (manualLocked && state == PetState::PETTED ? MF_CHECKED : 0), CMD_PET, L"🤚 摸头 / 挠下巴");
        AppendMenuW(hInteract, MF_STRING | (manualLocked && state == PetState::MEOW ? MF_CHECKED : 0), CMD_MEOW, L"🗣️ 喵喵叫");

        // 2. 玩具玩耍
        AppendMenuW(hToys, MF_STRING | (toy == ToyType::LASER ? MF_CHECKED : 0), CMD_LASER, L"🔴 逗猫激光笔");
        AppendMenuW(hToys, MF_STRING | (manualLocked && state == PetState::CHASE_YARN ? MF_CHECKED : 0), CMD_YARN, L"🧶 丢毛线球");
        AppendMenuW(hToys, MF_STRING | (manualLocked && state == PetState::PLAY_WAND ? MF_CHECKED : 0), CMD_WAND, L"🪶 逗猫棒");

        // 3. 姿态与状态
        AppendMenuW(hPoses, MF_STRING | (manualLocked && state == PetState::TYPING ? MF_CHECKED : 0), CMD_TYPING, L"⌨️ 陪你打字");
        AppendMenuW(hPoses, MF_STRING | (manualLocked && state == PetState::WATCH_MOUSE ? MF_CHECKED : 0), CMD_WATCH_MOUSE, L"🖱️ 乖巧盯鼠标");
        AppendMenuW(hPoses, MF_STRING | (manualLocked && state == PetState::LOAF ? MF_CHECKED : 0), CMD_LOAF, L"🍞 揣手手");
        AppendMenuW(hPoses, MF_STRING | (manualLocked && state == PetState::JUDGE ? MF_CHECKED : 0), CMD_JUDGE, L"👀 眯眼暗中观察");
        AppendMenuW(hPoses, MF_STRING | (manualLocked && state == PetState::SLEEP ? MF_CHECKED : 0), CMD_SLEEP, L"💤 哄睡觉");
        AppendMenuW(hPoses, MF_STRING | (manualLocked && state == PetState::GROOM ? MF_CHECKED : 0), CMD_GROOM, L"🐾 舔毛洗脸");
        AppendMenuW(hPoses, MF_STRING | (manualLocked && state == PetState::STRETCH ? MF_CHECKED : 0), CMD_STRETCH, L"🥱 伸懒腰打哈欠");
        AppendMenuW(hPoses, MF_STRING | (manualLocked && state == PetState::ZOOMIES ? MF_CHECKED : 0), CMD_ZOOMIES, L"⚡ 猫猫跑酷");

        // 4. 设置
        AppendMenuW(hSize, MF_STRING | (scale < 0.85f ? MF_CHECKED : 0), CMD_SIZE_SMALL, L"小号 (75%)");
        AppendMenuW(hSize, MF_STRING | (scale >= 0.85f && scale <= 1.15f ? MF_CHECKED : 0), CMD_SIZE_MED, L"标准 (100%)");
        AppendMenuW(hSize, MF_STRING | (scale > 1.15f ? MF_CHECKED : 0), CMD_SIZE_LARGE, L"大号 (130%)");

        AppendMenuW(hSettings, MF_POPUP, (UINT_PTR)hSize, L"📏 体型大小");
        AppendMenuW(hSettings, MF_STRING | (alwaysOnTop ? MF_CHECKED : 0), CMD_TOPMOST, L"📌 窗口置顶");
        AppendMenuW(hSettings, MF_STRING | (soundEnabled ? MF_CHECKED : 0), CMD_SOUND, L"🔊 音效开关");
        AppendMenuW(hSettings, MF_STRING, CMD_RESET_POS, L"🏠 回到右下角");

        // 精简的一级目录
        AppendMenuW(hMenu, MF_POPUP, (UINT_PTR)hInteract, L"🍖 喂食与互动");
        AppendMenuW(hMenu, MF_POPUP, (UINT_PTR)hToys, L"🎾 玩具玩耍");
        AppendMenuW(hMenu, MF_POPUP, (UINT_PTR)hPoses, L"🐱 姿态与状态");
        AppendMenuW(hMenu, MF_STRING | (!manualLocked ? MF_CHECKED : 0), CMD_FREE_ROAM, L"🎲 恢复自由活动");
        AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hMenu, MF_POPUP, (UINT_PTR)hSettings, L"⚙️ 设置");
        AppendMenuW(hMenu, MF_STRING, CMD_EXIT, L"❌ 退出 Sixpie");

        POINT pt;
        GetCursorPos(&pt);
        SetForegroundWindow(owner);
        UINT cmd = TrackPopupMenu(hMenu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, owner, nullptr);
        PostMessageW(owner, WM_NULL, 0, 0);
        DestroyMenu(hMenu);

        handleCommand(cmd);
    }

    void handleCommand(UINT cmd) {
        switch (cmd) {
        case CMD_FEED_FISH: startFeedFish(true); break;
        case CMD_FEED_TREAT: startFeedTreat(true); break;
        case CMD_PET: startPetting(true, true); break;
        case CMD_MEOW: startMeow(true); break;
        case CMD_LASER: toggleLaser(); break;
        case CMD_YARN: startYarn(true); break;
        case CMD_WAND: startWand(true); break;
        case CMD_GROOM: startGroom(true); break;
        case CMD_STRETCH: startStretch(true); break;
        case CMD_LOAF: startLoaf(true); break;
        case CMD_JUDGE: startJudge(true); break;
        case CMD_WATCH_MOUSE: startWatchMouse(true); break;
        case CMD_TYPING: startTyping(true); break;
        case CMD_SLEEP: startSleep(); break;
        case CMD_ZOOMIES: startZoomies(true); break;
        case CMD_FREE_ROAM:
            clearToy();
            setState(PetState::IDLE_SIT, randf(18.0f, 32.0f), false);
            say(L"自由活动模式~", 1.8f);
            break;
        case CMD_SIZE_SMALL: scale = 0.75f; break;
        case CMD_SIZE_MED: scale = 1.0f; break;
        case CMD_SIZE_LARGE: scale = 1.30f; break;
        case CMD_TOPMOST:
            alwaysOnTop = !alwaysOnTop;
            applyTopMost();
            break;
        case CMD_SOUND:
            soundEnabled = !soundEnabled;
            say(soundEnabled ? L"音效已开启♪" : L"静音模式", 1.5f);
            break;
        case CMD_RESET_POS: {
            RECT wa = getWorkArea();
            clearToy();
            posX = (float)wa.right - 160.0f;
            posY = (float)wa.bottom;
            setState(PetState::IDLE_SIT, randf(18.0f, 32.0f), false);
            say(L"我回来啦喵~", 1.8f);
            break;
        }
        case CMD_EXIT:
            PostQuitMessage(0);
            break;
        default:
            break;
        }
    }
};

static App g_app;

static LRESULT CALLBACK PetWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_TIMER:
        if (wParam == TIMER_TICK) {
            g_app.update(DT);
            g_app.renderPet();
            g_app.renderToy();
        }
        return 0;

    case WM_LBUTTONDOWN: {
        POINT pt;
        GetCursorPos(&pt);
        g_app.mouseDown = true;
        g_app.isDragging = false;
        g_app.dragStartScreen = pt;
        g_app.lastMouseScreen = pt;
        g_app.dragGrabOffsetX = (float)pt.x - g_app.posX;
        g_app.dragGrabOffsetY = (float)pt.y - g_app.posY;
        SetCapture(hwnd);
        return 0;
    }

    case WM_MOUSEMOVE: {
        POINT pt;
        GetCursorPos(&pt);
        if (g_app.mouseDown) {
            int dxTotal = pt.x - g_app.dragStartScreen.x;
            int dyTotal = pt.y - g_app.dragStartScreen.y;
            if (!g_app.isDragging && (dxTotal * dxTotal + dyTotal * dyTotal > 36)) {
                g_app.isDragging = true;
                g_app.clearToy();
                g_app.setState(PetState::DRAGGED, 999.0f);
                g_app.jumpOffset = 0.0f;
                g_app.jumpVel = 0.0f;
                g_app.playSound(SOUND_CHIRP, 0.35f);
                static const wchar_t* dmsgs[] = { L"喵?! 别拎我后颈!", L"放我下来呀~", L"悬空了喵!!" };
                g_app.say(dmsgs[g_app.randi(0, 2)], 2.2f);
            }
            if (g_app.isDragging) {
                float dx = (float)(pt.x - g_app.lastMouseScreen.x);
                g_app.posX = (float)pt.x - g_app.dragGrabOffsetX;
                g_app.posY = (float)pt.y - g_app.dragGrabOffsetY;
                g_app.velX = dx * (float)FPS * 0.35f;
                g_app.tiltVel += dx * 4.2f;
            }
            g_app.lastMouseScreen = pt;
        } else {
            // Hover petting: gently rubbing cursor back and forth over Sixpie!
            if (g_app.lastHoverPt.x != -9999) {
                float dx = std::abs((float)(pt.x - g_app.lastHoverPt.x));
                float dy = std::abs((float)(pt.y - g_app.lastHoverPt.y));
                if (dx + dy < 45.0f) {
                    g_app.petRubAccum += dx;
                    g_app.petRubDecay = 0.65f;
                    if (g_app.petRubAccum > 140.0f &&
                        !g_app.manualLocked &&
                        g_app.state != PetState::PETTED &&
                        g_app.state != PetState::SLEEP &&
                        g_app.state != PetState::CHASE_LASER &&
                        g_app.state != PetState::CHASE_FISH &&
                        g_app.state != PetState::EAT_FISH &&
                        g_app.state != PetState::EAT_TREAT &&
                        g_app.state != PetState::CHASE_YARN &&
                        g_app.state != PetState::PLAY_WAND) {
                        g_app.petRubAccum = 0.0f;
                        g_app.startPetting(true, false);
                    }
                }
            }
            g_app.lastHoverPt = pt;
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        if (g_app.mouseDown) {
            ReleaseCapture();
            g_app.mouseDown = false;
            if (g_app.isDragging) {
                g_app.isDragging = false;
                RECT wa = g_app.getWorkArea();
                if (g_app.posY < (float)wa.bottom - 12.0f) {
                    g_app.velY = 0.0f;
                    g_app.setState(PetState::FALLING, 10.0f);
                } else {
                    g_app.posY = (float)wa.bottom;
                    g_app.setState(PetState::IDLE_SIT, g_app.randf(18.0f, 32.0f));
                }
            } else if (!g_app.manualLocked) {
                // Single click -> pet Sixpie (when not locked by right-click menu)
                if (g_app.state == PetState::SLEEP) {
                    g_app.setState(PetState::STRETCH, 9.0f);
                    g_app.playSound(SOUND_CHIRP, 0.3f);
                    g_app.say(L"唔...吵醒我啦", 1.8f);
                } else if (g_app.state != PetState::CHASE_LASER) {
                    g_app.startPetting(true, false);
                }
            }
        }
        return 0;
    }

    case WM_LBUTTONDBLCLK:
        if (!g_app.manualLocked) {
            g_app.startMeow(false);
        }
        return 0;

    case WM_RBUTTONUP:
        g_app.showContextMenu(hwnd);
        return 0;

    case WM_TRAYICON:
        if (lParam == WM_RBUTTONUP) {
            g_app.showContextMenu(hwnd);
        } else if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) {
            g_app.applyTopMost();
            g_app.startMeow();
        }
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, TIMER_TICK);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static LRESULT CALLBACK ToyWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    // Single-instance mutex so user doesn't accidentally spawn 10 duplicates
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"Global\\SixpieDesktopPetSingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    SetProcessDPIAware();

    GdiplusStartupInput gdiInput;
    ULONG_PTR gdiToken = 0;
    if (GdiplusStartup(&gdiToken, &gdiInput, nullptr) != Ok) {
        CloseHandle(hMutex);
        return 1;
    }

    g_app.hInst = hInst;
    if (!g_app.loadSprites()) {
        GdiplusShutdown(gdiToken);
        CloseHandle(hMutex);
        return 2;
    }

    HICON hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(101));
    if (!hIcon) hIcon = LoadIconW(nullptr, IDI_APPLICATION);

    WNDCLASSEXW wcPet = { sizeof(WNDCLASSEXW) };
    wcPet.style = CS_DBLCLKS;
    wcPet.lpfnWndProc = PetWndProc;
    wcPet.hInstance = hInst;
    wcPet.hIcon = hIcon;
    wcPet.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wcPet.lpszClassName = L"SixpiePetWndClass";
    RegisterClassExW(&wcPet);

    WNDCLASSEXW wcToy = { sizeof(WNDCLASSEXW) };
    wcToy.lpfnWndProc = ToyWndProc;
    wcToy.hInstance = hInst;
    wcToy.lpszClassName = L"SixpieToyWndClass";
    RegisterClassExW(&wcToy);

    RECT wa = g_app.getWorkArea();
    g_app.posX = (float)wa.right - 180.0f;
    g_app.posY = (float)wa.bottom;

    g_app.hwndPet = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"SixpiePetWndClass", L"Sixpie 桌面宠物",
        WS_POPUP,
        0, 0, g_app.petWinW(), g_app.petWinH(),
        nullptr, nullptr, hInst, nullptr
    );

    g_app.hwndToy = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"SixpieToyWndClass", L"Sixpie Toy",
        WS_POPUP,
        0, 0, TOY_WIN_SIZE, TOY_WIN_SIZE,
        nullptr, nullptr, hInst, nullptr
    );

    // System tray icon
    g_app.nid.cbSize = sizeof(NOTIFYICONDATAW);
    g_app.nid.hWnd = g_app.hwndPet;
    g_app.nid.uID = 1;
    g_app.nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_app.nid.uCallbackMessage = WM_TRAYICON;
    g_app.nid.hIcon = hIcon;
    wcsncpy(g_app.nid.szTip, L"Sixpie 暹罗桌面宠物 (右键互动)", 127);
    g_app.trayAdded = (Shell_NotifyIconW(NIM_ADD, &g_app.nid) != FALSE);

    g_app.say(L"喵~ Sixpie 来陪你啦!", 3.2f);
    g_app.playSound(SOUND_MEOW, 0.2f);
    g_app.renderPet();
    ShowWindow(g_app.hwndPet, SW_SHOWNOACTIVATE);

    SetTimer(g_app.hwndPet, TIMER_TICK, 1000 / FPS, nullptr);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_app.trayAdded) Shell_NotifyIconW(NIM_DELETE, &g_app.nid);
    if (g_app.hwndToy) DestroyWindow(g_app.hwndToy);
    for (int i = 0; i < SPR_COUNT; ++i) g_app.sprites[i].reset();
    g_app.petSurf.destroy();
    g_app.toySurf.destroy();

    GdiplusShutdown(gdiToken);
    CloseHandle(hMutex);
    return 0;
}
