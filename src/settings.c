/*
 * LightSettings - pick which lights the boot task should switch off.
 *
 * Writes settings.ini next to itself and immediately starts GpuLedOff.exe so
 * the change can be seen right away. No console, no registry, no log.
 *
 * Source is ASCII with UTF-8 literals; they are converted to UTF-16 at runtime
 * with MultiByteToWideChar(CP_UTF8) so the compiler's charset options cannot
 * garble the interface.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

#define ID_GPU      1001
#define ID_BOARD    1002

static int cfg_gpu = 1;
static int cfg_board = 1;
static HFONT g_font = NULL;
static HFONT g_fontBold = NULL;

/* UTF-8 literal -> UTF-16, round-robin through a few buffers */
static const wchar_t *W(const char *s)
{
    static wchar_t pool[10][512];
    static int idx = 0;
    wchar_t *out = pool[idx++ % 10];
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out, 512);
    return out;
}

static void exe_dir(char *out, size_t cch)
{
    char *slash;
    GetModuleFileNameA(NULL, out, (DWORD)cch);
    slash = strrchr(out, '\\');
    if (slash) *slash = 0;
}

/* The install folder under ProgramData is not writable for a normal user, so
 * the setting is stored per user instead. The task runs as the same user, so it
 * reads exactly the file written here. */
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

static void load(void)
{
    char path[MAX_PATH], line[256];
    FILE *f = NULL;

    settings_path(path, sizeof(path), 0);
    f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        const char *p;
        if (_strnicmp(line, "GpuOff", 6) == 0) {
            p = strchr(line, '=');
            if (p) cfg_gpu = (*++p == '0') ? 0 : 1;
        } else if (_strnicmp(line, "BoardOff", 8) == 0) {
            p = strchr(line, '=');
            if (p) cfg_board = (*++p == '0') ? 0 : 1;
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
    fprintf(f, "; 1 = 开机自动关闭, 0 = 不处理（交给硬件自己点亮）\n");
    fprintf(f, "[Lights]\n");
    fprintf(f, "GpuOff=%d\n", cfg_gpu);
    fprintf(f, "BoardOff=%d\n", cfg_board);
    fclose(f);
}

/* run the off tool without waiting; it closes itself when done */
static void apply_now(void)
{
    char dir[MAX_PATH], exe[MAX_PATH];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char cmd[MAX_PATH + 8];

    exe_dir(dir, sizeof(dir));
    _snprintf(exe, sizeof(exe), "%s\\GpuLedOff.exe", dir);
    exe[sizeof(exe) - 1] = 0;
    if (GetFileAttributesA(exe) == INVALID_FILE_ATTRIBUTES) return;

    _snprintf(cmd, sizeof(cmd), "\"%s\"", exe);
    cmd[sizeof(cmd) - 1] = 0;

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, dir, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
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

static void center_on_screen(HWND hwnd, int w, int h)
{
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    SetWindowPos(hwnd, NULL, (sw - w) / 2, (sh - h) / 2, w, h, SWP_NOZORDER);
}

static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        int x = 18, y = 14, cw = 424;

        mk(hwnd, L"BUTTON", W("开机时自动关闭以下灯光"),
           0x00000007 /* BS_GROUPBOX */, x, y, cw, 118, 0, g_font);

        mk(hwnd, L"BUTTON", W("显卡 LED（GeForce RTX 5060 Ti）"),
           BS_AUTOCHECKBOX, x + 20, y + 32, 360, 24, ID_GPU, g_font);
        mk(hwnd, L"BUTTON", W("机箱风扇灯 / 主板 ARGB"),
           BS_AUTOCHECKBOX, x + 20, y + 64, 360, 24, ID_BOARD, g_font);

        SendDlgItemMessageW(hwnd, ID_GPU, BM_SETCHECK, cfg_gpu ? BST_CHECKED : BST_UNCHECKED, 0);
        SendDlgItemMessageW(hwnd, ID_BOARD, BM_SETCHECK, cfg_board ? BST_CHECKED : BST_UNCHECKED, 0);

        mk(hwnd, L"STATIC",
           W("取消勾选后，程序不会操作该设备，开机后交给硬件自己点亮。\n"
             "机箱灯状态保存在主板控制器里：冷启动（断电）后会自动亮起，\n"
             "普通重启则保持上次状态。"),
           SS_LEFT, x + 4, y + 128, cw, 52, 0, g_font);

        mk(hwnd, L"BUTTON", W("保存并应用"), BS_DEFPUSHBUTTON | WS_TABSTOP,
           cw - 118, y + 192, 110, 32, IDOK, g_font);
        mk(hwnd, L"BUTTON", W("取消"), BS_PUSHBUTTON | WS_TABSTOP,
           cw - 218, y + 192, 92, 32, IDCANCEL, g_font);

        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDOK:
            cfg_gpu = (SendDlgItemMessageW(hwnd, ID_GPU, BM_GETCHECK, 0, 0) == BST_CHECKED);
            cfg_board = (SendDlgItemMessageW(hwnd, ID_BOARD, BM_GETCHECK, 0, 0) == BST_CHECKED);
            save();
            if (cfg_gpu || cfg_board) apply_now();
            DestroyWindow(hwnd);
            return 0;
        case IDCANCEL:
            DestroyWindow(hwnd);
            return 0;
        }
        return 0;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (g_font) DeleteObject(g_font);
        if (g_fontBold) DeleteObject(g_fontBold);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, LPWSTR cmdLine, int show)
{
    WNDCLASSEXW wc;
    HWND hwnd;
    MSG msg;
    LOGFONTW lf;
    const int WIDTH = 460, HEIGHT = 300;

    (void)hPrev; (void)cmdLine; (void)show;

    SetProcessDPIAware();
    load();

    memset(&lf, 0, sizeof(lf));
    lf.lfHeight = -16;
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy(lf.lfFaceName, L"Microsoft YaHei UI");
    g_font = CreateFontIndirectW(&lf);

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = proc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"GpuLedOffSettings";
    if (!RegisterClassExW(&wc)) return 1;

    hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, wc.lpszClassName, W("灯光设置"),
                           (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU) & ~WS_MAXIMIZEBOX & ~WS_THICKFRAME,
                           0, 0, WIDTH, HEIGHT, NULL, NULL, hInst, NULL);
    if (!hwnd) return 1;

    center_on_screen(hwnd, WIDTH, HEIGHT);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return 0;
}
