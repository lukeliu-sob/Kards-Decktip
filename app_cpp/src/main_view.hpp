// app_cpp/src/main_view.hpp — 主窗口与悬浮窗共用的汇总、主窗口实时记牌页绘制 draw、save_png
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- 主窗口 / 游戏内叠加层共用的汇总
// 只读 TrackerView / MatchTracker（均已过滤），不接触原始 Snapshot。

// 对方牌库情报（MatchTracker::intel）的说明：第几回合、由哪张牌看到
static std::wstring intel_copies_note(int copies) {
    return copies > 1 ? L"复制 ×" + std::to_wstring(copies) + L"（可能重复）" : L"";
}
static std::wstring intel_sub(const std::string& src, int turn, bool exact, int copies) {
    std::wstring s = L"T" + std::to_wstring(turn_round(turn)) + L" 时在库 · " + (exact ? L"" : L"推测") + L"由 " + card_label(src, 0) + L" 看到";
    if (copies > 1) s += L" · " + intel_copies_note(copies);
    return s;
}
static const wchar_t* INTEL_TIP =
    L"我方打出巨人计算机、夜袭、ORP 闪电号、直布罗陀巨岩时，得到的复制来自对方当时的卡组；\n"
    L"直布罗陀巨岩第一次开发时看到的 3 个选项都来自对方卡组，没选的也算。\n"
    L"巨人计算机可能重复复制同一张牌，所以同名复制不论几张都只算至少 1 张。\n"
    L"对方之后公开打出 / 明牌了同名的牌，或当时在库的牌都已离开牌库时扣除；之后被抽走的看不到，可能已在对方手里";

// 对方牌库：牌库顶（明牌 / 置顶，按顺序）+ 已知在库（洗入 / 曾公开放回，按卡名·原因·来源汇总）+ 未知张数
struct OppDeckSummary {
    struct InDeck { std::string name; int why; std::string src; int n; int atk = -1, def = -1; int cost = -1;
                    std::vector<std::string> maybe_cost; };
    std::vector<const KnownRow*> tops;
    std::vector<InDeck> inside;                  // 按首次出现
    int named = 0, total = 0, unknown = 0, inside_n = 0;
};
static OppDeckSummary opp_deck_summary(const TrackerView& v, const MatchTracker& tr) {
    OppDeckSummary o;
    for (const auto& k : tr.known) {
        if (k.section != KNOWN_OPP_DECK) continue;
        if (k.why == WHY_REVEALED || k.why == WHY_PLACED) { o.tops.push_back(&k); o.named += !k.name.empty(); continue; }
        ++o.named;
        auto it = std::find_if(o.inside.begin(), o.inside.end(), [&](const OppDeckSummary::InDeck& p) {
            return p.name == k.name && p.why == k.why && p.src == k.src && p.atk == k.atk && p.def == k.def && p.cost == k.cost; });
        if (it == o.inside.end()) o.inside.push_back({k.name, k.why, k.src, 1, k.atk, k.def, k.cost, k.maybe_cost});
        else {
            ++it->n;
            for (const auto& m : k.maybe_cost)
                if (std::find(it->maybe_cost.begin(), it->maybe_cost.end(), m) == it->maybe_cost.end())
                    it->maybe_cost.push_back(m);
        }
    }
    for (const auto& p : o.inside) o.inside_n += p.n;
    o.total = v.in_match ? std::max(0, v.opp_deck_count) : 0;
    o.unknown = std::max(0, o.total - o.named);
    return o;
}

// 对方手牌（按手牌顺序）：只有玩家能确定的牌才有卡名（明牌 / 曾公开后回手 / 卡面唯一指定的衍生牌）；
// 衍生牌附带来源卡；其余只区分“套牌”与“局内生成”（实例 id 规则，与已出牌来源判定一致）
struct HandSlot {
    int32_t id = 0;
    std::string name;            // 空 = 未知
    int why = -1;                // KnownWhy；-1 = 非已知行
    bool gen = false;            // 局内生成
    std::string src;             // 衍生来源卡（空 = 未能归因）
    bool conv = false;           // src 是执行转换的卡（转换来的牌）
    int turn = -1;               // 衍生回合
    int wx = WX_NONE;            // 天气牌系别
    int cost = -1, atk = -1, def = -1;   // 明牌的当前花费 / 卡面攻防（KnownRow；非明牌为 -1）
    std::vector<std::string> maybe_cost;  // 可能改了它花费、但不确定的来源
    bool cost_exact = false;              // 读取层已由 buffsFromCards 算出精确花费
};
static std::vector<HandSlot> opp_hand_slots(const TrackerView& v, const MatchTracker& tr) {
    std::vector<HandSlot> out;
    if (!v.in_match) return out;
    for (int32_t id : v.opp_hand_ids) {
        HandSlot h; h.id = id;
        for (const auto& k : tr.known)
            if (k.section == KNOWN_OPP_HAND && k.id == id) {
                h.name = k.name; h.why = k.why; h.cost = k.cost; h.atk = k.atk; h.def = k.def;
                h.maybe_cost = k.maybe_cost; h.cost_exact = k.cost_exact;
                break;
            }
        for (const auto& gh : tr.gen_hints)
            if (gh.id == id && gh.where == LOC_HAND) {
                h.gen = true; h.src = gh.src; h.turn = gh.turn; h.wx = gh.wx; h.conv = gh.how == HOW_CONVERT;
                if (h.name.empty()) h.name = gh.name;
                break;
            }
        if (!h.gen && id_generated(id)) h.gen = true;
        if (!h.name.empty() && h.cost < 0) {
            const int fc = tr.opp_cost_fix(id, h.name, -1, nullptr, &h.maybe_cost);
            const CardDetail* d = detail_of(h.name);
            if (fc >= 0 && d && d->cost >= 0 && fc != d->cost) h.cost = fc;
        }
        out.push_back(h);
    }
    return out;
}

// 对方手牌按“玩家能知道什么”分组显示：
//   未知卡牌 ×N（不知道卡名、也不是局内生成）→ 明置的卡牌（知道卡名，同名合并 ×n）→
//   由 A 衍生的卡牌 ×n（局内生成、卡名未知，按来源卡 A 合并；来源未知的单独一组）
enum HandGroupKind { HG_UNKNOWN = 0, HG_NAMED = 1, HG_DERIVED = 2 };
struct HandGroup {
    int kind = HG_UNKNOWN;
    std::string name;            // HG_NAMED：卡名
    std::string src;             // HG_DERIVED：来源卡；HG_NAMED：若为衍生牌，其来源卡
    int n = 0;
    int why = -1;                // HG_NAMED：KnownWhy（-1 = 卡面指定的衍生牌）
    bool gen = false;            // HG_NAMED：是否局内生成
    bool conv = false;           // src 是执行转换的卡
    int turn = -1;               // 最近一张的生成回合
    int wx = WX_NONE;            // HG_DERIVED：天气牌系别（同来源不同系别分开）
    int cost = -1, atk = -1, def = -1;   // HG_NAMED：明牌的当前花费 / 卡面攻防（数值不同的分开成组）
    std::vector<std::string> maybe_cost;  // HG_NAMED：可能改费的不确定来源（任一张的）
};
// 对方手牌受到的改费：“手牌中有 X 张牌受到 A 影响（改了什么）”，同一张来源合并（取并集）。最近的在前
static std::vector<std::wstring> opp_hand_cost_notes(const MatchTracker& tr) {
    struct Agg { std::set<int32_t> ids; bool upto = false, random = false; std::wstring what; int order = 0; };
    std::map<std::string, Agg> by;
    int seq = 0;
    for (const auto& m : tr.opp_hand_mods) {
        Agg& a = by[m.src];
        a.ids.insert(m.ids.begin(), m.ids.end());
        a.upto |= m.upto; a.random |= m.random; a.what = m.what; a.order = ++seq;
    }
    std::vector<std::pair<int, std::wstring>> out;
    for (const auto& [src, a] : by) {
        std::wstring t = a.random ? L"手牌中可能有 1 张牌受到 " + card_label(src, 0) + L" 影响（" + a.what + L"，不知道是哪张）"
                       : L"手牌中有" + std::wstring(a.upto ? L"最多 " : L" ") + std::to_wstring(a.ids.size()) + L" 张牌受到 "
                         + card_label(src, 0) + L" 影响（" + a.what + L"）";
        out.push_back({a.order, t});
    }
    std::sort(out.begin(), out.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
    std::vector<std::wstring> r;
    for (auto& [o, t] : out) r.push_back(std::move(t));
    return r;
}
static std::vector<HandGroup> group_hand(const std::vector<HandSlot>& slots) {
    std::vector<HandGroup> named, derived;
    HandGroup unknown; unknown.kind = HG_UNKNOWN;
    for (const auto& h : slots) {
        if (!h.name.empty()) {
            auto it = std::find_if(named.begin(), named.end(), [&](const HandGroup& x) {
                return x.name == h.name && x.gen == h.gen && x.src == h.src && x.conv == h.conv
                    && x.cost == h.cost && x.atk == h.atk && x.def == h.def; });
            if (it == named.end()) {
                HandGroup x; x.kind = HG_NAMED; x.name = h.name; x.src = h.src; x.why = h.why; x.gen = h.gen; x.turn = h.turn;
                x.conv = h.conv; x.cost = h.cost; x.atk = h.atk; x.def = h.def; x.maybe_cost = h.maybe_cost;
                named.push_back(x);
                it = named.end() - 1;
            } else {
                for (const auto& m : h.maybe_cost)
                    if (std::find(it->maybe_cost.begin(), it->maybe_cost.end(), m) == it->maybe_cost.end())
                        it->maybe_cost.push_back(m);
            }
            ++it->n;
            it->turn = std::max(it->turn, h.turn);
        } else if (h.gen) {
            auto it = std::find_if(derived.begin(), derived.end(), [&](const HandGroup& x) {
                return x.src == h.src && x.wx == h.wx && x.conv == h.conv; });
            if (it == derived.end()) {
                HandGroup x; x.kind = HG_DERIVED; x.src = h.src; x.gen = true; x.wx = h.wx; x.conv = h.conv;
                derived.push_back(x);
                it = derived.end() - 1;
            }
            ++it->n;
            it->turn = std::max(it->turn, h.turn);
        } else {
            ++unknown.n;
        }
    }
    std::vector<HandGroup> out;
    if (unknown.n) out.push_back(unknown);
    out.insert(out.end(), named.begin(), named.end());
    out.insert(out.end(), derived.begin(), derived.end());
    return out;
}

static void draw(HDC hdc, RECT& rc) {
    Gdiplus::Graphics gfx(hdc);
    gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    gfx.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    gfx.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    gfx.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    gfx.ScaleTransform(g_scale, g_scale);
    const float W = rc.right / g_scale, H = rc.bottom / g_scale;
    g_buttons.clear();
    g_clicks.clear();
    // 只有本帧画出来的面板可滚动（别的页面留下的面板区域不接滚轮 / 滚动条点击）
    for (auto& ps : g_scroll) ps.frame = ps.track = ps.thumb = Gdiplus::RectF();

    // 仅在加锁期间拷出本帧需要的数据，立即解锁再做 GDI+ 绘制，避免渲染阻塞轮询线程
    std::wstring st_text;
    int st_kind = 0, st_unstable = 0, st_turn = -1;
    std::string st_client;
    bool st_in_match = false;
    TrackerView v;
    MatchTracker tr;
    {
        std::lock_guard<std::mutex> lk(g_app.mtx);
        st_text = g_app.status;
        st_kind = g_app.status_kind;
        st_unstable = g_app.unstable_run;
        st_client = g_app.view.s.client;
        st_in_match = g_app.view.in_match;
        st_turn = g_app.view.s.turn;
        if (g_page == PAGE_LIVE) {
            v = g_app.view;
            tr = g_app.tracker;
        }
    }
    g_app.hovers.clear();

    float cx0 = 222, cx1 = W - 28;
    // ---- 内容卡片 ----
    // 布局：我方牌库剩余（最宽，整列）｜ 对方牌库剩余（整列）｜ 对方衍生牌 + 对方本局已出牌
    float y0 = 118, y1 = H - 20, gap = 16;
    float avail = cx1 - cx0 - 2 * gap;
    float wMy = avail * 0.36f, wOpp = avail * 0.30f, wR = avail - wMy - wOpp;
    Gdiplus::RectF rMy(cx0, y0, wMy, y1 - y0), rOpp(cx0 + wMy + gap, y0, wOpp, y1 - y0);
    float rx = rOpp.X + wOpp + gap;
    float hint_h = std::max(140.f, std::min((y1 - y0) * 0.48f, 74.f + std::max<size_t>(1, tr.gen_hints.size()) * 50.f));
    Gdiplus::RectF rHints(rx, y0, wR, hint_h), rPlayed(rx, y0 + hint_h + gap, wR, y1 - y0 - hint_h - gap);
    const float NAV_STEP = 40, NAV_ROW_H = 38;   // 侧栏页面间距 / 行高（七页时最后一页与状态卡不重叠：最小窗口高 704）
    Gdiplus::RectF side(18, 18, 184, H - 36), logo(38, 44, 40, 40), nav(30, 148 + g_page * NAV_STEP, 160, 40);
    // 悬浮窗页：总开关（上）+ 各悬浮窗（下）
    const float set_w = std::min(cx1 - cx0, 760.f);
    Gdiplus::RectF rMaster(cx0, y0, set_w, 118), rWins(cx0, y0 + 118 + gap, set_w, std::min(y1 - y0 - 118 - gap, 580.f));
    // 竞技场页：卡池列表（左）｜ 评分编辑（右上）+ 评分文件（右下）
    const float ar_wl = std::floor((cx1 - cx0 - gap) * 0.5f), ar_dh = 270;
    Gdiplus::RectF rArList(cx0, y0, ar_wl, y1 - y0), rArEdit(cx0 + ar_wl + gap, y0, cx1 - cx0 - ar_wl - gap, y1 - y0 - ar_dh - gap),
        rArData(rArEdit.X, y1 - ar_dh, rArEdit.Width, ar_dh);
    // 对局记录页：对局列表（左）｜ 双方卡组（右上）+ 详细记录（右下）
    const float hi_wl = std::floor(std::min(420.f, (cx1 - cx0 - gap) * 0.4f)), hi_dh = std::floor((y1 - y0 - gap) * 0.45f);
    Gdiplus::RectF rHiList(cx0, y0, hi_wl, y1 - y0), rHiDeck(cx0 + hi_wl + gap, y0, cx1 - cx0 - hi_wl - gap, hi_dh),
        rHiLog(rHiDeck.X, y0 + hi_dh + gap, rHiDeck.Width, y1 - y0 - hi_dh - gap);
    // 选牌记录页：记录列表（左）｜ 逐轮回看（右上）+ 卡组与每轮选择（右下）
    const float dr_rh = std::floor(std::min(330.f, (y1 - y0 - gap) * 0.5f));
    Gdiplus::RectF rDrList(cx0, y0, hi_wl, y1 - y0), rDrRound(rHiDeck.X, y0, rHiDeck.Width, dr_rh),
        rDrDeck(rHiDeck.X, y0 + dr_rh + gap, rHiDeck.Width, y1 - y0 - dr_rh - gap);
    // 对手卡组页（B-089）：卡组列表（左）｜ 导入（右上，固定高）+ 选中卡组的牌（右下）
    const float od_th = std::min(232.f, y1 - y0 - gap);
    Gdiplus::RectF rOdList(cx0, y0, hi_wl, y1 - y0), rOdAdd(cx0 + hi_wl + gap, y0, cx1 - cx0 - hi_wl - gap, od_th),
        rOdDeck(rOdAdd.X, y0 + od_th + gap, rOdAdd.Width, y1 - y0 - od_th - gap);
    // 统计页：各模式（左上）+ 套牌（左下）｜ 对阵（右上）+ 排行榜（右下）
    const float st_wl = std::floor((cx1 - cx0 - gap) * 0.5f), st_th = std::floor((y1 - y0 - gap) * 0.42f);
    Gdiplus::RectF rStMode(cx0, y0, st_wl, st_th), rStDeck(cx0, y0 + st_th + gap, st_wl, y1 - y0 - st_th - gap),
        rStVs(cx0 + st_wl + gap, y0, cx1 - cx0 - st_wl - gap, st_th),
        rStBoard(rStVs.X, y0 + st_th + gap, rStVs.Width, y1 - y0 - st_th - gap);

    // ---- 背景 + 静态外观：渐变底、柔光、侧栏、各面板投影与白底（大面积抗锯齿 / 多层投影很贵：
    //      按窗口尺寸 + 面板布局缓存成位图，1:1 贴图）----
    {
        static Gdiplus::Bitmap* bg = nullptr;
        static int bgw = 0, bgh = 0;
        static float bg_hint = -1, bg_scale = -1;
        static int bg_page = -1;
        if (!bg || bgw != rc.right || bgh != rc.bottom || bg_hint != hint_h || bg_page != g_page || bg_scale != g_scale) {
            bg_page = g_page; bg_scale = g_scale;
            delete bg;
            bgw = rc.right; bgh = rc.bottom; bg_hint = hint_h;
            bg = new Gdiplus::Bitmap(std::max(1, bgw), std::max(1, bgh), PixelFormat32bppPARGB);
            Gdiplus::Graphics bgg(bg);
            bgg.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            bgg.ScaleTransform(g_scale, g_scale);
            {   // 竖向浅渐变底
                Gdiplus::LinearGradientBrush b0(Gdiplus::RectF(0, -1, W, H + 2), ui::BG_TOP, ui::BG_BOT,
                                                Gdiplus::LinearGradientModeVertical);
                bgg.FillRectangle(&b0, 0.f, 0.f, W, H);
            }
            // 两团柔光（径向渐变，边缘完全透明），替代原来的实色色块
            auto glow = [&](float cx, float cy, float rx, float ry, Gdiplus::Color c) {
                Gdiplus::GraphicsPath p;
                p.AddEllipse(cx - rx, cy - ry, rx * 2, ry * 2);
                Gdiplus::PathGradientBrush pb(&p);
                pb.SetCenterColor(c);
                Gdiplus::Color edge = with_alpha(c, 0);
                int cnt = 1;
                pb.SetSurroundColors(&edge, &cnt);
                bgg.FillPath(&pb, &p);
            };
            glow(W * 0.88f, H * 0.04f, W * 0.42f, H * 0.48f, ui::GLOW);
            glow(W * 0.62f, H * 1.02f, W * 0.40f, H * 0.36f, ui::GLOW2);
            // 侧栏底板 / Logo / 当前导航项
            soft_shadow(bgg, side, 22, 12, 3, 0x10);
            fill_round_grad(bgg, side, 22, ui::SIDEBAR, ui::SIDEBAR2);
            stroke_round(bgg, side, 22, ui::SIDEBAR_EDGE);
            soft_shadow(bgg, logo, 12, 8, 3, 0x38);
            fill_round_grad(bgg, logo, 12, ui::ACCENT2, ui::ACCENT);
            hline(bgg, 38, 182, 108.5f, ui::SIDEBAR_EDGE);
            soft_shadow(bgg, nav, 12, 8, 2, 0x14);
            fill_round(bgg, nav, 12, ui::SURFACE);
            fill_round_grad(bgg, Gdiplus::RectF(nav.X + 6, nav.Y + 9, 3, NAV_ROW_H - 18), 1.5f, ui::ACCENT2, ui::ACCENT);
            if (g_page == PAGE_OVERLAY) for (const auto& r : {rMaster, rWins}) panel_chrome(bgg, r);
            else if (g_page == PAGE_ARENA) for (const auto& r : {rArList, rArEdit, rArData}) panel_chrome(bgg, r);
            else if (g_page == PAGE_HISTORY) for (const auto& r : {rHiList, rHiDeck, rHiLog}) panel_chrome(bgg, r);
            else if (g_page == PAGE_DRAFT) for (const auto& r : {rDrList, rDrRound, rDrDeck}) panel_chrome(bgg, r);
            else if (g_page == PAGE_OPPDECK) for (const auto& r : {rOdList, rOdAdd, rOdDeck}) panel_chrome(bgg, r);
            else if (g_page == PAGE_STATS) for (const auto& r : {rStMode, rStDeck, rStVs, rStBoard}) panel_chrome(bgg, r);
            else for (const auto& r : {rMy, rOpp, rHints, rPlayed}) panel_chrome(bgg, r);
        }
        gfx.ResetTransform();
        gfx.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
        gfx.DrawImage(bg, Gdiplus::Rect(0, 0, bgw, bgh), 0, 0, bgw, bgh, Gdiplus::UnitPixel);
        gfx.SetCompositingMode(Gdiplus::CompositingModeSourceOver);
        gfx.ScaleTransform(g_scale, g_scale);
    }

    // ---- 侧栏 ----
    doc_icon(gfx, 58, 64, 19, ui::WHITE, 1.8f);
    text(gfx, L"KARDS", Gdiplus::RectF(88, 42, 110, 28), 21, ui::TITLE, true);
    text(gfx, L"对局助手", Gdiplus::RectF(89, 69, 110, 18), 11, ui::NAV);
    text(gfx, L"工作台", Gdiplus::RectF(40, 122, 100, 18), 10.5f, ui::SUB, true);
    {   // 页面导航：当前页的底色在背景缓存里；其余页悬停时出淡底
        const wchar_t* names[PAGE_COUNT] = {L"实时记牌", L"悬浮窗", L"竞技场", L"选牌记录", L"对局记录", L"对手卡组", L"统计"};
        for (int pg = 0; pg < PAGE_COUNT; ++pg) {
            Gdiplus::RectF r(30, 148 + pg * NAV_STEP, 160, NAV_ROW_H);
            const bool act = pg == g_page;
            if (!act && hovered(r)) fill_round(gfx, r, 12, with_alpha(ui::SURFACE, 0x90));
            Gdiplus::Color ic = act ? ui::ACCENT : ui::NAV;
            const float cy = r.Y + NAV_ROW_H / 2;   // 图标中心
            if (pg == PAGE_LIVE) doc_icon(gfx, 54, r.Y + 20, 16, ic);
            else if (pg == PAGE_ARENA) {   // 竞技场图标：五角星（评分）
                Gdiplus::PointF pts[10];
                for (int k = 0; k < 10; ++k) {
                    const float a = -1.5707963f + k * 0.6283185f, rad = k % 2 ? 3.6f : 8.5f;
                    pts[k] = Gdiplus::PointF(54 + rad * std::cos(a), r.Y + 21 + rad * std::sin(a));
                }
                Gdiplus::Pen pen(ic, 1.6f);
                pen.SetLineJoin(Gdiplus::LineJoinRound);
                gfx.DrawPolygon(&pen, pts, 10);
            } else if (pg == PAGE_DRAFT) {     // 选牌记录图标：三张并排的卡，中间一张高起（选中）
                Gdiplus::Pen pen(ic, 1.5f);
                gfx.DrawRectangle(&pen, 44.f, r.Y + 15, 5.5f, 9.f);
                gfx.DrawRectangle(&pen, 51.f, r.Y + 11, 5.5f, 9.f);
                gfx.DrawRectangle(&pen, 58.f, r.Y + 15, 5.5f, 9.f);
            } else if (pg == PAGE_STATS) {     // 统计图标：柱状图
                Gdiplus::Pen pen(ic, 1.6f);
                pen.SetStartCap(Gdiplus::LineCapRound); pen.SetEndCap(Gdiplus::LineCapRound);
                gfx.DrawLine(&pen, 45.f, r.Y + 27, 63.f, r.Y + 27);
                Gdiplus::SolidBrush b(ic);
                gfx.FillRectangle(&b, 47.f, r.Y + 19, 3.5f, 7.f);
                gfx.FillRectangle(&b, 52.5f, r.Y + 13, 3.5f, 13.f);
                gfx.FillRectangle(&b, 58.f, r.Y + 16, 3.5f, 10.f);
            } else if (pg == PAGE_HISTORY) {   // 对局记录图标：时钟
                Gdiplus::Pen pen(ic, 1.6f);
                pen.SetStartCap(Gdiplus::LineCapRound); pen.SetEndCap(Gdiplus::LineCapRound);
                gfx.DrawEllipse(&pen, 46.f, r.Y + 12, 16.f, 16.f);
                gfx.DrawLine(&pen, 54.f, r.Y + 20, 54.f, r.Y + 15.5f);
                gfx.DrawLine(&pen, 54.f, r.Y + 20, 57.5f, r.Y + 22);
            } else if (pg == PAGE_OPPDECK) {   // 对手卡组图标：两张错开的卡，上面一张带一道斜线（对手）
                Gdiplus::Pen pen(ic, 1.5f);
                gfx.DrawRectangle(&pen, 43.f, cy - 7, 12.f, 14.f);
                gfx.DrawRectangle(&pen, 50.f, cy - 5, 12.f, 14.f);
                gfx.DrawLine(&pen, 52.f, cy + 7, 60.f, cy - 3);
            } else {   // 悬浮窗图标：两个叠放的小窗
                Gdiplus::Pen pen(ic, 1.6f);
                gfx.DrawRectangle(&pen, 46.f, r.Y + 12, 13.f, 10.f);
                gfx.DrawRectangle(&pen, 50.f, r.Y + 17, 13.f, 10.f);
            }
            text(gfx, names[pg], Gdiplus::RectF(74, r.Y, 110, NAV_ROW_H), 14, act ? ui::NAV_ACT : ui::NAV, act);
            if (!act) g_buttons.push_back({r, BTN_PAGE0 + pg});
        }
    }

    // 状态卡
    Gdiplus::RectF st(32, H - 268, 156, 122);
    fill_round(gfx, st, 16, ui::SURFACE);
    stroke_round(gfx, st, 16, ui::HAIR);
    {
        Gdiplus::Color dc = st_kind == 1 ? ui::OK : st_kind == 2 ? ui::ERR : ui::WAIT;
        Gdiplus::SolidBrush halo(with_alpha(dc, 0x38)), db(dc);
        gfx.FillEllipse(&halo, st.X + 12, st.Y + 17, 14.f, 14.f);   // 状态点外圈光晕
        gfx.FillEllipse(&db, st.X + 15.5f, st.Y + 20.5f, 7.f, 7.f);
        std::wstring head = st_kind == 1 ? (L"已连接 · " + widen(st_client))
                          : st_kind == 2 ? L"连接异常" : L"等待游戏";
        text(gfx, head, Gdiplus::RectF(st.X + 32, st.Y + 12, st.Width - 40, 24), 12.5f, ui::HEAD, true);
        hline(gfx, st.X + 14, st.X + st.Width - 14, st.Y + 44.5f, ui::HAIR);
        std::wstring turn = (st_kind == 1 && st_in_match) ? (L"第 " + std::to_wstring(turn_round(st_turn)) + L" 回合")
                          : st_kind == 1 ? L"不在对局中" : L"—";
        text(gfx, turn, Gdiplus::RectF(st.X + 14, st.Y + 52, st.Width - 24, 22), 13, ui::NAME, true);
        std::wstring det = st_kind == 1 ? std::wstring() : st_text;
        if (st_kind == 1 && st_unstable >= UNSTABLE_SHOW) det = L"游戏正在结算，稍后自动恢复";
        text(gfx, det, Gdiplus::RectF(st.X + 14, st.Y + 76, st.Width - 24, 42), 10.5f, ui::SMALL, false, 0, true);
    }
    {
        Gdiplus::RectF ob(32, H - 134, 156, 34);
        add_button(gfx, ob, g_overlay_on ? L"游戏内叠加 · 开" : L"游戏内叠加 · 关", BTN_OVERLAY, g_overlay_on);
        g_app.hovers.push_back({to_rect(ob), L"在游戏画面上显示悬浮窗（在“悬浮窗”页选择显示哪些）\n"
                                         L"拖动标题移动，拖动底边调整高度，双击标题恢复默认\n快捷键 Ctrl+Shift+K"});
    }
    add_button(gfx, Gdiplus::RectF(32, H - 92, 156, 34), g_topmost ? L"已置顶" : L"窗口置顶", BTN_TOPMOST, g_topmost);
    text(gfx, std::wstring(APP_VERSION), Gdiplus::RectF(18, H - 52, 184, 20), 10, ui::SMALL, false, 1);

    // ---- 标题区 ----
    text(gfx, g_page == PAGE_OVERLAY ? L"悬浮窗" : g_page == PAGE_ARENA ? L"竞技场" : g_page == PAGE_HISTORY ? L"对局记录"
            : g_page == PAGE_DRAFT ? L"选牌记录" : g_page == PAGE_OPPDECK ? L"对手卡组" : g_page == PAGE_STATS ? L"统计" : L"实时记牌",
         Gdiplus::RectF(cx0, 32, 400, 40), 26, ui::TITLE, true);
    text(gfx, g_page == PAGE_OVERLAY ? L"选择在游戏画面上显示哪些悬浮窗；悬浮窗标题栏的“–”可把它最小化成小条"
            : g_page == PAGE_ARENA ? L"给竞技场卡池的卡打分，选牌时在候选卡上方显示；可保存多套评分方案"
            : g_page == PAGE_HISTORY ? L"查看以前的对局：胜负、双方卡组和每回合的记录，点卡牌看详情"
            : g_page == PAGE_DRAFT ? L"逐轮回看竞技场选牌：每轮的候选和你的选择，可导入 / 导出记录、复制构筑"
            : g_page == PAGE_OPPDECK ? L"导入对手卡组（可多套备选与多变种）：对局中确定唯一候选后提示还没出现的牌"
            : g_page == PAGE_STATS ? L"各模式与套牌的胜率、卡组对阵，以及游戏里打开过的排行榜"
                                   : L"只显示游戏里本来就能看到、或本局公开过的信息",
         Gdiplus::RectF(cx0 + 2, 74, std::max(300.f, W - 222 - 420), 22), 12, ui::SUB);
    // 右上：最小化 / 关闭（无边框，悬停时出底色；关闭悬停为红色）
    for (int k = 0; k < 2; ++k) {
        Gdiplus::RectF b(W - 78 + k * 36, 20, 28, 28);
        bool hb = hovered(b);
        if (hb) fill_round(gfx, b, 14, k == 1 ? ui::ERR : ui::ACCENT_SOFT);
        Gdiplus::Pen pen(hb && k == 1 ? ui::WHITE : ui::LIGHT_TXT, 1.4f);
        pen.SetStartCap(Gdiplus::LineCapRound); pen.SetEndCap(Gdiplus::LineCapRound);
        float mx = b.X + 14, my = b.Y + 14;
        if (k == 0) gfx.DrawLine(&pen, mx - 5, my, mx + 5, my);
        else { gfx.DrawLine(&pen, mx - 4, my - 4, mx + 4, my + 4); gfx.DrawLine(&pen, mx - 4, my + 4, mx + 4, my - 4); }
        g_buttons.push_back({b, k == 0 ? BTN_MIN : BTN_CLOSE});
    }
    add_button(gfx, Gdiplus::RectF(W - 138, 64, 110, 34), L"重新连接", BTN_RECONNECT, false);
    {
        std::wstring lbl = st_kind == 1 ? (widen(st_client) + L" 客户端") : L"未连接";
        float lw = text_width(gfx, lbl, 11, true) + 28;
        Gdiplus::RectF pr(W - 150 - lw, 69, lw, 24);
        fill_round(gfx, pr, 12, ui::SURFACE);
        stroke_round(gfx, pr, 12, ui::CARD_EDGE);
        Gdiplus::SolidBrush db(st_kind == 1 ? ui::OK : st_kind == 2 ? ui::ERR : ui::WAIT);
        gfx.FillEllipse(&db, pr.X + 10, pr.Y + 9, 6.f, 6.f);
        text(gfx, lbl, Gdiplus::RectF(pr.X + 20, pr.Y, pr.Width - 26, pr.Height), 11, ui::LIGHT_TXT, true, 1);
    }


    if (g_page == PAGE_OVERLAY) {
        draw_overlay_page(gfx, rMaster, rWins);
        return;
    }
    if (g_page == PAGE_ARENA) {
        draw_arena_page(gfx, rArList, rArEdit, rArData);
        draw_detail(gfx, W, H);
        return;
    }
    if (g_page == PAGE_HISTORY) {
        draw_history_page(gfx, rHiList, rHiDeck, rHiLog);
        draw_detail(gfx, W, H);
        return;
    }
    if (g_page == PAGE_DRAFT) {
        draw_draft_page(gfx, rDrList, rDrRound, rDrDeck);
        draw_detail(gfx, W, H);
        return;
    }
    if (g_page == PAGE_OPPDECK) {
        draw_oppdeck_page(gfx, rOdList, rOdAdd, rOdDeck);
        draw_detail(gfx, W, H);
        return;
    }
    if (g_page == PAGE_STATS) {
        draw_stats_page(gfx, rStMode, rStDeck, rStVs, rStBoard);
        draw_detail(gfx, W, H);
        return;
    }

    // 对方衍生牌：局内生成、落在对方手牌 / 牌库的牌，按来源卡给出可能选项（点击看全部选项）
    {
        Gdiplus::RectF in = panel(gfx, rHints, g_reserve_mode.load() ? L"对方衍生牌 · 预备模式" : L"对方衍生牌",
                                  tr.gen_hints.empty() ? L"" : (std::to_wstring(tr.gen_hints.size()) + L" 张"));
        Scroller sc(gfx, PNL_HINTS, rHints, in);
        if (tr.gen_hints.empty())
            sc.note(v.in_match ? L"对方通过预报、开发等效果获得的牌会显示在这里" : L"对局开始后显示");
        const float RH = 44;
        for (const auto& h : tr.gen_hints) {
            Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
            sc.y += RH + 6;
            if (!sc.visible(r)) continue;
            const CardGen* gn = gen_any(h.src);
            auto cands = gen_cands(gn);
            std::wstring title = !h.name.empty() ? card_label(h.name, h.id)
                               : h.wx ? std::wstring(WX_NAMES[h.wx]) + L"天气牌（预报）"
                               : !gn ? L"未知衍生牌"
                               : gn->kind == GEN_FORECAST ? L"天气牌（预报）"
                               : L"未知 · " + std::to_wstring(cands.size()) + L" 种可能";
            std::wstring preview;
            if (h.wx && h.name.empty()) preview = weather_options_label(h.wx);
            else if (gn && h.name.empty()) {
                if (gn->kind == GEN_NOTE || cands.empty()) preview = widen(gn->label);
                else {
                    std::set<std::wstring> seen_names;
                    for (const auto& c : cands) {
                        std::wstring nm = card_label(c, 0);
                        if (!seen_names.insert(nm).second) continue;
                        if (seen_names.size() > 4) { preview += L"…"; break; }
                        preview += (preview.empty() ? L"" : L" / ") + nm;
                    }
                }
            }
            std::wstring from = h.src.empty() ? L""
                              : h.how == HOW_CONVERT ? L"由 " + card_label(h.src, 0) + L" 转换"
                              : (h.exact ? L"来自 " : L"推测来自 ") + card_label(h.src, 0);
            std::wstring sub = h.wx && h.name.empty() ? preview + (from.empty() ? L"" : L" · " + from)   // 天气：选项最要紧，放前面
                             : h.src.empty() ? L"来源未能判断"
                             : from + (preview.empty() ? L"" : L" · " + preview);
            std::wstring hvals;
            if (!h.name.empty()) {
                int hc = -1, ha = -1, hd = -1;
                std::vector<std::string> hmb;
                for (const auto& k : tr.known)
                    if (k.id == h.id && ((h.where == LOC_HAND && k.section == KNOWN_OPP_HAND) ||
                                         (h.where == LOC_DECK && k.section == KNOWN_OPP_DECK))) {
                        hc = k.cost; ha = k.atk; hd = k.def; hmb = k.maybe_cost;
                        break;
                    }
                if (hc < 0 && hmb.empty()) {
                    const int fc = tr.opp_cost_fix(h.id, h.name, -1, nullptr, &hmb);
                    const CardDetail* d = detail_of(h.name);
                    if (fc >= 0 && d && d->cost >= 0 && fc != d->cost) hc = fc;
                }
                hvals = join_sub(deck_vals_text(h.name, hc, ha, hd), maybe_cost_text(hmb));
                sub = join_sub(sub, hvals);
            }
            list_row(gfx, r, L"T" + std::to_wstring(turn_round(h.turn)), ui::NUM, h.name.empty() ? h.src : h.name, title, sub, 58,
                     sc.hot(r) ? 1 : 0);
            bool hand = h.where == LOC_HAND;
            tag(gfx, hand ? L"手牌" : L"牌库", r.X + r.Width - 10, r.Y + RH / 2, hand);
            std::wstring extra = std::wstring(L"第 ") + std::to_wstring(turn_round(h.turn)) + L" 回合进入对方" + (hand ? L"手牌" : L"牌库");
            if (h.wx && h.name.empty())
                extra += L"\n预报选了" + std::wstring(WX_NAMES[h.wx]) + L"：可能是 " + weather_options_label(h.wx)
                       + L"（对方选的哪一张不公开）";
            else if (gn) extra += L"\n" + widen(gn->label);
            if (!h.name.empty()) extra += L"\n已确定：" + card_label(h.name, h.id);
            if (!hvals.empty()) extra += L"\n" + hvals;
            if (!h.src.empty())
                extra += h.how == HOW_ORDER ? L"\n来源：按本回合出牌顺序判断"
                       : h.how == HOW_FIELD ? L"\n来源：确定"
                       : h.how == HOW_SPAWN ? L"\n来源：按开发的时机判断"
                       : h.how == HOW_CONVERT ? L"\n来源：由这张卡转换而来"
                                            : L"\n来源：按出牌时间推测（可能不准）";
            if (id_generated(h.id)) extra += L"\n第 " + std::to_wstring(turn_round(id_gen_turn(h.id))) + L" 回合获得";
            sc.hover(r, card_tip(h.src.empty() ? h.name : h.src, 0, extra));
            sc.click(r, h.src.empty() ? h.name : h.src);
        }
        sc.finish();
    }

    // 牌库顶按顺序的一行（明牌 / 置顶，敌我共用）
    auto top_row = [&](Scroller& sc, const KnownRow& k, const wchar_t* sec) {
        const float RH = 36;
        Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
        sc.y += RH + 5;
        if (!sc.visible(r)) return;
        std::wstring badge = k.pos == 1 ? L"顶" : k.pos > 0 ? (L"顶" + std::to_wstring(k.pos)) : L"库";
        std::wstring vals = join_sub(deck_vals_text(k.name, k.cost, k.atk, k.def), maybe_cost_text(k.maybe_cost));
        std::wstring sub = join_sub(join_sub(src_text(k.src, k.how, k.exact), vals),
                                    k.pos > 0 ? (L"距牌库顶第 " + std::to_wstring(k.pos) + L" 张") : L"位置未知");
        std::wstring nm = k.name.empty() ? L"未知卡牌" : card_label(k.name, k.id);
        list_row(gfx, r, badge, k.pos == 1 ? ui::ACCENT_TXT : ui::NUM, k.name, nm, sub, 58, sc.hot(r) ? 1 : 0);
        tag(gfx, WHY_LBL[k.why], r.X + r.Width - 10, r.Y + RH / 2, k.why != WHY_SEEN);
        std::wstring extra = std::wstring(sec) + L" · " + WHY_TIP[k.why];
        if (k.name.empty()) extra += L"\n不知道是哪张牌";
        extra += k.pos > 0 ? (L"\n距牌库顶第 " + std::to_wstring(k.pos) + L" 张") : L"\n位置暂时未知";
        if (!vals.empty()) extra += L"\n" + vals;
        sc.hover(r, card_tip(k.name, k.id, extra));
        sc.click(r, k.name);
    };

    // 我方牌库剩余：牌库顶（按顺序）+ 剩余卡牌 ×数量
    {
        Gdiplus::RectF in = panel(gfx, rMy, L"我方牌库剩余",
                                  std::to_wstring(tr.my_deck_total) + L" 张 · " + std::to_wstring(tr.my_deck.size()) + L" 种");
        Scroller sc(gfx, PNL_MY_DECK, rMy, in);
        std::vector<const KnownRow*> tops;
        for (const auto& k : tr.known)
            if (k.section == KNOWN_MY_DECK && k.why != WHY_SHUFFLED) tops.push_back(&k);
        if (!tops.empty()) {
            sc.section(L"牌库顶 · 按顺序", std::to_wstring(tops.size()) + L" 张");
            for (const KnownRow* k : tops) top_row(sc, *k, L"我方牌库");
            sc.y += 4;
            sc.section(L"剩余卡牌");
        }
        for (const auto& n : tr.cost_notes) sc.note(cost_note_text(n));
        const float RH = 38, GAP = 5;
        for (const auto& e : tr.my_deck) {
            Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
            sc.y += RH + GAP;
            if (!sc.visible(r)) continue;
            std::wstring sub = join_sub(join_sub(join_sub(deck_src_note(e), deck_cost_note(e)), deck_vals_text(e.name, -1, e.atk, e.def)),
                                        e.shuffled ? (L"含局内洗入 " + std::to_wstring(e.shuffled) + L" 张") : L"");
            list_row(gfx, r, L"", ui::NUM, e.name, card_label(e.name, 0), sub, 64, sc.hot(r) ? 1 : 0);
            count_chip(gfx, e.count, r.X + r.Width - 10, r.Y + RH / 2);
            std::wstring extra = L"牌库剩余 " + std::to_wstring(e.count) + L" 张";
            if (e.shuffled) extra += L"（其中局内洗入 " + std::to_wstring(e.shuffled) + L" 张）";
            if (!deck_cost_note(e).empty()) extra += L"\n当前" + deck_cost_note(e);
            if (const std::wstring dv = deck_vals_text(e.name, -1, e.atk, e.def); !dv.empty()) extra += L"\n" + dv;
            if (e.gen) {
                extra += L"\n局内衍生：" + (e.src.empty() ? std::wstring(L"来源未能判断") : src_text(e.src, e.how, e.exact));
                if (!e.src.empty())
                    extra += e.exact || e.how == HOW_CONVERT || e.how == HOW_ORDER ? L"" : L"（可能不准）";
            }
            sc.hover(r, card_tip(e.name, 0, extra));
            sc.click(r, e.name);
        }
        if (tr.my_deck.empty())
            sc.note(v.in_match ? L"牌库已空" : L"对局开始后显示");
        sc.finish();
    }

    // 对方牌库剩余：未知张数 + 牌库顶（按顺序）+ 已知在库（洗入 / 曾公开放回）
    {
        const OppDeckSummary od = opp_deck_summary(v, tr);
        const auto& tops = od.tops;
        const auto& inside = od.inside;
        const int named = od.named, total = od.total, unknown = od.unknown;
        Gdiplus::RectF in = panel(gfx, rOpp, L"对方牌库剩余", v.in_match ? (std::to_wstring(total) + L" 张") : L"");
        Scroller sc(gfx, PNL_OPP_DECK, rOpp, in);
        {
            float bw = (sc.w() - 8) / 2;
            auto stat = [&](float x, const std::wstring& label, const std::wstring& val, Gdiplus::Color c) {
                Gdiplus::RectF b(x, sc.y, bw, 60);
                fill_round_grad(gfx, b, 12, c.GetValue() == ui::ACCENT_TXT.GetValue() ? ui::ACCENT_SOFT : ui::MUTED_BG,
                                ui::CARD);
                stroke_round(gfx, b, 12, ui::HAIR);
                text(gfx, label, Gdiplus::RectF(b.X + 13, b.Y + 7, b.Width - 20, 18), 10.5f, ui::SUB, true);
                text(gfx, val, Gdiplus::RectF(b.X + 12, b.Y + 23, b.Width - 20, 32), 24, c, true);
                return b;
            };
            Gdiplus::RectF bu = stat(sc.x(), L"未知卡牌", v.in_match ? std::to_wstring(unknown) : L"—", ui::TITLE);
            stat(sc.x() + bw + 8, L"已知卡牌", v.in_match ? std::to_wstring(named) : L"—", ui::ACCENT_TXT);
            sc.hover(bu, L"对方牌库里不知道是哪张的牌\n洗入的牌在打出前一直算作已知");
            sc.y += 70;
        }
        sc.section(L"牌库顶 · 按顺序", tops.empty() ? L"" : (std::to_wstring(tops.size()) + L" 张"));
        if (tops.empty()) sc.note(L"效果置顶或游戏明牌的牌会按顺序显示在这里");
        for (const KnownRow* k : tops) top_row(sc, *k, L"对方牌库");
        sc.y += 4;
        sc.section(L"已知在库 · 位置未知", inside.empty() ? L"" : (std::to_wstring(od.inside_n) + L" 张"));
        if (inside.empty()) sc.note(L"洗入对方牌库的牌（如衍生加入的牌、抵抗）会汇总在这里");
        const float RH = 38;
        for (const auto& row : inside) {
            Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
            sc.y += RH + 5;
            if (!sc.visible(r)) continue;
            const std::string& nm = row.name;
            int why = row.why, n = row.n;
            std::wstring vals = join_sub(deck_vals_text(nm, row.cost, row.atk, row.def), maybe_cost_text(row.maybe_cost));
            std::wstring sub = join_sub(vals, why == WHY_SHUFFLED ? L"局内洗入" : L"曾公开后回库");
            if (!row.src.empty()) sub += L" · 来自 " + card_label(row.src, 0);
            list_row(gfx, r, L"×" + std::to_wstring(n), ui::ACCENT_TXT, nm, card_label(nm, 0), sub, 58, sc.hot(r) ? 1 : 0);
            tag(gfx, WHY_LBL[why], r.X + r.Width - 10, r.Y + RH / 2, why == WHY_SHUFFLED);
            std::wstring extra = L"对方牌库 · 已知 " + std::to_wstring(n) + L" 张\n" + WHY_TIP[why];
            if (!vals.empty()) extra += L"\n" + vals;
            sc.hover(r, card_tip(nm, 0, extra));
            sc.click(r, nm);
        }
        if (!tr.intel.empty()) {                     // 复制 / 开发对方卡组时看到的牌
            int n_all = 0;
            for (const auto& intel : tr.intel) n_all += intel.n;
            sc.y += 4;
            sc.section(L"牌库情报 · 曾在对方牌库", std::to_wstring(n_all) + L" 张");
            for (const auto& intel : tr.intel) {
                Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
                sc.y += RH + 5;
                if (!sc.visible(r)) continue;
                list_row(gfx, r, L"×" + std::to_wstring(intel.n), ui::ACCENT_TXT, intel.name, card_label(intel.name, 0),
                         intel_sub(intel.src, intel.turn, intel.exact, intel.copies), 58, sc.hot(r) ? 1 : 0);
                tag(gfx, L"情报", r.X + r.Width - 10, r.Y + RH / 2, false);
                sc.hover(r, card_tip(intel.name, 0, L"对方牌库 · 至少 " + std::to_wstring(intel.n) + L" 张（第 " +
                                     std::to_wstring(turn_round(intel.turn)) + L" 回合时）\n" + INTEL_TIP));
                sc.click(r, intel.name);
            }
        }
        if (!v.in_match) sc.note(L"对局开始后显示");
        sc.finish();
    }

    // 对方本局已出牌：首次打出回合 · 牌名 · 已打出数量 · 最后一张的来源
    {
        int copies = 0;
        for (const auto& gp : tr.opp_groups) copies += gp.copies;
        Gdiplus::RectF in = panel(gfx, rPlayed, L"对方本局已出牌",
                                  std::to_wstring(tr.opp_groups.size()) + L" 种 / " + std::to_wstring(copies) + L" 张");
        float x_src = in.X + in.Width - SCROLLBAR_W - 64, x_cnt = x_src - 46;
        text(gfx, L"首出", Gdiplus::RectF(in.X + 4, in.Y - 4, 34, 16), 10, ui::SUB, true, 1);
        text(gfx, L"卡牌", Gdiplus::RectF(in.X + 78, in.Y - 4, 80, 16), 10, ui::SUB, true);
        text(gfx, L"已出", Gdiplus::RectF(x_cnt, in.Y - 4, 40, 16), 10, ui::SUB, true, 1);
        text(gfx, L"最后来源", Gdiplus::RectF(x_src, in.Y - 4, 60, 16), 10, ui::SUB, true, 1);
        Scroller sc(gfx, PNL_PLAYED, rPlayed, Gdiplus::RectF(in.X, in.Y + 18, in.Width, in.Height - 18));
        if (tr.opp_groups.empty())
            sc.note(v.in_match ? L"对方还没有公开过卡牌" : L"对局开始后显示");
        const float RH = 40;
        for (const auto& gp : tr.opp_groups) {     // 最近出现的在上
            Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
            sc.y += RH + 5;
            if (!sc.visible(r)) continue;
            bool hot = sc.hot(r);
            int32_t id0 = tr.opp_copies[gp.recs[0]].id;
            // 卡名未知的公开牌（隐蔽单位背面朝上）：不显示内部编号
            const std::wstring nm0 = !gp.name.empty() ? card_label(gp.name, id0) : tr.covert.count(id0) ? L"隐蔽单位" : L"未知卡牌";
            list_row(gfx, r, L"T" + std::to_wstring(turn_round(gp.first_turn)), ui::NUM, gp.name, nm0,
                     L"", r.Width - (x_cnt - r.X - 4), hot ? 1 : 0);
            count_chip(gfx, gp.copies, x_cnt + 37, r.Y + RH / 2);
            bool gen = gp.last_origin == ORIGIN_GENERATED;
            std::wstring src = origin_short(gp.last_origin);
            float pw = text_width(gfx, src, 10.5f, true) + 10;
            tag(gfx, src, x_src + 30 + pw / 2, r.Y + RH / 2, gen);
            std::wstring extra = L"第 " + std::to_wstring(turn_round(gp.first_turn)) + L" 回合首次打出 · 共 "
                               + std::to_wstring(gp.copies) + L" 张\n最后一张来源：" + origin_label(gp.last_origin);
            for (size_t r2 : gp.recs) {
                const PlayedCopy& p = tr.opp_copies[r2];
                extra += L"\n  T" + std::to_wstring(turn_round(p.first_turn)) + L"  " + origin_label(p.origin);
            }
            sc.hover(r, card_tip(gp.name, 0, extra));
            sc.click(r, gp.name);
        }
        sc.finish();
    }
    draw_detail(gfx, W, H);
}

static bool save_png(Gdiplus::Bitmap& bmp, const wchar_t* path) {
    CLSID clsid{};
    UINT n = 0, sz = 0;
    Gdiplus::GetImageEncodersSize(&n, &sz);
    std::vector<BYTE> buf(sz);
    auto* enc = (Gdiplus::ImageCodecInfo*)buf.data();
    Gdiplus::GetImageEncoders(n, sz, enc);
    for (UINT k = 0; k < n; ++k) if (wcscmp(enc[k].MimeType, L"image/png") == 0) clsid = enc[k].Clsid;
    return bmp.Save(path, &clsid, nullptr) == Gdiplus::Ok;
}

