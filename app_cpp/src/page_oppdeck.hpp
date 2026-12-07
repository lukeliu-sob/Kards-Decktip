// app_cpp/src/page_oppdeck.hpp — 主窗口“对手卡组”页（B-089 / B-090）
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
//
// 左：存下来的对手卡组（名称、国家、张数、变种数、备选勾选、对局后保留备选开关、清空备选）；
// 右上：粘贴卡组代码添加为新卡组（可顺手加入备选）或添加为当前卡组的新变种；
// 右下：选中的那套卡组的变种切换、牌表、加入 / 移出备选、复制代码、删除变种 / 删除卡组。
// 对局中按公开信息筛选备选，只剩唯一候选时由悬浮窗 OVP_OPPDECK 提示。仅 UI 线程
#pragma once

// ---- 主窗口“对手卡组”页（B-089）
static int g_od_sel = 0;                    // 选中的卡组 id
static int g_od_var = 0;                    // 当前查看的变种下标（0 起）
static int g_od_edit = 0;                   // 正在输入的框：0 无 / BTN_OD_NAME / BTN_OD_CODE
static std::wstring g_od_name, g_od_code;   // 两个输入框的内容（点进框时带进 ArEdit 风格的编辑状态）
static std::wstring g_od_err;               // 添加失败的原因（成功后清空）
static int g_od_msg_btn = 0;                // 刚点过的按钮：按钮上显示结果 2 秒
static bool g_od_msg_ok = false;
static ULONGLONG g_od_msg_at = 0;
static ULONGLONG g_od_del_at = 0;           // 第一次点“删除卡组”的时刻（3 秒内再点才删）
static ULONGLONG g_od_vdel_at = 0;          // 第一次点“删变种”的时刻（3 秒内再点才删）

static std::wstring oppdeck_default_name(const OppDeck& d) {
    const int n = d.variants.empty() ? 0 : oppdeck_variant_total(d.variants[0]);
    return hist_factions(d.main, d.ally) + L" · " + std::to_wstring(n) + L" 张";
}
static std::wstring oppdeck_title(const OppDeck& d) { return d.name.empty() ? oppdeck_default_name(d) : widen(d.name); }
static std::wstring oppdeck_variant_label(const OppVariant& v, int idx) {
    return v.label.empty() ? L"变种 " + std::to_wstring(idx + 1) : widen(v.label);
}
static std::vector<HistCard> oppdeck_cards(const OppVariant& var) {     // 按费用、卡名
    std::vector<HistCard> v;
    for (const auto& [c, k] : var.cards) v.push_back({c, k});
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
    oppdeck_load();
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
// 添加新卡组。use = 同时加入备选
static void oppdeck_add_from_fields(HWND hwnd, bool use) {
    const std::string code = trim(narrow(g_od_code));
    const int id = oppdeck_add(narrow(g_od_name), code, g_od_err);
    g_od_msg_btn = use ? BTN_OD_USE_ADD : BTN_OD_ADD; g_od_msg_at = GetTickCount64();
    if (!id) { g_od_msg_ok = false; return; }
    g_od_msg_ok = true;
    oppdeck_end_edit();
    g_od_sel = id; g_od_var = 0;
    if (use) oppdeck_add_active(id); else oppdeck_save();
    InvalidateRect(hwnd, nullptr, FALSE);
}
// 添加为当前选中卡组的新变种
static void oppdeck_add_variant_from_fields(HWND hwnd) {
    const std::string code = trim(narrow(g_od_code));
    const int vi = oppdeck_add_variant(g_od_sel, narrow(g_od_name), code, g_od_err);
    g_od_msg_btn = BTN_OD_ADD_VAR; g_od_msg_at = GetTickCount64();
    if (vi < 0) { g_od_msg_ok = false; return; }
    g_od_msg_ok = true;
    oppdeck_end_edit();
    g_od_var = vi;
    oppdeck_save();
    InvalidateRect(hwnd, nullptr, FALSE);
}
// 按钮。返回 true = 对手卡组页的按钮
static bool oppdeck_page_button(HWND hwnd, int btn) {
    if (btn == BTN_OD_NAME || btn == BTN_OD_CODE) { if (g_od_edit != btn) { g_od_edit = btn; g_od_err.clear(); } return true; }
    if (btn == BTN_OD_ADD || btn == BTN_OD_USE_ADD) {
        if (!g_od_edit && g_od_code.empty()) return true;
        oppdeck_add_from_fields(hwnd, btn == BTN_OD_USE_ADD);
        return true;
    }
    if (btn == BTN_OD_ADD_VAR) {
        if (!g_od_edit && g_od_code.empty()) return true;
        oppdeck_add_variant_from_fields(hwnd);
        return true;
    }
    if (btn == BTN_OD_KEEP) { oppdeck_set_keep(!oppdeck_keep()); return true; }
    if (btn == BTN_OD_CLEAR) { oppdeck_clear_actives(); return true; }
    if (btn >= BTN_OD_TOGGLE0 && btn < BTN_OD_TOGGLE0 + 100000) {
        oppdeck_toggle_active(btn - BTN_OD_TOGGLE0);
        return true;
    }
    if (btn >= BTN_OD_ROW0 && btn < BTN_OD_ROW0 + 100000) {
        const int nid = btn - BTN_OD_ROW0;
        if (nid != g_od_sel) { g_od_sel = nid; g_od_var = 0; g_od_del_at = 0; g_od_vdel_at = 0; }
        oppdeck_end_edit();
        return true;
    }
    const std::vector<OppDeck> all = oppdeck_all();
    const OppDeck* sel = oppdeck_find(all, g_od_sel);
    if (btn >= BTN_OD_VAR0 && btn < BTN_OD_VAR0 + 64) {
        if (sel) {
            const int idx = btn - BTN_OD_VAR0;
            if (idx >= 0 && idx < (int)sel->variants.size()) { g_od_var = idx; g_od_vdel_at = 0; }
        }
        return true;
    }
    if (btn == BTN_OD_USE) {
        if (!sel) return true;
        oppdeck_toggle_active(sel->id);
        return true;
    }
    if (btn == BTN_OD_COPY) {
        g_od_msg_btn = btn; g_od_msg_at = GetTickCount64();
        const int vi = (sel && g_od_var >= 0 && g_od_var < (int)sel->variants.size()) ? g_od_var : 0;
        g_od_msg_ok = sel && !sel->variants.empty() && copy_to_clipboard(hwnd, widen(sel->variants[vi].code));
        return true;
    }
    if (btn == BTN_OD_VAR_DEL) {
        if (!sel || sel->variants.size() <= 1) return true;
        const ULONGLONG now = GetTickCount64();
        if (!g_od_vdel_at || now - g_od_vdel_at > 3000) { g_od_vdel_at = now; return true; }
        g_od_vdel_at = 0;
        const int vi = (g_od_var >= 0 && g_od_var < (int)sel->variants.size()) ? g_od_var : 0;
        if (oppdeck_remove_variant(sel->id, vi) && g_od_var > 0) --g_od_var;
        return true;
    }
    if (btn == BTN_OD_DEL) {
        if (!sel) return true;
        const ULONGLONG now = GetTickCount64();
        if (!g_od_del_at || now - g_od_del_at > 3000) { g_od_del_at = now; return true; }   // 第一次点：要求再点一次确认
        g_od_del_at = 0; g_od_vdel_at = 0;
        const int id = sel->id;
        oppdeck_remove(id);
        g_od_sel = 0; g_od_var = 0;
        return true;
    }
    return false;
}
// 按键：Enter = 添加并加入备选，Esc = 放弃输入。返回 true = 已处理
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
    const std::set<int> actives = oppdeck_active_ids();
    const bool keep = oppdeck_keep();
    if (!oppdeck_find(all, g_od_sel)) { g_od_sel = all.empty() ? 0 : all.back().id; g_od_var = 0; }
    const OppDeck* sel = oppdeck_find(all, g_od_sel);
    if (sel && (g_od_var < 0 || g_od_var >= (int)sel->variants.size())) g_od_var = 0;

    // 当前对局匹配状态（用于在页面里提示为什么悬浮窗已弹出或仍在等待确认）
    OppImportInfo live_od;
    bool in_match = false;
    {
        std::lock_guard<std::mutex> lk(g_app.mtx);
        in_match = g_app.view.in_match;
        if (in_match) live_od = opp_import_info(g_app.view, g_app.tracker);
    }

    // ---- 左：卡组列表
    {
        std::wstring lsub;
        if (!all.empty()) {
            lsub = std::to_wstring(all.size()) + L" 套";
            if (!actives.empty()) lsub += L" · 备选 " + std::to_wstring(actives.size()) + L" 套";
        }
        Gdiplus::RectF in = panel(gfx, rList, L"对手卡组", lsub);
        float top_y = in.Y;
        if (!all.empty()) {
            add_button(gfx, Gdiplus::RectF(in.X, top_y - 4, 128, 28), keep ? L"对局后保留：开" : L"对局后保留：关", BTN_OD_KEEP, keep);
            if (!actives.empty())
                add_button(gfx, Gdiplus::RectF(in.X + 136, top_y - 4, 80, 28), L"清空备选", BTN_OD_CLEAR, false);
            top_y += 32;
        }
        Gdiplus::RectF view(in.X, top_y, in.Width, std::max(0.f, in.Y + in.Height - top_y));
        Scroller sc(gfx, PNL_OD_LIST, rList, view);
        if (all.empty())
            sc.note(L"还没有对手卡组。把对手的卡组代码粘贴到右边添加；可勾选多套作为备选，对局里根据对方国家与出牌确定唯一候选后自动提示。", 64);
        const float RH = 54;
        for (size_t k = 0; k < all.size(); ++k) {
            const OppDeck& d = all[k];
            Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
            sc.y += RH + 6;
            if (!sc.visible(r)) continue;
            const bool is_sel = d.id == g_od_sel, hot = sc.hot(r), cur = actives.count(d.id) > 0;
            fill_round(gfx, r, 10, is_sel || hot ? ui::ROW_HOT : ui::ROW);
            stroke_round(gfx, r, 10, is_sel ? ui::ACCENT : hot ? with_alpha(ui::ACCENT, 0x40) : ui::HAIR, is_sel ? 1.4f : 1.f);
            Gdiplus::RectF tb(r.X + r.Width - 74, r.Y + 13, 62, 28);
            text(gfx, oppdeck_title(d), Gdiplus::RectF(r.X + 14, r.Y + 7, r.Width - 96, 22), 13, ui::NAME, true);
            const int n = d.variants.empty() ? 0 : oppdeck_variant_total(d.variants[0]);
            std::wstring l2 = hist_factions(d.main, d.ally) + L" · " + std::to_wstring(n) + L" 张";
            if (d.variants.size() > 1) l2 += L" · " + std::to_wstring(d.variants.size()) + L" 个变种";
            else if (!d.variants.empty() && d.variants[0].unknown > 0) l2 += L" · " + std::to_wstring(d.variants[0].unknown) + L" 张认不出";
            text(gfx, l2, Gdiplus::RectF(r.X + 14, r.Y + 30, r.Width - 96, 18), 11, ui::SMALL);
            // button_at 按正序命中：先注册小按钮，再注册整行
            add_button(gfx, tb, cur ? L"备选中" : L"备选", BTN_OD_TOGGLE0 + d.id, cur);
            ar_clip_last_button(view);
            g_buttons.push_back({r, BTN_OD_ROW0 + d.id});
            ar_clip_last_button(view);
        }
        sc.finish();
    }
    // ---- 右上：添加
    {
        Gdiplus::RectF in = panel(gfx, rAdd, L"添加对手卡组", g_od_edit ? L"Enter = 添加并加入备选 · Esc = 取消" : L"");
        const float lw = std::min(200.f, in.Width * 0.3f);
        text(gfx, L"名称 / 变种名（可不填）", Gdiplus::RectF(in.X + 2, in.Y, lw, 18), 11, ui::SUB, true);
        text(gfx, L"卡组代码（游戏里“复制卡组”后在这里 Ctrl+V 粘贴）", Gdiplus::RectF(in.X + lw + 10, in.Y, in.Width - lw - 10, 18), 11, ui::SUB, true);
        od_field(gfx, Gdiplus::RectF(in.X, in.Y + 22, lw, 32), g_od_name, L"例如：德苏快攻 / 带虎式", BTN_OD_NAME);
        od_field(gfx, Gdiplus::RectF(in.X + lw + 10, in.Y + 22, in.Width - lw - 10, 32), g_od_code, L"%%14|…", BTN_OD_CODE);
        float y = in.Y + 64;
        if (!g_od_err.empty()) { text(gfx, g_od_err, Gdiplus::RectF(in.X + 2, y, in.Width - 4, 18), 11, ui::ERR); y += 20; }
        else if (!g_od_edit) {
            text(gfx, L"可勾选多套备选卡组；对局中对手主国、盟国与已出牌只剩唯一候选时自动显示悬浮窗。也可为当前卡组添加多个变种。",
                 Gdiplus::RectF(in.X + 2, y, in.Width - 4, 36), 11, ui::SMALL, false, 0, true);
            y += 32;
        }
        float bx = in.X;
        {
            const bool recent = g_od_msg_btn == BTN_OD_ADD && GetTickCount64() - g_od_msg_at < 2000;
            add_button(gfx, Gdiplus::RectF(bx, y + 6, 86, 30), !recent ? L"添加" : g_od_msg_ok ? L"已添加" : L"没添加", BTN_OD_ADD, recent && g_od_msg_ok);
            bx += 94;
        }
        {
            const bool recent = g_od_msg_btn == BTN_OD_USE_ADD && GetTickCount64() - g_od_msg_at < 2000;
            add_button(gfx, Gdiplus::RectF(bx, y + 6, 152, 30), !recent ? L"添加并加入备选" : g_od_msg_ok ? L"已加入备选" : L"没添加",
                       BTN_OD_USE_ADD, recent && g_od_msg_ok || (g_od_edit && !recent));
            bx += 160;
        }
        if (sel) {
            const bool recent = g_od_msg_btn == BTN_OD_ADD_VAR && GetTickCount64() - g_od_msg_at < 2000;
            add_button(gfx, Gdiplus::RectF(bx, y + 6, 136, 30), !recent ? L"添加为当前变种" : g_od_msg_ok ? L"已加变种" : L"未添加",
                       BTN_OD_ADD_VAR, recent && g_od_msg_ok);
        }
    }
    // ---- 右下：选中的卡组
    {
        const OppVariant* var = (sel && !sel->variants.empty()) ? &sel->variants[g_od_var] : nullptr;
        const std::vector<HistCard> cards = var ? oppdeck_cards(*var) : std::vector<HistCard>();
        int n = 0; for (const auto& c : cards) n += c.count;
        const bool cur = sel && actives.count(sel->id) > 0;
        std::wstring dsub;
        if (sel) {
            dsub = hist_factions(sel->main, sel->ally) + L" · " + std::to_wstring(n) + L" 张";
            if (sel->variants.size() > 1) dsub += L" · " + std::to_wstring(sel->variants.size()) + L" 个变种";
        }
        Gdiplus::RectF in = panel(gfx, rDeck, sel ? oppdeck_title(*sel) : L"卡组", dsub);
        if (!sel || !var) {
            text(gfx, L"从左侧选一套对手卡组", Gdiplus::RectF(in.X + 4, in.Y, in.Width - 8, 22), 11, ui::SMALL);
            return;
        }
        float bx = in.X;
        {
            add_button(gfx, Gdiplus::RectF(bx, in.Y - 4, cur ? 104.f : 104.f, 30), cur ? L"移出备选" : L"加入备选", BTN_OD_USE, cur);
            bx += 112.f;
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
        float top_y = in.Y + 34;
        // 多变种时显示变种切换条与“删变种”按钮
        if (sel->variants.size() > 1) {
            float vx = in.X;
            const float max_x = in.X + in.Width - 96;
            for (size_t k = 0; k < sel->variants.size() && k < 64; ++k) {
                const std::wstring vl = oppdeck_variant_label(sel->variants[k], (int)k);
                const float vw = std::min(130.f, std::max(64.f, text_width(gfx, vl, 11.5f, true) + 22.f));
                if (vx + vw > max_x && vx > in.X) { vx = in.X; top_y += 30; }
                add_button(gfx, Gdiplus::RectF(vx, top_y, vw, 26), vl, BTN_OD_VAR0 + (int)k, (int)k == g_od_var);
                vx += vw + 6;
            }
            const bool vconf = g_od_vdel_at && GetTickCount64() - g_od_vdel_at < 3000;
            const float dw = vconf ? 96.f : 68.f;
            add_button(gfx, Gdiplus::RectF(in.X + in.Width - dw, top_y, dw, 26), vconf ? L"确认删变种" : L"删变种", BTN_OD_VAR_DEL, vconf);
            top_y += 34;
        }
        Gdiplus::RectF view(in.X, top_y, in.Width, std::max(0.f, in.Y + in.Height - top_y));
        Scroller sc(gfx, PNL_OD_DECK, rDeck, view);
        std::wstring sub;
        if (in_match && live_od.selected_decks > 0) {
            if (live_od.active) {
                if (live_od.deck_id == sel->id && live_od.variant_idx == g_od_var)
                    sub = L"当前对局已锁定此卡组，悬浮窗提示中";
                else
                    sub = L"当前对局已锁定：" + live_od.deck_name;
            } else if (live_od.matched_count > 1) {
                sub = L"当前对局仍有 " + std::to_wstring(live_od.matched_count) + L" 个候选，等待更多公开信息";
            } else {
                sub = L"当前对局暂无匹配候选（需对手主国、盟国与已出牌一致）";
            }
        } else if (cur) {
            sub = actives.size() > 1
                ? L"已加入备选（共 " + std::to_wstring(actives.size()) + L" 套），对局中只剩唯一候选时弹出悬浮窗"
                : sel->variants.size() > 1
                    ? L"已加入备选（" + std::to_wstring(sel->variants.size()) + L" 个变种），对局中排除到唯一变种时弹出悬浮窗"
                    : L"已加入备选，对局中显示“对手卡组”悬浮窗";
            sub += keep ? L" · 对局后保留" : L" · 对局后自动清除";
        } else {
            sub = L"未加入备选";
        }
        if (var->unknown > 0) sub += L" · 代码里有 " + std::to_wstring(var->unknown) + L" 张认不出的牌，没有列出来";
        std::vector<HistCard> shown = cards;
        sc.y = hist_deck_col(gfx, sc, sc.x(), sc.y, sc.w(), L"", std::to_wstring(n) + L" 张", sub, shown, L"", 0, &view);
        sc.finish();
    }
}
