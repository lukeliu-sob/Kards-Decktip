// app_cpp/src/overlay.hpp — 游戏内悬浮窗 namespace ov：样式、各窗绘制、布局、持久化、交互
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- 游戏内悬浮窗
// 三个独立的悬浮窗（分层窗口，按像素 alpha）：对方手牌条、我方牌库、对方牌库。
// 另有第四个窗：点击卡牌弹出的卡牌详情（描述 + 衍生 / 开发的可能卡牌，可继续点开）。
//  - 全部为浮动小窗：拖动标题移动到任意位置；牌库窗拖动底边可任意调整高度（默认按内容、最多 72% 画面高）。
//    默认：我方牌库在左、对方牌库在右，手牌条在顶部居中。双击标题恢复默认位置与高度。
//  - 位置 / 高度按游戏客户区的比例保存（live/overlay.ini），游戏窗口移动 / 缩放时跟随。
//  - 不抢焦点（WS_EX_NOACTIVATE），点击后游戏仍在前台；滚轮滚动牌库列表。
//  - 设计坐标以 1920×1080 为基准，按游戏客户区等比缩放（× ZOOM）。
//  - 内容只来自已过滤的 TrackerView / MatchTracker，与主窗口同源（opp_deck_summary / opp_hand_slots）。
namespace ov {
using Gdiplus::Color;
static const Color PANEL(0xEE191418), EDGE(0xFF3B2D36), ROWBG(0xFF261E24), SLOT(0xFF2A2128), SLOT_EDGE(0xFF43333D),
    SHADE(0xFF1C161B);
static const float BASE_W = 1920, BASE_H = 1080, ZOOM = 1.1f;   // ZOOM：在等比缩放之上整体放大，游戏里更易读
// ---- 悬浮窗的三种样式（尺寸 / 圆角统一由这里给出，绘制用 ov_counter / ov_card_begin / ov_list_begin）
//  计数器 COUNTER：单行胶囊，强调色竖条 + 左标签 + 右数值，状态用边框 / 数值颜色表示（场攻 / 疲劳）
//  信息卡 CARD：小标题栏（CARD_HEAD）+ 内容，圆角 CARD_R（炸槽 / 起义 / 七十三联队 / 上一个阵亡 / 乌拉尔类卡牌）
//  列表面板 LIST：大标题栏（HEAD_H：标题 + 张数胶囊 + 最小化）+ 可滚动列表 + 底边调高，圆角 LIST_R（牌库 / 坟场）
//  信息卡与列表面板同宽（PANEL_W），同一列上下对齐
static const float PANEL_W = 280, COUNTER_W = 210, COUNTER_H = 32;
static const float CARD_R = 12, LIST_R = 14, CARD_HEAD = 34;
static const float SIDE_W = PANEL_W, HEAD_H = 46, FLOAT_MAX = 0.72f;
static const float SIDE_MARGIN = 14, SIDE_Y = 120;                 // 牌库窗默认位置：距左 / 右边缘、距顶
static const float GRIP_H = 12, MIN_H = 150;                       // 牌库窗底边调高区 / 最小高度
static const float ROW_H = 36, ROW_SUB_H = 42, ROW_GAP = 4, SEC_H = 24, NOTE_H = 24, STATS_H = 60;
static const float HAND_PAD = 10, HAND_LBL = 82, HAND_GAP = 6, HAND_SW = 140, HAND_SH = 76;
static const float HAND_NOTE_H = 20, HAND_NOTE_W = 420;   // 手牌条底部的改费提示：每行高度 / 至少留出的宽度
static const float STATUS_W = 270, STATUS_H = 30;
static const float CNT_LINE = 22, CNT_PAD = 6, CNT_GAP = 6;        // 局内计数块：每行高 / 上下内边距 / 与下方间距
static const float DET_W = 340, DET_HEAD = 70, DET_MIN_H = 150;   // 卡牌详情窗：宽 / 头部高 / 最小高
static const float MINI_W = 196, MINI_H = 32;                     // 最小化后的胶囊条
static const float DOCK_SNAP = 16, TUCK_W = 6;                     // 贴边：松手时离左 / 右边缘多近算贴边 / 收起后露出的细条宽
static const DWORD TUCK_DELAY = 400;                               // 贴边：鼠标离开多久后收起（毫秒）
static const float SLOTS_W = PANEL_W, SLOTS_HEAD = CARD_HEAD, SLOTS_LINE = 24;   // 炸槽计数（信息卡）：每行高
static const float ATK_W = COUNTER_W, ATK_H = COUNTER_H;          // 场攻（计数器）
static const float FAT_W = COUNTER_W, FAT_H = COUNTER_H;          // 疲劳（计数器）
static const float UP_W = PANEL_W, UP_HEAD = CARD_HEAD, UP_BODY = 48;        // 起义（信息卡）：内容高
static const float D73_W = PANEL_W, D73_HEAD = CARD_HEAD, D73_MAX = 0.6f;    // 七十三联队（信息卡）：最高占画面比例
static const float LAST_W = PANEL_W, LAST_HEAD = CARD_HEAD;                  // 上一个阵亡（信息卡）
static const float UPG_W = PANEL_W, UPG_HEAD = CARD_HEAD, UPG_MAX = 0.6f;    // 乌拉尔类卡牌（信息卡）：最高占画面比例
static const float CHIP_H = 20, CHIP_GAP = 4;                     // 候选卡名小标签：高 / 间距
static const float GRAVE_W = PANEL_W, GRAVE_MAX = 0.5f;           // 坟场（列表面板）：默认最高占画面比例
static const float COV_W = PANEL_W, COV_HEAD = CARD_HEAD;                         // 隐蔽（信息卡）
static const float CM_W = PANEL_W, CM_MAX = 0.3f;                                  // 反制提示（列表面板）：默认最高占画面比例
static const float OD_W = PANEL_W, OD_MAX = 0.4f;                                  // 对手卡组（列表面板）：默认最高占画面比例
// 竞技场选牌提示（信息卡）：本轮候选 A / B / C 各一行；默认水平居中、上沿在画面高 × DRAFT_Y（候选卡下方；游戏里的实际位置
// 未实测，可拖动调整，位置会保存）
// 竞技场选牌提示：每张候选卡上方一个标签，每行“方案名：分数”（每个启用的评分方案一行）。标签宽随卡宽（DRAFT_LW_MIN ~ MAX），
// 与卡牌上沿间隔 DRAFT_GAP；所有标签在同一个分层窗口里，标签之间透明（点击穿透到游戏）。没有卡牌位置时按 DRAFT_FALLBACK_* 横排
static const float DRAFT_ROW = 20, DRAFT_PAD = 6, DRAFT_GAP = 8, DRAFT_LW_MIN = 132, DRAFT_LW_MAX = 230;
static const float DRAFT_FALLBACK_STEP = 0.2f, DRAFT_FALLBACK_TOP = 0.32f;
}

struct OvRow {
    enum Kind { SECTION, CARD, NOTE } kind = CARD;
    std::wstring badge;                    // 左侧徽标（顶 / 顶2 / ×3 / T9）；可空
    Gdiplus::Color badge_c = ui::NUM;
    std::string card;                      // 卡牌 id（卡图 + 费用）；空 = 未知卡牌
    std::wstring name, sub, right;         // right：SECTION 的计数 / CARD 的标签
    bool strong = false;                   // 标签强调
    int count = 0;                         // >0：右侧显示 ×n 徽章（优先于 right）
    std::string click;                     // 点击打开详情的卡牌（空 = 用 card）
    int cost = -1;                         // 费用角标：实例的当前费用（≥0 时优先于卡面费用）
    float height() const {
        return kind == SECTION ? ov::SEC_H : kind == NOTE ? ov::NOTE_H
             : (sub.empty() ? ov::ROW_H : ov::ROW_SUB_H) + ov::ROW_GAP;
    }
};
static OvRow ov_section(const std::wstring& t, const std::wstring& right = L"") {
    OvRow r; r.kind = OvRow::SECTION; r.name = t; r.right = right; return r;
}
static OvRow ov_note(const std::wstring& t) { OvRow r; r.kind = OvRow::NOTE; r.name = t; return r; }
static float ov_rows_h(const std::vector<OvRow>& rows) {
    float h = 0;
    for (const auto& r : rows) h += r.height();
    return h;
}

// 牌库顶行（敌我共用）
static OvRow ov_top_row(const KnownRow& k) {
    OvRow r;
    r.badge = k.pos == 1 ? L"顶" : k.pos > 0 ? (L"顶" + std::to_wstring(k.pos)) : L"库";
    r.badge_c = k.pos == 1 ? ui::ACCENT_TXT : ui::NUM;
    r.card = k.name;
    r.name = k.name.empty() ? L"未知卡牌" : card_label(k.name, k.id);
    r.cost = k.cost;                     // 明牌或已知改费牌的当前费用（≥0 时费用角标优先于卡面，被改过显示为绿色）
    r.sub = join_sub(src_text(k.src, k.how, k.exact),
                     join_sub(deck_vals_text(k.name, -1, k.atk, k.def), maybe_cost_text(k.maybe_cost)));
    r.right = WHY_LBL[k.why];
    r.strong = k.why != WHY_SEEN;
    return r;
}

static std::vector<OvRow> ov_oppdeck_rows(const OppImportInfo& o);   // 对手卡组窗的行（B-089，定义在反制提示窗之后）
static std::wstring ov_oppdeck_right(const OppImportInfo& o);        // 标题栏右侧的“剩 N～M 张”
// 一帧悬浮窗要显示的全部内容（加锁拷出，之后绘制不再碰共享状态）
// 局内计数块的一行：左标签、右数值；warn = 数值标红（可致命）
struct OvCount { std::wstring label, value, note; bool strong = false, warn = false; };
struct OvData {
    bool in_match = false;
    int slots_lost[2] = {0, 0}, slots_cur[2] = {-1, -1};   // 0 我方 1 对方：失去过的指挥点槽 / 当前槽数（估算，-1 未知）
    int atk[2] = {0, 0};                                  // 场攻：该方场上下回合能打到敌方总部的攻击力合计
    bool atk_lethal[2] = {false, false};                  // 场攻 ≥ 敌方总部剩余血量
    int fatigue[2] = {-1, -1};                            // 该方下一次疲劳伤害（GS.FatigueDamage*；-1 = 未读到）
    int deck_left[2] = {-1, -1};                          // 该方牌库张数（牌库抽空后疲劳才会因抽牌触发）
    std::vector<OvCount> my_counts, opp_counts;
    std::vector<HandSlot> hand;            // 按手牌顺序（张数）
    std::vector<HandGroup> hand_groups;    // 显示用分组
    std::vector<std::wstring> hand_notes;  // 对方手牌受到的改费（opp_hand_cost_notes），手牌条底部逐行显示
    std::vector<OvRow> my_rows, opp_rows;
    int my_total = 0, opp_total = 0, opp_stats[2] = {0, 0};   // 对方：未知 / 已知
    UprisingInfo up;                       // 起义：被消灭的波兰单位
    DrSummary dr[2];                       // 步兵第七十三联队：0 我方 1 对方
    LastDeadInfo last[2];                  // 上一个被消灭的友方单位：0 我方 1 对方
    UpgradeInfo upg;                       // 乌拉尔类卡牌：我方场上各单位的候选
    GraveInfo grave[2];                    // 坟场：0 我方 1 对方
    std::vector<OvRow> grave_rows[2];      // 坟场窗的列表（生效中 + 各类别）
    CounterInfo cm;                        // 反制提示：对方剩余指挥点够触发的反制
    CovertInfo covert;                     // 隐蔽：对方场上隐蔽中的单位
    OppImportInfo od;                      // 对手卡组（B-089）：赛前导入的卡组里还没公开出现过的牌
    std::vector<OvRow> od_rows;
    std::vector<OvRow> cm_rows;
    int turn = -1;
    DraftHint draft;                       // 竞技场选牌提示（只在不在对局时采集）
};
static float ov_counts_h(const std::vector<OvCount>& cs) {
    return cs.empty() ? 0.f : cs.size() * ov::CNT_LINE + 2 * ov::CNT_PAD + ov::CNT_GAP;
}
static OvData ov_collect() {
    OvData d;
    std::lock_guard<std::mutex> lk(g_app.mtx);
    const TrackerView& v = g_app.view;
    const MatchTracker& tr = g_app.tracker;
    d.in_match = v.in_match;
    if (!v.in_match) {
        d.draft = draft_hint_enabled(v.s.draft);   // 评分方案只在 UI 线程读写，ov_collect 也在 UI 线程
        return d;
    }
    d.hand = opp_hand_slots(v, tr);
    d.hand_groups = group_hand(d.hand);
    d.hand_notes = opp_hand_cost_notes(tr);
    // 局内计数：盟国（对方牌库窗）；炸槽计数、场攻（独立小窗）
    {
        auto hq_left = [&](int lr) {          // 总部剩余血量（Snapshot 下标）；-1 = 未知
            if (g_rec.hq_hp[lr] >= 0) return std::max(0, g_rec.hq_hp[lr] - g_rec.hq_pending[lr]);
            if (g_rec.hq_max[lr] > 0 && g_rec.hq_total[lr] == 0) return g_rec.hq_max[lr];   // 还没受过伤
            return -1;
        };
        // 炸槽计数 / 场攻：各自独立的小窗（ov_paint_slots / ov_paint_atk）
        for (int k = 0; k < 2; ++k) {                       // k：0 我方 1 对方
            d.slots_lost[k] = v.s.slots_lost[k ? v.opp : v.mine];
            d.slots_cur[k] = g_rec.kr_slots[k];
            const int atk_side = k ? v.opp : v.mine, def_side = k ? v.mine : v.opp;
            d.atk[k] = board_threat(v, atk_side).total;
            const int hp = hq_left(def_side);
            d.atk_lethal[k] = hp > 0 && d.atk[k] >= hp;
            d.fatigue[k] = v.s.fatigue[k ? v.opp : v.mine];
            d.deck_left[k] = k ? v.opp_deck_count : tr.my_deck_total;
        }
        AllyInfo a = opp_ally_info(v, tr);
        OvCount ally;
        ally.label = L"盟国";
        if (a.ally.empty()) ally.value = a.main.empty() ? L"未知" : L"尚未打出";
        else {
            ally.value = widen(a.ally) + L" " + std::to_wstring(a.seen) + L"/" + std::to_wstring(ALLY_MAX);
            ally.note = a.seen < ALLY_MAX ? L"至多还剩 " + std::to_wstring(ALLY_MAX - a.seen) + L" 张" : L"已达上限";
            ally.strong = true;
        }
        d.opp_counts = {ally};                    // 牌库窗只留盟国；指挥点槽 / 场攻在独立小窗里
        // 亡计 / 起义计数窗
        d.up = uprising_info(v, tr);
        d.dr[0] = deathrattle_summary(v, tr, v.mine);
        d.dr[1] = deathrattle_summary(v, tr, v.opp);
        d.last[0] = last_dead_info(v, tr, v.mine);
        d.last[1] = last_dead_info(v, tr, v.opp);
        d.upg = upgrade_info(v, tr);
        d.covert = covert_info(v, tr);
        d.od = opp_import_info(v, tr);
        d.od_rows = ov_oppdeck_rows(d.od);
        d.turn = v.s.turn;
        // 坟场：生效中的持续效果在前，之后按类别分段（段内按费用从低到高），同名同来源合并计数
        for (int s = 0; s < 2; ++s) {
            const GraveInfo& G = d.grave[s] = grave_info(v, tr, s ? v.opp : v.mine);
            auto& rows = d.grave_rows[s];
            if (!G.auras.empty()) {
                rows.push_back(ov_section(L"生效中", std::to_wstring(G.auras.size()) + L" 项"));
                for (const auto& aura : G.auras) {
                    OvRow r;
                    r.card = aura.name;
                    r.name = card_label(aura.name, 0) + (aura.count > 1 ? L" ×" + std::to_wstring(aura.count) : L"");
                    r.sub = aura.cost.empty() ? L"总部获得能力 · 本局持续"
                          : L"改费：" + aura.cost + (aura.left > 0 ? L" · 还有 " + std::to_wstring(aura.left) + L" 张" : L"");
                    if (aura.turn >= 0) r.sub += L" · T" + std::to_wstring(turn_round(aura.turn));
                    r.right = L"生效中";
                    r.strong = true;
                    rows.push_back(r);
                }
            }
            int cat = -1;
            for (const auto& e : G.rows) {
                if (e.cat != cat) {
                    cat = e.cat;
                    rows.push_back(ov_section(GRAVE_CAT_ZH[cat], std::to_wstring(G.n[cat]) + L" 张"));
                }
                OvRow r;
                r.card = e.name;
                r.name = card_label(e.name, 0);
                std::wstring src = e.conv ? (e.src.empty() ? L"被转换" : L"被 " + card_label(e.src, 0) + L" 转换")
                                 : !e.gen ? L"套牌" : e.src.empty() ? L"局内衍生 · 来源未知" : src_text(e.src, e.how, e.exact);
                if (e.conv && e.gen) src = join_sub(L"局内衍生", src);
                r.sub = join_sub(src, e.turn >= 0 ? L"最近 T" + std::to_wstring(turn_round(e.turn)) : L"");
                r.count = e.count;
                rows.push_back(r);
            }
            if (G.rows.empty() && G.auras.empty()) rows.push_back(ov_note(L"还没有牌进入坟场"));
        }
    }
    // 我方牌库
    {
        auto& rows = d.my_rows;
        std::vector<const KnownRow*> tops;
        for (const auto& k : tr.known)
            if (k.section == KNOWN_MY_DECK && k.why != WHY_SHUFFLED) tops.push_back(&k);
        if (!tops.empty()) {
            rows.push_back(ov_section(L"牌库顶 · 按顺序", std::to_wstring(tops.size()) + L" 张"));
            for (const KnownRow* k : tops) rows.push_back(ov_top_row(*k));
        }
        rows.push_back(ov_section(L"剩余卡牌", std::to_wstring(tr.my_deck.size()) + L" 种"));
        for (const auto& n : tr.cost_notes) rows.push_back(ov_note(cost_note_text(n)));
        for (const auto& e : tr.my_deck) {
            OvRow r;
            r.card = e.name;
            r.name = card_label(e.name, 0);
            r.sub = join_sub(join_sub(join_sub(deck_src_note(e), deck_cost_note(e)), deck_vals_text(e.name, -1, e.atk, e.def)),
                             e.shuffled ? L"含局内洗入 " + std::to_wstring(e.shuffled) + L" 张" : L"");
            r.count = e.count;
            r.cost = e.cost;
            rows.push_back(r);
        }
        if (tr.my_deck.empty()) rows.push_back(ov_note(L"牌库已空"));
        d.my_total = tr.my_deck_total;
    }
    // 对方牌库
    {
        const OppDeckSummary od = opp_deck_summary(v, tr);
        auto& rows = d.opp_rows;
        if (!od.tops.empty()) {
            rows.push_back(ov_section(L"牌库顶 · 按顺序", std::to_wstring(od.tops.size()) + L" 张"));
            for (const KnownRow* k : od.tops) rows.push_back(ov_top_row(*k));
        }
        if (!od.inside.empty()) {
            rows.push_back(ov_section(L"已知在库 · 位置未知", std::to_wstring(od.inside_n) + L" 张"));
            for (const auto& p : od.inside) {
                OvRow r;
                r.badge = L"×" + std::to_wstring(p.n);
                r.badge_c = ui::ACCENT_TXT;
                r.card = p.name;
                r.name = card_label(p.name, 0);
                r.cost = p.cost;
                r.sub = join_sub(join_sub(deck_vals_text(p.name, -1, p.atk, p.def), maybe_cost_text(p.maybe_cost)),
                                 p.why == WHY_SHUFFLED ? L"局内洗入" : L"曾公开后回库");
                if (!p.src.empty()) r.sub += L" · 来自 " + card_label(p.src, 0);
                r.right = WHY_LBL[p.why];
                r.strong = p.why == WHY_SHUFFLED;
                rows.push_back(r);
            }
        }
        std::vector<const GenHint*> gdeck;
        for (const auto& h : tr.gen_hints) if (h.where == LOC_DECK) gdeck.push_back(&h);
        if (!gdeck.empty()) {
            rows.push_back(ov_section(L"衍生入库", std::to_wstring(gdeck.size()) + L" 张"));
            for (const GenHint* h : gdeck) {
                OvRow r;
                r.badge = L"T" + std::to_wstring(turn_round(h->turn));
                r.card = h->name;          // 只有卡名可确定时才有卡图
                r.name = !h->name.empty() ? card_label(h->name, h->id) : L"未知衍生牌";
                if (h->name.empty()) r.click = h->src;   // 卡名未知：点开来源卡看可能的卡牌
                r.sub = h->src.empty() ? L"来源未能判断"
                      : h->how == HOW_CONVERT ? L"由 " + card_label(h->src, 0) + L" 转换"
                      : ((h->exact ? L"来自 " : L"推测来自 ") + card_label(h->src, 0));
                rows.push_back(r);
            }
        }
        // 牌库情报（复制 / 开发对方卡组时看到的牌：巨人计算机、夜袭、ORP 闪电号、直布罗陀巨岩）：对方牌库窗里的一段，次级开关 g_opp_intel
        if (g_opp_intel.load() && !tr.intel.empty()) {
            int n_all = 0;
            for (const auto& in : tr.intel) n_all += in.n;
            rows.push_back(ov_section(L"牌库情报 · 曾在对方牌库", L"至少 " + std::to_wstring(n_all) + L" 张"));
            for (const auto& in : tr.intel) {
                OvRow r;
                r.badge = L"T" + std::to_wstring(turn_round(in.turn));
                r.card = in.name;
                r.name = card_label(in.name, 0);
                r.sub = join_sub(std::wstring(in.exact ? L"" : L"推测") + L"由 " + card_label(in.src, 0) + L" 看到",
                                 intel_copies_note(in.copies));
                r.count = in.n;
                rows.push_back(r);
            }
        }
        if (rows.empty()) rows.push_back(ov_note(L"暂无已知卡牌"));
        d.opp_total = od.total;
        d.opp_stats[0] = od.unknown;
        d.opp_stats[1] = od.named;
    }
    // 反制提示（独立的信息卡）
    d.cm = counter_info(v, tr);
    if (d.cm.relevant) {
        std::wstring head;
        for (const auto& n : d.cm.nations) head += (head.empty() ? L"" : L" · ") + widen(n);
        head += (head.empty() ? L"" : L" · ") + std::wstring(L"手牌中 ") + std::to_wstring(d.cm.hand_n) + L" 张可能是反制";
        d.cm_rows.push_back(ov_note(head));
        for (const auto& o : d.cm.opts) {
            OvRow r;
            r.card = o.name;
            r.name = card_label(o.name, 0);
            r.cost = o.cost;
            std::wstring sub;
            auto add = [&](const std::wstring& t) { sub += (sub.empty() ? L"" : L" · ") + t; };
            if (o.known) add(L"已知在对方手里");
            if (!o.gen_src.empty()) add(L"由 " + card_label(o.gen_src, 0) + L" 衍生");
            if (o.cost != o.base) {
                std::wstring by;
                for (const auto& b : o.by) by += (by.empty() ? L"" : L"、") + card_label(b, 0);
                add(L"卡面 " + std::to_wstring(o.base) + L" 费" + (by.empty() ? L"" : L"，" + by + L"改费"));
            }
            r.sub = sub;
            d.cm_rows.push_back(r);
        }
        if (d.cm.opts.empty()) d.cm_rows.push_back(ov_note(L"可能的反制都已排除"));
        if (d.cm.over > 0) d.cm_rows.push_back(ov_note(L"另有 " + std::to_wstring(d.cm.over) + L" 种费用不够，不会触发"));
        if (d.cm.ally_unknown) d.cm_rows.push_back(ov_note(L"盟国未公开：可能还有盟国的反制"));
        if (!d.cm.excluded.empty()) {
            d.cm_rows.push_back(ov_section(L"本回合已排除（实验性功能）", std::to_wstring(d.cm.excluded.size()) + L" 种"));
            for (const auto& o : d.cm.excluded) {
                OvRow r;
                r.card = o.name;
                r.name = card_label(o.name, 0);
                r.cost = o.cost;
                r.sub = o.why;
                d.cm_rows.push_back(r);
            }
        }
    }
    return d;
}

// ---- 绘制（设计坐标；k = 设计→设备缩放，卡图按设备像素 1:1 贴图）
static void ov_row(Gdiplus::Graphics& g, const OvRow& r, float x, float y, float w, float k) {
    if (r.kind == OvRow::SECTION) {
        Gdiplus::RectF rr(x + 4, y, w - 8, ov::SEC_H);
        text(g, r.name, rr, 10.5f, ui::SUB, true);
        float x0 = rr.X + text_width(g, r.name, 10.5f, true) + 6, x1 = rr.X + rr.Width;
        if (!r.right.empty()) {
            text(g, r.right, rr, 10, ui::SMALL, false, 2);
            x1 -= text_width(g, r.right, 10) + 6;
        }
        hline(g, x0, x1, rr.Y + rr.Height / 2 + 0.5f, ui::HAIR);
        return;
    }
    if (r.kind == OvRow::NOTE) {
        text(g, r.name, Gdiplus::RectF(x + 4, y, w - 8, ov::NOTE_H), 10.5f, ui::SMALL);
        return;
    }
    float h = r.sub.empty() ? ov::ROW_H : ov::ROW_SUB_H;
    fill_round(g, Gdiplus::RectF(x, y, w, h), 8, ov::ROWBG);
    float cx = x + 5;
    if (!r.badge.empty()) {
        text(g, r.badge, Gdiplus::RectF(cx, y, 28, h), 11, r.badge_c, true, 1);
        cx += 30;
    }
    float t = h - 10;
    Gdiplus::RectF tile(cx, y + 5, t, t);
    card_tile(g, r.card, tile, 6, k);
    if (const CardDetail* d = r.card.empty() ? nullptr : detail_of(r.card)) {
        int cost = r.cost >= 0 ? r.cost : d->cost;
        if (cost >= 0) {                        // 费用角标压在卡图左下角；被效果改过的用绿色
            Gdiplus::RectF cc(tile.X - 2, tile.Y + t - 13, cost >= 10 ? 20.f : 15.f, 14);   // 两位数加宽
            fill_round(g, cc, 4, r.cost >= 0 && d->cost >= 0 && r.cost != d->cost ? ui::OK : ui::ACCENT);
            text(g, std::to_wstring(cost), cc, 9.5f, ui::WHITE, true, 1);
        }
    }
    float rw = r.count > 0 ? 44.f : r.right.empty() ? 8.f : text_width(g, r.right, 10, true) + 22;
    float nx = cx + t + 8, nw = x + w - nx - rw;
    if (r.sub.empty()) {
        text(g, r.name, Gdiplus::RectF(nx, y, nw, h), 12.5f, ui::NAME);
    } else {
        text(g, r.name, Gdiplus::RectF(nx, y + 3, nw, h / 2), 12.5f, ui::NAME);
        text(g, r.sub, Gdiplus::RectF(nx, y + h / 2 - 1, nw, h / 2 - 3), 10, ui::SMALL);
    }
    if (r.count > 0) count_chip(g, r.count, x + w - 6, y + h / 2);
    else if (!r.right.empty()) tag(g, r.right, x + w - 6, y + h / 2, r.strong, 10);
}

// 炸槽计数（双方失去过的指挥点槽）、场攻 / 疲劳（我方 / 对方各一个“友方 / 敌方场攻：X”+“下一次疲劳伤害：X”）是独立的小窗，可单独开关
// 疲劳（我方 / 对方各一个“下一次疲劳伤害：X”）、起义（被消灭的波兰单位数）、步兵第七十三联队（我方 / 对方各一个，
// 会触发的亡计）、上一个阵亡（我方 / 对方各一个）、乌拉尔类卡牌（我方场上单位的候选）也都是独立小窗；
// 起义 / 七十三联队 / 上一个阵亡 / 乌拉尔工厂只在相关时显示；坟场（我方 / 对方各一个）在对局中一直显示，可拖底边调高；
// 对手卡组（B-089）在“对手卡组”页指定了当前对手且在对局中时显示，可拖底边调高
enum OvPanelId { OVP_HAND = 0, OVP_MY, OVP_OPP, OVP_SLOTS, OVP_ATK_MY, OVP_ATK_OPP, OVP_FAT_MY, OVP_FAT_OPP,
                 OVP_UPRISING, OVP_D73_MY, OVP_D73_OPP, OVP_LAST_MY, OVP_LAST_OPP, OVP_UPGRADE, OVP_GRAVE_MY, OVP_GRAVE_OPP,
                 OVP_COUNTER, OVP_COVERT, OVP_DRAFT, OVP_OPPDECK, OVP_DETAIL, OVP_COUNT };
static const int OVP_SAVED = OVP_DETAIL;      // 详情窗之前的窗保存位置；详情窗跟随点击处，不保存
static_assert(OVP_COUNT <= BTN_OVMIN0 - BTN_OVW0 && OVP_COUNT <= BTN_OVRESET0 - BTN_OVMIN0 && OVP_COUNT <= BTN_OVCAT0 - BTN_OVRESET0,
              "overlay page button id ranges overlap: widen BTN_OVW0 / BTN_OVMIN0 / BTN_OVRESET0 / BTN_OVCAT0");
static bool ov_pill(int id) { return id == OVP_ATK_MY || id == OVP_ATK_OPP || id == OVP_FAT_MY || id == OVP_FAT_OPP; }
static bool ov_minimizable(int id) { return !ov_pill(id) && id != OVP_DRAFT; }   // 场攻 / 疲劳只有一行、选牌提示附在卡牌上，不需要最小化
static bool ov_dockable(int id) { return id != OVP_DRAFT && id != OVP_DETAIL; }   // 选牌提示附在卡牌上、详情窗跟随点击处，不贴边

// 点击区（设计坐标，窗口内）：打开卡牌详情（card 或天气系别 wx），或详情窗的按钮
enum OvBtn { OVB_NONE = 0, OVB_CLOSE, OVB_BACK, OVB_MIN /* 最小化 */, OVB_RESTORE /* 还原 */, OVB_STAGE0 = 10 /* 多段开发分段：OVB_STAGE0 + 段号 */, OVB_STAGE_END = 18 };
struct OvItem { std::string card; int wx = WX_NONE; bool operator==(const OvItem& o) const { return card == o.card && wx == o.wx; } };
struct OvClick { Gdiplus::RectF rc; OvItem item; int btn = OVB_NONE; };

struct OvWin {
    HWND hwnd = nullptr;
    bool enabled = true;                     // 主窗口“悬浮窗”页的开关：关 = 不显示
    bool minimized = false;                  // 最小化：收成一个胶囊条（标题 + 张数），单击还原
    DWORD toggled = 0;                       // 最近一次最小化 / 还原的时刻（挡住紧跟着的双击）
    // 持久状态（相对游戏客户区的比例；<0 = 默认）
    float fx = -1, fy = -1;                  // 位置：手牌条为中心 x、上沿 y；牌库窗为左上角
    float fh = -1;                           // 牌库窗高度；<0 = 按内容（最多 FLOAT_MAX）
    int dock = 0;                            // 贴边：-1 左、1 右、0 不贴边（拖到边缘松手时设置，拖离边缘清除）
    // 贴边收起（运行时）：鼠标离开 TUCK_DELAY 后收成边缘的细条，鼠标移到细条上弹出
    bool tucked = false;
    DWORD away = 0;                          // 鼠标离开的时刻（0 = 在窗上）
    // 运行时
    float scroll = 0, content = 0, view = 0; // 设计坐标
    RECT rc{};                               // 屏幕矩形（设备像素）
    bool shown = false;
    HDC mem = nullptr; HBITMAP bmp = nullptr, old = nullptr; void* bits = nullptr; int bw = 0, bh = 0;
    Gdiplus::RectF head;                     // 拖动移动区（设计坐标，窗口内）
    Gdiplus::RectF grip;                     // 拖动调高区（底边；空 = 不可调高）
    Gdiplus::RectF sbar, thumb;              // 滚动条命中区（轨道 / 滑块；空 = 内容放得下）
    std::vector<OvClick> clicks;             // 每次绘制重建
    uint64_t paint_sig = 0;                  // 上次重绘时的内容签名（内容未变时跳过重绘）
    bool paint_valid = false;
    bool paint_mini = false, paint_tucked = false;
};
static OvWin g_ov[OVP_COUNT];
static OvData g_ov_data;                     // 最近一次采集的内容（位置跟随时复用）
static RECT g_ov_game{};                     // 游戏客户区（屏幕坐标）
static float g_ov_k = 1;                     // 设计→设备缩放
static float g_ov_hand_sw = ov::HAND_SW;     // 手牌卡位宽（随张数压缩）
static bool g_ov_persist = true;             // 测试 / 离屏渲染时不写 overlay.ini
static int g_ov_drag = -1;                   // 正在拖动的窗
static bool g_ov_resizing = false;           // true = 拖底边调高；false = 拖标题移动
static POINT g_ov_grab{}, g_ov_down{};       // 按下点：窗内偏移（设备像素）/ 屏幕坐标
static LONG g_ov_h0 = 0;                     // 调高开始时的窗口高度（设备像素）
static bool g_ov_moved = false;
static int g_ov_sdrag = -1;                  // 正在拖动滚动条的窗
static float g_ov_sgrab = 0;                 // 按下点相对滑块上沿（设计坐标）
// 卡牌详情窗：详情栈（“返回”回到上一张）与锚点（打开它的窗、被点元素的位置，设计坐标、相对游戏客户区）
static std::vector<OvItem> g_ov_detail;
static int g_ov_det_from = OVP_HAND;
static int g_ov_det_stage = 0;               // 多段开发：正在看第几段（详情栈变化时归零）
static float g_ov_det_ax = 0, g_ov_det_ay = 0;   // 被点元素：中心 x / 上沿 y
static float g_ov_det_content = 0;           // 详情内容总高（设计坐标；打开 / 切换时测量）
static float g_ov_d73_content[2] = {0, 0};   // 七十三联队窗（0 我方 1 对方）内容总高（每次采集后测量）
static float g_ov_upg_content = 0;           // 乌拉尔类卡牌窗内容总高（每次采集后测量）

// 滚动条：轨道 + 滑块（拖动中高亮）。命中区比画出来的宽，便于抓取；内容放得下时清空
static void ov_scrollbar(Gdiplus::Graphics& g, OvWin& p, const Gdiplus::RectF& view, float W) {
    p.sbar = p.thumb = Gdiplus::RectF();
    if (p.content <= p.view + 0.5f || view.Height <= 0) return;
    // 滑块至少 24（轨道很短时不超过轨道一半，保证还能拖）
    const float th = std::max(std::min(24.f, view.Height / 2), view.Height * view.Height / p.content);
    const float ty = view.Y + (view.Height - th) * (p.scroll / std::max(1.f, p.content - p.view));
    const bool act = g_ov_sdrag >= 0 && &g_ov[g_ov_sdrag] == &p;
    fill_round(g, Gdiplus::RectF(W - 10, view.Y, 6, view.Height), 3, with_alpha(ui::SCROLL, 0x38));
    fill_round(g, Gdiplus::RectF(W - 10, ty, 6, th), 3, act ? ui::ACCENT : ui::SCROLL);
    p.sbar = Gdiplus::RectF(W - 16, view.Y, 16, view.Height);
    p.thumb = Gdiplus::RectF(W - 16, ty, 16, th);
}
// 把滑块上沿移到 y（设计坐标）对应的滚动位置
static void ov_scroll_to_thumb(OvWin& p, float y) {
    const float span = p.sbar.Height - p.thumb.Height, room = std::max(0.f, p.content - p.view);
    if (span <= 0) return;
    p.scroll = std::max(0.f, std::min(room, (y - p.sbar.Y) / span * room));
}

// 标题栏上的最小化按钮（“–”）：画出来并登记点击区
static void ov_min_button(Gdiplus::Graphics& g, OvWin& p, Gdiplus::RectF r) {
    fill_round(g, r, r.Height / 2, ui::SURFACE);
    stroke_round(g, r, r.Height / 2, ui::CARD_EDGE);
    Gdiplus::Pen pen(ui::LIGHT_TXT, 1.5f);
    pen.SetStartCap(Gdiplus::LineCapRound); pen.SetEndCap(Gdiplus::LineCapRound);
    float mx = r.X + r.Width / 2, my = r.Y + r.Height / 2;
    g.DrawLine(&pen, mx - 4, my, mx + 4, my);
    p.clicks.push_back({r, {}, OVB_MIN});
}
// 最小化后的胶囊条：强调色竖条 + 标题 + 张数 + 还原图标；整条可拖动，单击（没有拖动）还原
static void ov_paint_mini(Gdiplus::Graphics& g, int id, OvWin& p, float W, float H, const OvData& d) {
    p.head = Gdiplus::RectF(0, 0, W, H);
    p.grip = p.sbar = p.thumb = Gdiplus::RectF();
    p.clicks.clear();
    p.clicks.push_back({Gdiplus::RectF(0, 0, W, H), {}, OVB_RESTORE});
    Gdiplus::RectF b(0.5f, 0.5f, W - 1, H - 1);
    fill_round(g, b, H / 2, ov::PANEL);
    stroke_round(g, b, H / 2, with_alpha(ui::ACCENT, 0x70));
    fill_round_grad(g, Gdiplus::RectF(12, H / 2 - 7, 3, 14), 1.5f, ui::ACCENT2, ui::ACCENT);
    std::wstring title, right;
    if (id == OVP_HAND) { title = L"对方手牌"; if (d.in_match) right = std::to_wstring(d.hand.size()) + L" 张"; }
    else if (id == OVP_MY) { title = L"我方牌库"; if (d.in_match) right = std::to_wstring(d.my_total) + L" 张"; }
    else if (id == OVP_OPP) { title = L"对方牌库"; if (d.in_match) right = std::to_wstring(d.opp_total) + L" 张"; }
    else if (id == OVP_SLOTS) {
        title = L"炸槽";
        if (d.in_match) right = L"我 " + std::to_wstring(d.slots_lost[0]) + L" · 敌 " + std::to_wstring(d.slots_lost[1]);
    }
    else if (id == OVP_UPRISING) { title = L"起义"; right = L"波兰阵亡 " + std::to_wstring(d.up.total); }
    else if (id == OVP_D73_MY || id == OVP_D73_OPP) {
        const int s = id == OVP_D73_OPP;
        title = s ? L"七十三联队 · 对方" : L"七十三联队 · 我方";
        right = std::to_wstring(d.dr[s].triggers) + L" 次亡计";
    }
    else if (id == OVP_LAST_MY || id == OVP_LAST_OPP) {
        const LastDeadInfo& L = d.last[id == OVP_LAST_OPP];
        title = id == OVP_LAST_OPP ? L"上一个阵亡 · 对方" : L"上一个阵亡 · 我方";
        right = L.id < 0 ? L"无" : L.name.empty() ? L"未知单位" : card_label(L.name, L.id);
    }
    else if (id == OVP_GRAVE_MY || id == OVP_GRAVE_OPP) {
        const GraveInfo& G = d.grave[id == OVP_GRAVE_OPP];
        title = id == OVP_GRAVE_OPP ? L"坟场 · 对方" : L"坟场 · 我方";
        right = std::to_wstring(G.total) + L" 张" + (G.auras.empty() ? L"" : L" · 生效中 " + std::to_wstring(G.auras.size()));
    }
    else if (id == OVP_DRAFT) {
        title = L"竞技场选牌";
        for (size_t s = 0; s < d.draft.opts.size(); ++s)
            if (d.draft.opts[s].top) right = std::wstring(1, (wchar_t)(L'A' + s)) + L" 最高";
    }
    else if (id == OVP_COUNTER) { title = L"可能的反制"; right = std::to_wstring(d.cm.opts.size()) + L" 种"; }
    else if (id == OVP_COVERT) { title = L"隐蔽 · 对方"; right = std::to_wstring(d.covert.units.size()) + L" 个单位"; }
    else if (id == OVP_OPPDECK) { title = L"对手卡组"; right = d.od.active ? ov_oppdeck_right(d.od) : L""; }
    else if (id == OVP_UPGRADE) {
        title = upgrade_title(d.upg);   // 胶囊条
        right = d.upg.secs.empty() ? L"" : std::to_wstring(d.upg.secs[0].targets.size()) + L" 个目标";
    }
    else {
        title = L"卡牌详情";
        if (!g_ov_detail.empty()) {
            const OvItem& it = g_ov_detail.back();
            right = !it.card.empty() ? card_label(it.card, 0) : std::wstring(WX_NAMES[it.wx]) + L"天气牌";
        }
    }
    // 右侧还原图标（方框）
    Gdiplus::RectF ic(W - H + 6, 6, H - 12, H - 12);
    fill_round(g, ic, ic.Height / 2, ui::SURFACE);
    {
        Gdiplus::Pen pen(ui::LIGHT_TXT, 1.3f);
        float mx = ic.X + ic.Width / 2, my = ic.Y + ic.Height / 2;
        g.DrawRectangle(&pen, mx - 4.f, my - 3.5f, 8.f, 7.f);
    }
    float tw = text_width(g, title, 11.5f, true);
    text(g, title, Gdiplus::RectF(22, 0, tw + 4, H), 11.5f, ui::HEAD, true);
    if (!right.empty())
        text(g, right, Gdiplus::RectF(22 + tw + 8, 0, ic.X - (22 + tw + 8) - 4, H), 10.5f, ui::SUB, false);
}

// ---- 三种样式的公共绘制（见 namespace ov 开头的说明）
// 外框：面板底色 + 描边
static void ov_frame(Gdiplus::Graphics& g, float W, float H, float r, Gdiplus::Color edge = ov::EDGE) {
    Gdiplus::RectF b(0.5f, 0.5f, W - 1, H - 1);
    fill_round(g, b, r, ov::PANEL);
    stroke_round(g, b, r, edge);
}
// 独立小窗的标题栏：强调色竖条 + 标题 +（可选）右侧小字 + 最小化按钮
static void ov_small_head(Gdiplus::Graphics& g, OvWin& p, float W, float head_h, const std::wstring& title, const std::wstring& right) {
    p.head = Gdiplus::RectF(0, 0, W, head_h);
    fill_round_grad(g, Gdiplus::RectF(12, 10, 3, 14), 1.5f, ui::ACCENT2, ui::ACCENT);
    const float tw = text_width(g, title, 11.5f, true);
    text(g, title, Gdiplus::RectF(21, 4, tw + 4, head_h - 6), 11.5f, ui::HEAD, true);
    if (!right.empty()) text(g, right, Gdiplus::RectF(21 + tw + 8, 4, W - 36 - (21 + tw + 8), head_h - 6), 10, ui::SMALL, false, 2);
    ov_min_button(g, p, Gdiplus::RectF(W - 28, 7, 20, 20));
    hline(g, 10, W - 10, head_h - 0.5f, ui::HAIR);
}
// 计数器：单行胶囊（整条可拖动）。tone：普通（dim = 数值为 0 / 未知，用浅色）· 强调 · 警告（标红）
enum OvTone { TONE_NORMAL = 0, TONE_ACCENT, TONE_WARN };
static void ov_counter(Gdiplus::Graphics& g, OvWin& p, float W, float H, const std::wstring& label, const std::wstring& value,
                       int tone, bool dim = false) {
    p.head = Gdiplus::RectF(0, 0, W, H);
    p.grip = p.sbar = p.thumb = Gdiplus::RectF();
    p.clicks.clear();
    const Gdiplus::Color edge = tone == TONE_WARN ? ui::ERR : tone == TONE_ACCENT ? ui::ACCENT : ov::EDGE;
    ov_frame(g, W, H, H / 2, edge);
    fill_round_grad(g, Gdiplus::RectF(12, H / 2 - 7, 3, 14), 1.5f, ui::ACCENT2, ui::ACCENT);
    const Gdiplus::Color vc = tone == TONE_WARN ? ui::ERR : tone == TONE_ACCENT ? ui::ACCENT_TXT : dim ? ui::LIGHT_TXT : ui::TITLE;
    const float vw = text_width(g, value, 14, true) + 4;
    text(g, value, Gdiplus::RectF(W - 14 - vw, 0, vw, H), 14, vc, true, 2);
    text(g, label, Gdiplus::RectF(21, 0, W - 21 - 14 - vw - 6, H), 11, ui::SUB, true);
}
// 信息卡：外框 + 小标题栏（标题、右侧小字、最小化）。内容从 CARD_HEAD 之下开始
static void ov_card_begin(Gdiplus::Graphics& g, OvWin& p, float W, float H, const std::wstring& title, const std::wstring& right) {
    p.clicks.clear();
    ov_frame(g, W, H, ov::CARD_R);
    ov_small_head(g, p, W, ov::CARD_HEAD, title, right);
}
// 列表面板：外框 + 大标题栏（标题、张数胶囊、最小化）+ 底边调高手柄。返回内容区上沿
static float ov_list_begin(Gdiplus::Graphics& g, OvWin& p, float W, float H, const std::wstring& title, const std::wstring& badge) {
    using namespace ov;
    p.clicks.clear();
    ov_frame(g, W, H, LIST_R);
    p.head = Gdiplus::RectF(0, 0, W, HEAD_H);
    p.grip = Gdiplus::RectF(0, H - GRIP_H, W, GRIP_H);
    fill_round_grad(g, Gdiplus::RectF(14, 16, 3.5f, 15), 1.75f, ui::ACCENT2, ui::ACCENT);
    text(g, title, Gdiplus::RectF(24, 9, W - 110, 28), 14.5f, ui::HEAD, true);
    float px = pill(g, badge, W - 12, 23, ui::MUTED_BG, ui::MUTED_TXT, 10.5f);
    ov_min_button(g, p, Gdiplus::RectF(px - 28, 12, 22, 22));
    hline(g, 12, W - 12, HEAD_H - 3.5f, ui::HAIR);
    fill_round(g, Gdiplus::RectF(W / 2 - 18, H - 7, 36, 3), 1.5f, ui::SCROLL);   // 底边调高手柄
    return HEAD_H + 4;
}

// 炸槽计数：双方本局因卡牌效果失去过的指挥点槽（与回合数无关，额外获得的槽不抵消）；有估算时附当前槽数
static void ov_paint_slots(Gdiplus::Graphics& g, OvWin& p, float W, float H, const OvData& d) {
    using namespace ov;
    p.grip = p.sbar = p.thumb = Gdiplus::RectF();
    ov_card_begin(g, p, W, H, L"指挥点槽 · 炸槽", L"");
    for (int k = 0; k < 2; ++k) {
        Gdiplus::RectF r(14, SLOTS_HEAD + 3 + k * SLOTS_LINE, W - 28, SLOTS_LINE);
        text(g, k ? L"对方" : L"我方", r, 10.5f, ui::SUB, true);
        const int lost = d.slots_lost[k];
        std::wstring val = lost > 0 ? L"失去过 " + std::to_wstring(lost) + L" 个指挥点槽" : L"未失去过";
        if (d.slots_cur[k] >= 0) {
            std::wstring cur = L"当前 " + std::to_wstring(d.slots_cur[k]) + L" 槽";
            float cw = text_width(g, cur, 9.5f) + 4;
            text(g, cur, r, 9.5f, ui::SMALL, false, 2);
            r.Width -= cw + 8;
        }
        text(g, val, r, 11.5f, lost > 0 ? ui::ACCENT_TXT : ui::LIGHT_TXT, lost > 0, 2);
    }
}
// 场攻：“友方场攻：X” / “敌方场攻：X”（够斩杀敌方总部时标红）
static void ov_paint_atk(Gdiplus::Graphics& g, int id, OvWin& p, float W, float H, const OvData& d) {
    const int k = id == OVP_ATK_OPP ? 1 : 0;
    ov_counter(g, p, W, H, k ? L"敌方场攻" : L"友方场攻", std::to_wstring(d.atk[k]),
               d.atk_lethal[k] ? TONE_WARN : TONE_NORMAL, d.atk[k] <= 0);
}
// 疲劳：“友方下一次疲劳伤害：X” / “敌方……”（该方牌库已空时强调）
static void ov_paint_fat(Gdiplus::Graphics& g, int id, OvWin& p, float W, float H, const OvData& d) {
    const int k = id == OVP_FAT_OPP ? 1 : 0;
    ov_counter(g, p, W, H, k ? L"敌方下一次疲劳伤害" : L"友方下一次疲劳伤害",
               d.fatigue[k] >= 0 ? std::to_wstring(d.fatigue[k]) : std::wstring(L"—"),
               d.deck_left[k] == 0 ? TONE_ACCENT : TONE_NORMAL, d.fatigue[k] < 0);
}

static void ov_paint_hand(Gdiplus::Graphics& g, OvWin& p, float W, float H, const OvData& d, float k) {
    p.head = Gdiplus::RectF(0, 0, W, H);      // 整条都可拖动（没有拖动的单击 = 点击卡位）
    p.grip = Gdiplus::RectF();                // 高度由内容决定，不可调
    p.clicks.clear();
    if (!d.in_match) {                        // 不在对局：只留一个小状态条，不显示任何牌
        Gdiplus::RectF b(0.5f, 0.5f, W - 1, H - 1);
        fill_round(g, b, b.Height / 2, ov::PANEL);
        stroke_round(g, b, b.Height / 2, ov::EDGE);
        Gdiplus::SolidBrush db(ui::WAIT);
        g.FillEllipse(&db, 12.f, H / 2 - 3, 6.f, 6.f);
        text(g, L"KARDS 记牌器 · 等待对局开始", Gdiplus::RectF(24, 0, W - 30, H), 11.5f, ui::LIGHT_TXT, true);
        ov_min_button(g, p, Gdiplus::RectF(W - H + 4, 4, H - 8, H - 8));
        return;
    }
    using namespace ov;
    Gdiplus::RectF body(0.5f, 0.5f, W - 1, H - 1);
    fill_round(g, body, 14, PANEL);
    stroke_round(g, body, 14, EDGE);
    size_t n = d.hand.size();
    text(g, L"对方手牌", Gdiplus::RectF(HAND_PAD + 4, HAND_PAD + 4, HAND_LBL - 8, 16), 10.5f, ui::SUB, true);
    std::wstring ns = std::to_wstring(n);
    text(g, ns, Gdiplus::RectF(HAND_PAD + 4, HAND_PAD + 22, HAND_LBL - 30, 36), 28, ui::TITLE, true);
    text(g, L"张", Gdiplus::RectF(HAND_PAD + 6 + text_width(g, ns, 28, true), HAND_PAD + 36, 24, 20), 11, ui::SUB);
    text(g, L"拖动可移动", Gdiplus::RectF(HAND_PAD + 4, H - HAND_PAD - 16, HAND_LBL - 8, 14), 9, ui::SMALL);
    ov_min_button(g, p, Gdiplus::RectF(HAND_PAD + HAND_LBL - 27, HAND_PAD + 3, 18, 18));
    {
        Gdiplus::Pen pen(ui::HAIR, 1.0f);
        float lx = HAND_PAD + HAND_LBL - 6.5f;
        g.DrawLine(&pen, lx, HAND_PAD + 4, lx, H - HAND_PAD - 4);
    }
    float x0 = HAND_PAD + HAND_LBL, sw = g_ov_hand_sw;
    if (!n) text(g, L"无手牌", Gdiplus::RectF(x0, HAND_PAD, W - x0 - HAND_PAD, HAND_SH), 11.5f, ui::SMALL, false, 1);
    // 分组：未知卡牌 ×N → 明置的卡牌 → 由 A 衍生的卡牌 ×n
    for (size_t i = 0; i < d.hand_groups.size(); ++i) {
        const HandGroup& hg = d.hand_groups[i];
        Gdiplus::RectF s(x0 + i * (sw + HAND_GAP), HAND_PAD, sw, HAND_SH);
        const bool named = hg.kind == HG_NAMED, derived = hg.kind == HG_DERIVED;
        // 点击：明置的卡 → 本卡；天气牌 → 该系三种可能；其他衍生 → 来源卡（列出可能的卡牌）
        if (named) p.clicks.push_back({s, {hg.name}});
        else if (derived && hg.wx) p.clicks.push_back({s, {"", hg.wx}});
        else if (derived && !hg.src.empty()) p.clicks.push_back({s, {hg.src}});
        // 卡图：明置的卡用本卡；衍生组用（公开的）来源卡；未知卡牌为卡背
        const std::string& art = named ? hg.name : hg.src;
        if (!art.empty() && load_card_art(art)) {   // 没有卡图文件时用卡背样式（占位图标在右侧，不压文字）
            card_tile(g, art, s, 9, k);
            Gdiplus::GraphicsPath path; round_rect_path(path, s, 9);
            Gdiplus::LinearGradientBrush shade(Gdiplus::RectF(s.X - 1, s.Y, s.Width + 2, s.Height),
                                               with_alpha(SHADE, named ? 0xF0 : 0xF6),
                                               with_alpha(SHADE, named ? 0x40 : 0xA0),
                                               Gdiplus::LinearGradientModeHorizontal);
            g.FillPath(&shade, &path);       // 左侧压暗保证文字可读，右侧露出卡图
        } else {
            fill_round_grad(g, s, 9, ui::TILE2, SLOT);
            if (hg.kind == HG_UNKNOWN)          // 卡背图标只给未知卡牌（衍生组标题会换行，不压图标）
                doc_icon(g, s.X + s.Width - 24, s.Y + s.Height / 2, 24, with_alpha(ui::TILE_ICON, 0xA0), 1.5f);
        }
        stroke_round(g, s, 9, named ? with_alpha(ui::ACCENT, 0xA0) : derived ? with_alpha(ui::ACCENT, 0x55) : SLOT_EDGE);
        if (named) fill_round_grad(g, Gdiplus::RectF(s.X + 3, s.Y + 14, 3, s.Height - 28), 1.5f, ui::ACCENT2, ui::ACCENT);
        // 右上：明置卡的费用（当前花费；被效果改过时为绿色）
        float cost_w = 0;
        const CardDetail* cd = named ? detail_of(hg.name) : nullptr;
        if (named && ((cd && cd->cost >= 0) || hg.cost >= 0)) {
            const int cost = hg.cost >= 0 ? hg.cost : cd->cost;
            Gdiplus::RectF cc(s.X + s.Width - 25, s.Y + 7, 19, 18);
            fill_round(g, cc, 5, hg.cost >= 0 && cd && cd->cost >= 0 && hg.cost != cd->cost ? ui::OK : ui::ACCENT);
            text(g, std::to_wstring(cost), cc, 10.5f, ui::WHITE, true, 1);
            cost_w = 24;
        }
        // 标题
        if (hg.kind == HG_UNKNOWN) {
            text(g, L"未知卡牌", Gdiplus::RectF(s.X + 11, s.Y + 6, s.Width - 17, 22), 13, ui::LIGHT_TXT, true);
            text(g, L"×" + std::to_wstring(hg.n), Gdiplus::RectF(s.X + 11, s.Y + 26, s.Width - 40, 30), 22, ui::TITLE, true);
        } else if (named) {
            text(g, card_label(hg.name, 0), Gdiplus::RectF(s.X + 11, s.Y + 6, s.Width - 17 - cost_w, 22), 13, ui::TITLE, true);
            // 明牌单位优先显示卡面攻防（被打捞压为 1/1 或受增益变化时为绿色）；第三行显示可能改费或衍生来源
            std::wstring st;
            bool st_changed = false;
            if (hg.atk >= 0 && hg.def > 0) {
                st = L"攻 " + std::to_wstring(hg.atk) + L" / 防 " + std::to_wstring(hg.def);
                st_changed = cd && cd->atk >= 0 && cd->def >= 0 && (hg.atk != cd->atk || hg.def != cd->def);
            }
            const std::wstring gen_by = hg.gen && !hg.src.empty()
                                      ? L"由 " + card_label(hg.src, 0) + (hg.conv ? L" 转换" : L" 衍生") : L"";
            if (!st.empty())
                text(g, st, Gdiplus::RectF(s.X + 11, s.Y + 29, s.Width - 17, 18), 10, st_changed ? ui::OK : ui::BODY);
            else if (!gen_by.empty())
                text(g, gen_by, Gdiplus::RectF(s.X + 11, s.Y + 29, s.Width - 17, 18), 10, ui::BODY);
            const std::wstring line3 = !hg.maybe_cost.empty() ? maybe_cost_text(hg.maybe_cost) : (!st.empty() ? gen_by : L"");
            if (!line3.empty())
                text(g, line3, Gdiplus::RectF(s.X + 11, s.Y + 45, s.Width - 17, 14), 9, ui::SMALL, false, 0, true);
        } else if (hg.wx) {                     // 天气牌：系别公开，给出该系三种可能
            text(g, std::wstring(WX_NAMES[hg.wx]) + L"天气牌", Gdiplus::RectF(s.X + 11, s.Y + 6, s.Width - 17, 20), 12.5f,
                 ui::TITLE, true);
            text(g, weather_options_label(hg.wx, false), Gdiplus::RectF(s.X + 11, s.Y + 26, s.Width - 17, 20), 10,
                 ui::BODY, false, 0, true);
        } else {
            std::wstring t = hg.src.empty() ? L"局内衍生的卡牌（来源未知）" : (L"由 " + card_label(hg.src, 0) + (hg.conv ? L" 转换的卡牌" : L" 衍生的卡牌"));
            text(g, t, Gdiplus::RectF(s.X + 11, s.Y + 6, s.Width - 17, 40), 12, ui::LIGHT_TXT, true, 0, true);
        }
        // 底部：依据标签 + 数量
        const CardGen* gn = hg.src.empty() ? nullptr : gen_any(hg.src);
        std::wstring lbl;
        if (hg.kind == HG_UNKNOWN) lbl = L"套牌";
        else if (hg.gen) {
            lbl = hg.turn > 0 ? L"第 " + std::to_wstring(turn_round(hg.turn)) + L" 回合衍生" : L"衍生";
            if (derived && (hg.wx || (gn && gn->kind == GEN_FORECAST))) lbl += L" · 预报";
        } else lbl = hg.why >= 0 && hg.why < 4 ? WHY_LBL[hg.why] : L"已知";
        float tw = text_width(g, lbl, 9.5f, true) + 10;
        tag(g, lbl, s.X + 11 + tw, s.Y + s.Height - 15, named || derived, 9.5f);
        if (hg.kind != HG_UNKNOWN && hg.n > 1) count_chip(g, hg.n, s.X + s.Width - 6, s.Y + s.Height - 15);
    }
    // 底部：对方手牌受到的改费（每条一行，左侧小圆点）
    for (size_t i = 0; i < d.hand_notes.size(); ++i) {
        const float y = HAND_PAD + HAND_SH + 2 + i * HAND_NOTE_H;
        Gdiplus::SolidBrush dot(ui::ACCENT);
        g.FillEllipse(&dot, x0 + 2, y + HAND_NOTE_H / 2 - 2.5f, 5.f, 5.f);
        text(g, d.hand_notes[i], Gdiplus::RectF(x0 + 12, y, W - x0 - HAND_PAD - 12, HAND_NOTE_H), 10.5f, ui::BODY);
    }
}

static void ov_paint_side(Gdiplus::Graphics& g, int id, OvWin& p, float W, float H, const OvData& d, float k) {
    using namespace ov;
    const bool left = id == OVP_MY;
    const std::wstring title = left ? L"我方牌库" : L"对方牌库";
    const int total = left ? d.my_total : d.opp_total;
    const auto& rows = left ? d.my_rows : d.opp_rows;
    float cy = ov_list_begin(g, p, W, H, title, std::to_wstring(total) + L" 张");
    {   // 局内计数块
        const auto& cs = left ? d.my_counts : d.opp_counts;
        if (!cs.empty()) {
            Gdiplus::RectF b(10, cy, W - 20, ov_counts_h(cs) - CNT_GAP);
            fill_round(g, b, 10, ROWBG);
            stroke_round(g, b, 10, ui::HAIR);
            float ly = b.Y + CNT_PAD;
            for (const auto& c : cs) {
                Gdiplus::RectF lr(b.X + 10, ly, b.Width - 20, CNT_LINE);
                text(g, c.label, lr, 10.5f, ui::SUB, true);
                Gdiplus::Color vc = c.warn ? ui::ERR : c.strong ? ui::ACCENT_TXT : ui::LIGHT_TXT;
                text(g, c.value, lr, 12, vc, true, 2);
                if (!c.note.empty()) {
                    float vw = text_width(g, c.value, 12, true) + 8, lw = text_width(g, c.label, 10.5f, true) + 8;
                    text(g, c.note, Gdiplus::RectF(lr.X + lw, ly, lr.Width - lw - vw, CNT_LINE), 9.5f,
                         c.warn ? with_alpha(ui::ERR, 0xC0) : ui::SMALL, false, 2);
                }
                ly += CNT_LINE;
            }
            cy += ov_counts_h(cs);
        }
    }
    if (!left) {                              // 对方：未知 / 已知两格
        float cw = W - 20, tw = (cw - 8) / 2;
        const wchar_t* lbl[2] = {L"未知卡牌", L"已知卡牌"};
        for (int i = 0; i < 2; ++i) {
            Gdiplus::RectF b(10 + i * (tw + 8), cy, tw, 52);
            fill_round_grad(g, b, 10, i ? ui::ACCENT_SOFT : ui::MUTED_BG, ROWBG);
            stroke_round(g, b, 10, ui::HAIR);
            text(g, lbl[i], Gdiplus::RectF(b.X + 10, b.Y + 5, b.Width - 16, 16), 10, ui::SUB, true);
            text(g, std::to_wstring(d.opp_stats[i]), Gdiplus::RectF(b.X + 10, b.Y + 20, b.Width - 16, 30), 21,
                 i ? ui::ACCENT_TXT : ui::TITLE, true);
        }
        cy += STATS_H;
    }
    // 列表（可滚动）
    Gdiplus::RectF view(8, cy, W - 16, std::max(0.f, H - cy - GRIP_H - 2));
    p.view = view.Height;
    p.content = ov_rows_h(rows);
    p.scroll = std::max(0.f, std::min(p.scroll, std::max(0.f, p.content - p.view)));
    Gdiplus::Region saved; g.GetClip(&saved);
    g.SetClip(view, Gdiplus::CombineModeIntersect);
    float y = view.Y - p.scroll;
    bool scrollable = p.content > p.view + 0.5f;
    float rw = view.Width - (scrollable ? 8 : 0);
    for (const auto& r : rows) {
        float h = r.height();
        if (y + h > view.Y && y < view.Y + view.Height) {
            ov_row(g, r, view.X, y, rw, k);
            const std::string& c = r.click.empty() ? r.card : r.click;
            Gdiplus::RectF hit;
            if (r.kind == OvRow::CARD && !c.empty() &&
                Gdiplus::RectF::Intersect(hit, Gdiplus::RectF(view.X, y, rw, h - ROW_GAP), view))
                p.clicks.push_back({hit, {c}});
        }
        y += h;
    }
    g.SetClip(&saved, Gdiplus::CombineModeReplace);
    ov_scrollbar(g, p, view, W);
}

// ---- 卡牌详情窗：描述 + 数值；来源卡列出衍生 / 开发的可能卡牌（点开可继续看，“‹”返回上一张）。
// 天气牌（wx）列出该系三种可能。measure = true 时只量内容高度（不贴卡图），结果写 g_ov_det_content。
static void ov_paint_detail(Gdiplus::Graphics& g, OvWin& p, float W, float H, float k, bool measure) {
    using namespace ov;
    p.head = Gdiplus::RectF();
    p.grip = Gdiplus::RectF();
    p.clicks.clear();
    if (g_ov_detail.empty()) return;
    const OvItem it = g_ov_detail.back();
    const CardDetail* d = it.card.empty() ? nullptr : detail_of(it.card);
    const CardGen* gn = it.card.empty() ? nullptr : gen_any(it.card);
    Gdiplus::RectF body(0.5f, 0.5f, W - 1, H - 1);
    if (!measure) {
        fill_round(g, body, 14, PANEL);
        stroke_round(g, body, 14, with_alpha(ui::ACCENT, 0x60));
    }
    // 头部：卡图 + 卡名 + 类型·国家·稀有度 + 数值；右上关闭 / 返回
    Gdiplus::RectF art(12, 12, 46, 46);
    if (!measure) {
        if (it.card.empty()) {
            fill_round_grad(g, art, 9, ui::TILE2, ui::TILE);
            doc_icon(g, art.X + art.Width / 2, art.Y + art.Height / 2, 20, ui::TILE_ICON, 1.5f);
        } else card_tile(g, it.card, art, 9, k);
    }
    float tx = art.X + art.Width + 10, bx = W - 12;
    Gdiplus::RectF bc(bx - 26, 12, 26, 26);
    p.clicks.push_back({bc, {}, OVB_CLOSE});
    if (g_ov_detail.size() > 1) p.clicks.push_back({Gdiplus::RectF(bc.X - 32, 12, 26, 26), {}, OVB_BACK});
    const float bmin = (g_ov_detail.size() > 1 ? bc.X - 64 : bc.X - 32);
    p.clicks.push_back({Gdiplus::RectF(bmin, 12, 26, 26), {}, OVB_MIN});
    const float tw = bmin - tx - 6;
    std::wstring title = !it.card.empty() ? card_label(it.card, 0) : std::wstring(WX_NAMES[it.wx]) + L"天气牌";
    std::wstring meta;
    if (d) for (const char* s : {d->type, d->nation, d->rarity})
        if (s && s[0]) meta += (meta.empty() ? L"" : L" · ") + widen(s);
    if (it.card.empty()) meta = L"预报 · 系别已公开";
    if (!measure) {
        for (const auto& c : p.clicks) {
            if (c.btn == OVB_NONE) continue;
            fill_round(g, c.rc, 13, ui::SURFACE);
            stroke_round(g, c.rc, 13, ui::CARD_EDGE);
            Gdiplus::Pen pen(ui::LIGHT_TXT, 1.5f);
            pen.SetStartCap(Gdiplus::LineCapRound); pen.SetEndCap(Gdiplus::LineCapRound);
            float mx = c.rc.X + 13, my = c.rc.Y + 13;
            if (c.btn == OVB_CLOSE) {
                g.DrawLine(&pen, mx - 4, my - 4, mx + 4, my + 4); g.DrawLine(&pen, mx - 4, my + 4, mx + 4, my - 4);
            } else if (c.btn == OVB_MIN) {
                g.DrawLine(&pen, mx - 4, my, mx + 4, my);
            } else {
                g.DrawLine(&pen, mx + 2, my - 5, mx - 3, my); g.DrawLine(&pen, mx - 3, my, mx + 2, my + 5);
            }
        }
        text(g, title, Gdiplus::RectF(tx, 10, tw, 24), 14.5f, ui::TITLE, true);
        text(g, meta, Gdiplus::RectF(tx, 33, W - tx - 12, 16), 10, ui::SUB);
        float px = tx;
        auto stat = [&](const std::wstring& key, int v) {
            std::wstring s = key + L" " + std::to_wstring(v);
            float w = text_width(g, s, 10, true) + 10;
            Gdiplus::RectF r(px, 50, w, 16);
            fill_round(g, r, 8, ui::ACCENT_SOFT);
            text(g, s, r, 10, ui::ACCENT_TXT, true, 1);
            px += w + 4;
        };
        if (d && d->cost >= 0) stat(L"花费", d->cost);
        if (d && d->op >= 0) stat(L"行动", d->op);
        if (d && d->atk >= 0 && d->def >= 0) { stat(L"攻", d->atk); stat(L"防", d->def); }
        hline(g, 12, W - 12, DET_HEAD - 3.5f, ui::HAIR);
    }
    // 内容（可滚动）
    Gdiplus::RectF view(10, DET_HEAD, W - 20, std::max(0.f, H - DET_HEAD - 8));
    Gdiplus::Region saved;
    if (!measure) { g.GetClip(&saved); g.SetClip(view, Gdiplus::CombineModeIntersect); }
    const bool scrollable = !measure && p.content > p.view + 0.5f;
    const float cw = view.Width - (scrollable ? 8 : 0);
    float y = view.Y - (measure ? 0 : p.scroll);
    auto section = [&](const std::wstring& t, const std::wstring& right) {
        OvRow r = ov_section(t, right);
        if (!measure) ov_row(g, r, view.X, y, cw, k);
        y += SEC_H;
    };
    auto para = [&](const std::wstring& s, float px, Gdiplus::Color c) {
        float h = text_height(g, s, cw - 8, px) + 2;
        if (!measure) text(g, s, Gdiplus::RectF(view.X + 4, y, cw - 8, h), px, c, false, 0, true);
        y += h + 6;
    };
    std::vector<std::string> cands;
    size_t first_reserve = 0;
    std::wstring cand_title;
    if (it.card.empty()) {
        section(L"说明", L"");
        para(L"对方预报时选择了" + std::wstring(WX_NAMES[it.wx]) + L"系天气，下个回合开始时从该系三张中选一张入手（具体哪张不公开）。",
             11.5f, ui::NAME);
        cands = weather_options(it.wx);
        first_reserve = cands.size();
        cand_title = L"可能的卡牌";
    } else {
        section(L"卡牌描述", L"");
        para(d && d->text[0] ? widen(d->text) : L"暂无描述数据", 12, ui::NAME);
        if (gn) {
            // 多段开发：分段按钮切换，只列所选一段的候选
            const auto stages = gen_stages(gn);
            const int si = stages.size() > 1 ? std::max(0, std::min(g_ov_det_stage, (int)stages.size() - 1)) : -1;
            cands = si >= 0 ? stages[si].cands : gen_cands(gn);
            const size_t extra = si >= 0 ? stages[si].reserve_extra : gen_reserve_extra(gn);
            first_reserve = cands.size() - std::min(cands.size(), extra);   // rcands 追加在末尾
            cand_title = gn->kind == GEN_FORECAST ? L"预报 · 可能的天气" : gn->kind == GEN_FIXED ? L"衍生 · 卡面指定"
                       : L"开发 / 随机 · 可能的卡牌";
            y += 2;
            section(cand_title, cands.empty() ? L"" : std::to_wstring(cands.size()) + L" 种");
            if (si < 0) para(widen(gn->label) + (gn->deck ? L"（进入卡组）" : L"（加入手牌）"), 10.5f, ui::BODY);
            else {
                para(L"分 " + std::to_wstring(stages.size()) + L" 段开发，选择要查看的一段：", 10.5f, ui::BODY);
                float stage_x = view.X + 4;
                const float BH = 24;
                for (size_t i = 0; i < stages.size() && OVB_STAGE0 + (int)i < OVB_STAGE_END; ++i) {
                    std::wstring t = L"第 " + std::to_wstring(i + 1) + L" 段";
                    if (!stages[i].cands.empty()) t += L" · " + std::to_wstring(stages[i].cands.size()) + L" 种";
                    float w = text_width(g, t, 10.5f, true) + 20;
                    Gdiplus::RectF r(stage_x, y, w, BH);
                    if (!measure) {
                        const bool on = (int)i == si;
                        if (on) fill_round_grad(g, r, BH / 2, ui::ACCENT2, ui::ACCENT, true);
                        else { fill_round(g, r, BH / 2, ui::SURFACE); stroke_round(g, r, BH / 2, ui::CARD_EDGE); }
                        text(g, t, r, 10.5f, on ? ui::WHITE : ui::LIGHT_TXT, true, 1);
                        Gdiplus::RectF hit;
                        if (Gdiplus::RectF::Intersect(hit, r, view)) p.clicks.push_back({hit, {}, OVB_STAGE0 + (int)i});
                    }
                    stage_x += w + 6;
                }
                y += BH + 6;
                para(widen(stages[si].label) + (gn->deck ? L"（进入卡组）" : L"（加入手牌）"), 10.5f, ui::NAME);
                if (stages[si].cands.empty()) para(L"候选取决于对局中的卡组，无法列出", 10, ui::SUB);
            }
            if (extra)
                para(L"预备模式：含 " + std::to_wstring(extra) + L" 张预备卡牌", 10, ui::SUB);
            cand_title.clear();
        }
    }
    if (!cand_title.empty()) section(cand_title, std::to_wstring(cands.size()) + L" 种");
    for (size_t ci = 0; ci < cands.size(); ++ci) {
        const std::string& c = cands[ci];
        OvRow r;
        r.card = c;
        r.name = card_label(c, 0);
        const CardDetail* cd = detail_of(c);
        r.sub = (ci >= first_reserve ? L"预备 · " : L"") + (cd ? first_line(cd->text) : L"");
        float h = r.height();
        if (!measure && y + h > view.Y && y < view.Y + view.Height) {
            ov_row(g, r, view.X, y, cw, k);
            Gdiplus::RectF hit;
            if (Gdiplus::RectF::Intersect(hit, Gdiplus::RectF(view.X, y, cw, h - ROW_GAP), view)) p.clicks.push_back({hit, {c}});
        }
        y += h;
    }
    const float content = y - (view.Y - (measure ? 0 : p.scroll)) + 4;
    if (measure) { g_ov_det_content = content; return; }
    g.SetClip(&saved, Gdiplus::CombineModeReplace);
    p.view = view.Height;
    p.content = content;
    p.scroll = std::max(0.f, std::min(p.scroll, std::max(0.f, p.content - p.view)));
    ov_scrollbar(g, p, view, W);
}
// 打开 / 切换详情后重新量内容高度（与数据无关，只在详情栈变化时量）
static void ov_detail_measure() {
    static Gdiplus::Bitmap* bmp = new Gdiplus::Bitmap(4, 4, PixelFormat32bppPARGB);
    Gdiplus::Graphics mg(bmp);
    mg.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    OvWin tmp;
    ov_paint_detail(mg, tmp, ov::DET_W, 100000, 1, true);
    OvWin& p = g_ov[OVP_DETAIL];
    p.scroll = 0;
    p.content = g_ov_det_content;
}

// ---- 起义窗：本局双方被消灭的波兰单位数（= 现在打出起义的伤害）
static void ov_paint_uprising(Gdiplus::Graphics& g, OvWin& p, float W, float H, const OvData& d) {
    using namespace ov;
    p.grip = p.sbar = p.thumb = Gdiplus::RectF();
    ov_card_begin(g, p, W, H, L"起义 · 被消灭的波兰单位", L"");
    const float y = UP_HEAD + 4, h = UP_BODY - 8;
    const std::wstring n = std::to_wstring(d.up.total);
    text(g, n, Gdiplus::RectF(10, y, 56, h), 22, d.up.total ? ui::ACCENT_TXT : ui::LIGHT_TXT, true, 1);
    text(g, L"我方 " + std::to_wstring(d.up.side[0]) + L" · 对方 " + std::to_wstring(d.up.side[1]),
         Gdiplus::RectF(70, y + 1, W - 80, h / 2), 10.5f, ui::NAME);
    text(g, L"现在打出起义：对所有单位造成 " + n + L" 点伤害", Gdiplus::RectF(70, y + h / 2, W - 80, h / 2), 10, ui::SMALL);
}
// ---- 七十三联队窗（s：0 我方 1 对方）：窗口内被消灭的友方单位及其亡计。每条亡计标出来源：卡面自带，或由哪张牌授予。
// measure = true 时只量内容高度，写 g_ov_d73_content[s]
static void ov_paint_d73(Gdiplus::Graphics& g, OvWin& p, float W, float H, const OvData& d, int s, float k, bool measure) {
    using namespace ov;
    const DrSummary& S = d.dr[s];
    if (!measure) {
        p.grip = Gdiplus::RectF();
        ov_card_begin(g, p, W, H, s ? L"七十三联队 · 对方若打出" : L"七十三联队 · 我方打出",
                      L"第 " + std::to_wstring(turn_round(S.from_turn)) + L" 回合起");
    }
    Gdiplus::RectF view(8, D73_HEAD + 4, W - 16, std::max(0.f, H - D73_HEAD - 10));
    Gdiplus::Region saved;
    if (!measure) { g.GetClip(&saved); g.SetClip(view, Gdiplus::CombineModeIntersect); }
    const bool scrollable = !measure && p.content > p.view + 0.5f;
    const float cw = view.Width - (scrollable ? 8 : 0);
    const float y0 = view.Y - (measure ? 0 : p.scroll);
    float y = y0;
    auto para = [&](const std::wstring& t, float px, Gdiplus::Color c, float indent = 0) {
        const float w = cw - 8 - indent;
        const float h = text_height(g, t, w, px) + 2;
        if (!measure) text(g, t, Gdiplus::RectF(view.X + 4 + indent, y, w, h), px, c, false, 0, true);
        y += h + 2;
    };
    for (const auto& e : S.rows) {
        OvRow r;
        r.badge = L"T" + std::to_wstring(turn_round(e.turn));
        r.card = e.name;
        r.name = card_label(e.name, e.id);
        r.right = std::to_wstring(e.lines.size()) + L" 条";
        if (e.extra) r.sub = L"亡计额外触发 " + std::to_wstring(e.extra) + L" 次（义重如山）";
        const float rh = r.height();
        if (!measure && y + rh > view.Y && y < view.Y + view.Height) {
            ov_row(g, r, view.X, y, cw, k);
            Gdiplus::RectF hit;
            if (Gdiplus::RectF::Intersect(hit, Gdiplus::RectF(view.X, y, cw, rh - ROW_GAP), view)) p.clicks.push_back({hit, {e.name}});
        }
        y += rh;
        for (const auto& ln : e.lines)
            para(L"亡计：" + ln.text + (ln.src.empty() ? L"" : L"（来自 " + card_label(ln.src, 0) + L"）"), 10,
                 ln.src.empty() ? ui::NAME : ui::ACCENT_TXT, 8);
        y += 4;
    }
    if (S.rows.empty())
        para(S.dead ? L"这段时间被消灭的 " + std::to_wstring(S.dead) + L" 个友方单位都没有亡计" : L"这段时间没有友方单位被消灭",
             10.5f, ui::SMALL);
    else para(L"共触发 " + std::to_wstring(S.triggers) + L" 次亡计", 11, ui::HEAD);
    if (S.doubled) para(L"步兵第百十四联队在场：友方亡计触发两次", 10, ui::ACCENT_TXT);
    if (S.matsumoto) para(L"松本联队 ×" + std::to_wstring(S.matsumoto) + L"：每次亡计触发对敌方总部造成 1 点伤害", 10, ui::ACCENT_TXT);
    if (S.oita) para(L"大分联队 ×" + std::to_wstring(S.oita) + L"：每次亡计触发获得 +1+1", 10, ui::ACCENT_TXT);
    if (!S.unresolved.empty()) {
        std::wstring srcs;
        for (const auto& u : S.unresolved) srcs += (srcs.empty() ? L"" : L"、") + card_label(u, 0);
        para(L"未识别目标的授予：" + srcs + L"（不知道给了哪个单位）", 10, ui::SMALL);
    }
    if (S.pre_attach) para(L"接入前被消灭的 " + std::to_wstring(S.pre_attach) + L" 个友方单位回合未知，未计入", 10, ui::SMALL);
    const float content = y - y0 + 4;
    if (measure) { g_ov_d73_content[s] = content; return; }
    g.SetClip(&saved, Gdiplus::CombineModeReplace);
    p.view = view.Height;
    p.content = content;
    p.scroll = std::max(0.f, std::min(p.scroll, std::max(0.f, p.content - p.view)));
    ov_scrollbar(g, p, view, W);
}
// 采集后重新量两个七十三联队窗的内容高度（布局按它定窗高）
static void ov_d73_measure() {
    static Gdiplus::Bitmap* bmp = new Gdiplus::Bitmap(4, 4, PixelFormat32bppPARGB);
    Gdiplus::Graphics mg(bmp);
    mg.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    for (int s = 0; s < 2; ++s) {
        OvWin tmp;
        ov_paint_d73(mg, tmp, ov::D73_W, 100000, g_ov_data, s, 1, true);
    }
}

// ---- 上一个阵亡窗（s：0 我方 1 对方）：上一个被消灭的友方单位；上一个陆军不是同一个时另起一行
static std::vector<OvRow> ov_last_rows(const LastDeadInfo& L) {
    std::vector<OvRow> rows;
    if (L.id < 0) { rows.push_back(ov_note(L"本局还没有友方单位被消灭")); return rows; }
    auto row = [](int32_t id, const std::string& name, int turn, const std::wstring& sub) {
        OvRow r;
        r.badge = turn >= 0 ? L"T" + std::to_wstring(turn_round(turn)) : L"T?";
        r.card = name;
        r.name = name.empty() ? L"未知单位" : card_label(name, id);
        r.sub = sub;
        return r;
    };
    const bool same = L.gid == L.id;
    OvRow a = row(L.id, L.name, L.turn, same ? L"上一个单位 · 也是上一个陆军" : L.name.empty() ? L"上一个单位" : L"上一个单位（空军）");
    a.right = L"单位"; a.strong = true;
    rows.push_back(a);
    if (L.gid >= 0 && !same) {
        OvRow b = row(L.gid, L.gname, L.gturn, L.ground_unsure ? L"上一个陆军 · 之后有卡名未知的单位" : L"上一个陆军");
        b.right = L"陆军";
        rows.push_back(b);
    } else if (L.gid < 0) rows.push_back(ov_note(L"还没有友方陆军被消灭"));
    return rows;
}
static float ov_last_h(const LastDeadInfo& L) { return ov::LAST_HEAD + 6 + ov_rows_h(ov_last_rows(L)) + 4; }
static void ov_paint_last(Gdiplus::Graphics& g, OvWin& p, float W, float H, const OvData& d, int s, float k) {
    using namespace ov;
    const LastDeadInfo& L = d.last[s];
    p.grip = p.sbar = p.thumb = Gdiplus::RectF();
    ov_card_begin(g, p, W, H, s ? L"上一个阵亡 · 对方" : L"上一个阵亡 · 我方",
                  L.count ? L"共 " + std::to_wstring(L.count) + L" 个" : L"");
    float y = LAST_HEAD + 6;
    for (const auto& r : ov_last_rows(L)) {
        ov_row(g, r, 8, y, W - 16, k);
        if (r.kind == OvRow::CARD && !r.card.empty()) p.clicks.push_back({Gdiplus::RectF(8, y, W - 16, r.height() - ROW_GAP), {r.card}});
        y += r.height();
    }
}

// ---- 隐蔽窗（B-061）：对方场上隐蔽中的单位（背面朝上，不显示卡名），每个一行：所在阵线第几个、已隐蔽几个回合
static std::vector<OvRow> ov_covert_rows(const CovertInfo& C) {
    std::vector<OvRow> rows;
    for (const auto& u : C.units) {
        OvRow r;
        r.badge = L"隐";
        r.badge_c = ui::ACCENT_TXT;
        r.name = L"隐蔽了 " + std::wstring(u.at_least ? L"至少 " : L"") + std::to_wstring(u.turns) + L" 个回合";
        r.sub = std::wstring(u.loc == LOC_FRONT ? L"前线" : L"支援阵线") + L"第 " + std::to_wstring(u.pos) + L" 个"
              + (u.of > 1 ? L"（共 " + std::to_wstring(u.of) + L"）" : L"")
              + (u.since >= 0 ? L" · T" + std::to_wstring(turn_round(u.since)) + L" 部署" : L" · 记录前已部署");
        rows.push_back(r);
    }
    if (!C.supported) rows.push_back(ov_note(L"读不到隐蔽状态，本窗暂不可用"));
    return rows;
}
static float ov_covert_h(const CovertInfo& C) { return ov::COV_HEAD + 6 + ov_rows_h(ov_covert_rows(C)) + 4; }
static void ov_paint_covert(Gdiplus::Graphics& g, OvWin& p, float W, float H, const OvData& d, float k) {
    using namespace ov;
    p.grip = p.sbar = p.thumb = Gdiplus::RectF();
    ov_card_begin(g, p, W, H, L"隐蔽 · 对方", std::to_wstring(d.covert.units.size()) + L" 个单位");
    float y = COV_HEAD + 6;
    for (const auto& r : ov_covert_rows(d.covert)) { ov_row(g, r, 8, y, W - 16, k); y += r.height(); }
}

// ---- 对手卡组窗（B-089）：赛前导入的对手卡组里，本局还没用过的牌，每个一行（费用、卡名、张数）；
// 全部用过时只剩一行说明。列表可滚动，拖底边调高（同反制提示，高度存 fh）；只在指定了当前对手且在对局中时显示
static std::wstring ov_oppdeck_right(const OppImportInfo& o) {
    return o.left <= 0 ? L"都已用过" : L"还没用 " + std::to_wstring(o.left) + L" 张";
}
static std::vector<OvRow> ov_oppdeck_rows(const OppImportInfo& o) {
    std::vector<OvRow> rows;
    if (!o.active) return rows;
    rows.push_back(ov_section(o.deck_name + L" · 还没用过", ov_oppdeck_right(o)));
    for (const auto& x : o.rows) {
        OvRow r;
        r.card = x.name;
        r.name = card_label(x.name, 0);
        r.right = std::to_wstring(x.left) + L" 张";
        rows.push_back(r);
    }
    if (o.rows.empty()) rows.push_back(ov_note(L"导入的牌都已用过"));
    rows.push_back(ov_note(L"已用 " + std::to_wstring(o.seen) + L" / " + std::to_wstring(o.total) + L" 张"));
    return rows;
}
static float ov_oppdeck_h(const OvData& d) { return ov::HEAD_H + 4 + ov_rows_h(d.od_rows) + ov::GRIP_H + 2; }
static void ov_paint_oppdeck(Gdiplus::Graphics& g, OvWin& p, float W, float H, const OvData& d, float k) {
    using namespace ov;
    const float cy = ov_list_begin(g, p, W, H, L"对手卡组", ov_oppdeck_right(d.od));
    Gdiplus::RectF view(8, cy, W - 16, std::max(0.f, H - cy - GRIP_H - 2));
    p.view = view.Height;
    p.content = ov_rows_h(d.od_rows);
    p.scroll = std::max(0.f, std::min(p.scroll, std::max(0.f, p.content - p.view)));
    Gdiplus::Region saved; g.GetClip(&saved);
    g.SetClip(view, Gdiplus::CombineModeIntersect);
    float y = view.Y - p.scroll;
    const float rw = view.Width - (p.content > p.view + 0.5f ? 8 : 0);
    for (const auto& r : d.od_rows) {
        const float h = r.height();
        if (y + h > view.Y && y < view.Y + view.Height) {
            ov_row(g, r, view.X, y, rw, k);
            Gdiplus::RectF hit;
            if (r.kind == OvRow::CARD && !r.card.empty()
                && Gdiplus::RectF::Intersect(hit, Gdiplus::RectF(view.X, y, rw, h - ROW_GAP), view))
                p.clicks.push_back({hit, {r.card}});
        }
        y += h;
    }
    g.SetClip(&saved, Gdiplus::CombineModeReplace);
    ov_scrollbar(g, p, view, W);
}

// ---- 乌拉尔类卡牌窗：我方场上每个单位被指向时会随机变成的单位（候选点开看详情）。
// measure = true 时只量内容高度，写 g_ov_upg_content
static void ov_paint_upgrade(Gdiplus::Graphics& g, OvWin& p, float W, float H, const OvData& d, float k, bool measure) {
    using namespace ov;
    const UpgradeInfo& U = d.upg;
    if (!measure) {
        p.grip = Gdiplus::RectF();
        ov_card_begin(g, p, W, H, upgrade_title(U), L"随机候选");
    }
    Gdiplus::RectF view(8, UPG_HEAD + 4, W - 16, std::max(0.f, H - UPG_HEAD - 10));
    Gdiplus::Region saved;
    if (!measure) { g.GetClip(&saved); g.SetClip(view, Gdiplus::CombineModeIntersect); }
    const bool scrollable = !measure && p.content > p.view + 0.5f;
    const float cw = view.Width - (scrollable ? 8 : 0);
    const float y0 = view.Y - (measure ? 0 : p.scroll);
    float y = y0;
    auto visible = [&](float top, float h) { return !measure && top + h > view.Y && top < view.Y + view.Height; };
    auto add_row = [&](const OvRow& r) {
        const float rh = r.height();
        if (visible(y, rh)) {
            ov_row(g, r, view.X, y, cw, k);
            Gdiplus::RectF hit;
            if (r.kind == OvRow::CARD && !r.card.empty()
                && Gdiplus::RectF::Intersect(hit, Gdiplus::RectF(view.X, y, cw, rh - ROW_GAP), view))
                p.clicks.push_back({hit, {r.card}});
        }
        y += rh;
    };
    for (const auto& S : U.secs) {
        // 段标题：（多张时带卡名）目标类型 → 花费 +N / 同花费 + 国家 + 结果类型，如“坦克 → 花费 +3 同国坦克”
        const std::wstring rule = std::wstring(unit_type_zh(S.target_type)) + L" → "
            + (S.delta ? L"花费 +" + std::to_wstring(S.delta) + L" " : std::wstring(L"同花费"))
            + (S.faction < 0 ? std::wstring(L"同国") : widen(faction_zh(S.faction))) + unit_type_zh(S.result_type);
        add_row(ov_section((U.secs.size() > 1 ? card_label(S.src, 0) + L" · " : std::wstring()) + rule,
                           std::to_wstring(S.targets.size()) + L" 个目标"));
        if (S.targets.empty()) { add_row(ov_note(std::wstring(L"我方场上没有") + unit_type_zh(S.target_type))); continue; }
        for (const auto& t : S.targets) {
            OvRow r;
            r.cost = t.cost;                                           // 卡图角标显示结算花费（自身加过费时为绿色）
            r.card = t.name;
            r.name = card_label(t.name, t.id);
            r.right = t.front ? L"前线" : L"支援";
            const std::wstring what = std::to_wstring(t.cost + S.delta) + L" 费" + t.nation + unit_type_zh(S.result_type);
            if (t.cost < 0) r.sub = L"不在单位卡池里，无法预测";
            else if (t.cands.empty()) { r.sub = L"本单位衍生池不合法"; r.strong = true; }
            else r.sub = (t.extra ? L"自身加费 +" + std::to_wstring(t.extra) + (t.cost_unsure ? L"（可能偏少）" : L"") + L" " : L"")
                       + L"→ " + what + L" · " + std::to_wstring(t.cands.size()) + L" 选 1";
            add_row(r);
            // 候选卡名小标签（流式换行）
            float x = view.X + 8;
            const float right = view.X + cw - 4;
            bool any = false;
            for (const auto& c : t.cands) {
                const std::wstring lbl = card_label(c, 0);
                const float w = std::min(right - (view.X + 8), text_width(g, lbl, 10) + 14);
                if (any && x + w > right) { x = view.X + 8; y += CHIP_H + CHIP_GAP; }
                Gdiplus::RectF rc(x, y, w, CHIP_H);
                if (visible(y, CHIP_H)) {
                    fill_round(g, rc, CHIP_H / 2, ROWBG);
                    stroke_round(g, rc, CHIP_H / 2, SLOT_EDGE);
                    text(g, lbl, Gdiplus::RectF(rc.X + 7, rc.Y, rc.Width - 10, rc.Height), 10, ui::NAME);
                    Gdiplus::RectF hit;
                    if (Gdiplus::RectF::Intersect(hit, rc, view)) p.clicks.push_back({hit, {c}});
                }
                x += w + CHIP_GAP;
                any = true;
            }
            if (any) y += CHIP_H + CHIP_GAP + 6;
        }
        y += 4;
    }
    const float content = y - y0 + 4;
    if (measure) { g_ov_upg_content = content; return; }
    g.SetClip(&saved, Gdiplus::CombineModeReplace);
    p.view = view.Height;
    p.content = content;
    p.scroll = std::max(0.f, std::min(p.scroll, std::max(0.f, p.content - p.view)));
    ov_scrollbar(g, p, view, W);
}
static void ov_upgrade_measure() {
    static Gdiplus::Bitmap* bmp = new Gdiplus::Bitmap(4, 4, PixelFormat32bppPARGB);
    Gdiplus::Graphics mg(bmp);
    mg.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    OvWin tmp;
    ov_paint_upgrade(mg, tmp, ov::UPG_W, 100000, g_ov_data, 1, true);
}

// ---- 坟场窗（s：0 我方 1 对方）：生效中的持续效果 + 打出 / 阵亡 / 弃置 / 移出对局，段内按费用从低到高；
// 列表可滚动，拖底边调高（同牌库窗，高度存 fh）
static float ov_grave_h(const OvData& d, int s) { return ov::HEAD_H + 4 + ov_rows_h(d.grave_rows[s]) + ov::GRIP_H + 2; }
static void ov_paint_grave(Gdiplus::Graphics& g, OvWin& p, float W, float H, const OvData& d, int s, float k) {
    using namespace ov;
    const GraveInfo& G = d.grave[s];
    const auto& rows = d.grave_rows[s];
    const float cy = ov_list_begin(g, p, W, H, s ? L"坟场 · 对方" : L"坟场 · 我方", std::to_wstring(G.total) + L" 张");
    Gdiplus::RectF view(8, cy, W - 16, std::max(0.f, H - cy - GRIP_H - 2));
    p.view = view.Height;
    p.content = ov_rows_h(rows);
    p.scroll = std::max(0.f, std::min(p.scroll, std::max(0.f, p.content - p.view)));
    Gdiplus::Region saved; g.GetClip(&saved);
    g.SetClip(view, Gdiplus::CombineModeIntersect);
    float y = view.Y - p.scroll;
    const float rw = view.Width - (p.content > p.view + 0.5f ? 8 : 0);
    for (const auto& r : rows) {
        const float h = r.height();
        if (y + h > view.Y && y < view.Y + view.Height) {
            ov_row(g, r, view.X, y, rw, k);
            Gdiplus::RectF hit;
            if (r.kind == OvRow::CARD && !r.card.empty()
                && Gdiplus::RectF::Intersect(hit, Gdiplus::RectF(view.X, y, rw, h - ROW_GAP), view))
                p.clicks.push_back({hit, {r.card}});
        }
        y += h;
    }
    g.SetClip(&saved, Gdiplus::CombineModeReplace);
    ov_scrollbar(g, p, view, W);
}

// ---- 反制提示窗：对方剩余指挥点够触发的、手里可能有的反制（counter_info）
static std::wstring ov_counter_right(const CounterInfo& c) {
    return c.kredits >= 0 ? L"对方剩 " + std::to_wstring(c.kredits) + L" 费" : L"剩余费用未读到";
}
static float ov_counter_h(const OvData& d) { return ov::HEAD_H + 4 + ov_rows_h(d.cm_rows) + ov::GRIP_H + 2; }
static void ov_paint_counter(Gdiplus::Graphics& g, OvWin& p, float W, float H, const OvData& d, float k) {
    using namespace ov;
    const float cy = ov_list_begin(g, p, W, H, L"可能的反制", ov_counter_right(d.cm));
    Gdiplus::RectF view(8, cy, W - 16, std::max(0.f, H - cy - GRIP_H - 2));
    p.view = view.Height;
    p.content = ov_rows_h(d.cm_rows);
    p.scroll = std::max(0.f, std::min(p.scroll, std::max(0.f, p.content - p.view)));
    Gdiplus::Region saved; g.GetClip(&saved);
    g.SetClip(view, Gdiplus::CombineModeIntersect);
    float y = view.Y - p.scroll;
    const float rw = view.Width - (p.content > p.view + 0.5f ? 8 : 0);
    for (const auto& r : d.cm_rows) {
        const float h = r.height();
        if (y + h > view.Y && y < view.Y + view.Height) {
            ov_row(g, r, view.X, y, rw, k);
            Gdiplus::RectF hit;
            if (r.kind == OvRow::CARD && !r.card.empty()
                && Gdiplus::RectF::Intersect(hit, Gdiplus::RectF(view.X, y, rw, h - ROW_GAP), view))
                p.clicks.push_back({hit, {r.card}});
        }
        y += h;
    }
    g.SetClip(&saved, Gdiplus::CombineModeReplace);
    ov_scrollbar(g, p, view, W);
}

// ---- 竞技场选牌提示：每张候选卡上方一个标签，每行“方案名：分数”（该方案本轮最高分强调；各方案都最高的那张卡标签描边强调）。
// 卡牌本身的信息（卡名、张数）游戏里都看得到，这里只给评分。标签位置由 ov_layout 算好放在 g_ov_draft_lbl（设计坐标，窗口内）
static std::vector<Gdiplus::RectF> g_ov_draft_lbl;
static POINT g_ov_draft_def{};                // 选牌提示窗的默认左上角（屏幕坐标）：拖动后记下相对它的偏移
static float ov_draft_label_h(const OvData& d) { return 2 * ov::DRAFT_PAD + std::max<size_t>(1, d.draft.cols.size()) * ov::DRAFT_ROW; }
static void ov_paint_draft(Gdiplus::Graphics& g, OvWin& p, float W, float H, const OvData& d) {
    using namespace ov;
    (void)W; (void)H;
    p.grip = p.sbar = p.thumb = Gdiplus::RectF();
    p.clicks.clear();
    p.head = Gdiplus::RectF(0, 0, W, H);            // 整窗可拖（标签之间是透明的，点不到）
    const DraftHint& h = d.draft;
    for (size_t s = 0; s < h.opts.size() && s < g_ov_draft_lbl.size(); ++s) {
        const DraftPick& o = h.opts[s];
        const Gdiplus::RectF r = g_ov_draft_lbl[s];
        fill_round(g, r, 8, ov::PANEL);
        stroke_round(g, r, 8, o.top ? ui::ACCENT : ov::EDGE, o.top ? 1.6f : 1.f);
        float y = r.Y + DRAFT_PAD;
        if (h.cols.empty()) {
            text(g, L"未启用评分方案", Gdiplus::RectF(r.X + 8, y, r.Width - 16, DRAFT_ROW), 11, ui::LIGHT_TXT, false, 1);
            continue;
        }
        for (size_t c = 0; c < h.cols.size(); ++c, y += DRAFT_ROW) {
            const DraftScore& x = o.sc[c];
            const std::wstring val = o.full ? L"已满" : x.rated ? widen(arena_num(x.rating)) : L"未评分";
            const float vpx = x.rated ? 13.f : 11.f;
            const float vw = text_width(g, val, vpx, true) + 2;
            const Gdiplus::RectF row(r.X + 9, y, r.Width - 18, DRAFT_ROW);
            text(g, val, row, vpx, x.best ? ui::ACCENT_TXT : x.rated ? ui::TITLE : ui::LIGHT_TXT, true, 2);
            text(g, h.cols[c] + L"：", Gdiplus::RectF(row.X, row.Y, row.Width - vw - 4, row.Height), 11, ui::SUB, false);
        }
    }
}

// ---- 布局：根据游戏客户区 G（屏幕坐标）与内容，算出各窗的屏幕矩形
struct OvLayout { RECT rc[OVP_COUNT]{}; bool show[OVP_COUNT]{}; float hand_sw = ov::HAND_SW; };
static OvLayout ov_layout(const RECT& G, float k, const OvData& d) {
    using namespace ov;
    OvLayout L;
    const float Wd = (G.right - G.left) / k, Hd = (G.bottom - G.top) / k;
    auto place = [&](int id, float x, float y, float w, float h) {
        const OvWin& pw = g_ov[id];
        if (pw.dock && ov_dockable(id)) {                     // 贴边：紧贴那一侧；收起时只留细条（高度不变）
            if (pw.tucked) w = TUCK_W;
            x = pw.dock < 0 ? 0 : Wd - w;
        }
        x = std::max(0.f, std::min(x, Wd - w));
        y = std::max(0.f, std::min(y, Hd - h));
        L.rc[id] = {G.left + (LONG)lround(x * k), G.top + (LONG)lround(y * k),
                    G.left + (LONG)lround((x + w) * k), G.top + (LONG)lround((y + h) * k)};
        L.show[id] = true;
    };
    // 手牌条（关掉的窗不显示；最小化的窗收成胶囊条：手牌条按中心放，牌库窗按左上角，对方默认贴右边）
    if (g_ov[OVP_HAND].enabled) {
        const OvWin& p = g_ov[OVP_HAND];
        float w, h;
        if (p.minimized) { w = MINI_W; h = MINI_H; }
        else if (!d.in_match) { w = STATUS_W; h = STATUS_H; }
        else {
            size_t n = d.hand_groups.size();
            float sw = HAND_SW, fixed = 2 * HAND_PAD + HAND_LBL;
            float avail = Wd - 2 * (SIDE_MARGIN + SIDE_W + 16); // 默认不压到两侧牌库窗
            if (n && fixed + n * (sw + HAND_GAP) > avail) sw = std::max(92.f, (avail - fixed) / n - HAND_GAP);
            L.hand_sw = sw;
            w = fixed + (n ? n * (sw + HAND_GAP) - HAND_GAP : 110.f);
            h = HAND_SH + 2 * HAND_PAD + d.hand_notes.size() * HAND_NOTE_H;
            if (!d.hand_notes.empty()) w = std::max(w, fixed + HAND_NOTE_W);   // 提示放得下
        }
        float cx = p.fx < 0 ? Wd / 2 : p.fx * Wd, top = p.fy < 0 ? 10.f : p.fy * Hd;
        place(OVP_HAND, cx - w / 2, top, w, h);
    }
    // 竞技场选牌提示：每张候选卡上方一个标签（卡牌位置由读取层按相机投影得到；没有时按比例横排）。
    // 拖动过时 fx / fy 记的是相对默认位置的偏移（0.5 = 不偏移，单位为画面宽 / 高）
    g_ov_draft_lbl.clear();
    if (!d.in_match && d.draft.active && g_ov[OVP_DRAFT].enabled && !d.draft.opts.empty()) {
        const OvWin& p = g_ov[OVP_DRAFT];
        const size_t n = d.draft.opts.size();
        const float lh = ov_draft_label_h(d);
        std::vector<Gdiplus::RectF> abs(n);
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (size_t s = 0; s < n; ++s) {
            const DraftPick& o = d.draft.opts[s];
            float cx, top, cw;
            if (o.cx >= 0) { cx = o.cx * Wd; top = (o.cy - o.h / 2) * Hd; cw = o.w * Wd; }
            else { cx = Wd * (0.5f + ((float)s - (n - 1) / 2.f) * DRAFT_FALLBACK_STEP); top = Hd * DRAFT_FALLBACK_TOP; cw = 0; }
            const float lw = std::max(DRAFT_LW_MIN, std::min(DRAFT_LW_MAX, cw * 0.9f));
            abs[s] = Gdiplus::RectF(cx - lw / 2, std::max(0.f, top - DRAFT_GAP - lh), lw, lh);
            x0 = std::min(x0, abs[s].X); y0 = std::min(y0, abs[s].Y);
            x1 = std::max(x1, abs[s].X + lw); y1 = std::max(y1, abs[s].Y + lh);
        }
        x0 -= 2; y0 -= 2; x1 += 2; y1 += 2;                   // 描边留边
        g_ov_draft_def = {G.left + (LONG)lround(x0 * k), G.top + (LONG)lround(y0 * k)};
        const float ox = p.fx < 0 ? 0 : (p.fx - 0.5f) * Wd, oy = p.fy < 0 ? 0 : (p.fy - 0.5f) * Hd;
        place(OVP_DRAFT, x0 + ox, y0 + oy, x1 - x0, y1 - y0);
        for (auto& r : abs) g_ov_draft_lbl.push_back(Gdiplus::RectF(r.X - x0, r.Y - y0, r.Width, r.Height));
    }
    if (!d.in_match) return L;                                 // 不在对局：不显示任何牌
    for (int id : {OVP_MY, OVP_OPP}) {
        const OvWin& p = g_ov[id];
        const bool left = id == OVP_MY;
        if (!p.enabled) continue;
        if (p.minimized) {
            float x = p.fx < 0 ? (left ? SIDE_MARGIN : Wd - MINI_W - SIDE_MARGIN) : p.fx * Wd;
            place(id, x, p.fy < 0 ? SIDE_Y : p.fy * Hd, MINI_W, MINI_H);
            continue;
        }
        const auto& rows = left ? d.my_rows : d.opp_rows;
        float extra = ov_counts_h(left ? d.my_counts : d.opp_counts);
        float h = p.fh < 0 ? std::min(HEAD_H + 4 + extra + (left ? 0 : STATS_H) + ov_rows_h(rows) + GRIP_H + 2, FLOAT_MAX * Hd)
                           : p.fh * Hd;                                     // 用户调过高度：固定比例
        h = std::max(MIN_H, std::min(h, Hd));
        float x = p.fx < 0 ? (left ? SIDE_MARGIN : Wd - SIDE_W - SIDE_MARGIN) : p.fx * Wd;
        float y = p.fy < 0 ? SIDE_Y : p.fy * Hd;
        place(id, x, y, SIDE_W, h);
    }
    // 炸槽计数：默认在左上角（手牌条左边的空处）
    if (g_ov[OVP_SLOTS].enabled) {
        const OvWin& p = g_ov[OVP_SLOTS];
        const float w = p.minimized ? MINI_W : SLOTS_W, h = p.minimized ? MINI_H : SLOTS_HEAD + 2 * SLOTS_LINE + 8;
        place(OVP_SLOTS, p.fx < 0 ? SIDE_MARGIN : p.fx * Wd, p.fy < 0 ? 10.f : p.fy * Hd, w, h);
    }
    // 场攻：默认贴在该方牌库窗下方（我方左对齐、对方右对齐；牌库窗关掉时在牌库窗默认位置）
    for (int id : {OVP_ATK_MY, OVP_ATK_OPP}) {
        const OvWin& p = g_ov[id];
        if (!p.enabled) continue;
        const bool mine = id == OVP_ATK_MY;
        const int deck = mine ? OVP_MY : OVP_OPP;
        float x, y;
        if (p.fx >= 0) { x = p.fx * Wd; y = p.fy * Hd; }
        else if (L.show[deck]) {
            const RECT& r = L.rc[deck];
            x = mine ? (r.left - G.left) / k : (r.right - G.left) / k - ATK_W;
            y = (r.bottom - G.top) / k + 6;
        } else { x = mine ? SIDE_MARGIN : Wd - ATK_W - SIDE_MARGIN; y = SIDE_Y; }
        place(id, x, y, ATK_W, ATK_H);
    }
    // 疲劳：默认贴在该方场攻胶囊下方（场攻关掉时贴在牌库窗下方）
    for (int id : {OVP_FAT_MY, OVP_FAT_OPP}) {
        const OvWin& p = g_ov[id];
        if (!p.enabled) continue;
        const bool mine = id == OVP_FAT_MY;
        const int atk = mine ? OVP_ATK_MY : OVP_ATK_OPP, deck = mine ? OVP_MY : OVP_OPP;
        const int above = L.show[atk] ? atk : deck;
        float x, y;
        if (p.fx >= 0) { x = p.fx * Wd; y = p.fy * Hd; }
        else if (L.show[above]) {
            const RECT& r = L.rc[above];
            x = mine ? (r.left - G.left) / k : (r.right - G.left) / k - FAT_W;
            y = (r.bottom - G.top) / k + 6;
        } else { x = mine ? SIDE_MARGIN : Wd - FAT_W - SIDE_MARGIN; y = SIDE_Y; }
        place(id, x, y, FAT_W, FAT_H);
    }
    // 起义 / 七十三联队：只在相关时显示（手里 / 牌库有这张牌、对方是波兰 / 日本等）。
    // 默认：起义与我方七十三联队在我方牌库窗右侧（上下排），对方七十三联队在对方牌库窗左侧
    const float col_my = SIDE_MARGIN + SIDE_W + 12;
    float next_y = SIDE_Y, next_y_opp = SIDE_Y;
    if (g_ov[OVP_UPRISING].enabled && d.up.relevant) {
        const OvWin& p = g_ov[OVP_UPRISING];
        const float w = p.minimized ? MINI_W : UP_W, h = p.minimized ? MINI_H : UP_HEAD + UP_BODY;
        place(OVP_UPRISING, p.fx < 0 ? col_my : p.fx * Wd, p.fy < 0 ? next_y : p.fy * Hd, w, h);
        if (p.fx < 0 && p.fy < 0) next_y = (L.rc[OVP_UPRISING].bottom - G.top) / k + 8;
    }
    for (int s = 0; s < 2; ++s) {
        const int id = s ? OVP_D73_OPP : OVP_D73_MY;
        const OvWin& p = g_ov[id];
        if (!p.enabled || !d.dr[s].relevant) continue;
        const float w = p.minimized ? MINI_W : D73_W,
                    h = p.minimized ? MINI_H : std::max(80.f, std::min(D73_HEAD + 10 + g_ov_d73_content[s], D73_MAX * Hd));
        const float dx = s ? Wd - SIDE_MARGIN - SIDE_W - 12 - w : col_my, dy = s ? next_y_opp : next_y;
        place(id, p.fx < 0 ? dx : p.fx * Wd, p.fy < 0 ? dy : p.fy * Hd, w, h);
        if (p.fx < 0 && p.fy < 0) (s ? next_y_opp : next_y) = (L.rc[id].bottom - G.top) / k + 8;
    }
    // 上一个阵亡：接在同侧那一列下面（我方在我方牌库窗右侧，对方在对方牌库窗左侧）
    for (int s = 0; s < 2; ++s) {
        const int id = s ? OVP_LAST_OPP : OVP_LAST_MY;
        const OvWin& p = g_ov[id];
        if (!p.enabled || !d.last[s].relevant) continue;
        const float w = p.minimized ? MINI_W : LAST_W, h = p.minimized ? MINI_H : ov_last_h(d.last[s]);
        const float dx = s ? Wd - SIDE_MARGIN - SIDE_W - 12 - w : col_my, dy = s ? next_y_opp : next_y;
        place(id, p.fx < 0 ? dx : p.fx * Wd, p.fy < 0 ? dy : p.fy * Hd, w, h);
        if (p.fx < 0 && p.fy < 0) (s ? next_y_opp : next_y) = (L.rc[id].bottom - G.top) / k + 8;
    }
    // 反制提示：我方回合、对方剩余指挥点够触发时显示，接在对方那一列下面；可拖底边调高（fh，同坟场）
    if (g_ov[OVP_COUNTER].enabled && d.cm.relevant) {
        const OvWin& p = g_ov[OVP_COUNTER];
        const float w = p.minimized ? MINI_W : CM_W;
        const float y = p.fy < 0 ? next_y_opp : p.fy * Hd;
        float h = MINI_H;
        if (!p.minimized) {
            h = p.fh >= 0 ? p.fh * Hd : std::min(ov_counter_h(d), CM_MAX * Hd);
            h = std::max(std::min(MIN_H, Hd - y), std::min(h, Hd - y - 10));
        }
        const float dx = Wd - SIDE_MARGIN - SIDE_W - 12 - w;
        place(OVP_COUNTER, p.fx < 0 ? dx : p.fx * Wd, y, w, h);
        if (p.fx < 0 && p.fy < 0) next_y_opp = (L.rc[OVP_COUNTER].bottom - G.top) / k + 8;
    }
    // 隐蔽：对方场上有隐蔽中的单位时显示，接在对方那一列下面
    if (g_ov[OVP_COVERT].enabled && d.covert.relevant) {
        const OvWin& p = g_ov[OVP_COVERT];
        const float w = p.minimized ? MINI_W : COV_W, h = p.minimized ? MINI_H : ov_covert_h(d.covert);
        const float dx = Wd - SIDE_MARGIN - SIDE_W - 12 - w;
        place(OVP_COVERT, p.fx < 0 ? dx : p.fx * Wd, p.fy < 0 ? next_y_opp : p.fy * Hd, w, h);
        if (p.fx < 0 && p.fy < 0) next_y_opp = (L.rc[OVP_COVERT].bottom - G.top) / k + 8;
    }
    // 对手卡组：指定了当前对手且在对局中时显示，接在对方那一列下面；可拖底边调高（fh，同反制提示）
    if (g_ov[OVP_OPPDECK].enabled && d.od.active) {
        const OvWin& p = g_ov[OVP_OPPDECK];
        const float w = p.minimized ? MINI_W : OD_W;
        const float y = p.fy < 0 ? next_y_opp : p.fy * Hd;
        float h = MINI_H;
        if (!p.minimized) {
            h = p.fh >= 0 ? p.fh * Hd : std::min(ov_oppdeck_h(d), OD_MAX * Hd);
            h = std::max(std::min(MIN_H, Hd - y), std::min(h, Hd - y - 10));
        }
        const float dx = Wd - SIDE_MARGIN - SIDE_W - 12 - w;
        place(OVP_OPPDECK, p.fx < 0 ? dx : p.fx * Wd, y, w, h);
        if (p.fx < 0 && p.fy < 0) next_y_opp = (L.rc[OVP_OPPDECK].bottom - G.top) / k + 8;
    }
    // 乌拉尔类卡牌：手里有时显示，默认接在我方那一列下面（我方坟场在默认位置时给它留出下面的空间）
    const OvWin& gm = g_ov[OVP_GRAVE_MY];
    const float grave_reserve = gm.enabled && d.grave[0].relevant && gm.fx < 0 && gm.fy < 0
        ? (gm.minimized ? MINI_H : std::min(ov_grave_h(d, 0), 0.3f * Hd)) + 8 : 0.f;
    if (g_ov[OVP_UPGRADE].enabled && d.upg.relevant) {
        const OvWin& p = g_ov[OVP_UPGRADE];
        const float w = p.minimized ? MINI_W : UPG_W,
                    h = p.minimized ? MINI_H
                      : std::max(80.f, std::min({UPG_HEAD + 10 + g_ov_upg_content, UPG_MAX * Hd,
                                                 p.fy < 0 ? std::max(160.f, Hd - next_y - 10 - grave_reserve) : Hd}));   // 默认位置：不压住上面的窗
        place(OVP_UPGRADE, p.fx < 0 ? col_my : p.fx * Wd, p.fy < 0 ? next_y : p.fy * Hd, w, h);
        if (p.fx < 0 && p.fy < 0) next_y = (L.rc[OVP_UPGRADE].bottom - G.top) / k + 8;
    }
    // 坟场：对局中一直显示，接在同侧那一列最下面；默认高度按内容（不超过 GRAVE_MAX、不压出画面），调过高度的按比例
    for (int s = 0; s < 2; ++s) {
        const int id = s ? OVP_GRAVE_OPP : OVP_GRAVE_MY;
        const OvWin& p = g_ov[id];
        if (!p.enabled || !d.grave[s].relevant) continue;
        const float w = p.minimized ? MINI_W : GRAVE_W;
        const float dx = s ? Wd - SIDE_MARGIN - SIDE_W - 12 - w : col_my, dy = s ? next_y_opp : next_y;
        const float y = p.fy < 0 ? dy : p.fy * Hd;
        float h = MINI_H;
        if (!p.minimized) {
            h = p.fh >= 0 ? p.fh * Hd : std::min(ov_grave_h(d, s), GRAVE_MAX * Hd);
            h = std::max(std::min(MIN_H, Hd - y), std::min(h, Hd - y - 10));
        }
        place(id, p.fx < 0 ? dx : p.fx * Wd, y, w, h);
        if (p.fx < 0 && p.fy < 0) (s ? next_y_opp : next_y) = (L.rc[id].bottom - G.top) / k + 8;
    }
    // 卡牌详情窗：贴在被点元素旁边——手牌条下方 / 我方牌库右侧 / 对方牌库左侧（放不下时翻到另一侧）
    if (!g_ov_detail.empty() && g_ov[OVP_DETAIL].enabled) {
        const bool mini = g_ov[OVP_DETAIL].minimized;
        const float w = mini ? MINI_W : DET_W,
                    h = mini ? MINI_H : std::max(DET_MIN_H, std::min(DET_HEAD + g_ov_det_content + 8, 0.8f * Hd));
        auto dx = [&](LONG v) { return (v - G.left) / k; };
        const RECT& src = L.rc[g_ov_det_from];
        float x, y;
        if (!L.show[g_ov_det_from]) {                                  // 打开它的窗已关掉：贴着原来点击的位置
            x = g_ov_det_ax - w / 2;
            y = g_ov_det_ay + 8;
        } else if (g_ov_det_from == OVP_HAND) {
            x = g_ov_det_ax - w / 2;
            y = (src.bottom - G.top) / k + 8;
            if (y + h > Hd) y = g_ov_det_ay - 8 - h;                   // 手牌条在下方时翻到上面
        } else {
            const bool right = g_ov_det_from == OVP_MY || g_ov_det_from == OVP_GRAVE_MY;
            x = right ? dx(src.right) + 8 : dx(src.left) - 8 - w;
            if (right && x + w > Wd) x = dx(src.left) - 8 - w;
            if (!right && x < 0) x = dx(src.right) + 8;
            y = g_ov_det_ay - 12;
        }
        place(OVP_DETAIL, x, y, w, h);
    }
    return L;
}

// ---- 每窗的离屏画布与上屏
// 贴边收起后的细条：面板底色 + 中间一段强调色竖条（没有按钮 / 拖动区，鼠标移上来即弹出）
static void ov_paint_tuck(Gdiplus::Graphics& g, OvWin& p, float W, float H) {
    p.head = p.grip = p.sbar = p.thumb = Gdiplus::RectF();
    p.clicks.clear();
    fill_round(g, Gdiplus::RectF(0, 0, W, H), std::min(3.f, W / 2), ov::PANEL);
    const float bh = std::min(80.f, std::max(16.f, H * 0.6f));
    fill_round_grad(g, Gdiplus::RectF(W / 2 - 1.5f, (H - bh) / 2, 3, bh), 1.5f, ui::ACCENT2, ui::ACCENT);
}
// 单窗内容签名（FNV-1a 64 位）：每个悬浮窗只对自身渲染用到的数据做哈希，内容未变时跳过重绘与 UpdateLayeredWindow
static uint64_t ov_win_sig(int id, const OvData& d) {
    uint64_t h = 14695981039346656037ULL;
    auto mix_u64 = [&](uint64_t v) { h ^= v; h *= 1099511628211ULL; };
    auto mix_i = [&](int64_t v) { mix_u64((uint64_t)v); };
    auto mix_f = [&](double v) { uint64_t b = 0; memcpy(&b, &v, 8); mix_u64(b); };
    auto mix_s = [&](const std::string& s) {
        mix_u64(s.size());
        for (unsigned char c : s) mix_u64(c);
    };
    auto mix_w = [&](const std::wstring& s) {
        mix_u64(s.size());
        for (wchar_t c : s) mix_u64((uint32_t)c);
    };
    auto mix_rows = [&](const std::vector<OvRow>& rows) {
        mix_u64(rows.size());
        for (const auto& r : rows) {
            mix_i(r.kind); mix_w(r.badge); mix_u64(r.badge_c.GetValue()); mix_s(r.card);
            mix_w(r.name); mix_w(r.sub); mix_w(r.right); mix_i(r.strong); mix_i(r.count);
            mix_s(r.click); mix_i(r.cost);
        }
    };
    auto mix_counts = [&](const std::vector<OvCount>& cs) {
        mix_u64(cs.size());
        for (const auto& c : cs) { mix_w(c.label); mix_w(c.value); mix_w(c.note); mix_i(c.strong); mix_i(c.warn); }
    };
    const OvWin& p = g_ov[id];
    mix_i(id); mix_i(d.in_match); mix_i(p.minimized); mix_i(p.tucked); mix_i(p.dock);
    mix_i((int)lround(p.scroll * 10.f));
    switch (id) {
    case OVP_HAND:
        mix_u64(d.hand.size());
        mix_u64(d.hand_groups.size());
        for (const auto& g : d.hand_groups) {
            mix_i(g.kind); mix_s(g.name); mix_s(g.src); mix_i(g.n); mix_i(g.why);
            mix_i(g.gen); mix_i(g.conv); mix_i(g.turn); mix_i(g.wx);
            mix_i(g.cost); mix_i(g.atk); mix_i(g.def); mix_u64(g.maybe_cost.size());
            for (const auto& m : g.maybe_cost) mix_s(m);
        }
        mix_u64(d.hand_notes.size());
        for (const auto& n : d.hand_notes) mix_w(n);
        break;
    case OVP_MY:
        mix_i(d.my_total); mix_counts(d.my_counts); mix_rows(d.my_rows);
        break;
    case OVP_OPP:
        mix_i(d.opp_total); mix_i(d.opp_stats[0]); mix_i(d.opp_stats[1]);
        mix_counts(d.opp_counts); mix_rows(d.opp_rows);
        break;
    case OVP_SLOTS:
        mix_i(d.slots_lost[0]); mix_i(d.slots_lost[1]); mix_i(d.slots_cur[0]); mix_i(d.slots_cur[1]);
        break;
    case OVP_ATK_MY: case OVP_ATK_OPP: {
        const int k = id == OVP_ATK_OPP ? 1 : 0;
        mix_i(d.atk[k]); mix_i(d.atk_lethal[k]);
        break;
    }
    case OVP_FAT_MY: case OVP_FAT_OPP: {
        const int k = id == OVP_FAT_OPP ? 1 : 0;
        mix_i(d.fatigue[k]); mix_i(d.deck_left[k]);
        break;
    }
    case OVP_UPRISING:
        mix_i(d.up.relevant); mix_i(d.up.total); mix_i(d.up.side[0]); mix_i(d.up.side[1]);
        break;
    case OVP_D73_MY: case OVP_D73_OPP: {
        const DrSummary& dr = d.dr[id == OVP_D73_OPP ? 1 : 0];
        mix_i(dr.relevant); mix_i(dr.from_turn); mix_i(dr.dead); mix_i(dr.pre_attach);
        mix_i(dr.triggers); mix_i(dr.doubled); mix_i(dr.matsumoto); mix_i(dr.oita);
        mix_u64(dr.rows.size());
        for (const auto& r : dr.rows) {
            mix_i(r.id); mix_s(r.name); mix_i(r.turn); mix_i(r.extra);
            mix_u64(r.lines.size());
            for (const auto& ln : r.lines) { mix_w(ln.text); mix_s(ln.src); }
        }
        mix_u64(dr.unresolved.size());
        for (const auto& u : dr.unresolved) mix_s(u);
        break;
    }
    case OVP_LAST_MY: case OVP_LAST_OPP: {
        const LastDeadInfo& L = d.last[id == OVP_LAST_OPP ? 1 : 0];
        mix_i(L.relevant); mix_i(L.count); mix_i(L.id); mix_s(L.name); mix_i(L.turn);
        mix_i(L.gid); mix_s(L.gname); mix_i(L.gturn); mix_i(L.ground_unsure);
        break;
    }
    case OVP_UPGRADE:
        mix_i(d.upg.relevant); mix_u64(d.upg.secs.size());
        for (const auto& s : d.upg.secs) {
            mix_s(s.src); mix_i(s.delta); mix_i(s.faction); mix_i(s.result_type); mix_i(s.target_type);
            mix_u64(s.targets.size());
            for (const auto& t : s.targets) {
                mix_i(t.id); mix_s(t.name); mix_i(t.front); mix_i(t.cost); mix_i(t.extra);
                mix_i(t.cost_unsure); mix_w(t.nation); mix_u64(t.cands.size());
                for (const auto& c : t.cands) mix_s(c);
            }
        }
        break;
    case OVP_GRAVE_MY: case OVP_GRAVE_OPP: {
        const int k = id == OVP_GRAVE_OPP ? 1 : 0;
        mix_i(d.grave[k].relevant); mix_i(d.grave[k].total); mix_rows(d.grave_rows[k]);
        break;
    }
    case OVP_COUNTER:
        mix_i(d.cm.relevant); mix_i(d.cm.kredits); mix_i(d.cm.hand_n); mix_i(d.cm.over);
        mix_i(d.cm.ally_unknown); mix_i(g_cm_exclude.load()); mix_rows(d.cm_rows);
        break;
    case OVP_COVERT:
        mix_i(d.covert.relevant); mix_i(d.covert.supported); mix_u64(d.covert.units.size());
        for (const auto& u : d.covert.units) {
            mix_i(u.id); mix_i(u.loc); mix_i(u.pos); mix_i(u.of); mix_i(u.since); mix_i(u.turns); mix_i(u.at_least);
        }
        break;
    case OVP_DRAFT:
        mix_i(d.draft.active); mix_i(d.draft.picked); mix_i(d.draft.picked_known);
        mix_u64(d.draft.cols.size());
        for (const auto& col : d.draft.cols) mix_w(col);
        mix_u64(d.draft.opts.size());
        for (const auto& o : d.draft.opts) {
            mix_s(o.card); mix_i(o.nth); mix_i(o.max); mix_i(o.copies); mix_i(o.nation);
            mix_i(o.full); mix_i(o.top); mix_f(o.cx); mix_f(o.cy); mix_f(o.w); mix_f(o.h);
            mix_u64(o.sc.size());
            for (const auto& sc : o.sc) { mix_i(sc.rated); mix_i(sc.best); mix_f(sc.rating); }
        }
        break;
    case OVP_OPPDECK:
        mix_i(d.od.active); mix_w(d.od.deck_name); mix_i(d.od.total); mix_i(d.od.seen); mix_i(d.od.left);
        mix_rows(d.od_rows);
        break;
    case OVP_DETAIL:
        mix_i(g_ov_det_stage); mix_i(g_reserve_mode.load()); mix_u64(g_ov_detail.size());
        for (const auto& it : g_ov_detail) { mix_s(it.card); mix_i(it.wx); }
        break;
    default: break;
    }
    return h;
}
static void ov_paint(int id) {
    OvWin& p = g_ov[id];
    int w = p.rc.right - p.rc.left, h = p.rc.bottom - p.rc.top;
    if (w <= 0 || h <= 0) return;
    if (!p.mem || p.bw != w || p.bh != h) {
        if (p.mem) { SelectObject(p.mem, p.old); DeleteObject(p.bmp); DeleteDC(p.mem); }
        HDC screen = GetDC(nullptr);
        p.mem = CreateCompatibleDC(screen);
        ReleaseDC(nullptr, screen);
        BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        p.bmp = CreateDIBSection(p.mem, &bi, DIB_RGB_COLORS, &p.bits, nullptr, 0);
        p.old = (HBITMAP)SelectObject(p.mem, p.bmp);
        p.bw = w; p.bh = h;
    }
    memset(p.bits, 0, (size_t)w * h * 4);
    Gdiplus::Bitmap canvas(w, h, w * 4, PixelFormat32bppPARGB, (BYTE*)p.bits);   // 直接画进 DIB（预乘 alpha）
    Gdiplus::Graphics gfx(&canvas);
    gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    gfx.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);   // 透明画布上不能用 ClearType
    gfx.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    gfx.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    const float k = g_ov_k;
    gfx.ScaleTransform(k, k);
    if (p.tucked && p.dock) ov_paint_tuck(gfx, p, w / k, h / k);
    else if (p.minimized) ov_paint_mini(gfx, id, p, w / k, h / k, g_ov_data);
    else if (id == OVP_HAND) ov_paint_hand(gfx, p, w / k, h / k, g_ov_data, k);
    else if (id == OVP_SLOTS) ov_paint_slots(gfx, p, w / k, h / k, g_ov_data);
    else if (id == OVP_ATK_MY || id == OVP_ATK_OPP) ov_paint_atk(gfx, id, p, w / k, h / k, g_ov_data);
    else if (id == OVP_FAT_MY || id == OVP_FAT_OPP) ov_paint_fat(gfx, id, p, w / k, h / k, g_ov_data);
    else if (id == OVP_UPRISING) ov_paint_uprising(gfx, p, w / k, h / k, g_ov_data);
    else if (id == OVP_D73_MY || id == OVP_D73_OPP) ov_paint_d73(gfx, p, w / k, h / k, g_ov_data, id == OVP_D73_OPP, k, false);
    else if (id == OVP_LAST_MY || id == OVP_LAST_OPP) ov_paint_last(gfx, p, w / k, h / k, g_ov_data, id == OVP_LAST_OPP, k);
    else if (id == OVP_UPGRADE) ov_paint_upgrade(gfx, p, w / k, h / k, g_ov_data, k, false);
    else if (id == OVP_GRAVE_MY || id == OVP_GRAVE_OPP) ov_paint_grave(gfx, p, w / k, h / k, g_ov_data, id == OVP_GRAVE_OPP, k);
    else if (id == OVP_COUNTER) ov_paint_counter(gfx, p, w / k, h / k, g_ov_data, k);
    else if (id == OVP_COVERT) ov_paint_covert(gfx, p, w / k, h / k, g_ov_data, k);
    else if (id == OVP_OPPDECK) ov_paint_oppdeck(gfx, p, w / k, h / k, g_ov_data, k);
    else if (id == OVP_DRAFT) ov_paint_draft(gfx, p, w / k, h / k, g_ov_data);
    else if (id == OVP_DETAIL) ov_paint_detail(gfx, p, w / k, h / k, k, false);
    else ov_paint_side(gfx, id, p, w / k, h / k, g_ov_data, k);
    p.paint_sig = ov_win_sig(id, g_ov_data);
    p.paint_valid = true;
    p.paint_mini = p.minimized;
    p.paint_tucked = p.tucked;
}
// 各悬浮窗按固定次序叠放（id 大的在上，详情窗最上）：最上面那个重新置顶，其余依次插在上一个之下。
// 不能每次上屏都把该窗单独提到最前——重叠的窗会按上屏先后来回换位，看起来就是闪烁。
static void ov_restack() {
    HWND prev = HWND_TOPMOST;
    for (int id = OVP_COUNT - 1; id >= 0; --id) {
        const OvWin& p = g_ov[id];
        if (!p.hwnd || !p.shown) continue;
        if (prev == HWND_TOPMOST || GetWindow(p.hwnd, GW_HWNDPREV) != prev)
            SetWindowPos(p.hwnd, prev, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        prev = p.hwnd;
    }
}
static void ov_present(int id, bool restack = true) {
    OvWin& p = g_ov[id];
    if (!p.hwnd || !p.mem) return;
    POINT pos{p.rc.left, p.rc.top}, src{0, 0};
    SIZE sz{p.bw, p.bh};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    HDC screen = GetDC(nullptr);
    UpdateLayeredWindow(p.hwnd, screen, &pos, &sz, p.mem, &src, 0, &bf, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
    if (!p.shown) { ShowWindow(p.hwnd, SW_SHOWNOACTIVATE); p.shown = true; }
    if (restack) ov_restack();
}
static void ov_hide(int id) {
    OvWin& p = g_ov[id];
    if (p.hwnd && p.shown) { ShowWindow(p.hwnd, SW_HIDE); p.shown = false; }
}
static void overlay_hide() { for (int i = 0; i < OVP_COUNT; ++i) ov_hide(i); }

// ---- 持久化（live/overlay.ini）
static std::wstring ov_ini() { return g_live_dir + L"\\overlay.ini"; }
static const wchar_t* OV_KEY[OVP_COUNT] = {L"hand", L"my", L"opp", L"slots", L"atk_my", L"atk_opp", L"fat_my", L"fat_opp",
                                          L"uprising", L"d73_my", L"d73_opp", L"last_my", L"last_opp", L"upgrade",
                                          L"grave_my", L"grave_opp", L"counter", L"covert", L"draft", L"oppdeck", L"detail"};
static void ov_save() {
    if (!g_ov_persist || g_live_dir.empty()) return;
    CreateDirectoryW(g_live_dir.c_str(), nullptr);
    std::wstring f = ov_ini();
    for (int i = 0; i < OVP_SAVED; ++i) {
        const OvWin& p = g_ov[i];
        wchar_t buf[96];
        swprintf(buf, 96, L"%.4f %.4f %.4f", p.fx, p.fy, p.fh);     // 位置 x、y，高度（比例；-1 = 默认）
        WritePrivateProfileStringW(L"overlay", OV_KEY[i], buf, f.c_str());
    }
    for (int i = 0; i < OVP_COUNT; ++i) {                        // 开关 / 最小化（“启用 最小化”，详情窗也保存）
        std::wstring key = std::wstring(OV_KEY[i]) + L"_state";
        wchar_t buf[24];
        swprintf(buf, 24, L"%d %d %d", g_ov[i].enabled ? 1 : 0, g_ov[i].minimized ? 1 : 0, g_ov[i].dock);
        WritePrivateProfileStringW(L"overlay", key.c_str(), buf, f.c_str());
    }
    WritePrivateProfileStringW(L"overlay", L"counter_exclude", g_cm_exclude.load() ? L"1" : L"0", f.c_str());
    WritePrivateProfileStringW(L"overlay", L"opp_intel", g_opp_intel.load() ? L"1" : L"0", f.c_str());
}
static void ov_load() {
    if (g_live_dir.empty()) return;
    std::wstring f = ov_ini();
    auto ratio = [](float v) { return (v >= 0 && v <= 1) ? v : -1.f; };
    for (int i = 0; i < OVP_SAVED; ++i) {
        wchar_t buf[96] = {};
        GetPrivateProfileStringW(L"overlay", OV_KEY[i], L"", buf, 96, f.c_str());
        float a[4] = {-1, -1, -1, -1};
        int n = swscanf_s(buf, L"%f %f %f %f", &a[0], &a[1], &a[2], &a[3]);
        OvWin& p = g_ov[i];
        if (n == 3) { p.fx = ratio(a[0]); p.fy = ratio(a[1]); p.fh = ratio(a[2]); }
        else if (n == 4) { p.fx = ratio(a[2]); p.fy = ratio(a[3]); p.fh = -1; }   // 旧格式“贴边 收起 x y”：只取位置
    }
    for (int i = 0; i < OVP_COUNT; ++i) {
        wchar_t buf[32] = {};
        std::wstring key = std::wstring(OV_KEY[i]) + L"_state";
        GetPrivateProfileStringW(L"overlay", key.c_str(), L"", buf, 32, f.c_str());
        int e = 1, m = 0, dk = 0;
        const int n = swscanf_s(buf, L"%d %d %d", &e, &m, &dk);
        if (n >= 2) { g_ov[i].enabled = e != 0; g_ov[i].minimized = m != 0; }
        g_ov[i].dock = n == 3 && ov_dockable(i) ? std::max(-1, std::min(1, dk)) : 0;   // 旧格式没有第三项：不贴边
    }
    g_cm_exclude.store(GetPrivateProfileIntW(L"overlay", L"counter_exclude", 1, f.c_str()) != 0);
    g_opp_intel.store(GetPrivateProfileIntW(L"overlay", L"opp_intel", 1, f.c_str()) != 0);
}

// ---- 跟随游戏窗口
static HWND g_game = nullptr;            // 缓存的游戏主窗口
static bool g_demo = false;              // --demo：没有游戏窗口，悬浮窗铺在主窗口所在显示器上
static const int HOTKEY_OVERLAY = 1;

// 进程 pid 的主窗口：可见、无 owner、客户区最大的顶层窗口
static HWND find_game_window(DWORD pid) {
    struct Ctx { DWORD pid; HWND best; long long area; } c{pid, nullptr, 0};
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto* c = (Ctx*)lp;
        DWORD p = 0;
        GetWindowThreadProcessId(h, &p);
        if (p != c->pid || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
        RECT r; GetClientRect(h, &r);
        long long a = (long long)r.right * r.bottom;
        if (a > c->area) { c->area = a; c->best = h; }
        return TRUE;
    }, (LPARAM)&c);
    return c.best;
}

// 悬浮窗要贴合的区域（屏幕坐标）；false = 当前不该显示
static bool ov_target(RECT& out) {
    if (g_demo) {
        MONITORINFO mi{}; mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
        out = mi.rcMonitor;
        return true;
    }
    DWORD pid = 0;
    int kind = 0;
    { std::lock_guard<std::mutex> lk(g_app.mtx); pid = g_app.view.s.pid; kind = g_app.status_kind; }
    if (kind != 1 || !pid) { g_game = nullptr; return false; }
    DWORD gp = 0;
    if (g_game && IsWindow(g_game)) GetWindowThreadProcessId(g_game, &gp);
    if (gp != pid) g_game = find_game_window(pid);
    if (!g_game || IsIconic(g_game)) return false;
    // 只在游戏（或本程序）处于前台时显示：切到别的程序时不挡住它。悬浮窗不抢焦点，点它不会改变前台
    HWND fg = GetForegroundWindow();
    DWORD fp = 0;
    if (fg) GetWindowThreadProcessId(fg, &fp);
    if (fg != g_game && fp != GetCurrentProcessId()) return false;
    RECT c; GetClientRect(g_game, &c);
    POINT o{0, 0}; ClientToScreen(g_game, &o);
    out = {o.x, o.y, o.x + c.right, o.y + c.bottom};
    return true;
}

// 贴边收起 / 弹出：每次 tick 按鼠标位置更新各贴边窗的 tucked（之后 ov_layout 按它给出细条或整窗）。
// 收起时鼠标在细条上（向外放宽几像素，窗口模式下鼠标可能在游戏客户区外）即弹出；展开时鼠标离开整窗
// （放宽几像素；从这个窗点开的详情窗也算在内）TUCK_DELAY 后收起。拖动 / 拖滚动条中不收起
static bool g_ov_cur_fake = false;           // --overlay-test：用 g_ov_cur 代替真实鼠标位置
static POINT g_ov_cur{};
static void ov_dock_update() {
    POINT c = g_ov_cur;
    if (!g_ov_cur_fake) GetCursorPos(&c);
    const DWORD now = GetTickCount();
    const LONG pad = std::max(2L, lround(6 * g_ov_k));
    for (int id = 0; id < OVP_COUNT; ++id) {
        OvWin& p = g_ov[id];
        if (!p.dock || !ov_dockable(id)) { p.tucked = false; p.away = 0; continue; }
        if (g_ov_drag == id || g_ov_sdrag == id || !p.shown) { p.away = 0; continue; }
        RECT r = p.rc;
        InflateRect(&r, pad, p.tucked ? 0 : pad);
        bool over = PtInRect(&r, c) != 0;
        if (!over && !p.tucked && !g_ov_detail.empty() && g_ov_det_from == id && g_ov[OVP_DETAIL].shown)
            over = PtInRect(&g_ov[OVP_DETAIL].rc, c) != 0;
        if (over) { p.tucked = false; p.away = 0; }
        else if (!p.tucked) {
            if (!p.away) p.away = now ? now : 1;
            else if (now - p.away >= ov::TUCK_DELAY) { p.tucked = true; p.away = 0; }
        }
    }
}
// 拖动松手：离左 / 右边缘 DOCK_SNAP 以内 = 贴到那一侧（先展开，鼠标离开后收起）；否则不贴边
static void ov_dock_snap(int id) {
    OvWin& p = g_ov[id];
    p.tucked = false; p.away = 0;
    if (!ov_dockable(id)) { p.dock = 0; return; }
    const RECT& G = g_ov_game;
    const float k = g_ov_k, x = (p.rc.left - G.left) / k, w = (p.rc.right - p.rc.left) / k, Wd = (G.right - G.left) / k;
    p.dock = x <= ov::DOCK_SNAP ? -1 : Wd - (x + w) <= ov::DOCK_SNAP ? 1 : 0;
}

// 定时调用：redraw=true 时重新采集内容并重画；否则只在位置 / 尺寸变化时更新
static void overlay_tick(bool redraw) {
    if (!g_ov[0].hwnd) return;
    RECT G{};
    if (!g_overlay_on || !ov_target(G) || G.right - G.left < 320 || G.bottom - G.top < 240) { overlay_hide(); return; }
    if (redraw) {
        g_ov_data = ov_collect();
        if (!g_ov_data.in_match) g_ov_detail.clear();        // 离开对局：关掉详情
        ov_d73_measure();
        ov_upgrade_measure();
    }
    float k = std::max(0.5f, std::min((G.right - G.left) / ov::BASE_W, (G.bottom - G.top) / ov::BASE_H)) * ov::ZOOM;
    bool rescale = k != g_ov_k;
    g_ov_game = G;
    g_ov_k = k;
    ov_dock_update();
    OvLayout L = ov_layout(G, k, g_ov_data);
    g_ov_hand_sw = L.hand_sw;
    bool any_presented = false;
    for (int id = 0; id < OVP_COUNT; ++id) {
        OvWin& p = g_ov[id];
        if (!L.show[id]) { ov_hide(id); continue; }
        const RECT& r = L.rc[id];
        bool sized = (r.right - r.left) != (p.rc.right - p.rc.left) || (r.bottom - r.top) != (p.rc.bottom - p.rc.top);
        bool moved = r.left != p.rc.left || r.top != p.rc.top;
        bool state_changed = !p.paint_valid || p.minimized != p.paint_mini || p.tucked != p.paint_tucked;
        bool content_dirty = state_changed || (redraw && ov_win_sig(id, g_ov_data) != p.paint_sig);
        p.rc = r;
        if (content_dirty || sized || rescale || !p.shown || !p.mem) ov_paint(id);
        if (content_dirty || sized || moved || rescale || !p.shown) { ov_present(id, false); any_presented = true; }
    }
    if (any_presented || redraw) ov_restack();
}

// ---- 交互：拖动移动 / 拖底边调高 / 滚动 / 双击复位
static int ov_id_of(HWND h) {
    for (int i = 0; i < OVP_COUNT; ++i) if (g_ov[i].hwnd == h) return i;
    return -1;
}
// 拖动中：由窗口新的左上角（屏幕坐标）反推比例位置
static void ov_drag_to(int id, POINT topleft) {
    OvWin& p = g_ov[id];
    const RECT& G = g_ov_game;
    float gw = (float)std::max(1L, G.right - G.left), gh = (float)std::max(1L, G.bottom - G.top);
    float w = (float)(p.rc.right - p.rc.left);
    if (id == OVP_HAND) p.fx = (topleft.x + w / 2 - G.left) / gw;
    else if (id == OVP_DRAFT) {                    // 选牌提示：记相对默认位置（卡牌上方）的偏移
        p.fx = 0.5f + (topleft.x - g_ov_draft_def.x) / gw;
        p.fy = 0.5f + (topleft.y - g_ov_draft_def.y) / gh;
    }
    else p.fx = (topleft.x - G.left) / gw;
    if (id != OVP_DRAFT) p.fy = (topleft.y - G.top) / gh;
    p.fx = std::max(0.f, std::min(1.f, p.fx));
    p.fy = std::max(0.f, std::min(1.f, p.fy));
    overlay_tick(false);
}
// 调高中：新高度（设备像素）→ 高度比例；不低于最小高度、不超出游戏画面底边
static void ov_resize_to(int id, LONG h) {
    OvWin& p = g_ov[id];
    const RECT& G = g_ov_game;
    LONG lo = (LONG)lround(ov::MIN_H * g_ov_k), hi = std::max(lo, G.bottom - p.rc.top);
    h = std::max(lo, std::min(h, hi));
    // 固定当前位置（默认位置也转成比例），只改高度
    float gw = (float)std::max(1L, G.right - G.left), gh = (float)std::max(1L, G.bottom - G.top);
    p.fx = (p.rc.left - G.left) / gw;
    p.fy = (p.rc.top - G.top) / gh;
    p.fh = h / gh;
    overlay_tick(false);
}
// 单击（设计坐标，窗口内）：详情窗的按钮 / 候选卡；其他窗的卡牌 → 打开详情（再点同一张 = 关闭）
static bool ov_click_apply(int id, Gdiplus::PointF q) {
    OvWin& p = g_ov[id];
    const OvClick* hit = nullptr;
    for (const auto& c : p.clicks) if (c.rc.Contains(q)) { hit = &c; break; }
    if (!hit) return false;
    if (hit->btn == OVB_MIN || hit->btn == OVB_RESTORE) {
        p.minimized = hit->btn == OVB_MIN;
        p.toggled = GetTickCount();
        p.scroll = 0;
        ov_save();
        return true;
    }
    if (id == OVP_DETAIL) {
        if (hit->btn == OVB_CLOSE) g_ov_detail.clear();
        else if (hit->btn == OVB_BACK) { if (!g_ov_detail.empty()) g_ov_detail.pop_back(); g_ov_det_stage = 0; }
        else if (hit->btn >= OVB_STAGE0 && hit->btn < OVB_STAGE_END) g_ov_det_stage = hit->btn - OVB_STAGE0;
        else if (g_ov_detail.empty() || !(g_ov_detail.back() == hit->item)) { g_ov_detail.push_back(hit->item); g_ov_det_stage = 0; }
    } else {
        if (!g_ov[OVP_DETAIL].enabled) return false;              // 详情窗已在主窗口“悬浮窗”页关掉
        if (g_ov_detail.size() == 1 && g_ov_detail[0] == hit->item && g_ov_det_from == id && !g_ov[OVP_DETAIL].minimized)
            g_ov_detail.clear();
        else {
            g_ov[OVP_DETAIL].minimized = false;                       // 点开新的卡牌：详情窗自动还原
            g_ov_detail.assign(1, hit->item);
            g_ov_det_stage = 0;
            g_ov_det_from = id;
            const float ox = (p.rc.left - g_ov_game.left) / g_ov_k, oy = (p.rc.top - g_ov_game.top) / g_ov_k;
            g_ov_det_ax = ox + hit->rc.X + hit->rc.Width / 2;
            g_ov_det_ay = oy + hit->rc.Y;
        }
    }
    if (!g_ov_detail.empty()) ov_detail_measure();
    return true;
}
static bool ov_click(int id, Gdiplus::PointF q) {
    if (!ov_click_apply(id, q)) return false;
    overlay_tick(false);
    if (!g_ov_detail.empty()) { ov_paint(OVP_DETAIL); ov_present(OVP_DETAIL); }
    return true;
}
static void ov_reset(int id) {
    OvWin& p = g_ov[id];
    p.fx = p.fy = p.fh = -1; p.scroll = 0;
    p.dock = 0; p.tucked = false; p.away = 0;
    ov_save();
    overlay_tick(false);
}

