// app_cpp/src/wndproc.hpp — 主窗口消息处理 wndproc
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- wndproc
static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_scale = GetDpiForWindow(hwnd) / 96.0f;
        // Win11：圆角 + 系统阴影（无边框）
        int corner = 2;  // DWMWCP_ROUND
        DwmSetWindowAttribute(hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
        BOOL dark = TRUE;    // 暗色标题栏 / 边框（系统圆角边框颜色随之变暗）
        DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
        COLORREF border = RGB(0x34, 0x27, 0x2F);
        DwmSetWindowAttribute(hwnd, 34 /*DWMWA_BORDER_COLOR*/, &border, sizeof(border));
        MARGINS m{0, 0, 0, 1};
        DwmExtendFrameIntoClientArea(hwnd, &m);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
        g_tip = CreateWindowW(TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                              CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                              hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (g_tip) {
            SetWindowTheme(g_tip, L"DarkMode_Explorer", nullptr);       // 暗色悬停提示（Win10 1809+）
            SendMessageW(g_tip, TTM_SETDELAYTIME, TTDT_INITIAL, 350);   // 原版悬停时序
            SendMessageW(g_tip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 8000);
            SendMessageW(g_tip, TTM_SETMAXTIPWIDTH, 0, 460);
            TOOLINFOW ti{};
            ti.cbSize = sizeof(ti); ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            ti.hwnd = hwnd; ti.uId = (UINT_PTR)hwnd;
            ti.lpszText = (LPWSTR)L"";
            SendMessageW(g_tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
        }
        return 0;
    }
    case WM_NCCALCSIZE:
        if (wp) return 0;            // 客户区占满整个窗口（自绘标题区）
        break;
    case WM_NCHITTEST: {
        Gdiplus::PointF p = logical(lp, hwnd, true);
        RECT rc; GetClientRect(hwnd, &rc);
        float W = rc.right / g_scale, H = rc.bottom / g_scale, e = 6;
        bool l = p.X < e, r = p.X > W - e, t = p.Y < e, b = p.Y > H - e;
        if (t && l) return HTTOPLEFT;
        if (t && r) return HTTOPRIGHT;
        if (b && l) return HTBOTTOMLEFT;
        if (b && r) return HTBOTTOMRIGHT;
        if (l) return HTLEFT;
        if (r) return HTRIGHT;
        if (t) return HTTOP;
        if (b) return HTBOTTOM;
        if (button_at(p) != BTN_NONE) return HTCLIENT;
        if (!g_detail.empty()) return HTCLIENT;                          // 详情层打开时整窗可点（点外部关闭）
        if (p.Y < 110 || (p.X < 202 && p.Y < 100)) return HTCAPTION;   // 标题区 / 侧栏顶部拖动
        return HTCLIENT;
    }
    case WM_GETMINMAXINFO: {
        auto* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize.x = (LONG)(980 * g_scale);
        mm->ptMinTrackSize.y = (LONG)(704 * g_scale);
        return 0;
    }
    case WM_DPICHANGED: {
        g_scale = HIWORD(wp) / 96.0f;
        const RECT* r = (const RECT*)lp;
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        Gdiplus::PointF p = logical(lp, hwnd, true);
        for (int i = 0; i < PNL_COUNT; ++i) {
            PanelScroll& ps = g_scroll[i];
            if ((i == PNL_DETAIL) != !g_detail.empty()) continue;   // 详情层打开时只滚详情层
            if (ps.frame.Contains(p) && ps.scrollable()) {
                ps.off -= GET_WHEEL_DELTA_WPARAM(wp) / (float)WHEEL_DELTA * 60;
                ps.clamp();
                InvalidateRect(hwnd, nullptr, FALSE);
                break;
            }
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE && !g_detail.empty()) { g_detail.pop_back(); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
        if (arena_key(wp) || oppdeck_key(wp)) { InvalidateRect(hwnd, nullptr, FALSE); return 0; }
        break;
    case WM_CHAR:
        if (arena_char((wchar_t)wp) || oppdeck_char((wchar_t)wp)) { InvalidateRect(hwnd, nullptr, FALSE); return 0; }
        break;
    case WM_LBUTTONDOWN: {
        Gdiplus::PointF p = logical(lp, hwnd, false);
        for (int i = 0; i < PNL_COUNT; ++i) {
            PanelScroll& ps = g_scroll[i];
            if ((i == PNL_DETAIL) != !g_detail.empty()) continue;
            if (!ps.scrollable()) continue;
            Gdiplus::RectF hit(ps.track.X - 6, ps.track.Y, 18, ps.track.Height);   // 加宽点击区
            if (!hit.Contains(p)) continue;
            if (p.Y < ps.thumb.Y || p.Y > ps.thumb.Y + ps.thumb.Height) {        // 点轨道：滑块中心跳到此处
                ps.off = (p.Y - ps.view.Y - ps.thumb.Height / 2) / (ps.view.Height - ps.thumb.Height) * ps.max_off();
                ps.clamp();
            }
            g_drag = i; g_drag_y0 = p.Y; g_drag_off0 = ps.off;
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        break;
    }
    case WM_CAPTURECHANGED:
        g_drag = -1;
        break;
    case WM_MOUSEMOVE: {
        g_mouse = logical(lp, hwnd, false);
        if (g_drag >= 0) {
            PanelScroll& ps = g_scroll[g_drag];
            float span = ps.view.Height - ps.thumb.Height;
            if (span > 0) ps.off = g_drag_off0 + (g_mouse.Y - g_drag_y0) / span * ps.max_off();
            ps.clamp();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        POINT pt{(LONG)g_mouse.X, (LONG)g_mouse.Y};
        std::wstring tip;
        int hover_idx = -1;
        for (size_t k = 0; k < g_app.hovers.size(); ++k)
            if (PtInRect(&g_app.hovers[k].rc, pt)) { tip = g_app.hovers[k].tip; hover_idx = (int)k; break; }
        // 只在悬停目标（行 / 按钮 / 可点击项 / 滚动条）变化时重绘：整窗重绘约 10~20ms，逐像素移动不必重画
        {
            int btn = -1, clk = -1, trk = -1;
            for (size_t k = 0; k < g_buttons.size(); ++k) if (g_buttons[k].rc.Contains(g_mouse)) { btn = (int)k; break; }
            for (size_t k = 0; k < g_clicks.size(); ++k) if (g_clicks[k].rc.Contains(g_mouse)) { clk = (int)k; break; }
            for (int k = 0; k < PNL_COUNT; ++k) {
                const PanelScroll& ps = g_scroll[k];
                if (ps.scrollable() && Gdiplus::RectF(ps.track.X - 6, ps.track.Y, 18, ps.track.Height).Contains(g_mouse)) { trk = k; break; }
            }
            static long long last_sig = LLONG_MIN;
            long long sig = (((long long)(hover_idx + 1) * 4096 + (btn + 1)) * 4096 + (clk + 1)) * 64 + (trk + 1);
            if (sig != last_sig) { last_sig = sig; InvalidateRect(hwnd, nullptr, FALSE); }
        }
        if (!g_tip) break;
        TOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.hwnd = hwnd; ti.uId = (UINT_PTR)hwnd;
        ti.lpszText = (LPWSTR)(tip.empty() ? L"" : tip.c_str());
        SendMessageW(g_tip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti);
        break;
    }
    case WM_MOUSELEAVE:
        g_mouse = Gdiplus::PointF(-1, -1);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        if (g_drag >= 0) { g_drag = -1; ReleaseCapture(); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
        Gdiplus::PointF p = logical(lp, hwnd, false);
        int btn = button_at(p);
        // 竞技场页：点输入框以外的地方 = 确认正在编辑的内容
        if (g_ar_edit.field != AF_NONE && btn != ar_field_btn(g_ar_edit.field, g_ar_edit.row)) ar_commit();
        if (btn == BTN_DETAIL_CLOSE) g_detail.clear();
        else if (btn == BTN_DETAIL_BACK) { if (!g_detail.empty()) g_detail.pop_back(); g_detail_stage = 0; }
        else if (btn >= BTN_STAGE0 && btn < BTN_STAGE_END) g_detail_stage = btn - BTN_STAGE0;
        else if (btn == BTN_NONE) {
            const ClickInfo* hit = nullptr;
            for (const auto& c : g_clicks) if (c.rc.Contains(p)) hit = &c;
            if (!g_detail.empty() && !g_detail_box.Contains(p)) g_detail.clear();     // 点详情层外部：关闭
            else if (hit) open_detail(hit->card, !g_detail.empty());
        }
        switch (btn) {
        case BTN_MIN: ShowWindow(hwnd, SW_MINIMIZE); break;
        case BTN_CLOSE: PostMessageW(hwnd, WM_CLOSE, 0, 0); break;
        case BTN_RECONNECT: g_app.reconnect.store(true); break;
        case BTN_OVERLAY: overlay_toggle(hwnd); break;
        default:
            if (btn >= BTN_PAGE0 && btn < BTN_PAGE0 + PAGE_COUNT) {
                g_page = btn - BTN_PAGE0; g_detail.clear();
                if (g_page == PAGE_HISTORY || g_page == PAGE_STATS) hist_scan(true);
                if (g_page == PAGE_DRAFT) draft_scan(true);
                if (g_page == PAGE_OPPDECK) oppdeck_page_open();
                if (g_page == PAGE_STATS) board_scan(true);
            }
            else if (g_page == PAGE_ARENA) arena_page_button(hwnd, btn);
            else if (g_page == PAGE_HISTORY) history_page_button(hwnd, btn);
            else if (g_page == PAGE_DRAFT) draft_page_button(hwnd, btn);
            else if (g_page == PAGE_OPPDECK) oppdeck_page_button(hwnd, btn);
            else if (g_page == PAGE_STATS) stats_page_button(hwnd, btn);
            else overlay_page_button(btn);
            break;
        case BTN_TOPMOST:
            g_topmost = !g_topmost;
            SetWindowPos(hwnd, g_topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            break;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        // 常驻 32 位 DIB 后台缓冲（GDI+ 画 DIB 比画设备相关位图快），尺寸变化才重建
        static HDC mem = nullptr;
        static HBITMAP bmp = nullptr, old = nullptr;
        static LONG bw = 0, bh = 0;
        if (!mem || bw != rc.right || bh != rc.bottom) {
            if (mem) { SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem); }
            mem = CreateCompatibleDC(hdc);
            BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = std::max(1L, rc.right);
            bi.bmiHeader.biHeight = -std::max(1L, rc.bottom); bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
            void* bits = nullptr;
            bmp = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            old = (HBITMAP)SelectObject(mem, bmp);
            bw = rc.right; bh = rc.bottom;
        }
        draw(mem, rc);
        BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_TIMER:
        if (wp == 1) {                       // 数据刷新：按需重绘主窗口 + 叠加层按内容变化重画
            if (!IsIconic(hwnd)) {
                static uint64_t last_rev = UINT64_MAX;
                static int last_kind = -1, last_turn = -2, last_od_act = -1;
                static bool last_in_match = false, last_unstable = false;
                static std::wstring last_status;
                static std::string last_client;
                const uint64_t cur_rev = g_app.rev.load(std::memory_order_relaxed);
                bool need_paint = false;
                if (cur_rev != last_rev) {
                    last_rev = cur_rev;
                    if (g_page == PAGE_LIVE) {
                        need_paint = true;
                    } else {
                        int kind = 0, turn = -1; bool in_m = false, unst = false;
                        std::wstring st; std::string cli;
                        {
                            std::lock_guard<std::mutex> lk(g_app.mtx);
                            kind = g_app.status_kind; st = g_app.status;
                            in_m = g_app.view.in_match; turn = turn_round(g_app.view.s.turn);
                            unst = g_app.unstable_run >= UNSTABLE_SHOW; cli = g_app.view.s.client;
                        }
                        if (kind != last_kind || st != last_status || in_m != last_in_match
                            || turn != last_turn || unst != last_unstable || cli != last_client) {
                            last_kind = kind; last_status = std::move(st); last_in_match = in_m;
                            last_turn = turn; last_unstable = unst; last_client = std::move(cli);
                            need_paint = true;
                        }
                    }
                }
                const ULONGLONG now = GetTickCount64();
                if (!need_paint && g_page == PAGE_OPPDECK) {
                    int od_act = 0;
                    { std::lock_guard<std::mutex> lk(g_opp.mtx); od_act = g_opp.active; }
                    if (od_act != last_od_act) { last_od_act = od_act; need_paint = true; }
                }
                if (!need_paint) {
                    if ((g_page == PAGE_HISTORY || g_page == PAGE_STATS) && g_hist_scan_on && (!g_hist_scanned || now - g_hist_scanned >= 3000))
                        need_paint = true;
                    else if (g_page == PAGE_STATS && g_boards_scan_on && (!g_boards_scanned || now - g_boards_scanned >= 3000))
                        need_paint = true;
                    else if (g_page == PAGE_DRAFT && g_draft_scan_on && (!g_draft_scanned || now - g_draft_scanned >= 3000))
                        need_paint = true;
                    else if (g_page == PAGE_HISTORY && g_hist_copy_at && now - g_hist_copy_at < 2500)
                        need_paint = true;
                    else if (g_page == PAGE_DRAFT && g_draft_msg_at && now - g_draft_msg_at < 2500)
                        need_paint = true;
                    else if (g_page == PAGE_OPPDECK && ((g_od_msg_at && now - g_od_msg_at < 2500) || (g_od_del_at && now - g_od_del_at < 3500)))
                        need_paint = true;
                }
                if (need_paint) InvalidateRect(hwnd, nullptr, FALSE);
            }
            overlay_tick(true);
        } else if (wp == 2) {                // 高频：叠加层只跟随游戏窗口位置
            overlay_tick(false);
        }
        return 0;
    case WM_HOTKEY:
        if (wp == HOTKEY_OVERLAY) overlay_toggle(hwnd);
        return 0;
    case WM_DESTROY:
        UnregisterHotKey(hwnd, HOTKEY_OVERLAY);
        overlay_destroy();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

