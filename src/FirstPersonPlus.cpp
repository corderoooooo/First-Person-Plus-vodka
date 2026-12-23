// FirstPersonPlus.asi 3.0 - for VODKA + ViceHook (Xbox Series 1.0.2.1)
//
// Hooks the same point VODKA uses for its first-person FOV (the hand-off of the final camera frame to the
// renderer, title+0xc6cb20 -> 0xf51cb0) and chains in front of VODKA's hook, so it edits the game's own
// frame (no script camera):
//   - fixed first-person FOV at all times: on foot, aiming and in vehicles
//   - (experimental) the fixed FOV is also given to the gameplay camera while aiming, so the game
//     sizes reflex / holo sight dots for it (they were drawn huge: sized for the zoomed aiming FOV)
//   - adjustable smoothing of the motion (setting "smoothing")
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
static void push(bool v)      { pNativePush64(v ? 1 : 0); }
static void push(Ent e)       { pNativePush64(e.a); pNativePush64(e.b); }
static void pushAll() {}
template <class T, class... R> static void pushAll(T a, R... r) { push(a); pushAll(r...); }
template <class... A> static uint64_t* call(uint64_t id, A... a) { pNativeInit(id); pushAll(a...); return pNativeCall(); }
template <class... A> static bool callB(uint64_t id, A... a) { uint64_t* r = call(id, a...); return r && (*r & 0xFF); }
template <class... A> static Ent  callE(uint64_t id, A... a) { uint64_t* r = call(id, a...); Ent e; if (r) { e.a = r[0]; e.b = r[1]; } return e; }

namespace N {
const uint64_t PLAYER_PED_ID          = 0x6471F11FF69D8A77;
const uint64_t DOES_ENTITY_EXIST      = 0xD1F0E9882BD42914;
const uint64_t IS_PED_SHOOTING        = 0x32F80E5ECB9E97D7;
const uint64_t IS_PLAYER_FREE_AIMING  = 0xB41E31626C906982;
const uint64_t IS_AIM_CAM_ACTIVE      = 0x46F61F889670BA90;
const uint64_t IS_PED_IN_ANY_VEHICLE  = 0xE2DA35F466854298;
const uint64_t IS_PED_RAGDOLL         = 0xA7E3A4AAB81B1688;
}

// ---------------------------------------------------------------- settings
struct Settings {
    int   toggleKey = 'J';
    float fov = 120.f;           // horizontal at 16:9 (like VODKA's setting); 0 = leave the FOV alone
    float sway = 1.f, shake = 1.f, lag = 1.f, recoil = 1.f;
    float smoothing = 1.5f;      // 1 = as 2.0, higher = softer (filters slower, less jitter)
    bool  sightFix = true;       // while aiming, the camera itself gets the fixed FOV (smaller sight dots)
    bool  vehicleFov = true;     // the fixed FOV in vehicles too
    bool  vignette = true;
} S;

static const char* kDefaultIni =
"; FirstPersonPlus - VODKA first person (F7) with fixed FOV and bodycam-style motion\r\n"
"[General]\r\n"
"; Key to turn the mod on/off\r\n"
"toggle_key=J\r\n"
"\r\n[Camera]\r\n"
"; First-person FOV, horizontal degrees at 16:9 (like VODKA's setting). It never zooms, aiming or in vehicles.\r\n"
"; 0 = leave the FOV alone (keeps VODKA's FOV and the game's zoom)\r\n"
"fov=120\r\n"
"; The FOV stays the same at all times. Also in vehicles: 1 = yes, 0 = leave vehicles alone\r\n"
"vehicle_fov=1\r\n"
"; Smaller reflex/holo dots while aiming (experimental): 1 = on, 0 = off\r\n"
"sight_fix=1\r\n"
"\r\n[Motion]\r\n"
"; Multipliers: 0 = off, 1 = normal, 2 = double\r\n"
"sway=1.0\r\n"
"shake=1.0\r\n"
"lag=1.0\r\n"
"recoil=1.0\r\n"
"; Smoothing: 1 = as version 2.0, higher = softer and less jittery (1 to 3)\r\n"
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
    return 'J';
}

static void LoadSettings() {
    char ini[MAX_PATH]; snprintf(ini, sizeof ini, "%sFirstPersonPlus.ini", g_dir);
    if (GetFileAttributesA(ini) == INVALID_FILE_ATTRIBUTES)
        if (FILE* f = fopen(ini, "wb")) { fputs(kDefaultIni, f); fclose(f); }
    char b[64];
    auto flt = [&](const char* sec, const char* key, float def) {
        char d[32]; snprintf(d, sizeof d, "%g", def); GetPrivateProfileStringA(sec, key, d, b, sizeof b, ini); return (float)atof(b); };
    GetPrivateProfileStringA("General", "toggle_key", "J", b, sizeof b, ini); S.toggleKey = ParseKey(b);
    S.fov = flt("Camera", "fov", 120.f);
    if (S.fov != 0.f) { if (S.fov < 60.f) S.fov = 60.f; if (S.fov > 130.f) S.fov = 130.f; }
    S.sway = flt("Motion", "sway", 1.f);  S.shake = flt("Motion", "shake", 1.f);
    S.lag = flt("Motion", "lag", 1.f);    S.recoil = flt("Motion", "recoil", 1.f);
    S.vignette = flt("Effects", "vignette", 1.f) != 0.f;
    { float v = flt("Motion", "smoothing", 1.5f); S.smoothing = v < 0.5f ? 0.5f : (v > 4.f ? 4.f : v); }
    S.sightFix = flt("Camera", "sight_fix", 1.f) != 0.f;
    S.vehicleFov = flt("Camera", "vehicle_fov", 1.f) != 0.f;
}

// ---------------------------------------------------------------- shared state (script <-> camera)
static std::atomic<bool>  g_on{true};
static std::atomic<bool>  g_aiming{false};
static std::atomic<bool>  g_inVeh{false};
static std::atomic<bool>  g_ragdoll{false};
static std::atomic<int>   g_shots{0};          // shots waiting to be applied as recoil
static std::atomic<int>   g_fpFrames{0};       // first-person frames seen
static std::atomic<int>   g_layout{-1};        // -1 unchecked, 0 not recognised, 1 matrix recognised

// ---------------------------------------------------------------- camera hook (title 1.0.2.1)
namespace T {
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

static void ApplyMotion(float* f, float dt) {
    V3 F{f[4], f[5], f[6]}, P{f[12], f[13], f[14]};
    static bool have = false; static V3 lastP, lastF; static float t = 0, phase = 0, speedS = 0, vzS = 0, airT = 0, aimB = 0;
    static float lagYaw = 0, lagPitch = 0;                // visual lag when turning (degrees)
    static Spring kPitch, kRoll, kYaw;
    t += dt;
    if (!have || len(P - lastP) > 3.f) { have = true; lastP = P; lastF = F; lagYaw = lagPitch = 0; kPitch = kRoll = kYaw = Spring(); return; }
    static V3 velS{0, 0, 0};
    V3 velRaw = (P - lastP) * (1.f / dt);
    if (len(velRaw) > 40.f) velRaw = velS;                       // spike (repeated / skipped frame): ignore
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
    // final filter: removes frame-to-frame jumps without slowing the motion
    static float oP = 0, oY = 0, oR = 0;
    { float fr = 9.f / S.smoothing; oP = approach(oP, pitch, fr, dt); oY = approach(oY, yaw, fr, dt); oR = approach(oR, roll, fr, dt); }
    pitch = oP; yaw = oY; roll = oR;

    g_lastPitch = pitch; g_lastYaw = yaw; g_lastRoll = roll;
    Rotate(f, pitch, yaw, roll);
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
    if (!fp && on && S.vehicleFov && g_inVeh.load(std::memory_order_relaxed)) {
        static DWORD lastLog = 0;
        uint32_t mode = ViewMode();
        if (mode == 2) { veh = true; native = *lens; fp = true; }
        if (GetTickCount() - lastLog > 15000) { lastLog = GetTickCount(); LogCameraSetup(veh ? "vehicle first person: fixed FOV on" : "in a vehicle, not first person"); }
    }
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

    // Fixed FOV: always the same angle, aiming, on foot or in a vehicle (only if the frame still holds the
    // untouched native lens)
    if (S.fov > 0.f && memcmp(lens, &native, 4) == 0 && native >= 1.f && native <= 130.f) {
        float v = 2.f * atanf(tanf(S.fov * 0.5f * D2R) * (9.f / 16.f)) / D2R;
        if (v >= 1.f && v <= 130.f) {
            *lens = v;
            // Sight dots: the game sizes them from the gameplay camera's own FOV (the zoomed aiming one), so
            // with the wide picture they came out huge. While aiming on foot, that camera gets the fixed FOV too.
            if (S.sightFix && !veh && g_aiming.load(std::memory_order_relaxed)) {
                uintptr_t director = rd<uintptr_t>(g_base + T::DIRECTOR);
                float* camLens = (float*)(director + 0x180 + T::FOV);
                if (*camLens == native) *camLens = v;
                static bool said = false;
                if (!said) { said = true; Log("sight fix: the camera's aiming FOV %.1f set to %.1f while aiming", native, v); }
            }
        }
    }

    int layout = g_layout.load(std::memory_order_relaxed);
    if (layout < 0) {
        layout = LayoutOk(frame) ? 1 : 0;
        g_layout.store(layout);
        Log(layout ? "camera matrix recognised: motion enabled" : "camera matrix NOT recognised: FOV only (see the frame dump)");
    }
    if (layout == 1 && LayoutOk(frame)) { if (repeat) Rotate(frame, g_lastPitch, g_lastYaw, g_lastRoll); else ApplyMotion(frame, dt); }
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
static bool GameFocused() { HWND w = GetForegroundWindow(); DWORD pid = 0; if (w) GetWindowThreadProcessId(w, &pid); return pid == GetCurrentProcessId(); }

static void ScriptMain() {
    LoadSettings();
    Log("FirstPersonPlus 3.0 loaded. FOV %g (aiming: %s), sway %g shake %g lag %g recoil %g, smoothing %g, vignette %d", S.fov, S.sightFix ? "fixed, sight fix" : "fixed", S.sway, S.shake, S.lag, S.recoil, S.smoothing, (int)S.vignette);
    static bool hooked = false;
    if (!hooked) {
        g_base = pGetGameBase ? pGetGameBase() : 0;
        if (!g_base) Log("ViceHook did not return the game base");
        else { hooked = InstallHook(); if (hooked && S.vignette) InstallVignette(); }
        if (!hooked) Notify("FirstPersonPlus: could not hook the camera (see FirstPersonPlus.log)");
    }
    bool wasDown = false; int tick = 0; bool fpWarned = false; DWORD lastCheck = GetTickCount();
    for (;;) {
        bool down = S.toggleKey && GameFocused() && (GetAsyncKeyState(S.toggleKey) & 0x8000);
        if (down && !wasDown) { bool on = !g_on.load(); g_on.store(on); Notify(on ? "FirstPersonPlus ON" : "FirstPersonPlus OFF"); }
        wasDown = down;

        Ent ped = callE(N::PLAYER_PED_ID);
        if (callB(N::DOES_ENTITY_EXIST, ped)) {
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
