// app_cpp/src/page_history.hpp — 主窗口“对局记录”页
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- 对局记录页（B-039）
// live\matches\*.jsonl（MatchRecorder 写的对局记录）→ 列表（胜负 / 开局时间 / 时长 / 回合 / 国家）、双方卡组、按回合的详细记录。
// 记录本身只含玩家看得到的信息；整理时对方的牌只用该事件自己记下的卡名，不拿之后才公开的卡名回填之前的事件
// （否则会知道“当时对方抽到 / 选中的是哪张”）。我方的牌本来可见，按 id 补全卡名。仅 UI 线程。
struct HistCard { std::string name; int count = 0; };
enum HistKind { HE_PLAY = 0, HE_ATTACK, HE_MOVE, HE_DRAW, HE_DEATH, HE_HQ, HE_MULL, HE_OTHER, HE_END, HE_CHOICE, HE_EFFECT };
struct HistEvent {
    int turn = 0;                        // 0 = 开局（调度）
    int side = -1;                       // 0 我方 1 对方 -1 不分
    int kind = HE_OTHER;
    std::string card;                    // 主卡（卡图 / 点击看详情），空 = 无
    std::wstring line;                   // 一行说明
    // 卡图标签行（head 非空：调度、开发 / 预报的选项）：标题 + 每张牌一个卡图标签（像卡组列表那样），tail 为补充说明；
    // hl ≥ 0 = 强调第几张（开发 / 预报选中的那张）
    std::wstring head, tail;
    std::vector<std::string> cards;
    int hl = -1;
    // 效果行（“A 将 B、C 洗入 / 加入 友方 / 敌方 牌库 / 手牌”，B-060）：同一来源、同一去处的相邻几条合并成一行；cards 是被洗入 / 加入的牌
    std::string fx_key, fx_src;
    std::wstring fx_tail;
};
struct HistMatch {
    std::wstring file;                   // 文件名（不含目录）：列表的选中键
    uint64_t size = 0;
    FILETIME mtime{};
    int schema = 0, joined = 1, turns = 0;
    std::string start;                   // header.start（本地时间 ISO）
    double dur = 0;                      // 秒
    std::string result;                  // win / loss / ""（未结束 / 未知）
    bool has_footer = false;
    std::wstring end_note;               // 总部被摧毁 / 对方投降 / 未完成（离开对局）……
    std::string first;                   // me / opp
    std::string mode;                    // 对局模式（header.mode.name：standard / classic / arena / tournament …；空 = 未知）
    bool vs_ai = false;                  // 对手是 AI（header.mode.vs_ai：对战匹配转人机等）
    int arena_w0 = -1, arena_l0 = -1;    // 竞技场：开局时本轮战绩（header.arena）；-1 = 没有
    int arena_w1 = -1, arena_l1 = -1;    // 竞技场：这局结算后的战绩（arena_result）
    std::string ko0, ko1;                // 淘汰赛（钢铁赛等）：开局时 / 结算后的进度（header.knockout.status / knockout_result）
    std::string ko_kind;                 // 淘汰赛种类（header.knockout.kind：iron / blitz / classic / boot_camp / brawl）
    std::string deck_name;               // 我方套牌名（header.my_deck.name，B-078）；空 = 没记下（旧记录 / 竞技场 / 没读到）
    long long deck_id = -1;              // 我方套牌编号（header.my_deck.id，改卡组后不变）
    // 结算段位（rank_result，B-076）：段位 / 星 / 军官俱乐部名次与分数的前后值；has_rank = false 时没有
    bool has_rank = false;
    int rank0 = -1, rank1 = -1, stars0 = -1, stars1 = -1, club0 = -1, club1 = -1, elo0 = -1, elo1 = -1;
    std::string me_main, me_ally, opp_main, opp_ally, my_hq, opp_hq;
    std::vector<HistCard> my_deck, opp_deck;   // 只有开局套牌，局内衍生的牌不列
    int my_total = 0, opp_total = 0;
    bool opp_full = false;               // opp_deck 是对局结束后游戏公开的对方完整卡组（opp_deck 事件）；否则只有公开过的牌
    std::map<int, std::string> turn_active;   // 回合 → me / opp
    std::vector<HistEvent> events;
};

static std::wstring hist_nation(const std::string& key) {
    for (int k = 1; k < 11; ++k) if (key == kNationKeys[k]) return kNationZh[k];
    return key.empty() ? L"" : widen(key);
}
static std::wstring hist_factions(const std::string& main_key, const std::string& ally_key) {
    std::wstring a = hist_nation(main_key), b = hist_nation(ally_key);
    if (a.empty()) return L"?";
    return b.empty() ? a : a + L" + " + b;
}
// "2026-11-15T13:36:46" → "11-15 13:36"
static std::wstring hist_time(const std::string& iso) {
    if (iso.size() < 16) return widen(iso);
    return widen(iso.substr(5, 5) + " " + iso.substr(11, 5));
}
static std::wstring hist_duration(double sec) {
    if (sec <= 0) return L"";
    const int s = (int)(sec + 0.5);
    return s >= 60 ? std::to_wstring(s / 60) + L" 分 " + std::to_wstring(s % 60) + L" 秒" : std::to_wstring(s) + L" 秒";
}
static std::wstring hist_side_text(int side) { return side == 0 ? L"我方" : side == 1 ? L"对方" : L""; }
// 记录里的 turn 是游戏的回合计数（双方各行动一次各算一个）；界面上双方都行动过才算一个完整回合：第 1、2 → 第 1 回合
static int hist_round(int turn) { return turn_round(turn); }

// 对局模式（B-058）：筛选按钮的顺序与名字。键同 MatchRecorder::game_mode_key；"" = 未知（旧记录 / 没读到）
// 淘汰赛按赛事分开（B-073）：tour_ + MatchRecorder::knockout_kind；认不出赛事的仍归“锦标赛”
static const char* const kHistModes[] = {"standard", "classic", "tour_iron", "tour_blitz", "tour_classic", "tour_boot_camp", "tour_brawl",
                                         "tournament", "arena", "battle_code", "training", "campaign", ""};
static const int HIST_MODE_N = (int)(sizeof(kHistModes) / sizeof(kHistModes[0]));
static const int HIST_MODE_TOUR = HIST_MODE_N;   // 筛选“锦标赛”（全部赛事）：g_hist_mode 取这个值
// 时间筛选（B-097）：对局记录页与统计页各自一份，可与模式筛选叠加。按开局时间（header.start，本地时间）与今天的日期比；
// 本周从周一算起。开局时间没记下的对局只在“全部时间”里出现
enum HistPeriod { HP_ALL = 0, HP_TODAY, HP_WEEK, HP_MONTH, HP_COUNT };
static const wchar_t* const kHistPeriodZh[HP_COUNT] = {L"全部时间", L"今天", L"本周", L"本月"};
// 时间段的起始日期 "YYYY-MM-DD"（今天为 d）；HP_ALL / 出错返回空 = 不限
static std::string hist_period_from(int period, SYSTEMTIME d) {
    if (period <= HP_ALL || period >= HP_COUNT) return {};
    d.wHour = d.wMinute = d.wSecond = d.wMilliseconds = 0;
    if (period == HP_MONTH) d.wDay = 1;
    else if (period == HP_WEEK) {
        FILETIME ft;
        if (!SystemTimeToFileTime(&d, &ft)) return {};
        SYSTEMTIME n;
        if (!FileTimeToSystemTime(&ft, &n)) return {};   // 由日期重新算出星期几（调用方的 wDayOfWeek 可能没填）
        ULARGE_INTEGER u; u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
        u.QuadPart -= (ULONGLONG)((n.wDayOfWeek + 6) % 7) * 864000000000ULL;   // 退回到周一（一天 = 864e9 个 100ns）
        ft.dwLowDateTime = u.LowPart; ft.dwHighDateTime = u.HighPart;
        if (!FileTimeToSystemTime(&ft, &d)) return {};
    }
    char b[16];
    snprintf(b, sizeof b, "%04d-%02d-%02d", (int)d.wYear, (int)d.wMonth, (int)d.wDay);
    return b;
}
// 按当前本地日期的起始日期（每秒最多重算一次，跨过零点后自动换天）
static std::string hist_period_now(int period) {
    if (period <= HP_ALL || period >= HP_COUNT) return {};
    static ULONGLONG at = 0;
    static std::string cache[HP_COUNT];
    const ULONGLONG now = GetTickCount64();
    if (!at || now - at >= 1000) {
        SYSTEMTIME t; GetLocalTime(&t);
        for (int p = HP_TODAY; p < HP_COUNT; ++p) cache[p] = hist_period_from(p, t);
        at = now;
    }
    return cache[period];
}
static bool hist_in_period(const std::string& start, const std::string& from) {
    return from.empty() || (start.size() >= 10 && start.compare(0, 10, from) >= 0);
}
// 锦标赛一族（B-078）：各赛事 tour_* 与认不出赛事的 tournament，界面上都作为“锦标赛”的子项
static bool hist_is_tour(const std::string& k) { return k == "tournament" || k.rfind("tour_", 0) == 0; }
static std::wstring hist_mode_zh(const std::string& k) {
    if (k == "standard") return L"标准";
    if (k == "classic") return L"经典";
    if (k == "tournament") return L"锦标赛";
    if (k == "tour_iron") return L"钢铁赛";
    if (k == "tour_blitz") return L"闪击赛";
    if (k == "tour_classic") return L"经典赛";
    if (k == "tour_boot_camp") return L"练兵赛";
    if (k == "tour_brawl") return L"乱斗赛";
    if (k == "arena") return L"竞技场";
    if (k == "battle_code") return L"好友对战";
    if (k == "training") return L"训练";
    if (k == "campaign") return L"战役";
    return L"未归类";
}
// 锦标赛子项的名字：认不出赛事的叫“其他赛事”
static std::wstring hist_tour_sub_zh(const std::string& k) { return k == "tournament" ? L"其他赛事" : hist_mode_zh(k); }
// 带上所属大类的模式名：钢铁赛 → “锦标赛 · 钢铁赛”；其余同 hist_mode_zh
static std::wstring hist_mode_full(const std::string& k) {
    return k.rfind("tour_", 0) == 0 ? L"锦标赛 · " + hist_mode_zh(k) : hist_mode_zh(k);
}
// 列表 / 概要里的模式文字：竞技场带上本轮第几局与结算后的战绩
static std::wstring hist_mode_label(const HistMatch& m) {
    std::wstring s = hist_mode_full(m.mode);
    if (m.vs_ai && m.mode != "training" && m.mode != "campaign") s += L"（人机）";
    if (m.arena_w0 >= 0) s += L" 第 " + std::to_wstring(m.arena_w0 + m.arena_l0 + 1) + L" 局";
    if (m.arena_w1 >= 0) s += L"（" + std::to_wstring(m.arena_w1) + L" 胜 " + std::to_wstring(m.arena_l1) + L" 负）";
    // 淘汰赛：round_one / two / three = 第 1–3 轮；结算后 loss_N = 出局，champion = 夺冠，进到下一轮 = 晋级
    auto round_of = [](const std::string& st) {
        return st == "round_one" ? 1 : st == "round_two" ? 2 : st == "round_three" ? 3 : 0;
    };
    if (const int r = round_of(m.ko0)) s += L" 第 " + std::to_wstring(r) + L" 轮";
    if (m.ko1 == "champion") s += L"（夺冠）";
    else if (m.ko1.rfind("loss_", 0) == 0) s += L"（出局）";
    else if (round_of(m.ko1) > round_of(m.ko0)) s += L"（晋级）";
    return s;
}

// 一局记录（jsonl 全文）→ HistMatch。解析不了的行跳过；没有 footer（崩溃 / 断开）也照样整理
static HistMatch hist_parse(const std::string& content) {
    HistMatch m;
    std::vector<JVal> rows;
    {
        size_t p = 0;
        while (p < content.size()) {
            size_t e = content.find('\n', p);
            if (e == std::string::npos) e = content.size();
            std::string ln = content.substr(p, e - p);
            p = e + 1;
            while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ')) ln.pop_back();
            if (ln.empty()) continue;
            JVal jv; std::string err;
            if (json_parse(ln, jv, err) && jv.t == JVal::OBJ) rows.push_back(std::move(jv));
        }
    }
    auto str = [](const JVal& o, const char* k) -> std::string {
        const JVal* x = o.get(k);
        return x && x->t == JVal::STR ? x->s : std::string();
    };
    auto num = [](const JVal& o, const char* k, double def = -1) -> double {
        const JVal* x = o.get(k);
        return x && x->t == JVal::NUM ? x->n : def;
    };
    auto boolean = [](const JVal& o, const char* k) { const JVal* x = o.get(k); return x && x->t == JVal::BOOL && x->b; };
    // 第一遍：我方的牌 id → 卡名；有没有动作流
    std::map<int32_t, std::string> my_names;
    std::map<int32_t, const JVal*> act_final;     // 动作序号 → 最后一版（子动作最全；revised 的以最后一条为准）
    std::set<int32_t> covert_ids;                 // 对方以隐蔽单位（背面朝上）进场的牌
    bool has_actions = false, has_mull = false;
    std::string my_lr = "left";
    for (const JVal& r : rows) {
        const std::string t = str(r, "type");
        if (t == "header") {
            my_lr = str(r, "local_side");
            if (const JVal* me = r.get("me"))
                for (const char* zone : {"hand", "hq", "frontline", "discard"})
                    if (const JVal* lst = me->get(zone))
                        for (const JVal& c : lst->items) if (!str(c, "card").empty()) my_names[(int32_t)num(c, "id")] = str(c, "card");
        } else if (t == "action") { has_actions = true; act_final[(int32_t)num(r, "idx")] = &r; }
        else if (t == "mulligan" && boolean(r, "known")) has_mull = true;
        else if (t == "move" && boolean(r, "covert") && str(r, "side") == "opp") covert_ids.insert((int32_t)num(r, "id"));
        if (str(r, "side") == "me" && r.get("id") && !str(r, "card").empty()) my_names[(int32_t)num(r, "id")] = str(r, "card");
    }
    // 我方操作的子动作（服务器结算结果）：已在“开发 / 洗入 / 加入”行里列出的牌，move 的 created 不再重复列
    auto subs_of = [](const JVal& r) -> const std::vector<JVal>* { const JVal* x = r.get("subs"); return x && x->t == JVal::ARR ? &x->items : nullptr; };
    std::set<int32_t> fx_covered;
    std::set<int32_t> opp_deck_ids;               // 放进 / 送回对方牌库、卡名已知的牌：对方之后抽到时只写“抽取 A”
    std::set<std::pair<int32_t, int>> opp_drawn;  // 已写过“抽取”的 {id, 回合}（同一次抽牌可能有 opp_generated 和 move 两条）
    for (const auto& [idx, rp] : act_final) {
        if (str(*rp, "side") != "me" || str(*rp, "act") == "mulligan") continue;
        if (const auto* subs = subs_of(*rp))
            for (const JVal& sa : *subs) {
                const std::string n = str(sa, "name"), loc = str(sa, "location");
                if ((n == "CreateNonVisualCard" && (loc.rfind("Deck_", 0) == 0 || loc.rfind("Hand_", 0) == 0)) || n == "CardToDrawSelected")
                    fx_covered.insert((int32_t)num(sa, "cardID"));
                if (n == "CreateNonVisualCard" && loc.rfind("Deck_", 0) == 0) opp_deck_ids.insert((int32_t)num(sa, "cardID"));
            }
    }
    auto is_hq = [](const std::string& n) { return n.rfind("card_location_", 0) == 0; };
    // 卡名：事件里记下的优先；我方的牌按 id 补全
    auto name_of = [&](const JVal& r, const char* idk, const char* cardk, bool mine) -> std::string {
        std::string n = str(r, cardk);
        if (n.empty() && mine) { auto it = my_names.find((int32_t)num(r, idk)); if (it != my_names.end()) n = it->second; }
        return n;
    };
    auto label = [](const std::string& n) { return n.empty() ? std::wstring(L"未知卡牌") : card_label(n, 0); };
    // 目标：总部卡写成“我方总部 / 对方总部”
    auto target_label = [&](const std::string& n) {
        if (!is_hq(n)) return label(n);
        return std::wstring(!m.my_hq.empty() && n == m.my_hq ? L"我方总部" : L"对方总部");
    };
    std::map<int32_t, std::string> opp_seen;      // 对方公开过的牌：id → 卡名（卡组汇总用）
    std::map<std::string, int> my_cnt;            // header 里我方的牌按卡名计数
    std::map<int32_t, size_t> act_pos;            // 动作序号 → events 下标（revised 的动作替换之前那条）
    std::map<std::string, int> opp_full;          // opp_deck 事件：对方完整卡组
    double last_t = 0;
    std::vector<HistEvent> mull;                  // 调度：换前起手 / 换出 / 换回 / 换后起手 四行
    std::map<int32_t, std::vector<std::string>> pending;   // 我方：等待选择的开发 / 预报选项（打出的牌 id → 选项）
    std::set<std::string> opp_choose;             // 对方开发 / 预报过的来源卡（它加入手牌的衍生牌不再另列一行）
    // 效果行：actor 0 我方 1 对方；zone 0 牌库（洗入：新生成的牌）1 手牌（加入）2 牌库（放入：已有的牌移进牌库，位置不定）；
    // to_me = 去的是我方的牌库 / 手牌。
    // 与上一行同一来源、同一去处时合并（“A 将 B、C 洗入……”）
    auto add_fx = [&](int turn, int actor, const std::string& src, int zone, bool to_me, const std::string& card, bool exact) {
        const wchar_t* who = (actor == 0) == to_me ? L"友方" : L"敌方";
        const std::string key = std::to_string(turn) + "|" + std::to_string(actor) + "|" + src + "|" + std::to_string(zone)
                              + "|" + (to_me ? "m" : "o") + (exact ? "" : "?");
        if (m.events.empty() || m.events.back().fx_key != key) {
            HistEvent e; e.turn = turn; e.side = actor; e.kind = HE_EFFECT; e.card = src;
            e.fx_key = key; e.fx_src = src;
            e.fx_tail = std::wstring(zone == 0 ? L" 洗入 " : zone == 1 ? L" 加入 " : L" 放入 ") + who + (zone == 1 ? L"手牌" : L"牌库")
                      + (exact ? L"" : L"（推测来源）");
            m.events.push_back(std::move(e));
        }
        HistEvent& e = m.events.back();
        e.cards.push_back(card);
        std::vector<std::pair<std::string, int>> cnt;            // 同名合并成“×N”，按出现顺序
        for (const auto& c : e.cards) {
            auto it = std::find_if(cnt.begin(), cnt.end(), [&](const auto& x) { return x.first == c; });
            if (it == cnt.end()) cnt.push_back({c, 1}); else ++it->second;
        }
        std::wstring list;
        for (const auto& [c, n] : cnt) list += (list.empty() ? L"" : L"、") + label(c) + (n > 1 ? L" ×" + std::to_wstring(n) : L"");
        e.line = label(e.fx_src) + L" 将 " + list + e.fx_tail;
    };
    std::vector<HistEvent> deferred;              // 归到后面回合的行（对方回合开始时抽到的牌）
    auto flush_deferred = [&](int upto) {
        for (auto it = deferred.begin(); it != deferred.end();)
            if (it->turn <= upto) { m.events.push_back(std::move(*it)); it = deferred.erase(it); } else ++it;
    };
    // 总部的伤害条目（hp 事件，hq = true）：结算后的精确血量，给 hq_damage 行配对用
    struct HqHp { int side; int amount; int hp; double t; bool used; };
    std::vector<HqHp> hq_hp_ev;
    for (const JVal& r : rows) {
        if (str(r, "type") != "hp" || !boolean(r, "hq") || str(r, "kind") != "damage") continue;
        const int amount = (int)num(r, "amount", -1), hp = (int)num(r, "hp", -1);
        const std::string sd = str(r, "side");
        if (amount <= 0 || amount > 999 || hp < 0 || hp > 999 || (sd != "me" && sd != "opp")) continue;
        hq_hp_ev.push_back({sd == "me" ? 0 : 1, amount, hp, num(r, "t", 0), false});
    }
    for (const JVal& r : rows) {
        const std::string t = str(r, "type");
        const int turn = (int)num(r, "turn", 0);
        if (!deferred.empty() && (t == "footer" || (r.get("turn") && turn > 0))) flush_deferred(t == "footer" ? INT_MAX : turn);
        last_t = std::max(last_t, num(r, "t", 0));
        const std::string sd = str(r, "side");
        const int side = sd == "me" ? 0 : sd == "opp" ? 1 : -1;
        if (side == 1 && r.get("id")) {
            const std::string n = str(r, "card");
            const int32_t id = (int32_t)num(r, "id");
            if (!n.empty() && !is_hq(n)) opp_seen[id] = n;
        }
        auto push = [&](int kind, const std::string& card, const std::wstring& line, int sd2 = -2) {
            HistEvent e; e.turn = turn; e.side = sd2 == -2 ? side : sd2; e.kind = kind; e.card = card; e.line = line;
            m.events.push_back(std::move(e));
        };
        if (t == "header") {
            m.schema = (int)num(r, "schema", 1);
            m.start = str(r, "start");
            m.joined = (int)num(r, "joined_turn", 1);
            m.first = str(r, "first");
            if (const JVal* md = r.get("mode")) {        // 对局模式：有 name 用 name；旧记录按 selected / raw + 是否预备模式推出
                m.mode = str(*md, "name");
                m.vs_ai = boolean(*md, "vs_ai");
                int sel = md->get("selected") && md->get("selected")->t == JVal::NUM ? (int)num(*md, "selected") : -1;
                if (sel < 0) sel = game_mode_from_raw(str(*md, "raw"));
                if (m.mode.empty() && sel >= 0) m.mode = MatchRecorder::game_mode_key(sel, boolean(*md, "reserve"));
            }
            if (const JVal* a = r.get("arena"); a && a->t == JVal::OBJ && num(*a, "wins") >= 0) {
                m.arena_w0 = (int)num(*a, "wins"); m.arena_l0 = (int)num(*a, "losses", 0);
                if (m.mode.empty()) m.mode = "arena";
            }
            if (const JVal* k = r.get("knockout"); k && k->t == JVal::OBJ) {
                m.ko0 = str(*k, "status");
                m.ko_kind = str(*k, "kind");
                if (m.ko_kind.empty()) m.ko_kind = MatchRecorder::knockout_kind(str(*k, "name"));
            }
            if (const JVal* d = r.get("my_deck"); d && d->t == JVal::OBJ) {
                m.deck_name = str(*d, "name");
                m.deck_id = d->get("id") && d->get("id")->t == JVal::NUM ? (long long)num(*d, "id") : -1;
            }
            if (const JVal* f = r.get("me_faction")) { m.me_main = str(*f, "main"); m.me_ally = str(*f, "ally"); }
            if (const JVal* f = r.get("opp_faction")) { m.opp_main = str(*f, "main"); m.opp_ally = str(*f, "ally"); }
            std::map<std::string, int> cnt;
            if (const JVal* me = r.get("me")) {
                for (const char* zone : {"hand", "hq", "frontline", "discard"})
                    if (const JVal* lst = me->get(zone))
                        for (const JVal& c : lst->items) {
                            const std::string n = str(c, "card");
                            if (n.empty()) continue;
                            if (is_hq(n)) { m.my_hq = n; continue; }
                            if (num(c, "id") < 1000) ++cnt[n];
                        }
                if (const JVal* lst = me->get("deck"))
                    for (const JVal& c : lst->items) if (!str(c, "card").empty()) cnt[str(c, "card")] += (int)num(c, "count", 0);
            }
            if (const JVal* op = r.get("opp")) {
                if (const JVal* lst = op->get("hq")) for (const JVal& c : lst->items) if (is_hq(str(c, "card"))) m.opp_hq = str(c, "card");
                for (const char* zone : {"frontline", "discard"})
                    if (const JVal* lst = op->get(zone))
                        for (const JVal& c : lst->items) if (!str(c, "card").empty() && !is_hq(str(c, "card"))) opp_seen[(int32_t)num(c, "id")] = str(c, "card");
            }
            my_cnt = std::move(cnt);
        } else if (t == "mode") {                         // 开局时没读到、对局中后补的对局模式
            if (m.mode.empty()) {
                m.mode = str(r, "name");
                m.vs_ai = boolean(r, "vs_ai");
                if (m.mode.empty() && r.get("selected") && r.get("selected")->t == JVal::NUM)
                    m.mode = MatchRecorder::game_mode_key((int)num(r, "selected"), boolean(r, "reserve"));
            }
        } else if (t == "knockout_result") {              // footer 之后补的淘汰赛进度
            m.ko1 = str(r, "status");
        } else if (t == "rank_result") {                  // footer 之后补的结算段位
            m.has_rank = true;
            m.rank0 = (int)num(r, "old_rank"); m.rank1 = (int)num(r, "new_rank");
            m.stars0 = (int)num(r, "old_stars"); m.stars1 = (int)num(r, "new_stars");
            m.club0 = (int)num(r, "old_club_rank"); m.club1 = (int)num(r, "new_club_rank");
            m.elo0 = (int)num(r, "old_club_elo"); m.elo1 = (int)num(r, "new_club_elo");
        } else if (t == "arena_result") {                 // footer 之后补的竞技场战绩
            if (num(r, "wins") >= 0) { m.arena_w1 = (int)num(r, "wins"); m.arena_l1 = (int)num(r, "losses", 0); }
        } else if (t == "opp_deck") {
            opp_full.clear();
            if (const JVal* lst = r.get("cards"))
                for (const JVal& c : lst->items)
                    if (!str(c, "card").empty() && num(c, "count", 0) > 0) opp_full[str(c, "card")] += (int)num(c, "count", 0);
            m.opp_full = !opp_full.empty();
        } else if (t == "turn") {
            m.turn_active[turn] = str(r, "active");
            m.turns = std::max(m.turns, turn);
        } else if (t == "mulligan") {
            if (!boolean(r, "known")) continue;
            auto names = [&](const char* k) {
                std::wstring o;
                if (const JVal* lst = r.get(k))
                    for (const JVal& c : lst->items) o += (o.empty() ? L"" : L"、") + label(str(c, "card"));
                return o;
            };
            const bool part = boolean(r, "incomplete");
            auto cards_of = [&](std::initializer_list<const char*> keys) {
                std::vector<std::string> o;
                for (const char* k : keys)
                    if (const JVal* lst = r.get(k)) for (const JVal& c : lst->items) o.push_back(str(c, "card"));
                return o;
            };
            auto row = [&](const wchar_t* head, std::vector<std::string> cards, bool maybe_partial) {
                HistEvent e; e.turn = 0; e.side = 0; e.kind = HE_MULL;
                e.head = head; e.cards = std::move(cards);
                if (maybe_partial && part) e.tail = L"（没记全）";
                std::wstring body;
                for (const auto& n : e.cards) body += (body.empty() ? L"" : L"、") + label(n);
                e.line = e.head + L"：" + (body.empty() ? std::wstring(L"无") : body) + e.tail;
                if (!e.cards.empty()) e.card = e.cards[0];
                mull.push_back(std::move(e));
            };
            mull.clear();
            row(L"换前起手", cards_of({"opening"}), false);
            row(L"换出卡牌", cards_of({"returned"}), false);
            row(L"换回卡牌", cards_of({"drawn"}), true);
            row(L"换后起手", cards_of({"kept", "drawn"}), true);
        } else if (t == "action") {
            // 同一条动作（revised）只整理一次：放在第一次出现的位置（出牌排在它造成的效果之前，B-062），内容取最后一版（子动作最全）
            const int32_t idx = (int32_t)num(r, "idx");
            if (!act_pos.insert({idx, m.events.size()}).second) continue;
            auto fi = act_final.find(idx);
            const JVal& R = fi != act_final.end() ? *fi->second : r;
            const std::string act = str(R, "act");
            const bool mine = side == 0;
            const int32_t cid = (int32_t)num(R, "id");
            std::string card = name_of(R, "id", "card", mine);
            const bool covert = !mine && card.empty() && covert_ids.count(cid);
            std::wstring line;
            int kind = HE_OTHER;
            // 本条选中的牌（开发 / 预报选中的那张，已在选项行里），效果行不再重复
            std::set<int32_t> chosen_ids;
            if (const auto* subs = subs_of(R))
                for (const JVal& sa : *subs) if (str(sa, "name") == "CardToDrawSelected") chosen_ids.insert((int32_t)num(sa, "cardID"));
            if (act == "play") {
                kind = HE_PLAY;
                line = L"打出 " + (covert ? std::wstring(L"隐蔽单位") : label(card));
                if (R.get("target_id")) {
                    line += L" → " + target_label(name_of(R, "target_id", "target_card", false));
                }
            } else if (act == "attack") {
                kind = HE_ATTACK;
                line = label(card) + L" 攻击 " + target_label(name_of(R, "target_id", "target_card", false));
            } else if (act == "move") {
                kind = HE_MOVE; line = label(card) + L" 移到前线";
            } else if (act == "choose") {
                // 开发 / 预报（B-059）：我方列出选项、标出选中的那张；对方的选项与选择看不到，只记“开发了”
                const CardGen* gk = card.empty() ? nullptr : gen_any(card);
                const wchar_t* verb = gk && gk->kind == GEN_FORECAST ? L"预报" : L"开发";
                if (!mine) {
                    opp_choose.insert(card);
                    push(HE_CHOICE, card, label(card) + L"：" + verb + L"（对方的选项与选择看不到）");
                } else {
                    std::vector<std::string> opts;
                    auto pit = pending.find(cid);
                    if (pit != pending.end()) { opts = pit->second; pending.erase(pit); }
                    std::string pick;
                    if (const auto* subs = subs_of(R))
                        for (const JVal& sa : *subs) {
                            const std::string n = str(sa, "name");
                            if ((n == "CreateNonVisualCard" || n == "DrawCardFromDeck") && chosen_ids.count((int32_t)num(sa, "cardID"))) {
                                const std::string ct = !str(sa, "card_type").empty() ? str(sa, "card_type") : str(sa, "cardType");
                                if (!ct.empty()) { pick = ct; break; }
                            }
                        }
                    const int ch = R.get("choice") ? (int)num(R, "choice") : -1;
                    if (pick.empty() && ch >= 0 && ch < (int)opts.size()) pick = opts[ch];
                    HistEvent e; e.turn = turn; e.side = 0; e.kind = HE_CHOICE; e.card = card;
                    e.head = label(card) + L" · " + verb;
                    e.cards = opts;
                    for (size_t i = 0; i < opts.size(); ++i) if (!pick.empty() && opts[i] == pick) { e.hl = (int)i; break; }
                    if (opts.empty() && !pick.empty()) { e.cards = {pick}; e.hl = 0; e.tail = L"（其余选项没记下）"; }
                    else if (pick.empty()) e.tail = ch >= 0 ? L"（选了第 " + std::to_wstring(ch + 1) + L" 个）" : L"（没记下选了哪张）";
                    std::wstring body;
                    for (const auto& n : e.cards) body += (body.empty() ? L"" : L"、") + label(n);
                    e.line = e.head + L"：" + (body.empty() ? std::wstring(L"选项没记下") : body)
                           + (pick.empty() ? L" " + e.tail : L" → 选择 " + label(pick));
                    m.events.push_back(std::move(e));
                }
            } else if (act == "hand_target") {
                line = label(card) + L" 选中手牌";
                if (R.get("selected_id")) line += L" " + label(name_of(R, "selected_id", "selected_card", mine));
            } else if (act == "turn_end") {
                const std::string why = str(R, "reason");
                if (!(why.empty() || why == "endTurnButton")) line = L"回合结束（" + widen(why) + L"）";
            } else if (act == "end_match") {
                const std::string why = str(R, "reason"), win = str(R, "winner_side");
                if (why == "surrender") m.end_note = win.empty() ? L"投降" : win == my_lr ? L"对方投降" : L"我方投降";
            }
            if (!line.empty()) push(kind, card, line);
            // 子动作（只有我方操作有）：之后的开发选项（多段开发的下一段在上一段的子动作里）、洗入 / 加入（B-060）
            if (const auto* subs = subs_of(R)) {
                const std::string src = card.empty() ? std::string() : card;
                for (const JVal& sa : *subs) {
                    const std::string n = str(sa, "name");
                    if (n == "SelectCardToDrawPending") {
                        std::vector<std::string> opts;
                        const std::string sc = str(sa, "spawnCards");
                        for (size_t p0 = 0; p0 <= sc.size();) {
                            size_t e1 = sc.find(';', p0);
                            if (e1 == std::string::npos) e1 = sc.size();
                            if (e1 > p0) opts.push_back(sc.substr(p0, e1 - p0));
                            p0 = e1 + 1;
                        }
                        pending[(int32_t)num(sa, "cardBeingPlayed")] = opts;
                    } else if (mine && act != "mulligan" && !src.empty() && n == "CreateNonVisualCard") {
                        const int32_t nid = (int32_t)num(sa, "cardID");
                        const std::string loc = str(sa, "location");
                        const bool deck = loc.rfind("Deck_", 0) == 0, hand = loc.rfind("Hand_", 0) == 0;
                        if ((!deck && !hand) || chosen_ids.count(nid)) continue;
                        std::string sd2 = str(sa, "side");
                        if (sd2.empty()) sd2 = loc.find("Left") != std::string::npos ? "left" : "right";
                        add_fx(turn, 0, src, deck ? 0 : 1, sd2 == my_lr, str(sa, "card_type"), true);
                    } else if (mine && act != "mulligan" && !src.empty() && n == "MoveCardToNewLocation") {
                        const std::string to = str(sa, "newLocation"), from = str(sa, "oldLocation");
                        if (to.rfind("Deck_", 0) != 0 || from.rfind("Deck_", 0) == 0) continue;
                        const int32_t mid = (int32_t)num(sa, "cardID");
                        const bool to_me = (to.find("Left") != std::string::npos) == (my_lr == "left");
                        std::string nm;
                        if (to_me) { auto it = my_names.find(mid); if (it != my_names.end()) nm = it->second; }
                        else { auto it = opp_seen.find(mid); if (it != opp_seen.end()) nm = it->second; }
                        if (nm.empty()) {                       // 本条里刚生成 / 选中的牌：卡名在同一条的子动作里
                            for (const JVal& s2 : *subs)
                                if ((int32_t)num(s2, "cardID") == mid && !str(s2, "card_type").empty()) { nm = str(s2, "card_type"); break; }
                        }
                        add_fx(turn, 0, src, 2, to_me, nm, true);
                    }
                }
            }
        } else if (t == "move") {
            const std::string a = str(r, "action");
            const bool mine = side == 0;
            const std::string card = name_of(r, "id", "card", mine);
            const int32_t mid = (int32_t)num(r, "id");
            if (!mine && a == "to_deck") opp_deck_ids.insert(mid);
            if (a == "draw") {
                if (mine) push(HE_DRAW, card, L"抽到 " + label(card));
                else if (!card.empty() && opp_drawn.insert({mid, turn}).second) push(HE_DRAW, card, L"抽取 " + label(card));   // 对方抽到已知的牌
            }
            else if (a == "mulligan_return" || a == "mulligan_draw") {
                if (!has_mull && mine) push(HE_MULL, card, (a == "mulligan_return" ? L"调度退回 " : L"调度换上 ") + label(card));
            } else if (a == "destroyed") {
                std::wstring line = label(card) + L" 被消灭";
                if (!str(r, "destroyed_by_card").empty()) line += L"（" + label(str(r, "destroyed_by_card")) + L"）";
                push(HE_DEATH, card, line);
            } else if (a == "discard" || a == "discard_from_deck") {
                if (!card.empty() || mine) push(HE_DEATH, card, label(card) + L" 被弃置");
            } else if (!has_actions && a == "play") {
                std::wstring line = L"打出 " + (card.empty() && boolean(r, "covert") ? std::wstring(L"隐蔽单位") : label(card));
                if (!str(r, "target_card").empty()) line += L" → " + target_label(str(r, "target_card"));
                push(HE_PLAY, card, line);
            } else if (!has_actions && a == "advance") push(HE_MOVE, card, label(card) + L" 移到前线");
            else if (a == "to_hand" && !card.empty()) push(HE_OTHER, card, label(card) + L" 回到手牌");
            else if (a == "created" && !card.empty()) {
                const std::string to = str(r, "to");
                if (to == "hq" || to == "frontline") push(HE_PLAY, card, label(card) + L" 进场（衍生）");
                else if (mine && !fx_covered.count((int32_t)num(r, "id"))) {
                    // 不是我方操作的子动作里写过的（对方的效果 / 接入前 / 被动触发）：有来源时写成“A 将 B 洗入 / 加入……”
                    const std::string src = str(r, "source");
                    if (src.empty()) push(HE_DRAW, card, L"获得 " + label(card) + (to == "deck" ? L"（洗入牌库）" : L""));
                    else {
                        bool opp_src = false, my_src = false;   // 来源是谁的牌：只认出现过的卡名
                        for (const auto& [i2, n2] : opp_seen) opp_src |= n2 == src;
                        for (const auto& [i2, n2] : my_names) my_src |= n2 == src;
                        add_fx(turn, opp_src && !my_src ? 1 : 0, src, to == "deck" ? 0 : 1, true, card, boolean(r, "source_exact"));
                    }
                }
            }
        } else if (t == "attack") {
            if (has_actions) continue;
            const bool mine = side == 0;
            const std::string card = name_of(r, "id", "card", mine);
            const std::string tg = str(r, "target");
            std::wstring line = label(card) + L" 攻击 "
                              + (tg == "hq" ? std::wstring(side == 0 ? L"对方总部" : L"我方总部")
                                 : r.get("target_id") ? target_label(str(r, "target_card")) : std::wstring(L"（目标未知）"));
            if (boolean(r, "inferred")) line += L"（按反击推断）";
            push(HE_ATTACK, card, line);
        } else if (t == "opp_generated") {
            // 对方的效果把衍生牌加入对方手牌 / 洗入对方牌库（B-060）：卡名只用这条记下的（多半是未知卡牌）；开发 / 预报得到的已在上面写过
            const std::string src = str(r, "source");
            const int32_t gid = (int32_t)num(r, "id");
            if (boolean(r, "update")) continue;
            if (str(r, "where") == "deck") opp_deck_ids.insert(gid);
            else if (opp_deck_ids.count(gid)) {                     // 早先放进对方牌库的已知牌被抽到：只写“抽取 A”，不写来源
                const std::string cn = str(r, "card");
                // 记录器常在回合交界那一帧记下（回合号还是我方回合）：对方是在自己回合开始时抽到的，归到下一回合
                const bool my_turn = !m.first.empty() && ((turn % 2 == 1) == (m.first == "me"));
                const int dt = my_turn ? turn + 1 : turn;
                if (!cn.empty() && opp_drawn.insert({gid, dt}).second) {
                    HistEvent e; e.turn = dt; e.side = 1; e.kind = HE_DRAW; e.card = cn; e.line = L"抽取 " + label(cn);
                    if (dt == turn) m.events.push_back(std::move(e));
                    else deferred.push_back(std::move(e));     // 等读到下一回合的第一条再放进去，回合分段不乱
                }
                continue;
            }
            if (src.empty() || opp_choose.count(src)) continue;
            add_fx(turn, 1, src, str(r, "where") == "deck" ? 0 : 1, false, str(r, "card"), boolean(r, "source_exact"));
        } else if (t == "reveal" && boolean(r, "covert")) {
            push(HE_OTHER, str(r, "card"), L"隐蔽单位被揭示：" + label(str(r, "card")), 1);
        } else if (t == "hq_damage") {
            const int amount = (int)num(r, "amount", 0);
            std::wstring line = L"总部受到 " + std::to_wstring(amount) + L" 点伤害";
            // 剩余血量只写精确值：取同一方、同样伤害、时间相近（5 秒内）的伤害条目（hp 事件）的结算后血量；
            // 对不上就不写（hq_left_est 只是满血减累计伤害，不算总部回血 / 加防，不准）
            const double ht = num(r, "t", 0);
            for (size_t i = 0; i < hq_hp_ev.size(); ++i) {
                HqHp& h = hq_hp_ev[i];
                if (h.used || h.side != side || h.amount != amount || std::fabs(h.t - ht) > 5) continue;
                h.used = true;
                line += L"（剩余 " + std::to_wstring(h.hp) + L"）";
                break;
            }
            push(HE_HQ, side == 0 ? m.my_hq : m.opp_hq, line);
        } else if (t == "gap" && str(r, "kind") == "restart") {
            const double gs = num(r, "seconds", 0);
            push(HE_OTHER, "", (gs >= 1 ? L"记牌器中断了约 " + hist_duration(gs) : std::wstring(L"记牌器中断过"))
                               + L"，这段时间的记录可能不全", -1);
        } else if (t == "gap" && str(r, "kind") == "resync") {
            push(HE_OTHER, "", L"游戏重新连接，这段时间的记录可能不全", -1);
        } else if (t == "fatigue") {
            push(HE_HQ, "", L"疲劳伤害 " + std::to_wstring((int)num(r, "damage", 0)));
        } else if (t == "footer") {
            m.has_footer = true;
            m.result = str(r, "result");
            m.turns = std::max(m.turns, (int)num(r, "last_turn", 0));
            m.dur = num(r, "t", 0);
            const std::string reason = str(r, "reason"), end = str(r, "end");
            if (m.end_note.empty()) {
                if (end == "hq_destroyed") m.end_note = m.result == "win" ? L"摧毁对方总部" : L"总部被摧毁";
                else if (!m.result.empty()) m.end_note = L"投降 / 超时";
                else if (reason == "left_match") m.end_note = L"未分胜负（离开对局）";
                else if (reason == "disconnected") m.end_note = L"未完成（连接断开）";
                else if (reason == "app_exit") m.end_note = L"未完成（记牌器关闭）";
                else if (reason == "next_match") m.end_note = L"未完成（换局）";
            }
            HistEvent e; e.turn = turn > 0 ? turn : m.turns; e.kind = HE_END;
            e.line = L"对局结束：" + std::wstring(m.result == "win" ? L"胜利" : m.result == "loss" ? L"失败" : L"未分胜负")
                   + (m.end_note.empty() ? L"" : L" · " + m.end_note);
            e.turn = m.turns;
            m.events.push_back(std::move(e));
        }
    }
    flush_deferred(INT_MAX);
    if (m.mode == "tournament" && !m.ko_kind.empty()) m.mode = "tour_" + m.ko_kind;   // 淘汰赛按赛事分开筛选
    if (!m.has_footer) { m.dur = last_t; if (m.end_note.empty()) m.end_note = L"未完成（记录中断）"; }
    m.events.insert(m.events.begin(), mull.begin(), mull.end());
    for (const HistEvent& e : m.events) m.turns = std::max(m.turns, e.turn);
    // 我方卡组：开局时（header）的手牌 / 场上 / 弃牌 / 牌库按卡名计数；中途接入时接入前移出对局的牌不在 header 里，
    // 所以每个卡名取它与“各事件里见过的不同 id 数”（id < 1000）中较大的
    {
        std::map<std::string, int> ids;
        for (const auto& [id, n] : my_names) if (id > 0 && id < 1000 && !is_hq(n)) ++ids[n];
        for (const auto& [n, c] : ids) my_cnt[n] = std::max(my_cnt[n], c);
        for (const auto& [n, c] : my_cnt) { m.my_deck.push_back({n, c}); m.my_total += c; }
    }
    // 对方卡组：完整卡组（opp_deck 事件）或公开过的开局套牌（id < 1000）；局内衍生的牌不列
    std::map<std::string, int> oc;
    for (const auto& [id, n] : opp_seen) if (id < 1000) oc[n]++;
    for (const auto& [n, c] : m.opp_full ? opp_full : oc) { m.opp_deck.push_back({n, c}); m.opp_total += c; }
    auto by_cost = [](std::vector<HistCard>& v) {
        std::sort(v.begin(), v.end(), [](const HistCard& a, const HistCard& b) {
            const CardDetail* da = detail_of(a.name); const CardDetail* db = detail_of(b.name);
            const int ca = da ? da->cost : 99, cb = db ? db->cost : 99;
            return ca != cb ? ca < cb : zh_of(a.name) < zh_of(b.name);
        });
    };
    by_cost(m.my_deck); by_cost(m.opp_deck);
    return m;
}

// 可读战报（B-038）：一局记录 → 纯文本（概要、双方卡组、按回合的每条记录），复盘 / 分享用。内容与对局记录页相同，
// 不引入新信息（对方卡组只有记录里的：对局结束后公开的完整卡组，或公开过的牌）。换行用 \r\n
static std::wstring hist_rank_text(const HistMatch& m) {
    if (!m.has_rank) return L"";
    std::wstring s;
    auto arrow = [](int a, int b) { return std::to_wstring(a) + (a == b ? L"" : L" → " + std::to_wstring(b)); };
    if (m.rank1 >= 0) s += L"段位 " + arrow(m.rank0 >= 0 ? m.rank0 : m.rank1, m.rank1);
    if (m.stars1 >= 0) s += (s.empty() ? L"" : L" · ") + std::wstring(L"星 ") + arrow(m.stars0 >= 0 ? m.stars0 : m.stars1, m.stars1);
    if (m.club1 > 0) s += (s.empty() ? L"" : L" · ") + std::wstring(L"军官俱乐部第 ") + std::to_wstring(m.club1) + L" 名"
                       + (m.club0 > 0 && m.club0 != m.club1 ? L"（原第 " + std::to_wstring(m.club0) + L" 名）" : L"");
    if (m.elo1 > 0) s += (s.empty() ? L"" : L" · ") + std::wstring(L"分数 ") + arrow(m.elo0 > 0 ? m.elo0 : m.elo1, m.elo1);
    return s;
}
static std::wstring hist_report(const HistMatch& m) {
    std::wstring o;
    auto line = [&](const std::wstring& s) { o += s + L"\r\n"; };
    line(L"KARDS 对局战报");
    std::wstring l1 = (m.start.size() >= 16 ? widen(m.start.substr(0, 10) + " " + m.start.substr(11, 5)) : hist_time(m.start))
                    + L" · " + hist_mode_label(m);
    if (m.turns > 0) l1 += L" · " + std::to_wstring(hist_round(m.turns)) + L" 回合";
    if (m.dur > 0) l1 += L" · 用时 " + hist_duration(m.dur);
    line(l1);
    line(L"结果：" + std::wstring(m.result == "win" ? L"胜利" : m.result == "loss" ? L"失败" : L"未分胜负")
         + (m.end_note.empty() ? L"" : L" · " + m.end_note)
         + (m.first == "me" ? L" · 我方先手" : m.first == "opp" ? L" · 对方先手" : L""));
    if (m.has_rank) line(L"结算：" + hist_rank_text(m));
    if (m.joined > 1) line(L"第 " + std::to_wstring(hist_round(m.joined)) + L" 回合才开始记录，之前的内容不全");
    auto deck = [&](const std::wstring& who, const std::string& mn, const std::string& an, const std::string& hq,
                    const std::vector<HistCard>& cards, int total, const std::wstring& note) {
        line(L"");
        line(who + L"：" + hist_factions(mn, an) + (hq.empty() ? L"" : L" · 总部 " + card_label(hq, 0)) + L" · " + std::to_wstring(total)
             + L" 张" + (note.empty() ? L"" : L"（" + note + L"）"));
        for (const auto& c : cards) {
            const CardDetail* d = detail_of(c.name);
            line(L"  " + (d && d->cost >= 0 ? std::to_wstring(d->cost) + L" 费 " : std::wstring(L"     ")) + card_label(c.name, 0)
                 + L" ×" + std::to_wstring(c.count));
        }
        if (cards.empty()) line(L"  （没有记录到）");
    };
    deck(L"我方卡组", m.me_main, m.me_ally, m.my_hq, m.my_deck, m.my_total, L"");
    deck(L"对方卡组", m.opp_main, m.opp_ally, m.opp_hq, m.opp_deck, m.opp_total,
         m.opp_full ? L"对局结束后公开的完整卡组" : L"只有对方公开过的牌");
    int cur_round = -1, cur_turn = -1;
    for (const HistEvent& e : m.events) {
        const int rd = hist_round(e.turn);
        if (rd != cur_round) {
            cur_round = rd; cur_turn = -1;
            line(L"");
            line(rd == 0 ? L"【开局】" : L"【第 " + std::to_wstring(rd) + L" 回合】");
        }
        if (rd > 0 && e.turn != cur_turn) {
            cur_turn = e.turn;
            auto it = m.turn_active.find(cur_turn);
            std::string a = it != m.turn_active.end() ? it->second : "";
            if (a.empty() && !m.first.empty()) a = (cur_turn % 2 == 1) == (m.first == "me") ? "me" : "opp";
            line(std::wstring(L"  ") + (a == "me" ? L"我方行动" : a == "opp" ? L"对方行动" : L"行动方未知")
                 + (cur_turn % 2 == 1 ? L"（先手）" : L"（后手）"));
        }
        const std::wstring who = e.side == 0 ? L"[我方] " : e.side == 1 ? L"[对方] " : L"";
        line(L"    " + who + e.line);
    }
    line(L"");
    line(std::wstring(L"由 KARDS 对局助手 ") + APP_VERSION_W + L" 生成");
    return o;
}
// 战报写成 UTF-8（带 BOM，记事本直接认）文本文件
static bool hist_write_report(const HistMatch& m, const std::wstring& path) {
    const std::string body = "\xEF\xBB\xBF" + narrow(hist_report(m));
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(body.data(), (std::streamsize)body.size());
    return (bool)f;
}

static std::vector<HistMatch> g_hist;           // 新的在前
static std::wstring g_hist_sel;                 // 选中的对局（文件名）
static bool g_hist_scan_on = true;              // false：演示 / 自检数据，不扫描目录
static int g_hist_mode = -1;                    // 模式筛选（B-058）：-1 全部，否则 kHistModes 下标
static int g_hist_period = HP_ALL;              // 时间筛选（B-097）：HistPeriod
static bool hist_shown(const HistMatch& m) {
    if (!hist_in_period(m.start, hist_period_now(g_hist_period))) return false;
    if (g_hist_mode < 0) return true;
    return g_hist_mode == HIST_MODE_TOUR ? hist_is_tour(m.mode) : m.mode == kHistModes[g_hist_mode];
}
// 选中的对局不在筛选结果里时，改选筛选结果的第一局
static void hist_fix_sel() {
    for (const auto& x : g_hist) if (x.file == g_hist_sel && hist_shown(x)) return;
    g_hist_sel.clear();
    for (const auto& x : g_hist) if (hist_shown(x)) { g_hist_sel = x.file; break; }
}
static ULONGLONG g_hist_scanned = 0;
static uint64_t g_hist_ver = 0;
static std::wstring hist_dir() { return g_live_dir + L"\\matches"; }
// 扫描对局记录目录：文件大小 / 修改时间没变的沿用上次的解析结果（正在进行的一局每次都会重读）
static void hist_scan(bool force = false) {
    if (!g_hist_scan_on) return;
    const ULONGLONG now = GetTickCount64();
    if (!force && g_hist_scanned && now - g_hist_scanned < 3000) return;
    g_hist_scanned = now;
    std::unordered_map<std::wstring, size_t> old_idx;
    old_idx.reserve(g_hist.size());
    for (size_t i = 0; i < g_hist.size(); ++i) old_idx.emplace(g_hist[i].file, i);
    const size_t prev_n = g_hist.size();
    bool changed = false;
    std::vector<HistMatch> out;
    out.reserve(g_hist.size());
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((hist_dir() + L"\\*.jsonl").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            const uint64_t size = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            auto it = old_idx.find(fd.cFileName);
            if (it != old_idx.end()) {
                HistMatch& old = g_hist[it->second];
                if (old.size == size && CompareFileTime(&old.mtime, &fd.ftLastWriteTime) == 0) {
                    out.push_back(std::move(old));
                    continue;
                }
            }
            std::string body;
            if (!read_file(hist_dir() + L"\\" + fd.cFileName, body)) continue;
            HistMatch m = hist_parse(body);
            if (m.schema == 0) continue;                     // 没有 header：不是对局记录
            m.file = fd.cFileName; m.size = size; m.mtime = fd.ftLastWriteTime;
            out.push_back(std::move(m));
            changed = true;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(out.begin(), out.end(), [](const HistMatch& a, const HistMatch& b) { return a.file > b.file; });
    if (changed || out.size() != prev_n) ++g_hist_ver;
    g_hist = std::move(out);
    hist_fix_sel();
}
static const HistMatch* hist_selected() {
    for (const auto& x : g_hist) if (x.file == g_hist_sel) return &x;
    return nullptr;
}

// 我方套牌名（B-078）：记录里有就用；没有的（旧记录 / 当时没认出）按开局卡组的内容在卡组本里找。竞技场没有套牌名
static std::string hist_deck_name(const HistMatch& m, long long* id = nullptr) {
    if (id) *id = m.deck_id;
    if (!m.deck_name.empty()) return m.deck_name;
    if (m.mode == "arena" || m.my_deck.empty()) return "";
    std::map<std::string, int> cards;
    for (const auto& c : m.my_deck) deck_add_card(cards, c.name, c.count);
    UserDeck d;
    if (!g_decks.match(cards, m.me_main, m.me_ally, -1, d)) return "";
    if (id) *id = d.id;
    return d.name;
}
// 胜负徽章（列表行左侧 / 概要）
static void hist_badge(Gdiplus::Graphics& g, Gdiplus::RectF r, const std::string& result) {
    const bool win = result == "win", loss = result == "loss";
    const Gdiplus::Color c = win ? ui::OK : loss ? ui::ERR : ui::MUTED_TXT;
    fill_round(g, r, 10, with_alpha(c, 0x2E));
    stroke_round(g, r, 10, with_alpha(c, 0x60));
    text(g, win ? L"胜" : loss ? L"负" : L"—", r, r.Height > 36 ? 17.f : 13.f, c, true, 1);
}
// 卡组代码（与游戏内“复制卡组”相同）：%%{主国}{盟国}|{1 张};{2 张};{3 张};{4 张}，每张卡写 2 字符 import_id、直接拼接；
// 国家数字即 EFactionEnum（德 1 英 2 日 3 苏 4 美 5 …… 澳新写 a），不含总部。缺代码的卡计入 missing，此时代码不完整
static std::string deck_code(const std::string& main_key, const std::string& ally_key, const std::vector<HistCard>& cards,
                             int* missing) {
    auto nation = [](const std::string& k) -> std::string {
        for (int i = 1; i < 11; ++i) if (k == kNationKeys[i]) return i == 10 ? "a" : std::to_string(i);
        return "";
    };
    const std::string mn = nation(main_key), an = nation(ally_key);
    int miss = 0;
    std::string g[4];
    for (const auto& c : cards) {
        const char* code = import_id_of(c.name);
        if (!code || c.count < 1 || c.count > 4) { ++miss; continue; }
        g[c.count - 1] += code;
    }
    if (missing) *missing = miss;
    if (mn.empty() || an.empty() || cards.empty()) return "";
    return "%%" + mn + an + "|" + g[0] + ";" + g[1] + ";" + g[2] + ";" + g[3];
}
static bool copy_to_clipboard(HWND hwnd, const std::wstring& s) {
    if (!OpenClipboard(hwnd)) return false;
    EmptyClipboard();
    bool ok = false;
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * sizeof(wchar_t))) {
        memcpy(GlobalLock(h), s.c_str(), (s.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(h);
        ok = SetClipboardData(CF_UNICODETEXT, h) != nullptr;
        if (!ok) GlobalFree(h);
    }
    CloseClipboard();
    return ok;
}
static int g_hist_copy_btn = 0;                 // 刚点过的复制按钮：按钮上显示结果 2 秒
static bool g_hist_copy_ok = false;
static ULONGLONG g_hist_copy_at = 0;

// 卡组一列（标题 + 每张一行：费用 / 卡图 / 卡名 / 张数），点击看详情；返回列底。copy_btn ≠ 0 时标题旁有“复制代码”按钮
static float hist_deck_col(Gdiplus::Graphics& g, Scroller& sc, float x, float y, float w, const std::wstring& title,
                           const std::wstring& right, const std::wstring& sub, const std::vector<HistCard>& cards,
                           const std::wstring& empty_note, int copy_btn = 0, const Gdiplus::RectF* clip = nullptr) {
    Gdiplus::RectF hr(x + 2, y, w - 4, 22);
    if (sc.visible(hr)) {
        float rw = right.empty() ? 0 : text_width(g, right, 10.5f) + 6;
        if (copy_btn) {
            const bool recent = g_hist_copy_btn == copy_btn && GetTickCount64() - g_hist_copy_at < 2000;
            const std::wstring lbl = !recent ? L"复制代码" : g_hist_copy_ok ? L"已复制" : L"有卡缺代码";
            const float bw = recent && !g_hist_copy_ok ? 96.f : 76.f;
            add_button(g, Gdiplus::RectF(hr.X + hr.Width - rw - bw - 4, hr.Y - 2, bw, 26), lbl, copy_btn, recent && g_hist_copy_ok);
            if (clip) ar_clip_last_button(*clip);
            rw += bw + 8;
        }
        text(g, title, Gdiplus::RectF(hr.X, hr.Y, hr.Width - rw, hr.Height), 11.5f, ui::SUB, true);
        if (!right.empty()) text(g, right, hr, 10.5f, ui::SMALL, false, 2);
    }
    y += 24;
    if (!sub.empty()) {
        Gdiplus::RectF r2(x + 2, y, w - 4, 18);
        if (sc.visible(r2)) text(g, sub, r2, 10.5f, ui::SMALL);
        y += 20;
    }
    y += 2;
    if (cards.empty()) {
        Gdiplus::RectF nr(x + 4, y, w - 8, 22);
        if (sc.visible(nr)) text(g, empty_note, nr, 11, ui::SMALL);
        return y + 26;
    }
    const float RH = 30;
    for (const auto& c : cards) {
        Gdiplus::RectF r(x, y, w, RH);
        y += RH + 3;
        if (!sc.visible(r)) continue;
        const bool hot = sc.hot(r);
        fill_round(g, r, 8, hot ? ui::ROW_HOT : ui::ROW);
        const CardDetail* d = detail_of(c.name);
        text(g, d && d->cost >= 0 ? std::to_wstring(d->cost) : L"", Gdiplus::RectF(r.X + 2, r.Y, 22, RH), 11.5f, ui::NUM, true, 1);
        card_tile(g, c.name, Gdiplus::RectF(r.X + 26, r.Y + 4, RH - 8, RH - 8), 5);
        text(g, card_label(c.name, 0), Gdiplus::RectF(r.X + 26 + RH - 2, r.Y, w - 26 - RH - 34, RH), 12, ui::NAME);
        text(g, L"×" + std::to_wstring(c.count), Gdiplus::RectF(r.X + w - 34, r.Y, 28, RH), 11.5f,
             c.count > 1 ? ui::ACCENT_TXT : ui::SMALL, true, 2);
        sc.click(r, c.name);
        sc.hover(r, card_tip(c.name, 0, L""));
    }
    return y;
}

static void draw_history_page(Gdiplus::Graphics& gfx, Gdiplus::RectF rList, Gdiplus::RectF rDeck, Gdiplus::RectF rLog) {
    hist_scan();
    if (g_hist_scan_on) deck_book_load();
    const HistMatch* sel = hist_selected();
    // ---- 左：对局列表
    {
        int wins = 0, losses = 0, shown = 0;
        for (const auto& x : g_hist) {
            if (!hist_shown(x)) continue;
            ++shown; wins += x.result == "win"; losses += x.result == "loss";
        }
        Gdiplus::RectF in = panel(gfx, rList, L"对局列表",
                                  g_hist.empty() ? L"" : std::to_wstring(shown) + L" 局 · " + std::to_wstring(wins) + L" 胜 "
                                                             + std::to_wstring(losses) + L" 负");
        float y = in.Y - 4;
        add_button(gfx, Gdiplus::RectF(in.X, y, 80, 30), L"刷新", BTN_HI_REFRESH, false);
        add_button(gfx, Gdiplus::RectF(in.X + 88, y, 104, 30), L"打开文件夹", BTN_HI_OPEN_DIR, false);
        y += 40;
        // 模式筛选：全部 + 所有模式（没有记录的也列出），放不下就换行。各项锦标赛赛事合成一个“锦标赛”按钮，
        // 选中锦标赛（或其中一项赛事）时下面多一行赛事按钮（B-078）
        {
            float x = in.X, x0 = in.X;
            auto chip = [&](const std::wstring& t, int id, bool on, const std::wstring& tip = L"") {
                const float w = text_width(gfx, t, 11.5f) + 26;
                if (x > x0 && x + w > in.X + in.Width) { x = x0; y += 34; }
                const Gdiplus::RectF br(x, y, w, 28);
                add_button(gfx, br, t, id, on);
                if (!tip.empty()) g_app.hovers.push_back({to_rect(br), tip});
                x += w + 6;
            };
            // 时间筛选（B-097）单独一行，和下面的模式筛选叠加
            for (int p = 0; p < HP_COUNT; ++p) chip(kHistPeriodZh[p], BTN_HI_PERIOD0 + p, g_hist_period == p);
            y += 34; x = x0 = in.X;
            const bool tour_on = g_hist_mode == HIST_MODE_TOUR || (g_hist_mode >= 0 && hist_is_tour(kHistModes[g_hist_mode]));
            chip(L"全部", BTN_HI_MODE0, g_hist_mode < 0);
            bool tour_done = false;
            for (int i = 0; i < HIST_MODE_N; ++i) {
                if (!hist_is_tour(kHistModes[i])) { chip(hist_mode_zh(kHistModes[i]), BTN_HI_MODE0 + 1 + i, g_hist_mode == i); continue; }
                if (tour_done) continue;
                tour_done = true;
                chip(L"锦标赛", BTN_HI_MODE0 + 1 + HIST_MODE_TOUR, tour_on, L"钢铁赛、闪击赛、经典赛、练兵赛、乱斗赛等各项赛事；选中后可再按赛事筛选");
            }
            if (tour_on) {
                y += 34; x = in.X;
                text(gfx, L"赛事", Gdiplus::RectF(x, y, 40, 28), 11, ui::SMALL);
                x0 = x = in.X + 42;
                chip(L"全部赛事", BTN_HI_MODE0 + 1 + HIST_MODE_TOUR, g_hist_mode == HIST_MODE_TOUR);
                for (int i = 0; i < HIST_MODE_N; ++i)
                    if (hist_is_tour(kHistModes[i])) chip(hist_tour_sub_zh(kHistModes[i]), BTN_HI_MODE0 + 1 + i, g_hist_mode == i);
            }
            y += 38;
        }
        Gdiplus::RectF view(in.X, y, in.Width, in.Y + in.Height - y);
        Scroller sc(gfx, PNL_HIST, rList, view);
        if (g_hist.empty())
            sc.note(L"还没有对局记录。连接游戏后，每局对局都会自动保存。", 60);
        else if (!shown)
            sc.note(g_hist_period == HP_ALL ? L"没有这个模式的对局记录" : L"这段时间内没有符合筛选的对局记录", 40);
        const float RH = 60;
        for (size_t k = 0; k < g_hist.size(); ++k) {
            const HistMatch& m = g_hist[k];
            if (!hist_shown(m)) continue;
            Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
            sc.y += RH + 6;
            if (!sc.visible(r)) continue;
            const bool is_sel = m.file == g_hist_sel, hot = sc.hot(r);
            fill_round(gfx, r, 10, is_sel || hot ? ui::ROW_HOT : ui::ROW);
            stroke_round(gfx, r, 10, is_sel ? ui::ACCENT : hot ? with_alpha(ui::ACCENT, 0x40) : ui::HAIR, is_sel ? 1.4f : 1.f);
            hist_badge(gfx, Gdiplus::RectF(r.X + 10, r.Y + 10, 40, 40), m.result);
            std::wstring l1 = hist_time(m.start);
            if (m.turns > 0) l1 += L" · " + std::to_wstring(hist_round(m.turns)) + L" 回合";
            if (m.dur > 0) l1 += L" · " + hist_duration(m.dur);
            text(gfx, l1, Gdiplus::RectF(r.X + 60, r.Y + 7, r.Width - 70, 24), 13, ui::NAME, true);
            std::wstring l2 = hist_mode_label(m) + L" · " + hist_factions(m.me_main, m.me_ally) + L"  vs  "
                            + hist_factions(m.opp_main, m.opp_ally);
            if (!m.end_note.empty()) l2 += L" · " + m.end_note;
            text(gfx, l2, Gdiplus::RectF(r.X + 60, r.Y + 31, r.Width - 70, 22), 11, ui::SMALL);
            g_buttons.push_back({r, BTN_HI_ROW0 + (int)k});
            ar_clip_last_button(view);
        }
        sc.finish();
    }
    // ---- 右上：概要 + 双方卡组
    {
        Gdiplus::RectF in = panel(gfx, rDeck, L"双方卡组", sel ? hist_time(sel->start) : L"");
        Scroller sc(gfx, PNL_HIST_DECK, rDeck, in);
        if (!sel) sc.note(L"从左侧选择一局");
        else {
            Gdiplus::RectF sr(sc.x(), sc.y, sc.w(), 48);
            if (sc.visible(sr)) {
                hist_badge(gfx, Gdiplus::RectF(sr.X + 2, sr.Y + 2, 44, 44), sel->result);
                std::wstring l1 = sel->result == "win" ? L"胜利" : sel->result == "loss" ? L"失败" : L"未分胜负";
                if (!sel->end_note.empty()) l1 += L" · " + sel->end_note;
                text(gfx, l1, Gdiplus::RectF(sr.X + 56, sr.Y + 2, sr.Width - 60, 24), 14, ui::HEAD, true);
                std::wstring l2 = hist_time(sel->start) + L" · " + hist_mode_label(*sel);
                if (sel->dur > 0) l2 += L" · 用时 " + hist_duration(sel->dur);
                if (sel->turns > 0) l2 += L" · " + std::to_wstring(hist_round(sel->turns)) + L" 回合";
                l2 += sel->first == "me" ? L" · 我方先手" : sel->first == "opp" ? L" · 对方先手" : L"";
                if (sel->joined > 1) l2 += L" · 第 " + std::to_wstring(hist_round(sel->joined)) + L" 回合才开始记录";
                text(gfx, l2, Gdiplus::RectF(sr.X + 56, sr.Y + 26, sr.Width - 60, 20), 11, ui::SMALL);
            }
            sc.y += 56;
            const float colw = (sc.w() - 12) / 2, y0 = sc.y;
            const std::wstring my_t = L"我方 · " + hist_factions(sel->me_main, sel->me_ally);
            const std::wstring opp_t = L"对方 · " + hist_factions(sel->opp_main, sel->opp_ally);
            const std::string dname = hist_deck_name(*sel);
            std::wstring my_sub = dname.empty() ? L"" : L"套牌 " + widen(dname);
            if (!sel->my_hq.empty()) my_sub += std::wstring(my_sub.empty() ? L"" : L" · ") + L"总部 " + card_label(sel->my_hq, 0);
            if (sel->joined > 1) my_sub += (my_sub.empty() ? L"" : L" · ") + std::wstring(L"中途开始记录，可能不全");
            const std::wstring opp_sub = (sel->opp_hq.empty() ? L"" : L"总部 " + card_label(sel->opp_hq, 0) + L" · ")
                                       + std::wstring(sel->opp_full ? L"完整卡组（对局结束后公开）" : L"只有对方公开过的牌");
            float yl = hist_deck_col(gfx, sc, sc.x(), y0, colw, my_t, std::to_wstring(sel->my_total) + L" 张", my_sub,
                                     sel->my_deck, L"没有记录到", sel->my_deck.empty() ? 0 : BTN_HI_COPY_MY, &in);
            float yr = hist_deck_col(gfx, sc, sc.x() + colw + 12, y0, colw, opp_t, std::to_wstring(sel->opp_total) + L" 张", opp_sub,
                                     sel->opp_deck, L"对方没有公开过套牌里的牌", sel->opp_full ? BTN_HI_COPY_OPP : 0, &in);
            sc.y = std::max(yl, yr);
        }
        sc.finish();
    }
    // ---- 右下：详细记录（按回合）
    {
        Gdiplus::RectF in = panel(gfx, rLog, L"详细记录", sel ? std::to_wstring(sel->events.size()) + L" 条" : L"");
        Gdiplus::RectF view = in;
        if (sel) {   // 战报（B-038）：导出成文本文件 / 复制到剪贴板
            float bx = in.X;
            for (int id : {BTN_HI_REPORT_SAVE, BTN_HI_REPORT_COPY}) {
                const bool recent = g_hist_copy_btn == id && GetTickCount64() - g_hist_copy_at < 2000;
                const std::wstring lbl = id == BTN_HI_REPORT_SAVE ? (!recent ? L"导出战报" : g_hist_copy_ok ? L"已导出" : L"导出失败")
                                                                  : (!recent ? L"复制战报" : g_hist_copy_ok ? L"已复制" : L"复制失败");
                add_button(gfx, Gdiplus::RectF(bx, in.Y - 4, 96, 30), lbl, id, recent && g_hist_copy_ok);
                bx += 104;
            }
            g_app.hovers.push_back({to_rect(Gdiplus::RectF(in.X, in.Y - 4, 200, 30)),
                                    L"把这一局整理成文字战报：概要、双方卡组和每回合的记录，方便复盘和分享"});
            view = Gdiplus::RectF(in.X, in.Y + 34, in.Width, in.Height - 34);
        }
        Scroller sc(gfx, PNL_HIST_LOG, rLog, view);
        if (!sel) sc.note(L"从左侧选择一局");
        else if (sel->events.empty()) sc.note(L"这一局没有记录到操作");
        else {
            // 按完整回合分段（双方各行动一次 = 一个回合），回合内按行动方再分小段
            int cur_round = -1, cur_turn = -1;
            const float RH = 30;
            for (const HistEvent& e : sel->events) {
                const int rd = hist_round(e.turn);
                if (rd != cur_round) {
                    cur_round = rd; cur_turn = -1;
                    sc.y += 2;
                    sc.section(rd == 0 ? L"开局" : L"第 " + std::to_wstring(rd) + L" 回合");
                }
                if (rd > 0 && e.turn != cur_turn) {
                    cur_turn = e.turn;
                    auto it = sel->turn_active.find(cur_turn);
                    std::string a = it != sel->turn_active.end() ? it->second : "";
                    if (a.empty() && !sel->first.empty()) a = (cur_turn % 2 == 1) == (sel->first == "me") ? "me" : "opp";
                    const std::wstring who = a == "me" ? L"我方行动" : a == "opp" ? L"对方行动" : L"行动方未知";
                    Gdiplus::RectF hr(sc.x() + 8, sc.y, sc.w() - 12, 20);
                    if (sc.visible(hr)) {
                        fill_round(gfx, Gdiplus::RectF(hr.X, hr.Y + 5, 3, 10), 1.5f, a == "me" ? ui::ACCENT : ui::MUTED_TXT);
                        text(gfx, who + (cur_turn % 2 == 1 ? L" · 先手" : L" · 后手"), Gdiplus::RectF(hr.X + 9, hr.Y, hr.Width - 9, hr.Height),
                             10.5f, a == "me" ? ui::ACCENT_TXT : ui::MUTED_TXT, true);
                    }
                    sc.y += 22;
                }
                if (!e.head.empty()) {
                    // 卡图标签行（调度 / 开发 / 预报）：标题 + 每张牌一个卡图标签（卡图 + 卡名），放不下就换行；点卡牌看详情。
                    // hl：选中的那张加强调色描边
                    const float CH = 28, GAP = 4;
                    const float LW = std::min(sc.w() * 0.4f, std::max(70.f, text_width(gfx, e.head, 11.5f, true) + 10));
                    const float cx0 = sc.x() + 4 + 42 + LW, avail = sc.x() + sc.w() - 4 - cx0;
                    struct Chip { float x, y, w; std::string name; std::wstring txt; };
                    std::vector<Chip> chips;
                    float cx = 0, cy = 0;
                    for (const auto& n : e.cards) {
                        std::wstring t = n.empty() ? std::wstring(L"未知卡牌") : card_label(n, 0);
                        const float w = std::min(avail, 4 + 20 + 6 + text_width(gfx, t, 11.5f) + 10);
                        if (cx > 0 && cx + w > avail) { cx = 0; cy += CH + GAP; }
                        chips.push_back({cx, cy, w, n, t});
                        cx += w + GAP;
                    }
                    const float h = std::max(RH, cy + CH + 4);
                    Gdiplus::RectF r(sc.x(), sc.y, sc.w(), h);
                    sc.y += h + 2;
                    if (!sc.visible(r)) continue;
                    Gdiplus::RectF pr(r.X + 4, r.Y + 2 + (CH - (RH - 12)) / 2, 36, RH - 12);
                    fill_round(gfx, pr, 9, e.side == 1 ? ui::MUTED_BG : ui::ACCENT_SOFT);
                    text(gfx, hist_side_text(e.side == 1 ? 1 : 0), pr, 10.5f, e.side == 1 ? ui::MUTED_TXT : ui::ACCENT_TXT, true, 1);
                    text(gfx, e.head, Gdiplus::RectF(r.X + 4 + 42, r.Y + 2, LW - 4, CH), 11.5f, ui::SUB, true);
                    for (size_t ci = 0; ci < chips.size(); ++ci) {
                        const Chip& c = chips[ci];
                        Gdiplus::RectF cr(cx0 + c.x, r.Y + 2 + c.y, c.w, CH);
                        fill_round(gfx, cr, 7, sc.hot(cr) ? ui::ROW_HOT : ui::ROW);
                        if ((int)ci == e.hl) stroke_round(gfx, cr, 7, ui::ACCENT, 1.6f);
                        if (!c.name.empty()) card_tile(gfx, c.name, Gdiplus::RectF(cr.X + 4, cr.Y + 4, 20, 20), 4);
                        text(gfx, c.txt, Gdiplus::RectF(cr.X + 30, cr.Y, cr.Width - 34, CH), 11.5f, c.name.empty() ? ui::SMALL : ui::NAME);
                        sc.click(cr, c.name);
                        sc.hover(cr, card_tip(c.name, 0, e.head));
                    }
                    const float tx = chips.empty() ? cx0 : cx0 + cx;
                    const std::wstring tail = chips.empty() ? L"无" + e.tail : e.tail;
                    if (!tail.empty())
                        text(gfx, tail, Gdiplus::RectF(tx, r.Y + 2 + cy, std::max(40.f, cx0 + avail - tx), CH), 11, ui::SMALL);
                    continue;
                }
                // 一行放不下时折成两行
                const float tw = sc.w() - 4 - 42 - (RH - 2) - 8;
                const float h = text_width(gfx, e.line, 12, e.kind == HE_END) > tw ? 48 : RH, dy = (h - RH) / 2;
                Gdiplus::RectF r(sc.x(), sc.y, sc.w(), h);
                sc.y += h + 2;
                if (!sc.visible(r)) continue;
                if (sc.hot(r)) fill_round(gfx, r, 8, ui::ROW_HOT);
                float x = r.X + 4;
                if (e.side >= 0) {
                    Gdiplus::RectF pr(x, r.Y + dy + 6, 36, RH - 12);
                    fill_round(gfx, pr, 9, e.side == 0 ? ui::ACCENT_SOFT : ui::MUTED_BG);
                    text(gfx, hist_side_text(e.side), pr, 10.5f, e.side == 0 ? ui::ACCENT_TXT : ui::MUTED_TXT, true, 1);
                }
                x += 42;
                if (!e.card.empty()) card_tile(gfx, e.card, Gdiplus::RectF(x, r.Y + dy + 4, RH - 8, RH - 8), 5);
                x += RH - 2;
                const Gdiplus::Color c = e.kind == HE_END ? ui::HEAD : e.kind == HE_DEATH ? ui::ERR : e.kind == HE_HQ ? ui::WAIT
                                       : e.kind == HE_ATTACK ? ui::ACCENT_TXT
                                       : e.kind == HE_DRAW || e.kind == HE_MULL || e.kind == HE_EFFECT || e.kind == HE_CHOICE ? ui::SUB : ui::NAME;
                text(gfx, e.line, Gdiplus::RectF(x, r.Y, r.X + r.Width - x - 4, h), 12, c, e.kind == HE_END, 0, h > RH);
                sc.click(r, e.card);
                sc.hover(r, e.line);
            }
        }
        sc.finish();
    }
}

static bool history_page_button(HWND hwnd, int btn) {
    if (btn >= BTN_HI_ROW0) {
        const size_t k = (size_t)(btn - BTN_HI_ROW0);
        if (k < g_hist.size() && g_hist[k].file != g_hist_sel) {
            g_hist_sel = g_hist[k].file;
            g_scroll[PNL_HIST_DECK].off = 0; g_scroll[PNL_HIST_LOG].off = 0;
        }
        return true;
    }
    if (btn == BTN_HI_REFRESH) { hist_scan(true); return true; }
    auto refilter = [](int& var, int v) {   // 改模式 / 时间筛选：列表回到顶部，选中的不在结果里就改选第一局
        if (v == var) return;
        const std::wstring before = g_hist_sel;
        var = v; g_scroll[PNL_HIST].off = 0; hist_fix_sel();
        if (g_hist_sel != before) { g_scroll[PNL_HIST_DECK].off = 0; g_scroll[PNL_HIST_LOG].off = 0; }
    };
    if (btn >= BTN_HI_MODE0 && btn <= BTN_HI_MODE0 + 1 + HIST_MODE_TOUR) { refilter(g_hist_mode, btn - BTN_HI_MODE0 - 1); return true; }
    if (btn >= BTN_HI_PERIOD0 && btn < BTN_HI_PERIOD0 + HP_COUNT) { refilter(g_hist_period, btn - BTN_HI_PERIOD0); return true; }
    if (btn == BTN_HI_COPY_MY || btn == BTN_HI_COPY_OPP) {
        const HistMatch* m = hist_selected();
        if (!m) return true;
        const bool mine = btn == BTN_HI_COPY_MY;
        int miss = 0;
        const std::string code = mine ? deck_code(m->me_main, m->me_ally, m->my_deck, &miss)
                                      : deck_code(m->opp_main, m->opp_ally, m->opp_deck, &miss);
        g_hist_copy_btn = btn; g_hist_copy_at = GetTickCount64();
        g_hist_copy_ok = !code.empty() && miss == 0 && copy_to_clipboard(hwnd, widen(code));
        InvalidateRect(hwnd, nullptr, FALSE);
        return true;
    }
    if (btn == BTN_HI_REPORT_SAVE || btn == BTN_HI_REPORT_COPY) {
        const HistMatch* m = hist_selected();
        if (!m) return true;
        g_hist_copy_btn = btn; g_hist_copy_at = GetTickCount64();
        if (btn == BTN_HI_REPORT_COPY) g_hist_copy_ok = copy_to_clipboard(hwnd, hist_report(*m));
        else {
            const std::wstring dir = g_live_dir + L"\\reports";
            CreateDirectoryW(g_live_dir.c_str(), nullptr);
            CreateDirectoryW(dir.c_str(), nullptr);
            std::wstring stem = m->file;
            if (stem.size() > 6 && stem.compare(stem.size() - 6, 6, L".jsonl") == 0) stem.resize(stem.size() - 6);
            const std::wstring path = dir + L"\\" + stem + L".txt";
            g_hist_copy_ok = hist_write_report(*m, path);
            if (g_hist_copy_ok) ShellExecuteW(hwnd, L"open", L"explorer.exe", (L"/select,\"" + path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return true;
    }
    if (btn == BTN_HI_OPEN_DIR) {
        CreateDirectoryW(g_live_dir.c_str(), nullptr);
        CreateDirectoryW(hist_dir().c_str(), nullptr);
        ShellExecuteW(hwnd, L"open", hist_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return true;
    }
    return false;
}

