// FirstPersonPlus.asi 2.2 - for VODKA + ViceHook (Xbox Series 1.0.2.1)
//
// Hooks the same point VODKA uses for its first-person FOV (the hand-off of the final camera frame to the
// renderer, title+0xc6cb20 -> 0xf51cb0) and chains in front of VODKA's hook, so it edits the game's own
// frame (no script camera):
//   - fixed first-person FOV at all times: on foot, aiming and in vehicles
//   - reflex / holo sight dot size while aiming: the game draws the dot in a pass of its own, and only
//     that pass is drawn smaller, around the aim point (setting "sight_dot_size")
//   - adjustable smoothing of the motion (setting "smoothing")
//   - the view stays steady while getting in and out of a vehicle (setting "steady_exit")
//   - in-game menu for every setting, live (setting "menu_key", U by default)
//   - bodycam-style motion (steps, turn inertia, breathing, hand shake, landings, recoil)
//
// Offsets and checks come from VODKA 0.7.0, apps/larp/src/first_person_fov.rs (GPL-3.0-or-later).
//
// Build: x86_64-w64-mingw32-g++ -O2 -std=c++17 -shared -static -s -o FirstPersonPlus.asi FirstPersonPlus.cpp
#include <windows.h>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <atomic>

// ---------------------------------------------------------------- ViceHook
typedef void (*ScriptFn)();
typedef void (*fn_scriptRegister)(HMODULE, ScriptFn);
typedef void (*fn_scriptUnregister)(HMODULE);
typedef void (*fn_scriptWait)(DWORD);
typedef void (*fn_nativeInit)(uint64_t);
typedef void (*fn_nativePush64)(uint64_t);
typedef uint64_t* (*fn_nativeCall)();
typedef void (*fn_logLine)(const char*);
typedef void (*fn_showNotification)(const char*);
typedef uintptr_t (*fn_getGameBase)();

static fn_scriptRegister   pScriptRegister;
static fn_scriptUnregister pScriptUnregister;
static fn_scriptWait       pScriptWait;
static fn_nativeInit       pNativeInit;
static fn_nativePush64     pNativePush64;
static fn_nativeCall       pNativeCall;
static fn_logLine          pLogLine;
static fn_showNotification pShowNotification;
static fn_getGameBase      pGetGameBase;

// Optional (the menu needs them): drawing takes fractions of the window, colours are 0xRRGGBBAA
typedef void (*fn_keyHandler)(DWORD, WORD, BYTE, BOOL, BOOL, BOOL, BOOL);
typedef void (*fn_keyboardHandlerRegister)(fn_keyHandler);
typedef void (*fn_drawRect)(float, float, float, float, uint32_t);
typedef void (*fn_drawText)(const char*, float, float, float, uint32_t, int);
typedef void (*fn_drawPoly)(const float*, int, uint32_t);
typedef void (*fn_blockGameKey)(int);
typedef void (*fn_blockGameInput)(uint32_t);
typedef int  (*fn_inputOwnerPush)(HMODULE, const char*, uint32_t);
typedef BOOL (*fn_inputOwnerPop)(int);
static fn_keyboardHandlerRegister pKeyboardHandlerRegister;
static fn_drawRect        pDrawRect;
static fn_drawText        pDrawText;
static fn_drawPoly        pDrawPoly;
static fn_blockGameKey    pBlockGameKey;
static fn_blockGameInput  pBlockGameInput;
static fn_inputOwnerPush  pInputOwnerPush;
static fn_inputOwnerPop   pInputOwnerPop;

static HMODULE g_self;
static char    g_dir[MAX_PATH];
static CRITICAL_SECTION g_logLock;

static void Log(const char* fmt, ...) {
    char buf[600];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    EnterCriticalSection(&g_logLock);
    char path[MAX_PATH]; snprintf(path, sizeof path, "%sFirstPersonPlus.log", g_dir);
    if (FILE* f = fopen(path, "a")) {
        SYSTEMTIME t; GetLocalTime(&t);
        fprintf(f, "[%02d:%02d:%02d] %s\n", t.wHour, t.wMinute, t.wSecond, buf);
        fclose(f);
    }
    LeaveCriticalSection(&g_logLock);
}
static void Notify(const char* s) { if (pShowNotification) pShowNotification(s); }

// ---------------------------------------------------------------- natives (script thread only)
struct Ent { uint64_t a = 0, b = 0; };
static void push(int v)       { pNativePush64((uint64_t)(int64_t)v); }
static void push(float v)     { uint32_t u; memcpy(&u, &v, 4); pNativePush64(u); }
static void push(bool v)      { pNativePush64(v ? 1 : 0); }
static void push(Ent e)       { pNativePush64(e.a); pNativePush64(e.b); }
static void pushAll() {}
template <class T, class... R> static void pushAll(T a, R... r) { push(a); pushAll(r...); }
template <class... A> static uint64_t* call(uint64_t id, A... a) { pNativeInit(id); pushAll(a...); return pNativeCall(); }
template <class... A> static bool callB(uint64_t id, A... a) { uint64_t* r = call(id, a...); return r && (*r & 0xFF); }
template <class... A> static float callF(uint64_t id, A... a) { uint64_t* r = call(id, a...); float f = 0; if (r) memcpy(&f, r, 4); return f; }
template <class... A> static Ent  callE(uint64_t id, A... a) { uint64_t* r = call(id, a...); Ent e; if (r) { e.a = r[0]; e.b = r[1]; } return e; }

namespace N {
const uint64_t PLAYER_PED_ID          = 0x6471F11FF69D8A77;
const uint64_t DOES_ENTITY_EXIST      = 0xD1F0E9882BD42914;
const uint64_t IS_PED_SHOOTING        = 0x32F80E5ECB9E97D7;
const uint64_t IS_PLAYER_FREE_AIMING  = 0xB41E31626C906982;
const uint64_t IS_AIM_CAM_ACTIVE      = 0x46F61F889670BA90;
const uint64_t IS_PED_IN_ANY_VEHICLE  = 0xE2DA35F466854298;
const uint64_t IS_PED_RAGDOLL         = 0xA7E3A4AAB81B1688;
const uint64_t IS_PED_SITTING_IN_ANY_VEHICLE = 0x124601077D955A79;   // in a vehicle and not getting in or out
const uint64_t GET_VEHICLE_PED_IS_ENTERING = 0x27C85A0306D96E51;     // (ped, false): also while still walking to the door
const uint64_t GET_VEHICLE_PED_IS_USING = 0xE5D157829F6B52FE;        // (ped, false)
const uint64_t GET_ENTITY_COORDS = 0x6C660BB25792A0F9;               // (entity, false) -> x, y, z floats
const uint64_t GET_ENTITY_SPEED = 0x5ACC207E04945AEF;
const uint64_t GET_ENTITY_HEADING = 0x91D0AAF83DCF226A;              // radians, 0 to 2 pi, counter-clockwise like our own
const uint64_t CAM_SET_GAMEPLAY_WORLD_HEADING = 0x224E1DBA852E7778;  // (radians, 0 = at once, true = not a camera cut)
}

// ---------------------------------------------------------------- settings
struct Settings {
    bool  enabled = true;        // the menu's Mod switch
    int   menuKey = 'U', menuMods = 0;   // 1 Shift, 2 Ctrl, 4 Alt held with it
    float fov = 125.f;           // horizontal at 16:9 (like VODKA's setting); 0 = leave the FOV alone
    float sway = 1.f, shake = 1.f, lag = 1.f, recoil = 1.f;
    float smoothing = 1.5f;      // 1 = light, higher = softer (filters slower, less jitter)
    bool  vehicleFov = true;     // the fixed FOV in vehicles too
    bool  steadyExit = true;     // keep the view still while getting out of a vehicle
    float dotSize = 0.4f;        // reflex / holo sight dot while aiming: 1 = the game's size
    bool  vignette = true;
} S;

static const char* kDefaultIni =
"; FirstPersonPlus - VODKA first person (F7) with fixed FOV and bodycam-style motion\r\n"
"[General]\r\n"
"; The mod on or off: 1 = on, 0 = off (the menu changes it)\r\n"
"enabled=1\r\n"
"; Key that opens the in-game menu: a key, or Shift+, Ctrl+ or Alt+ a key (none = no menu)\r\n"
"menu_key=U\r\n"
"\r\n[Camera]\r\n"
"; First-person FOV, horizontal degrees at 16:9 (like VODKA's setting). It never zooms, aiming or in vehicles.\r\n"
"; 0 = leave the FOV alone (keeps VODKA's FOV and the game's zoom)\r\n"
"fov=125\r\n"
"; The FOV stays the same at all times. Also in vehicles: 1 = yes, 0 = leave vehicles alone\r\n"
"vehicle_fov=1\r\n"
"; Steady view while getting in and out of a vehicle, instead of spinning round: 1 = yes, 0 = no\r\n"
"steady_exit=1\r\n"
"; Size of the reflex / holo sight dot while aiming: 1 = the game's own size, 0.4 = 40% of it (0.1 to 1)\r\n"
"sight_dot_size=0.4\r\n"

"\r\n[Motion]\r\n"
"; Multipliers: 0 = off, 1 = normal, 2 = double\r\n"
"sway=1.0\r\n"
"shake=1.0\r\n"
"lag=1.0\r\n"
"recoil=1.0\r\n"
"; Smoothing: 1 = light, higher = softer and less jittery (1 to 3)\r\n"
"smoothing=1.5\r\n"
"\r\n[Effects]\r\n"
"; Lens vignette in first person: the game's own dark aiming vignette, kept on in first person (1 = on, 0 = off).\r\n"
"; Needs VODKA's \"Aim & Speed Vignette\" option on.\r\n"
"vignette=1\r\n";

static int ParseKey(const char* k) {
    if (!*k) return 0;
    if ((k[0] == 'F' || k[0] == 'f') && k[1] >= '1' && k[1] <= '9') { int n = atoi(k + 1); if (n >= 1 && n <= 24) return VK_F1 + n - 1; }
    if (!k[1]) { char c = k[0]; if (c >= 'a' && c <= 'z') c -= 32; if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return c; }
    if (!_stricmp(k, "none")) return 0;
    return 'U';
}

// "U", "Ctrl+K", "Shift+F8"
static void ParseCombo(const char* k, int& key, int& mods) {
    mods = 0;
    for (;;) {
        if (!_strnicmp(k, "shift+", 6)) { mods |= 1; k += 6; }
        else if (!_strnicmp(k, "ctrl+", 5)) { mods |= 2; k += 5; }
        else if (!_strnicmp(k, "alt+", 4)) { mods |= 4; k += 4; }
        else break;
    }
    key = ParseKey(k);
}

static void LoadSettings() {
    char ini[MAX_PATH]; snprintf(ini, sizeof ini, "%sFirstPersonPlus.ini", g_dir);
    if (GetFileAttributesA(ini) == INVALID_FILE_ATTRIBUTES)
        if (FILE* f = fopen(ini, "wb")) { fputs(kDefaultIni, f); fclose(f); }
    char b[64];
    Settings n;                                   // filled apart, so the camera never sees a half-read setting
    auto flt = [&](const char* sec, const char* key, float def, float lo, float hi) {
        char d[32]; snprintf(d, sizeof d, "%g", def); GetPrivateProfileStringA(sec, key, d, b, sizeof b, ini);
        float v = (float)atof(b); return v >= lo ? (v <= hi ? v : hi) : lo; };
    n.enabled = flt("General", "enabled", 1.f, 0.f, 1.f) != 0.f;
    GetPrivateProfileStringA("General", "menu_key", "U", b, sizeof b, ini); ParseCombo(b, n.menuKey, n.menuMods);
    n.fov = flt("Camera", "fov", 125.f, 0.f, 130.f);
    if (n.fov != 0.f && n.fov < 60.f) n.fov = 60.f;
    n.vehicleFov = flt("Camera", "vehicle_fov", 1.f, 0.f, 1.f) != 0.f;
    n.steadyExit = flt("Camera", "steady_exit", 1.f, 0.f, 1.f) != 0.f;
    n.dotSize = flt("Camera", "sight_dot_size", 0.4f, 0.1f, 1.f);
    n.sway = flt("Motion", "sway", 1.f, 0.f, 5.f);  n.shake = flt("Motion", "shake", 1.f, 0.f, 5.f);
    n.lag = flt("Motion", "lag", 1.f, 0.f, 5.f);    n.recoil = flt("Motion", "recoil", 1.f, 0.f, 5.f);
    n.smoothing = flt("Motion", "smoothing", 1.5f, 0.5f, 4.f);
    n.vignette = flt("Effects", "vignette", 1.f, 0.f, 1.f) != 0.f;
    S = n;
}

// Time the settings file was last saved (0 = not there): a change is read while the game runs
static uint64_t SettingsTime() {
    char ini[MAX_PATH]; snprintf(ini, sizeof ini, "%sFirstPersonPlus.ini", g_dir);
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(ini, GetFileExInfoStandard, &a)) return 0;
    return ((uint64_t)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime;
}

// ---------------------------------------------------------------- shared state (script <-> camera)
static std::atomic<bool>  g_on{true};
static std::atomic<DWORD> g_fpMs{0};         // when the camera last drew a first-person frame
static std::atomic<bool>  g_aiming{false};
static std::atomic<bool>  g_inVeh{false};
static std::atomic<bool>  g_ragdoll{false};
static std::atomic<int>   g_shots{0};          // shots waiting to be applied as recoil
static std::atomic<int>   g_fpFrames{0};       // first-person frames seen
static std::atomic<int>   g_layout{-1};        // -1 unchecked, 0 not recognised, 1 matrix recognised

// ---------------------------------------------------------------- camera hook (title 1.0.2.1)
namespace T {
const uintptr_t FRAME_FLAGS = 0xa4;           // of the camera frame: 16 bits
const uint16_t  FLAG_CUT = 8;                  // the picture jumped: the renderer drops its history
const uintptr_t PUBLISH_CALL = 0x00c6cb20;
const uintptr_t PUBLISH      = 0x00f51cb0;
const uintptr_t STACK_FRAME  = 0x1d0;
const uintptr_t FOV          = 0x50;
const uintptr_t VIEW_STATE   = 0x05073c20;
const uintptr_t VIEW_VTABLE  = 0x065b7d70;
const uintptr_t VIEW_MODE    = 0x98;
const uintptr_t GAMEPLAY_VTABLE = 0x065b6020;
const uintptr_t GAMEPLAY     = 0x099fece8;
const uintptr_t DIRECTOR     = 0x098c14e8;
const uintptr_t DIRECTORS    = 0x098c14f4;
const uintptr_t CAMERA       = 0x098c1580;
const uintptr_t CAMERA_CLASS = 0x098c1590;
const uintptr_t CAMERAS      = 0x098c15b4;
}
static uintptr_t g_base = 0;

template <class X> static X rd(uintptr_t a) { X v; memcpy(&v, (const void*)a, sizeof v); return v; }

// Same check as VODKA: single gameplay camera in first person (mode 2). Returns the native lens.
static bool GameplayFirstPersonLens(float& native) {
    uintptr_t b = g_base;
    uintptr_t gameplay = rd<uintptr_t>(b + T::GAMEPLAY), director = rd<uintptr_t>(b + T::DIRECTOR);
    uint32_t directors = rd<uint32_t>(b + T::DIRECTORS), cameras = rd<uint32_t>(b + T::CAMERAS), cls = rd<uint32_t>(b + T::CAMERA_CLASS);
    uintptr_t camera = rd<uintptr_t>(b + T::CAMERA);
    if (!(directors == 1 && gameplay && director == gameplay && cameras == 1 && camera && (cls == 0x1f13c983u || cls == 0xa2e92989u))) return false;
    if (rd<uintptr_t>(director) != b + T::GAMEPLAY_VTABLE || rd<uint32_t>(director + 0x258) != 1 || rd<uint8_t>(director + 0x25e) != 0 ||
        rd<uintptr_t>(director + 0x238) != camera || rd<uintptr_t>(director + 0x910) != camera) return false;
    auto viewState = (uintptr_t(*)())(b + T::VIEW_STATE);
    uintptr_t view = viewState();
    if (!view || rd<uintptr_t>(view) != b + T::VIEW_VTABLE || rd<uint32_t>(view + T::VIEW_MODE) != 2) return false;
    native = rd<float>(director + 0x180 + T::FOV);
    return true;
}

// The view mode alone (2 = first person), for vehicles, where the camera set-up differs.
static uint32_t ViewMode() {
    auto viewState = (uintptr_t(*)())(g_base + T::VIEW_STATE);
    uintptr_t view = viewState();
    if (!view || rd<uintptr_t>(view) != g_base + T::VIEW_VTABLE) return 0xFFFFFFFFu;
    return rd<uint32_t>(view + T::VIEW_MODE);
}
static void LogCameraSetup(const char* why) {
    uintptr_t b = g_base;
    uintptr_t gameplay = rd<uintptr_t>(b + T::GAMEPLAY), director = rd<uintptr_t>(b + T::DIRECTOR);
    Log("%s: view mode %u, directors %u, director is gameplay %d, cameras %u, class %08x", why, ViewMode(),
        rd<uint32_t>(b + T::DIRECTORS), (int)(director == gameplay), rd<uint32_t>(b + T::CAMERAS), rd<uint32_t>(b + T::CAMERA_CLASS));
}

// ---- math
struct V3 { float x, y, z; };
static inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
static inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline float len(V3 a) { return sqrtf(dot(a, a)); }
static inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static inline V3 norm(V3 a) { float l = len(a); return l > 1e-6f ? a * (1.f / l) : a; }
// rotates v around the unit axis k by an angle (radians)
static inline V3 rot(V3 v, V3 k, float a) { float c = cosf(a), s = sinf(a); return v * c + cross(k, v) * s + k * (dot(k, v) * (1.f - c)); }
static const float PI = 3.14159265f, D2R = PI / 180.f;
static inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
static inline float approach(float cur, float tgt, float rate, float dt) { return cur + (tgt - cur) * (1.f - expf(-rate * dt)); }
static float noise1(float t, float seed) { return 0.55f * sinf(t * 1.13f + seed) + 0.3f * sinf(t * 2.31f + seed * 1.7f) + 0.15f * sinf(t * 3.77f + seed * 3.1f); }
static float frand() { static uint32_t s = 0x9E3779B9u; s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (s & 0xFFFFFF) / float(0xFFFFFF) * 2.f - 1.f; }
struct Spring { float x = 0, v = 0; void step(float k, float d, float dt) { float a = -x * k - v * d; v += a * dt; x += v * dt; } };

// Frame: world matrix rows (right, forward, up, position) as vec4 at 0x00..0x3F (RAGE layout).
static bool LayoutOk(const float* f) {
    V3 r{f[0], f[1], f[2]}, fw{f[4], f[5], f[6]}, up{f[8], f[9], f[10]};
    auto unit = [](V3 v) { float l = len(v); return l > 0.95f && l < 1.05f; };
    return unit(r) && unit(fw) && unit(up) && fabsf(dot(r, fw)) < 0.05f && fabsf(dot(r, up)) < 0.05f && fabsf(dot(fw, up)) < 0.05f &&
           std::isfinite(f[12]) && std::isfinite(f[13]) && std::isfinite(f[14]);
}

static void DumpFrame(const float* f, const char* why) {
    char line[700]; int n = snprintf(line, sizeof line, "frame (%s):", why);
    for (int i = 0; i < 24 && n < (int)sizeof line - 16; ++i) n += snprintf(line + n, sizeof line - n, " %.3f", f[i]);
    Log("%s", line);
}

// Bodycam-style motion on the game's frame (visual only; the game's aim is unchanged)
static float g_lastPitch = 0, g_lastYaw = 0, g_lastRoll = 0;     // last offsets (radians)

static void Rotate(float* f, float pitch, float yaw, float roll) {
    V3 R{f[0], f[1], f[2]}, F{f[4], f[5], f[6]}, U{f[8], f[9], f[10]};
    F = rot(F, R, pitch); U = rot(U, R, pitch);
    F = rot(F, U, yaw);   R = rot(R, U, yaw);
    R = rot(R, F, roll);  U = rot(U, F, roll);
    F = norm(F); R = norm(cross(F, U)); U = norm(cross(R, F));
    f[0] = R.x; f[1] = R.y; f[2] = R.z; f[4] = F.x; f[5] = F.y; f[6] = F.z; f[8] = U.x; f[9] = U.y; f[10] = U.z;
}

static float g_calm = 0;                                          // camera thread: 1 while getting in or out, less motion then
static bool g_motionReset = false;                               // camera thread: start the motion afresh
static void ApplyMotion(float* f, float dt) {
    V3 F{f[4], f[5], f[6]}, P{f[12], f[13], f[14]};
    static bool have = false; static V3 lastP, lastF; static float t = 0, phase = 0, speedS = 0, vzS = 0, airT = 0, aimB = 0;
    static float lagYaw = 0, lagPitch = 0;                // visual lag when turning (degrees)
    static Spring kPitch, kRoll, kYaw;
    t += dt;
    if (g_motionReset) { g_motionReset = false; have = false; }
    if (!have) { have = true; lastP = P; lastF = F; lagYaw = lagPitch = 0; kPitch = kRoll = kYaw = Spring(); return; }
    static V3 velS{0, 0, 0};
    V3 velRaw = (P - lastP) * (1.f / dt);
    if (len(velRaw) > 40.f) velRaw = velS;                       // spike (skipped frame, map sector crossed): ignore
    velS = velS + (velRaw - velS) * (1.f - expf(-14.f / S.smoothing * dt));
    V3 vel = velS;
    // this frame's turn (degrees/s) from the forward vector
    float yawNow = atan2f(-F.x, F.y), yawPrev = atan2f(-lastF.x, lastF.y);
    float dYaw = yawNow - yawPrev; while (dYaw > PI) dYaw -= 2 * PI; while (dYaw < -PI) dYaw += 2 * PI;
    float dPitch = asinf(clampf(F.z, -1, 1)) - asinf(clampf(lastF.z, -1, 1));
    lastP = P; lastF = F;

    bool aiming = g_aiming.load(std::memory_order_relaxed), inVeh = g_inVeh.load(std::memory_order_relaxed);
    aimB = approach(aimB, aiming ? 1.f : 0.f, 4.f, dt);          // smoother blend into/out of aiming
    float aimDamp = 1.f - 0.75f * aimB;

    float hs = inVeh ? 0.f : sqrtf(vel.x * vel.x + vel.y * vel.y);
    if (hs > 12.f) hs = 12.f;
    speedS = approach(speedS, hs, 3.5f, dt);
    float vz = clampf(vel.z, -30.f, 30.f);
    bool inAir = vz < -4.0f;
    if (inAir) airT += dt;
    if (!inAir && airT > 0.35f && !inVeh) { float j = clampf(airT, 0.35f, 1.5f); kPitch.v += -48.f * j * S.sway; kRoll.v += frand() * 20.f * j * S.sway; }
    if (!inAir) airT = 0;
    vzS = approach(vzS, vz, 4.f, dt);

    // steps
    float stepFreq = 1.6f + speedS * 0.38f;
    phase += dt * stepFreq * PI;
    float amt = clampf(speedS / 6.f, 0.f, 1.3f) * (inAir ? 0.2f : 1.f);
    float sw = S.sway * aimDamp;
    float stepRoll = sinf(phase) * 2.3f * amt * sw;
    float stepPitch = (0.5f - 0.5f * cosf(2.f * phase) - 0.5f) * 3.2f * amt * sw;   // smooth bob (no sharp |sin| corner)
    float stepYaw = sinf(phase + 0.7f) * 0.8f * amt * sw;
    // breathing
    float idle = 1.f - clampf(speedS / 1.5f, 0.f, 1.f);
    float brP = sinf(t * 1.6f) * 1.0f * idle * S.sway * aimDamp, brR = sinf(t * 0.8f + 1.f) * 0.6f * idle * S.sway * aimDamp;
    // hand shake
    float shA = (0.4f + 0.8f * clampf(speedS / 6.f, 0.f, 1.f)) * S.shake * aimDamp;
    float shT = t / (0.6f + 0.4f * S.smoothing);                 // slower, rounder hand shake when smoother
    float shP = noise1(shT * 1.3f, 1.3f) * shA, shY = noise1(shT * 1.1f, 4.7f) * shA * 0.8f, shR = noise1(shT * 0.9f, 9.1f) * shA;
    // turn inertia: the view lags a little behind and tilts
    // mouse turn rate arrives in steps (one value per real frame): smooth it before use
    static float rateYawS = 0, ratePitchS = 0;
    float rateYaw = clampf(dYaw / dt / D2R, -720.f, 720.f), ratePitch = clampf(dPitch / dt / D2R, -720.f, 720.f);   // degrees/s
    rateYawS = approach(rateYawS, rateYaw, 7.f / S.smoothing, dt); ratePitchS = approach(ratePitchS, ratePitch, 7.f / S.smoothing, dt);
    // the camera has mass: it trails the mouse, then catches up with a small overshoot (Bodycam-style weight)
    static Spring sLagY, sLagP;
    {
        float tY = clampf(-rateYawS * 0.04f, -8.f, 8.f) * S.lag * aimDamp;
        float tP = clampf(-ratePitchS * 0.03f, -5.f, 5.f) * S.lag * aimDamp;
        sLagY.x -= tY; sLagP.x -= tP;                       // spring toward the target offset
        { float dmp = 8.6f + 3.f * (S.smoothing - 1.f); if (dmp > 12.3f) dmp = 12.3f;    // smoother: less overshoot (ratio 0.7 -> 1)
          sLagY.step(38.f, dmp, dt); sLagP.step(38.f, dmp, dt); }
        sLagY.x += tY; sLagP.x += tP;
        lagYaw = clampf(sLagY.x, -10.f, 10.f); lagPitch = clampf(sLagP.x, -7.f, 7.f);
    }
    float turnRoll = clampf(rateYawS * 0.011f, -6.f, 6.f) * S.lag * aimDamp;
    // recoil
    int shots = g_shots.exchange(0);
    for (int i = 0; i < shots && i < 3; ++i) { kPitch.v += 28.f * S.recoil; kYaw.v += frand() * 10.f * S.recoil; kRoll.v += frand() * 13.f * S.recoil; }
    if (g_ragdoll.load(std::memory_order_relaxed)) { kRoll.v += frand() * 60.f * dt; kPitch.v += frand() * 60.f * dt; }
    // critically damped springs: kicks settle smoothly without bouncing back and forth
    kPitch.step(60.f, 15.5f, dt); kRoll.step(45.f, 13.4f, dt); kYaw.step(60.f, 15.5f, dt);
    kPitch.x = clampf(kPitch.x, -15, 15); kRoll.x = clampf(kRoll.x, -15, 15); kYaw.x = clampf(kYaw.x, -10, 10);
    float bodyPitch = clampf(-vzS * 0.8f, -4.5f, 4.5f) * S.sway * aimDamp * (inVeh ? 0.f : 1.f);
    // weight shift: lean into sideways movement, dip forward when braking / back when accelerating
    static float vSideS = 0, vFwdS = 0, aFwdS = 0;
    {
        V3 fh = norm(V3{F.x, F.y, 0.f}); V3 rh{fh.y, -fh.x, 0.f};
        float vSide = inVeh ? 0.f : dot(vel, rh), vFwd = inVeh ? 0.f : dot(vel, fh);
        float prevFwd = vFwdS;
        vSideS = approach(vSideS, clampf(vSide, -8.f, 8.f), 4.f, dt);
        vFwdS  = approach(vFwdS,  clampf(vFwd, -10.f, 10.f), 4.f, dt);
        aFwdS  = approach(aFwdS, clampf((vFwdS - prevFwd) / dt, -20.f, 20.f), 3.f, dt);
    }
    float strafeRoll = clampf(vSideS * 0.7f, -4.5f, 4.5f) * S.sway * aimDamp;
    float accelPitch = clampf(-aFwdS * 0.25f, -3.f, 3.f) * S.sway * aimDamp;

    float pitch = (stepPitch + brP + shP + lagPitch + bodyPitch + accelPitch + kPitch.x) * D2R;
    float yaw   = (stepYaw + shY + lagYaw + kYaw.x) * D2R;
    float roll  = (stepRoll + brR + shR + turnRoll + strafeRoll + kRoll.x) * D2R;
    if (inVeh) { pitch *= 0.4f; yaw *= 0.4f; roll *= 0.4f; }
    { float k = 1.f - 0.7f * g_calm; pitch *= k; yaw *= k; roll *= k; }
    // final filter: removes frame-to-frame jumps without slowing the motion
    static float oP = 0, oY = 0, oR = 0;
    { float fr = 9.f / S.smoothing; oP = approach(oP, pitch, fr, dt); oY = approach(oY, yaw, fr, dt); oR = approach(oR, roll, fr, dt); }
    pitch = oP; yaw = oY; roll = oR;

    g_lastPitch = pitch; g_lastYaw = yaw; g_lastRoll = roll;
    Rotate(f, pitch, yaw, roll);
}


// ---------------------------------------------------------------- sight dot size
// The game draws the dot of reflex and holo sights in a pass of its own (title+0x32ba140, techniques
// FPWeaponRedDot and FPWeaponRedDotMotionBlurMask, no depth or stencil test). It copies the current viewport,
// binds the copy (call at title+0x32ba410 -> 0x5003f30), draws, and binds the original again. We take that one
// call: after the game's bind (which also uploads the camera to the shaders) the copy is bound once more
// without the upload and with a smaller rectangle, so only the dot shrinks. The rectangle shrinks around the
// point the weapon aims at, which our camera motion moves off the centre of the picture.
//[sight-core
struct SightFrame { V3 aim, fwd; float scale; uint32_t ms; };       // aim: the game's forward, fwd: ours
struct ViewRect { float x, y, w, h; };
static const int SIGHT_RING = 16;
static SightFrame g_sight[SIGHT_RING];
static std::atomic<uint32_t> g_sightN{0};

static void SightPush(V3 aim, V3 fwd, float scale, uint32_t ms) {
    uint32_t n = g_sightN.load(std::memory_order_relaxed);
    g_sight[n % SIGHT_RING] = {aim, fwd, scale, ms};
    g_sightN.store(n + 1, std::memory_order_release);
}

// vp: the game's viewport. Projection at 0x80 (x scale 0x80, y scale 0x94, off-centre 0xa0/0xa4), camera axes
// at 0xc0 (right), 0xd0 (up), 0xe0 (back), orthographic flag 0x6cc, rectangle at 0x718. False = leave it alone.
static bool SightRect(const uint8_t* vp, uint32_t ms, ViewRect& out) {
    auto f3 = [&](int o) { V3 v; memcpy(&v, vp + o, sizeof v); return v; };
    auto f1 = [&](int o) { float v; memcpy(&v, vp + o, sizeof v); return v; };
    if (vp[0x6cc] != 0) return false;
    V3 right = f3(0xc0), up = f3(0xd0), back = f3(0xe0), fwd = back * -1.f;
    // the published frame this picture was made from: the one whose forward is ours (the renderer runs behind)
    uint32_t n = g_sightN.load(std::memory_order_acquire);
    float best = 0.9994f; int at = -1;                                // within 2 degrees
    for (uint32_t i = 1; i <= n && i <= (uint32_t)SIGHT_RING - 4; ++i) {
        const SightFrame& c = g_sight[(n - i) % SIGHT_RING];
        if ((int32_t)(ms - c.ms) > 300) break;                        // (may be a little newer than ms: fine)
        float k = dot(c.fwd, fwd);
        if (k > best) { best = k; at = (int)((n - i) % SIGHT_RING); }
    }
    if (at < 0) return false;                                         // not our first-person picture
    SightFrame c = g_sight[at];
    if (!(c.scale > 0.05f && c.scale < 0.999f)) return false;
    float zf = dot(c.aim, fwd);
    if (!(zf > 0.5f)) return false;
    float nx = dot(c.aim, right) * f1(0x80) / zf - f1(0xa0), ny = dot(c.aim, up) * f1(0x94) / zf - f1(0xa4);
    if (!(fabsf(nx) < 1.f && fabsf(ny) < 1.f)) return false;          // off the picture, or not a number
    ViewRect r; memcpy(&r, vp + 0x718, sizeof r);
    if (!(r.w >= 64.f && r.h >= 64.f && r.w <= 16384.f && r.h <= 16384.f)) return false;
    float cx = r.x + (nx * 0.5f + 0.5f) * r.w, cy = r.y + (0.5f - ny * 0.5f) * r.h;
    out.w = r.w * c.scale; out.h = r.h * c.scale;
    out.x = cx - (cx - r.x) * c.scale; out.y = cy - (cy - r.y) * c.scale;
    return true;
}
//sight-core]

namespace D {
const uintptr_t BIND_CALL = 0x032ba410, BIND = 0x05003f30;
}
typedef void* (*fn_bindViewport)(uint8_t* vp, bool upload);
static fn_bindViewport g_bindNext = nullptr;
static std::atomic<int> g_dotDrawn{0};

extern "C" void* OnBindSightViewport(uint8_t* vp, bool upload) {
    void* prev = g_bindNext(vp, upload);
    ViewRect r, keep;
    if (vp && SightRect(vp, GetTickCount(), r)) {
        memcpy(&keep, vp + 0x718, sizeof keep);
        memcpy(vp + 0x718, &r, sizeof r);
        g_bindNext(vp, false);                    // the rectangle only
        memcpy(vp + 0x718, &keep, sizeof keep);   // (the copy itself stays as the game made it)
        if (g_dotDrawn.fetch_add(1, std::memory_order_relaxed) == 0)      // once, for the log
            Log("sight dot: drawn at %.0f%% (%.0fx%.0f at %.1f,%.1f of %.0fx%.0f)", 100.f * r.w / keep.w, r.w, r.h, r.x, r.y, keep.w, keep.h);
    }
    return prev;
}

static bool InstallSightDot() {
    extern void* AllocNear(uintptr_t);
    uint8_t* site = (uint8_t*)(g_base + D::BIND_CALL);
    static const uint8_t before[5] = {0x48, 0x89, 0xd9, 0xb2, 0x01}, after[5] = {0x48, 0x8d, 0x5c, 0x24, 0x50};
    if (memcmp(site - 5, before, 5) != 0 || site[0] != 0xE8 || memcmp(site + 5, after, 5) != 0) { Log("sight dot: unexpected code at title+%llx, left alone", (unsigned long long)D::BIND_CALL); return false; }
    int32_t rel; memcpy(&rel, site + 1, 4);
    uintptr_t target = (uintptr_t)(site + 5) + rel;
    if (target != g_base + D::BIND) { Log("sight dot: another mod already uses that call, left alone"); return false; }
    uintptr_t q = (uintptr_t)site;                // 8-byte aligned: the call is changed in one write
    if (q & 7) { Log("sight dot: the call is not aligned, left alone"); return false; }
    uint8_t* stub = (uint8_t*)AllocNear(q);
    if (!stub) { Log("sight dot: no memory near the game"); return false; }
    uint64_t fn = (uint64_t)&OnBindSightViewport;
    const uint8_t jmp[6] = {0xFF, 0x25, 0, 0, 0, 0};   // jmp [rip] -> OnBindSightViewport
    memcpy(stub, jmp, 6); memcpy(stub + 6, &fn, 8);
    FlushInstructionCache(GetCurrentProcess(), stub, 14);
    intptr_t nrel = (intptr_t)stub - (intptr_t)(site + 5);
    if (nrel < INT32_MIN || nrel > INT32_MAX) { Log("sight dot: hook ended up too far away"); return false; }
    g_bindNext = (fn_bindViewport)target;
    DWORD old;
    if (!VirtualProtect((void*)q, 8, PAGE_EXECUTE_READWRITE, &old)) { Log("sight dot: VirtualProtect failed"); return false; }
    LONG64 cur = *(volatile LONG64*)q, want; uint8_t bytes[8]; memcpy(bytes, &cur, 8);
    int32_t r32 = (int32_t)nrel; memcpy(bytes + 1, &r32, 4); memcpy(&want, bytes, 8);
    bool ok = InterlockedCompareExchange64((volatile LONG64*)q, want, cur) == cur;
    VirtualProtect((void*)q, 8, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)q, 8);
    Log(ok ? "sight dot: hook installed (size %.2f)" : "sight dot: the call changed while hooking, left alone", S.dotSize);
    return ok;
}

// ---------------------------------------------------------------- vignette (the game's own aiming vignette)
// title+0x496970 applies the exposure spot meter's SPOTMETER_aiming modifier (a dark vignette) when
// `cmp byte [rip+X], 1` at title+0x496aaf says the camera is aiming (see VODKA's AimVignette hook,
// from Darner / ZiZc3's VI-Patch). We point that cmp at a byte of ours, which mirrors the game's byte
// and is forced to 1 in first person. Only the cmp's 32-bit displacement changes (one atomic 8-byte
// write), so the instruction is valid at every moment.
namespace V {
const uintptr_t GUARD = 0x00496aaf;          // 80 3D <disp32> 01 | 75 27
const uint8_t   BYTES[] = {0x80, 0x3d, 0xf6, 0x0f, 0x70, 0x07, 0x01, 0x75, 0x27};
}
static volatile uint8_t* g_vigOurs = nullptr;    // the byte the game now checks
static volatile uint8_t* g_vigGame = nullptr;    // the game's own aiming byte

static bool InstallVignette() {
    uintptr_t b = g_base;
    uint8_t* g = (uint8_t*)(b + V::GUARD);
    if (memcmp(g, V::BYTES, 7) != 0) { Log("vignette: unexpected code at title+%llx", (unsigned long long)V::GUARD); return false; }
    if (g[7] != 0x75) { Log("vignette: VODKA's \"Aim & Speed Vignette\" option is off, so the game skips it; turn it on in F10"); return false; }
    int32_t disp; memcpy(&disp, g + 2, 4);
    uintptr_t next = (uintptr_t)(g + 7);
    g_vigGame = (volatile uint8_t*)(next + disp);
    extern void* AllocNear(uintptr_t);
    uint8_t* page = (uint8_t*)AllocNear(next);
    if (!page) { Log("vignette: no memory near the game"); return false; }
    g_vigOurs = page;
    *g_vigOurs = *g_vigGame;
    intptr_t nd = (intptr_t)page - (intptr_t)next;
    if (nd < INT32_MIN || nd > INT32_MAX) { Log("vignette: our byte is too far away"); return false; }
    uintptr_t q = (uintptr_t)(g + 1);                     // title+0x496ab0: 8-byte aligned, holds 3D disp32 01 75 27
    if (q & 7) { Log("vignette: unaligned guard"); return false; }
    DWORD old;
    if (!VirtualProtect((void*)q, 8, PAGE_EXECUTE_READWRITE, &old)) { Log("vignette: VirtualProtect failed"); return false; }
    LONG64 cur = *(volatile LONG64*)q, want; uint8_t bytes[8]; memcpy(bytes, &cur, 8);
    int32_t d32 = (int32_t)nd; memcpy(bytes + 1, &d32, 4); memcpy(&want, bytes, 8);
    InterlockedCompareExchange64((volatile LONG64*)q, want, cur);
    VirtualProtect((void*)q, 8, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)q, 8);
    Log("vignette: the aiming vignette check now reads our byte (%p, game's %p)", (void*)page, (void*)g_vigGame);
    return true;
}

// ---------------------------------------------------------------- steady view while getting in and out of a vehicle
// The game's first-person camera follows the character's body then: getting out it swings round by up to half a
// turn, getting in it turns to the door and back again. Instead, getting out keeps looking the same way, and
// getting in makes one smooth turn to the front of the vehicle. The script thread asks the game to turn its own
// camera there too, so both agree when we let go. Whatever is still left between them is then eased out along the
// shorter side instead of jumping.
//[exit-core
static float WrapPi(float a) { a = fmodf(a, 2.f * PI); return a > PI ? a - 2.f * PI : (a < -PI ? a + 2.f * PI : a); }
static float Heading(const float* f) { return atan2f(-f[4], f[5]); }
static void TurnWorld(float* f, float a) {                       // around the world's vertical, keeps pitch and roll
    float c = cosf(a), s = sinf(a);
    for (int r = 0; r < 12; r += 4) { float x = f[r], y = f[r + 1]; f[r] = x * c - y * s; f[r + 1] = x * s + y * c; }
}
enum Move { MOVE_NONE = 0, MOVE_OUT, MOVE_IN };
struct ExitHold {
    bool have = false; int mode = MOVE_NONE; float heading = 0, turn = 0, off = 0, from = 0, t = 0, T = 0, worst = 0;
    float vehWas = 0, pitch = 0, offP = 0, fromP = 0, calm = 0;
    // GAME, GAMEP: this frame's heading and pitch. VEH: which way the vehicle points. dt = 0 for a repeated frame.
    // Afterwards OFF and OFFP say how far to turn the picture.
    void step(float game, float gameP, int move, float veh, float dt) {
        calm += ((move && have ? 1.f : 0.f) - calm) * (1.f - expf(-6.f * dt));
        if (move && have) {
            if (mode != move) { if (!mode) worst = 0; mode = move; heading = WrapPi(heading); turn = 0; vehWas = veh; }
            heading = WrapPi(heading + WrapPi(veh - vehWas)); vehWas = veh;       // the view turns with the vehicle
            float goalP = gameP;
            if (move == MOVE_IN) {                                                // one smooth turn to the front
                const float w = 2.f / 0.42f, x = w * dt, e = 1.f / (1.f + x + 0.48f * x * x + 0.235f * x * x * x);
                float d = clampf(WrapPi(heading - veh), -2.6f * 0.42f, 2.6f * 0.42f), aim = heading - d, k = (turn + w * d) * dt;
                turn = (turn - w * k) * e; heading = WrapPi(aim + (d + k) * e);
                goalP = gameP * 0.4f;                                             // look down at the door less
            }
            pitch += (goalP - pitch) * (1.f - expf(-6.f * dt));
            off = WrapPi(heading - game); offP = pitch - gameP;
            if (fabsf(off) > worst) worst = fabsf(off);
            from = off; fromP = offP; t = 0; T = clampf(fabsf(off) / (150.f * D2R), 0.35f, 1.2f);
            return;
        }
        mode = MOVE_NONE;
        if (T > 0.f) {
            t += dt; float u = t >= T ? 1.f : t / T; u = u * u * (3.f - 2.f * u);
            off = from * (1.f - u); offP = fromP * (1.f - u); if (t >= T) off = offP = T = 0;
        }
        heading = game + off; pitch = gameP + offP; have = true;                  // where the picture looks now
    }
    void reset() { *this = ExitHold(); }
};
static void PitchBy(float* f, float a) {                         // up and down, around the picture's own right side
    V3 R{f[0], f[1], f[2]}, F = rot(V3{f[4], f[5], f[6]}, R, a), U = rot(V3{f[8], f[9], f[10]}, R, a);
    f[4] = F.x; f[5] = F.y; f[6] = F.z; f[8] = U.x; f[9] = U.y; f[10] = U.z;
}
//]exit-core
static ExitHold g_exit;                                          // camera thread only
static std::atomic<int>   g_move{MOVE_NONE};                     // script: the player is getting in or out
static std::atomic<float> g_vehHeading{0};                       // script: which way that vehicle points
static std::atomic<bool>  g_exitActive{false};                   // camera: the view is being steadied
static std::atomic<float> g_exitHeading{0}, g_exitOff{0}, g_exitWorst{0};
static std::atomic<int>   g_cuts{0}, g_held{0};                  // camera: steadied frames the game marked as a cut, and all of them
static std::atomic<int>   g_blended{0};                          // camera: frames kept through a camera blend
static std::atomic<DWORD> g_exitFrame{0};                        // when the camera last steadied a frame

// Called on the camera thread, just before the frame is handed to the renderer (and before VODKA's hook)
extern "C" void OnPublish(float* frameLens /*rcx*/, uint64_t* entrySp /*rsp al entrar*/) {
    uintptr_t b = g_base;
    if (!b || entrySp[0] != b + T::PUBLISH_CALL + 5 || (uintptr_t)frameLens != (uintptr_t)(entrySp + 1) + T::STACK_FRAME) return;
    float native;
    bool fp = GameplayFirstPersonLens(native);
    bool on = g_on.load(std::memory_order_relaxed);
    float* frame = frameLens;                                   // RCX points at the frame; the FOV is at +0x50
    float* lens = (float*)((uintptr_t)frame + T::FOV);
    // In a vehicle the camera set-up is not the single on-foot one; first person there is the view mode
    bool veh = false;
    static DWORD lastFp = 0; DWORD msNow = GetTickCount();
    bool moving = g_move.load(std::memory_order_relaxed) != MOVE_NONE || g_exit.T > 0.f;
    if (!fp && on && moving && msNow - lastFp < 1000) {          // the game blends two cameras getting in or out: stay with it
        uintptr_t gameplay = rd<uintptr_t>(b + T::GAMEPLAY);
        if (ViewMode() == 2 && gameplay && rd<uintptr_t>(b + T::DIRECTOR) == gameplay) { native = *lens; fp = true; g_blended.fetch_add(1); }
    }
    if (!fp && on && S.vehicleFov && g_inVeh.load(std::memory_order_relaxed)) {
        static DWORD lastLog = 0;
        uint32_t mode = ViewMode();
        uintptr_t gameplay = rd<uintptr_t>(b + T::GAMEPLAY);
        bool ours = gameplay && rd<uintptr_t>(b + T::DIRECTOR) == gameplay;      // not a cutscene camera
        if (mode == 2 && ours) { veh = true; native = *lens; fp = true; }
        if (GetTickCount() - lastLog > 15000) { lastLog = GetTickCount(); LogCameraSetup(veh ? "vehicle first person: fixed FOV on" : "in a vehicle, not first person"); }
    }
    if (fp) { lastFp = msNow; g_fpMs.store(msNow, std::memory_order_relaxed); }
    if (g_vigOurs) *g_vigOurs = (fp && on && S.vignette) ? 1 : *g_vigGame;   // first person: the game's vignette stays on
    if (!on || !fp) return;

    static LARGE_INTEGER fq, last; LARGE_INTEGER now; QueryPerformanceCounter(&now);
    if (!fq.QuadPart) { QueryPerformanceFrequency(&fq); last = now; }
    float rawDt = (float)((now.QuadPart - last.QuadPart) / (double)fq.QuadPart);
    // A frame handed over again almost at once (same game frame, or a frame-generation pass): reuse the last
    // offsets instead of stepping the motion with a tiny dt, which made the speed estimate jump.
    bool repeat = rawDt < 0.003f;
    if (!repeat) last = now;
    // Game-clock time step: the title runs its clock in whole steps of its frame-rate cap (VODKA: 20/30/40/60).
    // Stepping the motion by that fixed step, instead of by when this thread happened to run, keeps every
    // frame's offset evenly spaced, so the sway does not judder against the game's own movement.
    static float step = 1.f / 30.f; static int stepVotes[4] = {0, 0, 0, 0};
    static const float steps[4] = {1.f / 20.f, 1.f / 30.f, 1.f / 40.f, 1.f / 60.f};
    float dt = clampf(rawDt, 1.f / 240.f, 0.1f);
    if (!repeat) {
        int best = 1; float bd = 1e9f;
        for (int i = 0; i < 4; ++i) { float d = fabsf(dt - steps[i]); if (d < bd) { bd = d; best = i; } }
        for (int i = 0; i < 4; ++i) stepVotes[i] = (i == best) ? (stepVotes[i] < 240 ? stepVotes[i] + 1 : 240) : (stepVotes[i] > 0 ? stepVotes[i] - 1 : 0);
        int top = 1; for (int i = 0; i < 4; ++i) if (stepVotes[i] > stepVotes[top]) top = i;
        step = steps[top];
    }
    // a long frame (hitch) advances by whole steps, so the motion catches up instead of freezing then jumping
    float nSteps = roundf(dt / step); if (nSteps < 1.f) nSteps = 1.f; if (nSteps > 4.f) nSteps = 4.f;
    dt = step * nSteps;

    int n = g_fpFrames.fetch_add(1);
    if (n == 0 || n == 120 || n == 600) DumpFrame(frame, "first person");

    // Fixed FOV: exactly the same angle in every first-person frame, aiming, on foot or in a vehicle. The
    // frame's FOV is written whatever the game (or another hook) put there, so aiming can never differ.
    if (S.fov > 0.f && std::isfinite(*lens) && *lens >= 1.f && *lens <= 130.f) {
        float v = 2.f * atanf(tanf(S.fov * 0.5f * D2R) * (9.f / 16.f)) / D2R;
        if (v >= 1.f && v <= 130.f) *lens = v;
    }
    (void)native;

    int layout = g_layout.load(std::memory_order_relaxed);
    if (layout < 0) {
        layout = LayoutOk(frame) ? 1 : 0;
        g_layout.store(layout);
        Log(layout ? "camera matrix recognised: motion enabled" : "camera matrix NOT recognised: FOV only (see the frame dump)");
    }
    if (layout == 1 && LayoutOk(frame)) {
        {
            // The frame's position is relative to a map sector and jumps when crossing one, so it says nothing here
            static DWORD lastMs = 0; DWORD ms = GetTickCount();
            if (ms - lastMs > 500) { g_exit.reset(); g_motionReset = true; }      // first person just came back
            lastMs = ms;
            g_exit.step(Heading(frame), asinf(clampf(frame[6], -1.f, 1.f)), S.steadyExit ? g_move.load() : MOVE_NONE, g_vehHeading.load(), repeat ? 0.f : dt);
            g_exitHeading.store(g_exit.heading); g_exitOff.store(g_exit.off); g_exitWorst.store(g_exit.worst);
            g_exitActive.store(g_exit.mode != MOVE_NONE); if (g_exit.mode) g_exitFrame.store(ms);
            if (g_exit.off != 0.f) TurnWorld(frame, g_exit.off);
            if (g_exit.offP != 0.f) PitchBy(frame, g_exit.offP);
            g_calm = g_exit.calm;
            // The game also marks its own switch between the on-foot and vehicle cameras as a cut. The picture we show
            // runs on smoothly, so that is only true if the camera also moved: then the mark stays.
            {
                static V3 lastP{0, 0, 0}; static bool lastHeld = false;
                V3 p{frame[12], frame[13], frame[14]}; bool held = g_exit.mode != MOVE_NONE;
                if (held) {
                    uint16_t* flags = (uint16_t*)((uintptr_t)frame + T::FRAME_FLAGS);
                    g_held.fetch_add(1);
                    if (*flags & T::FLAG_CUT) { g_cuts.fetch_add(1); if (lastHeld && len(p - lastP) < 0.6f) *flags &= (uint16_t)~T::FLAG_CUT; }
                }
                lastP = p; lastHeld = held;
            }
        }
        V3 aim = norm(V3{frame[4], frame[5], frame[6]});            // where the game aims, before our motion
        if (repeat) Rotate(frame, g_lastPitch, g_lastYaw, g_lastRoll); else ApplyMotion(frame, dt);
        static float dotB = 0.f;                                     // eases in and out with aiming
        if (!repeat) dotB = approach(dotB, g_aiming.load(std::memory_order_relaxed) ? 1.f : 0.f, 14.f, dt);
        SightPush(aim, norm(V3{frame[4], frame[5], frame[6]}), 1.f + (S.dotSize - 1.f) * dotB, GetTickCount());
    }
}

// ---------------------------------------------------------------- hook installation
void* AllocNear(uintptr_t addr) {
    SYSTEM_INFO si; GetSystemInfo(&si);
    uintptr_t gran = si.dwAllocationGranularity;
    for (uintptr_t d = gran; d < 0x70000000; d += gran) {
        for (int sgn = -1; sgn <= 1; sgn += 2) {
            uintptr_t a = (sgn < 0 ? addr - d : addr + d) & ~(gran - 1);
            if (void* p = VirtualAlloc((void*)a, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE)) return p;
        }
    }
    return nullptr;
}

static bool InstallHook() {
    uintptr_t b = g_base;
    // same code checks as VODKA
    struct Chk { uintptr_t rva; uint8_t bytes[9]; int n; } checks[] = {
        {T::PUBLISH_CALL - 8, {0x48, 0x8d, 0x8c, 0x24, 0xd0, 1, 0, 0}, 8},
        {0x00f5202a, {0xc5, 0xfa, 0x11, 0x41, 0x50}, 0},              // (the call at 0xf5202a may differ; informational only)
        {0x053afac5, {0xc5, 0xfa, 0x11, 0x41, 0x50}, 5},
        {T::VIEW_STATE, {0x48, 0x83, 0xec, 0x28, 0xe8, 0xa7, 0, 0, 0}, 9},
    };
    for (auto& c : checks) if (c.n && memcmp((void*)(b + c.rva), c.bytes, c.n) != 0) { Log("unexpected code at title+%llx: unsupported build", (unsigned long long)c.rva); return false; }
    uint8_t* site = (uint8_t*)(b + T::PUBLISH_CALL);
    if (site[0] != 0xE8) { Log("no call at title+%llx", (unsigned long long)T::PUBLISH_CALL); return false; }
    int32_t rel; memcpy(&rel, site + 1, 4);
    uintptr_t target = (uintptr_t)(site + 5) + rel;
    Log("frame hand-off calls %p (%s)", (void*)target, target == b + T::PUBLISH ? "original, VODKA did not hook it" : "VODKA hook");

    uint8_t* stub = (uint8_t*)AllocNear((uintptr_t)site);
    if (!stub) { Log("no memory near the game for the hook"); return false; }
    uint8_t c[256]; int k = 0;
    auto e = [&](std::initializer_list<uint8_t> l) { for (uint8_t x : l) c[k++] = x; };
    e({0x9C, 0x50, 0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53});   // pushfq; push rax rcx rdx r8 r9 r10 r11
    e({0x48, 0x81, 0xEC, 0x88, 0, 0, 0});                                          // sub rsp,0x88
    for (uint8_t x = 0; x < 6; ++x) e({0xF3, 0x0F, 0x7F, (uint8_t)(0x44 | x << 3), 0x24, (uint8_t)(0x20 + 0x10 * x)});   // movdqu [rsp+..],xmmN
    e({0x48, 0x8B, 0x8C, 0x24, 0xB0, 0, 0, 0});                                    // mov rcx,[rsp+0xB0]  (original rcx)
    e({0x48, 0x8D, 0x94, 0x24, 0xC8, 0, 0, 0});                                    // lea rdx,[rsp+0xC8]  (rsp on entry)
    e({0x48, 0xB8}); uint64_t fn = (uint64_t)&OnPublish; memcpy(c + k, &fn, 8); k += 8;   // mov rax,OnPublish
    e({0xFF, 0xD0});                                                               // call rax
    for (uint8_t x = 0; x < 6; ++x) e({0xF3, 0x0F, 0x6F, (uint8_t)(0x44 | x << 3), 0x24, (uint8_t)(0x20 + 0x10 * x)});   // movdqu xmmN,[rsp+..]
    e({0x48, 0x81, 0xC4, 0x88, 0, 0, 0});                                          // add rsp,0x88
    e({0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58, 0x5A, 0x59, 0x58, 0x9D});   // pop ...; popfq
    e({0xFF, 0x25, 0, 0, 0, 0}); memcpy(c + k, &target, 8); k += 8;                // jmp [rip] -> next (VODKA or original)
    memcpy(stub, c, k);
    FlushInstructionCache(GetCurrentProcess(), stub, k);

    intptr_t nrel = (intptr_t)stub - (intptr_t)(site + 5);
    if (nrel < INT32_MIN || nrel > INT32_MAX) { Log("hook ended up too far away"); return false; }
    // atomic write of the 4 target bytes (the opcode stays E8)
    uintptr_t q = ((uintptr_t)site) & ~(uintptr_t)7;
    if ((uintptr_t)site + 5 > q + 8) { Log("the call crosses an 8-byte boundary: cannot patch safely"); return false; }
    DWORD old;
    if (!VirtualProtect((void*)q, 8, PAGE_EXECUTE_READWRITE, &old)) { Log("VirtualProtect failed"); return false; }
    LONG64 cur = *(volatile LONG64*)q, want;
    uint8_t bytes[8]; memcpy(bytes, &cur, 8);
    int32_t r32 = (int32_t)nrel; memcpy(bytes + ((uintptr_t)site - q) + 1, &r32, 4); memcpy(&want, bytes, 8);
    InterlockedCompareExchange64((volatile LONG64*)q, want, cur);
    VirtualProtect((void*)q, 8, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)q, 8);
    Log("hook installed in front of the frame hand-off (stub %p)", (void*)stub);
    return true;
}

// ---------------------------------------------------------------- script thread
// Runs every tick. Getting out = in a vehicle but no longer just sitting, after having sat in it. Getting in = the
// game says so and the player is at the door, or in the vehicle without having sat down yet.
//[leave-core
struct MoveState {
    bool seated = false; int move = MOVE_NONE; DWORD seatedAt = 0, start = 0, lastIn = 0, wantSince = 0, sitSince = 0;
    // IN: attached to a vehicle. SITTING: just sitting in it. WANTS: on the way into one. ATDOOR: that one is close. SLOW: hardly moving
    int step(bool in, bool sitting, bool wants, bool atDoor, bool slow, bool stop, DWORD now) {
        if (stop) { *this = MoveState(); return MOVE_NONE; }
        if (sitting) {
            if (!seated) seatedAt = now;
            seated = true; wantSince = 0;
            if (move == MOVE_IN) { if (!sitSince) sitSince = now; if (now - sitSince < 250 && now - start < 8000) return move; }
            move = MOVE_NONE; sitSince = 0;
            return move;
        }
        sitSince = 0;
        if (wants && !in) { if (!wantSince) wantSince = now; } else if (!in) wantSince = 0;
        if (seated) { seated = false; if (in && now - seatedAt > 300) { move = MOVE_OUT; start = lastIn = now; } }
        else if (move == MOVE_NONE && !gaveUp(now)) {
            bool door = wants && (atDoor || (slow && now - wantSince > 500));
            if (in || door) { move = MOVE_IN; start = lastIn = now; }
        }
        if (move) {
            if (in || (move == MOVE_IN && wants)) lastIn = now;
            if (now - lastIn > 350) move = MOVE_NONE;                             // out and settled, or changed their mind
            else if (now - start > (move == MOVE_IN ? 8000u : 5000u)) { stuck = now; move = MOVE_NONE; }
        }
        if (stuck) { if (in || wants) stuck = now; }                              // no second try until this one is over
        return move;
    }
    DWORD stuck = 0;
    bool gaveUp(DWORD now) { if (stuck && now - stuck > 400) stuck = 0; return stuck != 0; }
};
//]leave-core
static void SteadyExit(Ent ped, bool exists) {
    static MoveState st; static int was = MOVE_NONE, asked = 0; static DWORD began = 0;
    bool stop = !exists || !S.steadyExit || !g_on.load() || callB(N::IS_PED_RAGDOLL, ped);
    bool in = !stop && callB(N::IS_PED_IN_ANY_VEHICLE, ped, false, false, false);
    bool sit = in && callB(N::IS_PED_SITTING_IN_ANY_VEHICLE, ped);
    Ent veh; bool wants = false, atDoor = false, slow = false;
    if (!stop && !sit) {
        veh = callE(in ? N::GET_VEHICLE_PED_IS_USING : N::GET_VEHICLE_PED_IS_ENTERING, ped, false);
        if (!veh.a || !callB(N::DOES_ENTITY_EXIST, veh)) veh = Ent();
        wants = veh.a && !in;
        if (wants) {
            float a[3] = {0, 0, 0}, b[3] = {0, 0, 0};
            if (uint64_t* r = call(N::GET_ENTITY_COORDS, ped, false)) memcpy(a, r, 12);
            if (uint64_t* r = call(N::GET_ENTITY_COORDS, veh, false)) memcpy(b, r, 12);
            float d = sqrtf((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]));
            atDoor = d < 2.4f; slow = d < 8.f && callF(N::GET_ENTITY_SPEED, ped) < 1.f;
        }
    }
    int now = st.step(in, sit, wants, atDoor, slow, stop, GetTickCount());
    if (now) {
        if (sit) veh = callE(N::GET_VEHICLE_PED_IS_USING, ped, false);
        if (veh.a && (in || wants)) g_vehHeading.store(callF(N::GET_ENTITY_HEADING, veh));
        else if (now == MOVE_IN && !was) now = MOVE_NONE;                         // nothing to look at yet
    }
    if (now && !was) { asked = 0; began = GetTickCount(); g_blended.store(0); g_cuts.store(0); g_held.store(0); }
    g_move.store(now);
    // Only while the picture really is in first person and steadied. Every tick, so the game's camera stays with the
    // picture instead of swinging away and being pulled back. The last argument matters: without it every request
    // counts as a camera cut, and the renderer throws away its history (stutter, artifacts, broken frame generation).
    if (now && g_exitActive.load() && GetTickCount() - g_exitFrame.load() < 100) {
        call(N::CAM_SET_GAMEPLAY_WORLD_HEADING, g_exitHeading.load(), 0.f, true); ++asked;
    }
    if (was && !now && g_exitActive.load())
        Log("%s a vehicle: %.1f s, the game's camera turned up to %.0f degrees away, %.0f left at the end (%d requests, %d frames, %d marked as a cut, %d blended%s)",
            was == MOVE_IN ? "got in" : "got out of", (GetTickCount() - began) / 1000.f, g_exitWorst.load() / D2R, fabsf(g_exitOff.load()) / D2R, asked, g_held.load(), g_cuts.load(), g_blended.load(),
            was == MOVE_OUT && sit ? ", still in it" : "");
    was = now;
}
static bool GameFocused() { HWND w = GetForegroundWindow(); DWORD pid = 0; if (w) GetWindowThreadProcessId(w, &pid); return pid == GetCurrentProcessId(); }

// ---------------------------------------------------------------- in-game menu
// Drawn with ViceHook's overlay. Every change is used at once and saved to the ini a moment later. Only the
// menu's own keys are kept from the game, so you can walk and look around while changing things.
//[menu-core
enum ItemKind { IT_SECTION, IT_SWITCH, IT_FOV, IT_PERCENT, IT_NUMBER, IT_RESET };
struct Item { ItemKind kind; const char* label; const char* help; const char* section; const char* key; float* f; bool* b; float lo, hi, step; };
static Item kItems[] = {
    {IT_SWITCH,  "Mod",                    "Turn the whole mod on or off", "General", "enabled", 0, &S.enabled, 0, 0, 0},
    {IT_SECTION, "Camera", 0, 0, 0, 0, 0, 0, 0, 0},
    {IT_FOV,     "Field of view",          "How wide you see. Below 60: the game's own", "Camera", "fov", &S.fov, 0, 60, 130, 1},
    {IT_SWITCH,  "Same view in vehicles",  "Use this field of view in vehicles too", "Camera", "vehicle_fov", 0, &S.vehicleFov, 0, 0, 0},
    {IT_SWITCH,  "Steady in and out",      "Don't spin round entering or leaving a car", "Camera", "steady_exit", 0, &S.steadyExit, 0, 0, 0},
    {IT_PERCENT, "Sight dot size",         "Reflex and holo dot. 100%: the game's size", "Camera", "sight_dot_size", &S.dotSize, 0, 0.1f, 1, 0.05f},
    {IT_SECTION, "Motion", 0, 0, 0, 0, 0, 0, 0, 0},
    {IT_PERCENT, "Step sway",              "Head movement from steps and breathing", "Motion", "sway", &S.sway, 0, 0, 3, 0.1f},
    {IT_PERCENT, "Hand shake",             "The small movement of a hand-held camera", "Motion", "shake", &S.shake, 0, 0, 3, 0.1f},
    {IT_PERCENT, "Turn weight",            "How much the camera trails your turns", "Motion", "lag", &S.lag, 0, 0, 3, 0.1f},
    {IT_PERCENT, "Recoil",                 "Kick when you shoot", "Motion", "recoil", &S.recoil, 0, 0, 3, 0.1f},
    {IT_NUMBER,  "Smoothing",              "Higher is softer and less jittery", "Motion", "smoothing", &S.smoothing, 0, 1, 3, 0.1f},
    {IT_SECTION, "Effects", 0, 0, 0, 0, 0, 0, 0, 0},
    {IT_SWITCH,  "Lens vignette",          "Dark edges. Needs VODKA's own vignette on", "Effects", "vignette", 0, &S.vignette, 0, 0, 0},
    {IT_RESET,   "Reset to defaults",      "Press Enter twice to reset every setting", 0, 0, 0, 0, 0, 0, 0},
};
static const int ITEMS = sizeof kItems / sizeof kItems[0];
static struct { bool open = false, dirty = false, sureReset = false; int sel = 0; DWORD changed = 0; } M;

static void MenuChanged(DWORD now) { M.dirty = true; M.changed = now; }
static void MenuMove(int d) { M.sureReset = false; do M.sel = (M.sel + d + ITEMS) % ITEMS; while (kItems[M.sel].kind == IT_SECTION); }
static void MenuAdjust(int d, DWORD now) {               // left / right
    Item& it = kItems[M.sel]; M.sureReset = false;
    if (it.kind == IT_SWITCH) { if (*it.b != (d > 0)) { *it.b = d > 0; MenuChanged(now); } return; }
    if (!it.f) return;
    float v = *it.f, o = v;
    if (it.kind == IT_FOV && v < it.lo) v = d > 0 ? it.lo : 0.f;                       // 0 = the game's own
    else {
        v = roundf(v / it.step) * it.step + d * it.step;
        if (v > it.hi) v = o > it.hi ? (d > 0 ? o : v) : it.hi;                        // a higher value from the ini can only come down
        if (v < it.lo - it.step * 0.5f) v = it.kind == IT_FOV ? 0.f : it.lo;
        v = roundf(v * 1000.f) / 1000.f;
    }
    if (v != o) { *it.f = v; MenuChanged(now); }
}
static void MenuSelect(DWORD now) {                      // enter
    Item& it = kItems[M.sel];
    if (it.kind == IT_SWITCH) { *it.b = !*it.b; MenuChanged(now); }
    else if (it.kind == IT_RESET) {
        if (!M.sureReset) { M.sureReset = true; return; }
        Settings d; d.menuKey = S.menuKey; d.menuMods = S.menuMods;   // the key stays yours
        S = d; M.sureReset = false; MenuChanged(now);
    }
}
static void MenuValue(const Item& it, char* o, size_t n) {
    o[0] = 0;
    if (it.kind == IT_SWITCH) snprintf(o, n, *it.b ? "On" : "Off");
    else if (it.kind == IT_FOV) { if (*it.f < 1.f) snprintf(o, n, "Game"); else snprintf(o, n, "%.0f\xC2\xB0", *it.f); }
    else if (it.kind == IT_PERCENT) snprintf(o, n, "%.0f%%", *it.f * 100.f);
    else if (it.kind == IT_NUMBER) snprintf(o, n, "%.1f", *it.f);
}

// Sizes are fractions of the window's height; ASPECT is its width over its height.
static void MenuDraw(float aspect, DWORD now, bool firstPerson) {
    const uint32_t BG = 0x0E1013E6, LINE = 0xF4F5F6FF, TEXT = 0xF4F5F6FF, DIM = 0xA9AFB7FF, SEL = 0x2C3138FF, TRACK = 0x474D56FF, RED = 0xFF2B2BFF, GREY = 0x6A7079FF;
    const float ROW = 0.036f, SEC = 0.040f, HEAD = 0.092f, FOOT = 0.106f, W = 0.46f, PAD = 0.026f, FS = 0.0195f;
    float H = HEAD + FOOT; for (auto& it : kItems) H += it.kind == IT_SECTION ? SEC : ROW;
    const float X = aspect - W - 0.035f, Y = (1.f - H) * 0.5f;
    auto rect = [&](float x, float y, float w, float h, uint32_t c) { pDrawRect(x / aspect, y, w / aspect, h, c); };
    auto text = [&](const char* t, float x, float y, float size, uint32_t c, int align) { pDrawText(t, x / aspect, y, size, c, align); };
    auto disc = [&](float cx, float cy, float r, uint32_t c) {
        if (!pDrawPoly) { rect(cx - r, cy - r, 2 * r, 2 * r, c); return; }
        float xy[72]; for (int i = 0; i < 36; ++i) { float a = i * 2.f * PI / 36.f; xy[2 * i] = (cx + r * cosf(a)) / aspect; xy[2 * i + 1] = cy + r * sinf(a); }
        pDrawPoly(xy, 36, c); };
    rect(X, Y, W, H, BG);
    const float m = 0.010f, l = 0.022f, t = 0.0022f;                       // viewfinder corners
    for (int cx = 0; cx < 2; ++cx) for (int cy = 0; cy < 2; ++cy) {
        float x = cx ? X + W - m : X + m, y = cy ? Y + H - m : Y + m;
        rect(cx ? x - l : x, cy ? y - t : y, l, t, LINE); rect(cx ? x - t : x, cy ? y - l : y, t, l, LINE);
    }
    bool on = S.enabled;                                                   // the dot blinks while it is running
    if (!on || (now / 700) % 2 == 0) disc(X + PAD + 0.017f, Y + 0.0568f, 0.0125f, on ? RED : GREY);
    text("VICam", X + PAD + 0.040f, Y + 0.032f, 0.034f, TEXT, 0);
    text("2.2", X + W - PAD - 0.004f, Y + 0.043f, 0.018f, DIM, 2);
    float y = Y + HEAD;
    for (int i = 0; i < ITEMS; ++i) {
        const Item& it = kItems[i];
        if (it.kind == IT_SECTION) { text(it.label, X + PAD, y + 0.0145f, 0.0165f, DIM, 0); y += SEC; continue; }
        bool sel = i == M.sel;
        if (sel) rect(X + PAD - 0.010f, y, W - 2 * PAD + 0.020f, ROW, SEL);
        float ty = y + (ROW - FS * 1.33f) * 0.5f;                          // text boxes are about 1.33 of their size
        uint32_t c = sel ? 0xFFFFFFFF : 0xD5D9DEFF;
        text(it.kind == IT_RESET && M.sureReset ? "Press Enter again to reset" : it.label, X + PAD, ty, FS, c, 0);
        char v[32]; MenuValue(it, v, sizeof v);
        bool off = it.kind == IT_SWITCH && !*it.b;
        if (v[0]) text(v, X + W - PAD, ty, FS, off ? DIM : c, 2);
        if (it.f) {
            const float bw = 0.110f, bx = X + W - PAD - 0.070f - bw, by = y + ROW * 0.5f, bh = 0.004f;
            float k = clampf((*it.f - it.lo) / (it.hi - it.lo), 0.f, 1.f);
            rect(bx, by - bh * 0.5f, bw, bh, TRACK);
            if (k > 0) rect(bx, by - bh * 0.5f, bw * k, bh, c);
            if (sel) rect(bx + bw * k - 0.002f, by - 0.008f, 0.004f, 0.016f, 0xFFFFFFFF);
        }
        y += ROW;
    }
    text(firstPerson ? kItems[M.sel].help : "Press F7 for first person to see changes", X + PAD, y + 0.016f, 0.0165f, TEXT, 0);
    text("Arrows: change    Enter: switch    Backspace: close", X + PAD, y + 0.046f, 0.0150f, DIM, 0);
}
//]menu-core

static bool g_keysHandled = false;                       // key presses come through ViceHook
static bool g_down[256]; static int g_presses[32], g_pressMods[32], g_pressCount = 0;
static int  g_menuOwner = 0;
// VK_GAMEPAD_*: ViceHook gives pad buttons these codes
static const int PAD_A = 0xC3, PAD_B = 0xC4, PAD_UP = 0xCB, PAD_DOWN = 0xCC, PAD_LEFT = 0xCD, PAD_RIGHT = 0xCE;

static void OnKey(DWORD key, WORD, BYTE, BOOL, BOOL, BOOL, BOOL isUp) {   // script thread
    if (key > 255) return;
    if (!isUp && !g_down[key] && g_pressCount < 32) {                      // with the Shift, Ctrl and Alt held right then
        g_pressMods[g_pressCount] = (g_down[VK_SHIFT] ? 1 : 0) | (g_down[VK_CONTROL] ? 2 : 0) | (g_down[VK_MENU] ? 4 : 0);
        g_presses[g_pressCount++] = (int)key;
    }
    g_down[key] = !isUp;
}
static bool MenuUnsaved() { return M.dirty; }
static void MenuStart() {
    if (!pKeyboardHandlerRegister) { Log("menu: this ViceHook gives no key presses, no menu"); return; }
    pKeyboardHandlerRegister(OnKey); g_keysHandled = true;
    if (!pDrawRect || !pDrawText) Log("menu: this ViceHook cannot draw, no menu");
}
static bool MenuSave() {
    char ini[MAX_PATH]; snprintf(ini, sizeof ini, "%sFirstPersonPlus.ini", g_dir);
    bool ok = true; char v[32];
    for (auto& it : kItems) if (it.key) {                                  // keeps the file's comments
        char cur[64]; GetPrivateProfileStringA(it.section, it.key, "", cur, sizeof cur, ini);
        if (it.b) snprintf(v, sizeof v, "%d", (int)*it.b); else snprintf(v, sizeof v, "%g", *it.f);
        if (cur[0] && fabs(atof(cur) - atof(v)) < 1e-4) continue;
        ok &= WritePrivateProfileStringA(it.section, it.key, v, ini) != 0;
    }
    if (ok) Log("menu: saved. FOV %g, sight dot %g, sway %g shake %g lag %g recoil %g, smoothing %g", S.fov, S.dotSize, S.sway, S.shake, S.lag, S.recoil, S.smoothing);
    else { Log("menu: could not save (error %lu)", GetLastError()); Notify("VICam: your changes could not be saved"); }
    M.dirty = false;
    return true;
}
static void MenuOpen(bool open) {
    if (open == M.open) return;
    M.open = open; M.sureReset = false;
    if (open) { if (pInputOwnerPush) g_menuOwner = pInputOwnerPush(g_self, "VICam", 2 /* d-pad, A and B stay ours */); }
    else if (g_menuOwner) { pInputOwnerPop(g_menuOwner); g_menuOwner = 0; }
}
// Runs every frame on the script thread; true when it just wrote the ini.
static bool MenuTick() {
    if (!g_keysHandled) return false;
    DWORD now = GetTickCount();
    static int held = 0; static DWORD repeatAt = 0;
    auto act = [&](int k) {
        if (k == VK_UP || k == PAD_UP) MenuMove(-1); else if (k == VK_DOWN || k == PAD_DOWN) MenuMove(1);
        else if (k == VK_LEFT || k == PAD_LEFT) MenuAdjust(-1, now); else if (k == VK_RIGHT || k == PAD_RIGHT) MenuAdjust(1, now);
        else return false;
        return true;
    };
    for (int i = 0; i < g_pressCount; ++i) {
        int k = g_presses[i];
        if (k == S.menuKey && (g_pressMods[i] & S.menuMods) == S.menuMods && pDrawRect && pDrawText) { MenuOpen(!M.open); held = 0; continue; }
        if (!M.open) continue;
        if (act(k)) { held = k; repeatAt = now + 350; }
        else if (k == VK_RETURN || k == PAD_A) MenuSelect(now);
        else if (k == VK_BACK || k == PAD_B) MenuOpen(false);
    }
    g_pressCount = 0;
    if (M.open) {
        if (held && !g_down[held]) held = 0;
        if (held && (int)(now - repeatAt) >= 0) { act(held); bool move = held == VK_UP || held == VK_DOWN || held == PAD_UP || held == PAD_DOWN; repeatAt = now + (move ? 110 : 50); }
        if (pBlockGameKey) { static const int ours[] = {VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_RETURN, VK_BACK}; for (int k : ours) pBlockGameKey(k); }
        if (!g_menuOwner && pBlockGameInput) pBlockGameInput(2);
        static float aspect = 16.f / 9.f; RECT rc; HWND w = GameFocused() ? GetForegroundWindow() : nullptr;
        if (w && GetClientRect(w, &rc) && rc.bottom > 0 && rc.right > rc.bottom) aspect = (float)rc.right / rc.bottom;
        MenuDraw(aspect, now, now - g_fpMs.load() < 500);
    }
    if (M.dirty && (!M.open || now - M.changed > 800)) return MenuSave();
    return false;
}

static void ScriptMain() {
    LoadSettings();
    Log("VICam 2.2 loaded. FOV %g, sight dot %g, sway %g shake %g lag %g recoil %g, smoothing %g, vignette %d", S.fov, S.dotSize, S.sway, S.shake, S.lag, S.recoil, S.smoothing, (int)S.vignette);
    static bool hooked = false;
    if (!hooked) {
        g_base = pGetGameBase ? pGetGameBase() : 0;
        if (!g_base) Log("ViceHook did not return the game base");
        else { hooked = InstallHook(); if (hooked) InstallSightDot(); }
        if (!hooked) Notify("VICam: could not hook the camera (see FirstPersonPlus.log)");
    }
    MenuStart();
    uint64_t iniTime = SettingsTime(); DWORD iniCheck = GetTickCount();
    int tick = 0; bool fpWarned = false; DWORD lastCheck = GetTickCount();
    for (;;) {
        if (hooked && S.vignette) { static bool tried = false; if (!tried) { tried = true; InstallVignette(); } }   // also when turned on later
        if (MenuTick()) iniTime = SettingsTime();                    // our own save: nothing to read again
        g_on.store(S.enabled);
        if (GetTickCount() - iniCheck > 1000) {                      // settings saved while playing: use them now
            iniCheck = GetTickCount();
            uint64_t t = SettingsTime();
            if (t && t != iniTime && !MenuUnsaved()) {
                iniTime = t; LoadSettings();
                Log("settings read again: FOV %g, sight dot %g, sway %g shake %g lag %g recoil %g, smoothing %g", S.fov, S.dotSize, S.sway, S.shake, S.lag, S.recoil, S.smoothing);
            }
        }
        Ent ped = callE(N::PLAYER_PED_ID);
        bool exists = callB(N::DOES_ENTITY_EXIST, ped);
        SteadyExit(ped, exists);
        if (exists) {
            if (S.recoil > 0 && callB(N::IS_PED_SHOOTING, ped)) { static DWORD lastShot = 0; DWORD t = GetTickCount(); if (t - lastShot > 60) { g_shots.fetch_add(1); lastShot = t; } }
            if (tick % 3 == 0) {
                g_aiming.store(callB(N::IS_PLAYER_FREE_AIMING, 0) || callB(N::IS_AIM_CAM_ACTIVE));
                g_inVeh.store(callB(N::IS_PED_IN_ANY_VEHICLE, ped, false, false, false));
                g_ragdoll.store(callB(N::IS_PED_RAGDOLL, ped));
            }
        }
        if (!fpWarned && hooked && GetTickCount() - lastCheck > 20000) {
            lastCheck = GetTickCount();
            if (g_fpFrames.load() == 0) { Log("no first-person frame yet (is VODKA's F7 on?)"); }
            fpWarned = true;
        }
        ++tick;
        pScriptWait(0);
    }
}

template <class X> static bool Get(HMODULE h, const char* n, X& out) { out = (X)GetProcAddress(h, n); return out != nullptr; }

BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = mod; DisableThreadLibraryCalls(mod);
        { HMODULE pinned; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&OnPublish, &pinned); }  // the hook points here: never unload
        InitializeCriticalSection(&g_logLock);
        GetModuleFileNameA(mod, g_dir, MAX_PATH);
        if (char* s = strrchr(g_dir, '\\')) s[1] = 0; else g_dir[0] = 0;
        HMODULE vh = GetModuleHandleA("ViceHook.dll");
        if (!vh) { Log("ViceHook.dll is not loaded"); return TRUE; }
        bool ok = Get(vh, "scriptRegister", pScriptRegister) & Get(vh, "scriptUnregister", pScriptUnregister) &
                  Get(vh, "scriptWait", pScriptWait) & Get(vh, "nativeInit", pNativeInit) &
                  Get(vh, "nativePush64", pNativePush64) & Get(vh, "nativeCall", pNativeCall) & Get(vh, "getGameBase", pGetGameBase);
        Get(vh, "logLine", pLogLine); Get(vh, "showNotification", pShowNotification);
        Get(vh, "keyboardHandlerRegister", pKeyboardHandlerRegister); Get(vh, "drawRect", pDrawRect); Get(vh, "drawText", pDrawText);
        Get(vh, "drawPoly", pDrawPoly); Get(vh, "blockGameKey", pBlockGameKey); Get(vh, "blockGameInput", pBlockGameInput);
        Get(vh, "inputOwnerPush", pInputOwnerPush); Get(vh, "inputOwnerPop", pInputOwnerPop);
        if (!ok) { Log("ViceHook is missing functions"); return TRUE; }
        pScriptRegister(mod, ScriptMain);
    } else if (reason == DLL_PROCESS_DETACH) {
        // The hook points into this module (pinned, so it is never really unloaded). g_on=false makes
        // OnPublish a no-op; still, do not hot-reload plugins.
        g_on.store(false);
        if (pScriptUnregister) pScriptUnregister(g_self);
    }
    return TRUE;
}
