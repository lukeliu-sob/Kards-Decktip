// app_cpp/src/page_overlay.hpp — 主窗口“悬浮窗”设置页
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- 主窗口“悬浮窗”页
// 开关：开 = 强调色底、圆钮在右；关 = 灰底、圆钮在左。登记为按钮 id
static void draw_switch(Gdiplus::Graphics& g, Gdiplus::RectF r, bool on, int id) {
    const bool h = hovered(r);
    if (on) fill_round_grad(g, r, r.Height / 2, ui::ACCENT2, ui::ACCENT, true);
    else { fill_round(g, r, r.Height / 2, h ? ui::ACCENT_SOFT : ui::MUTED_BG); stroke_round(g, r, r.Height / 2, ui::CARD_EDGE); }
    const float d = r.Height - 6;
    Gdiplus::SolidBrush kb(on ? ui::WHITE : ui::LIGHT_TXT);
    g.FillEllipse(&kb, on ? r.X + r.Width - 3 - d : r.X + 3, r.Y + 3, d, d);
    g_buttons.push_back({r, id});
}
// 悬浮窗页左侧的分类栏：每类列出哪些窗（每个窗恰好属于一类，--filter-selftest 检查）
struct OvCat { const wchar_t* name; std::vector<int> ids; };
static const OvCat kOvCats[] = {
    {L"卡牌计数", {OVP_ATK_MY, OVP_ATK_OPP, OVP_FAT_MY, OVP_FAT_OPP, OVP_SLOTS, OVP_UPRISING, OVP_D73_MY, OVP_D73_OPP,
                  OVP_LAST_MY, OVP_LAST_OPP, OVP_UPGRADE, OVP_COVERT}},
    {L"牌库、手牌与坟场", {OVP_HAND, OVP_MY, OVP_OPP, OVP_OPPDECK, OVP_COUNTER, OVP_GRAVE_MY, OVP_GRAVE_OPP}},
    {L"竞技场", {OVP_DRAFT}},
    {L"卡牌详情", {OVP_DETAIL}},
};
static const int OV_CAT_COUNT = (int)(sizeof(kOvCats) / sizeof(kOvCats[0]));
static int g_ov_cat = 0;                     // 悬浮窗页当前选中的分类
static void draw_overlay_page(Gdiplus::Graphics& gfx, Gdiplus::RectF rMaster, Gdiplus::RectF rWins) {
    // 总开关
    {
        Gdiplus::RectF in = panel(gfx, rMaster, L"游戏内悬浮窗", g_overlay_on ? L"已开启" : L"已关闭");
        text(gfx, L"总开关：关闭后全部悬浮窗隐藏", Gdiplus::RectF(in.X + 8, in.Y + 2, in.Width - 100, 24), 13.5f, ui::NAME, true);
        text(gfx, L"悬浮窗贴合游戏窗口，只在游戏处于前台时显示，不抢游戏焦点 · 快捷键 Ctrl+Shift+K",
             Gdiplus::RectF(in.X + 8, in.Y + 28, in.Width - 100, 36), 11.5f, ui::SUB, false, 0, true);
        draw_switch(gfx, Gdiplus::RectF(in.X + in.Width - 62, in.Y + 14, 52, 28), g_overlay_on, BTN_OVERLAY);
    }
    // 各悬浮窗：左侧分类栏（点击切换），右侧是该分类下各窗的开关 / 最小化 / 复位
    int on_total = 0;
    for (const auto& w : g_ov) on_total += w.enabled ? 1 : 0;
    Gdiplus::RectF in = panel(gfx, rWins, L"各个悬浮窗",
                              std::to_wstring(OVP_COUNT) + L" 个 · 已开 " + std::to_wstring(on_total));
    struct Item { const wchar_t* name; const wchar_t* desc; };
    static const Item items[OVP_COUNT] = {
        {L"对方手牌条", L"画面上方：对方手牌张数，已知 / 衍生卡位带卡图"},
        {L"我方牌库", L"默认在左侧：牌库顶顺序、剩余卡牌"},
        {L"对方牌库", L"默认在右侧：牌库顶、已知在库、衍生入库、盟国"},
        {L"炸槽计数", L"双方失去过的指挥点槽；只在炸槽对局有用，默认关闭"},
        {L"我方场攻", L"“友方场攻：X”，够斩杀敌方总部时标红"},
        {L"对方场攻", L"“敌方场攻：X”，够斩杀我方总部时标红"},
        {L"我方疲劳", L"“友方下一次疲劳伤害：X”，牌库空时强调"},
        {L"对方疲劳", L"“敌方下一次疲劳伤害：X”，牌库空时强调"},
        {L"起义", L"本局被消灭的波兰单位数；有起义或对方是波兰时出现"},
        {L"七十三联队 · 我方", L"会触发的亡计（含授予的）；手牌 / 牌库有它时出现"},
        {L"七十三联队 · 对方", L"对方打出它会触发的亡计；对方是日本时出现"},
        {L"上一个阵亡 · 我方", L"上一个被消灭的友方单位 / 陆军（荣誉称号、特殊增援、KV-85、伊尔-10）；有这些牌时出现"},
        {L"上一个阵亡 · 对方", L"对方上一个被消灭的单位 / 陆军；对方是苏联或打出过这些牌时出现"},
        {L"乌拉尔类卡牌", L"手里有乌拉尔工厂 / 红色旗帜 / 改装 / 同仇敌忾时出现：我方场上单位会随机变成哪些单位"},
        {L"坟场 · 我方", L"打出的指令 / 反制、阵亡、弃置、移出对局的牌（按费用、合并计数、标来源），生效中的持续效果"},
        {L"坟场 · 对方", L"对方的坟场：只列公开过的牌；对方仍在生效的持续效果"},
        {L"可能的反制", L"我方回合：对方手里可能有、剩余指挥点够触发的反制（含减费）；对方有反制国家时出现"},
        {L"隐蔽 · 对方", L"对方场上隐蔽中的单位：在哪条阵线第几个、已隐蔽几个回合；有隐蔽单位时出现"},
        {L"选牌提示", L"竞技场选牌时附在每张候选卡上方：“方案名：分数”，每个启用的方案一行；选总部时给国家评分"},
        {L"对手卡组", L"在“对手卡组”页指定当前对手后出现：那套卡组里本局还没出现过的牌，剩余张数是推测区间；可拖底边调高"},
        {L"卡牌详情窗", L"点击悬浮窗里的卡牌时弹出；关闭后不再弹出"},
    };
    const int cat = std::max(0, std::min(g_ov_cat, OV_CAT_COUNT - 1));
    // 左侧分类栏
    const float SW = 168, CH = 56;
    for (int c = 0; c < OV_CAT_COUNT; ++c) {
        Gdiplus::RectF r(in.X, in.Y + c * (CH + 6), SW, CH);
        const bool act = c == cat;
        int n = 0, on = 0;
        for (int id : kOvCats[c].ids) if (id >= 0) { ++n; on += g_ov[id].enabled ? 1 : 0; }
        if (act) {
            fill_round(gfx, r, 14, ui::ACCENT_SOFT);
            fill_round_grad(gfx, Gdiplus::RectF(r.X + 7, r.Y + 14, 3, CH - 28), 1.5f, ui::ACCENT2, ui::ACCENT);
        } else fill_round(gfx, r, 14, hovered(r) ? ui::SURFACE : with_alpha(ui::SURFACE, 0x60));
        text(gfx, kOvCats[c].name, Gdiplus::RectF(r.X + 18, r.Y + 7, SW - 24, 22), 13.5f, act ? ui::ACCENT_TXT : ui::HEAD, true);
        text(gfx, L"开启 " + std::to_wstring(on) + L" / " + std::to_wstring(n), Gdiplus::RectF(r.X + 18, r.Y + 30, SW - 24, 18),
             11, ui::SUB);
        if (!act) g_buttons.push_back({r, BTN_OVCAT0 + c});
    }
    // 右侧：当前分类的各窗（放不下时滚动：滚轮 / 拖右侧滚动条；滚出可视区的按钮不登记）
    const Gdiplus::RectF view(in.X + SW + 14, in.Y, in.Width - SW - 14, in.Height);
    Scroller list(gfx, PNL_OVERLAY, view, view);
    const float RX = view.X, RW = view.Width - SCROLLBAR_W - 4, RH = 54;
    float ry = list.y;
    const size_t btn0 = g_buttons.size();
    for (int i : kOvCats[cat].ids) {
        const OvWin& p = g_ov[i];
        Gdiplus::RectF r(RX, ry, RW, RH);
        ry += RH + 6;
        fill_round(gfx, r, 14, hovered(r) ? ui::SURFACE : with_alpha(ui::SURFACE, 0x80));
        stroke_round(gfx, r, 14, ui::HAIR);
        const bool mini = p.minimized && ov_minimizable(i) && i != OVP_DETAIL;
        std::wstring st = !p.enabled ? L"已关闭" : mini ? L"已最小化" : L"显示";
        Gdiplus::Color sc = !p.enabled ? ui::SMALL : mini ? ui::WAIT : ui::OK;
        float nw = text_width(gfx, items[i].name, 13.5f, true);
        text(gfx, items[i].name, Gdiplus::RectF(r.X + 16, r.Y + 6, nw + 4, 22), 13.5f, ui::HEAD, true);
        {
            Gdiplus::SolidBrush db(sc);
            gfx.FillEllipse(&db, r.X + 26 + nw, r.Y + 14, 6.f, 6.f);
            text(gfx, st, Gdiplus::RectF(r.X + 36 + nw, r.Y + 6, 120, 22), 11, sc, true);
        }
        // 右侧：开关；左边是“最小化 / 还原”与“复位位置”（详情窗随点击弹出，没有这两项）
        const float sx = r.X + r.Width - 66;
        float bx = sx - 12;
        draw_switch(gfx, Gdiplus::RectF(sx, r.Y + RH / 2 - 14, 52, 28), p.enabled, BTN_OVW0 + i);
        if (i != OVP_DETAIL && p.enabled) {
            if (ov_minimizable(i)) {
                bx -= 80;
                add_button(gfx, Gdiplus::RectF(bx, r.Y + RH / 2 - 15, 80, 30), p.minimized ? L"还原" : L"最小化",
                           BTN_OVMIN0 + i, false);
                bx -= 8;
            }
            bx -= 84;
            add_button(gfx, Gdiplus::RectF(bx, r.Y + RH / 2 - 15, 84, 30), L"复位位置", BTN_OVRESET0 + i, false);
        }
        text(gfx, items[i].desc, Gdiplus::RectF(r.X + 16, r.Y + 29, bx - r.X - 24, 20), 11, ui::SUB);
        if (i == OVP_DRAFT) {                    // 次级开关：启用哪些评分方案（每个一列），第一行是“跟随当前方案”
            const float SH = 40;
            const int on_n = (int)g_draft_sets.size();
            const int n = std::min(1 + (int)g_arena_sets.size(), BTN_AR_NAT0 - BTN_DRAFT_SET0);
            for (int k = 0; k < n; ++k) {
                DraftSetRef ref;
                std::wstring nm, sub;
                if (k == 0) { ref.current = true; nm = L"当前方案"; sub = L"跟随竞技场页正在用的方案：" + g_arena_set; }
                else {
                    const ArenaSet& a = g_arena_sets[(size_t)k - 1];
                    ref.name = a.name; ref.builtin = a.builtin;
                    nm = a.name;
                    sub = a.builtin ? L"内置方案" : L"我的方案";
                }
                auto pos = std::find(g_draft_sets.begin(), g_draft_sets.end(), ref);
                const bool on = pos != g_draft_sets.end();
                if (on) sub += L" · 第 " + std::to_wstring(pos - g_draft_sets.begin() + 1) + L" 行";
                else if (on_n >= DRAFT_SETS_MAX) sub += L" · 最多同时启用 " + std::to_wstring(DRAFT_SETS_MAX) + L" 个";
                Gdiplus::RectF q(RX + 28, ry, RW - 28, SH);
                ry += SH + 4;
                fill_round(gfx, q, 12, with_alpha(ui::SURFACE, 0x50));
                stroke_round(gfx, q, 12, ui::HAIR);
                text(gfx, nm, Gdiplus::RectF(q.X + 14, q.Y + 2, q.Width - 90, 20), 12.5f, p.enabled ? ui::HEAD : ui::SMALL, true);
                text(gfx, sub, Gdiplus::RectF(q.X + 14, q.Y + 20, q.Width - 90, 18), 10.5f, ui::SUB);
                draw_switch(gfx, Gdiplus::RectF(q.X + q.Width - 58, q.Y + SH / 2 - 12, 44, 24), on, BTN_DRAFT_SET0 + k);
            }
            ry += 2;
        }
        if (i == OVP_OPP) {                      // 次级开关：缩进的一行，牌库窗末尾是否列出牌库情报
            const float SH = 48;
            Gdiplus::RectF q(RX + 28, ry, RW - 28, SH);
            ry += SH + 6;
            fill_round(gfx, q, 12, with_alpha(ui::SURFACE, 0x50));
            stroke_round(gfx, q, 12, ui::HAIR);
            text(gfx, L"牌库情报", Gdiplus::RectF(q.X + 14, q.Y + 4, q.Width - 90, 20), 12.5f, p.enabled ? ui::HEAD : ui::SMALL, true);
            text(gfx, L"我方复制 / 开发对方卡组时看到的牌，列在对方牌库窗末尾",
                 Gdiplus::RectF(q.X + 14, q.Y + 25, q.Width - 90, 18), 10.5f, ui::SUB);
            draw_switch(gfx, Gdiplus::RectF(q.X + q.Width - 58, q.Y + SH / 2 - 12, 44, 24), g_opp_intel.load(), BTN_OPP_INTEL);
        }
        if (i == OVP_COUNTER) {                  // 次级开关：缩进的一行，标“实验性功能”
            const float SH = 48;
            Gdiplus::RectF q(RX + 28, ry, RW - 28, SH);
            ry += SH + 6;
            fill_round(gfx, q, 12, with_alpha(ui::SURFACE, 0x50));
            stroke_round(gfx, q, 12, ui::HAIR);
            const bool on = g_cm_exclude.load();
            const std::wstring nm = L"按本回合操作排除";
            const float qw = text_width(gfx, nm, 12.5f, true);
            text(gfx, nm, Gdiplus::RectF(q.X + 14, q.Y + 4, qw + 4, 20), 12.5f, p.enabled ? ui::HEAD : ui::SMALL, true);
            tag(gfx, L"实验性功能", q.X + 14 + qw + 8 + text_width(gfx, L"实验性功能", 9.5f, true) + 16, q.Y + 14, true, 9.5f);
            text(gfx, L"部署 / 攻击 / 使用指令等时机对方费用够却没触发的反制，本回合不再列出",
                 Gdiplus::RectF(q.X + 14, q.Y + 25, q.Width - 90, 18), 10.5f, ui::SUB);
            draw_switch(gfx, Gdiplus::RectF(q.X + q.Width - 58, q.Y + SH / 2 - 12, 44, 24), on, BTN_CM_EXCLUDE);
        }
    }
    if (!g_overlay_on) {
        text(gfx, L"总开关已关闭：以上设置会保留，打开总开关后生效", Gdiplus::RectF(RX + 4, ry, RW - 8, 22),
             11, ui::WAIT);
        ry += 26;
    }
    for (size_t b = btn0; b < g_buttons.size();) {
        Gdiplus::RectF c;
        if (Gdiplus::RectF::Intersect(c, g_buttons[b].rc, view)) { g_buttons[b].rc = c; ++b; }
        else g_buttons.erase(g_buttons.begin() + (std::ptrdiff_t)b);
    }
    list.y = ry;
    list.finish();
}
// 悬浮窗页的按钮：开关 / 最小化 / 复位（主窗口 UI 线程）
static bool overlay_page_button(int btn) {
    if (btn >= BTN_OVW0 && btn < BTN_OVW0 + OVP_COUNT) {
        OvWin& p = g_ov[btn - BTN_OVW0];
        p.enabled = !p.enabled;
        if (btn - BTN_OVW0 == OVP_DETAIL && !p.enabled) g_ov_detail.clear();
    } else if (btn >= BTN_OVMIN0 && btn < BTN_OVMIN0 + OVP_COUNT) {
        OvWin& p = g_ov[btn - BTN_OVMIN0];
        p.minimized = !p.minimized;
        p.toggled = GetTickCount();
        p.scroll = 0;
    } else if (btn >= BTN_OVRESET0 && btn < BTN_OVRESET0 + OVP_COUNT) {
        ov_reset(btn - BTN_OVRESET0);
        return true;
    } else if (btn == BTN_CM_EXCLUDE) {
        g_cm_exclude.store(!g_cm_exclude.load());
    } else if (btn == BTN_OPP_INTEL) {
        g_opp_intel.store(!g_opp_intel.load());
    } else if (btn >= BTN_DRAFT_SET0 && btn < BTN_AR_NAT0) {   // 选牌提示：启用 / 停用一个评分方案（启用的排在最后一列）
        const int k = btn - BTN_DRAFT_SET0;
        if (k > (int)g_arena_sets.size()) return false;
        DraftSetRef ref;
        if (k == 0) ref.current = true;
        else { ref.name = g_arena_sets[(size_t)k - 1].name; ref.builtin = g_arena_sets[(size_t)k - 1].builtin; }
        auto pos = std::find(g_draft_sets.begin(), g_draft_sets.end(), ref);
        if (pos != g_draft_sets.end()) g_draft_sets.erase(pos);
        else if ((int)g_draft_sets.size() < DRAFT_SETS_MAX) g_draft_sets.push_back(ref);
        else return true;                                        // 已到上限：不变
        arena_ini_save();
    } else if (btn >= BTN_OVCAT0 && btn < BTN_OVCAT0 + OV_CAT_COUNT) {
        g_ov_cat = btn - BTN_OVCAT0;           // 只切换右侧列表，不改悬浮窗
        g_scroll[PNL_OVERLAY].off = 0;
        return true;
    } else return false;
    ov_save();
    overlay_tick(true);
    return true;
}

static LRESULT CALLBACK overlay_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    const int id = ov_id_of(hwnd);
    if (id < 0) return DefWindowProcW(hwnd, msg, wp, lp);
    OvWin& p = g_ov[id];
    auto design = [](LPARAM l) { return Gdiplus::PointF(GET_X_LPARAM(l) / g_ov_k, GET_Y_LPARAM(l) / g_ov_k); };
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;                // 点击不激活：游戏保持前台与键盘焦点
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT c; GetCursorPos(&c); ScreenToClient(hwnd, &c);
            Gdiplus::PointF q(c.x / g_ov_k, c.y / g_ov_k);
            bool clickable = false;
            for (const auto& ck : p.clicks) if (ck.rc.Contains(q)) { clickable = true; break; }
            LPCWSTR cur = p.sbar.Contains(q) ? IDC_ARROW : p.grip.Contains(q) ? IDC_SIZENS : clickable ? IDC_HAND
                        : p.head.Contains(q) ? IDC_SIZEALL : IDC_ARROW;
            SetCursor(LoadCursorW(nullptr, cur));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN: {
        Gdiplus::PointF q = design(lp);
        if (p.sbar.Contains(q)) {             // 滚动条：抓住滑块拖动；点轨道 = 滑块中心跳到该处，接着可拖
            g_ov_sgrab = p.thumb.Contains(q) ? q.Y - p.thumb.Y : p.thumb.Height / 2;
            if (!p.thumb.Contains(q)) ov_scroll_to_thumb(p, q.Y - g_ov_sgrab);
            g_ov_sdrag = id;
            SetCapture(hwnd);
            ov_paint(id); ov_present(id);
            return 0;
        }
        bool resize = p.grip.Contains(q);
        if (resize || p.head.Contains(q)) {
            g_ov_drag = id;
            g_ov_resizing = resize;
            g_ov_grab = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            g_ov_down = g_ov_grab; ClientToScreen(hwnd, &g_ov_down);
            g_ov_h0 = p.rc.bottom - p.rc.top;
            g_ov_moved = false;
            SetCapture(hwnd);
        } else ov_click(id, q);              // 列表 / 详情窗：按下即点击
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g_ov_sdrag == id) {
            ov_scroll_to_thumb(p, design(lp).Y - g_ov_sgrab);
            ov_paint(id); ov_present(id);
            return 0;
        }
        if (g_ov_drag == id) {
            POINT s{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(hwnd, &s);
            if (!g_ov_moved && std::abs(s.x - g_ov_down.x) + std::abs(s.y - g_ov_down.y) < 4) return 0;
            if (!g_ov_moved && !g_ov_resizing) { p.dock = 0; p.tucked = false; }   // 拖离边缘：先取消贴边，松手时再判断
            g_ov_moved = true;
            if (g_ov_resizing) ov_resize_to(id, g_ov_h0 + (s.y - g_ov_down.y));
            else ov_drag_to(id, POINT{s.x - g_ov_grab.x, s.y - g_ov_grab.y});
            return 0;
        }
        break;
    case WM_LBUTTONUP:
        if (g_ov_sdrag == id) {
            g_ov_sdrag = -1;
            ReleaseCapture();
            ov_paint(id); ov_present(id);
            return 0;
        }
        if (g_ov_drag == id) {
            bool moved = g_ov_moved, resizing = g_ov_resizing;
            g_ov_drag = -1;
            ReleaseCapture();
            if (moved && !resizing) { ov_dock_snap(id); overlay_tick(false); }   // 拖到左 / 右边缘松手 = 贴边
            if (moved) ov_save();
            else if (!resizing) ov_click(id, design(lp));   // 标题区（手牌条整条）没有拖动 = 单击
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        g_ov_drag = -1;
        if (g_ov_sdrag == id) { g_ov_sdrag = -1; ov_paint(id); ov_present(id); }
        break;
    case WM_LBUTTONDBLCLK: {
        if (GetTickCount() - p.toggled < 600) return 0;   // 刚最小化 / 还原：第二下不再切换，也不复位位置
        Gdiplus::PointF q = design(lp);
        for (const auto& ck : p.clicks)              // 双击卡牌：第一下已打开详情，第二下忽略（不复位窗口、不关掉）；
            if (ck.rc.Contains(q)) { if (ck.btn != OVB_NONE) ov_click(id, q); return 0; }   // 详情窗按钮照常响应
        if (p.head.Contains(q)) { ov_reset(id); return 0; }
        break;
    }
    case WM_MOUSEWHEEL:
        if (id != OVP_HAND && !p.tucked && p.content > p.view) {   // 牌库窗 / 详情窗（收起的细条不滚动）
            p.scroll -= GET_WHEEL_DELTA_WPARAM(wp) / (float)WHEEL_DELTA * 48;
            p.scroll = std::max(0.f, std::min(p.scroll, p.content - p.view));
            ov_paint(id);
            ov_present(id);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void overlay_create(HINSTANCE inst) {
    WNDCLASSW wc{};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = overlay_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"KardsOverlayWindow";
    RegisterClassW(&wc);
    const wchar_t* names[OVP_COUNT] = {L"KARDS 记牌器 · 对方手牌", L"KARDS 记牌器 · 我方牌库", L"KARDS 记牌器 · 对方牌库",
                                       L"KARDS 记牌器 · 炸槽计数", L"KARDS 记牌器 · 我方场攻", L"KARDS 记牌器 · 对方场攻",
                                       L"KARDS 记牌器 · 我方疲劳", L"KARDS 记牌器 · 对方疲劳", L"KARDS 记牌器 · 起义",
                                       L"KARDS 记牌器 · 七十三联队（我方）", L"KARDS 记牌器 · 七十三联队（对方）",
                                       L"KARDS 记牌器 · 上一个阵亡（我方）", L"KARDS 记牌器 · 上一个阵亡（对方）",
                                       L"KARDS 记牌器 · 乌拉尔类卡牌", L"KARDS 记牌器 · 坟场（我方）", L"KARDS 记牌器 · 坟场（对方）",
                                       L"KARDS 记牌器 · 可能的反制", L"KARDS 记牌器 · 选牌提示", L"KARDS 记牌器 · 卡牌详情"};
    for (int i = 0; i < OVP_COUNT; ++i)
        g_ov[i].hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
                                       wc.lpszClassName, names[i], WS_POPUP, 0, 0, 1, 1,
                                       nullptr, nullptr, inst, nullptr);
    g_ov[OVP_SLOTS].enabled = false;           // 炸槽计数只在炸槽对局有用：默认关闭，在“悬浮窗”页打开
    ov_load();
}
static void overlay_destroy() {
    for (auto& p : g_ov)
        if (p.hwnd) { DestroyWindow(p.hwnd); p.hwnd = nullptr; p.shown = false; }
}

static void overlay_toggle(HWND main) {
    g_overlay_on = !g_overlay_on;
    overlay_tick(true);
    InvalidateRect(main, nullptr, FALSE);
}

