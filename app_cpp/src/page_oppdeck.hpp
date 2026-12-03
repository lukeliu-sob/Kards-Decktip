// app_cpp/src/page_oppdeck.hpp — 主窗口“对手卡组”页（B-089）
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
//
// 左：存下来的对手卡组（名称、国家、张数、是否当前对手）；右上：粘贴卡组代码添加（可顺手设为当前对手）；
// 右下：选中的那套卡的牌、设为 / 取消当前对手、复制代码、删除。当前对手在对局里由悬浮窗 OVP_OPPDECK 提示，对局结束后自动清除。仅 UI 线程
#pragma once

// ---- 主窗口“对手卡组”页（B-089）
static int g_od_sel = 0;                    // 选中的卡组 id
static int g_od_edit = 0;                   // 正在输入的框：0 无 / BTN_OD_NAME / BTN_OD_CODE
static std::wstring g_od_name, g_od_code;   // 两个输入框的内容（点进框时带进 ArEdit 风格的编辑状态）
static std::wstring g_od_err;               // 添加失败的原因（成功后清空）
static int g_od_msg_btn = 0;                // 刚点过的按钮：按钮上显示结果 2 秒
static bool g_od_msg_ok = false;
static ULONGLONG g_od_msg_at = 0;
static ULONGLONG g_od_del_at = 0;           // 第一次点“删除”的时刻（3 秒内再点才删）

static std::wstring oppdeck_default_name(const OppDeck& d) {
    int n = 0; for (const auto& [c, k] : d.cards) n += k;
    return hist_factions(d.main, d.ally) + L" · " + std::to_wstring(n) + L" 张";
}
static std::wstring oppdeck_title(const OppDeck& d) { return d.name.empty() ? oppdeck_default_name(d) : widen(d.name); }
static std::vector<HistCard> oppdeck_cards(const OppDeck& d) {     // 按费用、卡名
    std::vector<HistCard> v;
    for (const auto& [c, k] : d.cards) v.push_back({c, k});
    std::sort(v.begin(), v.end(), [](const HistCard& a, const HistCard& b) {
        const CardDetail* da = detail_of(a.name); const CardDetail* db = detail_of(b.name);
        const int ca = da ? da->cost : 99, cb = db ? db->cost : 99;
        return ca != cb ? ca < cb : zh_of(a.name) < zh_of(b.name);
    });
    return v;
}
static const OppDeck* oppdeck_find(const std::vector<OppDeck>& all, int id) {
    for (const auto& d : all) if (d.id == id) return &d;
    return nullptr;
}
// 进入这一页：读卡组文件（演示 / 自检只标记为已读）
static void oppdeck_page_open() {
    if (g_oppdeck_persist) { oppdeck_load(); return; }
    std::lock_guard<std::mutex> lk(g_opp.mtx);
    g_opp.loaded = true;
}
static void oppdeck_end_edit() {
    g_od_edit = 0; g_od_name.clear(); g_od_code.clear(); g_od_err.clear();
}
// 输入：可打印字符进输入框，Ctrl+V 粘贴（只取第一行）。返回 true = 已处理
static bool oppdeck_char(wchar_t ch) {
    if (g_page != PAGE_OPPDECK || !g_od_edit) return false;
    std::wstring& b = g_od_edit == BTN_OD_CODE ? g_od_code : g_od_name;
    const size_t cap = g_od_edit == BTN_OD_CODE ? 512u : 32u;
    auto put = [&](wchar_t c) { if (c >= 32 && c != 0x7F && b.size() < cap) b += c; };
    if (ch == 8) { if (!b.empty()) b.pop_back(); }
    else if (ch == 0x16) {
        if (OpenClipboard(g_hwnd)) {
            if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
                if (const wchar_t* t = (const wchar_t*)GlobalLock(h)) {
                    for (const wchar_t* q = t; *q && *q != L'\r' && *q != L'\n'; ++q) put(*q);
                    GlobalUnlock(h);
                }
            }
            CloseClipboard();
        }
    } else put(ch);
    g_od_err.clear();
    return true;
}
// 添加。use = 同时设为当前对手
static void oppdeck_add_from_fields(HWND hwnd, bool use) {
    const std::string code = trim(narrow(g_od_code));
    const int id = oppdeck_add(narrow(g_od_name), code, g_od_err);
    g_od_msg_btn = use ? BTN_OD_USE_ADD : BTN_OD_ADD; g_od_msg_at = GetTickCount64();
    if (!id) { g_od_msg_ok = false; return; }
    g_od_msg_ok = true;
    oppdeck_end_edit();
    g_od_sel = id;
    if (use) oppdeck_set_active(id); else oppdeck_save();
    InvalidateRect(hwnd, nullptr, FALSE);
}
// 按钮。返回 true = 对手卡组页的按钮
static bool oppdeck_page_button(HWND hwnd, int btn) {
    if (btn == BTN_OD_NAME || btn == BTN_OD_CODE) { if (g_od_edit != btn) { g_od_edit = btn; g_od_err.clear(); } return true; }
    if (btn == BTN_OD_ADD || btn == BTN_OD_USE_ADD) { if (!g_od_edit) return true; oppdeck_add_from_fields(hwnd, btn == BTN_OD_USE_ADD); return true; }
    if (btn >= BTN_OD_ROW0 && btn < BTN_OD_ROW0 + 100000) { g_od_sel = btn - BTN_OD_ROW0; oppdeck_end_edit(); return true; }
    const std::vector<OppDeck> all = oppdeck_all();
    const OppDeck* sel = oppdeck_find(all, g_od_sel);
    if (btn == BTN_OD_USE) {
        if (!sel) return true;
        oppdeck_set_active(oppdeck_active_id() == sel->id ? 0 : sel->id);
        return true;
    }
    if (btn == BTN_OD_COPY) {
        g_od_msg_btn = btn; g_od_msg_at = GetTickCount64();
        g_od_msg_ok = sel && copy_to_clipboard(hwnd, widen(sel->code));
        return true;
    }
    if (btn == BTN_OD_DEL) {
        if (!sel) return true;
        const ULONGLONG now = GetTickCount64();
        if (!g_od_del_at || now - g_od_del_at > 3000) { g_od_del_at = now; return true; }   // 第一次点：要求再点一次确认
        g_od_del_at = 0;
        const int id = sel->id;
        oppdeck_remove(id);
        g_od_sel = 0;
        return true;
    }
    return false;
}
// 按键：Enter = 添加并设为当前对手，Esc = 放弃输入。返回 true = 已处理
static bool oppdeck_key(WPARAM vk) {
    if (g_page != PAGE_OPPDECK || !g_od_edit || !g_detail.empty()) return false;
    if (vk == VK_ESCAPE) { oppdeck_end_edit(); return true; }
    if (vk == VK_RETURN) { oppdeck_page_button(g_hwnd, BTN_OD_USE_ADD); return true; }
    return false;
}
// 输入框
static void od_field(Gdiplus::Graphics& g, Gdiplus::RectF r, const std::wstring& val, const std::wstring& placeholder, int id) {
    const bool ed = g_od_edit == id;
    const bool h = hovered(r);
    fill_round(g, r, 8, ed ? ui::BG_BOT : h ? ui::ROW_HOT : ui::ROW);
    stroke_round(g, r, 8, ed ? ui::ACCENT : h ? with_alpha(ui::ACCENT, 0x55) : ui::CARD_EDGE, ed ? 1.4f : 1);
    Gdiplus::RectF tr(r.X + 10, r.Y, r.Width - 20, r.Height);
    if (val.empty() && !ed) text(g, placeholder, tr, 12, ui::SMALL);
    else if (val.empty()) text(g, placeholder, tr, 12, with_alpha(ui::SMALL, 0x90));
    else text(g, val, tr, 12.5f, ui::NAME, ed, ed ? 0 : 2);
    if (ed) {   // 光标（不闪烁）
        float cx = tr.X + (val.empty() ? 0 : text_width(g, val + L"|", 12.5f, true) - text_width(g, L"|", 12.5f, true)) + 1;
        Gdiplus::Pen pen(ui::ACCENT2, 1.4f);
        g.DrawLine(&pen, cx, r.Y + 8, cx, r.Y + r.Height - 8);
    }
    g_buttons.push_back({r, id});
}
static void draw_oppdeck_page(Gdiplus::Graphics& gfx, Gdiplus::RectF rList, Gdiplus::RectF rAdd, Gdiplus::RectF rDeck) {
    oppdeck_page_open();
    const std::vector<OppDeck> all = oppdeck_all();
    const int active = oppdeck_active_id();
    if (!oppdeck_find(all, g_od_sel)) g_od_sel = all.empty() ? 0 : all.back().id;
    const OppDeck* sel = oppdeck_find(all, g_od_sel);
    // ---- 左：卡组列表
    {
        Gdiplus::RectF in = panel(gfx, rList, L"对手卡组", all.empty() ? L"" : std::to_wstring(all.size()) + L" 套");
        Gdiplus::RectF view(in.X, in.Y, in.Width, in.Y + in.Height - in.Y);
        Scroller sc(gfx, PNL_OD_LIST, rList, view);
        if (all.empty())
            sc.note(L"还没有对手卡组。把对手的卡组代码粘贴到右边添加；开赛前指定一套为当前对手，对局里就会提示那套卡组还有哪些牌没出现。", 64);
        const float RH = 54;
        for (size_t k = 0; k < all.size(); ++k) {
            const OppDeck& d = all[k];
            Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
            sc.y += RH + 6;
            if (!sc.visible(r)) continue;
            const bool is_sel = d.id == g_od_sel, hot = sc.hot(r), cur = d.id == active;
            fill_round(gfx, r, 10, is_sel || hot ? ui::ROW_HOT : ui::ROW);
            stroke_round(gfx, r, 10, is_sel ? ui::ACCENT : hot ? with_alpha(ui::ACCENT, 0x40) : ui::HAIR, is_sel ? 1.4f : 1.f);
            text(gfx, oppdeck_title(d), Gdiplus::RectF(r.X + 14, r.Y + 7, r.Width - 28, 22), 13, ui::NAME, true);
            int n = 0; for (const auto& [c, k2] : d.cards) n += k2;
            std::wstring l2 = hist_factions(d.main, d.ally) + L" · " + std::to_wstring(n) + L" 张";
            if (d.unknown > 0) l2 += L" · " + std::to_wstring(d.unknown) + L" 张认不出";
            text(gfx, l2, Gdiplus::RectF(r.X + 14, r.Y + 30, r.Width - 28 - (cur ? 84 : 0), 18), 11, ui::SMALL);
            if (cur) text(gfx, L"当前对手", Gdiplus::RectF(r.X + r.Width - 92, r.Y + 28, 80, 20), 11, ui::ACCENT_TXT, true, 2);
            g_buttons.push_back({r, BTN_OD_ROW0 + d.id});
            ar_clip_last_button(view);
        }
        sc.finish();
    }
    // ---- 右上：添加
    {
        Gdiplus::RectF in = panel(gfx, rAdd, L"添加对手卡组", g_od_edit ? L"Enter = 添加并设为当前对手 · Esc = 取消" : L"");
        const float lw = std::min(200.f, in.Width * 0.3f);
        text(gfx, L"名称（可不填）", Gdiplus::RectF(in.X + 2, in.Y, lw, 18), 11, ui::SUB, true);
        text(gfx, L"卡组代码（游戏里“复制卡组”后在这里 Ctrl+V 粘贴）", Gdiplus::RectF(in.X + lw + 10, in.Y, in.Width - lw - 10, 18), 11, ui::SUB, true);
        od_field(gfx, Gdiplus::RectF(in.X, in.Y + 22, lw, 32), g_od_name, L"例如：八强赛 · 对手 A", BTN_OD_NAME);
        od_field(gfx, Gdiplus::RectF(in.X + lw + 10, in.Y + 22, in.Width - lw - 10, 32), g_od_code, L"%%43|…", BTN_OD_CODE);
        float y = in.Y + 64;
        if (!g_od_err.empty()) { text(gfx, g_od_err, Gdiplus::RectF(in.X + 2, y, in.Width - 4, 18), 11, ui::ERR); y += 20; }
        else if (!g_od_edit) {
            text(gfx, L"指定当前对手后，对局里多一个“对手卡组”悬浮窗：列出这套卡组里还没出现的牌和推测的剩余张数；对局结束后自动取消。",
                 Gdiplus::RectF(in.X + 2, y, in.Width - 4, 36), 11, ui::SMALL, false, 0, true);
            y += 22;
        }
        {
            const bool recent = g_od_msg_btn == BTN_OD_ADD && GetTickCount64() - g_od_msg_at < 2000;
            add_button(gfx, Gdiplus::RectF(in.X, y + 6, 96, 30), !recent ? L"添加" : g_od_msg_ok ? L"已添加" : L"没添加", BTN_OD_ADD, recent && g_od_msg_ok);
        }
        {
            const bool recent = g_od_msg_btn == BTN_OD_USE_ADD && GetTickCount64() - g_od_msg_at < 2000;
            add_button(gfx, Gdiplus::RectF(in.X + 104, y + 6, 190, 30), !recent ? L"添加并设为当前对手" : g_od_msg_ok ? L"已设为当前对手" : L"没添加",
                       BTN_OD_USE_ADD, recent && g_od_msg_ok || (g_od_edit && !recent));
        }
    }
    // ---- 右下：选中的卡组
    {
        const std::vector<HistCard> cards = sel ? oppdeck_cards(*sel) : std::vector<HistCard>();
        int n = 0; for (const auto& c : cards) n += c.count;
        const bool cur = sel && sel->id == active;
        Gdiplus::RectF in = panel(gfx, rDeck, sel ? oppdeck_title(*sel) : L"卡组", sel ? hist_factions(sel->main, sel->ally) + L" · " + std::to_wstring(n) + L" 张" : L"");
        if (!sel) {
            text(gfx, L"从左侧选一套对手卡组", Gdiplus::RectF(in.X + 4, in.Y, in.Width - 8, 22), 11, ui::SMALL);
            return;
        }
        float bx = in.X;
        {
            add_button(gfx, Gdiplus::RectF(bx, in.Y - 4, cur ? 124.f : 116.f, 30), cur ? L"取消当前对手" : L"设为当前对手", BTN_OD_USE, cur);
            bx += cur ? 132.f : 124.f;
        }
        {
            const bool recent = g_od_msg_btn == BTN_OD_COPY && GetTickCount64() - g_od_msg_at < 2000;
            add_button(gfx, Gdiplus::RectF(bx, in.Y - 4, 84, 30), !recent ? L"复制代码" : g_od_msg_ok ? L"已复制" : L"复制失败", BTN_OD_COPY, recent && g_od_msg_ok);
            bx += 92;
        }
        {
            const bool confirm = g_od_del_at && GetTickCount64() - g_od_del_at < 3000;
            add_button(gfx, Gdiplus::RectF(bx, in.Y - 4, confirm ? 96.f : 64.f, 30), confirm ? L"再点一次删除" : L"删除", BTN_OD_DEL, confirm);
        }
        Gdiplus::RectF view(in.X, in.Y + 34, in.Width, in.Y + in.Height - in.Y - 34);
        Scroller sc(gfx, PNL_OD_DECK, rDeck, view);
        std::wstring sub = cur ? L"对局中显示“对手卡组”悬浮窗，对局结束后自动取消" : L"还没指定为当前对手";
        if (sel->unknown > 0) sub += L" · 代码里有 " + std::to_wstring(sel->unknown) + L" 张认不出的牌，没有列出来";
        std::vector<HistCard> shown = cards;
        sc.y = hist_deck_col(gfx, sc, sc.x(), sc.y, sc.w(), L"", std::to_wstring(n) + L" 张", sub, shown, L"", 0, &view);
        sc.finish();
    }
}
