/*
 * GpuLedOff - turn off Colorful iGame GPU LED and motherboard ARGB.
 *
 * GPU:  iGameGCard_Init -> Set_FPS -> Set_DeviceCalc -> Set_EasyCalc
 *       -> Set_RGBList(all-zero RGB)  [the only call that really writes I2C]
 *
 * Board: iGameMBoard_Init -> Set_FPS -> Get_Device_Info
 *       -> zero per-channel RGB floats -> Set_EasyCalc
 *       -> RGBDevice::setEasyCalcData -> B760W4::getMessageList -> B760W4::writeData
 *       The last three are required: the public Set_* calls only update the
 *       DLL's in-memory state, they never send a HID report.
 *
 * No logging, no window, no leftover process.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <shellapi.h>

typedef int  (__cdecl *FN_VOID_RINT)(void);
typedef void (__cdecl *FN_VOID)(void);
typedef int  (__cdecl *FN_PTR_INT)(void);   /* returns the device count */
typedef int  (__cdecl *FN_INFO)(int idx, unsigned char *buf, int size);
typedef int  (__cdecl *FN_FPS)(int fps);
typedef int  (__cdecl *FN_DEVCALC)(unsigned char *dev);
typedef int  (__cdecl *FN_DEVCALC2)(unsigned char *dev, unsigned char *prm);
typedef void (__cdecl *FN_THIS_VOID)(void *self);
typedef int  (__cdecl *FN_THIS_BOOL)(void *self);

/* layout of the 28576-byte iGameLEDDevice structure */
#define DEV_BUF_SIZE   65536
#define O_DEV_COUNT    272
#define O_CHANNEL      276
#define CHAN_STRIDE    1768
#define O_CH_EFFECT    152
#define O_CH_RGB       156          /* 3 floats: R G B intensity */

/* global singleton of the board manager, and offset of its device vector */
#define O_MBOARD_MGR   0x7d810
#define O_MGR_DEVICES  8

/* 颜色不在 28KB 结构里，而在设备对象内部的调色板数组：
 * 200 个 RGB = 10 条报文 x 20 色；3 个通道各占 60 颗灯珠，
 * 而一把风扇环只吃掉 20 颗 —— 即 60 = 3 把风扇串联 */
#define O_PAL_PTR      0x24b28
#define PAL_N          200
#define LEDS_PER_CH    60
#define LEDS_PER_FAN   20
#define CH_USED        3

/* 开灯时的观感：每把风扇一整圈彩虹，整体转 180°（黄落在原来蓝的位置） */
#define LIGHT_SAT      0.98
#define LIGHT_VAL      0.95
#define LIGHT_PHASE    0.5     /* 180°：黄蓝位置对调，纯旋转不出断层 */
/* 显卡单灯：电光蓝（候选 4，用户实测最满意） */
#define GPU_RGB_R      81
#define GPU_RGB_G      40
#define GPU_RGB_B      255


/* Diagnostics only. Compiled out of release builds so the program can never
 * write anything to disk: build with -DLEDOFF_DEBUG to enable. */
#ifdef LEDOFF_DEBUG
static void trace(const char *msg)
{
    FILE *f = fopen("C:////Users////Public////ledoff_trace.txt", "a");
    if (!f) return;
    fprintf(f, "%lu %s\n", GetTickCount(), msg);
    fclose(f);
}
#else
static void trace(const char *msg) { (void)msg; }
#endif

/* ------------------------------------------------------------ settings ---- */

/* settings.ini lives in %LOCALAPPDATA%\GpuLedOff (a normal user cannot write
 * to the install folder under ProgramData). A missing file means "turn
 * everything off", which is the default behaviour:
 *   [Lights]
 *   GpuOff=1
 *   BoardOff=1 */
/* 三态：0 = 关灯, 1 = 开灯, 2 = 不接管 */
#define MODE_OFF     0
#define MODE_ON      1
#define MODE_IGNORE  2

static int cfg_gpu_mode   = MODE_OFF;
static int cfg_board_mode = MODE_OFF;

static int key_is(const char *line, const char *key)
{
    size_t n = strlen(key);
    return _strnicmp(line, key, n) == 0;
}

static int value_of(const char *line)
{
    const char *p = strchr(line, '=');
    if (!p) return -1;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (_strnicmp(p, "on", 2) == 0)     return MODE_ON;
    if (_strnicmp(p, "ignore", 6) == 0) return MODE_IGNORE;
    if (*p == '0') return MODE_IGNORE;   /* 兼容老键：GpuOff=0 表示不接管 */
    return MODE_OFF;
}

static void load_settings(const char *exeDir)
{
    char path[MAX_PATH], line[512];
    FILE *f = NULL;

    /* per-user config first (the program folder under ProgramData is not
     * writable for a normal user), then the old location next to the exe */
    {
        char base[MAX_PATH];
        if (GetEnvironmentVariableA("LOCALAPPDATA", base, sizeof(base)) > 0) {
            _snprintf(path, sizeof(path), "%s\\GpuLedOff\\settings.ini", base);
            path[sizeof(path) - 1] = 0;
            f = fopen(path, "r");
        }
    }
    if (!f) {
        _snprintf(path, sizeof(path), "%s\\settings.ini", exeDir);
        path[sizeof(path) - 1] = 0;
        f = fopen(path, "r");
    }

    if (!f) { trace("settings: default"); return; }

    while (fgets(line, sizeof(line), f)) {
        int v;
        /* 新键优先；老键只在没有新键时才生效，保证旧配置仍然能读 */
        if (key_is(line, "GpuMode"))   { v = value_of(line); if (v >= 0) cfg_gpu_mode = v; }
        else if (key_is(line, "BoardMode")) { v = value_of(line); if (v >= 0) cfg_board_mode = v; }
        else if (key_is(line, "GpuOff")) {
            v = value_of(line);
            if (v >= 0 && v == MODE_IGNORE) cfg_gpu_mode = MODE_IGNORE;
        } else if (key_is(line, "BoardOff")) {
            v = value_of(line);
            if (v >= 0 && v == MODE_IGNORE) cfg_board_mode = MODE_IGNORE;
        }
    }
    fclose(f);
    trace("settings loaded");
}

static HMODULE g_card = NULL;
static HMODULE g_board = NULL;

static void *sym(HMODULE m, const char *name)
{
    return (void *)GetProcAddress(m, name);
}

/* refuse to dereference anything that is not committed readable memory */
static int readable(const void *p, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!p) return 0;
    if (VirtualQuery(p, &mbi, sizeof(mbi)) != sizeof(mbi)) return 0;
    if (mbi.State != MEM_COMMIT) return 0;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return 0;
    return 1;
}

static void get_api_dir(const char *argv0, char *out, size_t cch)
{
    char *slash;
    GetModuleFileNameA(NULL, out, (DWORD)cch);
    slash = strrchr(out, '\\');
    if (slash) *slash = 0;
    (void)argv0;
}

/* ---------------------------------------------------------------- GPU ---- */

static void hsv2rgb(double h, double s, double v, unsigned char *o);

static int gpu_apply(const char *apiDir, int on)
{
    char path[MAX_PATH];
    unsigned char *dev = NULL;
    unsigned char *rgb = NULL;
    int rc = 0, count = 0;

    _snprintf(path, sizeof(path), "%s\\iGameGCard.dll", apiDir);
    path[sizeof(path) - 1] = 0;
    g_card = LoadLibraryA(path);
    if (!g_card) return 3;

    {
        FN_VOID_RINT init   = (FN_VOID_RINT)sym(g_card, "iGameGCard_Init");
        FN_VOID      uninit = (FN_VOID)sym(g_card, "iGameGCard_UnInit");
        FN_PTR_INT   gcount = (FN_PTR_INT)sym(g_card, "iGameGCard_Get_Device_Count");
        FN_INFO      ginfo  = (FN_INFO)sym(g_card, "iGameGCard_Get_Device_Info");
        FN_FPS       sfps   = (FN_FPS)sym(g_card, "iGameGCard_Set_FPS");
        FN_DEVCALC2  scalc  = (FN_DEVCALC2)sym(g_card, "iGameGCard_Set_DeviceCalc");
        FN_DEVCALC   seasy  = (FN_DEVCALC)sym(g_card, "iGameGCard_Set_EasyCalc");
        FN_DEVCALC2  srgb   = (FN_DEVCALC2)sym(g_card, "iGameGCard_Set_RGBList");

        if (!init || !gcount || !ginfo || !srgb) return 4;

        /* extra 256 bytes behind the device block hold the 32-byte param block */
        dev = (unsigned char *)calloc(1, DEV_BUF_SIZE + 256);
        rgb = (unsigned char *)calloc(1, 1024);      /* all zero = all black */
        if (!dev || !rgb) return 4;
        if (on) {
            /* 显卡只有一颗灯：电光蓝。纯蓝的视亮度太低（约绿色的 1/10），
             * 加一点绿把蓝推成"电光"感，实测比纯蓝紫亮一档。 */
            int k;
            for (k = 0; k + 2 < 1024; k += 3) {
                rgb[k]     = GPU_RGB_R;
                rgb[k + 1] = GPU_RGB_G;
                rgb[k + 2] = GPU_RGB_B;
            }
        }

        init();
        count = gcount();
        if (count > 0) {
            unsigned char *prm = dev + DEV_BUF_SIZE;   /* zeroed: static black */
            ginfo(0, dev, DEV_BUF_SIZE);
            if (sfps) sfps(30);
            if (scalc) scalc(dev, prm);
            if (seasy) seasy(dev);
            srgb(dev, rgb);
            rc = 1;
        }
        if (uninit) uninit();
    }

    if (dev) free(dev);
    if (rgb) free(rgb);
    return rc;
}

/* -------------------------------------------------------------- BOARD ---- */

/* iGameEasyCalc_Stop only flips a flag each effect loop checks between frames,
 * which is not enough on its own: a thread that is already inside a frame keeps
 * reading the same 28 KB state we are about to overwrite, and the two race.
 * So after asking it to stop we wait for that thread to really be gone, and
 * terminate it if it does not leave in time. */
typedef LONG (NTAPI *FN_NTQIT)(HANDLE, ULONG, PVOID, ULONG, PULONG);
#define ThreadQuerySetWin32StartAddress 9

static void stop_engine(void)
{
    HMODULE eng = GetModuleHandleA("iGameEasyCalc.dll");
    unsigned char *base, *end;
    HANDLE snap;
    THREADENTRY32 te;
    DWORD pid, me;
    FN_NTQIT ntqit;
    FN_VOID stop;

    if (!eng) return;

    stop = (FN_VOID)sym(eng, "iGameEasyCalc_Stop");
    if (!stop) return;
    stop();

    base = (unsigned char *)eng;
    end  = base + ((IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew))
                     ->OptionalHeader.SizeOfImage;

    ntqit = (FN_NTQIT)GetProcAddress(GetModuleHandleA("ntdll.dll"),
                                     "NtQueryInformationThread");
    pid = GetCurrentProcessId();
    me  = GetCurrentThreadId();

    snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;

    memset(&te, 0, sizeof(te));
    te.dwSize = sizeof(te);
    if (Thread32First(snap, &te)) {
        do {
            HANDLE h;
            void *start = NULL;
            if (te.th32OwnerProcessID != pid) continue;
            if (te.th32ThreadID == me) continue;
            h = OpenThread(THREAD_QUERY_INFORMATION | THREAD_TERMINATE | SYNCHRONIZE,
                           FALSE, te.th32ThreadID);
            if (!h) continue;
            if (ntqit && ntqit(h, ThreadQuerySetWin32StartAddress,
                               &start, sizeof(start), NULL) >= 0 &&
                (unsigned char *)start >= base && (unsigned char *)start < end) {
                if (WaitForSingleObject(h, 400) != WAIT_OBJECT_0) {
                    TerminateThread(h, 0);
                    WaitForSingleObject(h, 500);
                }
            }
            CloseHandle(h);
        } while (Thread32Next(snap, &te));
    }
    CloseHandle(snap);
}

/* resolved once; calling Init twice re-creates the device objects while the
 * engine render thread still references them, which faults */
static FN_VOID_RINT b_init;
static FN_PTR_INT   b_count;
static FN_INFO      b_info;
static FN_FPS       b_fps;
static FN_DEVCALC   b_easy;
static FN_THIS_VOID b_sdata;
static FN_THIS_VOID b_gmsg;
static FN_THIS_BOOL b_wdata;
static unsigned char *b_dev;
static void         *b_obj;
static int           b_nch;

static int board_setup(const char *apiDir)
{
    char path[MAX_PATH];
    HMODULE rgb_mod, base_mod;

    _snprintf(path, sizeof(path), "%s\\iGameMBoard.dll", apiDir);
    path[sizeof(path) - 1] = 0;
    g_board = LoadLibraryA(path);
    if (!g_board) return 3;

    b_init  = (FN_VOID_RINT)sym(g_board, "iGameMBoard_Init");
    b_count = (FN_PTR_INT)sym(g_board,  "iGameMBoard_Get_Device_Count");
    b_info  = (FN_INFO)sym(g_board,     "iGameMBoard_Get_Device_Info");
    b_fps   = (FN_FPS)sym(g_board,      "iGameMBoard_Set_FPS");
    b_easy  = (FN_DEVCALC)sym(g_board,  "iGameMBoard_Set_EasyCalc");
    if (!b_init || !b_count || !b_info || !b_easy) return 4;

    /* setEasyCalcData lives in iGameRGBDevice.dll; the board device class
     * derives from RGBDevice, so the same `this` pointer is valid for both */
    _snprintf(path, sizeof(path), "%s\\iGameRGBDevice.dll", apiDir);
    path[sizeof(path) - 1] = 0;
    rgb_mod  = GetModuleHandleA("iGameRGBDevice.dll");
    if (!rgb_mod) rgb_mod = LoadLibraryA(path);
    base_mod = GetModuleHandleA("iGameMBoard.dll");

    b_sdata = rgb_mod  ? (FN_THIS_VOID)sym(rgb_mod,  "?setEasyCalcData@RGBDevice@@MEAAXXZ") : NULL;
    b_gmsg  = base_mod ? (FN_THIS_VOID)sym(base_mod, "?getMessageList@iGameMBoard_B760W4@@MEAAXXZ") : NULL;
    b_wdata = base_mod ? (FN_THIS_BOOL)sym(base_mod, "?writeData@iGameMBoard_B760W4@@MEAA_NXZ") : NULL;
    if (!b_sdata || !b_gmsg || !b_wdata) return 4;

    b_dev = (unsigned char *)calloc(1, DEV_BUF_SIZE);
    if (!b_dev) return 4;

    trace("init");
    b_init();

    /* Init starts a render thread right away, and until a colour buffer has been
     * built that thread dereferences a null pointer (iGameEasyCalc!Calc_sleep
     * faults at "movw $0,(r8,rdx)" with rdx = this->colourBuffer = NULL).
     * Nothing of value is on screen at that point, so get rid of it first and
     * only then touch the device. */
    trace("stop engine");
    stop_engine();
    trace("engine stopped");

    if (b_count() <= 0) return 5;
    trace("count ok");

    b_fps(30);
    b_info(0, b_dev, DEV_BUF_SIZE);
    b_nch = *(int *)(b_dev + O_DEV_COUNT);
    if (b_nch < 0 || b_nch > 16) b_nch = 0;

    b_obj = NULL;
    if (base_mod) {
        unsigned char *mgr = (unsigned char *)base_mod + O_MBOARD_MGR;
        if (readable(mgr + O_MGR_DEVICES, sizeof(void *))) {
            void *vec = *(void **)(mgr + O_MGR_DEVICES);
            if (readable(vec, sizeof(void *))) b_obj = *(void **)vec;
        }
    }
    return b_obj ? 1 : 6;
}

/* 调色板：每把风扇（20 个槽位）一条完整色环；on==0 时全部写黑。
 * 实测一把风扇环只承载 20 个槽位，60 个槽位 = 3 把风扇串联。 */
static void fill_palette(unsigned char *pal, int on)
{
    int i;

    if (!on) { memset(pal, 0, PAL_N * 3); return; }

    for (i = 0; i < PAL_N; i++) {
        double hue = (double)(i % LEDS_PER_FAN) / (double)LEDS_PER_FAN + LIGHT_PHASE;
        hue -= floor(hue);
        hsv2rgb(hue, LIGHT_SAT, LIGHT_VAL, pal + i * 3);
    }
}

static int board_send(int on)
{
    int i;
    unsigned char *pal;

    if (!b_dev || !b_obj || !readable(b_obj, 64)) return 6;

    /* 通道 RGB 浮点：开灯时给满，关灯时归零（保持与旧版一致） */
    for (i = 0; i < b_nch; i++) {
        unsigned char *ch = b_dev + O_CHANNEL + i * CHAN_STRIDE;
        float v = on ? 1.0f : 0.0f;
        *(float *)(ch + O_CH_RGB + 0) = v;
        *(float *)(ch + O_CH_RGB + 4) = v;
        *(float *)(ch + O_CH_RGB + 8) = v;
    }

    trace("send: easy");
    b_easy(b_dev);
    trace("send: sdata");
    b_sdata(b_obj);          /* 这一步会把调色板清零，所以填色必须放在它之后 */
    b_gmsg(b_obj);           /* 先跑一次，让内部 vector 分配出来 */

    pal = *(unsigned char **)((unsigned char *)b_obj + O_PAL_PTR);
    if (!pal || !readable(pal, PAL_N * 3)) {
        trace("palette unavailable");
        return 6;
    }
    fill_palette(pal, on);

    trace("send: gmsg");
    b_gmsg(b_obj);           /* 这次才把颜色打进 65 字节报文 */
    {
        int w = b_wdata(b_obj);
        trace(w ? "send: wdata ok" : "send: wdata fail");
        return w ? 1 : 6;
    }
}

static void hsv2rgb(double h, double s, double v, unsigned char *o)
{
    double c = v * s, x = c * (1 - fabs(fmod(h * 6.0, 2.0) - 1)), m = v - c;
    double r = 0, g = 0, b = 0;
    if      (h < 1.0 / 6) { r = c; g = x; }
    else if (h < 2.0 / 6) { r = x; g = c; }
    else if (h < 3.0 / 6) { g = c; b = x; }
    else if (h < 4.0 / 6) { g = x; b = c; }
    else if (h < 5.0 / 6) { r = x; b = c; }
    else                  { r = c; b = x; }
    o[0] = (unsigned char)((r + m) * 255.0 + 0.5);
    o[1] = (unsigned char)((g + m) * 255.0 + 0.5);
    o[2] = (unsigned char)((b + m) * 255.0 + 0.5);
}

/* ------------------------------------------------------------- running ---- */

/* Parse the command line: optional "--worker" flag plus an optional quoted or
 * bare API directory. Returns 1 when running as the retry worker. */
static int parse_args(LPCSTR cmdLine, char *apiDir, size_t cch)
{
    int worker = 0;
    char arg[MAX_PATH];

    get_api_dir(cmdLine, apiDir, cch);
    if (!cmdLine) return 0;

    while (*cmdLine) {
        int i = 0;
        while (*cmdLine == ' ' || *cmdLine == '\t') cmdLine++;
        if (!*cmdLine) break;
        if (*cmdLine == '"') {
            cmdLine++;
            while (*cmdLine && *cmdLine != '"' && i < (int)sizeof(arg) - 1) arg[i++] = *cmdLine++;
            if (*cmdLine == '"') cmdLine++;
        } else {
            while (*cmdLine && *cmdLine != ' ' && *cmdLine != '\t' && i < (int)sizeof(arg) - 1)
                arg[i++] = *cmdLine++;
        }
        arg[i] = 0;
        if (i == 0) continue;
        if (strcmp(arg, "--worker") == 0) { worker = 1; continue; }
        if (GetFileAttributesA(arg) != INVALID_FILE_ATTRIBUTES) {
            strncpy(apiDir, arg, cch - 1);
            apiDir[cch - 1] = 0;
        }
    }
    return worker;
}

/* Accept either the folder that holds the DLLs or its parent (the deployed
 * layout is C://ProgramData//GpuLedOff//iGameAPI). */
static void resolve_api_dir(char *dir, size_t cch)
{
    char probe[MAX_PATH];

    _snprintf(probe, sizeof(probe), "%s\\iGameGCard.dll", dir);
    probe[sizeof(probe) - 1] = 0;
    if (GetFileAttributesA(probe) != INVALID_FILE_ATTRIBUTES) return;

    {
        char alt[MAX_PATH], tmp[MAX_PATH];
        _snprintf(alt, sizeof(alt), "%s\\iGameAPI\\iGameGCard.dll", dir);
        alt[sizeof(alt) - 1] = 0;
        if (GetFileAttributesA(alt) == INVALID_FILE_ATTRIBUTES) return;
        _snprintf(tmp, sizeof(tmp), "%s\\iGameAPI", dir);
        tmp[sizeof(tmp) - 1] = 0;
        strncpy(dir, tmp, cch - 1);
        dir[cch - 1] = 0;
    }
}

/* One full pass: GPU plus motherboard. Returns the process exit code. */
static int do_work(const char *apiDirIn)
{
    char apiDir[MAX_PATH], exeDir[MAX_PATH], *slash;
    int gpu, board, attempt, rc;
    int anyBoard = 0;

    strncpy(apiDir, apiDirIn, sizeof(apiDir) - 1);
    apiDir[sizeof(apiDir) - 1] = 0;
    resolve_api_dir(apiDir, sizeof(apiDir));
    trace(apiDir);
    trace("dir resolved");

    /* settings sit next to the program, not next to the DLLs */
    GetModuleFileNameA(NULL, exeDir, sizeof(exeDir));
    slash = strrchr(exeDir, '\\');
    if (slash) *slash = 0;
    load_settings(exeDir);

    if (cfg_gpu_mode == MODE_IGNORE && cfg_board_mode == MODE_IGNORE) {
        trace("nothing to do");
        return 0;
    }

    SetDllDirectoryA(apiDir);

    gpu = 0;
    if (cfg_gpu_mode != MODE_IGNORE) {
        gpu = gpu_apply(apiDir, cfg_gpu_mode == MODE_ON);
        trace("gpu done");
    } else {
        trace("gpu skipped");
    }

    board = 0;
    if (cfg_board_mode != MODE_IGNORE) {
        /* right after logon the USB HID device may not be enumerated yet */
        for (attempt = 0; attempt < 3; attempt++) {
            board = board_setup(apiDir);
            if (board == 1 || board == 3 || board == 4) break;
            Sleep(1500);
        }
        if (board == 1) {
            for (attempt = 0; attempt < 3; attempt++) {
                if (board_send(cfg_board_mode == MODE_ON) == 1) { anyBoard = 1; break; }
                Sleep(800);
            }
        }
    } else {
        trace("board skipped");
    }
    trace("work done");

    if (gpu == 1 || anyBoard)        rc = 0;
    else if (gpu == 3 || board == 3) rc = 3;
    else if (gpu == 4 || board == 4) rc = 4;
    else if (board == 5)             rc = 5;
    else                             rc = 6;
    return rc;
}

/* 显卡链路（NVAPI/I2C）必须管理员；主板链路不需要。
 * 计划任务本身就是最高权限，只有设置界面手动触发时才需要自己提权。 */
static int is_admin(void)
{
    BOOL ok = FALSE;
    PSID grp = NULL;
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    if (!AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                  DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &grp))
        return 0;
    CheckTokenMembership(NULL, grp, &ok);
    FreeSid(grp);
    return ok ? 1 : 0;
}

static void relaunch_elevated(void)
{
    SHELLEXECUTEINFOW sei;
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    memset(&sei, 0, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = exe;
    sei.nShow = SW_HIDE;
    if (ShellExecuteExW(&sei) && sei.hProcess) CloseHandle(sei.hProcess);
}

/* Kill-on-close job: if this launcher is terminated (task scheduler "End task",
 * logoff, crash), the kernel closes the job handle and takes the worker with it.
 * Without it a killed launcher leaves the worker running. */
static HANDLE make_kill_job(void)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
    HANDLE job = CreateJobObjectA(NULL, NULL);

    if (!job) return NULL;
    memset(&li, 0, sizeof(li));
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof(li))) {
        CloseHandle(job);
        return NULL;
    }
    return job;
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR cmdLine, int show)
{
    char apiDir[MAX_PATH];
    char self[MAX_PATH];
    HANDLE job;
    int worker, attempt, rc = 6;

    (void)hInst; (void)hPrev; (void)show;

    worker = parse_args(cmdLine, apiDir, sizeof(apiDir));

    if (worker) {
        trace("worker start");
        rc = do_work(apiDir);

        /* The engine keeps a render thread alive inside iGameEasyCalc.dll that
         * faults once its colour buffer is released. Nothing is left to clean
         * up (the HID reports are already on the wire), so leave immediately
         * instead of unwinding through DLL_PROCESS_DETACH. */
        TerminateProcess(GetCurrentProcess(), (UINT)rc);
        return rc;
    }

    /* 需要动显卡时必须管理员，否则 NVAPI 枚举不到设备（返回 0 而不是报错） */
    {
        char exeDir[MAX_PATH], *slash;
        GetModuleFileNameA(NULL, exeDir, sizeof(exeDir));
        slash = strrchr(exeDir, '\\');
        if (slash) *slash = 0;
        load_settings(exeDir);
        if (cfg_gpu_mode != MODE_IGNORE && !is_admin()) {
            relaunch_elevated();
            return 0;
        }
    }

    /* Launcher: the vendor DLL has a startup race in Init that faults roughly
     * once in twenty runs, and it happens before we get any say. Run the work in
     * a child so a crash is just a failed attempt, and try again. */
    GetModuleFileNameA(NULL, self, sizeof(self));
#ifdef NO_JOB
    job = NULL;             /* control build: prove the job object matters */
#else
    job = make_kill_job();
#endif

    for (attempt = 0; attempt < 5; attempt++) {
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        char cmd[2048];
        DWORD code = 0;

        _snprintf(cmd, sizeof(cmd), "\"%s\" --worker \"%s\"", self, apiDir);
        cmd[sizeof(cmd) - 1] = 0;

        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        memset(&pi, 0, sizeof(pi));

        if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                            NULL, NULL, &si, &pi)) {
            Sleep(400);
            continue;
        }
        /* if the process is already in a job that forbids nesting this fails;
         * that only costs us the safety net, so it is not treated as an error */
        if (job) AssignProcessToJobObject(job, pi.hProcess);
        /* A hung worker must not be left behind: without this it would keep
         * running while we start another one, and the exit code we read would
         * just be STILL_ACTIVE. */
        if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0) {
            TerminateProcess(pi.hProcess, 259);
            WaitForSingleObject(pi.hProcess, 3000);
        }
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);

        if (code == 0) { if (job) CloseHandle(job); return 0; }
        rc = (int)code;
        Sleep(400);
    }
    if (job) CloseHandle(job);
    return rc;
}
