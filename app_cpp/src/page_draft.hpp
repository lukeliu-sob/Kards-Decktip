// app_cpp/src/page_draft.hpp — 主窗口“选牌记录”页（B-077）
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- 主窗口“选牌记录”页（B-077）
// live\drafts\*.jsonl（DraftRecorder 写的竞技场选牌记录）→ 左：每轮竞技场一行；右上：逐轮回看（这一轮的候选、选了哪张、
// 按当前评分方案的分数）；右下：选到这一轮为止的卡组 + 全部轮次列表（点一行跳到那一轮）。导入 / 导出记录文件，复制最终构筑的卡组代码。
// 仅 UI 线程
static std::vector<DraftRun> g_drafts;          // 新的在前
static std::wstring g_draft_sel;                // 选中的记录（文件名）
static int g_draft_round = -1;                  // 正在看第几轮（picks 下标）；-1 = 最后一轮
static bool g_draft_scan_on = true;             // false：演示 / 自检数据，不扫描目录
static ULONGLONG g_draft_scanned = 0;
static int g_draft_msg_btn = 0;                 // 刚点过的按钮：按钮上显示结果 2 秒
static bool g_draft_msg_ok = false;
static ULONGLONG g_draft_msg_at = 0;
static std::wstring draft_dir() { return g_live_dir + L"\\drafts"; }
static void draft_scan(bool force = false) {
    if (!g_draft_scan_on) return;
    const ULONGLONG now = GetTickCount64();
    if (!force && g_draft_scanned && now - g_draft_scanned < 3000) return;
    g_draft_scanned = now;
    std::vector<DraftRun> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((draft_dir() + L"\\*.jsonl").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            const uint64_t size = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            const DraftRun* old = nullptr;
            for (const auto& x : g_drafts) if (x.file == fd.cFileName) old = &x;
            if (old && old->size == size && CompareFileTime(&old->mtime, &fd.ftLastWriteTime) == 0) { out.push_back(*old); continue; }
            std::string body;
            if (!read_file(draft_dir() + L"\\" + fd.cFileName, body)) continue;
            DraftRun r = draft_parse(body);
            if (r.schema == 0) continue;
            r.file = fd.cFileName; r.size = size; r.mtime = fd.ftLastWriteTime;
            out.push_back(std::move(r));
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(out.begin(), out.end(), [](const DraftRun& a, const DraftRun& b) { return a.file > b.file; });
    g_drafts = std::move(out);
    bool found = false;
    for (const auto& x : g_drafts) found |= x.file == g_draft_sel;
    if (!found) { g_draft_sel = g_drafts.empty() ? L"" : g_drafts[0].file; g_draft_round = -1; }
}
static const DraftRun* draft_selected() {
    for (const auto& x : g_drafts) if (x.file == g_draft_sel) return &x;
    return nullptr;
}
// 构筑的国家：主国 = 总部的国家；盟国 = 其余牌里出现最多的另一个国家（双国家的卡两国都算）
static void draft_nations(const DraftRun& r, std::string& main_key, std::string& ally_key) {
    const int mn = r.hq.empty() ? 0 : hq_nation_of(r.hq);
    main_key = mn >= 1 && mn <= 10 ? kNationKeys[mn] : "";
    int cnt[11] = {};
    for (const auto& [c, k] : r.deck) {
        if (is_hq_name(c)) continue;
        const DraftCard* d = draft_of(c);
        if (!d) continue;
        for (int n = 1; n <= 10; ++n) if (n != mn && (d->nations & (1 << n))) cnt[n] += k;
    }
    int best = 0;
    for (int n = 1; n <= 10; ++n) if (cnt[n] > cnt[best]) best = n;
    ally_key = best ? kNationKeys[best] : "";
}
// 选到第 upto 轮（含）为止的卡组（不含总部），按费用排序
static std::vector<HistCard> draft_deck_upto(const DraftRun& r, int upto) {
    std::map<std::string, int> m;
    for (const auto& [c, k] : r.prior) if (!is_hq_name(c)) m[c] += k;
    for (int i = 0; i <= upto && i < (int)r.picks.size(); ++i) if (!is_hq_name(r.picks[(size_t)i].card)) m[r.picks[(size_t)i].card] += r.picks[(size_t)i].copies;
    if (upto >= (int)r.picks.size() - 1 && r.finished) {
        m.clear();
        for (const auto& [c, k] : r.deck) if (!is_hq_name(c)) m[c] = k;
    }
    std::vector<HistCard> v;
    for (const auto& [c, k] : m) v.push_back({c, k});
    std::sort(v.begin(), v.end(), [](const HistCard& a, const HistCard& b) {
        const CardDetail* da = detail_of(a.name); const CardDetail* db = detail_of(b.name);
        const int ca = da ? da->cost : 99, cb = db ? db->cost : 99;
        return ca != cb ? ca < cb : zh_of(a.name) < zh_of(b.name);
    });
    return v;
}
static std::string draft_deck_code(const DraftRun& r, int* missing) {
    std::string mk, ak; draft_nations(r, mk, ak);
    return deck_code(mk, ak, draft_deck_upto(r, (int)r.picks.size() - 1), missing);
}
// 某一轮候选的分数（当前评分方案）：第 n 张 = 这一轮之前已有的张数 + 1；总部按国家评分
static bool draft_option_rating(const DraftRun& r, int round, const DraftOption& o, double& out) {
    if (is_hq_name(o.name)) { const int n = hq_nation_of(o.name); return n && arena_rating_of(g_arena, arena_nation_id(n), 1, out); }
    int have = 0;
    if (const auto it = r.prior.find(o.name); it != r.prior.end()) have += it->second;
    for (int i = 0; i < round && i < (int)r.picks.size(); ++i) if (r.picks[(size_t)i].card == o.name) have += r.picks[(size_t)i].copies;
    if (arena_rating_of(g_arena, o.name, have + 1, out)) return true;
    const std::string base = strip_variant(o.name);
    return base != o.name && arena_rating_of(g_arena, base, have + 1, out);
}
static std::wstring draft_status(const DraftRun& r) {
    return r.finished ? L"已选满" : L"未选完";
}
static std::wstring draft_title(const DraftRun& r) {
    std::string mk, ak; draft_nations(r, mk, ak);
    std::wstring s = hist_factions(mk, ak);
    if (!r.hq.empty()) s += L" · " + card_label(r.hq, 0);
    return s;
}
static bool draft_file_dialog(HWND hwnd, bool save, std::wstring& path, const std::wstring& def_name) {
    wchar_t buf[4096] = L"";
    if (save) wcscpy_s(buf, def_name.c_str());
    OPENFILENAMEW of{};
    of.lStructSize = sizeof(of);
    of.hwndOwner = hwnd;
    of.lpstrFilter = L"选牌记录 (*.jsonl)\0*.jsonl\0所有文件 (*.*)\0*.*\0";
    of.lpstrFile = buf;
    of.nMaxFile = (DWORD)(sizeof(buf) / sizeof(buf[0]));
    of.lpstrDefExt = L"jsonl";
    of.lpstrTitle = save ? L"导出选牌记录" : L"导入选牌记录";
    of.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&of) : GetOpenFileNameW(&of))) return false;
    path = buf;
    return true;
}
// 导入：校验是选牌记录（有 draft_header 和至少一张牌），复制进记录目录（重名加序号），返回新文件名；失败返回空
static std::wstring draft_import(const std::wstring& src) {
    std::string body;
    if (!read_file(src, body)) return L"";
    const DraftRun r = draft_parse(body);
    if (r.schema == 0 || r.deck.empty()) return L"";
    CreateDirectoryW(g_live_dir.c_str(), nullptr);
    CreateDirectoryW(draft_dir().c_str(), nullptr);
    std::wstring stem = src.substr(src.find_last_of(L"\\/") + 1);
    if (stem.size() > 6 && stem.compare(stem.size() - 6, 6, L".jsonl") == 0) stem.resize(stem.size() - 6);
    std::wstring name = stem + L".jsonl";
    for (int k = 2; GetFileAttributesW((draft_dir() + L"\\" + name).c_str()) != INVALID_FILE_ATTRIBUTES && k < 100; ++k)
        name = stem + L"-" + std::to_wstring(k) + L".jsonl";
    std::ofstream f(draft_dir() + L"\\" + name, std::ios::binary | std::ios::trunc);
    if (!f) return L"";
    f.write(body.data(), (std::streamsize)body.size());
    return f ? name : L"";
}

// 一张候选卡（逐轮回看用）：卡图 + 卡名 + ×N + 分数；选中的那张描边
static void draft_option_tile(Gdiplus::Graphics& g, Gdiplus::RectF r, const DraftRun& run, int round, const DraftOption& o, bool chosen) {
    const bool hot = hovered(r);
    fill_round(g, r, 12, chosen ? ui::ACCENT_SOFT : hot ? ui::ROW_HOT : ui::ROW);
    stroke_round(g, r, 12, chosen ? ui::ACCENT : ui::HAIR, chosen ? 2.f : 1.f);
    const float art = std::min(r.Width - 24, r.Height - 70);
    if (!o.name.empty()) card_tile(g, o.name, Gdiplus::RectF(r.X + (r.Width - art) / 2, r.Y + 10, art, art), 10);
    text(g, o.name.empty() ? std::wstring(L"未知卡牌") : card_label(o.name, 0), Gdiplus::RectF(r.X + 6, r.Y + art + 14, r.Width - 12, 22),
         12, chosen ? ui::ACCENT_TXT : ui::NAME, chosen, 1);
    std::wstring sub;
    if (o.copies > 1) sub += L"×" + std::to_wstring(o.copies);
    double score = 0;
    if (draft_option_rating(run, round, o, score)) {
        wchar_t b[32]; swprintf(b, 32, L"%g 分", score);
        sub += (sub.empty() ? L"" : L" · ") + std::wstring(b);
    }
    if (chosen) sub += (sub.empty() ? L"" : L" · ") + std::wstring(L"已选");
    text(g, sub, Gdiplus::RectF(r.X + 6, r.Y + art + 36, r.Width - 12, 20), 10.5f, chosen ? ui::ACCENT_TXT : ui::SMALL, false, 1);
    if (!o.name.empty()) {
        g_clicks.push_back({r, o.name});
        g_app.hovers.push_back({to_rect(r), card_tip(o.name, 0, L"")});
    }
}

// 演示 / 自检：用竞技场卡池合成一轮选牌（苏联总部 + 美国盟国），逐帧喂给 DraftRecorder，返回它写出的记录行。
// rounds = 选到第几轮为止（含选总部那一轮）；skip_opts = 这一轮的候选不给（模拟没读到候选）
static std::vector<std::string> demo_draft_lines(int rounds, int skip_opts = -1) {
    std::vector<std::string> lines;
    DraftRecorder rec; rec.capture = &lines;
    std::vector<std::string> pool;
    for (size_t i = 0; i < kDraftPoolCount; ++i) {
        const DraftCard& c = kDraftPool[i];
        if ((c.nations & ((1 << 4) | (1 << 5))) && !is_hq_name(c.id)) pool.push_back(c.id);
    }
    std::vector<std::string> hqs;
    for (size_t i = 0; i < kHqNationsCount && hqs.size() < 3; ++i)
        if ((kHqNations[i].nation == 4 || kHqNations[i].nation == 5 || kHqNations[i].nation == 1)
            && std::string(kHqNations[i].id).find("_ai_") == std::string::npos && !zh_of(kHqNations[i].id).empty() && zh_of(kHqNations[i].id) != kHqNations[i].id)
            hqs.push_back(kHqNations[i].id);
    if (hqs.empty()) hqs.push_back("card_location_stalingrad");
    TrackerView v;
    v.s.draft.supported = v.s.draft.found = v.s.draft.picked_supported = true;
    v.s.draft.total = 40;
    size_t at = 0;
    for (int r = 0; r < rounds && !pool.empty(); ++r) {
        DraftState& d = v.s.draft;
        d.options.clear();
        for (int k = 0; k < 3; ++k) {
            DraftOption o; o.index = k;
            o.name = r == 0 ? (k < (int)hqs.size() ? hqs[(size_t)k] : hqs[0]) : pool[(at + (size_t)k * 7) % pool.size()];
            o.copies = r > 0 && (r + k) % 5 == 0 ? 2 : 1;
            d.options.push_back(o);
        }
        if (r == skip_opts) d.options.clear();
        rec.update(v);                                       // 候选出现
        const int pick = r == 0 ? 0 : (r * 2) % 3;
        const DraftOption chosen = r == skip_opts ? DraftOption{pool[at % pool.size()], 0, 1} : d.options[(size_t)pick];
        d.picked[chosen.name] += chosen.copies;
        d.picked_total += chosen.copies;
        DraftState next = d;                                 // 选中的那一帧：候选已换成下一轮
        for (auto& o : next.options) o.name = pool[(at + 101) % pool.size()];
        v.s.draft = next;
        rec.update(v);
        at += 3;
        if (rec.finished) break;
    }
    return lines;
}
static DraftRun demo_draft_run(int rounds) {
    std::string body;
    for (const auto& l : demo_draft_lines(rounds)) body += l + "\n";
    DraftRun r = draft_parse(body);
    r.file = L"20261118-093000.jsonl";
    r.start = "2026-11-18T09:30:00";
    return r;
}

static void draw_draft_page(Gdiplus::Graphics& gfx, Gdiplus::RectF rList, Gdiplus::RectF rRound, Gdiplus::RectF rDeck) {
    draft_scan();
    const DraftRun* sel = draft_selected();
    // ---- 左：选牌记录列表
    {
        Gdiplus::RectF in = panel(gfx, rList, L"选牌记录", g_drafts.empty() ? L"" : std::to_wstring(g_drafts.size()) + L" 轮");
        float y = in.Y - 4;
        add_button(gfx, Gdiplus::RectF(in.X, y, 70, 30), L"刷新", BTN_DR_REFRESH, false);
        {
            const bool recent = g_draft_msg_btn == BTN_DR_IMPORT && GetTickCount64() - g_draft_msg_at < 2000;
            add_button(gfx, Gdiplus::RectF(in.X + 78, y, 70, 30), !recent ? L"导入" : g_draft_msg_ok ? L"已导入" : L"不是选牌记录",
                       BTN_DR_IMPORT, recent && g_draft_msg_ok);
        }
        add_button(gfx, Gdiplus::RectF(in.X + 156, y, 104, 30), L"打开文件夹", BTN_DR_OPEN_DIR, false);
        y += 40;
        Gdiplus::RectF view(in.X, y, in.Width, in.Y + in.Height - y);
        Scroller sc(gfx, PNL_DRAFT, rList, view);
        if (g_drafts.empty())
            sc.note(L"还没有选牌记录。连接游戏后进入竞技场选牌，每选一张都会自动记下这一轮的候选和你的选择。", 60);
        const float RH = 60;
        for (size_t k = 0; k < g_drafts.size(); ++k) {
            const DraftRun& d = g_drafts[k];
            Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
            sc.y += RH + 6;
            if (!sc.visible(r)) continue;
            const bool is_sel = d.file == g_draft_sel, hot = sc.hot(r);
            fill_round(gfx, r, 10, is_sel || hot ? ui::ROW_HOT : ui::ROW);
            stroke_round(gfx, r, 10, is_sel ? ui::ACCENT : hot ? with_alpha(ui::ACCENT, 0x40) : ui::HAIR, is_sel ? 1.4f : 1.f);
            Gdiplus::RectF badge(r.X + 10, r.Y + 10, 40, 40);
            if (!d.hq.empty()) card_tile(gfx, d.hq, badge, 10);
            else { fill_round(gfx, badge, 10, ui::MUTED_BG); text(gfx, L"?", badge, 15, ui::MUTED_TXT, true, 1); }
            std::wstring l1 = hist_time(d.start) + L" · " + std::to_wstring(d.count()) + L" / " + std::to_wstring(d.total) + L" 张";
            text(gfx, l1, Gdiplus::RectF(r.X + 60, r.Y + 7, r.Width - 70, 24), 13, ui::NAME, true);
            text(gfx, draft_title(d) + L" · " + draft_status(d), Gdiplus::RectF(r.X + 60, r.Y + 31, r.Width - 70, 22), 11, ui::SMALL);
            g_buttons.push_back({r, BTN_DR_ROW0 + (int)k});
            ar_clip_last_button(view);
        }
        sc.finish();
    }
    // ---- 右上：逐轮回看
    {
        const int n = sel ? (int)sel->picks.size() : 0;
        const int cur = !sel || !n ? -1 : g_draft_round < 0 || g_draft_round >= n ? n - 1 : g_draft_round;
        Gdiplus::RectF in = panel(gfx, rRound, L"逐轮回看", cur >= 0 ? L"第 " + std::to_wstring(sel->picks[(size_t)cur].round) + L" 轮 / 共 "
                                                             + std::to_wstring(n) + L" 轮" : L"");
        if (!sel) text(gfx, L"从左侧选择一轮竞技场", Gdiplus::RectF(in.X + 4, in.Y, in.Width - 8, 26), 11.5f, ui::SMALL);
        else if (cur < 0) text(gfx, L"这一轮还没有记下选牌", Gdiplus::RectF(in.X + 4, in.Y, in.Width - 8, 26), 11.5f, ui::SMALL);
        else {
            const DraftPickRec& p = sel->picks[(size_t)cur];
            float bx = in.X;
            add_button(gfx, Gdiplus::RectF(bx, in.Y - 4, 70, 30), L"第一轮", BTN_DR_FIRST, false); bx += 78;
            add_button(gfx, Gdiplus::RectF(bx, in.Y - 4, 70, 30), L"上一轮", BTN_DR_PREV, false); bx += 78;
            add_button(gfx, Gdiplus::RectF(bx, in.Y - 4, 70, 30), L"下一轮", BTN_DR_NEXT, false); bx += 78;
            add_button(gfx, Gdiplus::RectF(bx, in.Y - 4, 70, 30), L"最后", BTN_DR_LAST, false); bx += 78;
            const std::wstring set = g_arena_set.empty() ? L"" : L"分数按评分方案“" + g_arena_set + L"”";
            text(gfx, set, Gdiplus::RectF(bx + 4, in.Y - 4, in.X + in.Width - bx - 8, 30), 10.5f, ui::SMALL, false, 2);
            const float top = in.Y + 36, h = in.Y + in.Height - top;
            if (p.options.empty()) {
                Gdiplus::RectF r(in.X, top, std::min(200.f, in.Width), h);
                DraftOption o; o.name = p.card; o.copies = p.copies;
                draft_option_tile(gfx, r, *sel, cur, o, true);
                text(gfx, L"这一轮的候选没有记下（开始记录前已选，或选得太快）", Gdiplus::RectF(r.X + r.Width + 12, top, in.Width - r.Width - 16, 40),
                     11.5f, ui::SMALL, false, 0, true);
            } else {
                const int k = (int)p.options.size();
                const float gap = 14, w = std::min(220.f, (in.Width - gap * (k - 1)) / k);
                const float x0 = in.X + (in.Width - (w * k + gap * (k - 1))) / 2;
                for (int i = 0; i < k; ++i)
                    draft_option_tile(gfx, Gdiplus::RectF(x0 + i * (w + gap), top, w, std::min(h, w + 70)), *sel, cur, p.options[(size_t)i],
                                      i == p.choice);
            }
        }
    }
    // ---- 右下：卡组（选到这一轮为止）+ 全部轮次
    {
        const int n = sel ? (int)sel->picks.size() : 0;
        const int cur = !sel || !n ? -1 : g_draft_round < 0 || g_draft_round >= n ? n - 1 : g_draft_round;
        Gdiplus::RectF in = panel(gfx, rDeck, L"卡组与每轮选择", sel ? draft_title(*sel) : L"");
        Gdiplus::RectF view = in;
        if (sel) {
            float bx = in.X;
            for (int id : {BTN_DR_EXPORT, BTN_DR_COPY}) {
                const bool recent = g_draft_msg_btn == id && GetTickCount64() - g_draft_msg_at < 2000;
                const std::wstring lbl = id == BTN_DR_EXPORT ? (!recent ? L"导出记录" : g_draft_msg_ok ? L"已导出" : L"导出失败")
                                                             : (!recent ? L"复制卡组代码" : g_draft_msg_ok ? L"已复制" : L"有卡缺代码");
                const float bw = id == BTN_DR_COPY ? 118.f : 96.f;
                add_button(gfx, Gdiplus::RectF(bx, in.Y - 4, bw, 30), lbl, id, recent && g_draft_msg_ok);
                bx += bw + 8;
            }
            view = Gdiplus::RectF(in.X, in.Y + 34, in.Width, in.Height - 34);
        }
        const float colw = (view.Width - 12 - SCROLLBAR_W) / 2;
        // 左列：卡组（随面板一起滚动）
        Scroller sc(gfx, PNL_DRAFT_DECK, rDeck, Gdiplus::RectF(view.X, view.Y, colw + 6, view.Height));
        if (!sel) sc.note(L"从左侧选择一轮竞技场");
        else {
            const auto cards = draft_deck_upto(*sel, cur);
            int total = 0; for (const auto& c : cards) total += c.count;
            const std::wstring sub = cur >= 0 && cur < n - 1 ? L"选到第 " + std::to_wstring(sel->picks[(size_t)cur].round) + L" 轮为止"
                                   : sel->finished ? L"最终构筑" : L"目前已选";
            sc.y = hist_deck_col(gfx, sc, sc.x(), sc.y, colw, L"卡组", std::to_wstring(total) + L" / " + std::to_wstring(sel->total) + L" 张",
                                 sub, cards, L"还没有选到牌", 0, &view);
        }
        sc.finish();
        // 右列：每轮的选择（点一行跳到那一轮）
        Scroller sr(gfx, PNL_DRAFT_ROUNDS, rDeck, Gdiplus::RectF(view.X + colw + 12, view.Y, view.Width - colw - 12, view.Height));
        if (sel) {
            if (!sel->prior.empty()) {
                int pc = 0; for (const auto& [c, k] : sel->prior) if (!is_hq_name(c)) pc += k;
                sr.note(L"开始记录前已选 " + std::to_wstring(pc) + L" 张（没有候选）", 26);
            }
            const float RH = 30;
            for (int i = 0; i < n; ++i) {
                const DraftPickRec& p = sel->picks[(size_t)i];
                Gdiplus::RectF r(sr.x(), sr.y, sr.w(), RH);
                sr.y += RH + 3;
                if (!sr.visible(r)) continue;
                const bool on = i == cur, hot = sr.hot(r);
                fill_round(gfx, r, 8, on ? ui::ACCENT_SOFT : hot ? ui::ROW_HOT : ui::ROW);
                text(gfx, std::to_wstring(p.round), Gdiplus::RectF(r.X + 2, r.Y, 30, RH), 11, on ? ui::ACCENT_TXT : ui::SMALL, true, 1);
                card_tile(gfx, p.card, Gdiplus::RectF(r.X + 34, r.Y + 4, RH - 8, RH - 8), 5);
                std::wstring t = card_label(p.card, 0) + (p.copies > 1 ? L" ×" + std::to_wstring(p.copies) : L"");
                if (!p.options.empty()) {
                    std::wstring others;
                    for (int j = 0; j < (int)p.options.size(); ++j)
                        if (j != p.choice) others += (others.empty() ? L"" : L"、") + card_label(p.options[(size_t)j].name, 0);
                    if (!others.empty()) t += L"   （未选：" + others + L"）";
                }
                text(gfx, t, Gdiplus::RectF(r.X + 34 + RH - 2, r.Y, r.Width - 34 - RH, RH), 11.5f, on ? ui::ACCENT_TXT : ui::NAME, on);
                g_buttons.push_back({r, BTN_DR_RD0 + i});
                Gdiplus::RectF vc;
                if (Gdiplus::RectF::Intersect(vc, r, sr.ps.view)) g_buttons.back().rc = vc; else g_buttons.pop_back();
            }
        }
        sr.finish();
    }
}

static bool draft_page_button(HWND hwnd, int btn) {
    const DraftRun* sel = draft_selected();
    const int n = sel ? (int)sel->picks.size() : 0;
    const int cur = !n ? -1 : g_draft_round < 0 || g_draft_round >= n ? n - 1 : g_draft_round;
    if (btn >= BTN_DR_RD0) { if (btn - BTN_DR_RD0 < n) g_draft_round = btn - BTN_DR_RD0; return true; }
    if (btn >= BTN_DR_ROW0) {
        const size_t k = (size_t)(btn - BTN_DR_ROW0);
        if (k < g_drafts.size() && g_drafts[k].file != g_draft_sel) {
            g_draft_sel = g_drafts[k].file; g_draft_round = -1;
            g_scroll[PNL_DRAFT_DECK].off = 0; g_scroll[PNL_DRAFT_ROUNDS].off = 0;
        }
        return true;
    }
    switch (btn) {
    case BTN_DR_REFRESH: draft_scan(true); return true;
    case BTN_DR_FIRST: if (n) g_draft_round = 0; return true;
    case BTN_DR_PREV: if (cur > 0) g_draft_round = cur - 1; return true;
    case BTN_DR_NEXT: if (cur >= 0 && cur + 1 < n) g_draft_round = cur + 1; return true;
    case BTN_DR_LAST: g_draft_round = -1; return true;
    case BTN_DR_OPEN_DIR:
        CreateDirectoryW(g_live_dir.c_str(), nullptr);
        CreateDirectoryW(draft_dir().c_str(), nullptr);
        ShellExecuteW(hwnd, L"open", draft_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return true;
    case BTN_DR_IMPORT: {
        std::wstring path;
        if (!draft_file_dialog(hwnd, false, path, L"")) return true;
        const std::wstring name = draft_import(path);
        g_draft_msg_btn = btn; g_draft_msg_at = GetTickCount64(); g_draft_msg_ok = !name.empty();
        if (!name.empty()) { draft_scan(true); g_draft_sel = name; g_draft_round = -1; }
        return true;
    }
    case BTN_DR_EXPORT: {
        if (!sel) return true;
        std::wstring path;
        if (!draft_file_dialog(hwnd, true, path, sel->file)) return true;
        g_draft_msg_btn = btn; g_draft_msg_at = GetTickCount64();
        g_draft_msg_ok = CopyFileW((draft_dir() + L"\\" + sel->file).c_str(), path.c_str(), FALSE) != 0;
        return true;
    }
    case BTN_DR_COPY: {
        if (!sel) return true;
        int miss = 0;
        const std::string code = draft_deck_code(*sel, &miss);
        g_draft_msg_btn = btn; g_draft_msg_at = GetTickCount64();
        g_draft_msg_ok = !code.empty() && miss == 0 && copy_to_clipboard(hwnd, widen(code));
        return true;
    }
    }
    return false;
}
