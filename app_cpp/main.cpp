// ============================================================================
// main.cpp — KARDS 记牌器（C++ / Win32 / GDI+）
//
// 读取层之外的全部：卡牌数据查询、信息隔离（make_tracker_view）、跨帧记牌（MatchTracker）、
// 对局记录（MatchRecorder）、选牌记录、排行榜记录、250ms 轮询线程、主窗口（实时记牌 / 悬浮窗设置 / 竞技场 / 选牌记录 / 对局记录 / 统计六页）、
// 游戏内悬浮窗、自检与诊断命令行。只显示游戏界面可见、或本局公开过而记得住的信息。
// 读取层见 reader.hpp；代码地图见 docs/ARCHITECTURE.md。卡图在 assets/cards/（按 exe 位置查找）。
// ============================================================================
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00   // GetDpiForWindow / Per-Monitor V2
#endif
#include "reader.hpp"
#include <iostream>
#include "card_titles.inc"
#include "card_details.inc"
#include "app_version.h"   // CMake 由 app_version.h.in 生成（版本号唯一来源：CMakeLists.txt 的 project VERSION）

#include <windows.h>
#include <windowsx.h>
#include <objbase.h>   
#include <commctrl.h>
#include <commdlg.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <string>
#include <vector>
#include <map>
#include <tuple>
#include <set>
#include <mutex>
#include <thread>
#include <atomic>
#include <sstream>
#include <fstream>
#include <algorithm>
#include <climits>
#include <regex>
#include <optional>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "comdlg32.lib")

using namespace kards;
using Gdiplus::REAL;

static const wchar_t* WINDOW_TITLE = L"KARDS 对局助手 · 独立重写版（C++）";
static const int POLL_MS = 250;     // 原版 refresh_interval_ms
static const int READ_FAIL_GRACE = 20; // 已连接时一帧读取出错（游戏回收对象时偶发）：进程还在就保留连接与上一帧，连续这么多帧（约 5 秒）才断开重连
static const int UNSTABLE_SHOW = 8; // 连续这么多帧读数不稳定才提示（8 × 250ms = 2 秒）
static const wchar_t* WAITING = L"等待游戏中的 KARDS 客户端";

// 其余代码按分节放在 src/ 下，按下面的顺序 include（仍是单翻译单元：后面的文件可以用前面的定义，反之不行）。
// 文件与分节的对照见 docs/ARCHITECTURE.md 第 1 / 4 节。
#include "src/util.hpp"
#include "src/tracker_view.hpp"
#include "src/match_tracker.hpp"
#include "src/snapshot_io.hpp"
#include "src/deck_book.hpp"
#include "src/recorder.hpp"
#include "src/demo.hpp"
#include "src/arena.hpp"
#include "src/draft_record.hpp"
#include "src/opp_decks.hpp"
#include "src/board_log.hpp"
#include "src/poll.hpp"
#include "src/ui_base.hpp"
#include "src/main_view.hpp"
#include "src/counters.hpp"
#include "src/overlay.hpp"
#include "src/page_overlay.hpp"
#include "src/page_arena.hpp"
#include "src/page_history.hpp"
#include "src/page_draft.hpp"
#include "src/page_oppdeck.hpp"
#include "src/page_stats.hpp"
#include "src/wndproc.hpp"

// 内置评分方案目录（assets\arena_ratings）与快照输出目录（live）：独立部署（exe 旁有 assets）用 exe 旁的；
// bin/ 构建目录回退到 ..\assets\arena_ratings、..\live
static void init_data_dirs() {
    const bool here = GetFileAttributesW((exe_dir() + L"\\assets").c_str()) != INVALID_FILE_ATTRIBUTES;
    g_arena_builtin_dir = (here ? exe_dir() : exe_dir() + L"\\..") + L"\\assets\\arena_ratings";
    g_live_dir = here ? exe_dir() + L"\\live" : exe_dir() + L"\\..\\live";
}
#include "src/selftest.hpp"
#include "src/cli.hpp"
int wmain(int argc, wchar_t** argv) {
    // GUI 子系统构建：默认不弹控制台；带诊断参数（--demo 除外）时挂到父进程控制台输出
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--demo") == 0 || wcscmp(argv[i], L"--no-overlay") == 0
            || wcscmp(argv[i], L"--no-record") == 0) continue;
        HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        bool redirected = out && out != INVALID_HANDLE_VALUE;   // 已重定向到文件/管道则保持
        if (!redirected && AttachConsole(ATTACH_PARENT_PROCESS)) {
            FILE* f = nullptr;
            freopen_s(&f, "CONOUT$", "w", stdout);
            freopen_s(&f, "CONOUT$", "w", stderr);
            std::cout.clear(); std::cerr.clear();
        }
        break;
    }
    // 控制台验证 / 诊断模式（src/cli.hpp）：命中则输出后退出
    if (auto rc = run_cli_console(argc, argv)) return *rc;
    // 素材目录解析：exe 同目录 assets\cards → bin/ 运行时回退 ..\assets\cards
    { std::wstring d = exe_dir() + L"\\assets\\cards";
      if (GetFileAttributesW(d.c_str()) != INVALID_FILE_ATTRIBUTES) g_assets_dir = d;
      else g_assets_dir = exe_dir() + L"\\..\\assets\\cards"; }
    init_data_dirs();
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);
    Gdiplus::GdiplusStartupInput gi;
    ULONG_PTR gdp = 0;
    Gdiplus::GdiplusStartup(&gdp, &gi, nullptr);

    // 离屏渲染 / 界面测试（src/cli.hpp）：需要上面的 GDI+ 与数据目录
    if (auto rc = run_cli_gdi(argc, argv)) return *rc;

    bool demo = false;
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--demo") == 0) demo = true;
        if (wcscmp(argv[i], L"--no-overlay") == 0) g_overlay_on = false;
        if (wcscmp(argv[i], L"--no-record") == 0) g_rec.enabled = false;
    }
    g_demo = demo;
    g_rec.dir = g_live_dir + L"\\matches";  // 对局记录（JSONL）
    g_rec.static_dir = g_live_dir + L"\\static_order";   // 静态卡库顺序（B-084，离线模拟器用）
    g_draft_rec.dir = g_live_dir + L"\\drafts";        // 竞技场选牌记录（B-077）
    g_lb_log.dir = g_live_dir + L"\\leaderboards";     // 排行榜记录（B-076）
    if (!g_rec.enabled) g_draft_rec.enabled = g_lb_log.enabled = false;
    arena_load();                           // 竞技场评分方案（live/arena/*.json + assets/arena_ratings/*.json）

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"KardsTipWindow";
    RegisterClassW(&wc);
    // 原版窗口：无边框圆角，1180×820（96 DPI），可拖动 / 缩放 / 最小化
    float sys_scale = GetDpiForSystem() / 96.0f;
    g_hwnd = CreateWindowW(wc.lpszClassName, WINDOW_TITLE,
                           WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_SYSMENU,
                           CW_USEDEFAULT, CW_USEDEFAULT, (int)(1180 * sys_scale), (int)(820 * sys_scale),
                           nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);
    SetTimer(g_hwnd, 1, POLL_MS, nullptr);
    overlay_create(wc.hInstance);
    SetTimer(g_hwnd, 2, 50, nullptr);              // 叠加层跟随游戏窗口移动
    RegisterHotKey(g_hwnd, HOTKEY_OVERLAY, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, 'K');

    if (demo) fill_demo();
    std::thread poll(demo ? [] {} : poll_loop);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    // 窗口关闭即结束整个进程：给轮询线程 1.5s 正常退出，卡住（如读内存阻塞）则直接终止
    g_app.stop.store(true);
    HANDLE th = (HANDLE)poll.native_handle();
    if (WaitForSingleObject(th, 1500) != WAIT_OBJECT_0) {
        TerminateProcess(GetCurrentProcess(), 0);
    }
    poll.join();

    for (auto& [k, img] : g_app.images) delete img;
    Gdiplus::GdiplusShutdown(gdp);
    ExitProcess(0);
}
