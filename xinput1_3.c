#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#include "trampoline.h"

/* ---------- proxy plumbing for XINPUT1_3 ---------- */

static HMODULE g_selfModule = NULL;
static HMODULE g_real = NULL;
static SRWLOCK g_realLock = SRWLOCK_INIT;

static void ensure_real(void)
{
    if (g_real) return;
    AcquireSRWLockExclusive(&g_realLock);
    if (!g_real)
    {
        wchar_t path[MAX_PATH];
        GetSystemDirectoryW(path, MAX_PATH);
        wcscat_s(path, MAX_PATH, L"\\xinput1_3.dll");
        g_real = LoadLibraryW(path);
    }
    ReleaseSRWLockExclusive(&g_realLock);
}

typedef DWORD (WINAPI *F_GetState)(DWORD, void*);
typedef DWORD (WINAPI *F_SetState)(DWORD, void*);
typedef DWORD (WINAPI *F_GetCaps)(DWORD, DWORD, void*);
typedef void  (WINAPI *F_Enable)(BOOL);
typedef DWORD (WINAPI *F_GetBattery)(DWORD, BYTE, void*);
typedef DWORD (WINAPI *F_GetKeystroke)(DWORD, DWORD, void*);
typedef DWORD (WINAPI *F_GetAudioIds)(DWORD, void*, void*, void*);

__declspec(dllexport) DWORD WINAPI XInputGetState(DWORD i, void* s)
{
    ensure_real();
    F_GetState f = (F_GetState)GetProcAddress(g_real, "XInputGetState");
    return f ? f(i, s) : ERROR_DEVICE_NOT_CONNECTED;
}

__declspec(dllexport) DWORD WINAPI XInputSetState(DWORD i, void* s)
{
    ensure_real();
    F_SetState f = (F_SetState)GetProcAddress(g_real, "XInputSetState");
    return f ? f(i, s) : ERROR_DEVICE_NOT_CONNECTED;
}

__declspec(dllexport) DWORD WINAPI XInputGetCapabilities(DWORD i, DWORD flags, void* c)
{
    ensure_real();
    F_GetCaps f = (F_GetCaps)GetProcAddress(g_real, "XInputGetCapabilities");
    return f ? f(i, flags, c) : ERROR_DEVICE_NOT_CONNECTED;
}

__declspec(dllexport) void WINAPI XInputEnable(BOOL enable)
{
    ensure_real();
    F_Enable f = (F_Enable)GetProcAddress(g_real, "XInputEnable");
    if (f) f(enable);
}

__declspec(dllexport) DWORD WINAPI XInputGetBatteryInformation(DWORD i, BYTE type, void* b)
{
    ensure_real();
    F_GetBattery f = (F_GetBattery)GetProcAddress(g_real, "XInputGetBatteryInformation");
    return f ? f(i, type, b) : ERROR_DEVICE_NOT_CONNECTED;
}

__declspec(dllexport) DWORD WINAPI XInputGetKeystroke(DWORD i, DWORD flags, void* k)
{
    ensure_real();
    F_GetKeystroke f = (F_GetKeystroke)GetProcAddress(g_real, "XInputGetKeystroke");
    return f ? f(i, flags, k) : ERROR_DEVICE_NOT_CONNECTED;
}

__declspec(dllexport) DWORD WINAPI XInputGetAudioDeviceIds(DWORD i, void* render, void* cnt, void* capture)
{
    ensure_real();
    F_GetAudioIds f = (F_GetAudioIds)GetProcAddress(g_real, "XInputGetAudioDeviceIds");
    return f ? f(i, render, cnt, capture) : ERROR_DEVICE_NOT_CONNECTED;
}

__declspec(dllexport) DWORD WINAPI XInputGetDSoundAudioDeviceGuids(DWORD i, void* a, void* b)
{
    (void)i; (void)a; (void)b;
    return ERROR_DEVICE_NOT_CONNECTED;
}

__declspec(dllexport) DWORD WINAPI XInputGetStateEx(DWORD i, void* s)
{
    ensure_real();
    F_GetState f = (F_GetState)GetProcAddress(g_real, (LPCSTR)100);
    if (!f) f = (F_GetState)GetProcAddress(g_real, "XInputGetState");
    return f ? f(i, s) : ERROR_DEVICE_NOT_CONNECTED;
}

/* ---------- infinite slider hook ---------- */

#define TARGET_RVA   0x1183ce0ULL
#define STOLEN_LEN   16

static const unsigned char kExpected[STOLEN_LEN] = {
    0x40, 0x53, 0x48, 0x83, 0xEC, 0x40, 0x83, 0xB9,
    0xB8, 0x02, 0x00, 0x00, 0x00, 0x48, 0x8B, 0xD9
};

static volatile LONG g_hits = 0;
static float* g_factorImm = NULL;
static wchar_t g_logPath[MAX_PATH] = {0};
static CRITICAL_SECTION g_cs;

static void logline(const char* fmt, ...)
{
    if (!g_logPath[0]) return;
    EnterCriticalSection(&g_cs);
    HANDLE h = CreateFileW(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE)
    {
        char buf[512];
        va_list ap; va_start(ap, fmt);
        int n = vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        if (n > 0) { DWORD w = 0; WriteFile(h, buf, (DWORD)n, &w, NULL); }
        CloseHandle(h);
    }
    LeaveCriticalSection(&g_cs);
}

static int readable_code(void* addr, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(addr, &mbi, sizeof(mbi))) return 0;
    if (mbi.State != MEM_COMMIT) return 0;
    DWORD prot = mbi.Protect & 0xFF;
    if (prot != PAGE_EXECUTE_READ && prot != PAGE_EXECUTE_READWRITE &&
        prot != PAGE_EXECUTE_WRITECOPY && prot != PAGE_EXECUTE) return 0;
    return ((uintptr_t)addr + n) <= ((uintptr_t)mbi.BaseAddress + mbi.RegionSize);
}

/* ---------- hook 2: SSlider::SetMinAndMaxValues (plain UMG sliders) ---------- */

#define SLIDER_RVA 0x183a760ULL

static const unsigned char kSliderExpected[14] = {
    0x0F, 0x2F, 0xCA,
    0xF3, 0x0F, 0x11, 0x89, 0x58, 0x03, 0x00, 0x00,
    0xF3, 0x0F, 0x11
};

static volatile LONG g_sliderHits = 0;

static void __fastcall slider_hook(void* self, float mn, float mx)
{
    LONG n = InterlockedIncrement(&g_sliderHits);
    float range = mx - mn;
    float omn = mn, omx = mx;
    if (g_factorImm && range > 0.0f && range < 1.0e9f)
    {
        float f = *g_factorImm;
        if (f > 0.0f)
        {
            mn -= range * f;
            mx += range * f;
        }
    }
    if (mn > mx) mx = mn;
    *(float*)((char*)self + 0x358) = mn;
    *(float*)((char*)self + 0x35c) = mx;
    if (n <= 200)
        logline("slider %ld self=%p orig=[%.6g,%.6g] -> [%.6g,%.6g]\n",
                n, self, omn, omx, mn, mx);
}

static void install_slider_hook(HMODULE exe)
{
    unsigned char* fn = (unsigned char*)exe + SLIDER_RVA;
    if (!readable_code(fn, 14)) { logline("ABORT slider: not readable\n"); return; }
    for (int i = 0; i < 14; i++)
    {
        if (fn[i] != kSliderExpected[i])
        {
            logline("ABORT slider: prologue mismatch %02x %02x %02x %02x\n",
                    fn[0], fn[1], fn[2], fn[3]);
            return;
        }
    }
    DWORD old = 0;
    if (!VirtualProtect(fn, 14, PAGE_EXECUTE_READWRITE, &old))
    {
        logline("ABORT slider: VirtualProtect %lu\n", (unsigned long)GetLastError());
        return;
    }
    unsigned char patch[14];
    patch[0] = 0xFF; patch[1] = 0x25; patch[2] = patch[3] = patch[4] = patch[5] = 0;
    void* hookaddr = (void*)&slider_hook;
    memcpy(patch + 6, &hookaddr, 8);
    memcpy(fn, patch, 14);
    FlushInstructionCache(GetCurrentProcess(), fn, 14);
    VirtualProtect(fn, 14, old, &old);
    logline("slider hook installed at %p\n", (void*)fn);
}

/* ---------- hook 3: UKismetMathLibrary::MapRangeClamped ---------- */

#define MAPRANGE_RVA 0x2e6b4c0ULL

static volatile LONG g_mapHits = 0;
static volatile LONG g_mapWidened = 0;

static float __fastcall maprange_hook(float value, float inA, float inB, float outA, float outB)
{
    LONG n = InterlockedIncrement(&g_mapHits);
    float t;
    float range = inB - inA;
    int normalized = (inA > -0.0001f && inA < 0.0001f && inB > 0.9999f && inB < 1.0001f);
    float span = outB - outA;
    int widen = normalized && span > 1.0f && span < 1.0e9f && g_factorImm && *g_factorImm > 0.0f;

    if (widen)
    {
        float f = *g_factorImm;
        outA -= span * f;
        outB += span * f;
        InterlockedIncrement(&g_mapWidened);
    }

    if (range > 1.0e-8f || range < -1.0e-8f)
    {
        t = (value - inA) / range;
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
    }
    else
    {
        t = (value < inB) ? 0.0f : 1.0f;
    }

    if (n <= 400)
        logline("map %ld in=[%.4g,%.4g]->[%.4g,%.4g] v=%.4g %s\n",
                n, inA, inB, outA, outB, value, widen ? "WIDEN" : "");

    return outA + t * (outB - outA);
}

static void install_maprange_hook(HMODULE exe)
{
    unsigned char* fn = (unsigned char*)exe + MAPRANGE_RVA;
    if (!readable_code(fn, 14)) { logline("ABORT maprange: not readable\n"); return; }
    DWORD old = 0;
    if (!VirtualProtect(fn, 14, PAGE_EXECUTE_READWRITE, &old))
    {
        logline("ABORT maprange: VirtualProtect %lu\n", (unsigned long)GetLastError());
        return;
    }
    unsigned char patch[14];
    patch[0] = 0xFF; patch[1] = 0x25; patch[2] = patch[3] = patch[4] = patch[5] = 0;
    void* hookaddr = (void*)&maprange_hook;
    memcpy(patch + 6, &hookaddr, 8);
    memcpy(fn, patch, 14);
    FlushInstructionCache(GetCurrentProcess(), fn, 14);
    VirtualProtect(fn, 14, old, &old);
    logline("maprange hook installed at %p\n", (void*)fn);
}

/* ---------- gated engine-level math patches (FClamp / FMin) ----------
 *
 * execFClamp(Value, Min, Max)  /  execFMin(A, B) are shared by every
 * Blueprint, so the old "always on" patches broke the whole game's math
 * (camera pitch = FMin(pitch, limit) returned the limit -> forced look-up,
 * Clamp lost its upper bound -> camera flips over).
 *
 * Mode 0 normal : original code, no patching.
 * Mode 1 gated  : only the normalised (0..1) case is widened:
 *                   FClamp(v, 0, 1) -> v            (upper bound lifted)
 *                   FMin(x, 1.0)    -> max(x, 1.0)  (1.0 cap lifted)
 *                 Camera-style bounds (89.0, 70.0, ...) behave normally.
 * Mode 2 legacy : the old aggressive patches (feature-complete but breaks
 *                 cameras), reachable with F7 as a fallback.
 */

#define FCLAMP_MINSS_RVA  0x32fb4c3ULL  /* minss xmm0, xmm1        (9-byte site) */
#define FCLAMP_JCC_RVA    0x32fb4bbULL  /* jb over the minss                    */
#define FCLAMP_BACK_RVA   0x32fb4ccULL  /* movss [rdi], xmm0                    */
#define FMIN_MINSS_RVA    0x32fbbc5ULL  /* minss xmm0, [rsp+0x40]  (6-byte site) */
#define FMIN_BACK_RVA     0x32fbbcbULL  /* setne cl                            */

static unsigned char* g_fcSite = NULL;
static unsigned char* g_fcJcc  = NULL;
static unsigned char* g_fmSite = NULL;
static unsigned char  g_fcOrig[9];
static unsigned char  g_fmOrig[6];
static unsigned char  g_fcJccOrig = 0;
static unsigned char* g_fcStub = NULL;
static unsigned char* g_fmStub = NULL;
static int            g_mathReady = 0;
static int            g_mathMode = 0;      /* what is installed right now: 0/1/2 */
static int            g_mathPreset = 1;    /* what to restore when the mod is re-enabled */

static unsigned char* find_cc_cave(HMODULE exe, size_t need)
{
    unsigned char* base = (unsigned char*)exe;
    IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return NULL;
    IMAGE_NT_HEADERS64* nt = (IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return NULL;
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++)
    {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        unsigned char* p = base + sec->VirtualAddress;
        size_t n = sec->Misc.VirtualSize;
        if (sec->SizeOfRawData && sec->SizeOfRawData < n) n = sec->SizeOfRawData;
        size_t run = 0;
        for (size_t k = 0; k < n; k++)
        {
            if (p[k] == 0xCC) { run++; if (run >= need) return p + k + 1 - run; }
            else run = 0;
        }
    }
    return NULL;
}

static size_t build_math_stubs(unsigned char* cave, HMODULE exe)
{
    static const unsigned char kOne[4] = {0x00, 0x00, 0x80, 0x3F};   /* 1.0f */
    intptr_t base = (intptr_t)exe;
    unsigned char* s = cave;
    size_t p = 0, jb, jne1, jne2, jmp1, jmp2, ripOne, oneOff, done, useMax, useMin;

    /* ---- FClamp: execFClamp(Value, Min, Max) ---- */
    g_fcStub = s;
    memcpy(s + p, "\xF3\x0F\x10\x64\x24\x38", 6); p += 6;  /* movss xmm4,[rsp+0x38] Value */
    memcpy(s + p, "\xF3\x0F\x10\x54\x24\x40", 6); p += 6;  /* movss xmm2,[rsp+0x40] Min   */
    memcpy(s + p, "\xF3\x0F\x10\x5C\x24\x48", 6); p += 6;  /* movss xmm3,[rsp+0x48] Max   */
    memcpy(s + p, "\x0F\x2F\xE2", 3); p += 3;              /* comiss xmm4,xmm2            */
    jb = p; s[p++] = 0x72; s[p++] = 0x00;                  /* jb useMin                   */
    memcpy(s + p, "\x0F\x57\xED", 3); p += 3;              /* xorps xmm5,xmm5             */
    memcpy(s + p, "\x0F\x2F\xD5", 3); p += 3;              /* comiss xmm2,xmm5  Min==0?   */
    jne1 = p; s[p++] = 0x75; s[p++] = 0x00;                /* jne useMax                  */
    s[p++] = 0xF3; s[p++] = 0x0F; s[p++] = 0x10; s[p++] = 0x2D;  /* movss xmm5,[rip+1.0]  */
    ripOne = p;
    { int32_t z = 0; memcpy(s + p, &z, 4); }
    p += 4;
    memcpy(s + p, "\x0F\x2F\xDD", 3); p += 3;              /* comiss xmm3,xmm5  Max==1?   */
    jne2 = p; s[p++] = 0x75; s[p++] = 0x00;                /* jne useMax                  */
    memcpy(s + p, "\x0F\x28\xC4", 3); p += 3;              /* movaps xmm0,xmm4  -> Value  */
    jmp1 = p; s[p++] = 0xEB; s[p++] = 0x00;                /* jmp done                    */
    useMax = p;
    memcpy(s + p, "\x0F\x28\xC3", 3); p += 3;              /* movaps xmm0,xmm3            */
    memcpy(s + p, "\xF3\x0F\x5D\xC4", 4); p += 4;          /* minss xmm0,xmm4             */
    jmp2 = p; s[p++] = 0xEB; s[p++] = 0x00;                /* jmp done                    */
    useMin = p;
    memcpy(s + p, "\x0F\x28\xC2", 3); p += 3;              /* movaps xmm0,xmm2            */
    done = p;
    memcpy(s + p, "\x48\x8B\x5C\x24\x30", 5); p += 5;      /* mov rbx,[rsp+0x30]          */
    s[p++] = 0xE9;                                          /* jmp FCLAMP_BACK_RVA         */
    {
        int32_t d = (int32_t)((base + FCLAMP_BACK_RVA) - ((intptr_t)s + p + 4));
        memcpy(s + p, &d, 4);
    }
    p += 4;

    /* ---- FMin: execFMin(A, B) ---- */
    g_fmStub = s + p;
    {
        size_t jne3;
        s[p++] = 0x9C;                                     /* pushfq (setne needs ZF)     */
        memcpy(s + p, "\xF3\x0F\x10\x54\x24\x40", 6); p += 6;  /* movss xmm2,[rsp+0x40] B */
        memcpy(s + p, "\xF3\x0F\x10\x5C\x24\x48", 6); p += 6;  /* movss xmm3,[rsp+0x48] A */
        memcpy(s + p, "\xF3\x0F\x5D\xD3", 4); p += 4;      /* minss xmm2,xmm3             */
        s[p++] = 0xF3; s[p++] = 0x0F; s[p++] = 0x10; s[p++] = 0x25;
        size_t rip2 = p;
        { int32_t z = 0; memcpy(s + p, &z, 4); }
        p += 4;                                            /* movss xmm4,[rip+1.0]        */
        memcpy(s + p, "\x0F\x2F\xD4", 3); p += 3;          /* comiss xmm2,xmm4            */
        jne3 = p; s[p++] = 0x75; s[p++] = 0x00;            /* jne skipMax                 */
        memcpy(s + p, "\xF3\x0F\x5F\xD3", 4); p += 4;      /* maxss xmm2,xmm3             */
        size_t skipMax = p;
        memcpy(s + p, "\x0F\x28\xC2", 3); p += 3;          /* movaps xmm0,xmm2            */
        s[p++] = 0x9D;                                     /* popfq                       */
        s[p++] = 0xE9;                                     /* jmp FMIN_BACK_RVA           */
        {
            int32_t d = (int32_t)((base + FMIN_BACK_RVA) - ((intptr_t)s + p + 4));
            memcpy(s + p, &d, 4);
        }
        p += 4;
        s[jne3 + 1] = (unsigned char)(skipMax - (jne3 + 2));
        oneOff = (p + 3) & ~(size_t)3;
        memcpy(s + oneOff, kOne, 4);
        {
            int32_t d = (int32_t)(((intptr_t)s + oneOff) - ((intptr_t)s + rip2 + 4));
            memcpy(s + rip2, &d, 4);
        }
        p = oneOff + 4;
    }

    /* FClamp stub's 1.0 constant sits after the FMin stub's code. */
    oneOff = (p + 3) & ~(size_t)3;
    memcpy(s + oneOff, kOne, 4);
    {
        int32_t d = (int32_t)(((intptr_t)s + oneOff) - ((intptr_t)s + ripOne + 4));
        memcpy(s + ripOne, &d, 4);
    }
    p = oneOff + 4;

    s[jb + 1]   = (unsigned char)(useMin - (jb + 2));
    s[jne1 + 1] = (unsigned char)(useMax - (jne1 + 2));
    s[jne2 + 1] = (unsigned char)(useMax - (jne2 + 2));
    s[jmp1 + 1] = (unsigned char)(done - (jmp1 + 2));
    s[jmp2 + 1] = (unsigned char)(done - (jmp2 + 2));
    return p;
}

static int put_code(void* addr, const void* data, size_t n)
{
    DWORD old = 0;
    if (!VirtualProtect(addr, n, PAGE_EXECUTE_READWRITE, &old)) return 0;
    memcpy(addr, data, n);
    VirtualProtect(addr, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), addr, n);
    return 1;
}

static void apply_math(int mode)
{
    if (!g_mathReady) { g_mathMode = mode; return; }
    unsigned char fc[9], fm[6], jcc;
    if (mode == 0)
    {
        memcpy(fc, g_fcOrig, 9);
        memcpy(fm, g_fmOrig, 6);
        jcc = g_fcJccOrig;
    }
    else if (mode == 1)
    {
        int32_t d;
        fc[0] = 0xE9;
        d = (int32_t)((intptr_t)g_fcStub - ((intptr_t)g_fcSite + 5));
        memcpy(fc + 1, &d, 4);
        memset(fc + 5, 0x90, 4);
        fm[0] = 0xE9;
        d = (int32_t)((intptr_t)g_fmStub - ((intptr_t)g_fmSite + 5));
        memcpy(fm + 1, &d, 4);
        fm[5] = 0x90;
        jcc = 0x06;                                  /* jb -> patched site (stub) */
    }
    else
    {
        static const unsigned char legacy[9] = {0x0F,0x28,0xC1,0x90,0x48,0x8B,0x5C,0x24,0x30};
        memcpy(fc, legacy, 9);
        memset(fm, 0x90, 6);
        jcc = g_fcJccOrig;
    }
    if (!put_code(g_fcSite, fc, 9) ||
        !put_code(g_fcJcc, &jcc, 1) ||
        !put_code(g_fmSite, fm, 6))
    {
        logline("math: patch write failed\n");
        return;
    }
    g_mathMode = mode;
    logline("math mode -> %s\n", mode == 0 ? "normal" : (mode == 1 ? "gated" : "legacy"));
}

static int math_prepare(HMODULE exe)
{
    unsigned char* fc  = (unsigned char*)exe + FCLAMP_MINSS_RVA;
    unsigned char* jc  = (unsigned char*)exe + FCLAMP_JCC_RVA;
    unsigned char* fm  = (unsigned char*)exe + FMIN_MINSS_RVA;
    static const unsigned char e_fc[9] = {0xF3,0x0F,0x5D,0xC1,0x48,0x8B,0x5C,0x24,0x30};
    static const unsigned char e_fm[6] = {0xF3,0x0F,0x5D,0x44,0x24,0x40};
    if (!readable_code(fc, 9) || !readable_code(fm, 6) || !readable_code(jc, 2))
    {
        logline("math: not readable\n");
        return 0;
    }
    if (memcmp(fc, e_fc, 9) != 0 || memcmp(fm, e_fm, 6) != 0 || jc[0] != 0x72 || jc[1] != 0x0A)
    {
        logline("math: pattern mismatch\n");
        return 0;
    }
    memcpy(g_fcOrig, fc, 9);
    memcpy(g_fmOrig, fm, 6);
    g_fcJccOrig = jc[1];
    g_fcSite = fc;
    g_fcJcc = jc + 1;          /* displacement byte of the jb, not the opcode */
    g_fmSite = fm;

    unsigned char* cave = find_cc_cave(exe, 0x100);
    if (!cave)
    {
        logline("math: no usable code cave\n");
        return 0;
    }
    DWORD old = 0;
    if (!VirtualProtect(cave, 0x100, PAGE_EXECUTE_READWRITE, &old))
    {
        logline("math: cave protect failed\n");
        return 0;
    }
    memset(cave, 0x90, 0x100);
    g_mathReady = 1;
    size_t size = build_math_stubs(cave, exe);
    FlushInstructionCache(GetCurrentProcess(), cave, 0x100);
    logline("math stubs %p size=%zu (fclamp=%p fmin=%p)\n",
            (void*)cave, size, (void*)g_fcStub, (void*)g_fmStub);
    return 1;
}

static DWORD WINAPI watch_thread(LPVOID unused)
{
    (void)unused;
    LONG last = -1;
    LONG last2 = -1;
    for (;;)
    {
        LONG now = g_hits;
        if (now != last || g_sliderHits != last2)
        {
            logline("ranged=%ld slider=%ld map=%ld widened=%ld factor=%.2f math=%s\n",
                    now, g_sliderHits, g_mapHits, g_mapWidened, g_factorImm ? *g_factorImm : -1.0f,
                    g_mathMode == 0 ? "normal" : (g_mathMode == 1 ? "gated" : "legacy"));
            last = now; last2 = g_sliderHits;
        }
        int f8 = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
        static int prev8 = 0;
        if (f8 && !prev8 && g_factorImm)
        {
            float f = (*g_factorImm > 0.0f) ? 0.0f : 4.0f;
            *g_factorImm = f;
            logline("toggle -> factor %.2f\n", f);
            apply_math(f > 0.0f ? g_mathPreset : 0);
        }
        prev8 = f8;

        int f7 = (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
        static int prev7 = 0;
        if (f7 && !prev7)
        {
            g_mathPreset = (g_mathPreset == 2) ? 1 : 2;
            if (g_factorImm && *g_factorImm > 0.0f)
                apply_math(g_mathPreset);
            logline("math preset -> %s (F7)\n",
                    g_mathPreset == 2 ? "legacy/aggressive" : "gated 0..1");
        }
        prev7 = f7;

        int f9 = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
        static int prev9 = 0;
        if (f9 && !prev9 && g_factorImm)
        {
            static const float cyc[] = {1.0f, 4.0f, 9.0f};
            static int idx = 1;
            idx = (idx + 1) % 3;
            *g_factorImm = cyc[idx];
            logline("factor -> x%.1f (max ~%.1fx)\n", cyc[idx], cyc[idx] * 2.0f + 1.0f);
        }
        prev9 = f9;
        Sleep(250);
    }
    return 0;
}

static DWORD WINAPI init_thread(LPVOID unused)
{
    (void)unused;
    Sleep(2500);

    wchar_t dllPath[MAX_PATH] = {0};
    GetModuleFileNameW(g_selfModule, dllPath, MAX_PATH);
    wcscpy_s(g_logPath, MAX_PATH, dllPath);
    wchar_t* slash = wcsrchr(g_logPath, L'\\');
    if (slash) wcscpy_s(slash + 1, MAX_PATH - (size_t)(slash + 1 - g_logPath), L"modlog.txt");

    InitializeCriticalSection(&g_cs);
    logline("=== proxy dll loaded pid=%lu ===\n", (unsigned long)GetCurrentProcessId());

    HMODULE exe = GetModuleHandleW(NULL);
    unsigned char* target = (unsigned char*)exe + TARGET_RVA;
    logline("exe=%p target=%p\n", (void*)exe, (void*)target);

    if (!readable_code(target, STOLEN_LEN)) { logline("ABORT: target not readable\n"); return 0; }
    for (int i = 0; i < STOLEN_LEN; i++)
    {
        if (target[i] != kExpected[i])
        {
            logline("ABORT: prologue mismatch: %02x %02x %02x %02x %02x %02x\n",
                    target[0], target[1], target[2], target[3], target[4], target[5]);
            return 0;
        }
    }

    unsigned char* tramp = (unsigned char*)VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tramp) { logline("ABORT: alloc failed\n"); return 0; }

    size_t fimm = 0;
    size_t tsize = build_trampoline(tramp, target, STOLEN_LEN, target + STOLEN_LEN, &g_hits, 4.0f, &fimm);
    if (!tsize) { logline("ABORT: build failed\n"); return 0; }
    g_factorImm = (float*)(tramp + fimm);
    logline("trampoline=%p size=%zu\n", (void*)tramp, tsize);

    unsigned char patch[STOLEN_LEN];
    patch[0] = 0xFF; patch[1] = 0x25; patch[2] = patch[3] = patch[4] = patch[5] = 0;
    memcpy(patch + 6, &tramp, 8);
    for (size_t i = 14; i < STOLEN_LEN; i++) patch[i] = 0x90;

    DWORD old = 0;
    if (!VirtualProtect(target, STOLEN_LEN, PAGE_EXECUTE_READWRITE, &old))
    {
        logline("ABORT: VirtualProtect %lu\n", (unsigned long)GetLastError());
        return 0;
    }
    memcpy(target, patch, STOLEN_LEN);
    FlushInstructionCache(GetCurrentProcess(), target, STOLEN_LEN);
    VirtualProtect(target, STOLEN_LEN, old, &old);

    logline("hook installed factor=%.2f\n", *g_factorImm);
    install_slider_hook(exe);
    install_maprange_hook(exe);
    if (math_prepare(exe)) apply_math(1);
    else logline("math patches disabled (slider widening still active)\n");
    CreateThread(NULL, 0, watch_thread, NULL, 0, NULL);
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_selfModule = (HMODULE)inst;
        DisableThreadLibraryCalls(inst);
        CreateThread(NULL, 0, init_thread, NULL, 0, NULL);
    }
    return TRUE;
}



