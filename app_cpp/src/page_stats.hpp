// app_cpp/src/page_stats.hpp — 主窗口“统计”页（B-069 / B-076）
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- 主窗口“统计”页（B-069）
// 左上：各模式胜率（点一行 = 下面两块只统计这个模式）；左下：套牌胜率（按我方卡组代码分组）；右上：卡组对阵（我方 vs 对方的
// 主国家 / 国家组合）；右下：排行榜（B-076：游戏里打开过的天梯 / 锦标赛排行榜，与上一次记录相比的名次变化）与我的结算段位变化。
// 数据：对局记录（g_hist，与对局记录页同一份扫描）、live\leaderboards\*.jsonl（LeaderLog 写）。对方的国家与卡组只用记录里有的
// （对局结束后才公开完整卡组）。各块的汇总函数分开：stats_by_mode / stats_by_deck / stats_matchups / board_snapshots / rank_history。仅 UI 线程
struct StatRow {
    std::string key;                    // 分组键（模式键 / 卡组代码 / 国家组合）
    std::wstring label, sub;
    std::string card;                   // 行首卡图（套牌：总部），空 = 无
    std::wstring tip;                   // 悬停说明（套牌：卡组内容）
    bool child = false;                 // 子项（锦标赛下的各项赛事）：缩进显示
    int games = 0, wins = 0, losses = 0;
    double rate() const { return wins + losses ? (double)wins / (wins + losses) : -1; }
};
static int g_st_mode = -1;                       // 模式筛选：-1 全部，否则 g_st_modes 下标
static int g_st_period = HP_ALL;                 // 时间筛选（B-097）：HistPeriod，三块对局统计都按它，和模式筛选叠加
static std::vector<std::string> g_st_modes;      // 上一帧列出的模式（按钮序号 → 模式键；"tour" = 锦标赛全部赛事）
static bool g_st_pairs = false;                  // 对阵：false 按主国家，true 按国家组合（主国 + 盟国）
static int g_st_board = 0;                       // 排行榜页签：g_st_tabs 下标
static std::vector<std::string> g_st_tabs;       // 上一帧列出的页签（排行榜种类，最后一个是 "me" 我的排名）
static bool st_in_period(const HistMatch& m) { return hist_in_period(m.start, hist_period_now(g_st_period)); }
static bool st_in_mode(const HistMatch& m) {
    if (g_st_mode < 0 || g_st_mode >= (int)g_st_modes.size()) return true;
    const std::string& k = g_st_modes[(size_t)g_st_mode];
    return k == "tour" ? hist_is_tour(m.mode) : m.mode == k;
}
// 筛选范围的名字：锦标赛的子项带上“锦标赛 · ”
static std::wstring st_mode_title(const std::string& k) {
    return k == "tour" ? L"锦标赛" : hist_is_tour(k) ? L"锦标赛 · " + hist_tour_sub_zh(k) : hist_mode_zh(k);
}
static void st_add(StatRow& r, const HistMatch& m) { ++r.games; r.wins += m.result == "win"; r.losses += m.result == "loss"; }
// 各模式：第一行是全部；只计时间筛选内的局，但模式行按全部记录列出（时间段里没有对局的记 0 局，切换时间时选中的模式行不变）；各项锦标赛赛事归在“锦标赛”（键 "tour"）下作为子项，紧跟在它后面（只有认不出赛事的对局时不列子项）
static std::vector<StatRow> stats_by_mode(const std::vector<HistMatch>& hist) {
    std::vector<StatRow> out(1);
    out[0].label = L"全部模式";
    std::map<std::string, size_t> at;
    StatRow tour; tour.key = "tour"; tour.label = L"锦标赛";
    bool tour_seen = false;
    for (const auto& m : hist) {
        const bool in = st_in_period(m);
        if (in) st_add(out[0], m);
        if (hist_is_tour(m.mode)) { tour_seen = true; if (in) st_add(tour, m); }
        auto it = at.find(m.mode);
        if (it == at.end()) {
            it = at.insert({m.mode, out.size()}).first;
            StatRow r; r.key = m.mode;
            r.child = hist_is_tour(m.mode);
            r.label = r.child ? hist_tour_sub_zh(m.mode) : hist_mode_zh(m.mode);
            out.push_back(r);
        }
        if (in) st_add(out[it->second], m);
    }
    // 模式按 kHistModes 的顺序；“锦标赛”排在第一项赛事的位置，子项跟在后面
    auto order = [](const std::string& k) { for (int i = 0; i < HIST_MODE_N; ++i) if (k == kHistModes[i]) return i; return HIST_MODE_N; };
    std::sort(out.begin() + 1, out.end(), [&](const StatRow& a, const StatRow& b) { return order(a.key) < order(b.key); });
    if (tour_seen) {
        size_t first = 1, n = 0;
        while (first < out.size() && !out[first].child) ++first;
        while (first + n < out.size() && out[first + n].child) ++n;
        if (n == 1 && out[first].key == "tournament") out.erase(out.begin() + (long long)first);   // 只有认不出赛事的：不列子项
        out.insert(out.begin() + (long long)first, tour);
    }
    return out;
}
// 套牌：记下或认出了套牌（hist_deck_name）的按套牌编号分组（改过卡组也算同一套），否则按卡组代码（没有代码时按国家 + 总部）；局数多的在前。
// 标题是套牌名（取最近一局的；没记下时用卡组里张数最多的几张牌代替），小字是主国 + 盟国（B-078）
static std::vector<StatRow> stats_by_deck(const std::vector<HistMatch>& hist) {
    std::vector<StatRow> out;
    std::map<std::string, size_t> at;
    for (const auto& m : hist) {   // g_hist 新的在前：每组第一次出现的是最近一局
        if (!st_in_period(m) || !st_in_mode(m) || m.my_deck.empty()) continue;
        int miss = 0;
        long long did = -1;
        const std::string dname = hist_deck_name(m, &did);
        std::string key = did > 0 ? "id:" + std::to_string(did) : deck_code(m.me_main, m.me_ally, m.my_deck, &miss);
        if (key.empty()) key = m.me_main + "+" + m.me_ally + "|" + m.my_hq;
        auto it = at.find(key);
        if (it == at.end()) {
            it = at.insert({key, out.size()}).first;
            StatRow r; r.key = key; r.card = m.my_hq;
            if (!dname.empty()) r.label = widen(dname);
            else {
                std::vector<HistCard> top = m.my_deck;
                std::stable_sort(top.begin(), top.end(), [](const HistCard& a, const HistCard& b) { return a.count > b.count; });
                for (size_t i = 0; i < top.size() && i < 3; ++i) r.label += (i ? L"、" : L"") + card_label(top[i].name, 0);
            }
            r.sub = hist_factions(m.me_main, m.me_ally);
            if (!m.my_hq.empty()) r.tip = L"总部 " + card_label(m.my_hq, 0) + L"\n";
            for (const auto& c : m.my_deck) r.tip += card_label(c.name, 0) + L" ×" + std::to_wstring(c.count) + L"\n";
            out.push_back(r);
        }
        st_add(out[it->second], m);
    }
    std::stable_sort(out.begin(), out.end(), [](const StatRow& a, const StatRow& b) { return a.games > b.games; });
    return out;
}
// 对阵：我方 vs 对方（主国家，或主国 + 盟国）；对方国家没记下的局不算
static std::vector<StatRow> stats_matchups(const std::vector<HistMatch>& hist, bool pairs) {
    std::vector<StatRow> out;
    std::map<std::string, size_t> at;
    for (const auto& m : hist) {
        if (!st_in_period(m) || !st_in_mode(m) || m.opp_main.empty() || m.me_main.empty()) continue;
        const std::string my = pairs ? m.me_main + "+" + m.me_ally : m.me_main, op = pairs ? m.opp_main + "+" + m.opp_ally : m.opp_main;
        const std::string key = my + "|" + op;
        auto it = at.find(key);
        if (it == at.end()) {
            it = at.insert({key, out.size()}).first;
            StatRow r; r.key = key;
            r.label = (pairs ? hist_factions(m.me_main, m.me_ally) : hist_nation(m.me_main)) + L"  vs  "
                    + (pairs ? hist_factions(m.opp_main, m.opp_ally) : hist_nation(m.opp_main));
            out.push_back(r);
        }
        st_add(out[it->second], m);
    }
    std::stable_sort(out.begin(), out.end(), [](const StatRow& a, const StatRow& b) { return a.games > b.games; });
    return out;
}

// 排行榜记录（live\leaderboards\<kind>.jsonl）：每种按时间先后的快照
struct BoardSnap { long long ms = 0; std::string iso; LeaderBoard b; };
struct BoardFile { std::string kind; uint64_t size = 0; FILETIME mtime{}; std::vector<BoardSnap> snaps; };
static std::vector<BoardFile> g_boards;
static ULONGLONG g_boards_scanned = 0;
static bool g_boards_scan_on = true;            // false：演示 / 自检数据，不扫描目录
static std::wstring board_dir() { return g_live_dir + L"\\leaderboards"; }
static std::vector<BoardSnap> board_snapshots(const std::string& content) {
    std::vector<BoardSnap> out;
    size_t p = 0;
    while (p < content.size()) {
        size_t e = content.find('\n', p);
        if (e == std::string::npos) e = content.size();
        std::string ln = content.substr(p, e - p);
        p = e + 1;
        BoardSnap s;
        if (board_parse_line(ln, s.b, s.ms, s.iso)) out.push_back(std::move(s));
    }
    return out;
}
static void board_scan(bool force = false) {
    if (!g_boards_scan_on) return;
    const ULONGLONG now = GetTickCount64();
    if (!force && g_boards_scanned && now - g_boards_scanned < 3000) return;
    g_boards_scanned = now;
    std::vector<BoardFile> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((board_dir() + L"\\*.jsonl").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            const uint64_t size = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            std::wstring stem = fd.cFileName; stem.resize(stem.size() - 6);
            const std::string kind = narrow(stem);
            const BoardFile* old = nullptr;
            for (const auto& x : g_boards) if (x.kind == kind) old = &x;
            if (old && old->size == size && CompareFileTime(&old->mtime, &fd.ftLastWriteTime) == 0) { out.push_back(*old); continue; }
            std::string body;
            if (!read_file(board_dir() + L"\\" + fd.cFileName, body)) continue;
            BoardFile f; f.kind = kind; f.size = size; f.mtime = fd.ftLastWriteTime; f.snaps = board_snapshots(body);
            if (!f.snaps.empty()) out.push_back(std::move(f));
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    auto order = [](const std::string& k) { return k == "ladder" ? 0 : k == "knockout" ? 1 : k == "tourney" ? 2 : k == "championship" ? 3 : 4; };
    std::sort(out.begin(), out.end(), [&](const BoardFile& a, const BoardFile& b) { return order(a.kind) < order(b.kind); });
    g_boards = std::move(out);
}
static std::wstring board_kind_zh(const std::string& k) {
    return k == "ladder" ? L"军官俱乐部" : k == "knockout" ? L"淘汰赛" : k == "tourney" ? L"锦标赛" : k == "championship" ? L"世界锦标赛"
         : k == "me" ? L"我的排名" : widen(k);
}
static std::wstring board_score_zh(const std::string& f) {
    return f == "officer_elo" || f == "elo" || f == "club_elo" || f == "rating" ? L"分数" : f == "cups" ? L"奖杯" : f == "stars" ? L"星" : f == "total_score" || f == "score" || f == "points" ? L"积分" : L"";
}
// 名次变化：与上一份内容不同的快照比；新上榜返回 INT_MIN
static int board_trend(const LeaderBoard& prev, const LeaderRow& r) {
    for (const auto& p : prev.rows) if (p.name == r.name) return p.rank - r.rank;
    return INT_MIN;
}
// 我的结算段位变化（对局记录里的 rank_result），新的在前
static std::vector<const HistMatch*> rank_history(const std::vector<HistMatch>& hist) {
    std::vector<const HistMatch*> out;
    for (const auto& m : hist) if (m.has_rank) out.push_back(&m);
    return out;
}

// 胜率条（行右侧）：底色 + 胜率部分；rate < 0（没有分出胜负的局）只画底
static void st_rate_bar(Gdiplus::Graphics& g, Gdiplus::RectF r, double rate) {
    fill_round(g, r, r.Height / 2, ui::MUTED_BG);
    if (rate > 0) fill_round(g, Gdiplus::RectF(r.X, r.Y, std::max(r.Height, (float)(r.Width * rate)), r.Height), r.Height / 2,
                             rate >= 0.5 ? ui::OK : ui::WAIT);
}
static std::wstring st_rate_text(const StatRow& r) {
    const double v = r.rate();
    if (v < 0) return L"—";
    wchar_t b[16]; swprintf(b, 16, L"%.0f%%", v * 100);
    return b;
}
// 一行统计：[卡图] 标题 / 小字；右侧 胜负 + 胜率条 + 百分比。btn ≠ 0 时整行可点
static void st_row(Gdiplus::Graphics& g, Scroller& sc, const StatRow& r, bool on, int btn, const Gdiplus::RectF& clip) {
    const float RH = r.sub.empty() ? 36.f : 48.f, ind = r.child ? 24.f : 0.f;
    Gdiplus::RectF rr(sc.x() + ind, sc.y, sc.w() - ind, RH);
    sc.y += RH + 4;
    if (!sc.visible(rr)) return;
    const bool hot = sc.hot(rr);
    fill_round(g, rr, 9, on ? ui::ACCENT_SOFT : hot && btn ? ui::ROW_HOT : ui::ROW);
    if (on) stroke_round(g, rr, 9, ui::ACCENT, 1.2f);
    float x = rr.X + 10;
    if (!r.card.empty()) { card_tile(g, r.card, Gdiplus::RectF(x - 4, rr.Y + 5, RH - 10, RH - 10), 6); x += RH - 6; }
    const float rw = 190;
    text(g, r.label, Gdiplus::RectF(x, rr.Y + (r.sub.empty() ? 0 : 4), rr.X + rr.Width - rw - x, r.sub.empty() ? RH : 22), 12,
         on ? ui::ACCENT_TXT : ui::NAME, true);
    if (!r.sub.empty()) text(g, r.sub, Gdiplus::RectF(x, rr.Y + 25, rr.X + rr.Width - rw - x, 20), 10.5f, ui::SMALL);
    const float rx = rr.X + rr.Width - rw;
    text(g, std::to_wstring(r.games) + L" 局 · " + std::to_wstring(r.wins) + L" 胜 " + std::to_wstring(r.losses) + L" 负",
         Gdiplus::RectF(rx, rr.Y + RH / 2 - 17, rw - 54, 18), 10.5f, ui::SUB);
    st_rate_bar(g, Gdiplus::RectF(rx, rr.Y + RH / 2 + 4, rw - 60, 7), r.rate());
    text(g, st_rate_text(r), Gdiplus::RectF(rr.X + rr.Width - 52, rr.Y, 46, RH), 13, r.rate() >= 0.5 ? ui::OK : ui::NAME, true, 2);
    if (!r.tip.empty()) sc.hover(rr, r.tip);
    if (btn) { g_buttons.push_back({rr, btn}); ar_clip_last_button(clip); }
}

// 统计页汇总缓存键：只依赖对局扫描版本号、卡组本版本号与列表摘要，不依赖 vector 地址（hist_scan 未变化时不失效）
static uint64_t stats_cache_key(const std::vector<HistMatch>& hist) {
    uint64_t h = 14695981039346656037ULL;
    auto mix = [&](uint64_t v) { h ^= v; h *= 1099511628211ULL; };
    mix(g_hist_ver);
    mix(g_decks.ver.load(std::memory_order_relaxed));
    mix(hist.size());
    if (!hist.empty()) {
        for (const HistMatch* p : {&hist.front(), &hist.back()}) {
            mix(p->size); mix(p->events.size());
            for (wchar_t c : p->file) mix((uint32_t)c);
            for (unsigned char c : p->result) mix(c);
        }
    }
    return h;
}

static void draw_stats_page(Gdiplus::Graphics& gfx, Gdiplus::RectF rMode, Gdiplus::RectF rDeck, Gdiplus::RectF rVs, Gdiplus::RectF rBoard) {
    hist_scan();
    board_scan();
    if (g_hist_scan_on) deck_book_load();
    uint64_t skey = stats_cache_key(g_hist);
    {   // 时间筛选与当天日期也进缓存键（跨过零点后“今天”等范围会变）
        const std::string from = hist_period_now(g_st_period);
        skey = (skey ^ (uint64_t)(g_st_period + 1)) * 1099511628211ULL;
        for (unsigned char c : from) skey = (skey ^ c) * 1099511628211ULL;
    }
    struct RankRow { std::string result; std::wstring left, right; };   // 值拷贝：不持有指向 g_hist 的指针
    static uint64_t c_mode_key = 0, c_deck_key = 0, c_vs_key = 0, c_rank_key = 0;
    static int c_deck_mode = INT_MIN, c_vs_mode = INT_MIN;
    static bool c_vs_pairs = false;
    static bool c_mode_ok = false, c_deck_ok = false, c_vs_ok = false, c_rank_ok = false;
    static std::vector<StatRow> c_mode_rows, c_deck_rows, c_vs_rows;
    static std::vector<RankRow> c_rank_rows;
    // ---- 左上：各模式
    {
        if (!c_mode_ok || c_mode_key != skey) { c_mode_rows = stats_by_mode(g_hist); c_mode_key = skey; c_mode_ok = true; }
        const auto& rows = c_mode_rows;
        g_st_modes.clear();
        for (size_t i = 1; i < rows.size(); ++i) g_st_modes.push_back(rows[i].key);
        if (g_st_mode >= (int)g_st_modes.size()) g_st_mode = -1;
        Gdiplus::RectF in = panel(gfx, rMode, L"各模式胜率", g_hist.empty() ? L"" : std::to_wstring(rows[0].games) + L" 局");
        // 时间筛选（B-097）：和下面点选的模式叠加，三块对局统计都按它
        float x = in.X;
        for (int p = 0; p < HP_COUNT; ++p) {
            const float w = text_width(gfx, kHistPeriodZh[p], 11.5f) + 26;
            add_button(gfx, Gdiplus::RectF(x, in.Y - 4, w, 28), kHistPeriodZh[p], BTN_ST_PERIOD0 + p, g_st_period == p);
            x += w + 6;
        }
        Gdiplus::RectF view(in.X, in.Y + 32, in.Width, in.Height - 32);
        Scroller sc(gfx, PNL_ST_MODE, rMode, view);
        if (g_hist.empty()) sc.note(L"还没有对局记录。连接游戏后，每局对局都会自动保存并计入统计。", 50);
        else {
            st_row(gfx, sc, rows[0], g_st_mode < 0, BTN_ST_MODE0, view);
            for (size_t i = 1; i < rows.size(); ++i) st_row(gfx, sc, rows[i], g_st_mode == (int)i - 1, BTN_ST_MODE0 + (int)i, view);
            sc.note(rows[0].games ? L"点一个模式，套牌和对阵只统计这个模式；胜率只算分出胜负的对局" : L"这段时间内没有对局", 26);
        }
        sc.finish();
    }
    const std::wstring scope = (g_st_period == HP_ALL ? L"" : std::wstring(kHistPeriodZh[g_st_period]) + L" · ")
                             + (g_st_mode < 0 ? L"全部模式" : st_mode_title(g_st_modes[(size_t)g_st_mode]));
    // ---- 左下：套牌
    {
        if (!c_deck_ok || c_deck_key != skey || c_deck_mode != g_st_mode) {
            c_deck_rows = stats_by_deck(g_hist); c_deck_key = skey; c_deck_mode = g_st_mode; c_deck_ok = true;
        }
        const auto& rows = c_deck_rows;
        Gdiplus::RectF in = panel(gfx, rDeck, L"套牌胜率", scope + (rows.empty() ? L"" : L" · " + std::to_wstring(rows.size()) + L" 套"));
        Scroller sc(gfx, PNL_ST_DECK, rDeck, in);
        if (rows.empty()) sc.note(L"没有记录到我方卡组的对局");
        for (const auto& r : rows) st_row(gfx, sc, r, false, 0, in);
        sc.finish();
    }
    // ---- 右上：对阵
    {
        if (!c_vs_ok || c_vs_key != skey || c_vs_mode != g_st_mode || c_vs_pairs != g_st_pairs) {
            c_vs_rows = stats_matchups(g_hist, g_st_pairs); c_vs_key = skey; c_vs_mode = g_st_mode; c_vs_pairs = g_st_pairs; c_vs_ok = true;
        }
        const auto& rows = c_vs_rows;
        Gdiplus::RectF in = panel(gfx, rVs, L"卡组对阵", scope);
        add_button(gfx, Gdiplus::RectF(in.X, in.Y - 4, 92, 28), L"按主国家", BTN_ST_VS_MAIN, !g_st_pairs);
        add_button(gfx, Gdiplus::RectF(in.X + 98, in.Y - 4, 104, 28), L"按国家组合", BTN_ST_VS_PAIR, g_st_pairs);
        Gdiplus::RectF view(in.X, in.Y + 32, in.Width, in.Height - 32);
        Scroller sc(gfx, PNL_ST_VS, rVs, view);
        if (rows.empty()) sc.note(L"没有记录到双方国家的对局");
        for (const auto& r : rows) st_row(gfx, sc, r, false, 0, view);
        sc.finish();
    }
    // ---- 右下：排行榜与我的排名
    {
        g_st_tabs.clear();
        for (const auto& f : g_boards) g_st_tabs.push_back(f.kind);
        g_st_tabs.push_back("me");
        if (g_st_board >= (int)g_st_tabs.size()) g_st_board = 0;
        const std::string tab = g_st_tabs[(size_t)g_st_board];
        const BoardFile* bf = nullptr;
        for (const auto& f : g_boards) if (f.kind == tab) bf = &f;
        std::wstring right;
        if (bf) right = (bf->snaps.back().b.season > 0 ? L"第 " + std::to_wstring(bf->snaps.back().b.season) + L" 赛季 · " : L"")
                      + L"记录于 " + hist_time(bf->snaps.back().iso) + L" · " + std::to_wstring(bf->snaps.back().b.rows.size()) + L" 名";
        Gdiplus::RectF in = panel(gfx, rBoard, L"排行榜", right);
        float x = in.X;
        for (size_t i = 0; i < g_st_tabs.size(); ++i) {
            const std::wstring t = board_kind_zh(g_st_tabs[i]);
            const float w = text_width(gfx, t, 11.5f) + 26;
            add_button(gfx, Gdiplus::RectF(x, in.Y - 4, w, 28), t, BTN_ST_BOARD0 + (int)i, (int)i == g_st_board);
            x += w + 6;
        }
        add_button(gfx, Gdiplus::RectF(in.X + in.Width - 104, in.Y - 4, 104, 28), L"打开文件夹", BTN_ST_OPEN_DIR, false);
        Gdiplus::RectF view(in.X, in.Y + 32, in.Width, in.Height - 32);
        Scroller sc(gfx, PNL_ST_BOARD, rBoard, view);
        if (tab == "me") {
            if (!c_rank_ok || c_rank_key != skey) {
                c_rank_rows.clear();
                for (const HistMatch* m : rank_history(g_hist))
                    c_rank_rows.push_back({m->result, hist_time(m->start) + L" · " + hist_mode_label(*m), hist_rank_text(*m)});
                c_rank_key = skey; c_rank_ok = true;
            }
            const auto& rh = c_rank_rows;
            if (rh.empty())
                sc.note(L"打完排位对局后，这里自动记下每局结算时的段位、星数和军官俱乐部名次的变化（可能读不到）。", 50);
            const float RH = 40;
            for (const auto& m : rh) {
                Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
                sc.y += RH + 4;
                if (!sc.visible(r)) continue;
                fill_round(gfx, r, 9, ui::ROW);
                hist_badge(gfx, Gdiplus::RectF(r.X + 6, r.Y + 6, 28, 28), m.result);
                text(gfx, m.left, Gdiplus::RectF(r.X + 42, r.Y, 200, RH), 11, ui::SMALL);
                text(gfx, m.right, Gdiplus::RectF(r.X + 246, r.Y, r.Width - 252, RH), 12, ui::NAME, true);
            }
        } else if (bf) {
            const BoardSnap& cur = bf->snaps.back();
            const BoardSnap* prev = bf->snaps.size() >= 2 ? &bf->snaps[bf->snaps.size() - 2] : nullptr;
            if (prev && prev->b.season != cur.b.season) prev = nullptr;   // 换了赛季：不比
            sc.note(prev ? L"名次变化与 " + hist_time(prev->iso) + L" 的记录相比" : L"本赛季只有一次记录，下次打开排行榜后显示名次变化", 22);
            const std::wstring sn = board_score_zh(cur.b.score_field);
            const float RH = 28;
            for (const auto& r : cur.b.rows) {
                Gdiplus::RectF rr(sc.x(), sc.y, sc.w(), RH);
                sc.y += RH + 2;
                if (!sc.visible(rr)) continue;
                fill_round(gfx, rr, 7, r.rank <= 3 ? ui::ACCENT_SOFT : ui::ROW);
                text(gfx, std::to_wstring(r.rank), Gdiplus::RectF(rr.X + 4, rr.Y, 44, RH), 12, r.rank <= 3 ? ui::ACCENT_TXT : ui::SUB, true, 1);
                text(gfx, widen(r.name), Gdiplus::RectF(rr.X + 54, rr.Y, rr.Width - 250, RH), 12, ui::NAME);
                std::wstring sv;
                if (r.score >= 0) sv = (sn.empty() ? L"" : sn + L" ") + std::to_wstring(r.score);
                if (r.wins >= 0) sv += (sv.empty() ? L"" : L" · ") + std::to_wstring(r.wins) + L" 胜";
                text(gfx, sv, Gdiplus::RectF(rr.X + rr.Width - 196, rr.Y, 130, RH), 11, ui::SUB, false, 2);
                if (prev) {
                    const int t = board_trend(prev->b, r);
                    const std::wstring ts = t == INT_MIN ? L"新上榜" : t > 0 ? L"↑" + std::to_wstring(t) : t < 0 ? L"↓" + std::to_wstring(-t) : L"—";
                    text(gfx, ts, Gdiplus::RectF(rr.X + rr.Width - 62, rr.Y, 56, RH), 11, t == INT_MIN || t > 0 ? ui::OK : t < 0 ? ui::ERR : ui::SMALL,
                         true, 2);
                }
            }
        }
        if (g_boards.empty())
            sc.note(L"在游戏里打开天梯或锦标赛排行榜后，这里会多出对应的页签，显示排行并记录名次变化（可能读不到）。", 50);
        sc.finish();
    }
}

static bool stats_page_button(HWND hwnd, int btn) {
    if (btn >= BTN_ST_MODE0 && btn < BTN_ST_MODE0 + 64) {
        const int k = btn - BTN_ST_MODE0 - 1;
        if (k != g_st_mode) { g_st_mode = k; g_scroll[PNL_ST_DECK].off = 0; g_scroll[PNL_ST_VS].off = 0; }
        return true;
    }
    if (btn >= BTN_ST_PERIOD0 && btn < BTN_ST_PERIOD0 + HP_COUNT) {
        const int p = btn - BTN_ST_PERIOD0;
        if (p != g_st_period) { g_st_period = p; g_scroll[PNL_ST_MODE].off = 0; g_scroll[PNL_ST_DECK].off = 0; g_scroll[PNL_ST_VS].off = 0; }
        return true;
    }
    if (btn >= BTN_ST_BOARD0 && btn < BTN_ST_BOARD0 + 16) { g_st_board = btn - BTN_ST_BOARD0; g_scroll[PNL_ST_BOARD].off = 0; return true; }
    if (btn == BTN_ST_VS_MAIN || btn == BTN_ST_VS_PAIR) { g_st_pairs = btn == BTN_ST_VS_PAIR; g_scroll[PNL_ST_VS].off = 0; return true; }
    if (btn == BTN_ST_OPEN_DIR) {
        CreateDirectoryW(g_live_dir.c_str(), nullptr);
        CreateDirectoryW(board_dir().c_str(), nullptr);
        ShellExecuteW(hwnd, L"open", board_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return true;
    }
    return false;
}
