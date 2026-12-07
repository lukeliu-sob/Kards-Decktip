// app_cpp/src/tracker_view.hpp — DeckWatch 与 make_tracker_view：信息隔离边界
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- tracker filter
// 记牌器只保留玩家在游戏界面本来就能看到 / 记得住的信息。读到快照后立刻过滤，
// 下游（界面 / snapshot.json / --attach-test）拿不到隐藏信息：
//   · 对方手牌、对方牌库：只保留张数；卡名只保留游戏标记为明牌的那几张
//     （牌库：isRevealed；手牌：isRevealed 或 cardSeen——情报揭示的手牌明牌由 cardSeen 标记）
//   · 对方卡牌 id（不含卡名）：保留，供跨帧记忆（曾公开的牌回手/回牌库后仍能认出）与来源判定
//   · 我方牌库：内容保留（自己组的卡组），按卡名排序并抹掉 slot，不暴露抽牌顺序；
//     只有明牌给出距顶位置
//   · 对方场上隐蔽中的单位（背面朝上）：留 id / 位置 / covert 标记，卡名与身材抹掉，揭示后才可见（covert_hidden）
//   · 不在对局（LocalPlayerSide = NotAvailable）：全部清空
// 牌区为 reader.hpp 由 ECardLocationEnum 映射出的语义区（ZONE_*）。
enum { LOC_HAND = ZONE_HAND, LOC_DECK = ZONE_DECK, LOC_HQ = ZONE_HQ,
       LOC_GRAVE = ZONE_GRAVE, LOC_FRONT = ZONE_FRONT };
static const char* LOC_NAMES[5] = {"hand","deck","hq","discard","frontline"};

// 牌库观察器（只吃原始快照，向下游只给方向标志与“置顶”记录，不暴露牌序）：
//  · 牌库顶方向：DeckCardIDs_* 哪一端是顶，由“恰好少一张、其余顺序不变”的抽牌事件判定
//  · 置顶记录：效果把确定的卡牌放到牌库一端（MoveCardToTopOfOwnersDeck 等）时，
//    该 id 作为“新出现在牌库端部”的连续段被观察到。卡名只在玩家本来就知道时保留：
//    本局新生成的牌（效果指定的卡）、上一帧在公开区的牌、或放进我方自己牌库的牌；
//    从对方手牌等隐藏区放回的牌只记位置（显示为未知卡牌）。
//  · 洗牌（同一组 id 顺序被打乱）后该牌库的置顶记录作废。
enum DeckTop { TOP_UNKNOWN = 0, TOP_FRONT = 1, TOP_BACK = 2 };
static const char* DECK_TOP_NAMES[3] = {"unknown", "front", "back"};

// end：插入到原始数组的哪一端（TOP_*）；name_ok：玩家知道是哪张（name 可能晚几帧才读到，由 DeckWatch 补上）；
// from_pub：从公开区或对方手牌已揭示明牌放回牌库（入库前身材已对玩家公开）
struct PlacedRec { int32_t id; std::string name; int end; int turn; bool name_ok = false, from_pub = false; int atk = -1, def = -1; };

// 换局判定（DeckWatch / MatchTracker 共用）。新一局的 GameState 可能复用上一局的对象地址（match_key 不变），
// 而卡牌实例 id 每局从小号重新编，残留的置顶 / 洗入记录会按 id 套到新一局的牌上。所以除 match_key 外还看：
// 回合数倒退、我方左右边变化、上一局已结束而这一帧回到开局回合（未结束）。只在对局中的帧上判定与更新。
struct MatchEdge {
    uint64_t key = 0;
    int turn = -1, side = -1;
    bool finished = false, seen = false;
    bool step(const Snapshot& s) {
        if (s.local_side != 0 && s.local_side != 1) return false;
        bool fresh = seen && ((s.match_key && s.match_key != key) || (s.turn >= 0 && turn >= 0 && s.turn < turn) ||
                              s.local_side != side || (finished && !s.finished && s.turn >= 0 && s.turn <= 1));
        if (fresh || !seen) turn = -1;
        seen = true;
        if (s.match_key) key = s.match_key;
        if (s.turn >= 0) turn = s.turn;
        side = s.local_side;
        finished = s.finished;
        return fresh;
    }
};

// 隐蔽（Covert）单位在揭示前背面朝上：对方看不到是哪张、也看不到身材。游戏蓝图用 IsUnrevealedCovertCard 判定，
// 这里按 hasCovert 且未 isRevealed 认；本回合攻击过的（攻击会揭示）也算已揭示。只用于对方场上（总部区 / 前线）的牌
static bool covert_hidden(const ZoneCard& c) { return c.covert == 1 && !c.revealed && c.attack_count <= 0; }
// 对方手牌里玩家看得到卡面的明牌。情报（Intel）揭示的手牌明牌，游戏置的是 cardSeen 而不是 isRevealed
// （实测：对方手牌 cardSeen 计数与界面明牌张数一致，isRevealed 始终为 0）；两者任一为真即视为明牌。
static bool opp_hand_shown(const ZoneCard& c) { return c.revealed || c.seen; }
// 在牌库里的身材玩家能由公开信息推出的牌：流星——攻击结算之后，按结算后的身材（已计入反击伤害，如攻击单位后
// 剩 3-1）移除本单位，把身材翻倍的复制（6-2）加入友方卡组。翻倍所依据的结算后身材在战场上是公开的
static bool deck_stats_public(const std::string& name) { return strip_variant(name) == "card_unit_meteor"; }

struct DeckWatch {
    int top = TOP_UNKNOWN;
    int front_votes = 0, back_votes = 0;
    uint64_t key = 0;
    bool primed = false;
    std::vector<int32_t> prev[2];
    std::set<int32_t> ever, pub_prev, seen_hand_prev;   // 本局出现过的 id / 上一帧公开区或对方已揭示手牌的 id
    bool top_stat_buff[2] = {false, false};             // 本局出现过按牌库顶顺序增益单位身材的效果（避免由身材暴露未知牌序）
    // 新生成的牌可能比 DeckCardIDs 早一两帧出现在卡牌表的牌库区（两者不是同一时刻读的）：
    // 只在牌库区出现过、且是最近几帧才出现的 id 仍算“新牌”（卡名可见）
    int frame = 0;
    std::map<int32_t, int> first_seen;              // id → 首次出现的帧
    std::set<int32_t> off_deck;                     // 在牌库以外的区出现过的 id
    // 开局时已存在的 id（初始套牌 + 起手）。这些牌从手牌回到牌库（起手换牌）仍是初始卡牌：
    // 永不算“洗入”；第 1 回合及以前也不算“置顶”。上一帧在公开区的除外（打出后被放回）。
    std::set<int32_t> original;
    bool original_set = false;
    std::map<int32_t, PlacedRec> placed[2];         // 按牌库归属（0 left, 1 right）
    // 洗入记录：新出现在牌库中段的 id（效果把卡洗入牌库），以及洗牌后失去位置的置顶牌。
    // 只知道“在牌库里”，不知道位置；卡名规则同置顶。
    std::map<int32_t, PlacedRec> shuffled[2];
    // 双方开局套牌（id < 1000，不含总部）：id → 首次读到的卡名，按 left / right。含隐藏信息，
    // 只在对局结束后由 make_tracker_view 汇总成对方完整卡组（TrackerView.opp_decklist）
    std::map<int32_t, std::string> start_names[2];
    MatchEdge edge;

    void observe(const Snapshot& raw) {
        if (edge.step(raw) || raw.match_key != key) {
            key = raw.match_key; primed = false;
            prev[0].clear(); prev[1].clear(); ever.clear(); pub_prev.clear(); seen_hand_prev.clear();
            top_stat_buff[0] = top_stat_buff[1] = false;
            first_seen.clear(); off_deck.clear();
            placed[0].clear(); placed[1].clear(); shuffled[0].clear(); shuffled[1].clear();
            original.clear(); original_set = false;
            start_names[0].clear(); start_names[1].clear();
        }
        ++frame;
        for (int k = 0; k < 2; ++k) {   // 开局套牌：被转换 / 移出对局的原卡之后可能读不到，所以逐帧累积
            auto keep = [&](const ZoneCard& c) {
                if (c.id > 0 && !id_generated(c.id) && !c.name.empty() && c.name.rfind("card_location_", 0) != 0)
                    start_names[k].emplace(c.id, c.name);
            };
            for (const auto& z : raw.zones[k]) for (const auto& c : z) keep(c);
            for (const auto& c : (k == 0 ? raw.deck_ids_left : raw.deck_ids_right)) keep(c);
        }
        const Zone* decks[2] = {&raw.deck_ids_left, &raw.deck_ids_right};
        auto fresh = [&](int32_t id) {
            auto it = first_seen.find(id);
            return it == first_seen.end() || (frame - it->second <= 3 && !off_deck.count(id));
        };
        for (int k = 0; k < 2; ++k) {
            std::vector<int32_t> cur;
            std::map<int32_t, const ZoneCard*> by_id;
            for (const auto& c : *decks[k]) { cur.push_back(c.id); by_id[c.id] = &c; }
            const std::vector<int32_t>& p = prev[k];
            if (p.size() >= 3 && cur.size() + 1 == p.size()) {
                if (std::equal(cur.begin(), cur.end(), p.begin() + 1)) ++front_votes;   // 去掉了 [0]
                else if (std::equal(cur.begin(), cur.end(), p.begin())) ++back_votes;   // 去掉了 [n-1]
            }
            if (primed && !p.empty() && !cur.empty()) {
                std::set<int32_t> pset(p.begin(), p.end());
                size_t i = 0, j = 0;
                while (i < cur.size() && !pset.count(cur[i])) ++i;                       // 前端新增段
                while (j < cur.size() && !pset.count(cur[cur.size() - 1 - j])) ++j;     // 后端新增段
                if (i < cur.size()) {                                                    // 整库全新 = 异常帧，忽略
                    bool own = (k == raw.local_side);
                    auto initial = [&](int32_t id) {
                        return (!id_generated(id) || original.count(id)) && !pub_prev.count(id) && !seen_hand_prev.count(id);
                    };
                    auto rec_of = [&](int32_t id, int end) {
                        const ZoneCard* c = by_id[id];
                        const bool fp = pub_prev.count(id) || seen_hand_prev.count(id);
                        const bool name_known = own || fresh(id) || fp;
                        return PlacedRec{id, name_known && c ? c->name : "", end, raw.turn, name_known, fp};
                    };
                    // 中段新增 = 洗入。同一帧里有洗入时，落在端部的新牌也视为洗入
                    // （随机洗入恰好落到顶/底，玩家并不知道位置）
                    bool mid_new = false;
                    for (size_t a = i; a + j < cur.size(); ++a)
                        if (!pset.count(cur[a])) {
                            mid_new = true;
                            if (!initial(cur[a])) shuffled[k][cur[a]] = rec_of(cur[a], TOP_UNKNOWN);
                        }
                    // 起手换牌阶段（第 1 回合及以前）初始卡牌回库不算置顶；任何时候都不算洗入
                    bool skip_init = mid_new || raw.turn <= 1;
                    auto& dst = mid_new ? shuffled[k] : placed[k];
                    auto put = [&](int32_t id, int end) {
                        if (!(skip_init && initial(id))) dst[id] = rec_of(id, end);
                    };
                    for (size_t a = 0; a < i; ++a) put(cur[a], TOP_FRONT);
                    for (size_t b = 0; b < j; ++b) put(cur[cur.size() - 1 - b], TOP_BACK);
                }
                // 洗牌：同一组 id、顺序变了，且不是单纯的增删 → 置顶牌只剩“在牌库里”
                if (cur.size() == p.size() && i == 0 && j == 0 && cur != p &&
                    std::is_permutation(cur.begin(), cur.end(), p.begin())) {
                    for (auto& [id, pr] : placed[k]) if (by_id.count(id)) shuffled[k][id] = pr;   // 已被抽走的不算
                    placed[k].clear();
                }
            }
            // 卡名晚到（DeckCardIDs 里有、卡牌表这一帧还没有）：玩家知道是哪张的记录补上卡名；
            // 洗入记录在入库时定格已知身材（流星复制 / 公开区洗回的增益单位），之后被暗抽进手牌也不会因身材消失而泄露已被抽走
            auto zone_card_of = [&](int32_t id) -> const ZoneCard* {
                auto c = by_id.find(id);
                if (c != by_id.end() && c->second) return c->second;
                for (const auto& zc : raw.zones[k][ZONE_DECK]) if (zc.id == id) return &zc;
                return nullptr;
            };
            for (auto* m : {&placed[k], &shuffled[k]})
                for (auto& [id, pr] : *m)
                    if (pr.name_ok && pr.name.empty())
                        if (const ZoneCard* zc = zone_card_of(id); zc && !zc->name.empty()) pr.name = zc->name;
            for (auto& [id, pr] : shuffled[k])
                if (pr.atk < 0 && !pr.name.empty() && (deck_stats_public(pr.name) || pr.from_pub))
                    if (const ZoneCard* zc = zone_card_of(id); zc && zc->max_attack >= 0 && zc->max_defense > 0) {
                        if (deck_stats_public(pr.name)) { pr.atk = zc->max_attack; pr.def = zc->max_defense; }
                        else if (const CardDetail* d = detail_of(pr.name);
                                 d && d->atk >= 0 && d->def > 0 && (zc->max_attack != d->atk || zc->max_defense != d->def)) {
                            pr.atk = zc->max_attack; pr.def = zc->max_defense;
                        }
                    }
            prev[k] = std::move(cur);
        }
        pub_prev.clear();
        seen_hand_prev.clear();
        for (int side = 0; side < 2; ++side)
            for (int l = 0; l <= ZONE_FRONT; ++l)
                for (const auto& c : raw.zones[side][l]) {
                    ever.insert(c.id);
                    first_seen.emplace(c.id, frame);
                    if (l != ZONE_DECK) off_deck.insert(c.id);
                    if (side != raw.local_side && l == ZONE_HAND && opp_hand_shown(c)) seen_hand_prev.insert(c.id);
                    const bool opp_covert = side != raw.local_side && (l == ZONE_HQ || l == ZONE_FRONT) && covert_hidden(c);
                    if ((l == ZONE_HQ || l == ZONE_FRONT || l == ZONE_GRAVE) && !opp_covert) {
                        pub_prev.insert(c.id);
                        const std::string sn = strip_variant(c.name);
                        if (sn == "card_unit_magnificent_seven" || sn == "card_event_victory_garden" || sn == "card_event_uss_sullivans"
                            || sn == "card_event_surging_power" || sn == "card_unit_p_38_lightning_home")
                            top_stat_buff[side] = true;
                    }
                }
        for (auto* d : decks) for (const auto& c : *d) { ever.insert(c.id); first_seen.emplace(c.id, frame); }
        // 洗入的牌公开打出后才从“已知在库”里扣除
        for (int k = 0; k < 2; ++k)
            for (auto it = shuffled[k].begin(); it != shuffled[k].end();)
                it = pub_prev.count(it->first) ? shuffled[k].erase(it) : std::next(it);
        primed = true;
        if (!original_set && ever.size() >= 10) { original = ever; original_set = true; }   // 首个有效帧
        // 引擎常量：两次一致的抽牌即定案；出现矛盾则继续观察
        if (front_votes >= 2 && back_votes == 0) top = TOP_FRONT;
        else if (back_votes >= 2 && front_votes == 0) top = TOP_BACK;
        else if (front_votes && back_votes) { top = TOP_UNKNOWN; front_votes = back_votes = 0; }
    }
};
using DeckOrientation = DeckWatch;

// KnownCard 的 cost / atk / def：只有游戏明牌（isRevealed / cardSeen）的牌才带出——明牌的卡面玩家本来就看得到
// （当前费用、卡面攻防）；cost_exact 为真表示读取层已由 buffsFromCards 算出精确花费；未明牌的隐藏区牌一律 -1
struct KnownCard { int32_t id; std::string name; int pos; int cost = -1, atk = -1, def = -1; bool cost_exact = false; };   // pos：距牌库顶第几张（1=顶），-1=未知
static KnownCard known_face(const ZoneCard& c, int pos) {
    return {c.id, c.name, pos, c.eff_cost >= 0 ? c.eff_cost : c.cost, c.max_attack, c.max_defense, c.eff_cost >= 0};
}
// 过滤后的一条动作（动作流 Snapshot.actions → make_tracker_view → TrackerView.actions，见 MAINTENANCE.md“对局动作流”）。
// args 只含按类型解释过的参数（卡牌 id / 位置 / 选项……，值为原文字），动作里的卡牌代码一律不带出；
// subs 是服务器结算的子动作（只有自己的操作有），其中看不到的牌的卡名文字已清空
struct ViewAction {
    int32_t idx = 0, action_id = -1;
    std::string type;            // 完整类型名（缩写已展开），如 XActionPlayCardFromHand
    int side = -1;               // 0 我方 1 对方 -1 未知
    int turn = 0;                // 第几回合：本条及之前的 XActionStartOfTurn 条数（开局 / 调度为 0）
    std::vector<std::pair<std::string, std::string>> args;
    std::vector<MatchSubAction> subs;
};

struct TrackerView {
    Snapshot s;                  // 已过滤
    bool   in_match = false;
    int    mine = 0, opp = 1;    // side 下标
    size_t opp_hand_count = 0;
    int    opp_deck_count = -1;
    int    deck_top = TOP_UNKNOWN;
    // 仅 id、不含卡名
    std::vector<int32_t> opp_all_ids;             // 对方本局全部卡牌（来源判定基线）
    std::vector<int32_t> opp_hand_ids;
    std::vector<int32_t> opp_deck_ids_top_first;  // deck_top 未知时为原始顺序（不给位置）
    // 游戏标记为明牌的隐藏区卡牌：保留卡名（手牌：isRevealed / cardSeen，见 opp_hand_shown）
    std::vector<KnownCard> opp_deck_revealed, opp_hand_revealed, my_deck_revealed;
    // 效果置于牌库顶的确定卡牌（DeckWatch）：距顶位置实时；name 为空 = 玩家不知道是哪张
    std::vector<KnownCard> opp_deck_placed, my_deck_placed;
    // 已知在牌库但位置未知（洗入 / 洗牌后的置顶牌 / 放到库底）：只含有名字的，pos 恒为 -1
    std::vector<KnownCard> opp_deck_shuffled, my_deck_shuffled;
    // 牌库里身材可由公开信息推出的牌（deck_stats_public，如流星）：id → {攻, 防}。我方全部；对方只限玩家已知卡名的
    std::map<int32_t, std::pair<int, int>> deck_stats;
    std::vector<KnownCard> opp_placed_named;      // 对方牌库有名字的置顶记录（含已被抽走的），供手牌记忆
    // 生成者字段（reader 反射到时）：对方手牌 / 牌库里的牌 → 生成它的卡牌 id。只给 id，不含被生成牌的卡名
    std::map<int32_t, int32_t> opp_spawner;
    // 玩家看得到的卡名：双方公开区 + 我方全部牌，用于把生成者 id 解析成卡名
    std::map<int32_t, std::string> visible_names;
    // 对方公开区卡牌的 spawnCardChosen 哈希（0 = 空）：只用“变化时机”定位刚完成开发 / 选择的来源卡
    std::map<int32_t, uint32_t> opp_spawn_sig;
    // 对方手牌里的天气牌 → 系别 WX_*（预报时选择系别的动画是公开的）。只给系别，不含卡名 / 费用档
    std::map<int32_t, int> opp_weather;
    std::vector<ViewAction> actions;              // 本局动作流（已过滤，见 filter_actions）
    // 对方完整开局卡组（卡名 → 张数，不含总部）：只在对局结束（MatchFinished）后给出——游戏在对局结束后可复制对方卡组。
    // 对局进行中恒为空（含对方牌库 / 手牌里的牌，属于隐藏信息）
    std::vector<std::pair<std::string, int>> opp_decklist;
};

static void hide_order(Zone& z) {
    std::sort(z.begin(), z.end(), [](const ZoneCard& a, const ZoneCard& b) {
        return a.name != b.name ? a.name < b.name : a.id < b.id;
    });
    for (auto& c : z) c.slot = -1;
}

// 牌库（权威 DeckCardIDs 顺序）里的明牌及其距顶位置；ordered_ids 输出顶在前的 id 序列
static std::vector<KnownCard> deck_revealed(const Zone& ids, const Zone& zone_deck, int top,
                                            std::vector<int32_t>* ordered_ids) {
    std::vector<KnownCard> out;
    std::vector<const ZoneCard*> order;
    for (const auto& c : ids) order.push_back(&c);
    if (top == TOP_BACK) std::reverse(order.begin(), order.end());
    std::map<int32_t, bool> listed;
    for (size_t i = 0; i < order.size(); ++i) {
        listed[order[i]->id] = true;
        if (ordered_ids) ordered_ids->push_back(order[i]->id);
        if (order[i]->revealed)
            out.push_back(known_face(*order[i], top == TOP_UNKNOWN ? -1 : (int)i + 1));
    }
    for (const auto& c : zone_deck)   // 在牌库区但不在 DeckCardIDs 里的明牌（无位置）
        if (c.revealed && !listed.count(c.id)) out.push_back(known_face(c, -1));
    return out;
}

// 动作流的过滤（make_tracker_view 调用）。visible：玩家看得到卡名的牌（我方全部、双方公开区、对方明牌）。
//  · 类型缩写（对方的操作）展开成完整名；行动方按玩家 id：本地发出的动作（action_id < 0）的玩家是我方，
//    读不到时按回合开始动作的 side 认。回合开始 / 结束按自己的 side 参数认（B-080：对方超时 / 掉线的回合，
//    服务器发来的这两条 player 是我方 id）
//  · 参数按类型取：出牌 card / slot / target、攻击 attacker / target、移到前线 card / slot、手牌选择 card / selected、
//    选牌 card（我方另有 choice）、回合开始 / 结束 side / reason、结束对局 reason / winner_side。
//    其余（两位卡牌代码可还原对方开发选中的卡、对局计时键）一律丢弃
//  · 子动作：键名以 card 开头的卡名文字（cardType / card_type）和 customName* / customJson，只在本条的 cardID 是 visible 时保留
static std::vector<ViewAction> filter_actions(const std::vector<MatchAction>& raw, const char* my_side_text,
                                              const std::set<int32_t>& visible) {
    std::vector<ViewAction> out;
    static const std::pair<const char*, const char*> kCompact[] = {
        {"PC", "XActionPlayCardFromHand"}, {"AC", "XActionAttackCard"}, {"ML", "XActionMoveCardToLine"},
        {"HT", "XActionHandTargetSelected"}, {"CS", "XActionCardToDrawSelected"}};
    int32_t me = 0;
    for (const auto& a : raw) if (a.action_id < 0 && a.player) { me = a.player; break; }
    if (!me)
        for (const auto& a : raw)
            if (a.type == "XActionStartOfTurn")
                for (const auto& kv : a.data) if (kv.name == "side" && kv.text == my_side_text) me = a.player;
    auto arg = [](const MatchAction& a, const char* key) -> std::string {
        for (const auto& kv : a.data) if (kv.name == key) return !kv.text.empty() ? kv.text : kv.value != -1 ? std::to_string(kv.value) : "";
        return "";
    };
    int turn = 0;
    for (const auto& a : raw) {
        ViewAction v;
        v.idx = a.idx; v.action_id = a.action_id; v.type = a.type;
        for (const auto& [c, full] : kCompact) if (a.type == c) v.type = full;
        v.side = !me ? -1 : a.player == me ? 0 : 1;
        if (v.type == "XActionStartOfTurn" || v.type == "XActionEndOfTurn") {
            const std::string sd = arg(a, "side");
            if (sd == "left" || sd == "right") v.side = sd == my_side_text ? 0 : 1;
        }
        if (v.type == "XActionStartOfTurn") ++turn;
        v.turn = turn;
        auto put = [&](const char* name, const char* key) { std::string x = arg(a, key); if (!x.empty()) v.args.push_back({name, x}); };
        const std::string& t = v.type;
        if (t == "XActionPlayCardFromHand") { put("card", "0"); put("slot", "1"); put("target", "2"); }
        else if (t == "XActionAttackCard") { put("attacker", "0"); put("target", "1"); }
        else if (t == "XActionMoveCardToLine") { put("card", "0"); put("slot", "1"); }
        else if (t == "XActionHandTargetSelected") { put("card", "0"); put("selected", "1"); }
        else if (t == "XActionCardToDrawSelected") { put("card", "0"); if (v.side == 0) put("choice", "1"); }
        else if (t == "XActionStartOfTurn" || t == "XActionEndOfTurn") { put("side", "side"); put("reason", "reason"); }
        else if (t == "ActionEndMatch") { put("reason", "reason"); put("winner_side", "winner_side"); }
        else if (t == "XStartOfGame") { put("player", "playerID"); }
        for (const auto& sa : a.subs) {
            MatchSubAction f = sa;
            int32_t cid = -1;
            for (const auto& kv : sa.values) if (kv.name == "cardID") cid = kv.value != -1 ? kv.value : atoi(kv.text.c_str());
            const bool vis = cid > 0 && visible.count(cid);
            if (!vis)
                for (auto& kv : f.values)
                    if ((kv.name.rfind("card", 0) == 0 && kv.text.rfind("card_", 0) == 0) || kv.name.rfind("customName", 0) == 0 || kv.name == "customJson")
                        kv.text.clear();
            v.subs.push_back(std::move(f));
        }
        out.push_back(std::move(v));
    }
    return out;
}

static TrackerView make_tracker_view(const Snapshot& raw_in, int deck_top = TOP_UNKNOWN,
                                     const DeckWatch* watch = nullptr) {
    TrackerView v;
    // 对方场上隐蔽中的单位：先在副本里抹掉卡名 / 身材 / 费用 / 开发哈希，之后的过滤都当它是看不到卡名的公开牌
    const Snapshot* rp = &raw_in;
    Snapshot masked;
    if (raw_in.local_side == 0 || raw_in.local_side == 1) {
        const int opp_lr = raw_in.local_side == 1 ? 0 : 1;
        bool any = false;
        for (int l : {LOC_HQ, LOC_FRONT}) for (const auto& c : raw_in.zones[opp_lr][l]) any |= covert_hidden(c);
        if (any) {
            masked = raw_in;
            for (int l : {LOC_HQ, LOC_FRONT})
                for (auto& c : masked.zones[opp_lr][l])
                    if (covert_hidden(c)) {
                        c.name.clear(); c.max_attack = c.max_defense = -1; c.cost = c.cost_buff = c.eff_cost = -1;
                        c.spawn_sig = 0; c.op_count = -1; c.spawner = -1;
                    }
            rp = &masked;
        }
    }
    const Snapshot& raw = *rp;
    v.s = raw;
    v.deck_top = deck_top;
    v.in_match = (raw.local_side == 0 || raw.local_side == 1);
    v.mine = (raw.local_side == 1) ? 1 : 0;
    v.opp = 1 - v.mine;
    Snapshot& s = v.s;
    if (!v.in_match) {
        // 菜单 / 卡组编辑器里残留的 BaseCardObject 不属于任何对局
        for (auto& side : s.zones) for (auto& z : side) z.clear();
        s.deck_ids_left.clear(); s.deck_ids_right.clear();
        s.battle_log.clear();
        s.actions.clear();
        v.opp_deck_count = 0;
        return v;
    }
    const Zone& opp_ids = (v.opp == 0) ? raw.deck_ids_left : raw.deck_ids_right;
    const Zone& my_ids  = (v.mine == 0) ? raw.deck_ids_left : raw.deck_ids_right;
    if (raw.finished) {   // 对局结束：对方完整卡组（本帧读到的开局套牌 + DeckWatch 累积的，被转换掉的原卡也算）
        std::map<int32_t, std::string> names;
        if (watch) names = watch->start_names[v.opp];
        auto keep = [&](const ZoneCard& c) {
            if (c.id > 0 && !id_generated(c.id) && !c.name.empty() && c.name.rfind("card_location_", 0) != 0) names.emplace(c.id, c.name);
        };
        for (const auto& z : raw.zones[v.opp]) for (const auto& c : z) keep(c);
        for (const auto& c : opp_ids) keep(c);
        std::map<std::string, int> cnt;
        for (const auto& [id, n] : names) ++cnt[n];
        v.opp_decklist.assign(cnt.begin(), cnt.end());
    }
    // 对方：id 基线 + 明牌
    {
        std::map<int32_t, bool> all;
        for (int l = 0; l <= LOC_FRONT; ++l) for (const auto& c : raw.zones[v.opp][l]) all[c.id] = true;
        for (const auto& c : opp_ids) all[c.id] = true;
        for (const auto& [id, _] : all) v.opp_all_ids.push_back(id);
    }
    for (const auto& c : raw.zones[v.opp][LOC_HAND]) {
        v.opp_hand_ids.push_back(c.id);
        if (opp_hand_shown(c)) v.opp_hand_revealed.push_back(known_face(c, -1));
        if (c.spawner > 0) v.opp_spawner[c.id] = c.spawner;
        if (int wx = weather_cat(c.name)) v.opp_weather[c.id] = wx;
    }
    for (const auto& c : opp_ids) if (c.spawner > 0) v.opp_spawner[c.id] = c.spawner;
    for (const auto& c : raw.zones[v.opp][LOC_DECK]) if (c.spawner > 0) v.opp_spawner[c.id] = c.spawner;
    for (int side = 0; side < 2; ++side)
        for (int l : {LOC_HQ, LOC_FRONT, LOC_GRAVE})
            for (const auto& c : raw.zones[side][l]) {
                if (!c.name.empty()) v.visible_names[c.id] = c.name;
                if (side == v.opp) v.opp_spawn_sig[c.id] = c.spawn_sig;
            }
    for (int l = 0; l <= LOC_FRONT; ++l)
        for (const auto& c : raw.zones[v.mine][l]) if (!c.name.empty()) v.visible_names[c.id] = c.name;
    for (const auto& c : my_ids) if (!c.name.empty()) v.visible_names[c.id] = c.name;
    v.opp_deck_revealed = deck_revealed(opp_ids, raw.zones[v.opp][LOC_DECK], deck_top, &v.opp_deck_ids_top_first);
    std::vector<int32_t> my_top_first;
    v.my_deck_revealed  = deck_revealed(my_ids,  raw.zones[v.mine][LOC_DECK], deck_top, &my_top_first);
    // 置顶记录：只取插入端 == 牌库顶、仍在牌库中的牌，位置按当前顺序
    if (watch && deck_top != TOP_UNKNOWN) {
        auto placed_for = [&](int side, const std::vector<int32_t>& top_first, std::vector<KnownCard>& out) {
            for (size_t i = 0; i < top_first.size(); ++i) {
                auto it = watch->placed[side].find(top_first[i]);
                if (it != watch->placed[side].end() && it->second.end == deck_top)
                    out.push_back({top_first[i], it->second.name, (int)i + 1});
            }
        };
        placed_for(v.opp, v.opp_deck_ids_top_first, v.opp_deck_placed);
        placed_for(v.mine, my_top_first, v.my_deck_placed);
    }
    // 牌库里身材可由公开信息推出的牌：先查权威 DeckCardIDs，再查牌库区。
    //  · 流星复制（deck_stats_public）：始终保留卡面攻防
    //  · 我方牌库：未发生“牌库顶部分增益”（top_stat_buff）时，整库统一增益（国民服役 / 专家步兵团 / M3 李等）与回库单位的身材不涉及隐藏牌序；
    //    已知置顶位置（my_deck_placed）的牌位置已知，也保留变化后的身材
    //  · 对方牌库：只限已知卡名的明牌 / 置顶牌（仍在牌库中且位置确定），以及洗入时已定格身材的记录（shuffled.atk/def）
    auto stats_of = [&](int side, int32_t id, bool only_changed) {
        auto take = [&](const ZoneCard& c) {
            if (c.id != id || c.max_attack < 0 || c.max_defense <= 0) return false;
            if (only_changed) {
                const CardDetail* d = detail_of(c.name);
                if (!d || d->atk < 0 || d->def <= 0 || (c.max_attack == d->atk && c.max_defense == d->def)) return true;
            }
            v.deck_stats[id] = {c.max_attack, c.max_defense};
            return true;
        };
        for (const auto& c : (side == v.mine ? my_ids : opp_ids)) if (take(c)) return;
        for (const auto& c : raw.zones[side][LOC_DECK]) if (take(c)) return;
    };
    const bool my_uniform_ok = !watch || !watch->top_stat_buff[v.mine];
    for (const auto& c : my_ids)
        if (deck_stats_public(c.name)) stats_of(v.mine, c.id, false);
        else if (my_uniform_ok) stats_of(v.mine, c.id, true);
    for (const auto& c : raw.zones[v.mine][LOC_DECK])
        if (deck_stats_public(c.name)) stats_of(v.mine, c.id, false);
        else if (my_uniform_ok) stats_of(v.mine, c.id, true);
    for (const auto& kc : v.opp_deck_revealed) stats_of(v.opp, kc.id, !deck_stats_public(kc.name));
    if (watch) {
        // 有名字、但不在“牌库顶按顺序”里的已知牌库牌：
        //  · 洗入：玩家看不到它何时被抽走，所以不按 id 是否仍在牌库过滤（DeckWatch 在它公开打出后才移除）；
        //    我方牌库内容本来可见，按实际在库过滤
        //  · 库底置顶 / 方向未识别时的置顶：位置确定，按实际在库过滤
        auto shuffled_for = [&](int side, const std::vector<int32_t>& top_first,
                                const std::vector<KnownCard>& on_top, std::vector<KnownCard>& out) {
            std::set<int32_t> in_deck(top_first.begin(), top_first.end()), top;
            for (const auto& kc : on_top) top.insert(kc.id);
            auto take = [&](const std::map<int32_t, PlacedRec>& m, bool need_in_deck) {
                for (const auto& [id, pr] : m)
                    if (!pr.name.empty() && (!need_in_deck || in_deck.count(id)) && !top.count(id)) {
                        out.push_back({id, pr.name, -1}); top.insert(id);
                    }
            };
            take(watch->shuffled[side], side == v.mine);
            take(watch->placed[side], true);
        };
        shuffled_for(v.opp, v.opp_deck_ids_top_first, v.opp_deck_placed, v.opp_deck_shuffled);
        shuffled_for(v.mine, my_top_first, v.my_deck_placed, v.my_deck_shuffled);
        for (const auto& kc : v.my_deck_placed) if (!kc.name.empty()) stats_of(v.mine, kc.id, !deck_stats_public(kc.name));
        for (const auto& kc : v.opp_deck_placed) if (!kc.name.empty()) stats_of(v.opp, kc.id, !deck_stats_public(kc.name));
        for (const auto& kc : v.opp_deck_shuffled) {
            auto it = watch->shuffled[v.opp].find(kc.id);
            if (it != watch->shuffled[v.opp].end() && it->second.atk >= 0 && it->second.def > 0)
                v.deck_stats[kc.id] = {it->second.atk, it->second.def};
            else if (deck_stats_public(kc.name))
                stats_of(v.opp, kc.id, false);
            else if (watch->placed[v.opp].count(kc.id))
                stats_of(v.opp, kc.id, true);
        }
        // 只有位置确定的置顶牌被抽走后才认得（洗入的牌被抽走玩家无从得知）
        for (const auto& [id, pr] : watch->placed[v.opp])
            if (!pr.name.empty()) v.opp_placed_named.push_back({id, pr.name, -1});
    }
    // 显示层伤害条目：只留玩家看得到的牌（双方公开区、我方的牌）；攻击者看不到时抹掉
    {
        std::set<int32_t> seen_ids;
        for (int l = 0; l <= LOC_FRONT; ++l) for (const auto& c : raw.zones[v.mine][l]) seen_ids.insert(c.id);
        for (const auto& c : my_ids) seen_ids.insert(c.id);
        for (int l : {LOC_HQ, LOC_FRONT, LOC_GRAVE}) for (const auto& c : raw.zones[v.opp][l]) seen_ids.insert(c.id);
        std::vector<DamageEntry> keep;
        for (auto e : s.damage) {
            if (!seen_ids.count(e.id)) continue;
            if (e.attacker > 0 && !seen_ids.count(e.attacker)) e.attacker = -1;
            keep.push_back(std::move(e));
        }
        s.damage = std::move(keep);
        // 动作流：对方明牌（手牌 / 牌库里玩家认得的）也算看得到
        for (const auto* lst : {&v.opp_hand_revealed, &v.opp_deck_revealed}) for (const auto& kc : *lst) seen_ids.insert(kc.id);
        // 我方效果洗入 / 放进对方牌库、玩家知道是哪张的牌（对方牌库窗里本来就列出）：子动作里的卡名也保留（B-060）
        for (const auto* lst : {&v.opp_deck_shuffled, &v.opp_deck_placed})
            for (const auto& kc : *lst) if (!kc.name.empty()) seen_ids.insert(kc.id);
        v.actions = filter_actions(raw.actions, v.mine == 0 ? "left" : "right", seen_ids);
        s.actions.clear();
    }
    // 对方手牌：只留张数
    v.opp_hand_count = s.zones[v.opp][LOC_HAND].size();
    s.zones[v.opp][LOC_HAND].clear();
    // 对方牌库：只留张数（优先用 GS 的计数）
    int opp_deck_gs = (v.opp == 0) ? raw.deck_left : raw.deck_right;
    v.opp_deck_count = opp_deck_gs >= 0 ? opp_deck_gs
                     : (int)std::max(opp_ids.size(), raw.zones[v.opp][LOC_DECK].size());
    s.zones[v.opp][LOC_DECK].clear();
    (v.opp == 0 ? s.deck_ids_left : s.deck_ids_right).clear();
    // 对方未知牌区：丢弃
    for (int l = LOC_FRONT + 1; l < 8; ++l) s.zones[v.opp][l].clear();  // 语义区仅 0..4
    // 我方牌库：去顺序
    hide_order(s.zones[v.mine][LOC_DECK]);
    hide_order(v.mine == 0 ? s.deck_ids_left : s.deck_ids_right);
    return v;
}

// 战斗日志里有没有一条 type 类型、受影响的牌包含 id 的条目（inst 非空时要求发起者为 *inst，-1 = 不限）。
// 类型由 BP_History_C.ActionToBattleLogs 按服务器动作给出（见 MAINTENANCE.md“战斗日志”）
static bool log_lists(const Snapshot& s, const char* type, int32_t id, int32_t inst = -1) {
    for (const auto& e : s.battle_log)
        if (e.type == type && (inst < 0 || e.inst == inst)
            && std::find(e.affected.begin(), e.affected.end(), id) != e.affected.end()) return true;
    return false;
}

