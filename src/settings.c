/*
 * LightSettings - choose what the boot task does with the two light sources.
 *
 * Plan B + Jia:
 *   B   : each device has three states  off / on / ignore  (ini: GpuMode, BoardMode)
 *   Jia : no Save button, every click is written and pushed to the hardware at once
 *
 * Source is ASCII plus UTF-8 literals; literals are widened with
 * MultiByteToWideChar(CP_UTF8) so no compiler charset switch can garble them.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define IDI_APPICON    101

#define ID_GPU_OFF     2001
#define ID_GPU_ON      2002
#define ID_GPU_IGNORE  2003
#define ID_MB_OFF      2011
#define ID_MB_ON       2012
#define ID_MB_IGNORE   2013
#define ID_STATUS      2100
#define ID_CLOSE       2200

#define TIMER_APPLY    1

#define MODE_OFF       0
#define MODE_ON        1
#define MODE_IGNORE    2

#define HEADER_H       84
#define CLIENT_W       520
#define CLIENT_H       452

static int cfg_gpu_mode   = MODE_OFF;   /* fresh install keeps the old "off at boot" behaviour */
static int cfg_board_mode = MODE_OFF;


static HFONT g_font, g_fontTitle, g_fontSmall;
static HICON g_icon;        /* 窗口/任务栏用，系统尺寸即可 */
static HICON g_iconBig;     /* 头部绘制用，取 256 那一帧再缩 */
static HBITMAP g_iconCache;
static int g_iconCacheSize;
static HDC g_iconDc;
static HBRUSH g_brFace, g_brWhite;

static void make_dib_dc(HDC ref, int w, int h, HDC *dc, HBITMAP *bmp, void **bits)
{
    BITMAPINFO bi;

    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    *dc = CreateCompatibleDC(ref);
    *bmp = CreateDIBSection(*dc, &bi, DIB_RGB_COLORS, bits, NULL, 0);
    if (*bmp) SelectObject(*dc, *bmp);
}

/* LoadIcon 只返回系统默认尺寸（32x32），直接拉到 56 会明显发糊。
 * 这里从 256 帧用 HALFTONE 逐级缩到目标尺寸，结果缓存起来。 */
static void draw_header_icon(HDC dc, int x, int y, int size)
{
    HDC big, small;
    HBITMAP bigBmp, smallBmp;
    void *pb = NULL, *qb = NULL;
    RECT r;

    if (!g_iconBig) return;

    if (!g_iconCache || g_iconCacheSize != size) {
        if (g_iconDc) { DeleteDC(g_iconDc); g_iconDc = NULL; }
        if (g_iconCache) { DeleteObject(g_iconCache); g_iconCache = NULL; }

        make_dib_dc(dc, 256, 256, &big, &bigBmp, &pb);
        make_dib_dc(dc, size, size, &small, &smallBmp, &qb);
        if (!bigBmp || !smallBmp) {
            if (bigBmp) { DeleteObject(bigBmp); DeleteDC(big); }
            if (smallBmp) { DeleteObject(smallBmp); DeleteDC(small); }
            return;
        }

        r.left = 0; r.top = 0; r.right = 256; r.bottom = 256;
        FillRect(big, &r, g_brWhite);          /* 头部就是白底，先铺白避免黑边 */
        DrawIconEx(big, 0, 0, g_iconBig, 256, 256, 0, NULL, DI_NORMAL);

        SetStretchBltMode(small, HALFTONE);
        SetBrushOrgEx(small, 0, 0, NULL);
        StretchBlt(small, 0, 0, size, size, big, 0, 0, 256, 256, SRCCOPY);

        DeleteObject(bigBmp);
        DeleteDC(big);

        g_iconCache = smallBmp;    /* 保留 DC，后面每次绘制直接 BitBlt */
        g_iconDc = small;
        g_iconCacheSize = size;
    }

    if (g_iconDc) BitBlt(dc, x, y, size, size, g_iconDc, 0, 0, SRCCOPY);
}

/* UTF-8 literal -> UTF-16, round-robin through a few buffers */
static const wchar_t *W(const char *s)
{
    static wchar_t pool[12][512];
    static int idx = 0;
    wchar_t *out = pool[idx++ % 12];
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out, 512);
    return out;
}

/* 型号：启动时从注册表读，读不到就留空，标题里那一截自动消失 */
static char g_gpu_model[128];
static char g_mb_model[128];

static int reg_str(HKEY root, const char *sub, const char *name, char *out, DWORD cch)
{
    HKEY k;
    DWORD type = 0, size = cch;
    out[0] = 0;
    if (RegOpenKeyExA(root, sub, 0, KEY_READ, &k) != ERROR_SUCCESS) return 0;
    if (RegQueryValueExA(k, name, NULL, &type, (LPBYTE)out, &size) != ERROR_SUCCESS ||
        type != REG_SZ) {
        RegCloseKey(k);
        out[0] = 0;
        return 0;
    }
    RegCloseKey(k);
    out[cch - 1] = 0;
    return out[0] != 0;
}

static void load_models(void)
{
    char desc[128], prod[128];

    g_gpu_model[0] = 0;
    g_mb_model[0] = 0;

    /* 显卡：显示类驱动的 DriverDesc，例如 "NVIDIA GeForce RTX 5060 Ti"；
     * 显存从 HardwareInformation.qwMemorySize 取，凑成 "iGame RTX 5060 Ti 8G" */
    if (reg_str(HKEY_LOCAL_MACHINE,
                "SYSTEM\\CurrentControlSet\\Control\\Class\\"
                "{4d36e968-e325-11ce-bfc1-08002be10318}\\0000",
                "DriverDesc", desc, sizeof(desc))) {
        const char *p = desc;
        unsigned long long bytes = 0;
        unsigned gb;
        HKEY k;

        if (_strnicmp(p, "NVIDIA ", 7) == 0) p += 7;
        if (_strnicmp(p, "GeForce ", 8) == 0) p += 8;

        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
                          "SYSTEM\\CurrentControlSet\\Control\\Class\\"
                          "{4d36e968-e325-11ce-bfc1-08002be10318}\\0000",
                          0, KEY_READ, &k) == ERROR_SUCCESS) {
            DWORD type = 0, sz = sizeof(bytes);
            if (RegQueryValueExA(k, "HardwareInformation.qwMemorySize", NULL,
                                 &type, (LPBYTE)&bytes, &sz) != ERROR_SUCCESS)
                bytes = 0;
            RegCloseKey(k);
        }
        /* 8 GB 的卡报上来是 8546942976（7.96 GiB），所以要四舍五入而不是截断 */
        gb = (unsigned)((bytes + (1ull << 29)) / (1ull << 30));
        if (gb) _snprintf(g_gpu_model, sizeof(g_gpu_model), "iGame %s %uG", p, gb);
        else    _snprintf(g_gpu_model, sizeof(g_gpu_model), "iGame %s", p);
        g_gpu_model[sizeof(g_gpu_model) - 1] = 0;
    }

    /* 主板：BIOS 表里的 BaseBoardProduct，例如 "BATTLE-AX B760M-F"。
     * BATTLE-AX 就是七彩虹的战斧系列，换成中文更好认 */
    if (reg_str(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\BIOS",
                "BaseBoardProduct", prod, sizeof(prod))) {
        if (_strnicmp(prod, "BATTLE-AX ", 10) == 0)
            _snprintf(g_mb_model, sizeof(g_mb_model), "七彩虹 战斧 %s", prod + 10);
        else
            _snprintf(g_mb_model, sizeof(g_mb_model), "%s", prod);
        g_mb_model[sizeof(g_mb_model) - 1] = 0;
    }
}

/* 标题 = 功能名 + 型号；型号太长就退回只显示功能名，绝不撑破分组框 */
static void group_title(char *out, size_t cch, const char *base, const char *model, HFONT f)
{
    if (!model || !model[0]) { _snprintf(out, cch, "%s", base); return; }

    _snprintf(out, cch, "%s　·　%s", base, model);
    out[cch - 1] = 0;

    {
        const wchar_t *w = W(out);
        HDC dc = GetDC(NULL);
        SIZE sz;
        HGDIOBJ old = SelectObject(dc, f);
        GetTextExtentPoint32W(dc, w, (int)wcslen(w), &sz);
        SelectObject(dc, old);
        ReleaseDC(NULL, dc);
        if (sz.cx > 462) _snprintf(out, cch, "%s", base);   /* 放不下就只留功能名 */
        out[cch - 1] = 0;
    }
}

static void exe_dir(char *out, size_t cch)
{
    char *slash;
    GetModuleFileNameA(NULL, out, (DWORD)cch);
    slash = strrchr(out, '\\');
    if (slash) *slash = 0;
}

/* The install folder under ProgramData is not writable for a normal user, so
 * the setting is stored per user. The task runs as the same user and reads
 * exactly the file written here. */
static int settings_dir(char *out, size_t cch)
{
    char base[MAX_PATH];

    if (GetEnvironmentVariableA("LOCALAPPDATA", base, sizeof(base)) == 0) return 0;
    _snprintf(out, cch, "%s\\GpuLedOff", base);
    out[cch - 1] = 0;
    return 1;
}

/* create == 0 for reading: merely opening the window must not touch the disk */
static void settings_path(char *out, size_t cch, int create)
{
    char dir[MAX_PATH];

    if (settings_dir(dir, sizeof(dir))) {
        if (create) CreateDirectoryA(dir, NULL);
        _snprintf(out, cch, "%s\\settings.ini", dir);
    } else {
        char exe[MAX_PATH];
        exe_dir(exe, sizeof(exe));
        _snprintf(out, cch, "%s\\settings.ini", exe);
    }
    out[cch - 1] = 0;
}

static int mode_from_text(const char *p)
{
    while (*p == ' ' || *p == '\t') p++;
    if (_strnicmp(p, "ignore", 6) == 0) return MODE_IGNORE;
    if (_strnicmp(p, "on", 2) == 0)     return MODE_ON;
    if (_strnicmp(p, "off", 3) == 0)    return MODE_OFF;
    if (*p == '0') return MODE_IGNORE;   /* legacy: GpuOff=0 meant "do not touch" */
    return MODE_OFF;
}

static const char *mode_to_text(int m)
{
    if (m == MODE_ON) return "on";
    if (m == MODE_IGNORE) return "ignore";
    return "off";
}

static void load(void)
{
    char path[MAX_PATH], line[256];
    FILE *f;

    settings_path(path, sizeof(path), 0);
    f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq++ = 0;
        if (_strnicmp(line, "GpuMode", 7) == 0)        cfg_gpu_mode   = mode_from_text(eq);
        else if (_strnicmp(line, "BoardMode", 9) == 0) cfg_board_mode = mode_from_text(eq);
        else if (_strnicmp(line, "GpuOff", 6) == 0) {  /* legacy key */
            if (mode_from_text(eq) == MODE_IGNORE) cfg_gpu_mode = MODE_IGNORE;
        } else if (_strnicmp(line, "BoardOff", 8) == 0) {
            if (mode_from_text(eq) == MODE_IGNORE) cfg_board_mode = MODE_IGNORE;
        }
    }
    fclose(f);
}

static void save(void)
{
    char path[MAX_PATH];
    FILE *f;

    settings_path(path, sizeof(path), 1);
    f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "; off = 开机时关闭   on = 开灯   ignore = 不接管，交给硬件\n");
    fprintf(f, "[Lights]\n");
    fprintf(f, "GpuMode=%s\n", mode_to_text(cfg_gpu_mode));
    fprintf(f, "BoardMode=%s\n", mode_to_text(cfg_board_mode));
    fclose(f);
}

/* Push the new setting to the hardware right away; the tool closes itself. */
static int apply_now(void)
{
    char dir[MAX_PATH], exe[MAX_PATH], cmd[MAX_PATH + 8];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;

    exe_dir(dir, sizeof(dir));
    _snprintf(exe, sizeof(exe), "%s\\GpuLedOff.exe", dir);
    exe[sizeof(exe) - 1] = 0;
    if (GetFileAttributesA(exe) == INVALID_FILE_ATTRIBUTES) return 0;

    _snprintf(cmd, sizeof(cmd), "\"%s\"", exe);
    cmd[sizeof(cmd) - 1] = 0;

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, dir, &si, &pi))
        return 0;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
}

static HWND mk(HWND parent, const wchar_t *cls, const wchar_t *text, DWORD style,
               int x, int y, int w, int h, int id, HFONT font)
{
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                             x, y, w, h, parent, (HMENU)(INT_PTR)id,
                             GetModuleHandleW(NULL), NULL);
    if (c && font) SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

static void set_status(HWND hwnd, const char *text)
{
    SetWindowTextW(GetDlgItem(hwnd, ID_STATUS), W(text));
}

static void sync_radios(HWND hwnd)
{
    CheckRadioButton(hwnd, ID_GPU_OFF, ID_GPU_IGNORE,
                     cfg_gpu_mode == MODE_OFF ? ID_GPU_OFF :
                     cfg_gpu_mode == MODE_ON  ? ID_GPU_ON  : ID_GPU_IGNORE);
    CheckRadioButton(hwnd, ID_MB_OFF, ID_MB_IGNORE,
                     cfg_board_mode == MODE_OFF ? ID_MB_OFF :
                     cfg_board_mode == MODE_ON  ? ID_MB_ON  : ID_MB_IGNORE);
}

/* called for every radio click: write first, push later (debounced) */
static void commit(HWND hwnd)
{
    save();
    set_status(hwnd, "正在下发…");
    SetTimer(hwnd, TIMER_APPLY, 350, NULL);
}

static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        int gy1 = 96, gy2 = 228, gw = 488, gh = 120;
        char t1[256], t2[256];

        load_models();
        group_title(t1, sizeof(t1), "显卡 LED", g_gpu_model, g_font);
        group_title(t2, sizeof(t2), "机箱风扇 / 主板 ARGB", g_mb_model, g_font);

        mk(hwnd, L"BUTTON", W(t1),
           0x00000007 /* BS_GROUPBOX */, 16, gy1, gw, gh, 0, g_font);
        mk(hwnd, L"BUTTON", W("关灯"),       BS_AUTORADIOBUTTON | WS_GROUP,
           36, gy1 + 30, 200, 24, ID_GPU_OFF, g_font);
        mk(hwnd, L"BUTTON", W("开灯（蓝色单色）"), BS_AUTORADIOBUTTON,
           36, gy1 + 58, 260, 24, ID_GPU_ON, g_font);
        mk(hwnd, L"BUTTON", W("不接管（交给硬件）"), BS_AUTORADIOBUTTON,
           36, gy1 + 86, 260, 24, ID_GPU_IGNORE, g_font);

        mk(hwnd, L"BUTTON", W(t2),
           0x00000007, 16, gy2, gw, gh, 0, g_font);
        mk(hwnd, L"BUTTON", W("关灯"), BS_AUTORADIOBUTTON | WS_GROUP,
           36, gy2 + 30, 200, 24, ID_MB_OFF, g_font);
        mk(hwnd, L"BUTTON", W("开灯（每把风扇一整圈彩虹）"), BS_AUTORADIOBUTTON,
           36, gy2 + 58, 320, 24, ID_MB_ON, g_font);
        mk(hwnd, L"BUTTON", W("不接管（交给主板控制器）"), BS_AUTORADIOBUTTON,
           36, gy2 + 86, 320, 24, ID_MB_IGNORE, g_font);

        sync_radios(hwnd);

        mk(hwnd, L"STATIC",
           W("「不接管」= 开机时不操作该设备，交给硬件自行点亮。\n"
             "机箱灯状态保存在主板控制器里：冷启动（断电）会恢复默认灯效。"),
           SS_LEFT, 22, 362, 480, 40, 0, g_fontSmall);

        mk(hwnd, L"STATIC", W("就绪"), SS_LEFT,
           22, 414, 340, 22, ID_STATUS, g_fontSmall);
        mk(hwnd, L"BUTTON", W("关闭"), BS_DEFPUSHBUTTON | WS_TABSTOP,
           CLIENT_W - 122, 406, 100, 32, ID_CLOSE, g_font);

        return 0;
    }

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_GPU_OFF:    cfg_gpu_mode = MODE_OFF;    commit(hwnd); return 0;
        case ID_GPU_ON:     cfg_gpu_mode = MODE_ON;     commit(hwnd); return 0;
        case ID_GPU_IGNORE: cfg_gpu_mode = MODE_IGNORE; commit(hwnd); return 0;
        case ID_MB_OFF:     cfg_board_mode = MODE_OFF;    commit(hwnd); return 0;
        case ID_MB_ON:      cfg_board_mode = MODE_ON;     commit(hwnd); return 0;
        case ID_MB_IGNORE:  cfg_board_mode = MODE_IGNORE; commit(hwnd); return 0;
        case ID_CLOSE:
        case IDCANCEL:
            DestroyWindow(hwnd);
            return 0;
        }
        return 0;

    case WM_TIMER:
        if (wp == TIMER_APPLY) {
            KillTimer(hwnd, TIMER_APPLY);
            if (apply_now()) set_status(hwnd, "已下发（约 2 秒内生效）");
            else             set_status(hwnd, "找不到 GpuLedOff.exe，设置已保存");
        }
        return 0;

    case WM_ERASEBKGND:
        return 1;   /* everything is painted in WM_PAINT */

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        RECT band;

        GetClientRect(hwnd, &rc);
        FillRect(dc, &rc, g_brFace);

        band = rc;
        band.bottom = HEADER_H;
        FillRect(dc, &band, g_brWhite);

        if (g_icon)
            draw_header_icon(dc, 28, 14, 56);

        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(24, 26, 32));
        {
            RECT t = { 98, 20, CLIENT_W - 20, 48 };
            HGDIOBJ old = SelectObject(dc, g_fontTitle);
            DrawTextW(dc, W("灯光设置"), -1, &t, DT_LEFT | DT_SINGLELINE);
            SelectObject(dc, old);
        }
        SetTextColor(dc, RGB(120, 126, 138));
        {
            RECT t = { 100, 48, CLIENT_W - 20, 70 };
            HGDIOBJ old = SelectObject(dc, g_fontSmall);
            DrawTextW(dc, W("开机时自动执行　·　无需常驻进程"), -1, &t,
                      DT_LEFT | DT_SINGLELINE);
            SelectObject(dc, old);
        }
        {
            HPEN pen = CreatePen(PS_SOLID, 1, RGB(226, 229, 234));
            HGDIOBJ old = SelectObject(dc, pen);
            MoveToEx(dc, 0, HEADER_H, NULL);
            LineTo(dc, CLIENT_W, HEADER_H);
            SelectObject(dc, old);
            DeleteObject(pen);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (g_font) { DeleteObject(g_font); g_font = NULL; }
        if (g_fontTitle) { DeleteObject(g_fontTitle); g_fontTitle = NULL; }
        if (g_fontSmall) { DeleteObject(g_fontSmall); g_fontSmall = NULL; }
        if (g_brFace) { DeleteObject(g_brFace); g_brFace = NULL; }
        if (g_brWhite) { DeleteObject(g_brWhite); g_brWhite = NULL; }
        if (g_iconCache) { DeleteObject(g_iconCache); g_iconCache = NULL; }
        if (g_iconDc) { DeleteDC(g_iconDc); g_iconDc = NULL; }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HFONT make_font(int height, int weight)
{
    LOGFONTW lf;
    memset(&lf, 0, sizeof(lf));
    lf.lfHeight = height;
    lf.lfWeight = weight;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy(lf.lfFaceName, L"Microsoft YaHei UI");
    return CreateFontIndirectW(&lf);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, LPWSTR cmdLine, int show)
{
    WNDCLASSEXW wc;
    HWND hwnd;
    MSG msg;
    RECT r;

    (void)hPrev; (void)cmdLine; (void)show;

    SetProcessDPIAware();
    load();

    g_font      = make_font(-16, FW_NORMAL);
    g_fontTitle = make_font(-24, FW_SEMIBOLD);
    g_fontSmall = make_font(-12, FW_NORMAL);
    g_icon      = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APPICON));
    g_iconBig   = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APPICON),
                                   IMAGE_ICON, 256, 256, LR_DEFAULTCOLOR);
    g_brFace    = CreateSolidBrush(GetSysColor(COLOR_BTNFACE));
    g_brWhite   = CreateSolidBrush(RGB(255, 255, 255));

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = proc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = g_brFace;
    wc.lpszClassName = L"GpuLedOffSettings";
    wc.hIcon = g_icon;
    wc.hIconSm = g_icon;
    if (!RegisterClassExW(&wc)) return 1;

    r.left = 0; r.top = 0; r.right = CLIENT_W; r.bottom = CLIENT_H;
    AdjustWindowRect(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE);

    hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, wc.lpszClassName, W("灯光设置"),
                           WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                           0, 0, r.right - r.left, r.bottom - r.top,
                           NULL, NULL, hInst, NULL);
    if (!hwnd) return 1;

    {
        int w = r.right - r.left, h = r.bottom - r.top;
        int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
        SetWindowPos(hwnd, NULL, (sw - w) / 2, (sh - h) / 2, w, h, SWP_NOZORDER);
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    }
    return 0;
}
