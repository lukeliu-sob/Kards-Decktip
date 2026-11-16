// app_cpp/src/page_arena.hpp — 主窗口“竞技场”页；末尾是主窗口命中测试小工具
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- 主窗口“竞技场”页（B-030）：左侧竞技场卡池列表（搜索 / 国家 / 稀有度 / 是否已评分），右上编辑选中卡的评分区间，
//      右下评分文件（导入 / 导出）。数据见 // ---- arena ratings。仅 UI 线程。
// 输入框是自绘的：点击获得焦点，WM_CHAR 输入，Enter 确认、Tab 下一项、Esc 取消；点别处也算确认。
// 快速评分（g_arena_quick）：一张卡只有一个“不区分张数”的评分（写成 [1, 张数上限]），选中卡牌即聚焦输入框，
// Enter / Tab 保存并跳到下一张，不输入直接 Enter 跳过
enum ArField { AF_NONE = 0, AF_SEARCH, AF_LO, AF_HI, AF_RATING, AF_QUICK, AF_SETNAME };
// 方案名输入（新建 / 复制 / 改名）：输入框内容另存在 g_ar_name_buf，点“确定”前确认输入框不会丢掉它
enum ArNameOp { AN_NONE = 0, AN_NEW, AN_COPY, AN_RENAME };
static int g_ar_name_op = AN_NONE;
static std::wstring g_ar_name_buf;
struct ArEdit { int field = AF_NONE, row = -1; std::wstring buf; };
static ArEdit g_ar_edit;
static std::string g_ar_sel;                        // 选中的卡（内部名）
static int g_ar_nation = 0, g_ar_rarity = 0;        // 筛选：0 = 全部；国家 1..10 / 稀有度 1..4，5 = 总部（国家评分行）
static int g_ar_rated = 0;                          // 筛选：0 全部 1 已评分 2 未评分
static std::wstring g_ar_search;
static std::vector<std::string> g_ar_list;          // 当前筛选结果（每帧重建），上一张 / 下一张用
static bool g_ar_reveal = false;                    // 下一帧把选中行滚进可视区（键盘切换卡牌后）
struct ArCard { std::string id; std::wstring zh, key; int nation = 0, cost = 99, rarity = 0, nations = 0; };
// 卡池按 国家 → 费用 → 卡名 排序（key：小写的卡名 + 内部名，搜索用）
static const std::vector<ArCard>& ar_cards() {
    static std::vector<ArCard> v;
    if (!v.empty()) return v;
    for (size_t k = 0; k < kDraftPoolCount; ++k) {
        const DraftCard& d = kDraftPool[k];
        if (!d.id[0]) continue;
        ArCard c;
        c.id = d.id;
        c.zh = widen(zh_of(d.id));
        if (c.zh.empty()) c.zh = widen(d.id);
        c.key = c.zh + L" " + widen(d.id);
        for (auto& ch : c.key) ch = (wchar_t)towlower(ch);
        for (int n = 1; n <= 10; ++n) if (d.nations & (1 << n)) { c.nation = n; break; }
        if (const CardDetail* det = detail_of(d.id)) if (det->cost >= 0) c.cost = det->cost;
        c.rarity = d.rarity;
        c.nations = d.nations;
        v.push_back(c);
    }
    for (int n = 1; n <= 10; ++n) {                       // 国家评分：每个国家一行，排在该国卡牌之前
        ArCard c;
        c.id = arena_nation_id(n);
        c.zh = std::wstring(L"国家评分 · ") + kNationZh[n];
        c.key = c.zh + L" nation " + widen(kNationKeys[n]) + L" 国家";
        for (auto& ch : c.key) ch = (wchar_t)towlower(ch);
        c.nation = n;
        c.cost = -1;
        c.nations = 1 << n;
        v.push_back(c);
    }
    std::stable_sort(v.begin(), v.end(), [](const ArCard& a, const ArCard& b) {
        return std::tie(a.nation, a.cost, a.zh) < std::tie(b.nation, b.cost, b.zh);
    });
    return v;
}
static const ArCard* ar_card(const std::string& id) {
    for (const auto& c : ar_cards()) if (c.id == id) return &c;
    return nullptr;
}
static std::wstring ar_nations_text(int mask) {
    std::wstring s;
    for (int n = 1; n <= 10; ++n) if (mask & (1 << n)) s += (s.empty() ? L"" : L" / ") + std::wstring(kNationZh[n]);
    return s;
}
// 列表行右侧的评分摘要：“1: 8.5 · 2-3: 5”；不区分张数的为“全部张数: 8”
static std::wstring ar_summary(const std::vector<ArenaRange>& v, int maxc) {
    if (arena_is_flat(v, maxc)) return L"全部张数: " + widen(arena_num(v[0].rating));
    std::wstring s;
    for (const auto& r : v) {
        if (!s.empty()) s += L" · ";
        s += std::to_wstring(r.lo) + (r.lo == r.hi ? L"" : L"-" + std::to_wstring(r.hi)) + L": " + widen(arena_num(r.rating));
    }
    return s;
}
static int ar_field_btn(int field, int row) {
    return field == AF_SEARCH ? BTN_AR_SEARCH : field == AF_QUICK ? BTN_AR_QUICK_FIELD : field == AF_SETNAME ? BTN_AR_NAME_FIELD
         : field >= AF_LO ? BTN_AR_FIELD0 + row * 3 + (field - AF_LO) : BTN_NONE;
}
// 在 view 里画的按钮：命中区裁到 view（滚出可视区的部分不可点）
static void ar_clip_last_button(const Gdiplus::RectF& view) {
    if (g_buttons.empty()) return;
    Gdiplus::RectF c;
    if (Gdiplus::RectF::Intersect(c, g_buttons.back().rc, view)) g_buttons.back().rc = c;
    else g_buttons.pop_back();
}
static void ar_field(Gdiplus::Graphics& g, Gdiplus::RectF r, const std::wstring& val, const std::wstring& placeholder,
                     int field, int row, int align = 0) {
    const bool ed = g_ar_edit.field == field && g_ar_edit.row == row;
    const bool h = hovered(r);
    fill_round(g, r, 8, ed ? ui::BG_BOT : h ? ui::ROW_HOT : ui::ROW);
    stroke_round(g, r, 8, ed ? ui::ACCENT : h ? with_alpha(ui::ACCENT, 0x55) : ui::CARD_EDGE, ed ? 1.4f : 1);
    Gdiplus::RectF tr(r.X + 10, r.Y, r.Width - 20, r.Height);
    const std::wstring& s = ed ? g_ar_edit.buf : val;
    if (s.empty() && !ed) text(g, placeholder, tr, 12, ui::SMALL, false, align);
    else if (s.empty()) text(g, placeholder, Gdiplus::RectF(tr.X + 6, tr.Y, tr.Width - 6, tr.Height), 12, with_alpha(ui::SMALL, 0x90));
    else text(g, s, tr, 12.5f, ui::NAME, ed, ed ? 0 : align);
    if (ed) {   // 光标（不闪烁）
        float cx = tr.X + (s.empty() ? 0 : text_width(g, s + L"|", 12.5f, true) - text_width(g, L"|", 12.5f, true)) + 1;
        Gdiplus::Pen pen(ui::ACCENT2, 1.4f);
        g.DrawLine(&pen, cx, r.Y + 8, cx, r.Y + r.Height - 8);
    }
    g_buttons.push_back({r, ar_field_btn(field, row)});
}
// 筛选胶囊；返回宽度（只量不画：draw = false）
static float ar_chip(Gdiplus::Graphics& g, float x, float y, const std::wstring& s, bool act, int id, bool draw = true) {
    const float w = text_width(g, s, 11.5f, true) + 20;
    if (!draw) return w;
    Gdiplus::RectF r(x, y, w, 26);
    if (act) fill_round_grad(g, r, 13, ui::ACCENT2, ui::ACCENT, true);
    else { fill_round(g, r, 13, hovered(r) ? ui::ACCENT_SOFT : ui::SURFACE); stroke_round(g, r, 13, ui::CARD_EDGE); }
    text(g, s, r, 11.5f, act ? ui::WHITE : ui::LIGHT_TXT, true, 1);
    if (!act) g_buttons.push_back({r, id});
    return w;
}
static void draw_arena_page(Gdiplus::Graphics& gfx, Gdiplus::RectF rList, Gdiplus::RectF rEdit, Gdiplus::RectF rData) {
    const auto& cards = ar_cards();
    // ---- 左：卡池列表
    std::wstring needle = g_ar_search;
    for (auto& ch : needle) ch = (wchar_t)towlower(ch);
    while (!needle.empty() && needle.back() == L' ') needle.pop_back();
    while (!needle.empty() && needle.front() == L' ') needle.erase(needle.begin());
    std::vector<const ArCard*> shown;
    for (const auto& c : cards) {
        if (g_ar_nation && !(c.nations & (1 << g_ar_nation))) continue;
        if (g_ar_rarity == 5 ? !arena_is_nation(c.id) : g_ar_rarity && c.rarity != g_ar_rarity) continue;
        const bool rated = g_arena.count(c.id) != 0;
        if ((g_ar_rated == 1 && !rated) || (g_ar_rated == 2 && rated)) continue;
        if (!needle.empty() && c.key.find(needle) == std::wstring::npos) continue;
        shown.push_back(&c);
    }
    g_ar_list.clear();
    for (const ArCard* c : shown) g_ar_list.push_back(c->id);
    {
        Gdiplus::RectF in = panel(gfx, rList, L"竞技场卡池",
                                  L"显示 " + std::to_wstring(shown.size()) + L" / " + std::to_wstring(cards.size()));
        float y = in.Y - 4;
        Gdiplus::RectF sr(in.X, y, in.Width, 32);
        ar_field(gfx, sr, g_ar_search, L"搜索卡名（Ctrl+V 粘贴）", AF_SEARCH, -1);
        if (!g_ar_search.empty()) {   // 清空搜索
            Gdiplus::RectF xr(sr.X + sr.Width - 30, sr.Y + 5, 22, 22);
            fill_round(gfx, xr, 11, hovered(xr) ? ui::ACCENT_SOFT : ui::MUTED_BG);
            text(gfx, L"×", xr, 13, ui::LIGHT_TXT, true, 1);
            g_buttons.insert(g_buttons.end() - 1, {xr, BTN_AR_SEARCH_CLR});   // 排在搜索框前面：先命中“×”
        }
        y += 40;
        // 筛选胶囊：国家一组；稀有度 + 是否已评分一组。放不下时换行
        float x = in.X;
        auto flow = [&](const std::wstring& s, bool act, int id) {
            float w = ar_chip(gfx, 0, 0, s, act, id, false);
            if (x > in.X && x + w > in.X + in.Width) { x = in.X; y += 32; }
            ar_chip(gfx, x, y, s, act, id);
            x += w + 6;
        };
        for (int n = 0; n <= 10; ++n) flow(kNationZh[n], g_ar_nation == n, BTN_AR_NAT0 + n);
        x = in.X; y += 34;
        for (int r = 0; r <= 5; ++r) flow(r == 5 ? L"总部" : r ? kRarityZh[r] : L"全部稀有度", g_ar_rarity == r, BTN_AR_RAR0 + r);
        x = in.X; y += 32;
        static const wchar_t* kRated[3] = {L"评分：全部", L"已评分", L"未评分"};
        for (int r = 0; r <= 2; ++r) flow(kRated[r], g_ar_rated == r, BTN_AR_RATED0 + r);
        y += 36;
        Gdiplus::RectF view(in.X, y, in.Width, in.Y + in.Height - y);
        Scroller sc(gfx, PNL_ARENA, rList, view);
        if (shown.empty()) sc.note(cards.empty() ? L"内置竞技场卡池为空" : L"没有符合条件的卡");
        const float RH = 44;
        for (size_t k = 0; k < shown.size(); ++k) {
            const ArCard& c = *shown[k];
            Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
            sc.y += RH + 5;
            const bool sel = c.id == g_ar_sel;
            if (sel && g_ar_reveal) {   // 键盘切换后把选中行滚进可视区（下一帧生效）
                g_ar_reveal = false;
                PanelScroll& ps = g_scroll[PNL_ARENA];
                if (r.Y < view.Y) ps.off -= view.Y - r.Y;
                else if (r.Y + r.Height > view.Y + view.Height) ps.off += r.Y + r.Height - view.Y - view.Height;
                if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
            }
            if (!sc.visible(r)) continue;
            auto it = g_arena.find(c.id);
            const bool rated = it != g_arena.end();
            std::wstring right = rated ? ar_summary(it->second, kRarityMaxCopies[c.rarity >= 1 && c.rarity <= 4 ? c.rarity : 1]) : L"未评分";
            float rw = std::min(r.Width * 0.45f, text_width(gfx, right, 10.5f, true) + 22);
            std::wstring sub = std::wstring(c.rarity >= 1 && c.rarity <= 4 ? kRarityZh[c.rarity] : L"") + L" · "
                             + ar_nations_text(c.nations);
            if (arena_is_nation(c.id)) sub = L"选总部（国家）那一轮的提示";
            list_row(gfx, r, c.cost < 0 ? L"国" : c.cost < 99 ? std::to_wstring(c.cost) : L"", ui::NUM,
                     arena_is_nation(c.id) ? std::string() : c.id, c.zh, sub, rw + 8,
                     sel || sc.hot(r) ? 1 : 0);
            if (sel) stroke_round(gfx, r, 10, ui::ACCENT, 1.4f);
            const bool warn = rated && !arena_overlap(it->second).empty();
            Gdiplus::RectF pr(r.X + r.Width - rw - 8, r.Y + RH / 2 - 10, rw, 20);
            fill_round(gfx, pr, 10, warn ? with_alpha(ui::ERR, 0x30) : rated ? ui::ACCENT_SOFT : ui::MUTED_BG);
            text(gfx, right, Gdiplus::RectF(pr.X + 8, pr.Y, pr.Width - 16, pr.Height), 10.5f,
                 warn ? ui::ERR : rated ? ui::ACCENT_TXT : ui::MUTED_TXT, true, 1);
            g_buttons.push_back({r, BTN_AR_ROW0 + (int)k});
            ar_clip_last_button(view);
        }
        sc.finish();
    }
    // ---- 右上：选中卡的评分区间
    {
        const ArCard* c = g_ar_sel.empty() ? nullptr : ar_card(g_ar_sel);
        auto it = c ? g_arena.find(c->id) : g_arena.end();
        const size_t nr = it == g_arena.end() ? 0 : it->second.size();
        const int maxc = c ? arena_max_copies(c->id) : 4;
        const bool flat = nr && arena_is_flat(it->second, maxc);
        Gdiplus::RectF in = panel(gfx, rEdit, L"评分",
                                  !c ? L"" : flat ? L"不区分张数" : nr ? std::to_wstring(nr) + L" 个区间" : L"未评分");
        {   // 快速评分开关（不随内容滚动）
            const float qw = text_width(gfx, L"快速评分", 12.5f, true);
            text(gfx, L"快速评分", Gdiplus::RectF(in.X + 6, in.Y - 6, qw + 4, 22), 12.5f, ui::HEAD, true);
            text(gfx, L"不区分张数，一张卡一个分；Enter 保存并跳到下一张",
                 Gdiplus::RectF(in.X + 14 + qw, in.Y - 6, in.Width - qw - 80, 22), 11, ui::SUB);
            draw_switch(gfx, Gdiplus::RectF(in.X + in.Width - 52, in.Y - 7, 44, 24), g_arena_quick, BTN_AR_QUICK);
            hline(gfx, in.X + 4, in.X + in.Width - 4, in.Y + 24.5f, ui::HAIR);
            in.Y += 34; in.Height -= 34;
        }
        Scroller sc(gfx, PNL_ARENA_EDIT, rEdit, in);
        if (arena_readonly()) {   // 内置方案只读
            Gdiplus::RectF wr(sc.x() + 4, sc.y, sc.w() - 8, 36);
            if (sc.visible(wr))
                text(gfx, L"当前是内置方案“" + g_arena_set + L"”（只读）：在右下点“复制”生成自己的方案后再编辑", wr, 11.5f, ui::WAIT,
                     true, 0, true);
            sc.y += 40;
        }
        if (!c) {
            sc.note(g_arena_quick
                        ? L"从左侧列表选择一张卡，直接输入评分后按 Enter：保存并自动跳到下一张。\n不输入直接 Enter 跳过；↑ / ↓ 切换卡牌；Esc 结束输入。"
                          L"\n快速评分不区分张数（第 1 张到该卡稀有度上限都按这个分）。"
                        : L"从左侧列表选择一张卡，给它打分。\n评分按“选到这张卡的第几张”分区间：例如第 1 张 8 分、第 2~3 张 5 分。"
                          L"\n张数上限按稀有度：精英 1、特殊 2、限定 3、标准 4。↑ / ↓ 切换卡牌；改动即时保存在本地。", 80);
        } else {
            const Gdiplus::RectF view = sc.ps.view;
            // 卡头：卡图（点击看详情）+ 卡名 + 稀有度 / 国家 / 数值；右侧上一张 / 下一张
            Gdiplus::RectF hr(sc.x(), sc.y, sc.w(), 72);
            if (sc.visible(hr)) {
                Gdiplus::RectF tile(hr.X + 2, hr.Y + 2, 64, 64);
                card_tile(gfx, arena_is_nation(c->id) ? std::string() : c->id, tile, 10);
                if (!arena_is_nation(c->id)) {
                    sc.click(tile, c->id);
                    sc.hover(tile, card_tip(c->id, 0, L""));
                }
                const float bx = hr.X + hr.Width - 140;
                text(gfx, c->zh, Gdiplus::RectF(hr.X + 78, hr.Y + 2, bx - hr.X - 84, 26), 17, ui::HEAD, true);
                const bool nat = arena_is_nation(c->id);
                const CardDetail* d = nat ? nullptr : detail_of(c->id);
                text(gfx, join_sub(c->rarity >= 1 && c->rarity <= 4 ? kRarityZh[c->rarity] : L"", ar_nations_text(c->nations)),
                     Gdiplus::RectF(hr.X + 78, hr.Y + 28, hr.Width - 84, 20), 11.5f, ui::BODY);
                text(gfx, nat ? L"选总部（= 选国家）那一轮，选牌提示按总部的国家显示这个评分" : join_sub(stats_line(d), widen(c->id)), Gdiplus::RectF(hr.X + 78, hr.Y + 48, hr.Width - 84, 18), 10.5f,
                     ui::SMALL);
                add_button(gfx, Gdiplus::RectF(bx, hr.Y + 2, 66, 28), L"上一张", BTN_AR_PREV, false);
                ar_clip_last_button(view);
                add_button(gfx, Gdiplus::RectF(bx + 72, hr.Y + 2, 66, 28), L"下一张", BTN_AR_NEXT, false);
                ar_clip_last_button(view);
            }
            sc.y += 80;
            const std::wstring lim = arena_is_nation(c->id) ? std::wstring(L"国家评分只有一个分")
                                   : std::wstring(kRarityZh[c->rarity >= 1 && c->rarity <= 4 ? c->rarity : 1]) + L"卡至多 "
                                   + std::to_wstring(maxc) + L" 张";
            if (g_arena_quick) {   // 快速评分：一个输入框
                sc.section(L"评分（不区分张数）", lim);
                Gdiplus::RectF r(sc.x(), sc.y, sc.w(), 44);
                sc.y += 50;
                if (sc.visible(r)) {
                    fill_round(gfx, r, 10, with_alpha(ui::SURFACE, 0x80));
                    stroke_round(gfx, r, 10, ui::HAIR);
                    text(gfx, L"评分", Gdiplus::RectF(r.X + 14, r.Y, 40, r.Height), 12.5f, ui::BODY, true);
                    std::wstring cur = flat ? widen(arena_num(it->second[0].rating)) : L"";
                    std::wstring ph = flat ? L"当前 " + cur + L"，输入新值替换" : nr ? L"已按张数分区间，输入后替换" : L"未评分，输入评分";
                    ar_field(gfx, Gdiplus::RectF(r.X + 56, r.Y + 6, std::min(240.f, r.Width - 70), r.Height - 12), cur, ph, AF_QUICK, -1);
                    ar_clip_last_button(view);
                }
                if (nr && !flat)
                    sc.note(L"这张卡按张数分了区间（" + ar_summary(it->second, maxc) + L"）；输入后替换为不区分张数的评分，"
                            L"关掉快速评分可逐区间编辑", 40);
                if (nr && !arena_readonly()) {
                    Gdiplus::RectF br(sc.x(), sc.y + 2, 120, 32);
                    if (sc.visible(br)) { add_button(gfx, br, L"清除本卡评分", BTN_AR_CLEAR, false); ar_clip_last_button(view); }
                    sc.y += 42;
                }
                sc.note(L"Enter / Tab 保存并跳到下一张 · 不输入直接 Enter 跳过 · ↑ / ↓ 切换卡牌 · Esc 结束输入", 38);
                sc.finish();
                goto arena_data_panel;
            }
            sc.section(L"评分区间", L"选到第 A~B 张时的评分 · " + lim);
            const float RH = 40;
            for (size_t k = 0; k < nr; ++k) {
                const ArenaRange& rg = it->second[k];
                Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
                sc.y += RH + 6;
                if (!sc.visible(r)) continue;
                fill_round(gfx, r, 10, with_alpha(ui::SURFACE, 0x80));
                stroke_round(gfx, r, 10, ui::HAIR);
                const int row = (int)k;
                float x = r.X + 12, fy = r.Y + 5, fh = RH - 10;
                text(gfx, L"第", Gdiplus::RectF(x, r.Y, 20, RH), 12.5f, ui::BODY);
                x += 20;
                ar_field(gfx, Gdiplus::RectF(x, fy, 52, fh), std::to_wstring(rg.lo), L"", AF_LO, row, 1);
                ar_clip_last_button(view);
                x += 52;
                text(gfx, L"~", Gdiplus::RectF(x, r.Y, 20, RH), 12.5f, ui::BODY, false, 1);
                x += 20;
                ar_field(gfx, Gdiplus::RectF(x, fy, 52, fh), std::to_wstring(rg.hi), L"", AF_HI, row, 1);
                ar_clip_last_button(view);
                x += 58;
                text(gfx, L"张", Gdiplus::RectF(x, r.Y, 24, RH), 12.5f, ui::BODY);
                x += 34;
                text(gfx, L"评分", Gdiplus::RectF(x, r.Y, 36, RH), 12.5f, ui::BODY, true);
                x += 38;
                const float dw = 58, fw = std::max(70.f, std::min(120.f, r.X + r.Width - 12 - dw - 10 - x));
                ar_field(gfx, Gdiplus::RectF(x, fy, fw, fh), widen(arena_num(rg.rating)), L"", AF_RATING, row, 1);
                ar_clip_last_button(view);
                if (!arena_readonly()) {
                    add_button(gfx, Gdiplus::RectF(r.X + r.Width - 12 - dw, fy + 1, dw, fh - 2), L"删除", BTN_AR_DEL0 + row, false);
                    ar_clip_last_button(view);
                }
            }
            if (!nr) sc.note(arena_readonly() ? L"这个方案没有给这张卡评分。" : L"还没有评分：点“添加区间”。", 26);
            Gdiplus::RectF br(sc.x(), sc.y + 2, 120, 32);
            if (sc.visible(br) && !arena_readonly()) {
                if ((int)nr < ARENA_MAX_RANGES) { add_button(gfx, br, L"+ 添加区间", BTN_AR_ADD, true); ar_clip_last_button(view); }
                if (nr) {
                    add_button(gfx, Gdiplus::RectF(br.X + 130, br.Y, 120, 32), L"清除本卡评分", BTN_AR_CLEAR, false);
                    ar_clip_last_button(view);
                }
            }
            sc.y += 42;
            if (nr) {
                std::wstring ov = arena_overlap(it->second);
                Gdiplus::RectF wr(sc.x() + 4, sc.y, sc.w() - 8, 20);
                if (!ov.empty()) { if (sc.visible(wr)) text(gfx, ov, wr, 11.5f, ui::ERR, true); sc.y += 24; }
            }
            sc.note(L"Enter 确认 · Tab 下一项 · Esc 取消 · ↑ / ↓ 切换卡牌 · 张数 1~" + std::to_wstring(maxc) + L"（" + lim + L"）", 38);
        }
        sc.finish();
    }
arena_data_panel:
    // ---- 右下：评分方案（切换 / 新建 / 复制 / 改名 / 删除 / 导入 / 导出）
    {
        int rated = 0;
        for (const auto& kv : g_arena) rated += kv.second.empty() ? 0 : 1;
        Gdiplus::RectF in = panel(gfx, rData, L"评分方案", L"已评分 " + std::to_wstring(rated) + L" / " + std::to_wstring(cards.size()));
        // 方案胶囊：用户方案在前，内置方案标“内置”；最多两行，放不下的收进“更多”菜单
        float x = in.X + 4, y = in.Y - 8;
        const float right = in.X + in.Width - 4;
        int row = 0;
        bool overflow = false, cur_hidden = false;
        const float more_w = ar_chip(gfx, 0, 0, L"更多 ▾", false, 0, false) + 30;
        for (size_t k = 0; k < g_arena_sets.size(); ++k) {
            const ArenaSet& s = g_arena_sets[k];
            const std::wstring lbl = (s.builtin ? L"内置 · " : L"") + s.name;
            const bool act = s.name == g_arena_set && s.builtin == g_arena_set_builtin;
            const float w = ar_chip(gfx, 0, 0, lbl, act, 0, false);
            if (!overflow && x > in.X + 4 && x + w > right - (row == 1 ? more_w : 0)) {
                if (row == 1) overflow = true;
                else { ++row; x = in.X + 4; y += 32; }
            }
            if (overflow) { cur_hidden = cur_hidden || act; continue; }
            ar_chip(gfx, x, y, lbl, act, BTN_AR_SET0 + (int)k);
            x += w + 6;
        }
        if (overflow) {
            const std::wstring lbl = cur_hidden ? L"当前：" + g_arena_set + L" ▾" : L"更多 ▾";
            ar_chip(gfx, x, y, lbl, false, BTN_AR_SET_MORE);
        }
        y += 34;
        {
            text(gfx, arena_readonly() ? L"内置方案：只读，复制成自己的方案后可编辑" : L"每次修改自动保存",
                 Gdiplus::RectF(in.X + 6, y, in.Width - 12, 20), 11, arena_readonly() ? ui::WAIT : ui::SUB);
        }
        y += 24;
        struct ArBtn { const wchar_t* l; int id; float w; };
        auto buttons = [&](std::initializer_list<ArBtn> bs) {
            float bx = in.X + 4;
            for (const ArBtn& b : bs) {
                if (bx + b.w > in.X + in.Width) break;
                add_button(gfx, Gdiplus::RectF(bx, y, b.w, 32), b.l, b.id, false);
                bx += b.w + 8;
            }
            y += 38;
        };
        if (g_ar_name_op != AN_NONE) {   // 方案名输入：一行输入框 + 确定 / 取消
            const wchar_t* lbl = g_ar_name_op == AN_NEW ? L"新方案名" : g_ar_name_op == AN_COPY ? L"复制为" : L"改名为";
            text(gfx, lbl, Gdiplus::RectF(in.X + 6, y, 70, 32), 12, ui::BODY, true);
            const float fw = std::max(120.f, in.Width - 76 - 2 * 72 - 8);
            ar_field(gfx, Gdiplus::RectF(in.X + 76, y, fw, 32), g_ar_name_buf, L"方案名", AF_SETNAME, -1);
            add_button(gfx, Gdiplus::RectF(in.X + 80 + fw, y, 64, 32), L"确定", BTN_AR_NAME_OK, true);
            add_button(gfx, Gdiplus::RectF(in.X + 150 + fw, y, 64, 32), L"取消", BTN_AR_NAME_CANCEL, false);
            y += 38;
        } else if (arena_readonly()) buttons({{L"复制为我的方案", BTN_AR_SET_COPY, 130}, {L"新建", BTN_AR_SET_NEW, 64},
                                              {L"打开文件夹", BTN_AR_OPEN_DIR, 96}});
        else buttons({{L"新建", BTN_AR_SET_NEW, 64}, {L"复制", BTN_AR_SET_COPY, 64}, {L"改名", BTN_AR_SET_RENAME, 64},
                      {L"删除", BTN_AR_SET_DEL, 64}, {L"打开文件夹", BTN_AR_OPEN_DIR, 96}});
        if (arena_readonly()) buttons({{L"导入为新方案", BTN_AR_IMPORT_NEW, 116}, {L"导出", BTN_AR_EXPORT, 64}});
        else buttons({{L"导入为新方案", BTN_AR_IMPORT_NEW, 116}, {L"导入（合并）", BTN_AR_IMPORT, 104},
                      {L"导入（替换）", BTN_AR_IMPORT_REPLACE, 104}, {L"导出", BTN_AR_EXPORT, 56}});
        const std::wstring msg = !g_arena_msg.empty() ? g_arena_msg
            : L"一个方案就是一套评分，可随时切换；也可以导入别人分享的评分，或导出给别人。";
        text(gfx, msg, Gdiplus::RectF(in.X + 6, y, in.Width - 12, std::max(20.f, in.Y + in.Height - y + 8)), 11,
             g_arena_msg.empty() ? ui::SMALL : g_arena_msg_err ? ui::ERR : ui::OK, false, 0, true);
    }
}

// ---- 竞技场页的编辑 / 按钮（主窗口 UI 线程）
static std::vector<ArenaRange>* ar_ranges() {
    auto it = g_arena.find(g_ar_sel);
    return it == g_arena.end() ? nullptr : &it->second;
}
static std::wstring ar_value_text(int field, int row) {
    if (field == AF_SEARCH) return g_ar_search;
    if (field == AF_SETNAME) return g_ar_name_buf;
    if (field == AF_QUICK) return L"";                              // 快速评分：空着输入，当前值显示为提示
    auto* v = ar_ranges();
    if (!v || row < 0 || row >= (int)v->size()) return L"";
    const ArenaRange& r = (*v)[row];
    return field == AF_LO ? std::to_wstring(r.lo) : field == AF_HI ? std::to_wstring(r.hi) : widen(arena_num(r.rating));
}
static void ar_readonly_msg() {
    arena_set_msg(L"内置方案“" + g_arena_set + L"”只读：点右下“复制为我的方案”后再编辑", true);
}
static void ar_begin(int field, int row) {
    if (arena_readonly() && field >= AF_LO && field <= AF_QUICK) {   // 内置方案：评分输入框不可编辑
        g_ar_edit = ArEdit();
        ar_readonly_msg();
        return;
    }
    g_ar_edit.field = field;
    g_ar_edit.row = row;
    g_ar_edit.buf = ar_value_text(field, row);
}
// 确认正在编辑的输入框；返回编辑的区间排序后的新行号（-1 = 不是区间输入框 / 输入无效）
static int ar_commit() {
    ArEdit e = g_ar_edit;
    g_ar_edit = ArEdit();
    if (e.field == AF_SETNAME) { g_ar_name_buf = e.buf; return -1; }   // 方案名：点“确定”才生效
    if (e.field == AF_QUICK) {                                       // 快速评分：整张卡换成一个 [1, 上限] 区间
        std::wstring b = e.buf;
        while (!b.empty() && iswspace(b.back())) b.pop_back();
        if (b.empty() || g_ar_sel.empty()) return -1;               // 没输入 = 不改
        wchar_t* end = nullptr;
        double d = wcstod(b.c_str(), &end);
        if (end == b.c_str() || *end || !std::isfinite(d)) { arena_set_msg(L"评分应为数字：" + b, true); return -1; }
        g_arena[g_ar_sel] = {ArenaRange{1, arena_max_copies(g_ar_sel), d}};
        if (arena_save()) arena_set_msg(L"", false);
        return -1;
    }
    if (e.field < AF_LO) return -1;
    auto* v = ar_ranges();
    if (!v || e.row < 0 || e.row >= (int)v->size()) return -1;
    std::wstring b = e.buf;
    while (!b.empty() && iswspace(b.back())) b.pop_back();
    while (!b.empty() && iswspace(b.front())) b.erase(b.begin());
    if (b.empty()) return e.row;                                     // 清空 = 不改
    ArenaRange& r = (*v)[e.row];
    wchar_t* end = nullptr;
    if (e.field == AF_RATING) {
        double d = wcstod(b.c_str(), &end);
        if (end == b.c_str() || *end || !std::isfinite(d)) { arena_set_msg(L"评分应为数字：" + b, true); return e.row; }
        r.rating = d;
    } else {
        long n = wcstol(b.c_str(), &end, 10);
        if (end == b.c_str() || *end) { arena_set_msg(L"张数应为整数：" + b, true); return e.row; }
        const long maxc = arena_max_copies(g_ar_sel);                // 张数上限按稀有度
        if (n > maxc) arena_set_msg(card_label(g_ar_sel, 0) + L"：" + kRarityZh[draft_of(g_ar_sel) ? draft_of(g_ar_sel)->rarity : 1]
                                    + L"卡至多 " + std::to_wstring(maxc) + L" 张，已改为 " + std::to_wstring(maxc), true);
        n = std::max(1L, std::min(n, maxc));
        if (e.field == AF_LO) { r.lo = (int)n; if (r.hi < r.lo) r.hi = r.lo; }
        else { r.hi = (int)n; if (r.lo > r.hi) r.lo = r.hi; }
    }
    const ArenaRange keep = r;
    arena_sort(*v);
    int row = e.row;
    for (size_t k = 0; k < v->size(); ++k)
        if ((*v)[k].lo == keep.lo && (*v)[k].hi == keep.hi && (*v)[k].rating == keep.rating) { row = (int)k; break; }
    if (arena_save() && !g_arena_msg_err) arena_set_msg(L"", false);
    return row;
}
static void ar_select(const std::string& id) {
    ar_commit();
    if (id != g_ar_sel) g_scroll[PNL_ARENA_EDIT].off = 0;
    g_ar_sel = id;
    if (g_arena_quick && !id.empty() && !arena_readonly()) ar_begin(AF_QUICK, -1);   // 快速评分：选中即可输入
}
// 方案名输入：开始（op = 新建 / 复制 / 改名，name = 预填的名字）/ 确定 / 取消
static void ar_name_begin(int op, const std::wstring& name) {
    ar_commit();
    g_ar_name_op = op;
    g_ar_name_buf = name;
    ar_begin(AF_SETNAME, -1);
}
static void ar_name_cancel() {
    if (g_ar_edit.field == AF_SETNAME) g_ar_edit = ArEdit();
    g_ar_name_op = AN_NONE;
}
static void ar_name_apply() {
    if (g_ar_edit.field == AF_SETNAME) ar_commit();
    const int op = g_ar_name_op;
    const std::wstring from = g_arena_set;
    const bool from_builtin = g_arena_set_builtin;
    bool ok = false;
    if (op == AN_NEW) {
        ok = arena_create_set(g_ar_name_buf, {});
        if (ok) arena_set_msg(L"已新建空方案“" + g_arena_set + L"”", false);
    } else if (op == AN_COPY) {
        const ArenaRatings copy = g_arena;
        ok = arena_create_set(g_ar_name_buf, copy);
        if (ok) arena_set_msg(L"已把" + std::wstring(from_builtin ? L"内置方案“" : L"方案“") + from + L"”复制为“" + g_arena_set
                              + L"”，现在编辑的是副本", false);
    } else if (op == AN_RENAME) ok = arena_rename_set(g_ar_name_buf);
    if (ok) g_ar_name_op = AN_NONE;
    else if (op != AN_NONE) ar_begin(AF_SETNAME, -1);               // 名字不行：留在输入框里改
}
// 切换方案（胶囊 / 更多菜单）
static void ar_switch_set(size_t k) {
    if (k >= g_arena_sets.size()) return;
    ar_commit();
    ar_name_cancel();
    const ArenaSet s = g_arena_sets[k];
    arena_switch(s.name, s.builtin);
    g_ar_edit = ArEdit();
    if (g_arena_quick && !g_ar_sel.empty() && !arena_readonly()) ar_begin(AF_QUICK, -1);
}
static void ar_step(int d) {
    if (g_ar_list.empty()) return;
    auto it = std::find(g_ar_list.begin(), g_ar_list.end(), g_ar_sel);
    int k = it == g_ar_list.end() ? (d > 0 ? 0 : (int)g_ar_list.size() - 1)
                                  : std::max(0, std::min((int)(it - g_ar_list.begin()) + d, (int)g_ar_list.size() - 1));
    ar_select(g_ar_list[k]);
    g_ar_reveal = true;
}
static bool ar_file_dialog(HWND hwnd, bool save, std::wstring& path) {
    wchar_t buf[4096] = L"";
    if (save) wcscpy_s(buf, (g_arena_set + L".json").c_str());     // 导出：默认文件名 = 方案名
    OPENFILENAMEW of{};
    of.lStructSize = sizeof(of);
    of.hwndOwner = hwnd;
    of.lpstrFilter = L"JSON 文件 (*.json)\0*.json\0所有文件 (*.*)\0*.*\0";
    of.lpstrFile = buf;
    of.nMaxFile = (DWORD)(sizeof(buf) / sizeof(buf[0]));
    of.lpstrDefExt = L"json";
    of.lpstrTitle = save ? L"导出竞技场评分" : L"导入竞技场评分";
    of.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&of) : GetOpenFileNameW(&of))) return false;
    path = buf;
    return true;
}
// 输入：可打印字符进输入框（数字框只收数字 / 小数点 / 负号，全角转半角）；Ctrl+V 粘贴。返回 true = 已处理
static bool arena_char(wchar_t ch) {
    if (g_page != PAGE_ARENA || g_ar_edit.field == AF_NONE) return false;
    std::wstring& b = g_ar_edit.buf;
    const bool num = g_ar_edit.field != AF_SEARCH && g_ar_edit.field != AF_SETNAME;
    auto put = [&](wchar_t c) {
        if (c >= 0xFF10 && c <= 0xFF19) c = (wchar_t)(L'0' + (c - 0xFF10));    // 全角数字
        if (c == 0x3002 || c == 0xFF0E) c = L'.';                                // 中文输入法的句号
        if (c == 0xFF0D) c = L'-';
        if (num && !(iswdigit(c) || c == L'.' || c == L'-')) return;
        if (c < 32 || b.size() >= (num ? 16u : g_ar_edit.field == AF_SETNAME ? 32u : 40u)) return;
        b += c;
    };
    if (ch == 8) { if (!b.empty()) b.pop_back(); }
    else if (ch == 0x16) {                                                        // Ctrl+V
        if (OpenClipboard(g_hwnd)) {
            if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
                if (const wchar_t* t = (const wchar_t*)GlobalLock(h)) {
                    for (const wchar_t* q = t; *q && *q != L'\r' && *q != L'\n'; ++q) put(*q);
                    GlobalUnlock(h);
                }
            }
            CloseClipboard();
        }
    } else if (ch >= 32 && ch != 0x7F) put(ch);
    if (g_ar_edit.field == AF_SEARCH) { g_ar_search = b; g_scroll[PNL_ARENA].off = 0; }
    if (g_ar_edit.field == AF_SETNAME) g_ar_name_buf = b;
    return true;
}
// 按键：Enter / Tab / Esc 作用于输入框；没在输入时 ↑ / ↓ 切换卡牌。返回 true = 已处理
static bool arena_key(WPARAM vk) {
    if (g_page != PAGE_ARENA || !g_detail.empty()) return false;
    if (g_ar_edit.field == AF_SETNAME) {                             // 方案名：Enter 确定、Esc 取消
        if (vk == VK_RETURN) { ar_name_apply(); return true; }
        if (vk == VK_ESCAPE) { ar_name_cancel(); return true; }
        return vk == VK_UP || vk == VK_DOWN || vk == VK_TAB;
    }
    if (g_ar_edit.field == AF_QUICK) {                               // 快速评分：Enter / Tab 保存并跳到下一张
        if (vk == VK_ESCAPE) { g_ar_edit = ArEdit(); return true; }
        if (vk == VK_RETURN || vk == VK_TAB || vk == VK_DOWN) { ar_step(1); return true; }
        if (vk == VK_UP) { ar_step(-1); return true; }
        return false;
    }
    if (g_ar_edit.field != AF_NONE) {
        if (vk == VK_ESCAPE) { g_ar_edit = ArEdit(); return true; }
        if (vk == VK_RETURN) { ar_commit(); return true; }
        if (vk == VK_TAB) {
            const int f = g_ar_edit.field;
            const int row = ar_commit();
            const auto* v = ar_ranges();
            if (f >= AF_LO && row >= 0 && v) {
                if (f < AF_RATING) ar_begin(f + 1, row);
                else if (row + 1 < (int)v->size()) ar_begin(AF_LO, row + 1);
            }
            return true;
        }
        return vk == VK_UP || vk == VK_DOWN;            // 输入时不切换卡牌
    }
    if (vk == VK_UP || vk == VK_DOWN) { ar_step(vk == VK_UP ? -1 : 1); return true; }
    return false;
}
// 按钮。返回 true = 竞技场页的按钮
static bool arena_page_button(HWND hwnd, int btn) {
    const bool edits = btn == BTN_AR_ADD || btn == BTN_AR_CLEAR || btn == BTN_AR_IMPORT || btn == BTN_AR_IMPORT_REPLACE
                    || (btn >= BTN_AR_DEL0 && btn < BTN_AR_DEL0 + ARENA_MAX_RANGES);
    if (edits && arena_readonly()) { ar_readonly_msg(); return true; }
    if (btn >= BTN_AR_SET0 && btn < BTN_AR_ROW0) { ar_switch_set((size_t)(btn - BTN_AR_SET0)); return true; }
    switch (btn) {
    case BTN_AR_SET_MORE: {                                          // 全部方案的弹出菜单
        HMENU menu = CreatePopupMenu();
        bool sep = false;
        for (size_t k = 0; k < g_arena_sets.size(); ++k) {
            const ArenaSet& s = g_arena_sets[k];
            if (s.builtin && !sep && k > 0) { AppendMenuW(menu, MF_SEPARATOR, 0, nullptr); sep = true; }
            const bool act = s.name == g_arena_set && s.builtin == g_arena_set_builtin;
            AppendMenuW(menu, MF_STRING | (act ? MF_CHECKED : 0), k + 1, ((s.builtin ? L"内置 · " : L"") + s.name).c_str());
        }
        POINT pt;
        GetCursorPos(&pt);
        const int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
        DestroyMenu(menu);
        if (cmd > 0) ar_switch_set((size_t)(cmd - 1));
        return true;
    }
    case BTN_AR_SET_NEW: ar_name_begin(AN_NEW, arena_free_name(L"新方案")); return true;
    case BTN_AR_SET_COPY: ar_name_begin(AN_COPY, arena_free_name(g_arena_set_builtin ? g_arena_set : g_arena_set + L" 副本")); return true;
    case BTN_AR_SET_RENAME:
        if (arena_readonly()) arena_set_msg(L"内置方案不能改名", true);
        else ar_name_begin(AN_RENAME, g_arena_set);
        return true;
    case BTN_AR_NAME_FIELD: if (g_ar_edit.field != AF_SETNAME) ar_begin(AF_SETNAME, -1); return true;
    case BTN_AR_NAME_OK: ar_name_apply(); return true;
    case BTN_AR_NAME_CANCEL: ar_name_cancel(); return true;
    case BTN_AR_SET_DEL:
        if (arena_readonly()) { arena_set_msg(L"内置方案不能删除", true); return true; }
        if (MessageBoxW(hwnd, (L"删除评分方案“" + g_arena_set + L"”？\n文件会移到回收站，需要时可以从回收站还原。").c_str(),
                        L"删除方案", MB_OKCANCEL | MB_ICONQUESTION) == IDOK) {
            ar_name_cancel();
            arena_delete_set();
        }
        return true;
    case BTN_AR_IMPORT_NEW: {
        std::wstring path;
        if (ar_file_dialog(hwnd, false, path)) { ar_name_cancel(); arena_import_new(path); }
        return true;
    }
    }
    if (btn >= BTN_AR_ROW0) {
        const size_t k = (size_t)(btn - BTN_AR_ROW0);
        if (k < g_ar_list.size()) ar_select(g_ar_list[k]);
        return true;
    }
    if (btn >= BTN_AR_NAT0 && btn <= BTN_AR_NAT0 + 10) { g_ar_nation = btn - BTN_AR_NAT0; g_scroll[PNL_ARENA].off = 0; return true; }
    if (btn >= BTN_AR_RAR0 && btn <= BTN_AR_RAR0 + 5) { g_ar_rarity = btn - BTN_AR_RAR0; g_scroll[PNL_ARENA].off = 0; return true; }
    if (btn >= BTN_AR_RATED0 && btn <= BTN_AR_RATED0 + 2) { g_ar_rated = btn - BTN_AR_RATED0; g_scroll[PNL_ARENA].off = 0; return true; }
    if (btn == BTN_AR_SEARCH) { if (g_ar_edit.field != AF_SEARCH) ar_begin(AF_SEARCH, -1); return true; }
    if (btn == BTN_AR_SEARCH_CLR) { g_ar_search.clear(); g_ar_edit = ArEdit(); g_scroll[PNL_ARENA].off = 0; return true; }
    if (btn == BTN_AR_QUICK) {
        g_arena_quick = !g_arena_quick;
        arena_quick_save();
        g_scroll[PNL_ARENA_EDIT].off = 0;
        if (g_arena_quick && !g_ar_sel.empty()) ar_begin(AF_QUICK, -1);
        else g_ar_edit = ArEdit();
        return true;
    }
    if (btn == BTN_AR_QUICK_FIELD) { if (g_ar_edit.field != AF_QUICK) ar_begin(AF_QUICK, -1); return true; }
    if (btn >= BTN_AR_FIELD0 && btn < BTN_AR_FIELD0 + ARENA_MAX_RANGES * 3) {
        const int row = (btn - BTN_AR_FIELD0) / 3, f = AF_LO + (btn - BTN_AR_FIELD0) % 3;
        if (g_ar_edit.field != f || g_ar_edit.row != row) ar_begin(f, row);
        return true;
    }
    if (btn >= BTN_AR_DEL0 && btn < BTN_AR_DEL0 + ARENA_MAX_RANGES) {
        auto* v = ar_ranges();
        const size_t k = (size_t)(btn - BTN_AR_DEL0);
        if (v && k < v->size()) {
            v->erase(v->begin() + (std::ptrdiff_t)k);
            if (v->empty()) g_arena.erase(g_ar_sel);
            if (arena_save()) arena_set_msg(L"", false);
        }
        return true;
    }
    switch (btn) {
    case BTN_AR_PREV: ar_step(-1); return true;
    case BTN_AR_NEXT: ar_step(1); return true;
    case BTN_AR_ADD: {
        if (g_ar_sel.empty()) return true;
        auto& v = g_arena[g_ar_sel];
        if ((int)v.size() >= ARENA_MAX_RANGES) return true;
        ArenaRange r;
        if (!v.empty()) {
            const int last = v.back().hi, maxc = arena_max_copies(g_ar_sel);
            if (last >= maxc) {
                arena_set_msg(std::wstring(kRarityZh[draft_of(g_ar_sel) ? draft_of(g_ar_sel)->rarity : 1]) + L"卡至多 "
                              + std::to_wstring(maxc) + L" 张，区间已覆盖全部张数，不能再加", true);
                return true;
            }
            r.lo = r.hi = last + 1;
            r.rating = v.back().rating;
        }
        v.push_back(r);
        if (arena_save()) arena_set_msg(L"", false);
        ar_begin(AF_RATING, (int)v.size() - 1);   // 直接输入新区间的评分
        g_ar_edit.buf.clear();
        return true;
    }
    case BTN_AR_CLEAR:
        g_arena.erase(g_ar_sel);
        if (arena_save()) arena_set_msg(L"已清除 " + card_label(g_ar_sel, 0) + L" 的评分", false);
        return true;
    case BTN_AR_IMPORT:
    case BTN_AR_IMPORT_REPLACE: {
        std::wstring path;
        if (!ar_file_dialog(hwnd, false, path)) return true;
        if (btn == BTN_AR_IMPORT_REPLACE
            && MessageBoxW(hwnd, (L"用导入文件里的评分替换方案“" + g_arena_set + L"”的全部评分？\n现有评分会先自动备份。").c_str(),
                           L"导入（替换）", MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
            return true;
        arena_import(path, btn == BTN_AR_IMPORT_REPLACE);
        return true;
    }
    case BTN_AR_EXPORT: {
        std::wstring path;
        if (ar_file_dialog(hwnd, true, path)) arena_export(path);
        return true;
    }
    case BTN_AR_OPEN_DIR: {                                          // 当前方案所在的文件夹
        const std::wstring dir = arena_readonly() ? g_arena_builtin_dir : arena_user_dir();
        CreateDirectoryW(g_live_dir.c_str(), nullptr);
        if (!arena_readonly()) CreateDirectoryW(dir.c_str(), nullptr);
        ShellExecuteW(hwnd, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return true;
    }
    }
    return false;
}

// ---- 主窗口命中测试（wndproc 用）
static int button_at(Gdiplus::PointF p) {
    for (const auto& b : g_buttons) if (b.rc.Contains(p)) return b.id;
    return BTN_NONE;
}
static Gdiplus::PointF logical(LPARAM lp, HWND hwnd, bool screen) {
    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    if (screen) ScreenToClient(hwnd, &pt);
    return Gdiplus::PointF(pt.x / g_scale, pt.y / g_scale);
}

