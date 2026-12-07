// app_cpp/src/recorder.hpp — MatchRecorder：对局记录 jsonl
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- match recorder
// 对局自动记录：逐帧比较【已过滤】的 TrackerView，把卡牌在牌区间的流转写成 JSONL
// （live/matches/<开始时间>.jsonl，每局一个文件，逐帧 flush）。只消费 TrackerView / MatchTracker，
// 与界面同一条信息隔离边界：
//   · 我方：全部牌区带卡名（自己的牌）；牌库只记进出，不记顺序 / 位置
//   · 对方：公开区（总部 / 前线 / 弃牌）带 id 与卡名；隐藏区（手牌 / 牌库）只记张数。
//     隐藏区里的牌不输出 id；例外是玩家看得到的：明牌、曾公开后回到隐藏区的牌，以及局内生成的
//     衍生牌（MatchTracker.gen_hints，id 只编码生成回合，与 snapshot.json 一致）
//   · 牌离开隐藏区进入公开区时记 from = hand / deck（出牌 / 从牌库召出，游戏里都有动画）
// 250ms 采样：同一帧内的多个事件先后无法区分；中间态（打出 → 立即结算）会被合并。
struct MatchRecorder {
    struct St { int side; int loc; std::string name; int slot;            // side：0 我方 1 对方
                int atk = -1, def = -1, atk_count = -1, target = -1;        // 战斗数值：只有公开区 / 我方的牌才填
                int cost = -1;                                              // 我方牌的当前费用（kredits）
                bool covert = false; };                                     // 对方场上隐蔽中的单位（卡名已在隔离层抹掉）
    std::wstring dir;                          // 输出目录；空 = 只写 capture（自检用）
    std::wstring static_dir;                   // 静态卡库顺序文件的目录（B-084，<哈希>.json）；空 = 不写
    std::string so_out;                        // 本局已写出的静态卡库顺序哈希（header 或 static_order 事件）
    std::vector<std::string>* capture = nullptr;
    bool enabled = true;
    // 当前对局
    bool open = false, closed = false;         // closed：本局已写 footer，等换局
    uint64_t key = 0;
    int last_turn = -1, frames = 0;
    long long start_ms = 0;
    std::ofstream file;
    std::map<int32_t, St> state;               // 上一帧每张牌的位置（对方隐藏牌 name 恒为空，除非玩家认得）
    std::map<int32_t, int> missing;            // 连续缺失帧数（单卡读失败 / GC 抖动去抖）
    std::set<int32_t> revealed_out, opp_named_hidden;
    std::map<int32_t, std::string> gen_out;    // 已输出的衍生提示（id → src|name|exact）
    int opp_hand = -1, opp_deck = -1;
    int votes[2][2] = {};                      // [回合奇偶][side]：该奇偶回合里打出牌的次数 → 推断行动方
    // 战斗（下标为 left=0 / right=1，与 Snapshot 一致）
    int mine_lr = 0;
    int prev_hq[2] = {-1, -1};                 // 上一帧 HQ_DamagedThisTurn_*
    int hq_total[2] = {0, 0};                  // 本局累计（只算增量；总部维修不计）
    std::set<int32_t> destroyed_seen[2];
    int winner = 0, finish_wait = 0;           // winnerSide（1 left 2 right）；MatchFinished 后最多等 2s 读胜负
    int hq_max[2] = {-1, -1};                  // 总部卡 maxDefense（开局 20）：估算剩余血量用
    int prev_fatigue[2] = {-1, -1};
    bool played_any = false;                   // 调度判定：出过牌之后不再有调度
    std::set<int32_t> attacked_now;            // 本帧发起攻击的牌（打出事件就不再重复挂目标）
    std::set<int32_t> attacked_turn;           // 本回合已记过攻击的牌（反击推断不重复）
    std::map<int32_t, int32_t> inferred_turn;  // 本回合由反击推断出的攻击：攻击者 → 目标（真实计数随后到达时不重复记）
    int hq_pending[2] = {0, 0};                // 总部已受伤（HQ_DamagedThisTurn 增量）但显示层血量条目还没到的部分
    // 战斗日志条目（log 事件）：条目序号 → {签名, 连续不变的帧数}；签名稳定 LOG_SETTLE 帧才输出（开发结果可能晚几帧写入），
    // 之后再变化就再输出一次（revised）
    struct LogSeen { std::string sig; int stable = 0; std::string out; };
    std::map<int32_t, LogSeen> log_seen;
    static const int LOG_SETTLE = 4;
    // 动作流（action 事件，B-040）：已输出的动作 idx → 签名（类型 | 参数个数 | 子动作个数），子动作补上后再输出一次（revised）
    std::map<int32_t, std::string> act_out;
    std::set<int32_t> act_pre;                  // 开始记录时已有的动作（接入前发生，不再补攻击事件）
    bool act_started = false;
    bool opp_deck_out = false;                  // 已输出 opp_deck（对局结束后的对方完整卡组）
    std::set<int32_t> act_gap;                  // 已报过序号缺口的动作
    std::set<int32_t> act_attack_seen;          // 已按动作流处理过的攻击动作（idx）
    // 攻击去重：(回合, 攻击者) → 只由动作流记下 / 只由逐帧比对记下、还没被另一边认领的次数
    std::map<std::pair<int, int32_t>, int> act_attacks, frame_attacks;
    static bool is_unit_card(const std::string& name) {
        if (const CardDetail* d = detail_of(name)) return d->type[0] && strcmp(d->type, "指令") && strcmp(d->type, "反制");
        return name.rfind("card_unit_", 0) == 0;
    }
    // 费用估算（下标 0 我方 1 对方）。规则：己方第 n 个回合开始时费用槽 = min(n, 12) - KreditSlotsLost，费用回满；
    // 自己回合内打出卡牌扣卡牌费用（我方取手牌里的 kredits，对方取卡牌数据的基础费用）、单位行动扣
    // OperationKreditsSpentThisTurn 的增量、我方放下反制扣反制费用。对方手牌减少却没有公开出牌（多半是反制）
    // 时费用未知，标 uncertain。加费 / 减费效果不建模；ui 为游戏界面显示的值（读得到时），用来核对
    int first_side = -1;
    int kr_est[2] = {-1, -1}, kr_slots[2] = {-1, -1}, kr_prev[2] = {-2, -2}, kr_ui_prev[2] = {-2, -2};
    bool kr_unc[2] = {false, false}, kr_unc_prev[2] = {false, false};
    int prev_op = -1, opp_from_hand = 0;
    int ui_last[2] = {-2, -2}, ui_stable[2] = {0, 0}, frames_since_edge = 0;
    int ui_at_edge[2] = {-2, -2};             // 回合切换那一刻的界面值：界面还停在它上面 = 补满动画没结束
    // 显示层伤害：NewValue 是结算后的血量。键 = (卡牌 id, damageTime)
    std::set<std::pair<int32_t, int64_t>> dmg_seen;
    std::map<int32_t, int> hp_now;             // 最近一次受伤 / 治疗后的血量
    int hq_hp[2] = {-1, -1};                   // 总部精确血量（下标 left / right；有伤害条目后才有）
    int active_side(int t) const {
        if (first_side < 0 || t < 1) return -1;
        return (t % 2 == 1) ? first_side : 1 - first_side;
    }
    int slots_for(int side, int t, const TrackerView& v) const {
        if (first_side < 0 || t < 1) return -1;
        int n = side == first_side ? (t + 1) / 2 : t / 2;
        int lost = v.s.slots_lost[side == 0 ? v.mine : v.opp];
        return std::max(0, std::min(12, std::min(n, 12) - lost));
    }
    // 打出（从手牌）时扣费，返回用到的费用（-1 = 未知 / 不扣）
    int spend_play(int side, int32_t id, const std::string& name, int t) {
        if (active_side(t) != side) return -1;           // 对方回合触发的反制：费用在放下时已付
        int cost = -1;
        if (side == 0) { auto pv = state.find(id); if (pv != state.end()) cost = pv->second.cost; }
        if (cost < 0) { const CardDetail* d = detail_of(name); if (d && d->cost >= 0) cost = d->cost; }
        if (cost < 0) { kr_unc[side] = true; return -1; }
        if (kr_est[side] >= 0) kr_est[side] = std::max(0, kr_est[side] - cost);
        return cost;
    }
    void kredit_lines(const TrackerView& v, int t) {
        ++frames_since_edge;
        for (int side = 0; side < 2; ++side) {
            int ui = side == 0 ? v.s.ui_kredits_mine : v.s.ui_kredits_enemy;
            // 界面值是真值（含加费效果），但回合开始时有 2~4 秒的补满动画：界面值连续两帧不变、
            // 不在补满动画中（行动方回合开始后界面还停在切换时的值，最多 10 秒）、也不在调度阶段时，用它校正估算
            if (ui >= 0 && ui == ui_last[side]) ++ui_stable[side]; else ui_stable[side] = 0;
            ui_last[side] = ui;
            // 实测回合开始时界面可能停在 0，也可能停在上回合剩下的费用上，2~4 秒后才跳到满费
            bool refilling = active_side(t) == side && frames_since_edge < 40 && ui == ui_at_edge[side];
            bool mulligan = v.s.pregame_state >= 0 && v.s.pregame_state < 4;   // 调度阶段界面双方都是 0
            if (ui >= 0 && ui_stable[side] >= 1 && !refilling && !mulligan && kr_est[side] != ui) { kr_est[side] = ui; kr_unc[side] = false; }
            if (kr_est[side] == kr_prev[side] && ui == kr_ui_prev[side] && kr_unc[side] == kr_unc_prev[side]) continue;
            kr_prev[side] = kr_est[side]; kr_ui_prev[side] = ui; kr_unc_prev[side] = kr_unc[side];
            if (kr_est[side] < 0 && ui < 0) continue;
            emit(head("kredits", t) + ",\"side\":\"" + (side ? "opp" : "me") + "\",\"est\":"
                 + (kr_est[side] >= 0 ? std::to_string(kr_est[side]) : "null") + ",\"slots\":"
                 + (kr_slots[side] >= 0 ? std::to_string(kr_slots[side]) : "null") + ",\"ui\":"
                 + (ui >= 0 ? std::to_string(ui) : "null") + (kr_unc[side] ? ",\"uncertain\":true" : "") + "}");
        }
    }
    int mulligan_pending = 0;
    // 调度汇总（mulligan 事件）：开局手牌在调度界面上、退回任何一张之前收集；退回 / 换上取逐张的 mulligan_return / mulligan_draw。
    // 换上的牌不含动作流里抽到我方手里的牌（act_drawn：回合开始抽牌、效果抽牌），否则先手方第 1 回合的抽牌会被算成换上的
    int mull_stage = 0;                        // 0 调度中 · 1 已结束、等换上的牌到齐 · 2 已输出
    int mull_wait = 0;
    std::vector<int32_t> mull_open, mull_ret, mull_drawn;
    std::map<int32_t, std::string> mull_names;
    std::set<int32_t> act_drawn;
    // 回合 t 的行动方（双方交替行动，按奇偶投票）；票数不足 / 持平时为空
    std::string active_of(int t) const {
        if (t < 0) return "";
        const int* a = votes[t & 1]; const int* b = votes[(t & 1) ^ 1];
        int me = a[0] + b[1], opp = a[1] + b[0];   // 另一奇偶的票反向计入
        return me > opp ? "me" : opp > me ? "opp" : "";
    }
    static const int MISSING_FRAMES = 4;       // ≈1s 后才认定“移出对局”

    static std::string esc(const std::string& s) {
        std::string o;
        for (char c : s) {
            if (c == '"' || c == '\\') { o += '\\'; o += c; }
            else if ((unsigned char)c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
            else o += c;
        }
        return o;
    }
    static std::string qs(const std::string& s) { return s.empty() ? "null" : "\"" + esc(s) + "\""; }
    static const char* faction_key(int f) {        // EFactionEnum（--diag-enums faction）
        static const char* K[] = {"", "germany", "britain", "japan", "soviet", "usa", "france", "italy",
                                  "poland", "finland", "anzac", "allies", "neutral"};
        return f >= 1 && f <= 12 ? K[f] : "";
    }
    static const char* loc_name(int l) { return l < 0 ? nullptr : LOC_NAMES[l]; }
    static bool is_public(int l) { return l == LOC_HQ || l == LOC_FRONT || l == LOC_GRAVE; }
    static const char* action_of(int from, int to, const std::string& name) {
        if (from < 0) return "created";
        if (to < 0) return "removed";
        if (from == LOC_DECK && to == LOC_HAND) return "draw";
        if (from == LOC_HAND && (to == LOC_HQ || to == LOC_FRONT)) return "play";
        if (from == LOC_HAND && to == LOC_GRAVE) {
            const CardDetail* d = detail_of(name);
            return d && (!strcmp(d->type, "指令") || !strcmp(d->type, "反制")) ? "play" : "discard";
        }
        if (from == LOC_HQ && to == LOC_FRONT) return "advance";
        if (from == LOC_FRONT && to == LOC_HQ) return "retreat";
        if ((from == LOC_HQ || from == LOC_FRONT) && to == LOC_GRAVE) return "destroyed";
        if (to == LOC_HAND) return "to_hand";
        if (to == LOC_DECK) return "to_deck";
        if (from == LOC_DECK && to == LOC_GRAVE) return "discard_from_deck";
        if (from == LOC_DECK) return "from_deck";
        return "move";
    }

    void save_static_order(const Snapshot& s) const {
        if (static_dir.empty() || !s.static_order || s.static_order_hash.empty()) return;
        const std::wstring path = static_dir + L"\\" + widen(s.static_order_hash) + L".json";
        if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return;
        CreateDirectoryW(static_dir.c_str(), nullptr);
        std::ofstream f(path, std::ios::binary);
        f << *s.static_order << "\n";
    }
    void emit(const std::string& line) {
        if (capture) capture->push_back(line);
        if (file.is_open()) file << line << "\n";
    }
    std::string t_now() const {
        char b[32]; snprintf(b, sizeof b, "%.2f", (unix_ms() - start_ms) / 1000.0); return b;
    }
    std::string head(const char* type, int turn) const {
        return std::string("{\"type\":\"") + type + "\",\"t\":" + t_now() + ",\"turn\":" + std::to_string(turn);
    }

    // 当前帧玩家可见的位置表
    std::map<int32_t, St> visible(const TrackerView& v, const MatchTracker& tr) const {
        std::map<int32_t, St> m;
        const Snapshot& s = v.s;
        for (int l = 0; l <= LOC_FRONT; ++l)
            for (const auto& c : s.zones[v.mine][l]) {
                const int fix = tr.my_cost_fix(c.id);    // 信使队开发的牌：打出时实际花费 0
                m[c.id] = {0, l, c.name, l == LOC_HQ || l == LOC_FRONT ? c.slot : -1, c.max_attack, c.max_defense,
                           c.attack_count, c.target, c.eff_cost >= 0 ? c.eff_cost : fix >= 0 ? fix : c.cost};
            }
        for (const auto& c : (v.mine == 0 ? s.deck_ids_left : s.deck_ids_right))
            if (!m.count(c.id)) m[c.id] = {0, LOC_DECK, c.name, -1};
        for (int l : {LOC_HQ, LOC_FRONT, LOC_GRAVE})
            for (const auto& c : s.zones[v.opp][l])
                m[c.id] = {1, l, c.name, l == LOC_GRAVE ? -1 : c.slot, c.max_attack, c.max_defense, c.attack_count, c.target, -1,
                           l != LOC_GRAVE && covert_hidden(c)};
        // 对方隐藏区：只用于判断 from / 是否仍在对局，name 只填玩家认得的
        for (int32_t id : v.opp_hand_ids) if (!m.count(id)) m[id] = {1, LOC_HAND, "", -1};
        for (int32_t id : v.opp_deck_ids_top_first) if (!m.count(id)) m[id] = {1, LOC_DECK, "", -1};
        for (const auto& kc : v.opp_hand_revealed) { auto it = m.find(kc.id); if (it != m.end()) it->second.name = kc.name; }
        for (const auto& kc : v.opp_deck_revealed) { auto it = m.find(kc.id); if (it != m.end()) it->second.name = kc.name; }
        return m;
    }

    // 回合开始的可见局面快照（state 事件）：回合切换后至少 STATE_SETTLE 帧（约 2 秒，回合开始抽牌之后）、且行动方费用补满动画
    // 结束（估算已按界面值校正；最多等 STATE_MAX 帧 ≈ 5 秒）时写一条，
    // 每条自成一体，分析 / 训练时不必回放事件重建局面。信息范围同其他事件（对方只有公开区、认得的手牌与张数）
    static const int STATE_SETTLE = 8, STATE_MAX = 20;
    int state_pending = -1, state_wait = 0;    // 待写快照的回合（-1 无）/ 已等的帧数
    void state_event(const TrackerView& v, int t) {
        const Snapshot& s = v.s;
        auto num = [](int x) { return x >= 0 ? std::to_string(x) : std::string("null"); };
        // 我方手牌的位置号（界面上从左到右，玩家看得到）：离线模拟器按它校正手牌顺序（“最左 / 最右的手牌”类效果，
        // 调度换进来的牌占哪个位置由服务器给，别处推不出）。St 里手牌不存位置（避免位置变化被当成移动），直接取快照
        std::map<int32_t, int> hand_slot;
        for (const auto& c : s.zones[v.mine][LOC_HAND]) hand_slot[c.id] = c.slot;
        auto list = [&](int side, int loc, bool unit) {
            std::string r = "[";
            for (const auto& [id, c] : state) {
                if (c.side != side || c.loc != loc) continue;
                if (side == 1 && loc == LOC_HAND && c.name.empty()) continue;
                if (r.size() > 1) r += ",";
                r += "{\"id\":" + std::to_string(id) + ",\"card\":" + qs(c.name) + ",\"zh\":" + qs(zh_of(c.name));
                if (unit) {
                    auto hp = hp_now.find(id);
                    r += ",\"slot\":" + num(c.slot) + ",\"atk\":" + num(c.atk) + ",\"def\":" + num(c.def)
                         + ",\"hp\":" + (hp != hp_now.end() ? std::to_string(hp->second) : std::string("null"));
                } else if (side == 0) {
                    r += ",\"cost\":" + num(c.cost);
                    auto hs = hand_slot.find(id);
                    if (loc == LOC_HAND && hs != hand_slot.end()) r += ",\"slot\":" + num(hs->second);
                }
                r += "}";
            }
            return r + "]";
        };
        auto count = [&](int side, int loc) { int n = 0; for (const auto& [id, c] : state) n += c.side == side && c.loc == loc; return n; };
        auto kr = [&](int k, int ui) {
            return "{\"est\":" + num(kr_est[k]) + ",\"slots\":" + num(kr_slots[k]) + ",\"ui\":" + num(ui) + "}";
        };
        std::string act = s.local_turn >= 0 ? (s.local_turn ? "me" : "opp") : active_of(t);
        emit(head("state", t) + ",\"active\":" + qs(act)
             + ",\"me\":{\"hand\":" + list(0, LOC_HAND, false) + ",\"hq\":" + list(0, LOC_HQ, true)
             + ",\"frontline\":" + list(0, LOC_FRONT, true) + ",\"deck_count\":" + std::to_string(count(0, LOC_DECK))
             + ",\"discard_count\":" + std::to_string(count(0, LOC_GRAVE)) + ",\"hq_hp\":" + hq_exact(mine_lr)
             + ",\"kredits\":" + kr(0, s.ui_kredits_mine) + "}"
             + ",\"opp\":{\"hand_known\":" + list(1, LOC_HAND, false) + ",\"hq\":" + list(1, LOC_HQ, true)
             + ",\"frontline\":" + list(1, LOC_FRONT, true) + ",\"hand_count\":" + std::to_string(v.opp_hand_count)
             + ",\"deck_count\":" + std::to_string(v.opp_deck_count)
             + ",\"discard_count\":" + std::to_string(count(1, LOC_GRAVE)) + ",\"hq_hp\":" + hq_exact(1 - mine_lr)
             + ",\"kredits\":" + kr(1, s.ui_kredits_enemy) + "}}");
    }

    std::string origin_of(const MatchTracker& tr, int side, int32_t id) const {
        if (side == 1) return ORIGIN_NAMES[tr.origin_of(id)];
        return id_generated(id) ? "generated" : "deck";
    }

    // ---- 记牌器重启后接着记同一局 ----
    // header 里记下游戏进程号与对局对象地址（match_key）；记牌器崩溃 / 关闭后重开、游戏还在同一局时，
    // 找到这一局的记录文件接着写，不另起一个文件。只认自己写的格式（一行一个紧凑 JSON 对象），所以按键名直接取值
    static constexpr const char* RESUMED = "\x01resumed";   // act_out / log_seen：重启前已写过的条目
    bool mode_out = false;                                   // 对局模式已写出（header 或后补的 mode 事件）
    // 竞技场战绩（B-070）：开局时的本轮战绩写进 header；结算后服务器约 8 秒才更新战绩，那时 footer 已写完，
    // 所以 footer 之后继续看最多 ARENA_WAIT_MS，战绩变化时在同一文件末尾补一行 arena_result
    static constexpr long long ARENA_WAIT_MS = 60000;
    std::wstring path_;                                      // 当前（或刚结束的）记录文件
    int arena_w0 = -1, arena_l0 = -1;                        // 开局时的战绩（-1 = 不是竞技场 / 没读到）
    std::string ko0;                                         // 淘汰赛（钢铁赛等）开局时的进度 KnockoutStatus.status（空 = 不是淘汰赛）
    long long arena_wait_until = 0;                          // > 0：footer 已写，等战绩 / 淘汰赛进度更新
    bool post_arena = false, post_ko = false;                // 还在等的两项
    // 结算段位（B-076）：EndDetails 在服务器结算后才更新（下一局开始前保留上一局的值），开局时记下原值，
    // footer 之后同样最多等 ARENA_WAIT_MS，变成新的有效值时补一行 rank_result
    RankEnd rank0;
    bool post_rank = false;
    void post_line(const std::string& ln) {
        if (capture) capture->push_back(ln);
        if (!path_.empty()) { std::ofstream f(path_, std::ios::binary | std::ios::app); if (f) f << ln << '\n'; }
    }
    void arena_post(const Snapshot& s) {
        if (!arena_wait_until) return;
        if (unix_ms() > arena_wait_until) { arena_wait_until = 0; return; }
        if (post_arena && s.arena_wins >= 0 && (s.arena_wins != arena_w0 || s.arena_losses != arena_l0)) {
            post_arena = false;
            post_line("{\"type\":\"arena_result\",\"t\":" + t_now() + ",\"wins\":" + std::to_string(s.arena_wins)
                      + ",\"losses\":" + std::to_string(s.arena_losses) + "}");
        }
        // 淘汰赛：进度变成下一轮 / 冠军 / 出局（loss_N）时补一行；in_lobby 等中间值不算
        if (post_ko && !s.knockout_status.empty() && s.knockout_status != ko0 && s.knockout_status != "in_lobby") {
            post_ko = false;
            post_line("{\"type\":\"knockout_result\",\"t\":" + t_now() + ",\"status\":" + qs(s.knockout_status) + "}");
        }
        if (post_rank && s.rank_end.valid() && s.rank_end.sig() != rank0.sig()) {
            post_rank = false;
            const RankEnd& r = s.rank_end;
            post_line("{\"type\":\"rank_result\",\"t\":" + t_now() + ",\"old_rank\":" + std::to_string(r.old_rank)
                      + ",\"new_rank\":" + std::to_string(r.new_rank) + ",\"old_stars\":" + std::to_string(r.old_stars)
                      + ",\"new_stars\":" + std::to_string(r.new_stars) + ",\"old_club_rank\":" + std::to_string(r.old_club_rank)
                      + ",\"new_club_rank\":" + std::to_string(r.new_club_rank) + ",\"old_club_elo\":" + std::to_string(r.old_club_elo)
                      + ",\"new_club_elo\":" + std::to_string(r.new_club_elo) + ",\"season_wins\":" + std::to_string(r.season_wins) + "}");
        }
        if (!post_arena && !post_ko && !post_rank) arena_wait_until = 0;
    }
    // 对局模式名（header 的 mode.name）：E_GameMode 取值 2026-11-16 在主菜单逐个点选、开局实测；对战里的经典 / 标准按卡组是否带
    // reserved 牌区分（经典 = 预备模式）。战斗代码（好友对战）点按钮只弹输入框，建房 / 进房后才是 6。0 / 5 / 7 未见，不给名字
    static std::string game_mode_key(int m, bool reserve) {
        switch (m) {
        case 1: return "training";
        case 2: return reserve ? "classic" : "standard";
        case 3: return "arena";
        case 4: return "campaign";
        case 6: return "battle_code";
        case 8: return "tournament";
        default: return "";
        }
    }
    // 本局的模式（B-072）：依次看 ①对局控制器的大厅类型（这一局实际进的大厅：EPVPMatchType / EAIMatchType，原生字段，最准）
    // ②服务器下发的 match.match_type（字符串；新一局开始前保留上一局的值，所以排第二）③主菜单选中的模式（game_mode_key）。
    // src 写出用的是哪一种；vs_ai = 对手是 AI（大厅类型是 AI 大厅，含对战匹配转人机）
    static std::string mode_key(const Snapshot& s, bool reserve, const char** src = nullptr, bool* vs_ai = nullptr) {
        auto out = [&](const char* sc, bool ai, std::string k) { if (src) *src = sc; if (vs_ai) *vs_ai = ai; return k; };
        const std::string battle = reserve ? "classic" : "standard";
        switch (s.pvp_type) {
        case 1: return out("lobby", false, battle);
        case 2: return out("lobby", false, "arena");
        case 3: return out("lobby", false, "battle_code");
        case 4: case 5: return out("lobby", false, "tournament");
        default: break;
        }
        switch (s.ai_type) {
        case 1: case 2: return out("lobby", true, "training");
        case 3: return out("lobby", true, battle);          // 对战匹配不到人、转成人机（battleAIinstead）
        case 4: return out("lobby", true, "arena");
        case 5: case 6: return out("lobby", true, "campaign");
        default: break;
        }
        const std::string& t = s.match_type;
        if (t == "battle") return out("match_type", false, battle);
        if (t == "draft") return out("match_type", false, "arena");
        if (t == "challenge") return out("match_type", false, "battle_code");
        if (t == "tournament" || t == "minisitngo" || t == "mini_sit_n_go" || t.rfind("knockout", 0) == 0)   // 钢铁赛实测 knockout_8
            return out("match_type", false, "tournament");
        if (t == "training" || t == "tutorial" || t.rfind("npe_battle", 0) == 0) return out("match_type", true, "training");
        if (t == "campaign" || t.rfind("unlocking", 0) == 0) return out("match_type", true, "campaign");
        const std::string k = game_mode_key(s.game_mode, reserve);
        return out(k.empty() ? "" : "menu", false, k);
    }
    // 淘汰赛的种类（B-073）：按服务器给的英文赛事名（"Iron Tournament - November 2026"）。2026-11 开放的是 Iron / Blitz / Boot Camp /
    // Classic；乱斗赛这期没开，按惯例是 Brawl（推测）。认不出的返回空
    static std::string knockout_kind(const std::string& name) {
        std::string n = name;
        for (char& c : n) c = (char)tolower((unsigned char)c);
        if (n.find("iron") != std::string::npos) return "iron";
        if (n.find("blitz") != std::string::npos) return "blitz";
        if (n.find("boot camp") != std::string::npos || n.find("bootcamp") != std::string::npos) return "boot_camp";
        if (n.find("brawl") != std::string::npos) return "brawl";
        if (n.find("classic") != std::string::npos) return "classic";
        return "";
    }
    // 我方套牌（B-078）：开局卡组（cards：import_id → 张数）按卡牌内容在卡组本 g_decks 里找（锦标赛等另选的卡组也认得出）；
    // 卡组本里找不到时退回出战选卡组界面当前选中的套牌，国家与本局我方一致才算（界面上留着的可能是别的套牌）。竞技场没有套牌名
    static bool my_deck_of(const Snapshot& s, const TrackerView& v, bool reserve, const std::map<std::string, int>& cards, UserDeck& out) {
        if (mode_key(s, reserve) == "arena") return false;
        const std::string mm = faction_key(s.main_faction[v.mine]), ma = faction_key(s.ally_faction[v.mine]);
        if (g_decks.match(cards, mm, ma, s.my_deck_id, out)) return true;
        if (s.my_deck_id <= 0 || s.my_deck_name.empty() || s.my_deck_main.empty() || s.my_deck_main != mm || s.my_deck_ally != ma) return false;
        out.id = s.my_deck_id; out.name = s.my_deck_name;
        return true;
    }
    // header / mode 事件里 mode 对象的内容（不含花括号）
    static std::string mode_fields(const Snapshot& s, bool reserve) {
        const char* src = ""; bool ai = false;
        const std::string k = mode_key(s, reserve, &src, &ai);
        auto n = [](int x) { return x >= 0 ? std::to_string(x) : std::string("null"); };
        return "\"selected\":" + n(s.game_mode) + ",\"name\":" + qs(k) + ",\"source\":" + qs(src)
               + ",\"vs_ai\":" + (ai ? "true" : "false") + ",\"pvp_type\":" + n(s.pvp_type) + ",\"ai_type\":" + n(s.ai_type)
               + ",\"unranked\":" + (s.unranked < 0 ? "null" : s.unranked ? "true" : "false")
               + ",\"reserve\":" + (reserve ? "true" : "false") + ",\"raw\":" + qs(s.mode_raw);
    }
    static std::string key_hex(uint64_t k) { char b[24]; snprintf(b, sizeof b, "%llx", (unsigned long long)k); return b; }
    static std::string jl_field(const std::string& ln, const char* key) {
        const std::string k = std::string("\"") + key + "\":";
        size_t p = ln.find(k);
        if (p == std::string::npos) return "";
        p += k.size();
        if (p < ln.size() && ln[p] == '"') { size_t e = ln.find('"', p + 1); return e == std::string::npos ? "" : ln.substr(p + 1, e - p - 1); }
        size_t e = ln.find_first_of(",}]", p);
        return ln.substr(p, e == std::string::npos ? std::string::npos : e - p);
    }
    // 0 = 没有可接续的记录；1 = 已打开原文件接着写（状态已恢复）。
    // 游戏会复用对局对象的地址（实测连续几局 match_key 相同），所以只认记牌器关闭 / 崩溃时留下的记录（footer 为 app_exit 或没有
    // footer），且记录里的回合不超过当前回合；对局结束 / 离开 / 换局 / 断开过的记录不可能是还在进行的这一局
    int try_resume(const TrackerView& v) {
        const Snapshot& s = v.s;
        if (dir.empty() || !s.match_key || !s.pid) return 0;
        std::vector<std::wstring> names;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"\\*.jsonl").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return 0;
        do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) names.push_back(fd.cFileName); } while (FindNextFileW(h, &fd));
        FindClose(h);
        std::sort(names.rbegin(), names.rend());                     // 文件名是开局时间：新的在前
        if (names.size() > 8) names.resize(8);
        const std::string want_key = key_hex(s.match_key), want_side = v.mine == 0 ? "left" : "right";
        for (size_t fi = 0; fi < names.size(); ++fi) {
            const std::wstring path = dir + L"\\" + names[fi];
            std::string body;
            {
                std::ifstream in(path, std::ios::binary);
                if (!in) continue;
                std::ostringstream ss; ss << in.rdbuf(); body = ss.str();
            }
            const std::string first = body.substr(0, body.find('\n'));
            if (jl_field(first, "type") != "header" || jl_field(first, "pid") != std::to_string(s.pid)
                || jl_field(first, "local_side") != want_side) continue;
            // 重新同步（B-052）：游戏重连后换了新的对局对象（地址变了），从动作流快速回放重建局面。只看最新的一份记录：
            // 刚以 离开 / 断开 / 换局 结束（RESYNC_WINDOW_S 秒内）、且记录里的动作与新动作流同序号的完全一致
            bool resync = false;
            if (jl_field(first, "match_key") != want_key) {
                if (fi != 0) continue;
                WIN32_FILE_ATTRIBUTE_DATA fa;
                if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) continue;
                FILETIME now; GetSystemTimeAsFileTime(&now);
                const auto ft = [](const FILETIME& f) { return ((long long)f.dwHighDateTime << 32) | f.dwLowDateTime; };
                if (ft(now) - ft(fa.ftLastWriteTime) > RESYNC_WINDOW_S * 10000000LL) continue;
                resync = true;
            }
            // 崩溃时可能写了半行：截到最后一个换行；最后一行是 footer 时去掉（对局结束的除外）
            if (!body.empty() && body.back() != '\n') body.resize(body.rfind('\n') == std::string::npos ? 0 : body.rfind('\n') + 1);
            std::vector<std::string> lines;
            for (size_t p = 0; p < body.size();) {
                size_t e = body.find('\n', p);
                std::string ln = body.substr(p, e - p);
                p = e + 1;
                while (!ln.empty() && ln.back() == '\r') ln.pop_back();
                if (!ln.empty()) lines.push_back(ln);
            }
            if (lines.empty()) continue;
            int file_turn = -1;
            if (resync) {
                const std::string why = jl_field(lines.back(), "type") == "footer" ? jl_field(lines.back(), "reason") : "";
                if (why != "left_match" && why != "disconnected" && why != "next_match") return 0;
                lines.pop_back();
                // 动作流前缀：记录里每条动作（首次输出的那条）的类型与行动方，要与新动作流同序号的一致
                int compared = 0;
                std::map<int, const ViewAction*> by_idx;
                for (const auto& a : v.actions) by_idx[a.idx] = &a;
                for (const auto& ln : lines) {
                    if (jl_field(ln, "type") != "action" || ln.find("\"revised\":true") != std::string::npos) continue;
                    auto it = by_idx.find(atoi(jl_field(ln, "idx").c_str()));
                    if (it == by_idx.end()) continue;
                    const ViewAction& a = *it->second;
                    const char* sh = act_short(a.type);
                    const std::string side = a.side == 0 ? "me" : a.side == 1 ? "opp" : "null";
                    std::string card_id;
                    for (const auto& [kk, x] : a.args) if (kk == "card" || kk == "attacker") { card_id = x; break; }
                    if (jl_field(ln, "act") != (sh ? sh : a.type) || jl_field(ln, "side") != side
                        || (all_digits(card_id) && atoi(card_id.c_str()) > 0 && jl_field(ln, "id") != card_id)) return 0;
                    ++compared;
                }
                if (compared < RESYNC_MIN_ACTIONS) return 0;     // 新开的一局开头只有几条（开局 / 回合开始），不会误认
                file_turn = atoi(jl_field(first, "joined_turn").c_str());
                for (const auto& ln : lines) if (jl_field(ln, "type") == "turn") file_turn = std::max(file_turn, atoi(jl_field(ln, "turn").c_str()));
            } else {
                if (jl_field(lines.back(), "type") == "footer") {
                    if (jl_field(lines.back(), "reason") != "app_exit") return 0;   // 最近一份同地址的记录已经结束：这是新的一局
                    lines.pop_back();
                }
                for (const auto& ln : lines) if (jl_field(ln, "type") == "turn") file_turn = std::max(file_turn, atoi(jl_field(ln, "turn").c_str()));
                if (s.turn >= 0 && file_turn > s.turn) return 0;           // 回合不会倒退
            }
            // 恢复：时间基准、已写过的动作 / 日志条目 / 调度 / 对方卡组、总部累计伤害、最后的回合
            mode_out = (jl_field(first, "name") != "null" && !jl_field(first, "name").empty())
                       || (jl_field(first, "selected") != "null" && !jl_field(first, "selected").empty());
            const long long st0 = _atoi64(jl_field(first, "start_unix_ms").c_str());
            if (st0 > 0) start_ms = st0;
            double last_t = 0;
            int lt = -1;
            for (const auto& ln : lines) {
                const std::string t = jl_field(ln, "type");
                last_t = std::max(last_t, atof(jl_field(ln, "t").c_str()));
                if (t == "action") act_out[atoi(jl_field(ln, "idx").c_str())] = RESUMED;
                else if (t == "log") log_seen[atoi(jl_field(ln, "idx").c_str())].out = RESUMED;
                else if (t == "mulligan") mull_stage = 2;
                else if (t == "opp_deck") opp_deck_out = true;
                else if (t == "mode") mode_out = true;
                else if (t == "turn") lt = std::max(lt, atoi(jl_field(ln, "turn").c_str()));
                else if (t == "hq_damage") {
                    const int k = jl_field(ln, "side") == "me" ? mine_lr : 1 - mine_lr;
                    hq_total[k] = std::max(hq_total[k], atoi(jl_field(ln, "match_total").c_str()));
                }
            }
            std::string out;
            for (const auto& ln : lines) out += ln + "\n";
            {
                std::ofstream rw(path, std::ios::binary | std::ios::trunc);
                if (!rw) return 0;
                rw << out;
            }
            file.open(path, std::ios::binary | std::ios::app); path_ = path;
            if (!file.is_open()) return 0;
            if (lt >= 0) last_turn = lt;                               // 中断期间换了回合：下一帧照常补 turn 事件
            if (resync && file_turn >= 0) last_turn = file_turn;
            char b[32]; snprintf(b, sizeof b, "%.2f", std::max(0.0, (unix_ms() - start_ms) / 1000.0 - last_t));
            emit(head("gap", s.turn) + ",\"kind\":\"" + (resync ? "resync" : "restart") + "\",\"seconds\":" + b + "}");
            if (resync) { resync_turn = std::max(file_turn, 0); resync_quiet = resync_frames = 0; resync_prev_turn = -1; resync_prev_acts = 0; }
            return 1;
        }
        return 0;
    }
    // 重新同步的回放期（B-052）：游戏从动作流快速回放、重建局面，期间牌区逐帧剧烈变化，不能当成真实事件记。
    // 回放追上原来的回合、且回合与动作数连续 RESYNC_QUIET 帧不变（或等满 RESYNC_MAX 帧）之前，只补动作流里新出现的动作，
    // 其余每帧重设比较基准；之后照常记录
    static const int RESYNC_WINDOW_S = 120, RESYNC_QUIET = 4, RESYNC_MAX = 60, RESYNC_MIN_ACTIONS = 10;
    int resync_turn = -1, resync_quiet = 0, resync_frames = 0, resync_prev_turn = -1;
    size_t resync_prev_acts = 0;
    void rebase(const TrackerView& v, const MatchTracker& tr) {
        const Snapshot& s = v.s;
        state = visible(v, tr); missing.clear();
        opp_hand = (int)v.opp_hand_count; opp_deck = v.opp_deck_count;
        for (int k = 0; k < 2; ++k) {
            prev_hq[k] = s.hq_damaged_turn[k]; prev_fatigue[k] = s.fatigue[k];
            destroyed_seen[k] = std::set<int32_t>(s.destroyed[k].begin(), s.destroyed[k].end());
            kr_slots[k] = slots_for(k, s.turn, v); kr_est[k] = -1; kr_unc[k] = false;
            ui_last[k] = -2; ui_stable[k] = 0; ui_at_edge[k] = -2;
        }
        for (const auto& e : s.damage) { int64_t tb; memcpy(&tb, &e.time, 8); dmg_seen.insert({e.id, tb}); }
        for (const auto& kc : v.opp_hand_revealed) revealed_out.insert(kc.id);
        for (const auto& kc : v.opp_deck_revealed) revealed_out.insert(kc.id);
        for (const auto& [id, st2] : state) if (st2.side == 1 && !st2.name.empty()) opp_named_hidden.insert(id);
        for (const auto& h : tr.gen_hints)
            gen_out[h.id] = h.src + "|" + h.name + "|" + (h.exact ? "1" : "0") + "|" + std::to_string(h.wx);
        prev_op = s.op_kredits_spent;
        attacked_turn.clear(); inferred_turn.clear(); state_pending = -1;
    }
    bool resync_tick(const TrackerView& v, const MatchTracker& tr) {
        if (resync_turn < 0) return false;
        const Snapshot& s = v.s;
        action_events(v);                          // 动作按序号去重：只有断开期间真正发生的新动作会输出
        const bool same = s.turn == resync_prev_turn && v.actions.size() == resync_prev_acts;
        resync_quiet = same ? resync_quiet + 1 : 0;
        resync_prev_turn = s.turn; resync_prev_acts = v.actions.size();
        rebase(v, tr);
        if ((s.turn >= resync_turn && resync_quiet >= RESYNC_QUIET) || ++resync_frames >= RESYNC_MAX) resync_turn = -1;
        if (file.is_open()) file.flush();
        return true;
    }

    void begin(const TrackerView& v, const MatchTracker& tr) {
        const Snapshot& s = v.s;
        open = true; closed = false; key = s.match_key; frames = 0;
        start_ms = unix_ms(); last_turn = s.turn;
        state.clear(); missing.clear(); revealed_out.clear(); opp_named_hidden.clear(); gen_out.clear();
        memset(votes, 0, sizeof votes);
        mine_lr = v.mine; winner = 0; finish_wait = 0; played_any = false; mulligan_pending = 0;
        mull_stage = 0; mull_wait = 0; mull_open.clear(); mull_ret.clear(); mull_drawn.clear(); mull_names.clear(); act_drawn.clear();
        first_side = s.starting_side == v.mine + 1 ? 0 : s.starting_side == v.opp + 1 ? 1 : -1;
        for (int k = 0; k < 2; ++k) { kr_est[k] = kr_slots[k] = -1; kr_prev[k] = kr_ui_prev[k] = -2; kr_unc[k] = kr_unc_prev[k] = false; }
        prev_op = s.op_kredits_spent;
        for (int k = 0; k < 2; ++k) { ui_last[k] = -2; ui_stable[k] = 0; hq_hp[k] = -1; ui_at_edge[k] = -2; }
        frames_since_edge = 0; hp_now.clear(); dmg_seen.clear(); inferred_turn.clear(); attacked_turn.clear();
        hq_pending[0] = hq_pending[1] = 0; log_seen.clear();
        act_out.clear(); act_pre.clear(); act_started = false; act_gap.clear(); act_attack_seen.clear();
        opp_deck_out = false; mode_out = !mode_key(s, tr.reserve_mode).empty();
        arena_wait_until = 0; path_.clear();
        const bool arena = mode_key(s, tr.reserve_mode) == "arena";
        arena_w0 = arena ? s.arena_wins : -1; arena_l0 = arena ? s.arena_losses : -1;
        const bool knockout = s.match_type.rfind("knockout", 0) == 0;
        ko0 = knockout ? s.knockout_status : std::string();
        post_arena = post_ko = false;
        rank0 = s.rank_end; post_rank = false;
        act_attacks.clear(); frame_attacks.clear();
        state_pending = s.turn >= 1 && !s.finished ? s.turn : -1; state_wait = 0;   // 中途接入 / 重启接续：当前回合也补一条局面快照
        resync_turn = -1;
        for (const auto& e : s.damage) { int64_t tb; memcpy(&tb, &e.time, 8); dmg_seen.insert({e.id, tb}); }   // 接入前的不补记
        if (s.turn >= 1) {
            for (int k = 0; k < 2; ++k) kr_slots[k] = slots_for(k, s.turn, v);
            if (s.turn == 1 && first_side >= 0) kr_est[first_side] = kr_slots[first_side];   // 从开局接入才知道剩余费用
        }
        for (int k = 0; k < 2; ++k) {
            prev_hq[k] = s.hq_damaged_turn[k]; hq_total[k] = 0; prev_fatigue[k] = s.fatigue[k]; hq_max[k] = -1;
            destroyed_seen[k] = std::set<int32_t>(s.destroyed[k].begin(), s.destroyed[k].end());
        }
        opp_hand = (int)v.opp_hand_count; opp_deck = v.opp_deck_count;
        const bool resumed = try_resume(v) == 1;      // 记牌器重启：同一局接着写原文件
        so_out = resumed ? std::string() : s.static_order_hash;
        SYSTEMTIME st; GetLocalTime(&st);
        char stamp[32], iso[32];
        snprintf(stamp, sizeof stamp, "%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        snprintf(iso, sizeof iso, "%04d-%02d-%02dT%02d:%02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        if (!dir.empty() && !resumed) {
            CreateDirectoryW(dir.c_str(), nullptr);
            std::wstring path = dir + L"\\" + widen(stamp) + L".jsonl";   // 同一秒里开了两局：加序号，不写进别的局
            for (int k = 2; GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES && k < 100; ++k)
                path = dir + L"\\" + widen(stamp) + L"-" + std::to_wstring(k) + L".jsonl";
            file.open(path, std::ios::binary | std::ios::app); path_ = path;
        }
        state = visible(v, tr);
        if (!resumed) {
        std::ostringstream o;
        o << "{\"type\":\"header\",\"schema\":3,\"client\":" << qs(s.client) << ",\"start\":\"" << iso
          << "\",\"start_unix_ms\":" << start_ms << ",\"pid\":" << s.pid << ",\"match_key\":\"" << key_hex(s.match_key)
          << "\",\"game_build\":" << qs(s.exe_digest.substr(0, 16)) << ",\"card_data\":" << qs(kCardDataHash)
          << ",\"mode\":{" << mode_fields(s, tr.reserve_mode) << "}"
          << ",\"match_type\":" << qs(s.match_type)
          << ",\"match_id\":" << (s.match_id >= 0 ? std::to_string(s.match_id) : "null");
        // 服务器环境数据（B-082，离线模拟器重放用）：卡池轮换计划 / 禁用卡、服务器配置；没读到不写
        if (s.server_session) o << ",\"session\":" << *s.server_session;
        if (s.server_config) o << ",\"server_config\":" << *s.server_config;
        // 静态卡库顺序（B-084）：header 只写哈希，内容存进 static_dir（同一游戏版本多半只有一份）；开局时没读到就之后补一条 static_order
        if (!s.static_order_hash.empty()) { o << ",\"static_order\":" << qs(s.static_order_hash); save_static_order(s); }
        if (s.tournament_id > 0) o << ",\"tournament_id\":" << s.tournament_id;
        if (arena_w0 >= 0) o << ",\"arena\":{\"wins\":" << arena_w0 << ",\"losses\":" << arena_l0 << "}";
        if (!ko0.empty()) o << ",\"knockout\":{\"status\":" << qs(ko0) << ",\"tourney_id\":"
                            << (s.knockout_tourney > 0 ? std::to_string(s.knockout_tourney) : "null")
                            << ",\"name\":" << qs(s.knockout_name) << ",\"kind\":" << qs(knockout_kind(s.knockout_name)) << "}";
        {   // 我方开局套牌（不含总部与局内生成的牌）→ 套牌名
            std::map<std::string, int> cards;
            for (const auto& [id, st2] : state)
                if (st2.side == 0 && id < 1000 && st2.loc != LOC_HQ && !st2.name.empty()) deck_add_card(cards, st2.name, 1);
            UserDeck d;
            if (my_deck_of(s, v, tr.reserve_mode, cards, d))
                o << ",\"my_deck\":{\"id\":" << d.id << ",\"name\":" << qs(d.name) << "}";
        }
        o
          << ",\"local_side\":\"" << (v.mine == 0 ? "left" : "right")
          << "\",\"joined_turn\":" << s.turn
          << ",\"first\":" << qs(s.starting_side == v.mine + 1 ? "me" : s.starting_side == v.opp + 1 ? "opp" : "")
          << ",\"me_faction\":{\"main\":" << qs(faction_key(s.main_faction[v.mine])) << ",\"ally\":"
          << qs(faction_key(s.ally_faction[v.mine])) << "},\"opp_faction\":{\"main\":" << qs(faction_key(s.main_faction[v.opp]))
          << ",\"ally\":" << qs(faction_key(s.ally_faction[v.opp])) << "}"
          << ",\"origin_baseline\":\""
          << (!tr.baseline_set ? "none" : tr.baseline_exact ? "exact" : "approx") << "\"";
        // 双方总部（location 卡）与开局可见状态
        auto emit_list = [&](int side, int loc) {
            o << "[";
            bool f = true;
            for (const auto& [id, st2] : state) {
                if (st2.side != side || st2.loc != loc) continue;
                if (side == 1 && !is_public(loc) && st2.name.empty()) continue;
                o << (f ? "" : ",") << "{\"id\":" << id << ",\"card\":" << qs(st2.name) << ",\"zh\":" << qs(zh_of(st2.name)) << "}";
                f = false;
            }
            o << "]";
        };
        o << ",\"me\":{\"hand\":"; emit_list(0, LOC_HAND);
        o << ",\"hq\":"; emit_list(0, LOC_HQ);
        o << ",\"frontline\":"; emit_list(0, LOC_FRONT);
        o << ",\"discard\":"; emit_list(0, LOC_GRAVE);
        o << ",\"deck\":[";
        {   // 我方牌库按卡名汇总（不暴露顺序）
            std::map<std::string, int> cnt;
            for (const auto& [id, st2] : state) if (st2.side == 0 && st2.loc == LOC_DECK) ++cnt[st2.name];
            bool f = true;
            for (const auto& [nm, n] : cnt) {
                o << (f ? "" : ",") << "{\"card\":" << qs(nm) << ",\"zh\":" << qs(zh_of(nm)) << ",\"count\":" << n << "}";
                f = false;
            }
        }
        o << "]},\"opp\":{\"hand_count\":" << v.opp_hand_count << ",\"deck_count\":" << v.opp_deck_count
          << ",\"hq\":"; emit_list(1, LOC_HQ);
        o << ",\"frontline\":"; emit_list(1, LOC_FRONT);
        o << ",\"discard\":"; emit_list(1, LOC_GRAVE);
        o << ",\"hand_known\":"; emit_list(1, LOC_HAND);
        o << "}}";
        emit(o.str());
        }
        for (const auto& kc : v.opp_hand_revealed) revealed_out.insert(kc.id);
        for (const auto& kc : v.opp_deck_revealed) revealed_out.insert(kc.id);
        for (const auto& [id, st2] : state) if (st2.side == 1 && !st2.name.empty()) opp_named_hidden.insert(id);
        kredit_lines(v, s.turn);              // 表头之后：开局时的费用
        action_events(v);                     // 接入前已有的动作（pre_attach）
        // 调度结束后才接入：开局手牌已经读不到（重启接续时调度已写过就不再写）
        if (mull_stage == 2) {}
        else if (!(s.turn <= 1 && (s.pregame_state < 0 || s.pregame_state < 4))) {
            mull_stage = 2;
            emit(head("mulligan", s.turn) + ",\"known\":false,\"reason\":\"late_attach\"}");
        } else mulligan_tick(v);
        if (file.is_open()) file.flush();
    }

    // 结束方式：败方总部估算血量 ≤ 0 → hq_destroyed；否则 other（投降 / 超时 / 维修使估算偏低等）
    std::string end_kind() const {
        if (winner <= 0) return "";
        int loser = winner == 1 ? 1 : 0;
        if (hq_hp[loser] >= 0) return hq_hp[loser] - hq_pending[loser] <= 0 ? "hq_destroyed" : "other";   // 精确血量优先
        if (hq_max[loser] > 0 && hq_total[loser] >= hq_max[loser]) return "hq_destroyed";
        return "other";
    }

    void finish(const char* reason, const MatchTracker* tr) {
        if (!open) return;
        std::ostringstream o;
        o << "{\"type\":\"footer\",\"t\":" << t_now() << ",\"reason\":\"" << reason << "\",\"last_turn\":" << last_turn
          << ",\"frames\":" << frames
          << ",\"result\":" << qs(winner <= 0 ? "" : winner == mine_lr + 1 ? "win" : "loss")
          << ",\"winner\":" << qs(winner <= 0 ? "" : winner == mine_lr + 1 ? "me" : "opp")
          << ",\"hq_damage_taken\":{\"me\":" << hq_total[mine_lr] << ",\"opp\":" << hq_total[1 - mine_lr] << "}"
          << ",\"hq_left_est\":{\"me\":" << hq_left(mine_lr) << ",\"opp\":" << hq_left(1 - mine_lr) << "}"
          << ",\"hq_hp\":{\"me\":" << hq_exact(mine_lr) << ",\"opp\":" << hq_exact(1 - mine_lr) << "}"
          << ",\"end\":" << qs(end_kind())
          << ",\"odd_turns\":" << qs(active_of(1)) << ",\"even_turns\":" << qs(active_of(2))
          << ",\"actions\":" << act_out.size();
        if (tr) {
            o << ",\"opp_played\":[";
            for (size_t i = 0; i < tr->opp_groups.size(); ++i) {
                const auto& gp = tr->opp_groups[i];
                o << (i ? "," : "") << "{\"card\":" << qs(gp.name) << ",\"zh\":" << qs(zh_of(gp.name))
                  << ",\"copies\":" << gp.copies << ",\"from_deck\":" << gp.from_deck << ",\"generated\":" << gp.generated
                  << ",\"first_turn\":" << gp.first_turn << "}";
            }
            o << "]";
        }
        o << "}";
        emit(o.str());
        if (file.is_open()) file.close();
        open = false; closed = true; disc_ms = 0;
        if ((arena_w0 >= 0 || !ko0.empty() || rank0.supported) && strcmp(reason, "app_exit") != 0) {
            arena_wait_until = unix_ms() + ARENA_WAIT_MS; post_arena = arena_w0 >= 0; post_ko = !ko0.empty();
            post_rank = rank0.supported;
        }
    }

    // 攻击 / 总部伤害 / 攻防变化。只看玩家看得到的：双方公开区（总部区 / 前线 / 弃牌）与我方的牌。
    //  · 攻击：attackCountThisTurn 增加。目标依次取 CurrentTarget（只有我方攻击时有值）、同帧对方总部伤害增加、
    //    同帧被摧毁的唯一一张敌方公开牌；都没有则 target 为 null（对方攻击未摧毁的单位时就是这样）
    //  · 总部伤害：HQ_DamagedThisTurn_* 的增量（回合开始清零），by_attack 为同帧认领它的攻击者
    //  · 攻防：maxAttack / maxDefense（卡面攻防上限，随增益变化；受伤后的当前血量读不到）
    // 目标 id → 卡名，只认玩家看得到的牌（公开区 / 我方 / 曾公开的对方牌）；否则返回空
    std::string visible_target(const std::map<int32_t, St>& cur, int32_t tid) const {
        if (tid <= 0) return "";
        auto a = cur.find(tid);
        const St* ts = a != cur.end() ? &a->second : nullptr;
        if (!ts) { auto b = state.find(tid); if (b != state.end()) ts = &b->second; }
        if (!ts || ts->name.empty()) return "";
        if (ts->side == 1 && !is_public(ts->loc) && !opp_named_hidden.count(tid)) return "";
        return ts->name;
    }
    std::string hq_left(int lr) const {
        return hq_max[lr] > 0 ? std::to_string(std::max(0, hq_max[lr] - hq_total[lr])) : "null";   // 溢出伤害不计成负数
    }
    std::string hq_exact(int lr) const { return hq_hp[lr] >= 0 ? std::to_string(hq_hp[lr]) : "null"; }

    // pre：场上单位的攻击（及其认领的总部伤害），排在本帧卡牌移动之前；
    // post：刚打出的单位的攻击（闪击）、未被攻击认领的总部伤害（多半来自指令）、攻防变化、疲劳，排在出牌之后
    void battle_events(const TrackerView& v, const std::map<int32_t, St>& cur, int ev_turn,
                       std::vector<std::string>& pre, std::vector<std::string>& post) {
        const Snapshot& s = v.s;
        attacked_now.clear();
        for (const auto& [id, c] : cur)       // 总部卡（card_location_*）的 maxDefense = 总部满血
            if (is_hq_card(c.name) && c.def > 0 && (c.loc == LOC_HQ)) {
                int lr = c.side == 0 ? v.mine : v.opp;
                if (c.def > hq_max[lr]) hq_max[lr] = c.def;
            }
        int hq_delta[2] = {0, 0};
        for (int k = 0; k < 2; ++k) {
            int now = s.hq_damaged_turn[k];
            if (now >= 0 && prev_hq[k] >= 0 && now > prev_hq[k]) hq_delta[k] = now - prev_hq[k];
            if (now >= 0) prev_hq[k] = now;
        }
        std::set<int32_t> newly_destroyed[2];
        for (int k = 0; k < 2; ++k)
            for (int32_t id : s.destroyed[k]) if (destroyed_seen[k].insert(id).second) newly_destroyed[k].insert(id);
        auto lr_of = [&](int side) { return side == 0 ? v.mine : v.opp; };
        auto st_of = [&](int32_t id) -> const St* {
            auto a = cur.find(id); if (a != cur.end()) return &a->second;
            auto b = state.find(id); if (b != state.end()) return &b->second;
            return nullptr;
        };
        int32_t hq_by[2] = {-1, -1};
        bool hq_by_post[2] = {false, false};
        for (const auto& [id, c] : cur) {
            if (!is_public(c.loc) && c.side == 1) continue;
            if (is_hq_card(c.name)) continue;
            auto it = state.find(id);
            if (it == state.end() || c.atk_count < 0 || it->second.atk_count < 0 || c.atk_count <= it->second.atk_count) continue;
            // 上一帧不在场上 = 本帧刚打出就攻击（闪击）：排在出牌之后
            const bool just_played = it->second.loc != LOC_HQ && it->second.loc != LOC_FRONT;
            attacked_now.insert(id);
            attacked_turn.insert(id);
            const int enemy_lr = lr_of(1 - c.side);
            int32_t tid = -1; std::string how; bool hq = false;
            if (c.target > 0) { tid = c.target; how = "current_target"; }
            else if (hq_delta[enemy_lr] > 0 && hq_by[enemy_lr] < 0) { hq = true; how = "hq_damage"; }
            else if (newly_destroyed[enemy_lr].size() == 1) { tid = *newly_destroyed[enemy_lr].begin(); how = "destroyed"; }
            {
                auto inf = inferred_turn.find(id);
                if (inf != inferred_turn.end() && (tid <= 0 || tid == inf->second)) { inferred_turn.erase(inf); continue; }
            }
            std::string tname;
            if (tid > 0) {
                const St* ts = st_of(tid);
                // 目标必须是玩家看得到的牌（公开区 / 我方）；否则只记“有攻击”，不给目标
                if (!ts || (ts->side == 1 && !is_public(ts->loc) && !opp_named_hidden.count(tid))) { tid = -1; how.clear(); }
                else { tname = ts->name; if (is_hq_card(tname)) hq = true; }
            }
            if (hq) { hq_by[enemy_lr] = id; hq_by_post[enemy_lr] = just_played; }
            {   // 动作流已经记过这次攻击：不重复
                auto akey = std::make_pair(ev_turn, id);
                auto ia = act_attacks.find(akey);
                if (ia != act_attacks.end() && ia->second > 0) { --ia->second; continue; }
                ++frame_attacks[akey];
            }
            std::ostringstream o;
            o << head("attack", ev_turn) << ",\"side\":\"" << (c.side ? "opp" : "me") << "\",\"id\":" << id
              << ",\"card\":" << qs(c.name) << ",\"zh\":" << qs(zh_of(c.name));
            if (c.atk >= 0) o << ",\"atk\":" << c.atk;
            o << ",\"target\":" << qs(hq ? "hq" : tid > 0 ? "unit" : "");
            if (tid > 0 && !hq) o << ",\"target_id\":" << tid << ",\"target_card\":" << qs(tname) << ",\"target_zh\":" << qs(zh_of(tname));
            o << ",\"by\":" << qs(how);
            if (just_played) o << ",\"just_played\":true";
            o << "}";
            (just_played ? post : pre).push_back(o.str());
        }
        for (int side = 0; side < 2; ++side) {
            int k = lr_of(side);
            if (hq_delta[k] <= 0) continue;
            hq_total[k] += hq_delta[k];
            hq_pending[k] += hq_delta[k];
            std::ostringstream o;
            o << head("hq_damage", ev_turn) << ",\"side\":\"" << (side ? "opp" : "me") << "\",\"amount\":" << hq_delta[k]
              << ",\"turn_total\":" << s.hq_damaged_turn[k] << ",\"match_total\":" << hq_total[k]
              << ",\"hq_left_est\":" << hq_left(k);
            if (hq_by[k] > 0) o << ",\"by_attack\":" << hq_by[k];
            o << "}";
            (hq_by[k] > 0 && !hq_by_post[k] ? pre : post).push_back(o.str());
        }
        // 显示层伤害条目（已过滤为玩家看得到的牌）：受伤 / 治疗后的精确血量，以及造成伤害的卡牌
        for (const auto& e : s.damage) {
            int64_t tb; memcpy(&tb, &e.time, 8);
            if (!dmg_seen.insert({e.id, tb}).second) continue;
            // 读到正在写入的队列元素（全 0 或未初始化的垃圾值，实测 amount = 1717986918），丢弃
            if ((e.kind.empty() && e.amount == 0) || e.amount < 0 || e.amount > 999) continue;   // 血量可以是负数（溢出伤害），不限
            const St* ts = st_of(e.id);
            if (!ts) continue;
            const bool hqc = is_hq_card(ts->name);
            hp_now[e.id] = e.new_value;
            if (hqc) {
                int k = lr_of(ts->side);
                hq_hp[k] = std::max(0, e.new_value);
                if (e.kind == "damage") hq_pending[k] = std::max(0, hq_pending[k] - e.amount);
            }
            std::string by = visible_target(cur, e.attacker);
            // kind 实测：damage 受伤 / gain 加血或防御增益 / set 防御被设为某值（bPositive 不可靠，不用）
            const bool dmg = e.kind == "damage" || (e.kind.empty() && !e.heal);
            std::string change = dmg ? std::to_string(-e.amount) : e.kind == "set" ? "null" : std::to_string(e.amount);
            // 反击推断：行动方的牌受到非行动方单位的伤害 = 它攻击了那个单位、吃了反击。
            // 攻击动画期间读数常不稳定被跳过，回合结束又把 attackCountThisTurn 清零，这样的攻击只能从这里补出来
            // 条件：伤害来自对方单位（指令伤害不算）、受伤的牌上一帧还在场上（上回合被打死、条目晚到的不算）、
            // 不在回合刚开始的 3 秒内（上回合的伤害动画可能延续到这里）
            auto prev = state.find(e.id);
            const bool was_on_board = prev != state.end() && (prev->second.loc == LOC_HQ || prev->second.loc == LOC_FRONT);
            if (dmg && !hqc && e.attacker > 0 && !by.empty() && active_side(ev_turn) == ts->side && !attacked_turn.count(e.id)
                && was_on_board && frames_since_edge > 12) {
                const St* as = st_of(e.attacker);
                auto aprev = state.find(e.attacker);            // 反击方也得上一帧在场上（亡语等弃牌堆里的效果不算）
                const bool att_on_board = aprev != state.end() && (aprev->second.loc == LOC_HQ || aprev->second.loc == LOC_FRONT);
                if (as && as->side != ts->side && !is_hq_card(as->name) && is_unit_card(as->name) && att_on_board) {
                    attacked_turn.insert(e.id);
                    inferred_turn[e.id] = e.attacker;
                    std::ostringstream a;
                    a << head("attack", ev_turn) << ",\"side\":\"" << (ts->side ? "opp" : "me") << "\",\"id\":" << e.id
                      << ",\"card\":" << qs(ts->name) << ",\"zh\":" << qs(zh_of(ts->name)) << ",\"target\":\"unit\""
                      << ",\"target_id\":" << e.attacker << ",\"target_card\":" << qs(by) << ",\"target_zh\":" << qs(zh_of(by))
                      << ",\"by\":\"counter_damage\",\"inferred\":true}";
                    post.push_back(a.str());
                }
            }
            std::ostringstream o;
            o << head("hp", ev_turn) << ",\"side\":\"" << (ts->side ? "opp" : "me") << "\",\"id\":" << e.id
              << ",\"card\":" << qs(ts->name) << ",\"zh\":" << qs(zh_of(ts->name));
            if (hqc) o << ",\"hq\":true";
            o << ",\"kind\":" << qs(e.kind) << ",\"amount\":" << e.amount << ",\"change\":" << change << ",\"hp\":" << e.new_value;
            if (!by.empty()) o << ",\"by_id\":" << e.attacker << ",\"by_card\":" << qs(by) << ",\"by_zh\":" << qs(zh_of(by));
            if (e.shock) o << ",\"shock\":true";
            o << "}";
            post.push_back(o.str());
        }
        // 疲劳：FatigueDamage* 是下一次疲劳伤害；增加 = 刚受到一次疲劳（牌库抽空，或卡牌效果让自己受疲劳伤害）
        for (int side = 0; side < 2; ++side) {
            int k = lr_of(side), now = s.fatigue[k];
            if (now >= 0 && prev_fatigue[k] >= 0 && now > prev_fatigue[k])
                post.push_back(head("fatigue", ev_turn) + ",\"side\":\"" + (side ? "opp" : "me") + "\",\"damage\":"
                     + std::to_string(prev_fatigue[k]) + ",\"next_damage\":" + std::to_string(now) + "}");
            if (now >= 0) prev_fatigue[k] = now;
        }
        for (const auto& [id, c] : cur) {
            if ((c.loc != LOC_HQ && c.loc != LOC_FRONT) || is_hq_card(c.name) || c.atk < 0) continue;
            auto it = state.find(id);
            if (it == state.end() || (it->second.loc != LOC_HQ && it->second.loc != LOC_FRONT)) continue;   // 进场的在 move 里带数值
            if (it->second.atk == c.atk && it->second.def == c.def) continue;
            std::ostringstream o;
            o << head("stats", ev_turn) << ",\"side\":\"" << (c.side ? "opp" : "me") << "\",\"id\":" << id
              << ",\"card\":" << qs(c.name) << ",\"zh\":" << qs(zh_of(c.name)) << ",\"atk\":" << c.atk << ",\"def\":" << c.def
              << ",\"prev_atk\":" << it->second.atk << ",\"prev_def\":" << it->second.def << "}";
            post.push_back(o.str());
        }
    }

    // 读取层出错（连接断开 / 重连）：不立刻结束本局——实测一次短暂断开会把同一局拆成两个文件。
    // 断开超过 60 秒才写 footer；期间重连回到同一局（match_key 不变）就接着记，并写一条 gap
    long long disc_ms = 0;
    std::string disc_err;                 // 断开时读取层的错误信息（写进 gap，查断开原因用）
    static const long long DISCONNECT_GRACE_MS = 60000;
    void on_disconnect(const MatchTracker* tr, const std::string& err = "") {
        if (!enabled || !open) return;
        long long now = unix_ms();
        if (!disc_ms) { disc_ms = now; disc_err = err; }
        else if (now - disc_ms > DISCONNECT_GRACE_MS) { finish("disconnected", tr); closed = false; key = 0; }
    }

    // 战斗日志里最后一条消灭了 id 的条目（destroy / multipledestroy）的发起者；-1 = 没有（战斗中阵亡不记这类条目）
    static int32_t log_destroyer(const Snapshot& s, int32_t id) {
        for (auto it = s.battle_log.rbegin(); it != s.battle_log.rend(); ++it)
            if ((it->type == "destroy" || it->type == "multipledestroy") && it->inst > 0 && it->inst != id
                && std::find(it->affected.begin(), it->affected.end(), id) != it->affected.end())
                return it->inst;
        return -1;
    }
    // 战斗日志 → log 事件。卡名只取玩家看得到的（visible_target：公开区 / 我方 / 曾公开的对方牌），
    // 对方被抽到 / 被开发、仍在隐藏区的牌只给 id
    void log_events(const TrackerView& v) {
        for (const auto& e : v.s.battle_log) {
            std::string sig = e.type + "|" + std::to_string(e.inst);
            for (int32_t a : e.affected) sig += "," + std::to_string(a);
            LogSeen& ls = log_seen[e.idx];
            if (ls.out == RESUMED) { ls.sig = ls.out = sig; continue; }                    // 重启前已写进同一文件
            if (ls.sig != sig) { ls.sig = sig; ls.stable = 0; }
            if (++ls.stable < LOG_SETTLE || ls.out == sig) continue;
            const bool revised = !ls.out.empty();
            ls.out = sig;
            auto card = [&](int32_t id) {
                std::string n = visible_target(state, id);
                return std::string(",\"card\":") + qs(n) + ",\"zh\":" + qs(zh_of(n));
            };
            std::ostringstream o;
            o << head("log", e.turn) << ",\"idx\":" << e.idx << ",\"kind\":" << qs(e.type)
              << ",\"side\":" << qs(e.owner == 1 ? "me" : e.owner == 0 ? "opp" : "") << ",\"inst\":" << e.inst << card(e.inst)
              << ",\"affected\":[";
            for (size_t k = 0; k < e.affected.size(); ++k)
                o << (k ? "," : "") << "{\"id\":" << e.affected[k] << card(e.affected[k]) << "}";
            o << "]";
            if (e.turn < 0) o << ",\"pre_attach\":true";
            if (revised) o << ",\"revised\":true";
            o << "}";
            emit(o.str());
        }
    }

    // 动作流 → action 事件（卡名只取玩家看得到的，同 log 事件）。另外：
    //  · 攻击另由 action_attacks 写 attack 事件（逐帧比对会漏掉落在不稳定帧里、又没有反击伤害可推断的攻击）
    //  · 对账：服务器发来的动作（action_id ≥ 0）序号应等于它在数组里的下标，对不上说明中间缺了动作，写 gap
    static const char* act_short(const std::string& t) {
        static const std::pair<const char*, const char*> K[] = {
            {"XActionPlayCardFromHand", "play"}, {"XActionAttackCard", "attack"}, {"XActionMoveCardToLine", "move"},
            {"XActionHandTargetSelected", "hand_target"}, {"XActionCardToDrawSelected", "choose"},
            {"XActionStartOfTurn", "turn_start"}, {"XActionEndOfTurn", "turn_end"}, {"XActionMulligan", "mulligan"},
            {"ActionEndMatch", "end_match"}, {"XStartOfGame", "start"}, {"ActionNewDeck", "new_deck"}, {"XActionCheat", "cheat"}};
        for (const auto& [full, sh] : K) if (t == full) return sh;
        return nullptr;
    }
    static bool all_digits(const std::string& x) {
        if (x.empty() || x.size() > 10) return false;
        for (size_t i = 0; i < x.size(); ++i) if (!(isdigit((unsigned char)x[i]) || (i == 0 && x[i] == '-' && x.size() > 1))) return false;
        return true;
    }
    // cur：本帧的可见位置表（卡名取最新的；在牌区比对之前调用时传入）；空 = 用上一帧的 state
    void action_events(const TrackerView& v, const std::map<int32_t, St>* cur = nullptr) {
        const std::map<int32_t, St>& names = cur ? *cur : state;
        const bool first = !act_started;
        if (!v.actions.empty()) act_started = true;
        const size_t n = v.actions.size();
        for (size_t k = 0; k < n; ++k) {
            const ViewAction& a = v.actions[k];
            if (first) act_pre.insert(a.idx);
            const std::string sig = a.type + "|" + std::to_string(a.args.size()) + "|" + std::to_string(a.subs.size());
            auto it = act_out.find(a.idx);
            if (it != act_out.end() && it->second == sig) continue;
            if (it != act_out.end() && it->second == RESUMED) { it->second = sig; continue; }   // 重启前已写进同一文件
            // 自己的操作先进数组，服务器结算的子动作稍后才补上：不等，先写出（排在它造成的效果之前，B-062），子动作到了再写一次（revised）
            const bool revised = it != act_out.end();
            act_out[a.idx] = sig;
            if (!revised && a.action_id >= 0 && a.action_id != a.idx && act_gap.insert(a.idx).second)
                emit(head("gap", a.turn) + ",\"kind\":\"action_index\",\"idx\":" + std::to_string(a.idx)
                     + ",\"action_id\":" + std::to_string(a.action_id) + "}");
            auto id_of = [&](const char* key) -> int32_t {
                for (const auto& [kk, x] : a.args) if (kk == key) return all_digits(x) ? atoi(x.c_str()) : -1;
                return -1;
            };
            const char* sh = act_short(a.type);
            const char* side = a.side == 0 ? "me" : a.side == 1 ? "opp" : "";
            std::ostringstream o;
            o << head("action", a.turn) << ",\"idx\":" << a.idx << ",\"act\":" << qs(sh ? sh : a.type) << ",\"side\":" << qs(side);
            auto card_fields = [&](const char* prefix, int32_t id) {
                if (id <= 0) return;
                std::string nm = visible_target(names, id);
                o << ",\"" << prefix << "id\":" << id;
                if (!nm.empty()) o << ",\"" << prefix << "card\":" << qs(nm) << ",\"" << prefix << "zh\":" << qs(zh_of(nm));
            };
            for (const auto& [arg, x] : a.args) {
                if (arg == "side") continue;                  // 回合开始 / 结束的 left / right：与 side 重复
                if (arg == "card" || arg == "attacker") card_fields("", id_of(arg.c_str()));
                else if (arg == "target") card_fields("target_", id_of("target"));
                else if (arg == "selected") card_fields("selected_", id_of("selected"));
                else if (all_digits(x)) o << ",\"" << arg << "\":" << x;
                else o << ",\"" << arg << "\":" << qs(x);
            }
            if (!a.subs.empty()) {
                o << ",\"subs\":[";
                for (size_t j = 0; j < a.subs.size(); ++j) {
                    const auto& sa = a.subs[j];
                    std::string nm = sa.name.rfind("ZAction", 0) == 0 ? sa.name.substr(7) : sa.name;
                    o << (j ? "," : "") << "{\"name\":" << qs(nm);
                    for (const auto& kv : sa.values) {
                        if (kv.name.empty() || kv.name == "name") continue;
                        o << ",\"" << esc(kv.name) << "\":";
                        if (kv.value != -1 || kv.text.empty()) o << kv.value;
                        else if (all_digits(kv.text)) o << kv.text;
                        else o << qs(kv.text);
                        if ((kv.name == "cardType" || kv.name == "card_type") && !kv.text.empty()) o << ",\"zh\":" << qs(zh_of(kv.text));
                    }
                    o << "}";
                }
                o << "]";
            }
            if (act_pre.count(a.idx)) o << ",\"pre_attach\":true";
            if (revised) o << ",\"revised\":true";
            o << "}";
            emit(o.str());
        }
    }

    // 调度汇总：调度中收集开局手牌（退回第一张之前出现在手里的牌，含发牌动画中陆续到的）；调度结束（进入对战 / 出过牌 /
    // 到第 2 回合）后，等换上的牌与退回的张数对齐（至少 1 秒、最多 10 秒，到第 2 回合或出过牌就不再等）再输出
    void mulligan_tick(const TrackerView& v) {
        if (mull_stage == 2) return;
        const Snapshot& s = v.s;
        const bool in_mull = s.turn <= 1 && !played_any && (s.pregame_state < 0 || s.pregame_state < 4);
        if (mull_stage == 0) {
            if (in_mull) {
                if (mull_ret.empty())
                    for (const auto& c : s.zones[v.mine][LOC_HAND])
                        if (!act_drawn.count(c.id) && std::find(mull_open.begin(), mull_open.end(), c.id) == mull_open.end()) {
                            mull_open.push_back(c.id); mull_names[c.id] = c.name;
                        }
                return;
            }
            mull_stage = 1; mull_wait = 0;
        }
        ++mull_wait;
        const bool aligned = mull_drawn.size() >= mull_ret.size();
        if (!((aligned && mull_wait >= 4) || mull_wait >= 40 || s.turn >= 2 || played_any)) return;
        mull_stage = 2;
        std::set<int32_t> ret(mull_ret.begin(), mull_ret.end());
        auto list = [&](const std::vector<int32_t>& ids, bool skip_ret) {
            std::string o = "[";
            bool f = true;
            for (int32_t id : ids) {
                if (skip_ret && ret.count(id)) continue;
                const std::string& nm = mull_names[id];
                o += std::string(f ? "" : ",") + "{\"id\":" + std::to_string(id) + ",\"card\":" + qs(nm) + ",\"zh\":" + qs(zh_of(nm)) + "}";
                f = false;
            }
            return o + "]";
        };
        std::string o = head("mulligan", 1) + ",\"known\":true,\"opening\":" + list(mull_open, false)
                      + ",\"returned\":" + list(mull_ret, false) + ",\"drawn\":" + list(mull_drawn, false)
                      + ",\"kept\":" + list(mull_open, true);
        if (!aligned) o += ",\"incomplete\":true";
        if (!v.s.actions_supported) o += ",\"no_actions\":true";
        emit(o + "}");
    }

    // 动作流里的攻击 → attack 事件（by "action"）。在逐帧比对之前调用：攻击动作在发起时就进数组，早于攻击计数增加，
    // 所以多数攻击由这里记下（目标是服务器给的，比 CurrentTarget 可靠：对方单位的 CurrentTarget 可能还停在部署效果的目标上），
    // 逐帧比对随后检测到同一次攻击时认领掉、不再重复；逐帧比对先到的，这里认领掉、不再重复。接入前的动作不补
    void action_attacks(const TrackerView& v) {
        for (const ViewAction& a : v.actions) {
            if (a.type != "XActionAttackCard" || act_pre.count(a.idx) || !act_started) continue;
            if (!act_attack_seen.insert(a.idx).second) continue;
            int32_t att = -1, tid = -1;
            for (const auto& [arg, x] : a.args) {
                if (arg == "attacker" && all_digits(x)) att = atoi(x.c_str());
                else if (arg == "target" && all_digits(x)) tid = atoi(x.c_str());
            }
            if (att <= 0) continue;
            const char* side = a.side == 0 ? "me" : a.side == 1 ? "opp" : "";
            auto akey = std::make_pair(a.turn, att);
            auto fa = frame_attacks.find(akey);
            if (fa != frame_attacks.end() && fa->second > 0) { --fa->second; continue; }
            if (a.turn == last_turn && inferred_turn.count(att)) continue;   // 已由反击伤害推断记下
            ++act_attacks[akey];
            if (a.turn == last_turn) attacked_turn.insert(att);
            std::string an = visible_target(state, att), tn = visible_target(state, tid);
            const bool hq = is_hq_card(tn);
            std::ostringstream q;
            q << head("attack", a.turn) << ",\"side\":" << qs(side) << ",\"id\":" << att << ",\"card\":" << qs(an) << ",\"zh\":" << qs(zh_of(an));
            auto ps = state.find(att);
            if (ps != state.end() && ps->second.atk >= 0) q << ",\"atk\":" << ps->second.atk;
            q << ",\"target\":" << qs(hq ? "hq" : tid > 0 ? "unit" : "");
            if (tid > 0 && !hq) {
                q << ",\"target_id\":" << tid;
                if (!tn.empty()) q << ",\"target_card\":" << qs(tn) << ",\"target_zh\":" << qs(zh_of(tn));
            }
            q << ",\"by\":\"action\"";
            for (const auto& sa : a.subs) {      // 我方攻击：服务器结算的伤害与是否消灭（子动作晚到时没有）
                if (sa.name != "ZActionAttackCard") continue;
                for (const auto& kv : sa.values) {
                    if (kv.name == "damageDefender") q << ",\"damage_dealt\":" << kv.value;
                    else if (kv.name == "damageAttacker") q << ",\"damage_taken\":" << kv.value;
                    else if (kv.name == "defenderDestroyed") q << ",\"target_destroyed\":" << (kv.value > 0 ? "true" : "false");
                    else if (kv.name == "attackerDestroyed") q << ",\"attacker_destroyed\":" << (kv.value > 0 ? "true" : "false");
                }
                break;
            }
            q << "}";
            emit(q.str());
        }
    }

    void update(const TrackerView& v, const MatchTracker& tr) {
        if (!enabled) return;
        const Snapshot& s = v.s;
        if (!s.error.empty()) return;
        arena_post(s);
        if (disc_ms && open) {
            if (!v.in_match && unix_ms() - disc_ms < DISCONNECT_GRACE_MS) return;   // 重连后的过渡帧
            if (v.in_match && s.match_key == key) {
                char b[32]; snprintf(b, sizeof b, "%.2f", (unix_ms() - disc_ms) / 1000.0);
                emit(head("gap", s.turn) + ",\"kind\":\"disconnect\",\"seconds\":" + b
                     + (disc_err.empty() ? std::string() : ",\"error\":" + qs(disc_err)) + "}");   // 断开期间的变化会在下一帧作为普通事件补出
                disc_ms = 0;
            } else { finish("disconnected", &tr); closed = false; key = 0; }
        }
        if (!v.in_match) { finish("left_match", &tr); closed = false; key = 0; return; }
        if (!s.stable) return;                                     // 读数不一致的帧不记
        bool new_key = s.match_key && s.match_key != key;
        bool turn_back = open && resync_turn < 0 && s.turn >= 0 && last_turn >= 0 && s.turn < last_turn;   // 重新同步的回放期回合会从小数起
        if (new_key || turn_back) { finish("next_match", &tr); closed = false; }
        if (closed) return;
        if (!open) { if (s.finished) { closed = true; key = s.match_key; return; } begin(v, tr); return; }
        ++frames;
        if (resync_tick(v, tr)) return;
        if (!mode_out && !mode_key(s, tr.reserve_mode).empty()) {   // 开局时没读到对局模式（主菜单还没建），之后读到了：补一条
            mode_out = true;
            emit(head("mode", s.turn) + "," + mode_fields(s, tr.reserve_mode) + "}");
        }
        if (so_out.empty() && !s.static_order_hash.empty()) {   // 开局时静态卡库顺序还没读到（或续写的记录）：补一条
            so_out = s.static_order_hash; save_static_order(s);
            emit(head("static_order", s.turn) + ",\"hash\":" + qs(so_out) + "}");
        }
        // 回合交界（与 MatchTracker 同规则）：回合号变化那一帧里的事件多半是上一回合最后的动作，
        // 记到上一回合，turn 事件放在本帧所有事件之后；例外是 id 表明正是新回合生成的牌
        const int turn = s.turn;
        const bool turn_edge = turn >= 0 && turn != last_turn;
        const int ev_turn = turn_edge && last_turn >= 0 ? last_turn : turn;
        auto turn_of = [&](int32_t id) { return turn_edge && id_generated(id) && id_gen_turn(id) == turn ? turn : ev_turn; };
        std::map<int32_t, St> cur = visible(v, tr);
        {   // 动作流里抽到我方手里的牌（不算调度换上的）
            const char* my_lr_text = v.mine == 0 ? "left" : "right";
            for (const auto& a : v.actions) {
                if (a.side != 0) continue;
                for (const auto& sa : a.subs) {
                    if (sa.name != "ZActionDrawCardFromDeck") continue;
                    int32_t cid = -1; bool mine = true;
                    for (const auto& kv : sa.values) {
                        if (kv.name == "cardID") cid = kv.value != -1 ? kv.value : atoi(kv.text.c_str());
                        else if (kv.name == "side" && !kv.text.empty() && kv.text != my_lr_text) mine = false;
                    }
                    if (cid > 0 && mine) act_drawn.insert(cid);
                }
            }
        }
        // 调度（换牌）：第 1 回合、还没有出过牌时，我方手牌 → 牌库是退回的牌；之后（实测可能晚一帧）
        // 同样张数的牌库 → 手牌是换上来的牌
        const bool mulligan_window = turn <= 1 && !played_any && (s.pregame_state < 0 || s.pregame_state <= 4);
        auto move_line = [&](int32_t id, int side, const std::string& name, int from, int to, int slot) {
            // 对方隐藏区 ↔ 隐藏区、且玩家不认得这张牌：不输出（只体现在张数里）
            bool from_hidden = from < 0 || !is_public(from), to_hidden = to < 0 || !is_public(to);
            if (side == 1 && from_hidden && to_hidden && name.empty()) return;
            const char* act = action_of(from, to, name);
            if (!strcmp(act, "play") && from == LOC_HAND && to == LOC_GRAVE && log_lists(s, "discard", id)) act = "discard";
            if (mulligan_window && side == 0 && from == LOC_HAND && to == LOC_DECK) {
                act = "mulligan_return"; ++mulligan_pending; mull_ret.push_back(id); mull_names[id] = name;
            } else if (mulligan_pending > 0 && side == 0 && from == LOC_DECK && to == LOC_HAND && !act_drawn.count(id)) {
                act = "mulligan_draw"; --mulligan_pending; mull_drawn.push_back(id); mull_names[id] = name;
            }
            if (!strcmp(act, "play")) { played_any = true; mulligan_pending = 0; }
            int t = turn_of(id);
            if (side == 1 && from == LOC_HAND) ++opp_from_hand;
            int pay = (from == LOC_HAND && to >= 0 && is_public(to)) ? spend_play(side, id, name, t) : -1;
            // 行动方投票：从手牌打出单位 / 指令（反制在对方回合触发，不计）
            if (!strcmp(act, "play") && t >= 0) {
                const CardDetail* d = detail_of(name);
                if (!(d && !strcmp(d->type, "反制"))) ++votes[t & 1][side];
            }
            std::ostringstream o;
            o << head("move", t) << ",\"side\":\"" << (side ? "opp" : "me") << "\",\"action\":\""
              << act << "\",\"id\":" << id << ",\"card\":" << qs(name)
              << ",\"zh\":" << qs(zh_of(name)) << ",\"from\":" << qs(from < 0 ? "" : loc_name(from))
              << ",\"to\":" << qs(to < 0 ? "" : loc_name(to));
            if (slot >= 0 && (to == LOC_HQ || to == LOC_FRONT)) o << ",\"slot\":" << slot;
            if (to == LOC_HQ || to == LOC_FRONT) {
                auto ci = cur.find(id);
                if (ci != cur.end() && ci->second.atk >= 0) o << ",\"atk\":" << ci->second.atk << ",\"def\":" << ci->second.def;
            }
            if (from == LOC_HAND && to >= 0 && is_public(to) && !attacked_now.count(id)) {   // 打出时选的目标（部署效果 / 指令），只给公开目标
                auto ci = cur.find(id);
                int32_t tg = ci != cur.end() ? ci->second.target : -1;
                std::string tn = visible_target(cur, tg);
                if (!tn.empty()) o << ",\"target_id\":" << tg << ",\"target_card\":" << qs(tn) << ",\"target_zh\":" << qs(zh_of(tn));
            }
            if (to == LOC_GRAVE && (from == LOC_HQ || from == LOC_FRONT)) {   // 被效果消灭：战斗日志里消灭它的牌
                int32_t by = log_destroyer(s, id);
                std::string bn = visible_target(cur, by);
                if (by > 0) {
                    o << ",\"destroyed_by\":" << by;
                    if (!bn.empty()) o << ",\"destroyed_by_card\":" << qs(bn) << ",\"destroyed_by_zh\":" << qs(zh_of(bn));
                }
            }
            if (side == 1 && (to == LOC_HQ || to == LOC_FRONT)) {
                auto ci = cur.find(id);
                if (ci != cur.end() && ci->second.covert) o << ",\"covert\":true";
            }
            o << ",\"origin\":\"" << origin_of(tr, side, id) << "\"";
            if (id_generated(id)) o << ",\"gen_turn\":" << id_gen_turn(id);
            if (side == 0 && from < 0 && id_generated(id)) {   // 我方局内生成的牌：来源（MatchTracker.my_src；B-060 记录页“A 将 B 洗入 / 加入……”）
                auto ms = tr.my_src.find(id);
                if (ms != tr.my_src.end() && !ms->second.src.empty())
                    o << ",\"source\":" << qs(ms->second.src) << ",\"source_zh\":" << qs(zh_of(ms->second.src))
                      << ",\"source_exact\":" << (ms->second.exact ? "true" : "false");
            }
            if (pay >= 0) o << ",\"cost\":" << pay;
            o << "}";
            emit(o.str());
        };
        if (first_side < 0) first_side = s.starting_side == v.mine + 1 ? 0 : s.starting_side == v.opp + 1 ? 1 : -1;
        opp_from_hand = 0;
        if (s.op_kredits_spent >= 0) {                     // 单位行动费用（回合开始清零）
            int a = active_side(ev_turn);
            if (prev_op >= 0 && s.op_kredits_spent > prev_op && a >= 0 && kr_est[a] >= 0)
                kr_est[a] = std::max(0, kr_est[a] - (s.op_kredits_spent - prev_op));
            prev_op = s.op_kredits_spent;
        }
        std::vector<std::string> pre, post;
        // 动作流先于本帧的牌区变化：出牌 / 选择是因，生成 / 摧毁 / 伤害等是果（B-062）
        action_events(v, &cur);
        action_attacks(v);
        battle_events(v, cur, ev_turn, pre, post);
        for (const auto& l : pre) emit(l);
        // 同一帧内按因果排序：0 我方手牌 → 牌库（调度退回先于换上）· 1 从手牌打出 · [post 战斗事件] · 2 其余
        // （打出造成的生成 / 摧毁 / 回手排在出牌之后）。每档内我方先、对方后，按 id
        auto tier_of = [&](int32_t id, const St& c) {
            auto pv = state.find(id);
            if (pv == state.end()) return 2;
            if (c.side == 0 && c.loc == LOC_DECK && pv->second.loc == LOC_HAND) return 0;
            if (pv->second.loc == LOC_HAND && is_public(c.loc)) return 1;
            return 2;
        };
        for (int tier = 0; tier < 3; ++tier) {
          if (tier == 2) for (const auto& l : post) emit(l);
          for (int side = 0; side < 2; ++side) {
            for (const auto& [id, c] : cur) {
                if (c.side != side || tier_of(id, c) != tier) continue;
                if (is_hq_card(c.name)) continue;
                auto it = state.find(id);
                missing.erase(id);
                std::string name = c.name;
                if (side == 1 && name.empty() && opp_named_hidden.count(id) && it != state.end()) name = it->second.name;
                if (it == state.end()) move_line(id, side, name, -1, c.loc, c.slot);
                else if (it->second.loc != c.loc) move_line(id, side, name, it->second.loc, c.loc, c.slot);
                else if (side == 1 && it->second.covert && !c.covert && !name.empty() && (c.loc == LOC_HQ || c.loc == LOC_FRONT))
                    emit(head("reveal", ev_turn) + ",\"side\":\"opp\",\"id\":" + std::to_string(id) + ",\"card\":" + qs(name)
                         + ",\"zh\":" + qs(zh_of(name)) + ",\"where\":\"" + LOC_NAMES[c.loc] + "\",\"covert\":true}");   // 隐蔽单位被揭示
                if (side == 1 && !name.empty()) opp_named_hidden.insert(id);
            }
          }
        }
        // 缺失去抖：连续 MISSING_FRAMES 帧不见才记“移出”
        for (auto it = state.begin(); it != state.end();) {
            if (cur.count(it->first)) { ++it; continue; }
            int n = ++missing[it->first];
            if (n < MISSING_FRAMES) { cur[it->first] = it->second; ++it; continue; }   // 暂时保留旧位置
            const St& o = it->second;
            if (o.side == 0 && o.loc == LOC_HAND && active_side(ev_turn) == 0) {   // 我方放下反制：离开手牌、不进公开区
                const CardDetail* d = detail_of(o.name);
                if (d && !strcmp(d->type, "反制")) {
                    int c = o.cost >= 0 ? o.cost : d->cost;
                    if (kr_est[0] >= 0 && c >= 0) kr_est[0] = std::max(0, kr_est[0] - c);
                }
            }
            if (!is_hq_card(o.name)) move_line(it->first, o.side, o.side == 1 && !opp_named_hidden.count(it->first) ? "" : o.name,
                                               o.loc, -1, -1);
            missing.erase(it->first);
            it = state.erase(it);
        }
        // 保留隐藏牌的已知卡名（公开后回到隐藏区仍认得）
        for (auto& [id, c] : cur)
            if (c.side == 1 && c.name.empty() && opp_named_hidden.count(id)) {
                auto it = state.find(id);
                if (it != state.end()) c.name = it->second.name;
            }
        state = std::move(cur);
        log_events(v);
        // 对方明牌（情报 / 揭示）
        auto reveal = [&](const std::vector<KnownCard>& ks, int loc) {
            for (const auto& kc : ks) {
                if (!revealed_out.insert(kc.id).second) continue;
                opp_named_hidden.insert(kc.id);
                std::ostringstream o;
                o << head("reveal", ev_turn) << ",\"side\":\"opp\",\"id\":" << kc.id << ",\"card\":" << qs(kc.name)
                  << ",\"zh\":" << qs(zh_of(kc.name)) << ",\"where\":\"" << LOC_NAMES[loc] << "\"";
                if (kc.pos > 0) o << ",\"pos_from_top\":" << kc.pos;
                o << "}";
                emit(o.str());
            }
        };
        reveal(v.opp_hand_revealed, LOC_HAND);
        reveal(v.opp_deck_revealed, LOC_DECK);
        // 对方隐藏区张数；自己回合里手牌减少多于公开打出的张数 → 可能放了反制，费用未知
        if (opp_hand >= 0 && (int)v.opp_hand_count < opp_hand && opp_hand - (int)v.opp_hand_count > opp_from_hand
            && active_side(ev_turn) == 1)
            kr_unc[1] = true;
        if ((int)v.opp_hand_count != opp_hand || v.opp_deck_count != opp_deck) {
            emit(head("opp_hidden", ev_turn) + ",\"hand\":" + std::to_string(v.opp_hand_count) + ",\"deck\":"
                 + std::to_string(v.opp_deck_count) + ",\"hand_delta\":" + std::to_string((int)v.opp_hand_count - opp_hand)
                 + ",\"deck_delta\":" + std::to_string(v.opp_deck_count - opp_deck) + "}");
            opp_hand = (int)v.opp_hand_count; opp_deck = v.opp_deck_count;
        }
        // 对方衍生牌（进入隐藏区）：首次出现与归因变化时输出
        for (const auto& h : tr.gen_hints) {
            std::string sig = h.src + "|" + h.name + "|" + (h.exact ? "1" : "0") + "|" + std::to_string(h.wx);
            auto it = gen_out.find(h.id);
            if (it != gen_out.end() && it->second == sig) continue;
            bool upd = it != gen_out.end();
            gen_out[h.id] = sig;
            static const char* HOW[5] = {"time_window", "play_order", "spawner_field", "spawn_timing", "convert"};
            std::ostringstream o;
            o << head("opp_generated", h.turn) << ",\"update\":" << (upd ? "true" : "false") << ",\"id\":" << h.id
              << ",\"gen_turn\":" << h.turn << ",\"where\":\"" << LOC_NAMES[h.where] << "\",\"source\":" << qs(h.src)
              << ",\"source_zh\":" << qs(zh_of(h.src)) << ",\"source_exact\":" << (h.exact ? "true" : "false")
              << ",\"source_by\":\"" << HOW[h.how] << "\",\"card\":" << qs(h.name) << ",\"zh\":" << qs(zh_of(h.name));
            if (h.wx) o << ",\"weather\":\"" << WX_KEYS[h.wx] << "\"";
            o << "}";
            emit(o.str());
        }
        if (turn_edge) {
            size_t mh = s.zones[v.mine][LOC_HAND].size();
            size_t md = (v.mine == 0 ? s.deck_ids_left : s.deck_ids_right).size();
            std::string act = s.local_turn >= 0 ? (s.local_turn ? "me" : "opp") : active_of(turn);
            emit(head("turn", turn) + ",\"active\":" + qs(act) + ",\"me\":{\"hand\":" + std::to_string(mh)
                 + ",\"deck\":" + std::to_string(md) + "},\"opp\":{\"hand\":" + std::to_string(v.opp_hand_count)
                 + ",\"deck\":" + std::to_string(v.opp_deck_count) + "}}");
            last_turn = turn;
            for (int k = 0; k < 2; ++k) kr_slots[k] = slots_for(k, turn, v);
            int a = active_side(turn);
            if (a >= 0) { kr_est[a] = kr_slots[a]; kr_unc[a] = false; ui_at_edge[a] = a == 0 ? s.ui_kredits_mine : s.ui_kredits_enemy; }
            frames_since_edge = 0;
            attacked_turn.clear();
            inferred_turn.clear();
            state_pending = turn; state_wait = 0;
        }
        mulligan_tick(v);
        kredit_lines(v, turn);
        if (state_pending >= 0) {      // 局面快照：再等行动方费用补满动画结束、估算已按界面值校正（最多 STATE_MAX 帧）
            ++state_wait;
            const int a = active_side(turn);
            const int ui = a == 0 ? s.ui_kredits_mine : a == 1 ? s.ui_kredits_enemy : -1;
            const bool kr_ready = a < 0 || ui < 0 || (ui_stable[a] >= 1 && ui != ui_at_edge[a]);
            if (state_wait >= STATE_SETTLE && (kr_ready || state_wait >= STATE_MAX)) {
                if (state_pending == turn && !s.finished) state_event(v, turn);
                state_pending = -1;
            }
        }
        if (!opp_deck_out && !v.opp_decklist.empty()) {   // 对局结束后游戏公开的对方完整卡组（footer 之前）
            std::ostringstream o;
            int total = 0;
            o << head("opp_deck", turn) << ",\"cards\":[";
            for (size_t i = 0; i < v.opp_decklist.size(); ++i) {
                const auto& [nm, n] = v.opp_decklist[i];
                o << (i ? "," : "") << "{\"card\":" << qs(nm) << ",\"zh\":" << qs(zh_of(nm)) << ",\"count\":" << n << "}";
                total += n;
            }
            o << "],\"total\":" << total << "}";
            emit(o.str());
            opp_deck_out = true;
        }
        if (s.winner_side > 0) winner = s.winner_side;
        if (s.finished && (winner > 0 || s.winner_side < 0 || ++finish_wait >= 8)) finish("finished", &tr);
        else if (file.is_open()) file.flush();
    }
};
static MatchRecorder g_rec;   // 只在轮询线程（持 g_app.mtx）里使用

