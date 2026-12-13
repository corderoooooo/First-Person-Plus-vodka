// FirstPersonPlus.asi - para VODKA + ViceHook (Xbox Series 1.0.2.1)
//
// Engancha el mismo punto que usa VODKA para el FOV de primera persona (la entrega del frame final de la
// camara al render, title+0xc6cb20 -> 0xf51cb0) y se encadena delante del gancho de VODKA. Asi modifica el
// propio frame del juego (sin camara de script):
//   - FOV fijo en primera persona (no hace zoom al apuntar)
//   - movimiento estilo bodycam (pasos, inercia al girar, respiracion, temblor, aterrizajes, retroceso)
// Ademas dibuja una vineta de lente en los bordes.
//
// Los offsets y comprobaciones vienen de VODKA 0.7.0, apps/larp/src/first_person_fov.rs (GPL-3.0-or-later).
//
// Compilar: x86_64-w64-mingw32-g++ -O2 -std=c++17 -shared -static -s -o FirstPersonPlus.asi FirstPersonPlus.cpp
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
typedef int  (*fn_createTexture)(const char*);
typedef void (*fn_drawImage)(int, float, float, float, float, float);
typedef uintptr_t (*fn_getGameBase)();

static fn_scriptRegister   pScriptRegister;
static fn_scriptUnregister pScriptUnregister;
static fn_scriptWait       pScriptWait;
static fn_nativeInit       pNativeInit;
static fn_nativePush64     pNativePush64;
static fn_nativeCall       pNativeCall;
static fn_logLine          pLogLine;
static fn_showNotification pShowNotification;
static fn_createTexture    pCreateTexture;
static fn_drawImage        pDrawImage;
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

// ---------------------------------------------------------------- natives (solo desde el hilo de script)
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
const uint64_t IS_SCREEN_FADED_OUT    = 0x20D007B80AB8D37F;
const uint64_t GET_IS_LOADING_SCREEN_ACTIVE = 0x6F9A64F38E2B40A7;
}

// ---------------------------------------------------------------- ajustes
struct Settings {
    int   toggleKey = 'J';
    float fov = 120.f;           // horizontal a 16:9 (como el ajuste de VODKA); 0 = no tocar el FOV
    float sway = 1.f, shake = 1.f, lag = 1.f, recoil = 1.f;
    float vignette = 1.f;
} S;

static const char* kDefaultIni =
"; FirstPersonPlus - primera persona de VODKA (F7) con FOV fijo, movimiento estilo bodycam y vineta\r\n"
"[General]\r\n"
"; Tecla para activar/desactivar\r\n"
"toggle_key=J\r\n"
"\r\n[Camara]\r\n"
"; FOV en primera persona, en grados horizontales a 16:9 (como el ajuste de VODKA). Al apuntar no hace zoom.\r\n"
"; 0 = no tocar el FOV (deja el de VODKA y el zoom del juego)\r\n"
"fov=120\r\n"
"\r\n[Movimiento]\r\n"
"; Multiplicadores: 0 lo apaga, 1 normal, 2 el doble\r\n"
"sway=1.0\r\n"
"shake=1.0\r\n"
"lag=1.0\r\n"
"recoil=1.0\r\n"
"\r\n[Efectos]\r\n"
"; Vineta de los bordes (0 = sin vineta, 1 = completa)\r\n"
"vineta=1.0\r\n";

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
    S.fov = flt("Camara", "fov", 120.f);
    if (S.fov != 0.f) { if (S.fov < 60.f) S.fov = 60.f; if (S.fov > 130.f) S.fov = 130.f; }
    S.sway = flt("Movimiento", "sway", 1.f);  S.shake = flt("Movimiento", "shake", 1.f);
    S.lag = flt("Movimiento", "lag", 1.f);    S.recoil = flt("Movimiento", "recoil", 1.f);
    S.vignette = flt("Efectos", "vineta", 1.f);
}

// ---------------------------------------------------------------- estado compartido (script <-> camara)
static std::atomic<bool>  g_on{true};
static std::atomic<bool>  g_aiming{false};
static std::atomic<bool>  g_inVeh{false};
static std::atomic<bool>  g_ragdoll{false};
static std::atomic<int>   g_shots{0};          // disparos pendientes de aplicar como retroceso
static std::atomic<int>   g_fpFrames{0};       // frames de primera persona vistos
static std::atomic<int>   g_layout{-1};        // -1 sin comprobar, 0 no reconocido, 1 matriz reconocida

// ---------------------------------------------------------------- gancho de la camara (titulo 1.0.2.1)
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

// La misma comprobacion que VODKA: camara de juego unica, en primera persona (modo 2). Devuelve la lente nativa.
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

// ---- matematicas
struct V3 { float x, y, z; };
static inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
static inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline float len(V3 a) { return sqrtf(dot(a, a)); }
static inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static inline V3 norm(V3 a) { float l = len(a); return l > 1e-6f ? a * (1.f / l) : a; }
// gira v alrededor del eje unitario k un angulo (radianes)
static inline V3 rot(V3 v, V3 k, float a) { float c = cosf(a), s = sinf(a); return v * c + cross(k, v) * s + k * (dot(k, v) * (1.f - c)); }
static const float PI = 3.14159265f, D2R = PI / 180.f;
static inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
static inline float approach(float cur, float tgt, float rate, float dt) { return cur + (tgt - cur) * (1.f - expf(-rate * dt)); }
static float noise1(float t, float seed) { return 0.55f * sinf(t * 1.13f + seed) + 0.3f * sinf(t * 2.31f + seed * 1.7f) + 0.15f * sinf(t * 3.77f + seed * 3.1f); }
static float frand() { static uint32_t s = 0x9E3779B9u; s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (s & 0xFFFFFF) / float(0xFFFFFF) * 2.f - 1.f; }
struct Spring { float x = 0, v = 0; void step(float k, float d, float dt) { float a = -x * k - v * d; v += a * dt; x += v * dt; } };

// Frame: filas de la matriz de mundo (derecha, delante, arriba, posicion) como vec4 en 0x00..0x3F (formato RAGE).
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

// Movimiento estilo bodycam, sobre el frame del juego (solo lo que se ve; la punteria del juego no cambia)
static void ApplyMotion(float* f, float dt) {
    V3 R{f[0], f[1], f[2]}, F{f[4], f[5], f[6]}, U{f[8], f[9], f[10]}, P{f[12], f[13], f[14]};
    static bool have = false; static V3 lastP, lastF; static float t = 0, phase = 0, speedS = 0, vzS = 0, airT = 0, aimB = 0;
    static float lagYaw = 0, lagPitch = 0;                // retraso visual al girar (grados)
    static Spring kPitch, kRoll, kYaw;
    t += dt;
    if (!have || len(P - lastP) > 3.f) { have = true; lastP = P; lastF = F; lagYaw = lagPitch = 0; kPitch = kRoll = kYaw = Spring(); return; }
    V3 vel = (P - lastP) * (1.f / dt);
    // giro de este frame (grados/s) a partir del vector delante
    float yawNow = atan2f(-F.x, F.y), yawPrev = atan2f(-lastF.x, lastF.y);
    float dYaw = yawNow - yawPrev; while (dYaw > PI) dYaw -= 2 * PI; while (dYaw < -PI) dYaw += 2 * PI;
    float dPitch = asinf(clampf(F.z, -1, 1)) - asinf(clampf(lastF.z, -1, 1));
    lastP = P; lastF = F;

    bool aiming = g_aiming.load(std::memory_order_relaxed), inVeh = g_inVeh.load(std::memory_order_relaxed);
    aimB = approach(aimB, aiming ? 1.f : 0.f, 4.f, dt);          // entrada/salida del apuntado mas suave
    float aimDamp = 1.f - 0.75f * aimB;

    float hs = inVeh ? 0.f : sqrtf(vel.x * vel.x + vel.y * vel.y);
    if (hs > 12.f) hs = 12.f;
    speedS = approach(speedS, hs, 3.5f, dt);
    float vz = clampf(vel.z, -30.f, 30.f);
    bool inAir = vz < -4.0f;
    if (inAir) airT += dt;
    if (!inAir && airT > 0.35f && !inVeh) { float j = clampf(airT, 0.35f, 1.5f); kPitch.v += -45.f * j * S.sway; kRoll.v += frand() * 22.f * j * S.sway; }
    if (!inAir) airT = 0;
    vzS = approach(vzS, vz, 4.f, dt);

    // pasos
    float stepFreq = 1.6f + speedS * 0.38f;
    phase += dt * stepFreq * PI;
    float amt = clampf(speedS / 6.f, 0.f, 1.3f) * (inAir ? 0.2f : 1.f);
    float sw = S.sway * aimDamp;
    float stepRoll = sinf(phase) * 2.2f * amt * sw;
    float stepPitch = (fabsf(sinf(phase)) - 0.63f) * 3.0f * amt * sw;
    float stepYaw = sinf(phase + 0.7f) * 1.2f * amt * sw;
    // respiracion
    float idle = 1.f - clampf(speedS / 1.5f, 0.f, 1.f);
    float brP = sinf(t * 1.6f) * 0.6f * idle * S.sway * aimDamp, brR = sinf(t * 0.8f + 1.f) * 0.35f * idle * S.sway * aimDamp;
    // temblor de mano
    float shA = (0.35f + 0.9f * clampf(speedS / 6.f, 0.f, 1.f)) * S.shake * aimDamp;
    float shP = noise1(t * 2.2f, 1.3f) * shA, shY = noise1(t * 1.9f, 4.7f) * shA * 0.8f, shR = noise1(t * 1.6f, 9.1f) * shA * 1.1f;
    // inercia al girar: la vista se queda un poco atras y se inclina
    // la velocidad de giro del raton llega a saltos (un valor por frame real): se suaviza antes de usarla
    static float rateYawS = 0, ratePitchS = 0;
    float rateYaw = clampf(dYaw / dt / D2R, -720.f, 720.f), ratePitch = clampf(dPitch / dt / D2R, -720.f, 720.f);   // grados/s
    rateYawS = approach(rateYawS, rateYaw, 7.f, dt); ratePitchS = approach(ratePitchS, ratePitch, 7.f, dt);
    lagYaw = approach(lagYaw, clampf(-rateYawS * 0.025f, -5.f, 5.f) * S.lag * aimDamp, 5.f, dt);
    lagPitch = approach(lagPitch, clampf(-ratePitchS * 0.02f, -3.5f, 3.5f) * S.lag * aimDamp, 5.f, dt);
    float turnRoll = clampf(rateYawS * 0.009f, -4.5f, 4.5f) * S.lag * aimDamp;
    // retroceso
    int shots = g_shots.exchange(0);
    for (int i = 0; i < shots && i < 3; ++i) { kPitch.v += 28.f * S.recoil; kYaw.v += frand() * 12.f * S.recoil; kRoll.v += frand() * 16.f * S.recoil; }
    if (g_ragdoll.load(std::memory_order_relaxed)) { kRoll.v += frand() * 120.f * dt; kPitch.v += frand() * 120.f * dt; }
    kPitch.step(90.f, 11.f, dt); kRoll.step(70.f, 9.f, dt); kYaw.step(90.f, 12.f, dt);
    kPitch.x = clampf(kPitch.x, -15, 15); kRoll.x = clampf(kRoll.x, -15, 15); kYaw.x = clampf(kYaw.x, -10, 10);
    float bodyPitch = clampf(-vzS * 0.5f, -3.f, 3.f) * S.sway * aimDamp * (inVeh ? 0.f : 1.f);

    float pitch = (stepPitch + brP + shP + lagPitch + bodyPitch + kPitch.x) * D2R;
    float yaw   = (stepYaw + shY + lagYaw + kYaw.x) * D2R;
    float roll  = (stepRoll + brR + shR + turnRoll + kRoll.x) * D2R;
    if (inVeh) { pitch *= 0.4f; yaw *= 0.4f; roll *= 0.4f; }
    // filtro final: quita los saltos de un frame a otro sin frenar el movimiento
    static float oP = 0, oY = 0, oR = 0;
    oP = approach(oP, pitch, 16.f, dt); oY = approach(oY, yaw, 16.f, dt); oR = approach(oR, roll, 16.f, dt);
    pitch = oP; yaw = oY; roll = oR;

    // rotaciones en los ejes de la propia camara: cabeceo (eje derecha), giro (eje arriba), alabeo (eje delante)
    F = rot(F, R, pitch); U = rot(U, R, pitch);
    F = rot(F, U, yaw);   R = rot(R, U, yaw);
    R = rot(R, F, roll);  U = rot(U, F, roll);
    F = norm(F); R = norm(cross(F, U)); U = norm(cross(R, F));
    f[0] = R.x; f[1] = R.y; f[2] = R.z; f[4] = F.x; f[5] = F.y; f[6] = F.z; f[8] = U.x; f[9] = U.y; f[10] = U.z;
}

// Llamada en el hilo de la camara, justo antes de entregar el frame al render (y antes del gancho de VODKA)
extern "C" void OnPublish(float* frameLens /*rcx*/, uint64_t* entrySp /*rsp al entrar*/) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    uintptr_t b = g_base;
    if (!b || entrySp[0] != b + T::PUBLISH_CALL + 5 || (uintptr_t)frameLens != (uintptr_t)(entrySp + 1) + T::STACK_FRAME) return;
    float native;
    if (!GameplayFirstPersonLens(native)) return;
    float* frame = frameLens;                                   // RCX apunta al frame; el FOV esta en +0x50
    float* lens = (float*)((uintptr_t)frame + T::FOV);

    static LARGE_INTEGER fq, last; LARGE_INTEGER now; QueryPerformanceCounter(&now);
    if (!fq.QuadPart) { QueryPerformanceFrequency(&fq); last = now; }
    float dt = (float)((now.QuadPart - last.QuadPart) / (double)fq.QuadPart); last = now;
    if (dt <= 0.f || dt > 0.1f) dt = 1.f / 60.f;

    int n = g_fpFrames.fetch_add(1);
    if (n == 0 || n == 120 || n == 600) DumpFrame(frame, "primera persona");

    // FOV fijo: el mismo angulo siempre, apuntes o no (solo si el frame trae la lente nativa sin tocar)
    if (S.fov > 0.f && memcmp(lens, &native, 4) == 0 && native >= 1.f && native <= 130.f) {
        float v = 2.f * atanf(tanf(S.fov * 0.5f * D2R) * (9.f / 16.f)) / D2R;
        if (v >= 1.f && v <= 130.f) *lens = v;
    }

    int layout = g_layout.load(std::memory_order_relaxed);
    if (layout < 0) {
        layout = LayoutOk(frame) ? 1 : 0;
        g_layout.store(layout);
        Log(layout ? "matriz de camara reconocida: movimiento activado" : "matriz de camara NO reconocida: solo FOV (mira el volcado del frame)");
    }
    if (layout == 1 && LayoutOk(frame)) ApplyMotion(frame, dt);
}

// ---------------------------------------------------------------- instalacion del gancho
static void* AllocNear(uintptr_t addr) {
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
    // mismas comprobaciones de codigo que VODKA
    struct Chk { uintptr_t rva; uint8_t bytes[9]; int n; } checks[] = {
        {T::PUBLISH_CALL - 8, {0x48, 0x8d, 0x8c, 0x24, 0xd0, 1, 0, 0}, 8},
        {0x00f5202a, {0xc5, 0xfa, 0x11, 0x41, 0x50}, 0},              // (la llamada de 0xf5202a puede cambiar; solo se informa)
        {0x053afac5, {0xc5, 0xfa, 0x11, 0x41, 0x50}, 5},
        {T::VIEW_STATE, {0x48, 0x83, 0xec, 0x28, 0xe8, 0xa7, 0, 0, 0}, 9},
    };
    for (auto& c : checks) if (c.n && memcmp((void*)(b + c.rva), c.bytes, c.n) != 0) { Log("codigo inesperado en title+%llx: build no soportado", (unsigned long long)c.rva); return false; }
    uint8_t* site = (uint8_t*)(b + T::PUBLISH_CALL);
    if (site[0] != 0xE8) { Log("no hay una llamada en title+%llx", (unsigned long long)T::PUBLISH_CALL); return false; }
    int32_t rel; memcpy(&rel, site + 1, 4);
    uintptr_t target = (uintptr_t)(site + 5) + rel;
    Log("la entrega del frame llama a %p (%s)", (void*)target, target == b + T::PUBLISH ? "original, VODKA no la engancho" : "gancho de VODKA");

    uint8_t* stub = (uint8_t*)AllocNear((uintptr_t)site);
    if (!stub) { Log("no hay memoria cerca del juego para el gancho"); return false; }
    uint8_t c[256]; int k = 0;
    auto e = [&](std::initializer_list<uint8_t> l) { for (uint8_t x : l) c[k++] = x; };
    e({0x9C, 0x50, 0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53});   // pushfq; push rax rcx rdx r8 r9 r10 r11
    e({0x48, 0x81, 0xEC, 0x88, 0, 0, 0});                                          // sub rsp,0x88
    for (uint8_t x = 0; x < 6; ++x) e({0xF3, 0x0F, 0x7F, (uint8_t)(0x44 | x << 3), 0x24, (uint8_t)(0x20 + 0x10 * x)});   // movdqu [rsp+..],xmmN
    e({0x48, 0x8B, 0x8C, 0x24, 0xB0, 0, 0, 0});                                    // mov rcx,[rsp+0xB0]  (rcx original)
    e({0x48, 0x8D, 0x94, 0x24, 0xC8, 0, 0, 0});                                    // lea rdx,[rsp+0xC8]  (rsp al entrar)
    e({0x48, 0xB8}); uint64_t fn = (uint64_t)&OnPublish; memcpy(c + k, &fn, 8); k += 8;   // mov rax,OnPublish
    e({0xFF, 0xD0});                                                               // call rax
    for (uint8_t x = 0; x < 6; ++x) e({0xF3, 0x0F, 0x6F, (uint8_t)(0x44 | x << 3), 0x24, (uint8_t)(0x20 + 0x10 * x)});   // movdqu xmmN,[rsp+..]
    e({0x48, 0x81, 0xC4, 0x88, 0, 0, 0});                                          // add rsp,0x88
    e({0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58, 0x5A, 0x59, 0x58, 0x9D});   // pop ...; popfq
    e({0xFF, 0x25, 0, 0, 0, 0}); memcpy(c + k, &target, 8); k += 8;                // jmp [rip] -> siguiente (VODKA u original)
    memcpy(stub, c, k);
    FlushInstructionCache(GetCurrentProcess(), stub, k);

    intptr_t nrel = (intptr_t)stub - (intptr_t)(site + 5);
    if (nrel < INT32_MIN || nrel > INT32_MAX) { Log("el gancho quedo demasiado lejos"); return false; }
    // escritura atomica de los 4 bytes del destino (la instruccion sigue siendo E8)
    uintptr_t q = ((uintptr_t)site) & ~(uintptr_t)7;
    if ((uintptr_t)site + 5 > q + 8) { Log("la llamada cruza 8 bytes: no se puede parchear de forma segura"); return false; }
    DWORD old;
    if (!VirtualProtect((void*)q, 8, PAGE_EXECUTE_READWRITE, &old)) { Log("VirtualProtect fallo"); return false; }
    LONG64 cur = *(volatile LONG64*)q, want;
    uint8_t bytes[8]; memcpy(bytes, &cur, 8);
    int32_t r32 = (int32_t)nrel; memcpy(bytes + ((uintptr_t)site - q) + 1, &r32, 4); memcpy(&want, bytes, 8);
    InterlockedCompareExchange64((volatile LONG64*)q, want, cur);
    VirtualProtect((void*)q, 8, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)q, 8);
    Log("gancho instalado delante de la entrega del frame (stub %p)", (void*)stub);
    return true;
}

// ---------------------------------------------------------------- hilo de script
static bool GameFocused() { HWND w = GetForegroundWindow(); DWORD pid = 0; if (w) GetWindowThreadProcessId(w, &pid); return pid == GetCurrentProcessId(); }

static void ScriptMain() {
    LoadSettings();
    Log("cargado. FOV %g, sway %g shake %g lag %g recoil %g, vineta %g", S.fov, S.sway, S.shake, S.lag, S.recoil, S.vignette);
    static bool hooked = false;
    if (!hooked) {
        g_base = pGetGameBase ? pGetGameBase() : 0;
        if (!g_base) Log("ViceHook no da la base del juego");
        else hooked = InstallHook();
        if (!hooked) Notify("FirstPersonPlus: no se pudo enganchar la camara (mira FirstPersonPlus.log)");
    }
    int tex = -1;
    if (pCreateTexture) {
        char tp[MAX_PATH]; snprintf(tp, sizeof tp, "%sFirstPersonPlus\\vignette.png", g_dir);
        tex = pCreateTexture(tp);
        Log("vineta: textura %d", tex);
    }
    bool wasDown = false; int tick = 0; int lastFp = 0; bool fpWarned = false; DWORD lastCheck = GetTickCount();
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
        // vineta solo en primera persona
        int fp = g_fpFrames.load();
        bool fpNow = fp != lastFp; if (tick % 10 == 0) lastFp = fp;
        static int fpRecent = 0; fpRecent = fpNow ? 10 : (fpRecent > 0 ? fpRecent - 1 : 0);
        if (g_on.load() && fpRecent > 0 && tex >= 0 && S.vignette > 0.f && pDrawImage &&
            !callB(N::IS_SCREEN_FADED_OUT) && !callB(N::GET_IS_LOADING_SCREEN_ACTIVE))
            pDrawImage(tex, 0.f, 0.f, 1.f, 1.f, clampf(S.vignette, 0.f, 1.f));
        if (!fpWarned && hooked && GetTickCount() - lastCheck > 20000) {
            lastCheck = GetTickCount();
            if (g_fpFrames.load() == 0) { Log("aun no ha pasado ningun frame de primera persona (F7 de VODKA activado?)"); }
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
        { HMODULE pinned; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&OnPublish, &pinned); }  // el gancho apunta aqui: nunca se descarga
        InitializeCriticalSection(&g_logLock);
        GetModuleFileNameA(mod, g_dir, MAX_PATH);
        if (char* s = strrchr(g_dir, '\\')) s[1] = 0; else g_dir[0] = 0;
        HMODULE vh = GetModuleHandleA("ViceHook.dll");
        if (!vh) { Log("ViceHook.dll no esta cargado"); return TRUE; }
        bool ok = Get(vh, "scriptRegister", pScriptRegister) & Get(vh, "scriptUnregister", pScriptUnregister) &
                  Get(vh, "scriptWait", pScriptWait) & Get(vh, "nativeInit", pNativeInit) &
                  Get(vh, "nativePush64", pNativePush64) & Get(vh, "nativeCall", pNativeCall) & Get(vh, "getGameBase", pGetGameBase);
        Get(vh, "logLine", pLogLine); Get(vh, "showNotification", pShowNotification);
        Get(vh, "createTexture", pCreateTexture); Get(vh, "drawImage", pDrawImage);
        if (!ok) { Log("a ViceHook le faltan funciones"); return TRUE; }
        pScriptRegister(mod, ScriptMain);
    } else if (reason == DLL_PROCESS_DETACH) {
        // El gancho apunta a codigo de este modulo: al descargarlo (recarga de plugins) se apaga y el stub
        // sigue saltando a VODKA. g_on=false hace que OnPublish no haga nada; aun asi, no recargues en caliente.
        g_on.store(false);
        if (pScriptUnregister) pScriptUnregister(g_self);
    }
    return TRUE;
}
