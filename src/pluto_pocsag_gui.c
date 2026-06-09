#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IDC_MESSAGE 1001
#define IDC_URI 1002
#define IDC_FREQ 1003
#define IDC_CAPCODE 1004
#define IDC_BAUD 1005
#define IDC_FUNC 1006
#define IDC_REPEAT 1007
#define IDC_GAIN 1008
#define IDC_DEVIATION 1009
#define IDC_SAMPLE_RATE 1010
#define IDC_RF_BW 1011
#define IDC_AMPLITUDE 1012
#define IDC_START_MODE 1013
#define IDC_INVERT 1014
#define IDC_RAW7 1015
#define IDC_OUTPUT 1016
#define IDC_DRY 1017
#define IDC_TX 1018
#define IDC_CLEAR 1019

#define WM_APP_APPEND (WM_APP + 1)
#define WM_APP_DONE (WM_APP + 2)

typedef struct {
    HWND hwnd;
    HWND out;
    HWND dry_btn;
    HWND tx_btn;
    HWND message;
    HWND uri;
    HWND freq;
    HWND capcode;
    HWND baud;
    HWND function_bits;
    HWND repeat;
    HWND gain;
    HWND deviation;
    HWND sample_rate;
    HWND rf_bw;
    HWND amplitude;
    HWND start_mode;
    HWND invert;
    HWND raw7;
    HFONT font;
    wchar_t exe_path[MAX_PATH];
} app_t;

typedef struct {
    app_t *app;
    wchar_t *cmdline;
    wchar_t *workdir;
} worker_args_t;

static app_t g_app;

static wchar_t *xwcsdup(const wchar_t *s)
{
    size_t n = (wcslen(s) + 1) * sizeof(wchar_t);
    wchar_t *p = (wchar_t *)malloc(n);
    if (!p)
        return NULL;
    memcpy(p, s, n);
    return p;
}

static void append_output(HWND out, const wchar_t *text)
{
    SendMessageW(out, EM_SETSEL, (WPARAM)-1, (LPARAM)-1);
    SendMessageW(out, EM_REPLACESEL, FALSE, (LPARAM)text);
    SendMessageW(out, EM_SCROLLCARET, 0, 0);
}

static void post_append(HWND hwnd, const wchar_t *text)
{
    wchar_t *copy = xwcsdup(text);
    if (copy)
        PostMessageW(hwnd, WM_APP_APPEND, 0, (LPARAM)copy);
}

static int get_text(HWND ctrl, wchar_t *buf, int cch)
{
    int n = GetWindowTextW(ctrl, buf, cch);
    buf[cch - 1] = L'\0';
    return n;
}

static HWND add_label(HWND parent, const wchar_t *text, int x, int y, int w, int h)
{
    HWND c = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_RIGHT,
                             x, y, w, h, parent, NULL, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_app.font, TRUE);
    return c;
}

static HWND add_edit(HWND parent, int id, const wchar_t *text, int x, int y, int w, int h)
{
    HWND c = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", text,
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                             x, y, w, h, parent, (HMENU)(intptr_t)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_app.font, TRUE);
    return c;
}

static HWND add_button(HWND parent, int id, const wchar_t *text, int x, int y, int w, int h)
{
    HWND c = CreateWindowExW(0, L"BUTTON", text,
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                             x, y, w, h, parent, (HMENU)(intptr_t)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_app.font, TRUE);
    return c;
}

static HWND add_check(HWND parent, int id, const wchar_t *text, int x, int y, int w, int h)
{
    HWND c = CreateWindowExW(0, L"BUTTON", text,
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                             x, y, w, h, parent, (HMENU)(intptr_t)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_app.font, TRUE);
    return c;
}

static void init_exe_path(app_t *app)
{
    wchar_t module[MAX_PATH];
    wchar_t *slash;
    GetModuleFileNameW(NULL, module, MAX_PATH);
    slash = wcsrchr(module, L'\\');
    if (slash)
        slash[1] = L'\0';
    lstrcpynW(app->exe_path, module, MAX_PATH);
    lstrcatW(app->exe_path, L"pluto_pocsag_tx.exe");
}

static void append_raw(wchar_t **buf, size_t *len, size_t *cap, const wchar_t *s)
{
    size_t n = wcslen(s);
    if (*len + n + 1 > *cap) {
        size_t next = *cap ? *cap * 2 : 1024;
        while (*len + n + 1 > next)
            next *= 2;
        *buf = (wchar_t *)realloc(*buf, next * sizeof(wchar_t));
        *cap = next;
    }
    memcpy(*buf + *len, s, n * sizeof(wchar_t));
    *len += n;
    (*buf)[*len] = L'\0';
}

static void append_quoted_arg(wchar_t **buf, size_t *len, size_t *cap, const wchar_t *arg)
{
    const wchar_t *p = arg;
    int needs_quote = (*arg == L'\0') || wcspbrk(arg, L" \t\n\v\"") != NULL;
    int slash_count = 0;

    if (*len)
        append_raw(buf, len, cap, L" ");
    if (!needs_quote) {
        append_raw(buf, len, cap, arg);
        return;
    }

    append_raw(buf, len, cap, L"\"");
    while (*p) {
        if (*p == L'\\') {
            slash_count++;
        } else if (*p == L'"') {
            while (slash_count-- > 0)
                append_raw(buf, len, cap, L"\\\\");
            append_raw(buf, len, cap, L"\\\"");
            slash_count = 0;
        } else {
            while (slash_count-- > 0)
                append_raw(buf, len, cap, L"\\");
            {
                wchar_t tmp[2] = {*p, 0};
                append_raw(buf, len, cap, tmp);
            }
            slash_count = 0;
        }
        p++;
    }
    while (slash_count-- > 0)
        append_raw(buf, len, cap, L"\\\\");
    append_raw(buf, len, cap, L"\"");
}

static void add_arg_pair(wchar_t **buf, size_t *len, size_t *cap, const wchar_t *name, HWND ctrl)
{
    wchar_t value[1024];
    get_text(ctrl, value, 1024);
    append_quoted_arg(buf, len, cap, name);
    append_quoted_arg(buf, len, cap, value);
}

static wchar_t *build_cmdline(app_t *app, int dry_run)
{
    wchar_t *cmd = NULL;
    size_t len = 0;
    size_t cap = 0;
    wchar_t msg[4096];

    if (GetFileAttributesW(app->exe_path) == INVALID_FILE_ATTRIBUTES) {
        wchar_t err[MAX_PATH + 128];
        swprintf(err, MAX_PATH + 128, L"没有找到发射程序：\r\n%s", app->exe_path);
        MessageBoxW(app->hwnd, err, L"缺少文件", MB_ICONERROR);
        return NULL;
    }

    get_text(app->message, msg, 4096);
    if (msg[0] == L'\0') {
        MessageBoxW(app->hwnd, L"消息不能为空。", L"参数错误", MB_ICONERROR);
        return NULL;
    }

    append_quoted_arg(&cmd, &len, &cap, app->exe_path);
    add_arg_pair(&cmd, &len, &cap, L"--uri", app->uri);
    add_arg_pair(&cmd, &len, &cap, L"--freq", app->freq);
    add_arg_pair(&cmd, &len, &cap, L"--capcode", app->capcode);
    add_arg_pair(&cmd, &len, &cap, L"--baud", app->baud);
    add_arg_pair(&cmd, &len, &cap, L"--function", app->function_bits);
    add_arg_pair(&cmd, &len, &cap, L"--repeat", app->repeat);
    add_arg_pair(&cmd, &len, &cap, L"--gain", app->gain);
    add_arg_pair(&cmd, &len, &cap, L"--deviation", app->deviation);
    add_arg_pair(&cmd, &len, &cap, L"--sample-rate", app->sample_rate);
    add_arg_pair(&cmd, &len, &cap, L"--rf-bandwidth", app->rf_bw);
    add_arg_pair(&cmd, &len, &cap, L"--amplitude", app->amplitude);
    add_arg_pair(&cmd, &len, &cap, L"--start-mode", app->start_mode);

    append_quoted_arg(&cmd, &len, &cap, L"--message");
    append_quoted_arg(&cmd, &len, &cap, msg);

    if (SendMessageW(app->invert, BM_GETCHECK, 0, 0) == BST_CHECKED)
        append_quoted_arg(&cmd, &len, &cap, L"--invert");
    if (SendMessageW(app->raw7, BM_GETCHECK, 0, 0) == BST_CHECKED)
        append_quoted_arg(&cmd, &len, &cap, L"--raw7");
    if (dry_run)
        append_quoted_arg(&cmd, &len, &cap, L"--dry-run");

    return cmd;
}

static wchar_t *exe_workdir(app_t *app)
{
    wchar_t path[MAX_PATH];
    wchar_t *slash;
    wcsncpy(path, app->exe_path, MAX_PATH - 1);
    path[MAX_PATH - 1] = 0;
    slash = wcsrchr(path, L'\\');
    if (slash)
        *slash = 0;
    return xwcsdup(path);
}

static void set_running(app_t *app, int running)
{
    EnableWindow(app->dry_btn, !running);
    EnableWindow(app->tx_btn, !running);
}

static wchar_t *utf8_to_wide(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w;
    if (n <= 0) {
        n = MultiByteToWideChar(CP_ACP, 0, s, -1, NULL, 0);
        if (n <= 0)
            return xwcsdup(L"");
        w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
        if (!w)
            return NULL;
        MultiByteToWideChar(CP_ACP, 0, s, -1, w, n);
        return w;
    }
    w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (!w)
        return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static DWORD WINAPI worker_thread(LPVOID param)
{
    worker_args_t *args = (worker_args_t *)param;
    SECURITY_ATTRIBUTES sa;
    HANDLE read_pipe = NULL;
    HANDLE write_pipe = NULL;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    char buffer[1024];
    DWORD got;
    BOOL ok;

    ZeroMemory(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) {
        post_append(args->app->hwnd, L"[错误] 创建输出管道失败。\r\n");
        goto done;
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.wShowWindow = SW_HIDE;

    ZeroMemory(&pi, sizeof(pi));
    ok = CreateProcessW(NULL, args->cmdline, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                        NULL, args->workdir, &si, &pi);
    CloseHandle(write_pipe);
    write_pipe = NULL;

    if (!ok) {
        post_append(args->app->hwnd, L"[错误] 启动发射程序失败。\r\n");
        goto done;
    }

    while (ReadFile(read_pipe, buffer, sizeof(buffer) - 1, &got, NULL) && got > 0) {
        wchar_t *wide;
        buffer[got] = '\0';
        wide = utf8_to_wide(buffer);
        if (wide) {
            post_append(args->app->hwnd, wide);
            free(wide);
        }
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    {
        DWORD code = 0;
        wchar_t line[96];
        GetExitCodeProcess(pi.hProcess, &code);
        swprintf(line, 96, L"\r\n[进程结束，退出码 %lu]\r\n", (unsigned long)code);
        post_append(args->app->hwnd, line);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

done:
    if (write_pipe)
        CloseHandle(write_pipe);
    if (read_pipe)
        CloseHandle(read_pipe);
    PostMessageW(args->app->hwnd, WM_APP_DONE, 0, 0);
    free(args->cmdline);
    free(args->workdir);
    free(args);
    return 0;
}

static void run_command(app_t *app, int dry_run)
{
    wchar_t *cmdline;
    worker_args_t *args;
    HANDLE thread;

    if (!dry_run) {
        int yes = MessageBoxW(app->hwnd,
                              L"即将通过 Pluto SDR 发射无线信号。\r\n\r\n请确认频率、地址、增益和测试环境合法且安全。\r\n继续发射吗？",
                              L"确认发射", MB_YESNO | MB_ICONWARNING);
        if (yes != IDYES)
            return;
    }

    cmdline = build_cmdline(app, dry_run);
    if (!cmdline)
        return;

    append_output(app->out, L"\r\n> ");
    append_output(app->out, cmdline);
    append_output(app->out, L"\r\n");

    args = (worker_args_t *)calloc(1, sizeof(worker_args_t));
    if (!args) {
        free(cmdline);
        return;
    }
    args->app = app;
    args->cmdline = cmdline;
    args->workdir = exe_workdir(app);

    set_running(app, 1);
    thread = CreateThread(NULL, 0, worker_thread, args, 0, NULL);
    if (!thread) {
        set_running(app, 0);
        MessageBoxW(app->hwnd, L"创建后台线程失败。", L"错误", MB_ICONERROR);
        free(args->cmdline);
        free(args->workdir);
        free(args);
        return;
    }
    CloseHandle(thread);
}

static void layout_controls(app_t *app, int width, int height)
{
    int margin = 14;
    int label_w = 86;
    int edit_w = (width - margin * 2 - label_w * 2 - 42) / 2;
    int x1 = margin + label_w + 8;
    int x2_label = x1 + edit_w + 22;
    int x2 = x2_label + label_w + 8;
    int y = 16;
    int row_h = 28;

    MoveWindow(app->message, x1, y, width - x1 - margin, 24, TRUE);
    y += row_h + 8;
    MoveWindow(app->uri, x1, y, width - x1 - margin, 24, TRUE);
    y += row_h + 8;

    MoveWindow(app->freq, x1, y, edit_w, 24, TRUE);
    MoveWindow(app->capcode, x2, y, edit_w, 24, TRUE);
    y += row_h;
    MoveWindow(app->baud, x1, y, edit_w, 24, TRUE);
    MoveWindow(app->function_bits, x2, y, edit_w, 24, TRUE);
    y += row_h;
    MoveWindow(app->repeat, x1, y, edit_w, 24, TRUE);
    MoveWindow(app->start_mode, x2, y, edit_w, 24, TRUE);
    y += row_h + 8;

    MoveWindow(app->gain, x1, y, edit_w, 24, TRUE);
    MoveWindow(app->deviation, x2, y, edit_w, 24, TRUE);
    y += row_h;
    MoveWindow(app->sample_rate, x1, y, edit_w, 24, TRUE);
    MoveWindow(app->rf_bw, x2, y, edit_w, 24, TRUE);
    y += row_h;
    MoveWindow(app->amplitude, x1, y, edit_w, 24, TRUE);
    MoveWindow(app->invert, x2, y, 120, 24, TRUE);
    MoveWindow(app->raw7, x2 + 125, y, 150, 24, TRUE);
    y += row_h + 12;

    MoveWindow(app->dry_btn, margin, y, 145, 30, TRUE);
    MoveWindow(app->tx_btn, margin + 155, y, 110, 30, TRUE);
    MoveWindow(GetDlgItem(app->hwnd, IDC_CLEAR), width - margin - 110, y, 110, 30, TRUE);
    y += 40;

    MoveWindow(app->out, margin, y, width - margin * 2, height - y - margin, TRUE);

    (void)x2_label;
}

static void create_ui(HWND hwnd, app_t *app)
{
    int y = 16;
    app->font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

    app->hwnd = hwnd;
    init_exe_path(app);

    add_label(hwnd, L"消息", 14, y, 86, 24);
    app->message = add_edit(hwnd, IDC_MESSAGE, L"测试Hello", 108, y, 740, 24);
    y += 36;

    add_label(hwnd, L"IIO URI", 14, y, 86, 24);
    app->uri = add_edit(hwnd, IDC_URI, L"usb:", 108, y, 740, 24);
    y += 36;

    add_label(hwnd, L"频率 Hz", 14, y, 86, 24);
    app->freq = add_edit(hwnd, IDC_FREQ, L"150725000", 108, y, 260, 24);
    add_label(hwnd, L"地址", 390, y, 86, 24);
    app->capcode = add_edit(hwnd, IDC_CAPCODE, L"0103858", 484, y, 260, 24);
    y += 28;

    add_label(hwnd, L"速率", 14, y, 86, 24);
    app->baud = add_edit(hwnd, IDC_BAUD, L"1200", 108, y, 260, 24);
    add_label(hwnd, L"功能位", 390, y, 86, 24);
    app->function_bits = add_edit(hwnd, IDC_FUNC, L"3", 484, y, 260, 24);
    y += 28;

    add_label(hwnd, L"重复次数", 14, y, 86, 24);
    app->repeat = add_edit(hwnd, IDC_REPEAT, L"1", 108, y, 260, 24);
    add_label(hwnd, L"初始模式", 390, y, 86, 24);
    app->start_mode = add_edit(hwnd, IDC_START_MODE, L"cn", 484, y, 260, 24);
    y += 36;

    add_label(hwnd, L"TX增益 dB", 14, y, 86, 24);
    app->gain = add_edit(hwnd, IDC_GAIN, L"-30", 108, y, 260, 24);
    add_label(hwnd, L"频偏 Hz", 390, y, 86, 24);
    app->deviation = add_edit(hwnd, IDC_DEVIATION, L"4500", 484, y, 260, 24);
    y += 28;

    add_label(hwnd, L"采样率", 14, y, 86, 24);
    app->sample_rate = add_edit(hwnd, IDC_SAMPLE_RATE, L"1000000", 108, y, 260, 24);
    add_label(hwnd, L"RF带宽", 390, y, 86, 24);
    app->rf_bw = add_edit(hwnd, IDC_RF_BW, L"200000", 484, y, 260, 24);
    y += 28;

    add_label(hwnd, L"I/Q幅度", 14, y, 86, 24);
    app->amplitude = add_edit(hwnd, IDC_AMPLITUDE, L"8192", 108, y, 260, 24);
    app->invert = add_check(hwnd, IDC_INVERT, L"反转极性", 484, y, 110, 24);
    app->raw7 = add_check(hwnd, IDC_RAW7, L"raw 7-bit输入", 610, y, 150, 24);
    y += 40;

    app->dry_btn = add_button(hwnd, IDC_DRY, L"预检查 Dry-run", 14, y, 145, 30);
    app->tx_btn = add_button(hwnd, IDC_TX, L"发射", 169, y, 110, 30);
    add_button(hwnd, IDC_CLEAR, L"清空输出", 738, y, 110, 30);
    y += 40;

    app->out = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                               WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE |
                                   ES_AUTOVSCROLL | ES_READONLY,
                               14, y, 834, 360, hwnd, (HMENU)(intptr_t)IDC_OUTPUT,
                               GetModuleHandleW(NULL), NULL);
    SendMessageW(app->out, WM_SETFONT, (WPARAM)app->font, TRUE);
    append_output(app->out,
                  L"先点“预检查 Dry-run”，确认 payload 和地址码字正常，再发射。\r\n"
                  L"默认地址 0103858，频率 150.725 MHz，速率 1200 bps。\r\n"
                  L"请先低增益、假负载、衰减器或屏蔽环境测试。\r\n\r\n");
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        create_ui(hwnd, &g_app);
        return 0;
    case WM_SIZE:
        layout_controls(&g_app, LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_DRY:
            run_command(&g_app, 1);
            return 0;
        case IDC_TX:
            run_command(&g_app, 0);
            return 0;
        case IDC_CLEAR:
            SetWindowTextW(g_app.out, L"");
            return 0;
        default:
            break;
        }
        break;
    case WM_APP_APPEND:
        append_output(g_app.out, (const wchar_t *)lp);
        free((void *)lp);
        return 0;
    case WM_APP_DONE:
        set_running(&g_app, 0);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hinst, HINSTANCE prev, LPSTR cmdline, int show)
{
    WNDCLASSW wc;
    HWND hwnd;
    MSG msg;

    (void)prev;
    (void)cmdline;

    InitCommonControls();
    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hinst;
    wc.lpszClassName = L"BPPlutoGui";
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));

    if (!RegisterClassW(&wc))
        return 1;

    hwnd = CreateWindowExW(0, wc.lpszClassName, L"Pluto SDR POCSAG Sender",
                           WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                           900, 700, NULL, NULL, hinst, NULL);
    if (!hwnd)
        return 1;

    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}
