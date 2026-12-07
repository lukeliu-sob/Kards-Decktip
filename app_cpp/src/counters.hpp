// app_cpp/src/counters.hpp — 局内计数：盟国、场攻、起义、七十三联队、上一个阵亡、乌拉尔类、反制提示、坟场
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- 局内计数（悬浮窗用）
// 只读已过滤的 TrackerView / MatchTracker（以及轮询线程维护的 g_rec 费用 / 总部血量），调用方持 g_app.mtx。

// EFactionEnum → 卡牌数据里的国家名
static const char* faction_zh(int f) {
    static const char* K[] = {"", "德国", "英国", "日本", "苏联", "美国", "法国", "意大利", "波兰", "芬兰", "澳新", "", "中立"};
    return f >= 1 && f <= 12 ? K[f] : "";
}
// 对方盟国：对局开始时不公开。对方开局套牌里（id < 1000 且在套牌基线内）第一张公开 / 明牌的
// 非主国、非中立卡牌给出盟国；之后对这个国家的套牌卡逐张计数（构筑里盟国牌至多 12 张）。
// 局内生成的牌不算（效果可以给出任何国家的牌）。不使用 Snapshot.ally_faction（那是隐藏信息）。
struct AllyInfo {
    std::string main;            // 对方主国（空 = 未知）
    std::string ally;            // 空 = 尚未打出盟国牌
    int seen = 0;                // 已见到的盟国套牌张数（每个实例 id 一张）
};
static const int ALLY_MAX = 12;
static AllyInfo opp_ally_info(const TrackerView& v, const MatchTracker& tr) {
    AllyInfo a;
    if (!v.in_match) return a;
    a.main = faction_zh(v.s.main_faction[v.opp]);
    if (a.main.empty())                                   // 没反射到主国：取对方总部卡的国家
        for (const auto& c : v.s.zones[v.opp][LOC_HQ])
            if (is_hq_card(c.name)) if (const CardDetail* d = detail_of(c.name)) if (d->nation[0]) { a.main = d->nation; break; }
    if (a.main.empty()) return a;
    std::map<std::string, int> cnt;
    for (const auto& [id, name] : tr.known_name) {
        if (id_generated(id) || name.empty() || is_hq_card(name)) continue;
        if (tr.baseline_set && !std::binary_search(tr.baseline.begin(), tr.baseline.end(), id)) continue;
        const CardDetail* d = detail_of(name);
        if (!d || !d->nation[0] || a.main == d->nation || !strcmp(d->nation, "中立")) continue;
        cnt[d->nation]++;
    }
    for (const auto& [nat, n] : cnt)                     // 正常只有一个国家；异常时取张数最多的
        if (n > a.seen) { a.ally = nat; a.seen = n; }
    return a;
}

// 场上能打到敌方总部的攻击力（side：Snapshot 下标）。规则：前线上的单位都能攻击总部；
// 己方支援线（总部区）里只有火炮 / 战斗机 / 轰炸机能打到总部，步兵 / 坦克要先移上前线（移动后本回合不能攻击）。
// 攻击力取 maxAttack（含增益），没有时取卡面。不计守护 / 压制 / 烟幕等，作为下回合的上限参考。
struct BoardThreat { int total = 0, front = 0, ranged = 0, units = 0; };
static BoardThreat board_threat(const TrackerView& v, int side) {
    BoardThreat t;
    if (!v.in_match) return t;
    for (int loc : {LOC_FRONT, LOC_HQ})
        for (const auto& c : v.s.zones[side][loc]) {
            if (c.name.empty() || is_hq_card(c.name)) continue;
            const CardDetail* d = detail_of(c.name);
            const char* type = d ? d->type : "";
            if (!strcmp(type, "指令") || !strcmp(type, "反制")) continue;
            const bool ranged = !strcmp(type, "火炮") || !strcmp(type, "战斗机") || !strcmp(type, "轰炸机");
            if (loc == LOC_HQ && !ranged) continue;
            int atk = c.max_attack >= 0 ? c.max_attack : (d && d->atk >= 0 ? d->atk : 0);
            if (atk <= 0) continue;
            (loc == LOC_FRONT ? t.front : t.ranged) += atk;
            t.total += atk;
            t.units++;
        }
    return t;
}

// 我方手牌 / 牌库里有某张牌（按去掉变体后缀的内部名）
static bool mine_has(const TrackerView& v, const char* stem) {
    auto in = [&](const Zone& z) {
        for (const auto& c : z) if (!c.name.empty() && strip_variant(c.name) == stem) return true;
        return false;
    };
    return in(v.s.zones[v.mine][LOC_HAND]) || in(v.s.zones[v.mine][LOC_DECK])
        || in(v.mine == 0 ? v.s.deck_ids_left : v.s.deck_ids_right);
}
static bool opp_played(const MatchTracker& tr, const char* stem) {
    for (const auto& gp : tr.opp_groups) if (!gp.name.empty() && strip_variant(gp.name) == stem) return true;
    return false;
}
// 对方主国 / 已公开的盟国是否为某国（盟国未公开时只看主国）
static bool opp_nation(const TrackerView& v, const MatchTracker& tr, const char* nation) {
    AllyInfo a = opp_ally_info(v, tr);
    return a.main == nation || a.ally == nation;
}

// ---- 反制提示：对方手牌里可能有、且对方剩余指挥点够触发的反制
// 实测（对局记录）：反制放下时不扣费，内存里仍在对方手牌区；触发时才从剩余指挥点里扣它当前的花费，直接从手牌进弃牌区
// （权杖号触发时对方 4 → 2，戈登高地人团选中设为 0 费的权杖号在只剩 1 费时照样触发）。所以在我方回合，对方手牌里
// 每张可能是反制的牌，当前花费 ≤ 对方剩余指挥点才可能触发。剩余指挥点取游戏界面显示的值（ui_kredits_enemy：
// 对方回合结束后停在剩下的值上）。可能是哪些反制：
//   · 卡名未知的开局套牌 → 主国 + 已公开盟国在卡池里的反制（kCounterCards；reserved 的只在预备模式）；
//   · 卡名已知（明牌 / 公开后回手）的反制；
//   · 局内生成的牌：来源有候选表的（开发 / 加入手牌 / 转换结果）只取表里的反制，否则按卡池算
// 花费 = 卡面 + 这张牌受到的改费（MatchTracker::opp_hand_mods / opp_deck_mods，筛选条件按反制本身判断）。
// 不确定是否作用到这张的（随机 1 张 / 接入前发生的）只算减费、不算加费：列出的是“可能”触发的
struct CounterOpt {
    std::string name;
    int base = -1, cost = -1;            // 卡面花费 / 对方手里这张最低可能的花费
    int max_cost = -1;                   // 对方手里这张最高可能的花费（排除时要求剩余指挥点够这个数）
    std::wstring why;                    // 已排除的理由
    std::vector<std::string> by;         // 改过它花费的来源卡（去重；减费让它进入可触发范围）
    bool known = false;                  // 对方手里确定有（明牌 / 公开后回手）
    std::string gen_src;                 // 只可能来自这张牌的衍生（不在对方国家的卡池里）
};
struct CounterInfo {
    bool relevant = false;               // 我方回合、对方手里可能有反制、剩余指挥点够触发其中之一（或本回合排除过）
    int kredits = -1;                    // 对方剩余指挥点（-1 = 没读到，不按费用筛）
    std::vector<std::string> nations;    // 卡池里有反制的对方国家（主国 / 已公开盟国）
    bool ally_unknown = false;           // 对方盟国还没公开（可能还有盟国的反制）
    int hand_n = 0;                      // 对方手牌里可能是反制的张数
    std::vector<CounterOpt> opts;        // 够触发的，按花费 → 卡名
    std::vector<CounterOpt> excluded;    // 本回合按我方操作排除的（MatchTracker::track_counter_turn）
    int over = 0;                        // 可能在手里、但剩余指挥点不够触发的种数
};
// 反制提示的次级开关：按我方本回合操作排除（实验性功能，设置页“可能的反制”下方开关，存 overlay.ini 的 counter_exclude）。
// 关掉时 MatchTracker 照常记录时机，只是不排除；重新打开立即生效
static std::atomic<bool> g_cm_exclude{true};
// 对方牌库窗的次级开关：列出“牌库情报”一段（复制 / 开发对方卡组时看到的牌；存 overlay.ini 的 opp_intel）
static std::atomic<bool> g_opp_intel{true};
static bool is_counter_card(const std::string& name) {
    const CardDetail* d = detail_of(name);
    return d && !strcmp(d->type, "反制");
}
// 卡名对应的 EFactionEnum（faction_zh 的反查）
static int faction_of_zh(const std::string& zh) {
    for (int f = 1; f <= 12; ++f) if (!zh.empty() && zh == faction_zh(f)) return f;
    return -1;
}
// 卡池里某国的反制（按卡名）
static std::vector<std::string> counter_pool(int faction, bool reserve) {
    std::vector<std::string> out;
    for (size_t i = 0; i < kCounterCardsCount; ++i) {
        const CounterCard& c = kCounterCards[i];
        if (c.id[0] && c.faction == faction && (reserve || !c.reserved)) out.push_back(c.id);
    }
    return out;
}
// 一张对方手牌如果是反制 cm（卡面 base），它当前可能的花费：
//  · want_max = false（可触发下限）：不确定的改费只算减费，场上压制状态未知的光环只算可能降费的；
//  · want_max = true（反制排除上限）：不确定的改费只算加费，场上可能生效的加费光环一并计入，避免误排除。
static int counter_cost(const MatchTracker& tr, int32_t id, const std::string& cm, int base, std::vector<std::string>& by,
                        bool want_max = false, const TrackerView* v = nullptr) {
    (void)base;
    int c = tr.opp_cost_fix(id, cm, -1, &by, nullptr, false, want_max);
    if (!v || c < 0) return c;
    const CardDetail* d = detail_of(cm);
    const bool non_brit = d && strcmp(d->nation, "英国") != 0;
    auto push_by = [&](const std::string& s) {
        if (std::find(by.begin(), by.end(), s) == by.end()) by.push_back(s);
    };
    bool opp_big_red = false;
    int tax = 0;
    for (int l : {LOC_HQ, LOC_FRONT}) {
        for (const auto& u : v->s.zones[v->mine][l])
            if (strip_variant(u.name) == "card_unit_a6m3_zeke") { tax += 2; if (want_max) push_by(u.name); }
        for (const auto& u : v->s.zones[v->opp][l]) {
            const std::string sn = strip_variant(u.name);
            if (sn == "card_unit_big_red_one") opp_big_red = true;
            else if (non_brit && sn == "card_unit_layforce") { tax += 1; if (want_max) push_by(u.name); }
            else if (non_brit && sn == "card_unit_raf_mustang") { tax += 2; if (want_max) push_by(u.name); }
        }
    }
    if (opp_big_red) {
        if (!want_max && c > 4) { c = 4; push_by("card_unit_big_red_one"); }
        else if (want_max && c < 4) { c = 4; push_by("card_unit_big_red_one"); }
    }
    if (want_max && tax > 0) c += tax;
    return c;
}
static CounterInfo counter_info(const TrackerView& v, const MatchTracker& tr) {
    CounterInfo ci;
    if (!v.in_match || v.s.turn < 1) return ci;
    if (v.s.pregame_state >= 0 && v.s.pregame_state < 4) return ci;   // 调度阶段
    if (v.s.local_turn == 0) return ci;                                // 对方回合：对方的反制不会触发
    // 对方国家：主国（公开）+ 已公开的盟国
    AllyInfo a = opp_ally_info(v, tr);
    int fac[2] = {v.s.main_faction[v.opp] > 0 ? v.s.main_faction[v.opp] : faction_of_zh(a.main), faction_of_zh(a.ally)};
    ci.ally_unknown = !a.main.empty() && a.ally.empty();
    const bool reserve = g_reserve_mode.load();
    std::vector<std::string> pool;
    for (int f : fac) {
        if (f <= 0) continue;
        auto p = counter_pool(f, reserve);
        if (!p.empty()) ci.nations.push_back(faction_zh(f));
        pool.insert(pool.end(), p.begin(), p.end());
    }
    ci.kredits = v.s.ui_kredits_enemy;
    std::map<std::string, CounterOpt> best;
    auto consider = [&](const HandSlot& h, const std::string& cm, bool known, const std::string& gsrc) {
        const CardDetail* d = detail_of(cm);
        if (!d || d->cost < 0) return;
        std::vector<std::string> by, by_max;
        int c = counter_cost(tr, h.id, cm, d->cost, by, false, &v);
        int cmax = counter_cost(tr, h.id, cm, d->cost, by_max, true, &v);
        if (known && h.cost_exact && h.cost >= 0) c = cmax = h.cost;
        auto it = best.find(cm);
        if (it == best.end()) {
            CounterOpt o; o.name = cm; o.base = d->cost; o.cost = c; o.max_cost = cmax; o.by = by; o.known = known; o.gen_src = gsrc;
            best.emplace(cm, o);
            return;
        }
        CounterOpt& o = it->second;
        if (c < o.cost) { o.cost = c; o.by = by; }
        o.max_cost = std::max(o.max_cost, cmax);
        o.known |= known;
        if (o.gen_src != gsrc) o.gen_src.clear();          // 卡池里也可能有：不再只算衍生
    };
    for (const HandSlot& h : opp_hand_slots(v, tr)) {
        std::vector<std::string> cands;
        std::string gsrc;
        bool known = false, any = true;                     // any：按对方国家的卡池算
        if (!h.name.empty()) { known = true; any = false; if (is_counter_card(h.name)) cands.push_back(h.name); }
        else if (h.gen && !h.src.empty()) {
            std::vector<std::string> all = h.conv ? conv_into(conv_of(h.src)) : gen_cands(gen_any(h.src));
            if (!all.empty()) {
                any = false; gsrc = h.src;
                for (const auto& c : all) if (is_counter_card(c)) cands.push_back(c);
            }
        }
        if (any) cands = pool;
        if (cands.empty()) continue;
        ++ci.hand_n;
        for (const auto& c : cands) consider(h, c, known, any ? std::string() : gsrc);
    }
    // 本回合按我方操作排除（实验性，g_cm_exclude）：已触发过的；某次时机发生时对方剩余指挥点够它最高可能的花费、却没触发的
    const bool excl = g_cm_exclude.load();
    for (auto& [nm, o] : best) {
        if (!excl) {}
        else if (tr.cm_fired_now(nm)) { o.why = L"本回合已触发"; ci.excluded.push_back(o); continue; }
        else if (const auto* e = tr.cm_excluded(nm, o.max_cost)) {
            o.why = std::wstring(CMT_ZH[e->trig]) + L"未触发 · 当时剩 " + std::to_wstring(e->kr) + L" 费";
            ci.excluded.push_back(o);
            continue;
        }
        if (ci.kredits >= 0 && o.cost > ci.kredits) { ++ci.over; continue; }
        ci.opts.push_back(o);
    }
    std::sort(ci.opts.begin(), ci.opts.end(), [](const CounterOpt& x, const CounterOpt& y) {
        if (x.known != y.known) return x.known;
        if (x.cost != y.cost) return x.cost < y.cost;
        return zh_of(x.name) < zh_of(y.name);
    });
    ci.relevant = !ci.opts.empty() || !ci.excluded.empty();
    return ci;
}

// 起义：“对所有单位造成等同于本局对战此前被消灭的波兰单位数的伤害”——双方被消灭的波兰单位都算
struct UprisingInfo {
    bool relevant = false;       // 我方手牌 / 牌库有起义，或对方是波兰（主国 / 已公开盟国）或打出过起义
    int total = 0, side[2] = {0, 0};   // 0 我方 1 对方
};
static UprisingInfo uprising_info(const TrackerView& v, const MatchTracker& tr) {
    UprisingInfo u;
    if (!v.in_match) return u;
    for (const auto& du : tr.dead) {
        const CardDetail* d = du.name.empty() ? nullptr : detail_of(du.name);
        if (!is_unit_detail(d) || strcmp(d->nation, "波兰")) continue;
        u.total++;
        u.side[du.side == v.mine ? 0 : 1]++;
    }
    u.relevant = mine_has(v, "card_event_uprising") || opp_played(tr, "card_event_uprising") || opp_nation(v, tr, "波兰");
    return u;
}

// 我方场上（支援阵线 + 前线）有某张牌
static bool mine_on_board(const TrackerView& v, const char* stem) {
    for (int z : {LOC_HQ, LOC_FRONT})
        for (const auto& c : v.s.zones[v.mine][z]) if (!c.name.empty() && strip_variant(c.name) == stem) return true;
    return false;
}

// 上一个被消灭的友方单位：荣誉称号 / 特殊增援 / KV-85 用“上 1 个被消灭的友方单位”，伊尔-10 用“上 1 个被消灭的友方陆军”。
// 卡名只取玩家见过的（MatchTracker.dead 的 name）；单位都是在场上被消灭的，正常都有卡名
static const char* const kLastDeadCards[] = {"card_event_honorifics", "card_event_special_reinforcements", "card_unit_kv_85",
                                             "card_unit_ilyushin_10"};
static bool is_ground_detail(const CardDetail* d) {      // 陆军 = 步兵 / 坦克 / 火炮（空军 = 战斗机 / 轰炸机）
    return d && (!strcmp(d->type, "步兵") || !strcmp(d->type, "坦克") || !strcmp(d->type, "火炮"));
}
struct LastDeadInfo {
    bool relevant = false;       // 我方：手牌 / 牌库 / 场上有上述牌；对方：苏联（主国 / 已公开盟国）或打出过
    int count = 0;               // 本局（接入后）被消灭的友方单位数
    int32_t id = -1; std::string name; int turn = -1;       // 上一个单位；id -1 = 还没有；name 空 = 卡名未知
    int32_t gid = -1; std::string gname; int gturn = -1;    // 上一个陆军；gid == id 表示同一个
    bool ground_unsure = false;  // 上一个陆军之后还有卡名未知的单位被消灭（它可能才是上一个陆军）
};
static LastDeadInfo last_dead_info(const TrackerView& v, const MatchTracker& tr, int side) {
    LastDeadInfo L;
    if (!v.in_match) return L;
    for (const auto& du : tr.dead) {
        if (du.side != side) continue;
        const CardDetail* d = du.name.empty() ? nullptr : detail_of(du.name);
        if (!du.name.empty() && !is_unit_detail(d)) continue;
        L.count++;
        L.id = du.id; L.name = du.name; L.turn = du.turn;
        if (du.name.empty()) { if (L.gid >= 0) L.ground_unsure = true; continue; }
        if (is_ground_detail(d)) { L.gid = du.id; L.gname = du.name; L.gturn = du.turn; L.ground_unsure = false; }
    }
    if (side == v.mine) {
        for (const char* c : kLastDeadCards) L.relevant = L.relevant || mine_has(v, c) || mine_on_board(v, c);
    } else {
        L.relevant = opp_nation(v, tr, "苏联");
        for (const char* c : kLastDeadCards) L.relevant = L.relevant || opp_played(tr, c);
    }
    return L;
}

// 隐蔽（B-061）：对方场上当前隐蔽中的单位（背面朝上，卡名看不到）。位置 = 所在阵线里第几个单位（按游戏的格位顺序，
// 不含总部）；回合数 = 部署后已结束的对方回合数（部署那一回合结束算 1）。接入前就在场的不知道何时部署，按接入时算、只给下限
struct CovertUnit {
    int32_t id = -1;
    int loc = LOC_HQ;            // LOC_HQ 支援阵线 / LOC_FRONT 前线
    int pos = 0, of = 0;         // 阵线里第几个单位（1 起）/ 该阵线上对方单位数
    int since = -1;              // 首次见到的游戏回合；-1 = 接入前就已在场
    int turns = 0;               // 已结束的对方回合数（since = -1 时从接入回合起算，是下限）
    bool at_least = false;       // turns 只是下限
};
struct CovertInfo {
    bool relevant = false;       // 对方场上有隐蔽中的单位
    bool supported = true;       // 读得到隐蔽状态
    std::vector<CovertUnit> units;
};
static CovertInfo covert_info(const TrackerView& v, const MatchTracker& tr) {
    CovertInfo C;
    if (!v.in_match) return C;
    const Snapshot& s = v.s;
    C.supported = s.covert_supported;
    // 回合 u 的行动方（左右下标）；先手方没读到时返回 -1
    const int first = s.starting_side == 1 || s.starting_side == 2 ? s.starting_side - 1 : -1;
    auto opp_ended = [&](int from) {          // [from, 当前回合) 里对方的回合数（当前回合还没结束，不算）
        int n = 0;
        for (int u = std::max(1, from); u < s.turn; ++u)
            if (first < 0 ? true : (((u & 1) ? first : 1 - first) == v.opp)) ++n;
        return first < 0 ? (n + 1) / 2 : n;   // 不知道先手：按一半估
    };
    for (int l : {LOC_HQ, LOC_FRONT}) {
        std::vector<const ZoneCard*> units;
        for (const auto& c : s.zones[v.opp][l]) if (!is_hq_card(c.name)) units.push_back(&c);
        std::sort(units.begin(), units.end(), [](const ZoneCard* a, const ZoneCard* b) { return a->slot < b->slot; });
        for (size_t i = 0; i < units.size(); ++i) {
            auto it = tr.covert.find(units[i]->id);
            if (it == tr.covert.end() || !covert_hidden(*units[i])) continue;
            CovertUnit u;
            u.id = units[i]->id; u.loc = l; u.pos = (int)i + 1; u.of = (int)units.size();
            u.since = it->second.since;
            u.at_least = u.since < 0;
            u.turns = opp_ended(u.since >= 0 ? u.since : tr.attach_turn);
            C.units.push_back(u);
        }
    }
    C.relevant = !C.units.empty();
    return C;
}

// 乌拉尔类卡牌：消灭 1 个友方单位，随机加入 1 个花费相关的单位——乌拉尔工厂（+1 同国单位）/ 红色旗帜（+2 同国单位）/
// 改装（坦克 → +3 同国坦克）/ 同仇敌忾（步兵 → 同花费苏联坦克）。规则见 kUpgradeSources。
// 候选（字节码，见 tools/extract_unit_pool.py）：GetAllActiveStaticCards(false, 来源卡是否 reserved) 里国家相同、
// 卡面花费 == 目标花费 + N 的单位，等概率随机。目标花费按卡面花费算（场上实例的 kredits 读出来是 0，见 MAINTENANCE.md）
static const PoolUnit* pool_unit(const std::string& name) {
    auto find = [](const std::string& id) -> const PoolUnit* {
        int lo = 0, hi = (int)kPoolUnitsCount - 1;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            int c = strcmp(kPoolUnits[mid].id, id.c_str());
            if (!c) return &kPoolUnits[mid];
            if (c < 0) lo = mid + 1; else hi = mid - 1;
        }
        return nullptr;
    };
    const PoolUnit* u = find(name);
    return u ? u : find(strip_variant(name));
}
static const UpgradeSource* upgrade_source(const std::string& name) {
    const std::string stem = strip_variant(name);
    for (size_t i = 0; i < kUpgradeSourcesCount; ++i)
        if (name == kUpgradeSources[i].id || stem == kUpgradeSources[i].id) return &kUpgradeSources[i];
    return nullptr;
}
// ETypeEnum → 中文（0 = 任意单位）
static const wchar_t* unit_type_zh(int t) {
    switch (t) { case 3: return L"坦克"; case 4: return L"战斗机"; case 5: return L"轰炸机"; case 6: return L"步兵";
                 case 7: return L"火炮"; default: return L"单位"; }
}
// 国家 + 类型（0 = 任意单位）+ 花费 → 候选单位（按中文名排序）。include_reserved：来源卡 reserved 或预备模式
static std::vector<std::string> upgrade_pool(int faction, int type, int cost, bool include_reserved) {
    // 只为我方场上单位查询；同一组参数结果不变，缓存起来（只在 UI 线程 / 自检里调用）
    static std::map<std::tuple<int, int, int, bool>, std::vector<std::string>> cache;
    auto key = std::make_tuple(faction, type, cost, include_reserved);
    auto hit = cache.find(key);
    if (hit != cache.end()) return hit->second;
    std::vector<std::string> out;
    for (size_t i = 0; i < kPoolUnitsCount; ++i) {
        const PoolUnit& u = kPoolUnits[i];
        if (u.active && u.faction == faction && (!type || u.type == type) && u.cost == cost && (include_reserved || !u.reserved))
            out.push_back(u.id);
    }
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        const std::string za = zh_of(a), zb = zh_of(b);
        return za != zb ? za < zb : a < b;
    });
    cache[key] = out;
    return out;
}
struct UpgradeTarget {
    int32_t id; std::string name;
    bool front = false;          // 在前线（否则在支援阵线）
    int cost = -1;               // 结算用的花费：卡面花费（手牌里的减费 / 光环不算）+ 自身效果加的费；-1 = 不在单位表里
    int extra = 0;               // 自身效果加的费（豹式防磁：行动 n 次 +n(n+1)/2）
    bool cost_unsure = false;    // extra 可能偏少（接入前的行动看不到 / 读不到攻击次数）
    std::wstring nation;         // 候选的国家（中文，显示用）
    std::vector<std::string> cands;
};
struct UpgradeSection {
    std::string src; int delta = 0;
    int faction = -1;            // 候选国家：-1 = 与目标相同
    int result_type = 0, target_type = 0;   // ETypeEnum；0 = 任意单位
    std::vector<UpgradeTarget> targets;     // 只含能被指向的友方单位（类型符合 target_type）
};
struct UpgradeInfo {
    bool relevant = false;       // 我方手牌里有乌拉尔类卡牌
    std::vector<UpgradeSection> secs;   // 手牌里每种来源卡一段（按花费差）
};
static UpgradeInfo upgrade_info(const TrackerView& v, const MatchTracker& tr) {
    UpgradeInfo U;
    if (!v.in_match) return U;
    for (const auto& c : v.s.zones[v.mine][LOC_HAND]) {
        const UpgradeSource* src = c.name.empty() ? nullptr : upgrade_source(c.name);
        if (!src) continue;
        bool dup = false;
        for (const auto& s : U.secs) dup = dup || upgrade_source(s.src) == src;
        if (dup) continue;
        UpgradeSection S;
        S.src = c.name;
        S.delta = src->delta;
        S.faction = src->faction;
        S.result_type = src->result_type;
        S.target_type = src->target_type;
        const bool res = src->reserved || g_reserve_mode.load();
        for (int z : {LOC_HQ, LOC_FRONT})
            for (const auto& u : v.s.zones[v.mine][z]) {
                if (u.name.empty() || is_hq_card(u.name)) continue;
                const PoolUnit* pu = pool_unit(u.name);
                if (!pu && !is_unit_detail(detail_of(u.name))) continue;
                if (S.target_type && (!pu || pu->type != S.target_type)) continue;   // 指向不了（如改装只能指向坦克）
                UpgradeTarget t{u.id, u.name, z == LOC_FRONT};
                if (pu) {
                    auto op = tr.ops.find(u.id);
                    if (op != tr.ops.end()) { t.extra = op->second * (op->second + 1) / 2; t.cost_unsure = tr.ops_unsure.count(u.id) > 0; }
                    t.cost = pu->cost + t.extra;
                    const int fac = S.faction < 0 ? pu->faction : S.faction;
                    t.nation = widen(faction_zh(fac));
                    t.cands = upgrade_pool(fac, S.result_type, t.cost + S.delta, res);
                }
                S.targets.push_back(std::move(t));
            }
        U.secs.push_back(std::move(S));
    }
    std::sort(U.secs.begin(), U.secs.end(), [](const UpgradeSection& a, const UpgradeSection& b) { return a.delta < b.delta; });
    U.relevant = !U.secs.empty();
    return U;
}
// 窗口标题：只列手牌里有的乌拉尔类卡牌（如“乌拉尔工厂”或“乌拉尔工厂 / 红色旗帜”）；超过两张放不下，写张数
static std::wstring upgrade_title(const UpgradeInfo& U) {
    if (U.secs.size() > 2) return L"乌拉尔类卡牌 ×" + std::to_wstring(U.secs.size());
    std::wstring t;
    for (const auto& S : U.secs) t += (t.empty() ? L"" : L" / ") + widen(zh_of(S.src).empty() ? S.src : zh_of(S.src));
    return t.empty() ? L"乌拉尔类卡牌" : t;
}

// 回合 turn 的行动方（左右下标）：先手方走奇数回合；没读到先手方时看 IsLocalClientTurn；都没有返回 -1
static int active_lr(const Snapshot& s, int mine) {
    if ((s.starting_side == 1 || s.starting_side == 2) && s.turn >= 1) {
        int first = s.starting_side - 1;
        return (s.turn & 1) ? first : 1 - first;
    }
    if (s.local_turn >= 0) return s.local_turn ? mine : 1 - mine;
    return -1;
}

// 步兵第七十三联队：“部署：触发上个友方回合开始后所有被消灭的友方单位的亡计”。
// 亡计包括卡面自带的，以及其他牌授予的（远大目标、惩戒、大和号……，见 kDrGrantCards）；战争财使敌方单位失去亡计。
struct DrLine { std::wstring text; std::string src; };   // src 空 = 卡面自带
struct DrEntry { int32_t id; std::string name; int turn; std::vector<DrLine> lines; int extra = 0; };   // extra：额外触发次数（义重如山）
struct DrSummary {
    bool relevant = false;       // 我方：手牌 / 牌库有七十三联队；对方：日本（主国 / 已公开盟国）或打出过
    int side = -1;               // 左右下标
    int from_turn = -1;          // 统计从这一回合开始（含）
    int dead = 0;                // 窗口内被消灭的友方单位（含没有亡计的）
    int pre_attach = 0;          // 接入前被消灭、回合未知的单位（窗口可能覆盖接入前）
    std::vector<DrEntry> rows;   // 有亡计的，消灭顺序
    int triggers = 0;            // 会触发的亡计次数（计入额外触发与步兵第百十四联队）
    bool doubled = false;        // 场上有步兵第百十四联队：友方亡计触发两次
    int matsumoto = 0, oita = 0; // 场上的松本联队 / 大分联队（亡计触发时的额外效果）
    std::vector<std::string> unresolved;   // 目标没识别到的授予（来源卡）
};
static DrSummary deathrattle_summary(const TrackerView& v, const MatchTracker& tr, int side) {
    DrSummary S;
    S.side = side;
    if (!v.in_match) return S;
    const Snapshot& s = v.s;
    const int act = active_lr(s, v.mine);
    // 本方回合中打出：上个友方回合 = 两回合前；对方回合中看：下个友方回合打出时，上个友方回合 = 上一回合
    S.from_turn = std::max(1, (act < 0 || act == side) ? s.turn - 2 : s.turn - 1);
    for (const auto& du : tr.dead) {
        if (du.side != side) continue;
        if (du.turn < 0) { if (tr.attach_turn >= S.from_turn) S.pre_attach++; continue; }
        if (du.turn < S.from_turn || du.name.empty()) continue;
        const CardDetail* d = detail_of(du.name);
        if (!is_unit_detail(d)) continue;
        S.dead++;
        DrEntry e{du.id, du.name, du.turn};
        if (!du.stripped) {
            std::wstring own = own_deathrattle(du.name);
            if (!own.empty()) e.lines.push_back({own, ""});
        }
        for (const auto& gr : du.grants) {
            if (gr.twice) { e.extra++; continue; }
            if (!gr.nation.empty() && gr.nation != d->nation) continue;
            std::wstring t = granted_deathrattle(gr.src);
            if (!t.empty()) e.lines.push_back({t, gr.src});
        }
        for (const auto& z : tr.dr_gen_zero)
            if (z.side == side && id_generated(du.id) && id_gen_turn(du.id) == z.turn && strip_variant(du.name) == "card_unit_zero") {
                std::wstring t = granted_deathrattle(z.src);
                if (!t.empty()) e.lines.push_back({t, z.src});
            }
        if (e.lines.empty()) continue;
        S.rows.push_back(std::move(e));
    }
    for (int loc : {LOC_HQ, LOC_FRONT})
        for (const auto& c : s.zones[side][loc]) {
            const std::string st = strip_variant(c.name);
            if (st == "card_unit_114th_infantry_regiment") S.doubled = true;
            else if (st == "card_unit_matsumoto_regiment") S.matsumoto++;
            else if (st == "card_unit_oita_regiment") S.oita++;
        }
    for (const auto& e : S.rows) S.triggers += (int)e.lines.size() * (1 + e.extra);
    if (S.doubled) S.triggers *= 2;
    for (const auto& u : tr.dr_unresolved) if (u.side == side) S.unresolved.push_back(u.src);
    S.relevant = side == v.mine ? mine_has(v, "card_unit_73rd_infantry_regiment")
                                : opp_played(tr, "card_unit_73rd_infantry_regiment") || opp_nation(v, tr, "日本");
    return S;
}

// ---- 坟场：一方已打出的指令 / 反制、阵亡的单位、弃置的牌、移出对局（含被转换掉）的牌，以及持续生效的总部能力 / 全局改费。
// 弃牌区是公开区；移出对局只列玩家认得卡名的牌（对方隐藏区里不认得的牌消失时不列，也不提示）。
// 类别按进弃牌区之前所在的区（MatchTracker::track_grave）：
//   单位：已被消灭（DestroyedCardsIDs）或从场上进入 → 阵亡；从手牌 / 牌库进入 → 弃置；
//         接入前 / 来历未知 → 战斗日志 discard 列过的为弃置，其余为阵亡
//   指令 / 反制：从牌库进入、或战斗日志 discard 列过（从手牌弃掉）→ 弃置；其余 → 打出
//   不在任何区：被消灭的单位 → 阵亡；从手牌消失的反制（已放下、未触发）不列；其余 → 移出对局
enum GraveCat { GC_PLAYED = 0, GC_DEAD, GC_DISCARD, GC_GONE, GC_COUNT };
static const wchar_t* const GRAVE_CAT_ZH[GC_COUNT] = {L"打出的指令 / 反制", L"阵亡的单位", L"弃置", L"移出对局 / 被转换"};
// 持续生效：只提示“使友方 / 敌方总部获得：“……””的指令（女武神的骑行、跳岛战术、洋基周刊、方面军等），打出后本局一直有效；
// 以及打出时改整片手牌 / 卡组花费的指令（标准弹药、国民服役、前线与家乡、空中侦察、主动声呐……，kCostRules 的 CT_PLAY），
// 改过的牌留在手牌 / 牌库里就一直是改后的花费。其他限时效果（直到回合结束等）与授予单位的能力不提示
// 打出时改整片手牌 / 卡组花费的指令：改了什么（多条用“；”连接）；不是则为空。卡面文字是打出方视角
static std::wstring cost_aura_text(const std::string& name) {
    const CardDetail* d = detail_of(name);
    if (!d || strcmp(d->type, "指令")) return L"";
    std::wstring out;
    for (const CostRule* r : cost_rules_of(name))
        if (r->trig == CT_PLAY) out += (out.empty() ? L"" : L"；") + std::wstring(r->what);
    return out;
}
static bool hq_grant_card(const std::string& name) {
    static std::mutex mu;
    static std::map<std::string, bool> cache;
    std::lock_guard<std::mutex> lk(mu);
    auto hit = cache.find(name);
    if (hit != cache.end()) return hit->second;
    const CardDetail* d = detail_of(name);
    bool ok = false;
    if (d && !strcmp(d->type, "指令")) {
        std::wstring t = widen(d->text);
        size_t nl = t.find(L'\n');
        if (nl != std::wstring::npos) t.resize(nl);                // 之后是关键词说明
        ok =t.find(L"总部获得：“") != std::wstring::npos;
    }
    cache[name] = ok;
    return ok;
}
struct GraveRow {
    std::string name; int cat = GC_PLAYED; int count = 0; int cost = -1;   // cost：卡面花费（-1 = 未知）
    bool gen = false;                    // 局内生成
    std::string src; int how = HOW_TIME; bool exact = false;               // 来源（衍生牌）；conv = true 时为执行转换的卡
    bool conv = false;                   // 被转换掉的原卡
    int turn = -1;                       // 最近一张进入的回合（-1 = 接入前 / 未知）
};
struct AuraRow { std::string name; int count = 0; int turn = -1;         // 持续生效：总部能力 / 全局改费；turn：最近一张打出的回合
                 std::wstring cost;                                        // 全局改费：改了什么（cost_aura_text），总部能力为空
                 int left = -1; };                                         // 全局改费：还受影响的牌数（-1 = 数不清，如对方牌库）
struct GraveInfo {
    bool relevant = false;               // 在对局中
    int total = 0, n[GC_COUNT] = {0, 0, 0, 0};
    std::vector<GraveRow> rows;          // 按类别，类别内按卡面花费从低到高（同费按卡名，套牌在衍生前）
    std::vector<AuraRow> auras;          // 持续生效：使总部获得能力 / 改整片手牌卡组花费的指令（同名合并）
};
static GraveInfo grave_info(const TrackerView& v, const MatchTracker& tr, int side) {
    GraveInfo G;
    if (!v.in_match) return G;
    G.relevant = true;
    const bool mine = side == v.mine;
    std::map<int32_t, std::string> conv_by;      // 被转换掉的原卡 → 执行转换的卡
    for (const auto& [nid, cr] : tr.conv) conv_by[cr.from] = cr.src;
    std::map<std::string, size_t> at;            // 合并键 → rows 下标
    std::map<std::string, size_t> aura_at;
    auto add = [&](int32_t id, const std::string& name, int cat, int turn, bool converted) {
        GraveRow r;
        r.name = name; r.cat = cat; r.turn = turn; r.conv = converted;
        const CardDetail* d = detail_of(name);
        r.cost = d ? d->cost : -1;
        r.gen = mine ? id_generated(id) : tr.origin_of(id) == ORIGIN_GENERATED;   // 基线只有对方的 id；我方按 id 规则
        if (converted) {
            auto cb = conv_by.find(id);
            if (cb != conv_by.end()) { r.src = cb->second; r.how = HOW_CONVERT; r.exact = true; }
        } else if (r.gen) {
            auto cv = tr.conv.find(id);
            auto ms = tr.my_src.find(id);
            auto gr = tr.gen_rec.find(id);
            auto od = tr.order_src.find(id);
            if (cv != tr.conv.end()) { r.src = cv->second.src; r.how = HOW_CONVERT; r.exact = true; }
            else if (mine && ms != tr.my_src.end() && !ms->second.src.empty()) { r.src = ms->second.src; r.how = ms->second.how; r.exact = ms->second.exact; }
            else if (!mine && gr != tr.gen_rec.end() && !gr->second.src.empty()) { r.src = gr->second.src; r.how = gr->second.how; r.exact = gr->second.exact; }
            else if (od != tr.order_src.end()) { r.src = od->second; r.how = HOW_ORDER; r.exact = true; }
        }
        const std::string key = std::to_string(cat) + "|" + name + "|" + (r.gen ? "g" : "d") + (converted ? "c" : "") + "|"
                              + std::to_string(r.how) + (r.exact ? "1" : "0") + "|" + r.src;
        auto it = at.find(key);
        if (it == at.end()) { at[key] = G.rows.size(); r.count = 1; G.rows.push_back(r); }
        else { GraveRow& e = G.rows[it->second]; e.count++; e.turn = std::max(e.turn, turn); }
        G.n[cat]++;
        G.total++;
    };
    // 全局改费还受影响的牌：我方 = 改费记录里由它改过、还在我方手牌 / 牌库的牌；对方手牌 = opp_hand_mods 里它的牌；
    // 对方牌库数不清（-1，一直列出）。0 = 受影响的牌都已离开（打出 / 弃掉 / 回到手牌重置），不再列
    std::set<int32_t> mine_now;
    for (const auto& c : v.s.zones[v.mine][LOC_HAND]) mine_now.insert(c.id);
    for (const auto& c : (v.mine == 0 ? v.s.deck_ids_left : v.s.deck_ids_right)) mine_now.insert(c.id);
    auto cost_left = [&](const std::string& name) {
        int n = 0;
        bool unknown = false;
        for (const CostRule* r : cost_rules_of(name)) {
            if (r->trig != CT_PLAY) continue;
            if ((side == v.mine) != r->enemy) {
                for (const auto& [id, cm] : tr.cmod) if (cm.all.count(name) && mine_now.count(id)) ++n;
                for (const auto& cn : tr.cost_notes) if (cn.src == name) unknown = true;   // 牌库里有说不准的
            } else {
                std::set<int32_t> ids;
                for (const auto& m : tr.opp_hand_mods) if (m.src == name) ids.insert(m.ids.begin(), m.ids.end());
                n += (int)ids.size();
                if (r->scope & CS_DECK) unknown = true;
            }
        }
        return unknown ? -1 : n;
    };
    auto aura = [&](const std::string& name, int turn) {
        auto it = aura_at.find(name);
        if (it != aura_at.end()) { AuraRow& a = G.auras[it->second]; a.count++; a.turn = std::max(a.turn, turn); return; }
        aura_at[name] = G.auras.size();
        const std::wstring ct = cost_aura_text(name);
        G.auras.push_back({name, 1, turn, ct, ct.empty() ? -1 : cost_left(name)});
    };
    auto is_type = [](const CardDetail* d, const char* t) { return d && !strcmp(d->type, t); };
    for (const auto& c : v.s.zones[side][LOC_GRAVE]) {
        if (c.name.empty() || is_hq_card(c.name)) continue;
        auto gr = tr.gv_grave.find(c.id);
        const int from = gr != tr.gv_grave.end() ? gr->second.from : -1;
        const int turn = gr != tr.gv_grave.end() ? gr->second.turn : -1;
        const CardDetail* d = detail_of(c.name);
        const bool converted = tr.converted_from.count(c.id) > 0;
        int cat;
        if (converted) cat = GC_GONE;
        else if (is_unit_detail(d))
            cat = tr.dead_ids[side].count(c.id) || from == LOC_HQ || from == LOC_FRONT
                  || (from < 0 && !log_lists(v.s, "discard", c.id)) ? GC_DEAD : GC_DISCARD;   // 来历未知（接入前）：日志 discard 列过的是弃置
        else cat = from == LOC_DECK || log_lists(v.s, "discard", c.id) ? GC_DISCARD : GC_PLAYED;   // 日志 discard：从手牌弃掉
        add(c.id, c.name, cat, turn, converted);
        if (cat == GC_PLAYED && (hq_grant_card(c.name) || (!cost_aura_text(c.name).empty() && cost_left(c.name)))) aura(c.name, turn);
    }
    for (const auto& [id, r] : tr.gv_gone) {
        if (r.side != side || r.name.empty() || is_hq_card(r.name)) continue;
        const CardDetail* d = detail_of(r.name);
        if (r.from == LOC_HAND && is_type(d, "反制")) continue;   // 放下的反制：离开手牌、不进公开区，触发后才进弃牌区
        const bool converted = tr.converted_from.count(id) > 0;
        add(id, r.name, !converted && tr.dead_ids[side].count(id) ? GC_DEAD : GC_GONE, r.turn, converted);
    }
    std::stable_sort(G.rows.begin(), G.rows.end(), [](const GraveRow& a, const GraveRow& b) {
        if (a.cat != b.cat) return a.cat < b.cat;
        const int ca = a.cost >= 0 ? a.cost : INT_MAX, cb = b.cost >= 0 ? b.cost : INT_MAX;
        if (ca != cb) return ca < cb;
        const std::string za = zh_of(a.name), zb = zh_of(b.name);
        if (za != zb) return za < zb;
        if (a.gen != b.gen) return !a.gen;                         // 同名：开局套牌在前
        return a.count > b.count;
    });
    std::stable_sort(G.auras.begin(), G.auras.end(), [](const AuraRow& a, const AuraRow& b) { return a.turn > b.turn; });
    return G;
}

// ---- 对手卡组（B-089）：导入的对手备选卡组（B-090：可多套、每套可含多变种）里，本局还没用过的牌。
// 只看玩家自己提供的卡组与公开信息：对方主国（总部）、对方盟国（opp_ally_info，绝不读 Snapshot.ally_faction）
// 以及对方已公开的开局套牌（PlayedGroup.from_deck，按实例 id 判定来源，含弃牌区）。
// 单套单变种时直接提示；多套备选时要求对手主国与盟国均一致（纯单国要求尚未公开盟国）且结合已公开牌只剩唯一候选；
// 单套多变种时按已公开的牌排除不兼容变种，只剩唯一变种时才开始提示。
static std::string nation_key_zh(const std::string& key) {
    for (int i = 1; i <= 10; ++i)
        if (key == kNationKeys[i]) return faction_zh(i);
    return std::string();
}
static bool opp_variant_compatible(const OppVariant& var, const std::map<std::string, int>& seen) {
    if (seen.empty()) return true;
    std::map<std::string, int> have;
    for (const auto& [name, n] : var.cards) have[strip_variant(name)] += n;
    int excess = 0;
    for (const auto& [nm, k] : seen) {
        const auto it = have.find(nm);
        const int h = it == have.end() ? 0 : it->second;
        if (k > h) excess += k - h;
    }
    return excess <= var.unknown;
}
struct OppImportRow { std::string name; int left = 0; };
struct OppImportInfo {
    bool active = false;             // 已锁定唯一候选且在对局中
    int selected_decks = 0;          // 当前勾选的备选卡组数
    int matched_count = 0;           // 满足当前公开信息的候选变种数
    int deck_id = 0;                 // 命中的卡组 id（active 时有效）
    int variant_idx = -1;            // 命中的变种下标（active 时有效）
    std::wstring deck_name;
    int total = 0, seen = 0, left = 0;   // 导入张数 / 其中已公开的 / 还没用过的
    std::vector<OppImportRow> rows;  // 还没用过的牌，按费用、卡名
};
static OppImportInfo opp_import_info(const TrackerView& v, const MatchTracker& tr) {
    OppImportInfo o;
    if (!v.in_match) return o;
    std::vector<OppDeck> cands;
    {
        std::lock_guard<std::mutex> lk(g_opp.mtx);
        for (int id : g_opp.actives) {
            const auto it = g_opp.decks.find(id);
            if (it != g_opp.decks.end() && !it->second.variants.empty()) cands.push_back(it->second);
        }
    }
    o.selected_decks = (int)cands.size();
    if (cands.empty()) return o;
    std::map<std::string, int> seen;          // 卡名（去掉变体后缀）→ 已公开的开局套牌张数
    for (const auto& g : tr.opp_groups)
        if (g.from_deck > 0 && !g.name.empty()) seen[strip_variant(g.name)] += g.from_deck;

    const bool direct_single = cands.size() == 1 && cands[0].variants.size() == 1;
    std::vector<std::pair<size_t, size_t>> matched;
    if (direct_single) {
        // 单套单变种：不看已出牌，但已公开的主国 / 盟国不符时不提示（开启“对局后保留备选”后不会对任何对手都弹出）
        const AllyInfo ap = opp_ally_info(v, tr);
        const std::string dm = nation_key_zh(cands[0].main), da = nation_key_zh(cands[0].ally);
        if ((ap.main.empty() || ap.main == dm) && (ap.ally.empty() || ap.ally == da)) matched.push_back({0, 0});
    } else {
        const AllyInfo ally_pub = opp_ally_info(v, tr);
        const bool multi_deck = cands.size() >= 2;
        for (size_t di = 0; di < cands.size(); ++di) {
            const OppDeck& d = cands[di];
            const std::string dm = nation_key_zh(d.main), da = nation_key_zh(d.ally);
            if (multi_deck) {
                if (ally_pub.main.empty() || ally_pub.main != dm) continue;
                if (!da.empty()) {
                    if (ally_pub.ally.empty() || ally_pub.ally != da) continue;
                } else {
                    if (!ally_pub.ally.empty()) continue;
                }
            } else {
                if (!ally_pub.main.empty() && ally_pub.main != dm) continue;
                if (!ally_pub.ally.empty() && ally_pub.ally != da) continue;
            }
            for (size_t vi = 0; vi < d.variants.size(); ++vi)
                if (opp_variant_compatible(d.variants[vi], seen)) matched.push_back({di, vi});
        }
    }
    o.matched_count = (int)matched.size();
    if (matched.size() != 1) return o;

    const OppDeck& d = cands[matched[0].first];
    const size_t vi = matched[0].second;
    const OppVariant& var = d.variants[vi];
    o.active = true;
    o.deck_id = d.id;
    o.variant_idx = (int)vi;
    if (!d.name.empty()) o.deck_name = widen(d.name);
    else {
        const std::string dm = nation_key_zh(d.main), da = nation_key_zh(d.ally);
        o.deck_name = widen(da.empty() ? dm : dm + " + " + da);
    }
    if (d.variants.size() > 1) {
        const std::wstring vl = var.label.empty() ? L"变种 " + std::to_wstring(vi + 1) : widen(var.label);
        o.deck_name = o.deck_name.empty() ? vl : o.deck_name + L" · " + vl;
    }
    for (const auto& [name, n] : var.cards) {
        const auto it = seen.find(strip_variant(name));
        const int s = it == seen.end() ? 0 : std::min(n, it->second);
        o.total += n; o.seen += s;
        if (n - s > 0) o.rows.push_back({name, n - s});
    }
    o.left = o.total - o.seen;
    std::sort(o.rows.begin(), o.rows.end(), [](const OppImportRow& a, const OppImportRow& b) {
        const CardDetail* da = detail_of(a.name); const CardDetail* db = detail_of(b.name);
        const int ca = da ? da->cost : 99, cb = db ? db->cost : 99;
        return ca != cb ? ca < cb : zh_of(a.name) < zh_of(b.name);
    });
    return o;
}
