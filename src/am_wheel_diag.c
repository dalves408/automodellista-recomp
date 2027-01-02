/**
 * Wheel diagnostics, only in a build made with -DAM_WHEEL_DEBUG=ON.
 *
 * Asks DirectInput itself about every game controller, before SDL opens the
 * wheel: SDL reports a failed force feedback start without its reason. For
 * each device that claims force feedback the start is done step by step, as
 * SDL does it, with every result code. Nothing here moves the wheel: effects
 * are made and freed, never started.
 */
#define DIRECTINPUT_VERSION 0x0800
#define COBJMACROS
#include <windows.h>
#include <dinput.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static const char *hr_name(HRESULT h)
{
    switch ((unsigned)h) {
    case 0x00000000: return "ok";
    case 0x00000001: return "ok, nothing to do";
    case 0x80004001: return "not implemented";
    case 0x80004002: return "no such interface";
    case 0x80004005: return "generic failure";
    case 0x80040154: return "class not registered: the force feedback driver is missing";
    case 0x80040200: return "driver error";
    case 0x80040201: return "device full";
    case 0x80040202: return "more data";
    case 0x80040203: return "not downloaded";
    case 0x80040205: return "not exclusively acquired";
    case 0x80040206: return "incomplete effect";
    case 0x80070005: return "another program has it exclusively, or access denied";
    case 0x8007000C: return "not acquired";
    case 0x8007001E: return "input lost";
    case 0x80070057: return "bad parameter";
    case 0x800700AA: return "acquired already";
    case 0x8007007E: return "driver DLL not found";
    case 0x800700C1: return "driver DLL of the wrong kind";
    }
    return "?";
}

static HRESULT step(const char *what, HRESULT h)
{
    fprintf(stderr, "  [WHEELDIAG]     %s: 0x%08X %s\n", what, (unsigned)h, hr_name(h));
    fflush(stderr);
    return h;
}

/* The DLL behind a force feedback driver's class id. */
static void driver_dll(const GUID *g)
{
    WCHAR id[64], key[160], dll[MAX_PATH] = L"", full[MAX_PATH] = L"";
    DWORD n = sizeof dll;
    LONG r;
    if (!StringFromGUID2(g, id, 64)) return;
    swprintf(key, 160, L"CLSID\\%ls\\InprocServer32", id);
    r = RegGetValueW(HKEY_CLASSES_ROOT, key, NULL, RRF_RT_REG_SZ, NULL, dll, &n);
    if (r) { fprintf(stderr, "  [WHEELDIAG]     driver class %ls: not registered (%ld)\n", id, r); return; }
    ExpandEnvironmentStringsW(dll, full, MAX_PATH);
    fprintf(stderr, "  [WHEELDIAG]     driver class %ls: %ls%s\n", id, full,
            wcschr(full, L'\\') && GetFileAttributesW(full) == INVALID_FILE_ATTRIBUTES ? " (FILE MISSING)" : "");
}

typedef struct { char list[512]; int n; } Effects;

static BOOL CALLBACK on_effect(LPCDIEFFECTINFOW e, LPVOID p)
{
    Effects *f = p;
    size_t at = strlen(f->list);
    f->n++;
    if (at + 2 < sizeof f->list) snprintf(f->list + at, sizeof f->list - at, "%s%ls", at ? ", " : "", e->tszName);
    return DIENUM_CONTINUE;
}

static BOOL CALLBACK on_axis(LPCDIDEVICEOBJECTINSTANCEW o, LPVOID p)
{
    fprintf(stderr, "  [WHEELDIAG]     axis at %lu%s: %ls\n", o->dwOfs,
            o->dwFlags & DIDOI_FFACTUATOR ? " (force feedback motor)" : "", o->tszName);
    ++*(int *)p;
    return DIENUM_CONTINUE;
}

static void try_effect(IDirectInputDevice8W *d, const GUID *type, const char *what, void *par, DWORD size)
{
    DIEFFECT e;
    DWORD axis = DIJOFS_X;
    LONG dir = 0;
    IDirectInputEffect *fx = NULL;
    HRESULT h;
    char t[64];
    memset(&e, 0, sizeof e);
    e.dwSize = sizeof e;
    e.dwFlags = DIEFF_CARTESIAN | DIEFF_OBJECTOFFSETS;
    e.dwDuration = INFINITE;
    e.dwGain = DI_FFNOMINALMAX;
    e.dwTriggerButton = DIEB_NOTRIGGER;
    e.cAxes = 1;
    e.rgdwAxes = &axis;
    e.rglDirection = &dir;
    e.cbTypeSpecificParams = size;
    e.lpvTypeSpecificParams = par;
    h = IDirectInputDevice8_CreateEffect(d, type, &e, &fx, NULL);
    snprintf(t, sizeof t, "make a %s effect (not started)", what);
    step(t, h);
    if (SUCCEEDED(h) && fx) { step("  send it to the wheel", IDirectInputEffect_Download(fx)); IDirectInputEffect_Unload(fx); }
    if (fx) IDirectInputEffect_Release(fx);
}

typedef struct { IDirectInput8W *di; HWND w; int n; } Enum;

static void probe(Enum *x, const DIDEVICEINSTANCEW *in)
{
    IDirectInputDevice8W *d = NULL;
    DIDEVCAPS c;
    DIPROPDWORD v;
    DIPROPGUIDANDPATH path;
    DWORD st = 0;
    Effects fx;
    int axes = 0;
    HRESULT h;

    fprintf(stderr, "  [WHEELDIAG] device %d: %ls | product %04X:%04X | type 0x%08lX | usage %04X:%04X\n", x->n, in->tszProductName,
            LOWORD(in->guidProduct.Data1), HIWORD(in->guidProduct.Data1), in->dwDevType, in->wUsagePage, in->wUsage);
    if (FAILED(h = IDirectInput8_CreateDevice(x->di, &in->guidInstance, &d, NULL))) { step("open", h); return; }
    memset(&path, 0, sizeof path);
    path.diph.dwSize = sizeof path;
    path.diph.dwHeaderSize = sizeof path.diph;
    path.diph.dwHow = DIPH_DEVICE;
    if (SUCCEEDED(IDirectInputDevice8_GetProperty(d, DIPROP_GUIDANDPATH, &path.diph)))
        fprintf(stderr, "  [WHEELDIAG]     path %ls\n", path.wszPath);
    memset(&c, 0, sizeof c);
    c.dwSize = sizeof c;
    if (FAILED(h = IDirectInputDevice8_GetCapabilities(d, &c))) step("capabilities", h);
    fprintf(stderr, "  [WHEELDIAG]     axes %lu buttons %lu hats %lu | flags 0x%08lX%s%s | firmware %lu hardware %lu driver %lu\n",
            c.dwAxes, c.dwButtons, c.dwPOVs, c.dwFlags, c.dwFlags & DIDC_FORCEFEEDBACK ? " FORCE FEEDBACK" : " no force feedback",
            c.dwFlags & DIDC_EMULATED ? " emulated" : "", c.dwFirmwareRevision, c.dwHardwareRevision, c.dwFFDriverVersion);
    if (!(c.dwFlags & DIDC_FORCEFEEDBACK)) goto done;

    driver_dll(&in->guidFFDriver);
    step("exclusive access", IDirectInputDevice8_SetCooperativeLevel(d, x->w, DISCL_EXCLUSIVE | DISCL_BACKGROUND));
    step("data format", IDirectInputDevice8_SetDataFormat(d, &c_dfDIJoystick2));
    IDirectInputDevice8_EnumObjects(d, on_axis, &axes, DIDFT_AXIS);
    if (FAILED(step("acquire", IDirectInputDevice8_Acquire(d)))) goto done;
    step("reset the motor", IDirectInputDevice8_SendForceFeedbackCommand(d, DISFFC_RESET));
    step("motor on", IDirectInputDevice8_SendForceFeedbackCommand(d, DISFFC_SETACTUATORSON));
    if (SUCCEEDED(step("motor state", IDirectInputDevice8_GetForceFeedbackState(d, &st))))
        fprintf(stderr, "  [WHEELDIAG]     state 0x%08lX:%s%s%s%s%s%s\n", st,
                st & DIGFFS_ACTUATORSON ? " motor-on" : "", st & DIGFFS_ACTUATORSOFF ? " MOTOR-OFF" : "",
                st & DIGFFS_POWERON ? " power-on" : "", st & DIGFFS_POWEROFF ? " POWER-OFF" : "",
                st & DIGFFS_SAFETYSWITCHOFF ? " SAFETY-OFF" : "", st & DIGFFS_DEVICELOST ? " LOST" : "");
    memset(&fx, 0, sizeof fx);
    step("list the effects", IDirectInputDevice8_EnumEffects(d, on_effect, &fx, DIEFT_ALL));
    fprintf(stderr, "  [WHEELDIAG]     %d effects: %s\n", fx.n, fx.list);
    memset(&v, 0, sizeof v);
    v.diph.dwSize = sizeof v;
    v.diph.dwHeaderSize = sizeof v.diph;
    v.diph.dwHow = DIPH_DEVICE;
    if (SUCCEEDED(step("read the gain", IDirectInputDevice8_GetProperty(d, DIPROP_FFGAIN, &v.diph))))
        fprintf(stderr, "  [WHEELDIAG]     gain %lu of 10000\n", v.dwData);
    {
        DICONSTANTFORCE cf = { 0 };
        DICONDITION cond;
        DIPERIODIC per;
        memset(&cond, 0, sizeof cond);
        memset(&per, 0, sizeof per);
        per.dwPeriod = 70000;
        try_effect(d, &GUID_ConstantForce, "constant", &cf, sizeof cf);
        try_effect(d, &GUID_Spring, "spring", &cond, sizeof cond);
        try_effect(d, &GUID_Damper, "damper", &cond, sizeof cond);
        try_effect(d, &GUID_Sine, "sine", &per, sizeof per);
    }
    IDirectInputDevice8_SendForceFeedbackCommand(d, DISFFC_RESET);
    IDirectInputDevice8_Unacquire(d);
done:
    IDirectInputDevice8_Release(d);
}

static BOOL CALLBACK on_device(LPCDIDEVICEINSTANCEW in, LPVOID p)
{
    Enum *x = p;
    x->n++;
    __try { probe(x, in); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        fprintf(stderr, "  [WHEELDIAG]     the device's driver crashed: 0x%08lX\n", GetExceptionCode());
    }
    fflush(stderr);
    return DIENUM_CONTINUE;
}

/* Programs that are known to hold or change wheels. Only these names are ever logged. */
static void programs(void)
{
    static const WCHAR *k[] = { L"fanatec", L"fanalab", L"fwpnp", L"steam.exe", L"ghub", L"lghub", L"x360ce", L"vjoy",
                                L"simhub", L"irffb", L"joytokey", L"rewasd", L"hidhide" };
    PROCESSENTRY32W e;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    int ok, n = 0;
    size_t i;
    fprintf(stderr, "  [WHEELDIAG] wheel programs running:");
    e.dwSize = sizeof e;
    for (ok = s != INVALID_HANDLE_VALUE && Process32FirstW(s, &e); ok; ok = Process32NextW(s, &e)) {
        WCHAR low[MAX_PATH];
        wcscpy_s(low, MAX_PATH, e.szExeFile);
        _wcslwr_s(low, MAX_PATH);
        for (i = 0; i < sizeof k / sizeof k[0]; i++)
            if (wcsstr(low, k[i])) { fprintf(stderr, " %ls", e.szExeFile); n++; break; }
    }
    if (s != INVALID_HANDLE_VALUE) CloseHandle(s);
    fprintf(stderr, "%s | Steam overlay in the game: %s\n", n ? "" : " none",
            GetModuleHandleW(L"gameoverlayrenderer64.dll") ? "yes" : "no");
}

void am_wheel_diag_probe(void)
{
    Enum x = { 0 };
    HRESULT h;
    fprintf(stderr, "  [WHEELDIAG] ---- DirectInput, before the game opens the wheel ----\n");
    programs();
    x.w = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 1, 1, NULL, NULL, GetModuleHandleW(NULL), NULL);
    h = DirectInput8Create(GetModuleHandleW(NULL), DIRECTINPUT_VERSION, &IID_IDirectInput8W, (void **)&x.di, NULL);
    if (FAILED(h)) step("start DirectInput", h);
    else {
        IDirectInput8_EnumDevices(x.di, DI8DEVCLASS_GAMECTRL, on_device, &x, DIEDFL_ATTACHEDONLY);
        IDirectInput8_Release(x.di);
    }
    if (x.w) DestroyWindow(x.w);
    fprintf(stderr, "  [WHEELDIAG] ---- %d game controllers ----\n", x.n);
    fflush(stderr);
}
