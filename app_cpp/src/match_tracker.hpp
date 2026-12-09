// app_cpp/src/match_tracker.hpp — MatchTracker：跨帧记牌（含亡计解析、改费规则、反制时机表）
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- match tracker
// 记牌：跨帧累计对方本局公开过的每一张实体牌（按 cardID 区分复制），再按卡名汇总：
// 已用几张、来源（套牌内 / 局内衍生）、当前去向。只消费已过滤的 TrackerView。
//
// 来源判定：本局第一帧对方已存在的全部 cardID 为“套牌”基线（开局卡组 + 总部），
// 之后新出现的 cardID 都是局内生成的（衍生 / 复制 / 召唤）。基线在第 1 回合内建立为精确，
// 中途接入时基线里可能混有接入前已衍生的牌，标为“套牌?”。
enum Origin { ORIGIN_UNKNOWN = 0, ORIGIN_DECK = 1, ORIGIN_DECK_GUESS = 2, ORIGIN_GENERATED = 3 };
static const char* ORIGIN_NAMES[4] = {"unknown", "deck", "deck_guess", "generated"};
static const int WHERE_GONE = -1;

// cost：牌库里这张牌实例的当前费用（BaseCardObject.kredits；被效果改过的，如警察辅助信使队开发的牌为 0）；-1 = 未读到，按卡面
enum GenHow { HOW_TIME = 0, HOW_ORDER = 1, HOW_FIELD = 2, HOW_SPAWN = 3, HOW_CONVERT = 4 };
// gen：局内生成的牌；src / how / exact：其来源（MatchTracker::MySrc，src 空 = 未能归因）。同名牌按来源分行
struct DeckEntry { std::string name; int count; int shuffled = 0; int atk = -1, def = -1; int cost = -1;
                   bool gen = false; std::string src; int how = HOW_TIME; bool exact = false; };   // shuffled：其中局内洗入的张数；atk/def：身材（只有流星等，见 deck_stats_public）
struct PlayedCopy {
    int32_t id; std::string name;
    int first_turn;      // 首次公开时的回合
    int loc_now;         // LOC_*；对方手牌/牌库表示公开后又回去了；WHERE_GONE = 已移出对局
    int origin;          // ORIGIN_*
    int seq;             // 首次出现序号
};
struct PlayedGroup {
    std::string name;
    int first_turn = 0, last_seq = 0;
    int last_origin = ORIGIN_UNKNOWN;           // 最后一张（最近首次公开）的来源
    int copies = 0, from_deck = 0, generated = 0, unknown = 0;
    bool guess = false;                         // 有“套牌?”（中途接入）
    int on_board = 0, in_grave = 0, in_hand = 0, in_deck = 0, gone = 0;
    std::vector<size_t> recs;                   // opp_copies 下标
};
enum KnownSection { KNOWN_OPP_DECK = 0, KNOWN_OPP_HAND = 1, KNOWN_MY_DECK = 2 };
enum KnownWhy { WHY_REVEALED = 0, WHY_SEEN = 1, WHY_PLACED = 2, WHY_SHUFFLED = 3 };
static const char* WHY_NAMES[4] = {"revealed", "seen_before", "placed_on_top", "shuffled_in"};
// cost：明牌的当前花费（按改费记录修正；-1 = 未知），maybe_cost：可能改了它花费、但不确定的来源（不确定时才非空）
struct KnownRow { int section; int pos; int32_t id; std::string name; int why; std::string src = "";
                  int atk = -1, def = -1; int how = -1; bool exact = false; int cost = -1;
                  std::vector<std::string> maybe_cost; bool cost_exact = false; };   // how / exact：src 的归因方式（GenHow；-1 = 无）；cost_exact：buffsFromCards 精确花费
// 对方衍生牌：src 为来源卡（空 = 未能归因）；name 为玩家能确定的卡名（明牌 / 曾公开 / 卡面唯一指定），否则为空
// exact：来源已确定（how：1 按本回合出牌顺序对齐 id 序号 / 2 生成者字段 / 3 开发选择时机 / 4 转换配对）；否则为时间窗口推断
// GenHow 的定义在 DeckEntry 之前（DeckEntry 也记来源的归因方式）
// wx：天气牌的系别（WX_*，来自 TrackerView.opp_weather）；0 = 不是天气牌
struct GenHint { int32_t id; std::string src; int turn; int where; int frame; std::string name; bool exact = false;
                 int how = HOW_TIME; int wx = WX_NONE; };

static bool is_hq_card(const std::string& name) { return name.rfind("card_location_", 0) == 0; }

// ---- 亡计：卡面文字解析 + 授予亡计的牌（步兵第七十三联队提示用）
// 本单位卡面自带的亡计（“亡计：……”这一段，不含引号里授予其他单位的）；没有时返回空。
// 一段亡计到下一个能力（“部署：”“揭示：”这类 2~4 字 + 冒号开头的句子）为止。
static std::wstring own_deathrattle(const std::string& name) {
    static std::mutex mu;
    static std::map<std::string, std::wstring> cache;
    std::lock_guard<std::mutex> lk(mu);
    auto hit = cache.find(name);
    if (hit != cache.end()) return hit->second;
    const CardDetail* d = detail_of(name);
    std::wstring t = d ? widen(d->text) : L"", out;
    size_t nl = t.find(L'\n');
    if (nl != std::wstring::npos) t.resize(nl);                // 之后是关键词说明
    int depth = 0;
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i] == L'“') { ++depth; continue; }
        if (t[i] == L'”') { depth = std::max(0, depth - 1); continue; }
        if (depth || t.compare(i, 3, L"亡计：") != 0) continue;
        size_t j = i + 3;
        int dq = 0;
        for (; j < t.size(); ++j) {
            if (t[j] == L'“') ++dq;
            else if (t[j] == L'”') dq = std::max(0, dq - 1);
            else if (!dq && t[j] == L'。') {
                size_t k = j + 1, n = 0;
                while (k < t.size() && n < 5 && t[k] != L'：' && t[k] != L'。' && t[k] != L'，' && t[k] != L'“') { ++k; ++n; }
                if (k < t.size() && t[k] == L'：' && n >= 2) { ++j; break; }
            }
        }
        out = t.substr(i + 3, j - (i + 3));
        break;
    }
    cache[name] = out;
    return out;
}
// 授予亡计的牌给出的那段亡计：“亡计：……”引号里的内容；没有时返回空
static std::wstring granted_deathrattle(const std::string& src) {
    const CardDetail* d = detail_of(src);
    std::wstring t = d ? widen(d->text) : L"";
    size_t p = t.find(L"“亡计：");
    if (p == std::wstring::npos) return L"";
    p += 4;
    size_t e = t.find(L'”', p);
    return t.substr(p, e == std::wstring::npos ? std::wstring::npos : e - p);
}
// 让其他单位获得亡计 / 改变亡计的牌。目标由打出时的 CurrentTarget 给出（ZoneCard.target）。
enum DrGrantKind {
    DRG_BOARD,      // 所有友方场上单位获得亡计（远大目标、特攻）
    DRG_TWICE,      // 所有友方场上单位：亡计额外触发一次（义重如山）
    DRG_TARGET,     // 指定的 1 个单位获得亡计（丛林战、惩戒、波斯走廊）
    DRG_SIDE_ALL,   // 手牌、卡组、场上所有友方 nation 单位（IJN 大和号）
    DRG_DECK,       // 卡组中所有 nation 单位（胜利花园）
    DRG_GEN_ZERO,   // 加入手牌的 A6M2 零战（7075 铝）
    DRG_STRIP,      // 触发 1 个单位的亡计，敌方单位随后失去亡计（战争财）
};
struct DrGrantCard { const char* id; int kind; const char* nation; };
static const DrGrantCard kDrGrantCards[] = {
    {"card_event_7075_aluminium", DRG_GEN_ZERO, ""},
    {"card_event_fortunes_of_war", DRG_STRIP, ""},
    {"card_event_greater_purpose", DRG_BOARD, ""},
    {"card_event_japan_duty", DRG_TWICE, ""},
    {"card_event_jungle_warfare", DRG_TARGET, ""},
    {"card_event_persian_corridor", DRG_TARGET, ""},
    {"card_event_retribution7", DRG_TARGET, ""},
    {"card_event_retribution_j", DRG_TARGET, ""},
    {"card_event_special_attack", DRG_BOARD, ""},
    {"card_event_victory_garden", DRG_DECK, "美国"},
    {"card_event_yamato", DRG_SIDE_ALL, "日本"},
};
static const DrGrantCard* dr_grant_card(const std::string& name) {
    if (name.empty()) return nullptr;
    const std::string stem = strip_variant(name);
    for (const auto& c : kDrGrantCards) if (name == c.id || stem == c.id) return &c;
    return nullptr;
}
static bool is_unit_detail(const CardDetail* d) {
    if (!d) return false;
    for (const char* t : {"步兵", "坦克", "火炮", "战斗机", "轰炸机"}) if (!strcmp(d->type, t)) return true;
    return false;
}

// ---- 我方手牌 / 牌库的改费 ----
// 卡牌效果用 ChangeKreditCost 模式 1（加减基础花费）/ 2（设为某值）改我方手牌 / 牌库里的牌，改后的花费加密存放读不到
// （见 B-008），这里按规则记下。规则逐张对照字节码里 ChangeKreditCost 的数值 / 模式与卡面文字（2026-11-13）。
// 模式 0（临时增益）/ 4（清除增益）不建模。打出到场上后这类改动不再起作用；回到手牌 / 牌库时卡牌重置，记录清除
enum CostTrig {
    CT_PLAY,        // 打出 / 触发（首次公开）时作用于 scope 里符合 filter 的牌
    CT_DEATH,       // 亡计：被消灭时
    CT_AURA_HAND,   // 在场时：符合 filter 的牌加入手牌（第 27 燧发枪兵团）
    CT_CHOSEN,      // 选中 1 张牌：战斗日志里这张牌的 choosecard 条目给出被选中的牌
    CT_DRAWN,       // 亡计抽出的牌：战斗日志 drawcard 条目（T-34-76D）
    CT_HQ_HIT,      // 对敌方总部造成伤害时（兰开斯特 B.III）：战斗日志里它的 attack / damage 条目含敌方总部
    CT_RANDOM,      // 随机 1 张：不知道是哪张，只提示
};
enum CostScope { CS_HAND = 1, CS_DECK = 2, CS_BOTH = 3 };
enum CostFilter { CF_ANY, CF_UNIT, CF_ORDER, CF_GERMAN_ODD, CF_SOVIET_TANK, CF_BRIT_ORDER, CF_BOND, CF_COST_GE5,
                  CF_UNIT_LE2, CF_ANZAC, CF_GERMAN_UNIT };
// enemy：作用于打出者的对方（对方打出时改我方的牌）；set：设为 val，否则加 val；floor：下限
struct CostRule { const char* id; int trig; bool enemy; int scope; int filter; bool set; int val; int floor; const wchar_t* what; };
static const CostRule kCostRules[] = {
    {"card_event_standard_ammo",          CT_PLAY,      false, CS_BOTH, CF_UNIT,        false, -1, 0, L"手牌和卡组中的友方单位 -1"},
    {"card_event_front_and_homeland",     CT_PLAY,      false, CS_DECK, CF_GERMAN_ODD,  false, -1, 0, L"卡组中奇数花费的德国牌 -1"},
    {"card_event_national_service_home",  CT_PLAY,      false, CS_DECK, CF_BRIT_ORDER,  false, -1, 0, L"卡组中的英国指令和反制 -1"},
    {"card_event_your_courage",           CT_PLAY,      false, CS_HAND, CF_BOND,        false, -1, 0, L"手中的协力牌 -1"},
    {"card_event_aerial_reconaissance",   CT_PLAY,      false, CS_HAND, CF_ORDER,       false, -1, 1, L"手牌中的指令 -1"},
    {"card_unit_mikawa_regiment",         CT_PLAY,      false, CS_HAND, CF_ANY,         false, +1, 0, L"友方手牌 +1"},
    {"card_event_active_sonar",           CT_PLAY,      true,  CS_HAND, CF_ANY,         false, +3, 0, L"对手手牌 +3"},
    {"card_unit_40th_cavalry_regiment",   CT_DEATH,     false, CS_HAND, CF_ANY,         false, -1, 0, L"手牌 -1"},
    {"card_unit_175th_motorized",         CT_DEATH,     false, CS_BOTH, CF_SOVIET_TANK, false, -1, 0, L"手牌和卡组中的苏联坦克 -1"},
    {"card_unit_27_fusiliers",            CT_AURA_HAND, false, CS_HAND, CF_GERMAN_UNIT, false, -1, 1, L"加入手牌的德国单位 -1"},
    {"card_event_observer_corps",         CT_CHOSEN,    false, CS_HAND, CF_COST_GE5,    false, -2, 0, L"选中的手牌 -2"},
    {"card_event_hmas_warramunga",        CT_CHOSEN,    false, CS_HAND, CF_ANZAC,       false, -1, 0, L"选中的澳新军团手牌 -1"},
    {"card_unit_4_fallschirmjager",       CT_CHOSEN,    false, CS_HAND, CF_UNIT_LE2,    true,   0, 0, L"选中的手牌单位花费为 0"},
    {"card_unit_gordon_highlanders",      CT_CHOSEN,    false, CS_BOTH, CF_ORDER,       true,   0, 0, L"选中的指令花费为 0"},
    {"card_event_exploit_the_gap",        CT_CHOSEN,    false, CS_BOTH, CF_UNIT,        true,   0, 0, L"选中的单位花费为 0"},
    {"card_unit_t_34_76d",                CT_DRAWN,     false, CS_BOTH, CF_ANY,         false, -2, 0, L"抽出的 T-34 -2"},
    {"card_unit_lancaster_biii",          CT_HQ_HIT,    true,  CS_HAND, CF_ANY,         false, +1, 0, L"对手手牌 +1"},
    {"card_event_storm2_thunderstorm2",   CT_RANDOM,    false, CS_BOTH, CF_ANY,         false, -1, 0, L"随机 1 张友方牌 -1"},
    {"card_event_storm2_thunderstorm2",   CT_RANDOM,    true,  CS_HAND, CF_ANY,         false, +1, 0, L"随机 1 张对手手牌 +1"},
    {"card_event_orp_orzel",              CT_RANDOM,    true,  CS_HAND, CF_ANY,         false, +2, 0, L"随机 1 张对手明牌 +2"},
};
// 按衍生来源改费（生成时就改好，my_src 是该来源）：set = 设为 val，否则 卡面 + val
struct CostSrcRule { const char* src; bool set; int val; };
static const CostSrcRule kCostSrcRules[] = {
    {"card_event_pams", true, 0},                     // 开发进卡组，花费为 0
    {"card_event_7075_aluminium", true, 0},           // A6M2 零战花费为 0
    {"card_event_imperial_weapon_no_2", true, 0},     // 试制橘花花费为 0
    {"card_event_pilot_escape", false, -1},           // 开发的主国空军 -1
    {"card_event_supply_chain", true, 1},             // 被弃掉时加入的复制花费为 1
    {"card_event_carrier_battle", false, +1},         // 加入敌方手牌，所有数值 +1
    {"card_event_seize_the_initiative", false, +1},
};
// 协力牌（卡面文字里不写关键词）：card_data.json 里带 ability.bond 标签的卡（2026-11-13）
static const char* kBondCards[] = {
    "card_event_drive_into_the_sea", "card_event_home_guard", "card_event_the_land_girls", "card_event_volunteer_corps_home",
    "card_unit_18_infantry_regiment", "card_unit_18th_bersaglieri", "card_unit_199th_rifle_regiment",
    "card_unit_1st_defense_battalion", "card_unit_211th_tokyo", "card_unit_27_fusiliers", "card_unit_289th_gatchina",
    "card_unit_40_panzergrenadier", "card_unit_43_infantry_regiment", "card_unit_573rd_rifles", "card_unit_5th_bersaglieri",
    "card_unit_74_panzergrenadier", "card_unit_9th_bersaglieri", "card_unit_9th_guards_regiment", "card_unit_defiant_mk_i",
    "card_unit_f6f_hellcat_home", "card_unit_iosef_stalin_ii_1944", "card_unit_ki_61_i_tei", "card_unit_kofu_regiment",
    "card_unit_layforce", "card_unit_m3_lee_home", "card_unit_magnificent_seven", "card_unit_raf_mustang",
    "card_unit_the_polar_bears", "card_unit_the_professionals", "card_unit_valentine_mk_ii",
};
static std::vector<const CostRule*> cost_rules_of(const std::string& name) {
    std::vector<const CostRule*> out;
    if (name.empty()) return out;
    const std::string stem = strip_variant(name);
    for (const auto& r : kCostRules) if (name == r.id || stem == r.id) out.push_back(&r);
    return out;
}
static const CostSrcRule* cost_src_rule(const std::string& src) {
    if (src.empty()) return nullptr;
    const std::string stem = strip_variant(src);
    for (const auto& r : kCostSrcRules) if (src == r.src || stem == r.src) return &r;
    return nullptr;
}
static bool is_bond_card(const std::string& name) {
    const std::string stem = strip_variant(name);
    for (const char* b : kBondCards) if (name == b || stem == b) return true;
    return false;
}
// cur：这张牌当前的花费（已含之前的改动）
static bool cost_filter_ok(int filter, const std::string& name, int cur) {
    const CardDetail* d = detail_of(name);
    auto order = [&] { return d && (!strcmp(d->type, "指令") || !strcmp(d->type, "反制")); };
    auto nat = [&](const char* n) { return d && !strcmp(d->nation, n); };
    switch (filter) {
    case CF_ANY: return true;
    case CF_UNIT: return is_unit_detail(d);
    case CF_ORDER: return order();
    case CF_GERMAN_ODD: return nat("德国") && cur >= 0 && cur % 2 == 1;
    case CF_SOVIET_TANK: return nat("苏联") && d && !strcmp(d->type, "坦克");
    case CF_BRIT_ORDER: return nat("英国") && order();
    case CF_BOND: return is_bond_card(name);
    case CF_COST_GE5: return cur >= 5;
    case CF_UNIT_LE2: return is_unit_detail(d) && cur >= 0 && cur <= 2;
    case CF_ANZAC: return nat("澳新");
    case CF_GERMAN_UNIT: return nat("德国") && is_unit_detail(d);
    }
    return false;
}

// ---- 反制的触发时机（我方回合排除用）：卡面文字“敌方单位部署时 / 单位移至前线时 / 单位攻击时 / 敌方使用指令时 /
// 友方单位被消灭时 / 友方总部受到伤害时……”。我方回合里发生了某种时机、对方当时的剩余指挥点够触发、却没有任何反制触发，
// 说明对方没放下这类反制（对方回合才能放，本回合内一直成立）。只登记时机明确、能从读数判断的；回合结束时 /
// 额外抽牌 / 致命伤害 / 没写触发时机的（闪电袭击、遥远的桥、第一响应、塔尔伯特、国家消防局、暂避锋芒）不登记
enum CmTrig { CMT_DEPLOY, CMT_MOVE_FRONT, CMT_OCCUPY, CMT_ATTACK, CMT_ORDER, CMT_OPP_DEAD, CMT_OPP_HQ_HIT, CMT_COUNT };
enum CmCond : unsigned {
    CMC_NOT_HIDDEN = 1,        // 部署的单位卡面不带“隐蔽”（带的话只有袭击落点注明会触发，其余部署类不排除）
    CMC_DEPLOY_ABL = 2,        // 部署：单位有“部署：”能力（规避动作：反制其部署）
    CMC_TGT_UNIT   = 4,        // 我方的指令 / 部署指向了对方单位
    CMC_TGT_ANY    = 8,        // 我方的指令指向了对方的牌（单位或总部）
    CMC_ORDER_GE4  = 16,       // 指令花费不小于 4（道丁系统）
    CMC_SECOND     = 32,       // 本回合第二张指令（诱敌）
    CMC_ATK_HQ     = 64,       // 攻击对方总部
    CMC_ATK_UNIT   = 128,      // 攻击对方单位
    CMC_ROOM       = 256,      // 要往对方支援阵线 / 战场加牌：对方支援阵线满了可能不触发，满了不排除
};
struct CmRule { const char* id; int trig; unsigned cond; };
static const CmRule kCmRules[] = {
    {"card_event_careless_talk", CMT_DEPLOY, CMC_NOT_HIDDEN},   {"card_event_from_the_deep", CMT_DEPLOY, CMC_NOT_HIDDEN},
    {"card_event_sea_hunters", CMT_DEPLOY, CMC_NOT_HIDDEN},     {"card_event_airstrike", CMT_DEPLOY, CMC_NOT_HIDDEN},
    {"card_event_prinz_eugen", CMT_DEPLOY, CMC_NOT_HIDDEN},     {"card_event_lost_convoy", CMT_DEPLOY, CMC_NOT_HIDDEN},
    {"card_event_stranglehold", CMT_DEPLOY, CMC_NOT_HIDDEN},    {"card_event_aerial_reconaissance", CMT_DEPLOY, CMC_NOT_HIDDEN},
    {"card_event_radar_alert", CMT_DEPLOY, CMC_NOT_HIDDEN | CMC_ROOM},
    {"card_event_ski_troops", CMT_DEPLOY, CMC_NOT_HIDDEN | CMC_ROOM},
    {"card_event_dawn_and_dusk", CMT_DEPLOY, CMC_NOT_HIDDEN | CMC_ROOM},
    {"card_event_hit_the_drop_point", CMT_DEPLOY, 0},
    {"card_event_evasive_action", CMT_DEPLOY, CMC_NOT_HIDDEN | CMC_DEPLOY_ABL},
    {"card_event_close_call", CMT_DEPLOY, CMC_NOT_HIDDEN | CMC_TGT_UNIT}, {"card_event_close_call", CMT_ORDER, CMC_TGT_UNIT},
    {"card_event_missing", CMT_MOVE_FRONT, 0},             {"card_event_envelop", CMT_MOVE_FRONT, 0},
    {"card_event_unexpected_resistance", CMT_MOVE_FRONT, 0}, {"card_event_hold_the_line", CMT_MOVE_FRONT, 0},
    {"card_event_westerplatte", CMT_MOVE_FRONT, CMC_ROOM},
    {"card_event_enemy_spotted", CMT_OCCUPY, 0},
    {"card_event_scatter_tactics", CMT_ATTACK, 0},         {"card_event_entrapment", CMT_ATTACK, 0},
    {"card_event_air_defense", CMT_ATTACK, 0},             {"card_event_sniped", CMT_ATTACK, 0},
    {"card_event_merchant_navy", CMT_ATTACK, 0},           {"card_event_friendly_fire_fin", CMT_ATTACK, 0},
    {"card_event_against_the_odds", CMT_ATTACK, 0},        {"card_event_cold_trap", CMT_ATTACK, CMC_ROOM},
    {"card_event_counter_battery", CMT_ATTACK, 0},         {"card_event_disastrous_victory", CMT_ATTACK, CMC_ROOM},
    {"card_event_counter_strike", CMT_ATTACK, CMC_ATK_HQ}, {"card_event_decisive_defense", CMT_ATTACK, CMC_ATK_HQ | CMC_ROOM},
    {"card_event_stubborn_defense", CMT_ATTACK, CMC_ATK_UNIT}, {"card_event_in_the_navy", CMT_ATTACK, CMC_ATK_UNIT},
    {"card_event_entanglement", CMT_ATTACK, CMC_ATK_UNIT | CMC_ROOM},
    {"card_event_foiled_plans", CMT_ORDER, 0},             {"card_event_hms_spectre", CMT_ORDER, 0},
    {"card_event_ultra", CMT_ORDER, 0},                    {"card_event_dowding_system", CMT_ORDER, CMC_ORDER_GE4},
    {"card_event_lure", CMT_ORDER, CMC_SECOND},            {"card_event_interception", CMT_ORDER, CMC_TGT_ANY},
    {"card_event_secret_operatives", CMT_ORDER, CMC_TGT_UNIT},
    {"card_event_retribution9", CMT_OPP_DEAD, 0},          {"card_event_fresh_recruits", CMT_OPP_DEAD, 0},
    {"card_event_swift_response", CMT_OPP_DEAD, 0},        {"card_event_rescue_mission", CMT_OPP_DEAD, 0},
    {"card_event_retaliation", CMT_OPP_HQ_HIT, 0},         {"card_event_heartland_defense", CMT_OPP_HQ_HIT, CMC_ROOM},
    {"card_event_sisu", CMT_OPP_HQ_HIT, 0},
};
// 排除理由里的时机名
static const wchar_t* const CMT_ZH[CMT_COUNT] = {L"部署", L"移至前线", L"占领前线", L"攻击", L"使用指令", L"对方单位被消灭", L"对方总部受伤"};

struct MatchTracker {
    uint64_t key = 0;
    int last_turn = -1;
    MatchEdge edge;
    std::vector<PlayedCopy> opp_copies;          // 首次出现顺序
    std::map<int32_t, size_t> index;             // card_id → opp_copies 下标
    std::map<int32_t, std::string> known_name;   // 对方曾公开 / 明牌 / 置顶过的 id → 卡名
    std::map<int32_t, int> known_why;            // id → KnownWhy（手牌记忆的原因）
    std::vector<int32_t> baseline;               // 已排序
    bool baseline_set = false, baseline_exact = false;
    std::vector<PlayedGroup> opp_groups;         // 最近出现的在前
    std::vector<KnownRow> known;                 // 牌库顶 / 手牌已知
    std::vector<DeckEntry> my_deck;              // 按费用升序（当前费用，读不到按卡面）、卡名升序
    int my_deck_total = 0;
    int resets = 0, seq = 0;
    // 对方衍生牌提示：局内新生成、落在对方手牌 / 牌库（隐藏区）的牌，归因到生成它的公开来源卡
    std::map<int32_t, GenHint> gen_rec;          // id → 归因记录（跨帧）
    std::vector<GenHint> gen_hints;              // 当前仍在对方手牌 / 牌库的，最新的在前
    struct PubEvent { int frame; std::string name; int turn; int32_t id = 0; };
    std::vector<PubEvent> recent_pub;            // 对方牌首次公开（帧号、卡名、回合）
    std::map<int32_t, std::string> seen_names;   // 本局玩家见过卡名的 id（公开区 + 我方），解析生成者用
    // 按出牌顺序对齐：双方卡牌首次公开的顺序（≈ 出牌记录），以及本局见过的每个衍生 id（可见时带卡名）
    struct Play { int frame; int turn; int32_t id; std::string name; int side = -1; };   // side：左右下标
    std::vector<Play> plays;
    std::set<int32_t> pub_seen_all;
    std::map<int32_t, std::string> gen_vis;      // 衍生 id → 玩家可见的卡名（空 = 一直在对方隐藏区）
    std::map<int32_t, std::string> order_src;    // 对齐结果：衍生 id → 来源卡名
    std::map<int32_t, uint32_t> sig_prev;        // 对方公开卡 → 上次见到的 spawnCardChosen 哈希
    struct SpawnEvent { int frame; int32_t src; bool used; };
    std::vector<SpawnEvent> spawn_events;        // 该卡刚完成开发 / 选择；一次事件只归给一张衍生牌
    // 转换（ConvertCard）：原卡离开所在区（进弃牌区 / 消失），同一方在转换的落点出现新 id。
    // 配对成功：新牌的来源 = 执行转换的卡（不是原卡）；原卡不算“出牌”，从出牌顺序 / 时间窗口里去掉
    struct ConvLeave { int frame; int32_t id; int side; int from; bool used; };    // side：左右下标
    struct ConvBorn { int frame; int32_t id; int side; int loc; std::string name; bool done; };
    struct ConvRec { std::string src; int32_t from; };
    std::map<int32_t, std::pair<int, int>> loc_prev;   // 上一帧 id → {side, loc}（只含 TrackerView 里看得到的 id）
    std::set<int32_t> ever_seen;
    std::vector<ConvLeave> conv_leave;
    std::vector<ConvBorn> conv_born;
    std::map<int32_t, ConvRec> conv;             // 新 id → 执行转换的卡
    std::set<int32_t> converted_from;            // 被转换掉的原卡 id
    std::set<int32_t> conv_log_done;             // 已回放的接入前日志条目（track_converts）
    // 我方局内生成的牌（卡名本来可见）的来源：转换配对 > 出牌顺序对齐 > 同回合时间窗口推测
    struct MySrc { std::string src; int how = HOW_TIME; bool exact = false; };
    std::map<int32_t, MySrc> my_src;             // 我方衍生 id → 来源（src 空 = 未能归因）
    std::map<int32_t, std::pair<int, int>> my_gen_first;   // 我方衍生 id → {首次见到的帧, 所在区}
    int frame = 0;
    // 预备模式：我方卡组里出现过 reserved 的开局牌（id < 1000）。本局内一旦成立就保持
    bool reserve_mode = false;
    std::string reserve_evidence;                // 判定依据的那张牌
    // 被消灭的单位（GS.DestroyedCardsIDs_*，起义 / 步兵第七十三联队用）与本局授予的亡计。
    // 卡名只取玩家看得到的（seen_names）；对方隐藏区的牌只按 id 记授予，消灭后公开了才知道卡名 / 国家
    struct DrGrant { std::string src; int turn; bool twice; std::string nation; };   // twice：义重如山（额外触发一次）
    struct DeadUnit { int32_t id; int side; std::string name; int turn;              // side：左右下标；turn -1 = 接入前
                      std::vector<DrGrant> grants; bool stripped = false; };          // 消灭时身上的授予 / 已失去亡计
    std::vector<DeadUnit> dead;                  // 消灭顺序
    std::set<int32_t> dead_ids[2];
    int attach_turn = -1;                        // 接入第一帧的回合
    // 对方场上隐蔽中的单位（B-061，track_covert）：id → {首次见到它隐蔽在场上的游戏回合（-1 = 接入第一帧就已在场）,
    // 连续不在的帧数}。卡名在隔离层已抹掉，这里只有 id / 位置
    struct CovertRec { int since = -1; int miss = 0; };
    std::map<int32_t, CovertRec> covert;
    static const int COVERT_MISS_FRAMES = 4;     // 约 1 秒不在场上 / 已揭示才去掉（不稳定帧里可能暂时读不到）
    std::map<int32_t, std::vector<DrGrant>> dr_grants;   // 单位 id → 获得过的亡计（离场回到手牌 / 牌库时重置）
    std::set<int32_t> dr_stripped;               // 失去亡计的单位（战争财）
    std::set<int32_t> dr_board_prev;             // 上一帧场上的 id
    struct DrPending { int32_t src_id; std::string src; int side; int turn; int frame; };
    std::vector<DrPending> dr_pending;           // 指定目标的授予：等打出的牌带出 CurrentTarget
    struct DrLoose { std::string src; int side; int turn; };
    std::vector<DrLoose> dr_unresolved;          // 目标没读到的授予（无法归到单位）
    std::vector<DrLoose> dr_gen_zero;            // 7075 铝：该回合生成的 A6M2 零战带亡计
    // 豹式坦克 A 型 防磁装甲型（字节码）：每次行动后（OnAfterAttack / OnMoveToFrontline，含被迫移动）operationCount + 1，
    // 并 ChangeKreditCost(自身, +operationCount)；OnCardReset（回到手牌 / 牌库）清零。行动 n 次后花费 = 卡面 + n(n+1)/2。
    // 乌拉尔工厂类按目标花费结算，所以数我方场上这张牌的行动次数
    struct OpPrev { int zone; int atk; };
    std::map<int32_t, OpPrev> ops_prev;          // 我方场上的豹式防磁：上一帧的区 / 本回合攻击次数
    std::map<int32_t, int> ops;                  // id → 本局（上场后）行动次数
    std::set<int32_t> ops_unsure;                // 次数可能偏少：接入时已在场上 / 读不到攻击次数
    // 坟场（坟场窗用，track_grave）：进弃牌区的牌进入前在哪个区（定类别：打出 / 阵亡 / 弃置）、哪个回合进入；
    // 以及消失的牌（不在任何区，持续 GV_GONE_FRAMES 帧才算移出对局，重新出现即删除）。
    // 只记玩家看得到的卡名：对方隐藏区的牌取 known_name，不认得的为空（界面不列出）
    struct GvLoc { int side; int loc; std::string name; };                         // side：左右下标
    struct GvRec { int side; int from; std::string name; int turn; int frame; };   // from：进入前所在区（-1 = 未知）；turn -1 = 接入前
    static const int GV_GONE_FRAMES = 4;         // 约 1 秒（只数稳定帧之间的帧号差）
    std::map<int32_t, GvLoc> gv_prev;            // 上一稳定帧每个 id 的位置
    std::map<int32_t, GvRec> gv_grave;           // 进过弃牌区的 id → 最近一次进入的记录
    std::map<int32_t, GvRec> gv_missing;         // 刚消失、等待确认
    std::map<int32_t, GvRec> gv_gone;            // 已移出对局（from = 消失前所在区）
    // 对方牌库情报（track_intel，情报窗 / 主窗口对方牌库页用）：我方打出巨人计算机（对方卡组里 3 张指令的复制洗入我方卡组）、
    // 夜袭 / ORP 闪电号（对方卡组里 1 张指令的复制加入手牌）、直布罗陀巨岩（第 1 段开发的是对方卡组里的牌）得到的牌，
    // 说明那时对方牌库里有同名的牌。
    // 一次出牌一条观察：记下当时对方牌库的 id（只有 id）；复制按我方衍生牌的来源（my_src）认，卡名本来可见
    // seen：直布罗陀巨岩第 1 段开发的全部选项（动作流里我方的 SelectCardToDrawPending），不只是选中的那张
    struct IntelObs { std::string src; int turn; std::vector<int32_t> deck; std::map<int32_t, std::string> copies; std::vector<std::string> seen; };
    std::map<std::tuple<std::string, int, int>, IntelObs> intel_obs;   // {来源, 回合, 本回合第几次} → 观察
    struct IntelRow { std::string name; std::string src; int turn; int n; bool exact; int copies = 1; };   // copies：仍有效的观察里一共复制到几张（可能是同一张）
    std::vector<IntelRow> intel;                 // 当前仍可能在对方牌库里的（每帧重算），最近的在前

    void reset(uint64_t k) {
        key = k; last_turn = -1; opp_copies.clear(); index.clear(); known_name.clear(); known_why.clear();
        baseline.clear(); baseline_set = baseline_exact = false;
        opp_groups.clear(); known.clear(); seq = 0; ++resets;
        gen_rec.clear(); gen_hints.clear(); recent_pub.clear(); seen_names.clear();
        sig_prev.clear(); spawn_events.clear(); frame = 0;
        plays.clear(); pub_seen_all.clear(); gen_vis.clear(); order_src.clear();
        loc_prev.clear(); ever_seen.clear(); conv_leave.clear(); conv_born.clear(); conv.clear(); converted_from.clear(); conv_log_done.clear();
        my_src.clear(); my_gen_first.clear();
        reserve_mode = false; reserve_evidence.clear(); g_reserve_mode.store(false);
        dead.clear(); dead_ids[0].clear(); dead_ids[1].clear(); attach_turn = -1; covert.clear();
        dr_grants.clear(); dr_stripped.clear(); dr_board_prev.clear(); dr_pending.clear();
        dr_unresolved.clear(); dr_gen_zero.clear();
        ops_prev.clear(); ops.clear(); ops_unsure.clear();
        cmod.clear(); cost_pending.clear(); cost_notes.clear(); cost_log_done.clear();
        cost_dead_seen[0].clear(); cost_dead_seen[1].clear(); cost_prev_hand.clear(); cost_prev_out.clear();
        opp_hand_mods.clear(); opp_deck_mods.clear(); ohm_log_done.clear(); ohm_dead_seen[0].clear(); ohm_dead_seen[1].clear(); ohm_prev_hand.clear();
        gv_prev.clear(); gv_grave.clear(); gv_missing.clear(); gv_gone.clear();
        intel_obs.clear(); intel.clear();
        cm_turn = -1; cm_reset_turn();
    }

    // 反制排除（我方回合内）：时机发生时记下对方剩余指挥点，等 CM_SETTLE 帧看有没有反制触发。期间没有任何反制触发 →
    // 符合这个时机（含条件）的反制记入 cm_excl（同名取最高的那次费用）；有反制触发 → 这次时机不用（同一时机可能有多张反制，
    // 只看到一张触发说明不了别的），触发的那张记入 cm_fired（同名反制不能同时放两张，本回合不会再触发）。换回合清空。
    // 剩余指挥点取时机发生前一帧的界面值（触发会扣费）；读不到时不排除
    struct CmEvent { int frame; int trig; int kr; std::string card; unsigned cond; };   // cond：这次时机满足的 CmCond
    struct CmExcl { int kr = -1; int trig = 0; std::string card; };   // card：触发时机的我方牌（对局诊断用；单位被消灭 / 总部受伤为空）
    static const int CM_SETTLE = 12;             // 约 3 秒（反制触发动画后才进弃牌区）
    int cm_turn = -1, cm_ui_prev = -1, cm_orders = 0, cm_front_prev = -1, cm_hq_prev = -1;
    bool cm_started = false;                     // 本回合已有一帧基线（之后的变化才算时机）
    std::vector<CmEvent> cm_events;
    std::map<std::string, CmExcl> cm_excl;       // 反制卡名（kCmRules 的 id）→ 未触发时最高的剩余指挥点
    std::set<std::string> cm_fired;              // 本回合已触发的反制卡名
    std::vector<int> cm_fire_frames;
    struct CmMinePrev { int loc = -1, atk = -1, eff_cost = -1; };
    std::map<int32_t, CmMinePrev> cm_mine_prev;            // 我方牌 id → {区, attack_count, 手牌实际花费}
    std::set<int32_t> cm_opp_hand_prev, cm_opp_dead_prev;
    void cm_reset_turn() {
        cm_ui_prev = -1; cm_orders = 0; cm_front_prev = -1; cm_hq_prev = -1; cm_started = false;
        cm_events.clear(); cm_excl.clear(); cm_fired.clear(); cm_fire_frames.clear();
        cm_mine_prev.clear(); cm_opp_hand_prev.clear(); cm_opp_dead_prev.clear();
    }
    void track_counter_turn(const TrackerView& v) {
        const Snapshot& s = v.s;
        if (s.turn != cm_turn) { cm_turn = s.turn; cm_reset_turn(); }
        if (s.local_turn != 1 || (s.pregame_state >= 0 && s.pregame_state < 4)) { cm_reset_turn(); return; }
        const int kr = cm_ui_prev;                       // 时机发生前的剩余指挥点
        // 对方反制触发：上一帧在对方手牌里的牌在我方回合进了弃牌区，且是反制
        std::set<int32_t> opp_hand(v.opp_hand_ids.begin(), v.opp_hand_ids.end());
        for (const auto& c : s.zones[v.opp][LOC_GRAVE]) {
            if (!cm_opp_hand_prev.count(c.id)) continue;
            const CardDetail* d = detail_of(c.name);
            if (d && !strcmp(d->type, "反制")) { cm_fired.insert(c.name); cm_fire_frames.push_back(frame); }
        }
        // 对方支援阵线是否还有空位（加牌类反制）
        int opp_support = 0;
        for (const auto& c : s.zones[v.opp][LOC_HQ]) if (!is_hq_card(c.name)) ++opp_support;
        const unsigned room = opp_support <= 3 ? CMC_ROOM : 0;
        std::set<int32_t> opp_units, opp_hq;
        for (int l : {LOC_HQ, LOC_FRONT})
            for (const auto& c : s.zones[v.opp][l]) (is_hq_card(c.name) ? opp_hq : opp_units).insert(c.id);
        auto tgt_cond = [&](int32_t t) -> unsigned {
            if (t <= 0) return 0;
            if (opp_units.count(t)) return CMC_TGT_UNIT | CMC_TGT_ANY | CMC_ATK_UNIT;
            if (opp_hq.count(t)) return CMC_TGT_ANY | CMC_ATK_HQ;
            return 0;
        };
        auto ev = [&](int trig, const std::string& card, unsigned cond) {
            if (cm_started && kr >= 0) cm_events.push_back({frame, trig, kr, card, cond | room});
        };
        // 我方的牌：出牌（手牌 → 场上 / 弃牌区）、移至前线、攻击
        int front_now = 0;
        for (int sd = 0; sd < 2; ++sd) front_now += (int)s.zones[sd][LOC_FRONT].size();
        std::map<int32_t, CmMinePrev> mine;
        for (int l : {LOC_HAND, LOC_HQ, LOC_FRONT, LOC_GRAVE})
            for (const auto& c : s.zones[v.mine][l]) {
                if (is_hq_card(c.name)) continue;
                mine[c.id] = {l, c.attack_count, c.eff_cost};
                auto pv = cm_mine_prev.find(c.id);
                if (pv == cm_mine_prev.end()) continue;
                const int from = pv->second.loc;
                const CardDetail* d = detail_of(c.name);
                const bool unit = is_unit_detail(d), order = d && !strcmp(d->type, "指令");
                if (from == LOC_HAND && (l == LOC_HQ || l == LOC_FRONT) && unit) {
                    std::wstring t = widen(d->text);
                    size_t nl = t.find(L'\n');
                    if (nl != std::wstring::npos) t.resize(nl);   // 之后是关键词说明
                    unsigned cond = tgt_cond(c.target) & CMC_TGT_UNIT;
                    if (t.find(L"部署：") != std::wstring::npos) cond |= CMC_DEPLOY_ABL;
                    if (t.find(L"隐蔽") == std::wstring::npos) cond |= CMC_NOT_HIDDEN;
                    ev(CMT_DEPLOY, c.name, cond);
                } else if (from == LOC_HAND && l == LOC_GRAVE && order && !log_lists(s, "discard", c.id)) {
                    ++cm_orders;
                    int cost = pv->second.eff_cost >= 0 ? pv->second.eff_cost : my_cost_fix(c.id);
                    if (cost < 0) cost = d->cost;
                    unsigned cond = tgt_cond(c.target) & (CMC_TGT_UNIT | CMC_TGT_ANY);
                    if (cost >= 4) cond |= CMC_ORDER_GE4;
                    if (cm_orders == 2) cond |= CMC_SECOND;
                    ev(CMT_ORDER, c.name, cond);
                } else if (from == LOC_HQ && l == LOC_FRONT && unit) {
                    ev(CMT_MOVE_FRONT, c.name, 0);
                    if (cm_front_prev == 0) ev(CMT_OCCUPY, c.name, 0);
                }
                const int a0 = pv->second.atk;
                if ((l == LOC_HQ || l == LOC_FRONT) && from == l && a0 >= 0 && c.attack_count > a0)
                    ev(CMT_ATTACK, c.name, tgt_cond(c.target) & (CMC_ATK_HQ | CMC_ATK_UNIT));
            }
        // 对方单位被消灭、对方总部受伤
        std::set<int32_t> opp_dead(s.destroyed[v.opp].begin(), s.destroyed[v.opp].end());
        for (int32_t id : opp_dead) if (!cm_opp_dead_prev.count(id)) { ev(CMT_OPP_DEAD, "", 0); break; }
        const int hq = s.hq_damaged_turn[v.opp];
        if (cm_hq_prev >= 0 && hq > cm_hq_prev) ev(CMT_OPP_HQ_HIT, "", 0);
        // 结算等够了的时机
        for (auto it = cm_events.begin(); it != cm_events.end();) {
            if (frame < it->frame + CM_SETTLE) { ++it; continue; }
            bool fired = false;
            for (int f : cm_fire_frames) if (f >= it->frame - 2 && f <= it->frame + CM_SETTLE) fired = true;
            if (!fired)
                for (const auto& r : kCmRules) {
                    if (r.trig != it->trig || (it->cond & r.cond) != r.cond) continue;
                    CmExcl& e = cm_excl[r.id];
                    if (it->kr > e.kr) { e.kr = it->kr; e.trig = it->trig; e.card = it->card; }
                }
            it = cm_events.erase(it);
        }
        cm_mine_prev = std::move(mine);
        cm_opp_hand_prev = std::move(opp_hand);
        cm_opp_dead_prev = std::move(opp_dead);
        cm_front_prev = front_now;
        cm_hq_prev = hq;
        if (s.ui_kredits_enemy >= 0) cm_ui_prev = s.ui_kredits_enemy;
        cm_started = true;
    }
    // 反制 cm 本回合是否已排除：某次时机发生时对方剩余指挥点 ≥ max_cost（对方手里这张最高可能的花费）却没触发
    const CmExcl* cm_excluded(const std::string& cm, int max_cost) const {
        if (max_cost < 0) return nullptr;
        const std::string stem = strip_variant(cm);
        for (const auto& [id, e] : cm_excl)
            if ((id == cm || id == stem) && max_cost <= e.kr) return &e;
        return nullptr;
    }
    bool cm_fired_now(const std::string& cm) const {
        if (cm_fired.empty()) return false;
        const std::string stem = strip_variant(cm);
        for (const auto& f : cm_fired) if (f == cm || strip_variant(f) == stem) return true;
        return false;
    }

    // 对方牌库情报。复制：来源为随机复制对方卡组里指令的卡（巨人计算机洗入我方卡组 3 张；夜袭、ORP 闪电号加入手牌 1 张）
    // 的我方衍生牌（只认指令：夜袭另外上场的“第 10 突击队”不算），来源为直布罗陀巨岩的按 id 顺序每次出牌的第 1 张。
    // 从对方卡组直接抽走的牌（Bf 109 G FI）已不在对方牌库，不是情报。
    // 直布罗陀巨岩第 1 段开发时画面上的 3 个选项都来自对方卡组：动作流里有这次出牌的选项（我方动作才带子动作）时，
    // 改用全部选项，不再只认选中的那张。
    // 巨人计算机可以重复复制同一张牌，所以一次观察里卡名 X 不论有几张复制，只说明当时对方牌库里至少 1 张 X。
    // 之后扣掉：当时在库的 id 里已有玩家认出是 X 的（公开打出 / 明牌 / 置顶等，已在别处列出）就不再算——那张可能就是被复制的；
    // 当时在库、现在仍在库且卡名未知的 id 没有了也不算。同名牌跨多次观察也只算 1 张（可能是同一张牌被看到两次）
    void track_intel(const TrackerView& v) {
        static const char* const ORDER_COPIERS[] = {"card_event_colossus", "card_event_night_raid", "card_event_orp_blyskawica"};
        static const char* GIBRALTAR = "card_event_the_rock_of_gibraltar";
        auto is_src = [](const std::string& b) {
            if (b == GIBRALTAR) return true;
            for (const char* c : ORDER_COPIERS) if (b == c) return true;
            return false;
        };
        std::map<std::pair<std::string, int>, std::vector<int32_t>> by_play;   // {来源, 回合} → 复制 id（升序）
        for (const auto& [id, m] : my_src) {
            if (m.src.empty()) continue;
            const std::string b = strip_variant(m.src);
            if (is_src(b)) by_play[{b, id_gen_turn(id)}].push_back(id);
        }
        // 直布罗陀巨岩的选项：{回合, 本回合第几次出牌} → 第 1 段的选项卡名。同一张牌每次出牌有两段，按出现顺序奇偶分段
        std::map<std::pair<int, int>, std::vector<std::string>> gib_opts;
        {
            std::map<int32_t, int> stage_n;                       // 打出的牌 id → 已见几段
            std::map<int, int> nth;                               // 回合 → 本回合第几次
            for (const auto& a : v.actions) {
                if (a.side != 0) continue;
                for (const auto& sa : a.subs) {
                    if (sa.name != "ZActionSelectCardToDrawPending" && sa.name != "SelectCardToDrawPending") continue;
                    int32_t pid = -1; std::string sc;
                    for (const auto& kv : sa.values) {
                        if (kv.name == "cardBeingPlayed") pid = kv.value != -1 ? kv.value : atoi(kv.text.c_str());
                        else if (kv.name == "spawnCards") sc = kv.text;
                    }
                    auto nm = seen_names.find(pid);
                    if (pid <= 0 || nm == seen_names.end() || strip_variant(nm->second) != GIBRALTAR) continue;
                    if (stage_n[pid]++ % 2) continue;             // 第 2 段：开发的是我方卡组里的牌
                    std::vector<std::string> opts;
                    for (size_t p = 0; p <= sc.size();) {
                        size_t e = sc.find(';', p);
                        if (e == std::string::npos) e = sc.size();
                        if (e > p) opts.push_back(sc.substr(p, e - p));
                        p = e + 1;
                    }
                    if (!opts.empty()) gib_opts[{a.turn, nth[a.turn]++}] = std::move(opts);
                }
            }
        }
        for (auto& [o, ob] : intel_obs) { ob.copies.clear(); ob.seen.clear(); }
        for (auto& [play_key, ids] : by_play) {
            bool mine = false;                                    // 得是我方在这一回合打出的（对方的巨人计算机洗入的是对方卡组）
            for (const auto& p : plays)
                if (p.side == v.mine && p.turn == play_key.second && strip_variant(p.name) == play_key.first) mine = true;
            if (!mine) continue;
            std::sort(ids.begin(), ids.end());
            const CardGen* gn = gen_of(play_key.first);
            const int per = gn && gn->count > 0 ? gn->count : 1;
            for (size_t i = 0; i < ids.size(); ++i) {
                const bool gib = play_key.first == GIBRALTAR;
                if (gib && i % 2) continue;                       // 第 2 段：开发的是我方卡组里的牌
                if (gib && gib_opts.count({play_key.second, (int)(i / per)})) continue;   // 有选项：下面按选项记
                auto nm = seen_names.find(ids[i]);
                if (nm == seen_names.end() || nm->second.empty()) continue;
                if (!gib) {                                       // 只复制指令：不是指令 = 别的效果（夜袭的突击队）或归因错了
                    const CardDetail* d = detail_of(nm->second);
                    if (d && d->type[0] && strcmp(d->type, "指令")) continue;
                }
                auto ok = intel_obs.emplace(std::make_tuple(play_key.first, play_key.second, (int)(i / per)), IntelObs{});
                IntelObs& ob = ok.first->second;
                if (ok.second) { ob.src = play_key.first; ob.turn = play_key.second; ob.deck = v.opp_deck_ids_top_first; }
                ob.copies[ids[i]] = nm->second;
            }
        }
        for (auto& [k, opts] : gib_opts) {
            auto ok = intel_obs.emplace(std::make_tuple(std::string(GIBRALTAR), k.first, k.second), IntelObs{});
            IntelObs& ob = ok.first->second;
            if (ok.second) { ob.src = GIBRALTAR; ob.turn = k.first; ob.deck = v.opp_deck_ids_top_first; }
            ob.seen = opts;
        }
        // 玩家认得的对方牌：公开过的（seen_names）、明牌 / 置顶 / 曾公开（known_name）
        auto opp_name = [&](int32_t id) -> std::string {
            auto kn = known_name.find(id);
            if (kn != known_name.end()) return kn->second;
            auto sn = seen_names.find(id);
            return sn != seen_names.end() ? sn->second : std::string();
        };
        auto same = [](const std::string& a, const std::string& b) { return a == b || strip_variant(a) == strip_variant(b); };
        const std::set<int32_t> cur(v.opp_deck_ids_top_first.begin(), v.opp_deck_ids_top_first.end());
        std::map<std::string, IntelRow> best;
        for (const auto& [obs_key, ob] : intel_obs) {
            std::map<std::string, int> want;
            for (const auto& [id, nm] : ob.copies) want[nm]++;
            for (const auto& nm : ob.seen) want.emplace(nm, 0);  // 看到的选项（0 张复制）
            int unknown_left = 0;                                 // 当时在库、现在仍在库、卡名未知
            for (int32_t id : ob.deck) if (cur.count(id) && opp_name(id).empty()) ++unknown_left;
            for (const auto& [nm, c] : want) {
                int hits = 0;
                for (int32_t id : ob.deck) { const std::string on = opp_name(id); if (!on.empty() && same(on, nm)) ++hits; }
                const int n = std::min(1 - hits, unknown_left);   // 复制可能重复：c 张复制也只说明至少 1 张
                if (n <= 0) continue;
                bool exact = true;
                for (const auto& [id, cn] : ob.copies) {
                    auto ms = my_src.find(id);
                    if (cn == nm && ms != my_src.end() && !ms->second.exact) exact = false;
                }
                auto it = best.find(nm);
                const int copies = c + (it != best.end() ? it->second.copies : 0);
                if (it == best.end() || n > it->second.n || (n == it->second.n && ob.turn > it->second.turn))
                    best[nm] = {nm, ob.src, ob.turn, n, exact, copies};
                else it->second.copies = copies;
            }
        }
        intel.clear();
        for (auto& [nm, r] : best) intel.push_back(r);
        std::stable_sort(intel.begin(), intel.end(), [](const IntelRow& a, const IntelRow& b) { return a.turn > b.turn; });
    }

    // 坟场：每个稳定帧比较全部 id 的位置。进弃牌区时记下之前所在区与回合；不在任何区的 id 等几帧后记为移出对局。
    // 对方隐藏区只有 id（卡名取 known_name），我方牌库取权威 DeckCardIDs。不稳定帧不判断（动画期间卡牌对象在变）
    void track_grave(const TrackerView& v, int ev_turn) {
        const Snapshot& s = v.s;
        if (!s.stable) return;
        std::map<int32_t, GvLoc> cur;
        for (int side = 0; side < 2; ++side)
            for (int l = 0; l <= LOC_FRONT; ++l)
                for (const auto& c : s.zones[side][l]) if (!is_hq_card(c.name)) cur[c.id] = {side, l, c.name};
        auto hidden = [&](int32_t id, int side, int l, const std::string& nm) { if (!cur.count(id)) cur[id] = {side, l, nm}; };
        auto known_nm = [&](int32_t id) { auto kn = known_name.find(id); return kn != known_name.end() ? kn->second : std::string(); };
        for (int32_t id : v.opp_hand_ids) hidden(id, v.opp, LOC_HAND, known_nm(id));
        for (int32_t id : v.opp_deck_ids_top_first) hidden(id, v.opp, LOC_DECK, known_nm(id));
        for (const auto& c : (v.mine == 0 ? s.deck_ids_left : s.deck_ids_right)) hidden(c.id, v.mine, LOC_DECK, c.name);
        const bool first = gv_prev.empty();      // 接入第一帧：已在弃牌区的牌来历 / 回合未知
        for (const auto& [id, c] : cur) {
            int from = -2;                       // -2：位置没变
            auto pv = gv_prev.find(id);
            if (pv != gv_prev.end()) { if (pv->second.loc != c.loc) from = pv->second.loc; }
            else {                               // 刚消失又出现（如我方放下的反制触发后进弃牌区）：沿用消失前的区
                auto ms = gv_missing.find(id);
                auto gn = gv_gone.find(id);
                from = ms != gv_missing.end() ? ms->second.from : gn != gv_gone.end() ? gn->second.from : -1;
            }
            gv_missing.erase(id);
            gv_gone.erase(id);
            if (c.loc != LOC_GRAVE) continue;
            auto it = gv_grave.find(id);
            if (it == gv_grave.end() || from != -2)
                gv_grave[id] = {c.side, from == -2 ? -1 : from, c.name, first ? -1 : ev_turn, frame};
            else if (!c.name.empty()) it->second.name = c.name;
        }
        for (const auto& [id, p] : gv_prev)
            if (!cur.count(id) && !gv_missing.count(id) && !gv_gone.count(id)) gv_missing[id] = {p.side, p.loc, p.name, ev_turn, frame};
        for (auto it = gv_missing.begin(); it != gv_missing.end();) {
            if (frame - it->second.frame >= GV_GONE_FRAMES) { gv_gone[it->first] = it->second; it = gv_missing.erase(it); }
            else ++it;
        }
        gv_prev = std::move(cur);
    }

    // 我方实例费用的规则修正。ChangeKreditCost 改过的费用经 setAndEncryptKredit / setAndEncryptKreditBuff 加密存放
    // （密钥来自 provideKeysAndFrameCount），读到的 kredits / kreditsBuff 仍是卡面花费。
    // 先看效果改费的记录（cmod，track_costs），再看衍生来源规则（kCostSrcRules，如信使队开发的牌为 0）。
    // 返回 -1 = 没有修正，用读到的值
    int my_cost_fix(int32_t id) const {
        auto cm = cmod.find(id);
        if (cm != cmod.end()) return cm->second.cost;
        return src_cost(id);
    }
    // 对方衍生来源改费（7075 铝 / 皇国二号兵器 / 警察辅助信使队 / 异乡之翼 / 供应链 / 航母战 / 先发制人）
    int opp_src_cost(int32_t id, const std::string& name, std::string* src_out = nullptr) const {
        if (!id_generated(id)) return -1;
        auto it = gen_rec.find(id);
        if (it == gen_rec.end() || it->second.src.empty()) return -1;
        const CostSrcRule* r = cost_src_rule(it->second.src);
        if (!r) return -1;
        if (src_out) *src_out = it->second.src;
        if (r->set) return r->val;
        const CardDetail* d = detail_of(name);
        return d && d->cost >= 0 ? std::max(0, d->cost + r->val) : -1;
    }
    // 对方一张牌的当前花费（读取层未反射到 buffsFromCards 时的规则回退，以及未知手牌反制提示的区间推算）：
    // 按衍生来源规则 + 改费记录（opp_deck_mods 先、opp_hand_mods 后）从基础花费推。
    //  · sure_only = true（已知牌显示）：不确定的记录只进 maybe，不改数值；
    //  · sure_only = false, want_max = false（反制触发下限）：不确定记录只算减费；
    //  · sure_only = false, want_max = true（反制排除上限）：不确定记录只算加费。
    int opp_cost_fix(int32_t id, const std::string& name, int shown, std::vector<std::string>* by = nullptr,
                     std::vector<std::string>* maybe = nullptr, bool sure_only = true, bool want_max = false) const {
        const CardDetail* d = detail_of(name);
        std::string ssrc;
        const int sc = opp_src_cost(id, name, &ssrc);
        // 打捞（Salvage）生成的单位在创建时把花费 > 3 的牌基础花费压到 3（kredits = 3）
        const bool salvaged = sc < 0 && id_generated(id) && shown == 3 && d && d->cost > 3;
        const int base = sc >= 0 ? sc : salvaged ? 3 : (d && d->cost >= 0 ? d->cost : shown);
        if (base < 0) return -1;
        int c = base;
        if (sc >= 0 && d && d->cost >= 0 && sc != d->cost && by && !ssrc.empty())
            by->push_back(ssrc);
        bool sure = sc >= 0 || salvaged, unsure = false;
        auto apply = [&](const CostRule* r, const std::string& src, bool unknown) {
            if (!r || !cost_filter_ok(r->filter, name, c)) return;
            int nc = r->set ? r->val : c + r->val;
            if (r->val < 0 && !r->set && nc < r->floor) nc = std::min(c, r->floor);   // “花费至少为 1”
            nc = std::max(0, nc);
            if (unknown) {
                if (sure_only) {
                    if (nc != c) {
                        unsure = true;
                        if (maybe && std::find(maybe->begin(), maybe->end(), src) == maybe->end()) maybe->push_back(src);
                    }
                } else if (!want_max && nc < c) {   // 可触发下限：不确定记录只算减费
                    if (by && std::find(by->begin(), by->end(), src) == by->end()) by->push_back(src);
                    c = nc;
                } else if (want_max && nc > c) {    // 排除反制上限：不确定记录只算加费
                    if (by && std::find(by->begin(), by->end(), src) == by->end()) by->push_back(src);
                    c = nc;
                }
                return;
            }
            sure = true;
            if (nc != c && by && std::find(by->begin(), by->end(), src) == by->end()) by->push_back(src);
            c = nc;
        };
        for (const auto& m : opp_deck_mods) if (m.ids.count(id)) apply(m.rule, m.src, m.pre);
        for (const auto& m : opp_hand_mods) if (m.ids.count(id)) apply(m.rule, m.src, m.random || m.pre);
        if (!sure && !unsure && sure_only) return shown >= 0 ? shown : base;
        return c;
    }
    int src_cost(int32_t id) const {
        if (!id_generated(id)) return -1;
        auto it = my_src.find(id);
        if (it == my_src.end()) return -1;
        const CostSrcRule* r = cost_src_rule(it->second.src);
        if (!r) return -1;
        if (r->set) return r->val;
        auto nm = seen_names.find(id);
        const CardDetail* d = nm != seen_names.end() ? detail_of(nm->second) : nullptr;
        return d && d->cost >= 0 ? std::max(0, d->cost + r->val) : -1;
    }

    // 效果改费（每帧，在来源归因之后）：见 kCostRules。只记我方手牌 / 牌库里的牌；从场上 / 弃牌区回到手牌 / 牌库时清除
    struct CostMod { int cost; std::string by; int turn; std::set<std::string> all; };   // by：最近一次；all：改过它的全部来源
    std::map<int32_t, CostMod> cmod;             // 我方牌 id → 改后的花费
    struct CostPending { int32_t src_id; std::string src; int frame; int turn; };
    std::vector<CostPending> cost_pending;       // CT_CHOSEN：等战斗日志给出被选中的牌
    struct CostNote { std::string src; int turn; std::wstring what; std::wstring tail = L"不知道是哪张"; };
    std::vector<CostNote> cost_notes;            // 改了我方某张牌、但不知道是哪张（随机 / 日志没对上）
    std::set<int32_t> cost_log_done;             // 已处理的日志条目（CT_DRAWN / CT_HQ_HIT）
    std::set<int32_t> cost_dead_seen[2];
    std::set<int32_t> cost_prev_hand, cost_prev_out;   // 上一帧我方手牌 / 场上与弃牌区
    void track_costs(const TrackerView& v, const std::vector<std::pair<int, ZoneCard>>& fresh) {
        const Snapshot& s = v.s;
        const Zone& my_ids = v.mine == 0 ? s.deck_ids_left : s.deck_ids_right;
        std::map<int32_t, std::string> hand, deck;
        for (const auto& c : s.zones[v.mine][LOC_HAND]) hand[c.id] = c.name;
        for (const auto& c : (my_ids.empty() ? s.zones[v.mine][LOC_DECK] : my_ids)) deck[c.id] = c.name;
        std::set<int32_t> out;
        for (int l : {LOC_HQ, LOC_FRONT, LOC_GRAVE}) for (const auto& c : s.zones[v.mine][l]) out.insert(c.id);
        // 回到手牌 / 牌库：卡牌重置
        for (auto it = cmod.begin(); it != cmod.end();)
            it = cost_prev_out.count(it->first) && (hand.count(it->first) || deck.count(it->first)) ? cmod.erase(it) : std::next(it);
        auto printed = [&](int32_t id, const std::string& nm) {
            const int f = src_cost(id);
            if (f >= 0) return f;
            const CardDetail* d = detail_of(nm);
            return d ? d->cost : -1;
        };
        auto cur_of = [&](int32_t id, const std::string& nm) {
            auto cm = cmod.find(id);
            return cm != cmod.end() ? cm->second.cost : printed(id, nm);
        };
        auto apply_one = [&](int32_t id, const std::string& nm, const CostRule& r, const std::string& src) {
            const int cur = cur_of(id, nm);
            if (cur < 0 || !cost_filter_ok(r.filter, nm, cur)) return false;
            CostMod& m = cmod[id];
            m.cost = r.set ? r.val : std::max(r.floor, cur + r.val); m.by = src; m.turn = s.turn; m.all.insert(src);
            return true;
        };
        auto apply_scope = [&](const CostRule& r, const std::string& src) {
            if (r.scope & CS_HAND) for (const auto& [id, nm] : hand) apply_one(id, nm, r, src);
            if (r.scope & CS_DECK) for (const auto& [id, nm] : deck) apply_one(id, nm, r, src);
        };
        auto affects_me = [&](int owner, const CostRule& r) { return (owner == v.mine) != r.enemy; };
        // 日志里这张牌在条目 idx 之后上过场（攻击 / 移动 / 行动 / 受伤）：之后回到手牌 / 牌库时费用已重置
        auto on_board_after = [&](int32_t a, int32_t idx) {
            for (const auto& l : s.battle_log) {
                if (l.idx <= idx) continue;
                if ((l.type == "attack" || l.type == "move" || l.type == "operation") && l.inst == a) return true;
                if ((l.type == "attack" || l.type == "damage") && std::find(l.affected.begin(), l.affected.end(), a) != l.affected.end()) return true;
            }
            return false;
        };
        if (frame > 1) {
            for (const auto& [side, c] : fresh)
                for (const CostRule* r : cost_rules_of(c.name)) {
                    if (!affects_me(side, *r)) continue;
                    if (r->trig == CT_PLAY) apply_scope(*r, c.name);
                    else if (r->trig == CT_CHOSEN) cost_pending.push_back({c.id, c.name, frame, s.turn});
                    else if (r->trig == CT_RANDOM && (r->scope & CS_DECK)) cost_notes.push_back({c.name, s.turn, r->what});   // 只改手牌的：游戏里手牌显示的就是改后花费
                }
            for (int k = 0; k < 2; ++k)
                for (int32_t id : s.destroyed[k]) {
                    if (!cost_dead_seen[k].insert(id).second) continue;
                    auto nm = seen_names.find(id);
                    if (nm == seen_names.end()) continue;
                    for (const CostRule* r : cost_rules_of(nm->second))
                        if (r->trig == CT_DEATH && affects_me(k, *r)) apply_scope(*r, nm->second);
                }
            // 在场光环：符合条件的牌加入手牌（每张光环牌各算一次）
            int aura = 0;
            const CostRule* aura_r = nullptr;
            for (int l : {LOC_HQ, LOC_FRONT})
                for (const auto& c : s.zones[v.mine][l])
                    for (const CostRule* r : cost_rules_of(c.name)) if (r->trig == CT_AURA_HAND) { ++aura; aura_r = r; }
            if (aura_r)
                for (const auto& [id, nm] : hand)
                    if (!cost_prev_hand.count(id))
                        for (int k = 0; k < aura; ++k) apply_one(id, nm, *aura_r, aura_r->id);
        } else {
            for (int k = 0; k < 2; ++k) cost_dead_seen[k].insert(s.destroyed[k].begin(), s.destroyed[k].end());
            // 接入前的改费（读不到改后的花费，只能按规则还原）：
            //  · 指定了牌的按日志回放——选中 1 张（choosecard）在这里按条目顺序补上，抽出的牌（drawcard）留给下面的通用处理；
            //  · 打出 / 亡计作用于整片牌的：开局套牌（id < 1000）现在还在手牌 / 牌库的，当时一定也在手牌或牌库里，
            //    所以“手牌和卡组”都改的精确；只改卡组的，还在牌库的精确（手里的不知道是改之前还是之后抽的）；
            //    只改手牌的不补。局内生成的牌：来源本身也是生成的（如标准弹药只能由苏联军事研发开发得到），
            //    id 比它小的生成牌在它生成之前就有，同样精确；牌库里其余的（可能是之后才生成的）只提示。打中总部（兰开斯特）不补。
            //    我方手牌只影响对局记录的出牌费用（游戏里手牌显示的就是改后花费），所以提示只针对牌库
            // 离开过手牌 / 牌库又回来的牌会重置：日志里这张牌在条目之后上过场（攻击 / 移动 / 行动 / 受伤）的不补
            auto replay_scope = [&](const CostRule& r, const std::string& src, int32_t src_id) {
                const bool both = (r.scope & CS_HAND) && (r.scope & CS_DECK);
                bool unsure = false;                     // 牌库里有说不准的牌
                auto one = [&](int32_t id, const std::string& nm, bool exact, bool in_deck) {
                    const int cur = cur_of(id, nm);
                    if (cur < 0 || !cost_filter_ok(r.filter, nm, cur)) return;
                    const bool born_before = !id_generated(id) || (id_generated(src_id) && id < src_id);   // 来源打出时已经存在
                    if (!exact || !born_before || on_board_after(id, 0)) { unsure |= in_deck; return; }
                    if (apply_one(id, nm, r, src)) cmod[id].turn = -1;
                };
                for (const auto& [id, nm] : hand) one(id, nm, both, false);      // 只改卡组的：手里的可能是之后抽的
                if (r.scope & CS_DECK) for (const auto& [id, nm] : deck) one(id, nm, true, true);
                if (unsure) cost_notes.push_back({src, -1, r.what, L"打开记牌器前打出，牌库里局内生成的牌不知道受没受影响"});
            };
            for (int side = 0; side < 2; ++side)
                for (int l : {LOC_HQ, LOC_FRONT, LOC_GRAVE})
                    for (const auto& c : s.zones[side][l])
                        for (const CostRule* r : cost_rules_of(c.name))
                            if (affects_me(side, *r) && r->trig == CT_PLAY) replay_scope(*r, c.name, c.id);
            for (int k = 0; k < 2; ++k)
                for (int32_t id : s.destroyed[k]) {
                    auto nm = seen_names.find(id);
                    if (nm == seen_names.end()) continue;
                    for (const CostRule* r : cost_rules_of(nm->second))
                        if (r->trig == CT_DEATH && affects_me(k, *r)) replay_scope(*r, nm->second, id);
                }
            for (const auto& e : s.battle_log) {
                if (e.type == "drawcard") continue;
                cost_log_done.insert(e.idx);
                if (e.type != "choosecard") continue;
                auto nm = seen_names.find(e.inst);
                if (nm == seen_names.end()) continue;
                const int owner = e.owner == 1 ? v.mine : e.owner == 0 ? v.opp : -1;
                for (const CostRule* r : cost_rules_of(nm->second)) {
                    if (r->trig != CT_CHOSEN || owner < 0 || !affects_me(owner, *r)) continue;
                    for (int32_t a : e.affected) {
                        if (on_board_after(a, e.idx)) continue;   // 之后上过场：回到手牌 / 牌库时已重置
                        auto h = hand.find(a);
                        if (h != hand.end() && (r->scope & CS_HAND)) { if (apply_one(a, h->second, *r, nm->second)) cmod[a].turn = -1; continue; }
                        auto d = deck.find(a);
                        if (d != deck.end() && (r->scope & CS_DECK)) { if (apply_one(a, d->second, *r, nm->second)) cmod[a].turn = -1; }
                    }
                }
            }
        }
        // 战斗日志：亡计抽出的牌 / 打中我方总部
        std::set<int32_t> my_hq;
        for (const auto& c : s.zones[v.mine][LOC_HQ]) if (is_hq_card(c.name)) my_hq.insert(c.id);
        for (const auto& e : s.battle_log) {
            if (cost_log_done.count(e.idx)) continue;
            auto nm = seen_names.find(e.inst);
            if (nm == seen_names.end()) continue;
            const int owner = e.owner == 1 ? v.mine : e.owner == 0 ? v.opp : -1;
            for (const CostRule* r : cost_rules_of(nm->second)) {
                if (owner < 0 || !affects_me(owner, *r)) continue;
                if (r->trig == CT_DRAWN && e.type == "drawcard") {
                    for (int32_t a : e.affected) {
                        auto h = hand.find(a);
                        if (h == hand.end()) continue;
                        if (e.turn < 0 && on_board_after(a, e.idx)) continue;   // 接入前的条目：之后上过场（又回到手牌）的已重置
                        if (apply_one(a, h->second, *r, nm->second) && e.turn < 0) cmod[a].turn = -1;
                    }
                    cost_log_done.insert(e.idx);
                } else if (r->trig == CT_HQ_HIT && (e.type == "attack" || e.type == "damage")) {
                    for (int32_t a : e.affected) if (my_hq.count(a)) { apply_scope(*r, nm->second); break; }
                    cost_log_done.insert(e.idx);
                }
            }
        }
        // 选中 1 张：日志里该牌的 choosecard 条目；约 3 秒对不上就只提示
        for (auto it = cost_pending.begin(); it != cost_pending.end();) {
            bool done = false;
            for (const auto& e : s.battle_log) {
                if (e.inst != it->src_id || e.type != "choosecard") continue;
                for (const CostRule* r : cost_rules_of(it->src)) {
                    if (r->trig != CT_CHOSEN) continue;
                    for (int32_t a : e.affected) {
                        auto h = hand.find(a);
                        if (h != hand.end() && (r->scope & CS_HAND)) { apply_one(a, h->second, *r, it->src); done = true; continue; }
                        auto d = deck.find(a);
                        if (d != deck.end() && (r->scope & CS_DECK)) { apply_one(a, d->second, *r, it->src); done = true; }
                    }
                }
            }
            if (done) it = cost_pending.erase(it);
            else if (frame - it->frame > 12) {
                for (const CostRule* r : cost_rules_of(it->src))
                    if (r->trig == CT_CHOSEN && (r->scope & CS_DECK)) cost_notes.push_back({it->src, it->turn, r->what});
                it = cost_pending.erase(it);
            } else ++it;
        }
        cost_prev_hand.clear();
        for (const auto& [id, nm] : hand) cost_prev_hand.insert(id);
        cost_prev_out = std::move(out);
    }

    // 对方手牌受到的改费（kCostRules 里作用于对方手牌的：我方主动声呐 / 兰开斯特 / 雷暴 / 鹰号，对方自己的空中侦察 /
    // 丰桥联队 / 你的勇气 / 标准弹药……）。对方手牌只有 id：记下效果发生时在手里的 id，离开手牌就去掉，
    // 显示“手牌中有 X 张牌受到 A 影响”。卡面有筛选条件的（只改指令 / 单位……）看不到是哪些，记“最多”；
    // 选中 1 张 / 亡计抽出取战斗日志列出的牌；随机 1 张只知道是当时手里的某张。接入前打出的不知道当时手里有谁，记“最多”
    // rule：改费规则（反制提示按它算对方手牌里反制的最低花费）；pre：接入前发生的，不确定当时哪些牌在手里
    struct OppHandMod { std::string src; int turn; std::wstring what; std::set<int32_t> ids; bool upto; bool random;
                        const CostRule* rule = nullptr; bool pre = false; };
    std::vector<OppHandMod> opp_hand_mods;
    // 对方卡组受到的改费（国民服役：卡组中的英国指令和反制 -1；前线与家乡……）：记下效果发生时在对方卡组里的 id，
    // 之后抽到手里仍带着改动；打出 / 离开手牌和卡组就去掉。只给反制提示用（对方手牌提示不列卡组）
    struct OppDeckMod { std::string src; const CostRule* rule; std::set<int32_t> ids; bool pre; };
    std::vector<OppDeckMod> opp_deck_mods;
    std::set<int32_t> ohm_log_done;
    std::set<int32_t> ohm_dead_seen[2];
    std::set<int32_t> ohm_prev_hand;
    void track_opp_hand_costs(const TrackerView& v, const std::vector<std::pair<int, ZoneCard>>& fresh) {
        const Snapshot& s = v.s;
        std::set<int32_t> hand(v.opp_hand_ids.begin(), v.opp_hand_ids.end());
        const bool pre = frame <= 1;
        // 作用于对方手牌：卡牌归属方是对方且改的是友方牌，或归属方是我方且改的是对手的牌
        auto hits = [&](int owner, const CostRule& r) { return owner >= 0 && (owner == v.opp) != r.enemy && (r.scope & CS_HAND); };
        auto hits_any = [&](int owner, const CostRule& r) { return owner >= 0 && (owner == v.opp) != r.enemy; };
        auto add = [&](const std::string& src, const CostRule& r, std::set<int32_t> ids, bool upto) {
            if (ids.empty()) return;
            opp_hand_mods.push_back({src, pre ? -1 : s.turn, r.what, std::move(ids), upto || r.filter != CF_ANY, r.trig == CT_RANDOM,
                                     &r, upto});
        };
        // 作用于对方卡组：接入前打出的不知道当时谁在卡组，现在手牌和卡组里的都可能受影响
        std::set<int32_t> deck(v.opp_deck_ids_top_first.begin(), v.opp_deck_ids_top_first.end());
        auto add_deck = [&](const std::string& src, const CostRule& r) {
            if (!(r.scope & CS_DECK)) return;
            std::set<int32_t> ids = deck;
            if (pre) ids.insert(hand.begin(), hand.end());
            if (!ids.empty()) opp_deck_mods.push_back({src, &r, std::move(ids), pre});
        };
        auto in_hand = [&](const std::vector<int32_t>& a) { std::set<int32_t> o; for (int32_t x : a) if (hand.count(x)) o.insert(x); return o; };
        auto in_deck = [&](const std::vector<int32_t>& a) { std::set<int32_t> o; for (int32_t x : a) if (deck.count(x)) o.insert(x); return o; };
        // 打出 / 触发：本帧首次公开（接入那一帧：已在场 / 弃牌区的，当时手里有谁不知道）
        auto on_play = [&](int side, const std::string& nm) {
            for (const CostRule* r : cost_rules_of(nm)) {
                if ((r->trig == CT_PLAY || r->trig == CT_RANDOM) && hits(side, *r)) {
                    // ORP 鹰号只从对方当前手牌明牌里选 1 张：无明牌不生效；仅 1 张明牌时确定命中该张
                    if (!pre && strip_variant(nm) == "card_event_orp_orzel") {
                        std::set<int32_t> rev_ids;
                        for (const auto& kc : v.opp_hand_revealed) if (hand.count(kc.id)) rev_ids.insert(kc.id);
                        if (rev_ids.size() == 1)
                            opp_hand_mods.push_back({nm, s.turn, r->what, std::move(rev_ids), false, false, r, false});
                        else if (rev_ids.size() > 1)
                            add(nm, *r, std::move(rev_ids), false);
                    } else {
                        add(nm, *r, hand, pre);
                    }
                }
                if (r->trig == CT_PLAY && hits_any(side, *r)) add_deck(nm, *r);
            }
        };
        if (pre) {
            for (int side = 0; side < 2; ++side)
                for (int l : {LOC_HQ, LOC_FRONT, LOC_GRAVE}) for (const auto& c : s.zones[side][l]) on_play(side, c.name);
        } else {
            for (const auto& [side, c] : fresh) on_play(side, c.name);
            // 对方在场光环（第 27 燧发枪兵团）：新进入对方手牌的牌可能满足条件（按“最多”计入）
            std::set<int32_t> new_hand;
            for (int32_t id : hand) if (!ohm_prev_hand.count(id)) new_hand.insert(id);
            if (!new_hand.empty())
                for (int l : {LOC_HQ, LOC_FRONT})
                    for (const auto& c : s.zones[v.opp][l])
                        for (const CostRule* r : cost_rules_of(c.name))
                            if (r->trig == CT_AURA_HAND && hits(v.opp, *r)) add(c.name, *r, new_hand, false);
        }
        for (int k = 0; k < 2; ++k)
            for (int32_t id : s.destroyed[k]) {
                if (!ohm_dead_seen[k].insert(id).second) continue;
                auto nm = seen_names.find(id);
                if (nm == seen_names.end()) continue;
                for (const CostRule* r : cost_rules_of(nm->second)) {
                    if (r->trig == CT_DEATH && hits(k, *r)) add(nm->second, *r, hand, pre);
                    if (r->trig == CT_DEATH && hits_any(k, *r)) add_deck(nm->second, *r);
                }
            }
        // 战斗日志：选中 1 张（choosecard：戈登高地人团选完会移到牌库顶，扩大优势从牌库选抽到手牌）/ 亡计抽出（drawcard）/ 打中对方总部
        std::set<int32_t> opp_hq;
        for (const auto& c : s.zones[v.opp][LOC_HQ]) if (is_hq_card(c.name)) opp_hq.insert(c.id);
        for (const auto& e : s.battle_log) {
            if (ohm_log_done.count(e.idx)) continue;
            auto nm = seen_names.find(e.inst);
            if (nm == seen_names.end()) continue;
            const int owner = e.owner == 1 ? v.mine : e.owner == 0 ? v.opp : -1;
            for (const CostRule* r : cost_rules_of(nm->second)) {
                if (!hits_any(owner, *r)) continue;
                if ((r->trig == CT_CHOSEN && e.type == "choosecard") || (r->trig == CT_DRAWN && e.type == "drawcard")) {
                    if (e.affected.empty()) continue;            // 结果可能晚几帧写入
                    const bool ep = e.turn < 0;
                    auto hs = in_hand(e.affected), ds = in_deck(e.affected);
                    if ((r->scope & CS_HAND) && !hs.empty())
                        opp_hand_mods.push_back({nm->second, ep ? -1 : s.turn, r->what, std::move(hs), ep, false, r, ep});
                    if ((r->scope & CS_DECK) && !ds.empty())
                        opp_deck_mods.push_back({nm->second, r, std::move(ds), ep});
                    ohm_log_done.insert(e.idx);
                } else if (r->trig == CT_HQ_HIT && hits(owner, *r) && (e.type == "attack" || e.type == "damage")) {
                    for (int32_t a : e.affected) if (opp_hq.count(a)) { add(nm->second, *r, hand, e.turn < 0); break; }
                    ohm_log_done.insert(e.idx);
                }
            }
        }
        ohm_prev_hand = hand;
        // 离开手牌的牌：打出 / 弃掉后再回来已重置。例外：选中后直接放回卡组的（戈登高地人团），战斗日志可能早于
        // 牌的移动被读到（当时还在手牌里、记成了手牌改费），移进卡组时转成卡组改费，改动保留
        std::vector<OppDeckMod> moved;
        for (auto& m : opp_hand_mods)
            for (auto it = m.ids.begin(); it != m.ids.end();) {
                if (hand.count(*it)) { ++it; continue; }
                if (m.rule && m.rule->trig == CT_CHOSEN && (m.rule->scope & CS_DECK) && deck.count(*it)) {
                    auto mv = std::find_if(moved.begin(), moved.end(), [&](const OppDeckMod& x) { return x.rule == m.rule && x.src == m.src; });
                    if (mv == moved.end()) moved.push_back({m.src, m.rule, {*it}, m.pre});
                    else mv->ids.insert(*it);
                }
                it = m.ids.erase(it);
            }
        for (auto& x : moved) opp_deck_mods.push_back(std::move(x));
        opp_hand_mods.erase(std::remove_if(opp_hand_mods.begin(), opp_hand_mods.end(),
                                           [](const OppHandMod& m) { return m.ids.empty(); }), opp_hand_mods.end());
        for (auto& m : opp_deck_mods)
            for (auto it = m.ids.begin(); it != m.ids.end();) it = hand.count(*it) || deck.count(*it) ? std::next(it) : m.ids.erase(it);
        opp_deck_mods.erase(std::remove_if(opp_deck_mods.begin(), opp_deck_mods.end(),
                                           [](const OppDeckMod& m) { return m.ids.empty(); }), opp_deck_mods.end());
    }

    // 豹式防磁的行动次数：支援阵线 → 前线 记一次移动；attackCountThisTurn 增加记攻击（回合开始清零后从 0 数起）
    void track_ops(const TrackerView& v) {
        const Snapshot& s = v.s;
        auto is_zimm = [](const std::string& n) { return !n.empty() && strip_variant(n) == "card_unit_panther_a_zimm"; };
        for (int z : {LOC_HAND, LOC_DECK})                      // 回到手牌 / 牌库：OnCardReset 清零
            for (const auto& c : s.zones[v.mine][z])
                if (ops_prev.erase(c.id) | ops.erase(c.id)) ops_unsure.erase(c.id);
        for (int z : {LOC_HQ, LOC_FRONT})
            for (const auto& c : s.zones[v.mine][z]) {
                if (!is_zimm(c.name)) continue;
                if (c.op_count >= 0) {                           // 游戏自己存的次数（customJson.operationCount）：精确，中途接入也对
                    ops[c.id] = c.op_count;
                    ops_unsure.erase(c.id);
                    ops_prev[c.id] = {z, c.attack_count};
                    continue;
                }
                auto it = ops_prev.find(c.id);
                if (it == ops_prev.end()) {
                    ops[c.id] = 0;
                    if (frame <= 1) ops_unsure.insert(c.id);    // 中途接入：之前的行动看不到
                    ops_prev[c.id] = {z, c.attack_count};
                    continue;
                }
                OpPrev& pv = it->second;
                if (pv.zone == LOC_HQ && z == LOC_FRONT) ops[c.id]++;
                if (c.attack_count < 0) ops_unsure.insert(c.id);
                else if (c.attack_count != pv.atk) ops[c.id] += c.attack_count < std::max(0, pv.atk) ? c.attack_count
                                                                                                   : c.attack_count - std::max(0, pv.atk);
                pv = {z, c.attack_count};
            }
    }


    // 每帧：先处理离场重置，再登记本帧打出的授予亡计的牌、解析指定目标，最后记新被消灭的单位
    void track_deaths(const TrackerView& v, const std::vector<std::pair<int, ZoneCard>>& fresh) {
        const Snapshot& s = v.s;
        if (frame == 1) attach_turn = s.turn;
        const Zone& my_ids = v.mine == 0 ? s.deck_ids_left : s.deck_ids_right;
        std::set<int32_t> board, hidden;
        for (int side = 0; side < 2; ++side)
            for (int loc : {LOC_HQ, LOC_FRONT}) for (const auto& c : s.zones[side][loc]) board.insert(c.id);
        for (int l : {LOC_HAND, LOC_DECK}) for (const auto& c : s.zones[v.mine][l]) hidden.insert(c.id);
        for (const auto& c : my_ids) hidden.insert(c.id);
        hidden.insert(v.opp_hand_ids.begin(), v.opp_hand_ids.end());
        hidden.insert(v.opp_deck_ids_top_first.begin(), v.opp_deck_ids_top_first.end());
        // 从场上回到手牌 / 牌库：卡牌重置，获得的亡计、失去亡计都不再算
        auto reset_now = [&](int32_t id) { return dr_board_prev.count(id) && hidden.count(id) && !board.count(id); };
        for (auto it = dr_grants.begin(); it != dr_grants.end();) it = reset_now(it->first) ? dr_grants.erase(it) : std::next(it);
        for (auto it = dr_stripped.begin(); it != dr_stripped.end();) it = reset_now(*it) ? dr_stripped.erase(it) : std::next(it);
        dr_board_prev = board;

        for (const auto& [side, c] : fresh) {
            const DrGrantCard* gc = dr_grant_card(c.name);
            if (!gc) continue;
            const DrGrant gr{c.name, s.turn, gc->kind == DRG_TWICE, gc->nation};
            std::vector<int32_t> ids;
            auto add = [&](const Zone& z) { for (const auto& u : z) if (u.id != c.id && !is_hq_card(u.name)) ids.push_back(u.id); };
            const bool mine = side == v.mine;
            switch (gc->kind) {
            case DRG_BOARD: case DRG_TWICE:
                add(s.zones[side][LOC_HQ]); add(s.zones[side][LOC_FRONT]);
                break;
            case DRG_SIDE_ALL:
                add(s.zones[side][LOC_HQ]); add(s.zones[side][LOC_FRONT]);
                if (mine) add(s.zones[side][LOC_HAND]);
                else ids.insert(ids.end(), v.opp_hand_ids.begin(), v.opp_hand_ids.end());
                // fallthrough：卡组
            case DRG_DECK:
                if (mine) add(my_ids.empty() ? s.zones[side][LOC_DECK] : my_ids);
                else ids.insert(ids.end(), v.opp_deck_ids_top_first.begin(), v.opp_deck_ids_top_first.end());
                break;
            case DRG_TARGET: case DRG_STRIP:
                dr_pending.push_back({c.id, c.name, side, s.turn, frame});
                break;
            case DRG_GEN_ZERO:
                dr_gen_zero.push_back({c.name, side, s.turn});
                break;
            }
            for (int32_t id : ids) dr_grants[id].push_back(gr);
        }
        // 指定目标：打出的牌进入公开区后读它的 CurrentTarget；约 3 秒没读到就记为“目标未识别”
        auto owner_of = [&](int32_t id) {
            for (int side = 0; side < 2; ++side)
                for (int loc : {LOC_HQ, LOC_FRONT, LOC_GRAVE}) for (const auto& c : s.zones[side][loc]) if (c.id == id) return side;
            return -1;
        };
        // 战斗日志：授予亡计的牌都用 CustomAbilityAdd 给目标加能力，记成一条 customability（发起者 = 授予的牌，
        // 受影响的牌 = 获得能力的单位）。比 CurrentTarget 可靠（对方出牌没有 CurrentTarget）
        auto log_targets = [&](int32_t src_id) {
            std::vector<int32_t> out;
            for (const auto& e : s.battle_log)
                if (e.type == "customability" && e.inst == src_id)
                    for (int32_t a : e.affected) if (a != src_id) out.push_back(a);
            return out;
        };
        // 接入前就打出的授予（日志整局累计）：接入那一帧按日志补上。之后又回到手牌 / 牌库的单位无从得知，可能偏多
        if (frame == 1)
            for (const auto& e : s.battle_log) {
                if (e.type != "customability" || e.turn >= 0) continue;
                auto nm = v.visible_names.find(e.inst);
                const DrGrantCard* gc = nm != v.visible_names.end() ? dr_grant_card(nm->second) : nullptr;
                if (!gc || gc->kind == DRG_STRIP || gc->kind == DRG_GEN_ZERO) continue;
                for (int32_t a : e.affected)
                    if (a != e.inst) dr_grants[a].push_back({nm->second, -1, gc->kind == DRG_TWICE, gc->nation});
            }
        for (auto it = dr_pending.begin(); it != dr_pending.end();) {
            int32_t tgt = -1;
            for (int loc : {LOC_GRAVE, LOC_HQ, LOC_FRONT})
                for (const auto& c : s.zones[it->side][loc]) if (c.id == it->src_id && c.target > 0) tgt = c.target;
            const DrGrantCard* gc = dr_grant_card(it->src);
            const std::vector<int32_t> lt = gc && gc->kind != DRG_STRIP ? log_targets(it->src_id) : std::vector<int32_t>{};
            if (gc && gc->kind == DRG_STRIP && tgt <= 0)                  // 战争财：TriggerDestruction 记成 target 条目
                for (const auto& e : s.battle_log)
                    if (e.type == "target" && e.inst == it->src_id && !e.affected.empty()) tgt = e.affected[0];
            if (!lt.empty()) {
                const DrGrant gr{it->src, it->turn, false, gc->nation};
                for (int32_t t : lt) {
                    dr_grants[t].push_back(gr);
                    for (auto& du : dead) if (du.id == t && du.turn >= it->turn) du.grants.push_back(gr);
                }
                it = dr_pending.erase(it);
            } else if (tgt > 0 && gc) {
                if (gc->kind == DRG_STRIP) {
                    int o = owner_of(tgt);
                    if (o >= 0 && o != it->side) { dr_stripped.insert(tgt); dr_grants.erase(tgt); }
                } else {
                    const DrGrant gr{it->src, it->turn, false, gc->nation};
                    dr_grants[tgt].push_back(gr);
                    for (auto& du : dead) if (du.id == tgt && du.turn >= it->turn) du.grants.push_back(gr);   // 目标读到之前已被消灭
                }
                it = dr_pending.erase(it);
            } else if (frame - it->frame > 12) {
                if (gc && gc->kind != DRG_STRIP) dr_unresolved.push_back({it->src, it->side, it->turn});
                it = dr_pending.erase(it);
            } else ++it;
        }
        // 新被消灭的单位：记下消灭回合与当时身上的亡计
        for (int k = 0; k < 2; ++k)
            for (int32_t id : s.destroyed[k]) {
                if (!dead_ids[k].insert(id).second) continue;
                DeadUnit du{id, k, "", frame <= 1 ? -1 : s.turn};
                auto g = dr_grants.find(id);
                if (g != dr_grants.end()) du.grants = g->second;
                du.stripped = dr_stripped.count(id) > 0;
                dead.push_back(std::move(du));
            }
        for (auto& du : dead)
            if (du.name.empty()) { auto nm = seen_names.find(du.id); if (nm != seen_names.end()) du.name = nm->second; }
    }

    // 来源归因（无生成者字段时）：
    //  1. 生成帧前后窗口内 spawnCardChosen 变化的对方公开卡（游戏记录的开发 / 选择时机，exact = true）
    //  2. 窗口内首次公开的来源卡（优先去向一致的），其次场上的来源卡（触发型效果）
    std::string attribute(const GenHint& h, const TrackerView& v, bool& exact, int& ev) const {
        const int BEFORE = 20, AFTER = 8;      // 帧（250ms）：指令先结算后进弃牌区，也可能晚几帧才读到
        exact = false; ev = -1;
        {
            std::string best;
            int best_d = INT_MAX;
            bool best_match = false;
            for (size_t i = 0; i < spawn_events.size(); ++i) {
                const SpawnEvent& e = spawn_events[i];
                int fr = e.frame; int32_t sid = e.src;
                if (e.used || fr < h.frame - BEFORE || fr > h.frame + AFTER) continue;
                auto nm = seen_names.find(sid);
                if (nm == seen_names.end()) continue;
                const CardGen* gn = gen_of(nm->second);
                bool match = !gn || (gn->deck != 0) == (h.where == LOC_DECK);
                int d = std::abs(fr - h.frame);
                if ((match && !best_match) || (match == best_match && d < best_d)) {
                    best = nm->second; best_d = d; best_match = match; ev = (int)i;
                }
            }
            if (!best.empty()) { exact = true; return best; }
        }
        // 生成回合由 id 精确给出：来源只可能是同一回合里行动的牌
        int ct = id_gen_turn(h.id);
        std::string any;
        for (auto it = recent_pub.rbegin(); it != recent_pub.rend(); ++it) {
            if (it->frame < h.frame - BEFORE) break;
            if (it->frame > h.frame + AFTER) continue;
            if (ct >= 0 && it->turn != ct) continue;
            const CardGen* gn = gen_of(it->name);
            if (!gn) continue;
            if ((gn->deck != 0) == (h.where == LOC_DECK)) return it->name;
            if (any.empty()) any = it->name;
        }
        // 我方打出、生成进对方手牌 / 卡组的牌（解放把“抵抗”洗入敌方卡组）
        for (auto it = plays.rbegin(); it != plays.rend(); ++it) {
            if (it->frame < h.frame - BEFORE) break;
            if (it->side != v.mine || it->frame > h.frame + AFTER || (ct >= 0 && it->turn != ct)) continue;
            const CardGen* gn = gen_enemy_of(it->name);
            if (gn && (gn->deck != 0) == (h.where == LOC_DECK)) return it->name;
        }
        if (!any.empty()) return any;
        if (ct >= 0 && ct != v.s.turn) return "";   // 接入前的回合生成的：无从推测
        for (int loc : {LOC_FRONT, LOC_HQ})
            for (const auto& c : v.s.zones[v.opp][loc]) {
                const CardGen* gn = gen_of(c.name);
                if (gn && (gn->deck != 0) == (h.where == LOC_DECK)) return c.name;
            }
        return "";
    }

    // 天气牌的预报来源：天气牌在预报的“下个回合开始时”才入手，时间窗口归因够不着。
    // id 的生成回合 = 预报那一回合：先找那一回合公开的预报牌（最近的优先），
    // 再找场上的触发型预报单位（移至前线 / 攻击总部时预报，出牌回合早于预报回合）
    std::string forecast_source(int32_t id, const TrackerView& v) const {
        auto is_fc = [](const std::string& n) { const CardGen* gn = gen_of(n); return gn && gn->kind == GEN_FORECAST; };
        int ct = id_gen_turn(id);
        for (auto it = opp_copies.rbegin(); it != opp_copies.rend(); ++it)
            if (ct >= 0 && it->first_turn == ct && is_fc(it->name)) return it->name;
        for (int loc : {LOC_FRONT, LOC_HQ})
            for (const auto& c : v.s.zones[v.opp][loc])
                if (is_fc(c.name)) return c.name;
        return "";
    }

    // 本回合出牌顺序 × id 序号对齐：id = 回合 × 1000 + 本回合第几张生成（双方共用计数）。
    // 把回合 T 里的衍生 id 按序号排好，依次分给回合 T 里按顺序打出的来源卡（每张来源卡按卡面占 count 个序号）。
    // 可见的衍生牌（公开 / 我方 / 已知卡名）是锚点：它只能来自候选里有它的来源卡，用来纠正对不齐的地方
    // （漏记的触发效果、条件性的生成张数）。隐藏的衍生牌按当前对齐位置分配。
    // 转换配对（每帧，在出牌记录之后、出牌顺序对齐之前）。只看 TrackerView 里的 id 与可见卡名。
    // 原卡离开（进弃牌区或消失）与新 id 出现在 ±W 帧内、同一方，且有执行转换的卡：
    //  · 刚打出 / 刚触发（首次公开，含反制）的转换牌，落点（手牌 / 卡组 / 战场）与新牌一致；
    //  · 原卡自己就是转换牌（回合结束自我转换的蚊式、第 123 步兵团等）；
    //  · 场上的触发型转换牌（四号坦克歼击车：转换敌方手牌）：只认转换另一方、且不在原卡一方回合里的
    //    （原卡一方自己回合里离开手牌多半是正常出牌）。
    // 新牌卡名可见时，卡面指定了结果的转换牌必须能转换成它。
    void track_converts(const TrackerView& v) {
        const Snapshot& s = v.s;
        const int W = 8, BEFORE = 12;
        std::map<int32_t, std::pair<int, int>> cur;
        std::map<int32_t, std::string> cur_name;
        for (int side = 0; side < 2; ++side)
            for (int l = 0; l <= LOC_FRONT; ++l)
                for (const auto& c : s.zones[side][l]) {
                    cur[c.id] = {side, l};
                    if (!c.name.empty()) cur_name[c.id] = c.name;
                }
        for (const auto& c : (v.mine == 0 ? s.deck_ids_left : s.deck_ids_right)) {
            cur[c.id] = {v.mine, LOC_DECK};
            if (!c.name.empty()) cur_name[c.id] = c.name;
        }
        for (int32_t id : v.opp_hand_ids) cur.emplace(id, std::make_pair(v.opp, (int)LOC_HAND));
        for (int32_t id : v.opp_deck_ids_top_first) cur.emplace(id, std::make_pair(v.opp, (int)LOC_DECK));
        if (frame > 1 && !loc_prev.empty()) {
            for (const auto& [id, pl] : loc_prev) {
                if (pl.second == LOC_GRAVE || is_hq_card(cur_name.count(id) ? cur_name[id] : "")) continue;
                auto it = cur.find(id);
                if (it == cur.end() || it->second.second == LOC_GRAVE)
                    conv_leave.push_back({frame, id, pl.first, pl.second, false});
            }
            for (const auto& [id, pl] : cur)
                if (!ever_seen.count(id) && id_generated(id) && pl.second != LOC_GRAVE) {
                    auto nm = cur_name.find(id);
                    conv_born.push_back({frame, id, pl.first, pl.second, nm != cur_name.end() ? nm->second : "", false});
                }
        }
        for (const auto& [id, pl] : cur) ever_seen.insert(id);
        // 接入前的转换（日志整局累计，逐帧比对看不到）：ConvertCard 记成 multipletargets，发起者是执行转换的卡。
        // 受影响的牌里接入时还在的局内生成牌、卡名与转换结果相符（结果不定或卡名不可见也认）→ 来源是它；
        // 不在任何区的那张当作原卡（自我转换的原卡是发起者自己）。压制 / 回收的发起者不是转换牌，不会误认
        for (const auto& e : s.battle_log) {
            if (e.turn >= 0 || e.type != "multipletargets" || !conv_log_done.insert(e.idx).second) continue;
            std::string src;
            if (auto a = seen_names.find(e.inst); a != seen_names.end()) src = a->second;
            else if (auto b = v.visible_names.find(e.inst); b != v.visible_names.end()) src = b->second;
            const CardConv* cv = conv_of(src);
            if (!cv) continue;
            const auto into = conv_into(cv);
            int32_t from = cv->self ? e.inst : -1;
            if (from < 0)
                for (int32_t a : e.affected) if (a != e.inst && !cur.count(a)) { from = a; break; }
            for (int32_t a : e.affected) {
                if (a == e.inst || !id_generated(a) || !cur.count(a) || conv.count(a)) continue;
                auto nm = cur_name.find(a);
                bool ok = into.empty() || nm == cur_name.end();
                for (const auto& n : into) if (!ok && strip_variant(n) == strip_variant(nm->second)) ok = true;
                if (!ok) continue;
                conv[a] = {src, from};
                if (from >= 0) converted_from.insert(from);
            }
        }
        loc_prev = std::move(cur);

        const int active = s.local_turn >= 0 ? (s.local_turn ? v.mine : v.opp) : -1;
        auto zone_ok = [](const CardConv* cv, int loc) {
            return cv->zone == CONV_HAND ? loc == LOC_HAND : cv->zone == CONV_DECK ? loc == LOC_DECK
                 : (loc == LOC_HQ || loc == LOC_FRONT);
        };
        auto name_of = [&](int32_t id) {
            auto a = seen_names.find(id);
            if (a != seen_names.end()) return a->second;
            auto b = known_name.find(id);
            return b != known_name.end() ? b->second : std::string();
        };
        // 0 = 不可能，1 = 结果取决于对局，2 = 卡面指定且与可见卡名一致 / 新牌不可见
        auto fit = [&](const CardConv* cv, const ConvBorn& b) {
            if (!cv || !zone_ok(cv, b.loc)) return 0;
            auto into = conv_into(cv);
            if (into.empty()) return 1;
            if (b.name.empty()) return 2;
            for (const auto& n : into) if (n == b.name || strip_variant(n) == strip_variant(b.name)) return 2;
            return 0;
        };
        for (auto& b : conv_born) {
            if (b.done || frame - b.frame > W) continue;
            ConvLeave* best_l = nullptr;
            for (auto& l : conv_leave)
                if (!l.used && l.side == b.side && l.id != b.id && std::abs(l.frame - b.frame) <= W
                    && (!best_l || std::abs(l.frame - b.frame) < std::abs(best_l->frame - b.frame)))
                    best_l = &l;
            if (!best_l) continue;                        // 原卡可能晚几帧才离开：下一帧再试
            std::string src;
            int best = 0, best_rank = -1, best_d = INT_MAX;
            auto offer = [&](const std::string& nm, int rank, int d) {
                int f = fit(conv_of(nm), b);
                if (!f) return;
                if (f > best || (f == best && (rank > best_rank || (rank == best_rank && d < best_d)))) {
                    src = nm; best = f; best_rank = rank; best_d = d;
                }
            };
            auto other = [&](const std::string& nm) { const CardConv* cv = conv_of(nm); return cv && !cv->self; };
            const int bt = id_gen_turn(b.id);              // 转换发生的回合（新 id 的生成回合）
            for (const auto& p : plays)                    // 刚打出 / 触发的转换牌（任一方，同一回合）
                if (p.id != best_l->id && p.frame >= b.frame - BEFORE && p.frame <= b.frame + W && p.turn == bt
                    && other(p.name) && conv_of(p.name)->on_play)
                    offer(p.name, 2, std::abs(p.frame - b.frame));
            // 战斗日志：ConvertCard 记成 multipletargets，发起者是执行转换的卡（受影响的是原卡或新牌）
            for (const auto& e : s.battle_log) {
                if (e.type != "multipletargets") continue;
                if (std::find(e.affected.begin(), e.affected.end(), b.id) == e.affected.end()
                    && std::find(e.affected.begin(), e.affected.end(), best_l->id) == e.affected.end()) continue;
                std::string nm = name_of(e.inst);
                if (nm.empty()) { auto vn = v.visible_names.find(e.inst); if (vn != v.visible_names.end()) nm = vn->second; }
                if (conv_of(nm)) offer(nm, 3, 0);
            }
            std::string self = name_of(best_l->id);       // 自我转换
            if (const CardConv* sc = conv_of(self)) if (sc->self) offer(self, 1, 0);
            if (best_l->side != active)                   // 场上的触发型转换牌：转换另一方的牌
                for (int side = 0; side < 2; ++side)
                    if (side != best_l->side)
                        for (int l : {LOC_HQ, LOC_FRONT})
                            for (const auto& c : s.zones[side][l]) if (other(c.name)) offer(c.name, 0, W);
            if (src.empty()) continue;
            b.done = true;
            best_l->used = true;
            conv[b.id] = {src, best_l->id};
            converted_from.insert(best_l->id);
            int32_t gone = best_l->id;
            plays.erase(std::remove_if(plays.begin(), plays.end(), [&](const Play& p) { return p.id == gone; }), plays.end());
            recent_pub.erase(std::remove_if(recent_pub.begin(), recent_pub.end(),
                                            [&](const PubEvent& p) { return p.id == gone; }), recent_pub.end());
        }
        conv_born.erase(std::remove_if(conv_born.begin(), conv_born.end(),
                                       [&](const ConvBorn& b) { return b.done || frame - b.frame > W; }), conv_born.end());
        conv_leave.erase(std::remove_if(conv_leave.begin(), conv_leave.end(),
                                        [&](const ConvLeave& l) { return l.used || frame - l.frame > 2 * W; }), conv_leave.end());
    }

    // 我方衍生牌的来源（每帧，在转换配对与出牌顺序对齐之后）。时间窗口推测：首次见到前后的同回合出牌（任一方，
    // 我方优先）里，候选包含这张牌的来源卡（候选只有规则说明的不排除），去向（手牌 / 牌库）一致的优先，最近的优先；
    // 都没有时找我方场上的来源卡（触发型效果）。推测结果确定后不再改，精确结果（转换 / 对齐）随时覆盖
    void resolve_my_sources(const TrackerView& v) {
        const Snapshot& s = v.s;
        const int BEFORE = 20, AFTER = 8;
        auto note = [&](int32_t id, int loc) {
            if (id_generated(id) && !my_gen_first.count(id)) my_gen_first[id] = {frame, loc};
        };
        std::map<int32_t, std::string> names;
        std::map<int32_t, int32_t> spawner;                    // 生成者 id（战斗日志 / 生成者字段）
        for (int l = 0; l <= LOC_FRONT; ++l)
            for (const auto& c : s.zones[v.mine][l]) { note(c.id, l); names[c.id] = c.name; if (c.spawner > 0) spawner[c.id] = c.spawner; }
        for (const auto& c : (v.mine == 0 ? s.deck_ids_left : s.deck_ids_right)) {
            note(c.id, LOC_DECK); names[c.id] = c.name;
            if (c.spawner > 0) spawner[c.id] = c.spawner;
        }
        auto same = [](const std::string& a, const std::string& b) { return a == b || strip_variant(a) == strip_variant(b); };
        auto makes_g = [&](const CardGen* gn, const std::string& nm) {
            auto c = gen_cands(gn);
            if (c.empty() || nm.empty()) return true;
            for (const auto& x : c) if (same(x, nm)) return true;
            return false;
        };
        auto makes = [&](const std::string& src, const std::string& nm) { return makes_g(gen_of(src), nm); };
        for (const auto& [id, first] : my_gen_first) {
            MySrc& m = my_src[id];
            auto cv = conv.find(id);
            if (cv != conv.end()) { m = {cv->second.src, HOW_CONVERT, true}; continue; }
            {                                                  // 生成者（战斗日志）：精确，来源卡名须是玩家见过的
                auto sp = spawner.find(id);
                auto sn = sp != spawner.end() ? seen_names.find(sp->second) : seen_names.end();
                if (sn != seen_names.end() && !sn->second.empty()) { m = {sn->second, HOW_FIELD, true}; continue; }
                if (m.how == HOW_FIELD && m.exact) continue;   // 已由生成者确定（牌离开可见区后不再有字段）
            }
            auto od = order_src.find(id);
            if (od != order_src.end()) { m = {od->second, HOW_ORDER, true}; continue; }
            if (m.how == HOW_ORDER) m = {};                     // 对齐被后来的锚点纠正掉了
            if (!m.src.empty() || m.exact || frame - first.first > AFTER || first.first <= 1) continue;
            auto nm = names.find(id);
            std::string name = nm != names.end() ? nm->second : "";
            int ct = id_gen_turn(id);
            std::string best;
            int best_score = -1, best_d = INT_MAX;
            for (const auto& p : plays) {
                if (p.turn != ct || p.frame < first.first - BEFORE || p.frame > first.first + AFTER) continue;
                // 我方出牌：生成进我方的规则；对方出牌：优先它“给对手”的规则（解放把“抵抗”洗入我方卡组）
                const CardGen* ge = p.side == v.mine ? nullptr : gen_enemy_of(p.name);
                const CardGen* gn = ge ? ge : gen_of(p.name);
                if (!gn || !makes_g(gn, name)) continue;
                int score = (p.side == v.mine || ge ? 2 : 0) + ((gn->deck != 0) == (first.second == LOC_DECK) ? 1 : 0);
                int d = std::abs(p.frame - first.first);
                if (score > best_score || (score == best_score && d < best_d)) { best = p.name; best_score = score; best_d = d; }
            }
            if (best.empty())
                for (int l : {LOC_HQ, LOC_FRONT})
                    for (const auto& c : s.zones[v.mine][l])
                        if (best.empty() && gen_of(c.name) && makes(c.name, name)) best = c.name;
            if (!best.empty()) m = {best, HOW_TIME, false};
        }
    }

    void align_by_order() {
        order_src.clear();
        std::map<int, std::vector<int32_t>> by_turn;
        for (const auto& [id, nm] : gen_vis)
            if (!conv.count(id)) by_turn[id_gen_turn(id)].push_back(id);   // 转换来的不占来源卡的序号
        for (auto& [turn, ids] : by_turn) {
            std::sort(ids.begin(), ids.end());
            std::vector<const Play*> src;
            for (const auto& p : plays) if (p.turn == turn && gen_any(p.name)) src.push_back(&p);   // 序号双方共用：给对手的也占
            if (src.empty()) continue;
            auto produces = [&](const Play* p, const std::string& nm) {
                const CardGen* gn = gen_any(p->name);
                auto c = gen_cands(gn);
                if (c.empty()) return true;                       // 只有规则说明（如巨人计算机）：无法否定
                return std::find(c.begin(), c.end(), nm) != c.end();
            };
            // 张数取决于对局的来源（count = 0，如武装抵抗洗入的张数 = 溢出伤害）：不知道占几个序号，
            // 卡名看不到的牌不归给它；卡名看得到的牌照样能定位到它、或越过它到后面的来源
            size_t si = 0;
            auto dyn = [&](size_t k) { return gen_any(src[k]->name)->count <= 0; };
            int rem = gen_any(src[0]->name)->count;
            auto advance = [&] { if (dyn(si)) return; if (--rem <= 0 && ++si < src.size()) rem = gen_any(src[si]->name)->count; };
            for (int32_t id : ids) {
                std::string nm = gen_vis[id];
                auto kn = known_name.find(id);
                if (nm.empty() && kn != known_name.end()) nm = kn->second;
                if (!nm.empty()) {
                    size_t j = si;
                    while (j < src.size() && !produces(src[j], nm)) ++j;
                    if (j == src.size()) continue;                // 来自没记录到的效果：不占位
                    if (j != si) { si = j; rem = gen_any(src[si]->name)->count; }
                    order_src[id] = src[si]->name;
                    advance();
                } else if (si < src.size() && !dyn(si)) {
                    order_src[id] = src[si]->name;
                    advance();
                }
            }
        }
    }

    int origin_of(int32_t id) const {
        if (id_generated(id)) return ORIGIN_GENERATED;           // id 规则：生成回合 × 1000 + 序号
        if (!baseline_set) return ORIGIN_UNKNOWN;
        if (!std::binary_search(baseline.begin(), baseline.end(), id)) return ORIGIN_GENERATED;
        return ORIGIN_DECK;                                       // 小号 id 只可能是开局套牌（中途接入也精确）
    }

    // 对方场上隐蔽中的单位：第一次见到时记下回合，离场或揭示（covert_hidden 不再成立）COVERT_MISS_FRAMES 帧后去掉
    template <class F> void track_covert(const TrackerView& v, F act_turn) {
        const Snapshot& s = v.s;
        std::set<int32_t> now;
        for (int l : {LOC_HQ, LOC_FRONT})
            for (const auto& c : s.zones[v.opp][l])
                if (covert_hidden(c)) {
                    now.insert(c.id);
                    auto it = covert.find(c.id);
                    if (it == covert.end()) covert[c.id] = {frame <= 1 ? -1 : act_turn(c.id), 0};
                    else it->second.miss = 0;
                }
        for (auto it = covert.begin(); it != covert.end();)
            it = !now.count(it->first) && ++it->second.miss >= COVERT_MISS_FRAMES ? covert.erase(it) : std::next(it);
    }
    void update(const TrackerView& v) {
        const Snapshot& s = v.s;
        // 换局：GameState 对象变化，或回合数倒退 / 换边 / 上局结束后又开打（MatchEdge：对象地址可能被复用）
        if (edge.step(s) | ((s.match_key && s.match_key != key) || (s.turn >= 0 && last_turn >= 0 && s.turn < last_turn)))
            reset(s.match_key);
        // 回合交界：回合号的变化常与上一回合最后的出牌落在同一帧（250ms 采样）。这一帧里首次公开的牌
        // 记到上一回合；例外是 id 表明正是新回合生成的牌（回合开始时的效果）。回合开始时的出牌有动画延迟，
        // 不会和回合号同帧。注意 id 里的生成回合只是“生成”的回合：早先生成、本回合才打出的牌按当前回合算。
        const int prev_turn = last_turn;
        const bool turn_edge = s.turn >= 0 && prev_turn >= 0 && s.turn > prev_turn;
        auto act_turn = [&](int32_t id) {
            if (!turn_edge || (id_generated(id) && id_gen_turn(id) == s.turn)) return s.turn;
            return prev_turn;
        };
        if (s.turn >= 0) last_turn = s.turn;
        ++frame;
        if (!v.in_match) { my_deck.clear(); my_deck_total = 0; known.clear(); return; }   // 保留上局记录直至新局
        track_covert(v, act_turn);

        // 预备模式判定：我方的开局牌（套牌 + 总部，id < 1000；局内生成的牌不算）里有 reserved 的
        if (!reserve_mode) {
            auto check = [&](const ZoneCard& c) {
                if (!reserve_mode && !id_generated(c.id) && !c.name.empty() && is_reserved_card(c.name)) {
                    reserve_mode = true; reserve_evidence = c.name;
                }
            };
            for (int l = 0; l <= LOC_FRONT; ++l) for (const auto& c : s.zones[v.mine][l]) check(c);
            for (const auto& c : (v.mine == 0 ? s.deck_ids_left : s.deck_ids_right)) check(c);
        }
        g_reserve_mode.store(reserve_mode);

        // 来源基线：第一帧（AllCardsInBattle 已填充）对方全部 cardID
        if (!baseline_set && v.opp_all_ids.size() >= 10) {
            baseline = v.opp_all_ids;
            std::sort(baseline.begin(), baseline.end());
            baseline_set = true;
            baseline_exact = s.turn <= 1;
        }

        // 对方公开牌（总部区 / 前线 / 弃牌区）：每个 cardID 一张实体牌
        std::map<int32_t, int> pub;                          // id → 当前公开区
        std::set<int32_t> new_pub;                           // 本帧首次公开的 id
        for (int loc : {LOC_HQ, LOC_FRONT, LOC_GRAVE})
            for (const auto& c : s.zones[v.opp][loc]) {
                if (is_hq_card(c.name)) continue;            // 总部卡不是“出牌”
                pub[c.id] = loc;
                if (!c.name.empty()) { known_name[c.id] = c.name; known_why[c.id] = WHY_SEEN; }
                auto it = index.find(c.id);
                if (it == index.end()) {
                    index[c.id] = opp_copies.size();
                    opp_copies.push_back({c.id, c.name, act_turn(c.id), loc, origin_of(c.id), ++seq});
                    if (frame > 1) {                          // 接入第一帧已在场的不算“刚公开”
                        recent_pub.push_back({frame, c.name, act_turn(c.id), c.id});
                        new_pub.insert(c.id);
                    }
                } else if (opp_copies[it->second].name.empty()) {
                    opp_copies[it->second].name = c.name;
                }
            }
        for (const auto& kc : v.opp_placed_named)
            if (!known_name.count(kc.id)) { known_name[kc.id] = kc.name; known_why[kc.id] = WHY_PLACED; }
        for (const auto& kc : v.opp_deck_revealed)
            if (!kc.name.empty()) { known_name[kc.id] = kc.name; known_why[kc.id] = WHY_REVEALED; }
        for (const auto& kc : v.opp_hand_revealed)
            if (!kc.name.empty()) { known_name[kc.id] = kc.name; known_why[kc.id] = WHY_REVEALED; }

        std::map<int32_t, bool> in_hand, in_deck;
        for (int32_t id : v.opp_hand_ids) in_hand[id] = true;
        for (int32_t id : v.opp_deck_ids_top_first) in_deck[id] = true;
        for (auto& p : opp_copies) {
            auto it = pub.find(p.id);
            p.loc_now = it != pub.end() ? it->second
                      : in_hand.count(p.id) ? LOC_HAND
                      : in_deck.count(p.id) ? LOC_DECK : WHERE_GONE;
        }

        // 按卡名汇总
        std::map<std::string, PlayedGroup> by_name;
        for (size_t i = 0; i < opp_copies.size(); ++i) {
            const PlayedCopy& p = opp_copies[i];
            std::string nm = p.name.empty() ? ("#" + std::to_string(p.id)) : p.name;
            PlayedGroup& gp = by_name[nm];
            if (gp.recs.empty()) { gp.name = p.name.empty() ? "" : p.name; gp.first_turn = p.first_turn; }
            gp.recs.push_back(i);
            if (p.seq >= gp.last_seq) { gp.last_seq = p.seq; gp.last_origin = p.origin; }
            gp.copies++;
            if (p.origin == ORIGIN_DECK || p.origin == ORIGIN_DECK_GUESS) gp.from_deck++;
            if (p.origin == ORIGIN_DECK_GUESS) gp.guess = true;
            if (p.origin == ORIGIN_GENERATED) gp.generated++;
            if (p.origin == ORIGIN_UNKNOWN) gp.unknown++;
            switch (p.loc_now) {
            case LOC_HQ: case LOC_FRONT: gp.on_board++; break;
            case LOC_GRAVE: gp.in_grave++; break;
            case LOC_HAND: gp.in_hand++; break;
            case LOC_DECK: gp.in_deck++; break;
            default: gp.gone++; break;
            }
        }
        opp_groups.clear();
        for (auto& [n, gp] : by_name) opp_groups.push_back(std::move(gp));
        std::sort(opp_groups.begin(), opp_groups.end(),
                  [](const PlayedGroup& a, const PlayedGroup& b) { return a.last_seq > b.last_seq; });

        // 出牌顺序：双方卡牌首次公开（接入第一帧已在场的不算）；衍生 id 及其可见卡名
        std::vector<std::pair<int, ZoneCard>> fresh;         // 本帧首次公开（side 为左右下标），亡计授予用
        for (int side = 0; side < 2; ++side)
            for (int loc : {LOC_HQ, LOC_FRONT, LOC_GRAVE})
                for (const auto& c : s.zones[side][loc]) {
                    if (is_hq_card(c.name) || !pub_seen_all.insert(c.id).second || frame <= 1) continue;
                    plays.push_back({frame, act_turn(c.id), c.id, c.name, side});
                    fresh.push_back({side, c});
                }
        for (const auto& [id, nm] : v.visible_names) seen_names[id] = nm;
        track_deaths(v, fresh);
        track_ops(v);
        {
            auto see = [&](int32_t id, const std::string& nm) {
                if (!id_generated(id)) return;
                std::string& slot = gen_vis[id];
                if (slot.empty()) slot = nm;
            };
            for (int side = 0; side < 2; ++side)
                for (int l = 0; l <= LOC_FRONT; ++l)
                    for (const auto& c : s.zones[side][l]) see(c.id, c.name);   // 已过滤：对方手牌 / 牌库不在这里
            for (const auto& c : (v.mine == 0 ? s.deck_ids_left : s.deck_ids_right)) see(c.id, c.name);
            for (int32_t id : v.opp_hand_ids) see(id, "");
            for (int32_t id : v.opp_deck_ids_top_first) see(id, "");
            for (const auto& kc : v.opp_deck_shuffled) see(kc.id, kc.name);   // 洗入且卡名可见的（如巨人计算机）
        }
        track_converts(v);
        track_grave(v, turn_edge ? prev_turn : s.turn);
        align_by_order();
        resolve_my_sources(v);
        track_costs(v, fresh);
        track_opp_hand_costs(v, fresh);
        track_counter_turn(v);
        track_intel(v);

        // 开发 / 选择时机：对方公开卡的 spawnCardChosen 由空变有、或换了值 → 这张卡刚生成了牌。
        // 指令在结算时（还没进弃牌区）就写入了值，所以“本帧首次公开且已有值”也算事件；
        // 接入时就已在场且有值的不算（那是之前的开发），避免误配
        for (const auto& [id, sig] : v.opp_spawn_sig) {
            auto it = sig_prev.find(id);
            bool changed = it != sig_prev.end() && it->second != sig;
            bool first_pub = it == sig_prev.end() && new_pub.count(id);
            if (sig && (changed || first_pub)) spawn_events.push_back({frame, id, false});
            sig_prev[id] = sig;
        }
        while (spawn_events.size() > 64) spawn_events.erase(spawn_events.begin());

        // 对方衍生牌归因：基线之后新出现、且首次出现在对方手牌 / 牌库的 id
        if (baseline_set) {
            auto note_new = [&](int32_t id, int where) {
                bool gen = id_generated(id) || !std::binary_search(baseline.begin(), baseline.end(), id);
                if (!gen || gen_rec.count(id) || index.count(id)) return;
                int ct = id_gen_turn(id);
                gen_rec[id] = {id, "", ct >= 0 ? ct : s.turn, where, frame, ""};
            };
            for (int32_t id : v.opp_hand_ids) note_new(id, LOC_HAND);
            for (int32_t id : v.opp_deck_ids_top_first) note_new(id, LOC_DECK);
            for (const auto& [id, nm] : v.visible_names) seen_names[id] = nm;
            for (auto& [id, h] : gen_rec) {
                // 0. 转换配对：执行转换的卡（原卡不是来源），覆盖之前的任何推断
                auto cv = conv.find(id);
                if (cv != conv.end()) { h.src = cv->second.src; h.exact = true; h.how = HOW_CONVERT; continue; }
                if (h.how == HOW_FIELD || h.how == HOW_SPAWN || h.how == HOW_CONVERT) continue;
                // 1. 生成者字段：精确，覆盖之前的推断
                auto sp = v.opp_spawner.find(id);
                if (sp != v.opp_spawner.end()) {
                    auto nm = seen_names.find(sp->second);
                    if (nm != seen_names.end()) { h.src = nm->second; h.exact = true; h.how = HOW_FIELD; continue; }
                }
                // 2. 本回合出牌顺序 × id 序号对齐：每帧重算（后续公开的锚点可能纠正之前的对齐）
                auto od = order_src.find(id);
                if (od != order_src.end()) { h.src = od->second; h.exact = true; h.how = HOW_ORDER; continue; }
                if (h.how == HOW_ORDER) { h.src.clear(); h.exact = false; h.how = HOW_TIME; }
                // 3. 窗口内逐帧重试：开发选择时机 / 时间窗口（来源卡可能晚几帧才公开）
                if (frame - h.frame <= 8) {
                    bool ex = false;
                    int ev = -1;
                    std::string src = attribute(h, v, ex, ev);
                    if (ex || h.src.empty()) { h.src = src; h.exact = ex; h.how = ex ? HOW_SPAWN : HOW_TIME; }
                    if (ex && ev >= 0) spawn_events[(size_t)ev].used = true;
                }
            }
        }
        while (recent_pub.size() > 64) recent_pub.erase(recent_pub.begin());
        // 开发 / 随机 / 多选一得到的牌：玩家不知道具体是哪张，不能按 id 泄露卡名
        auto uncertain = [&](int32_t id) {
            auto it = gen_rec.find(id);
            if (it == gen_rec.end() || it->second.src.empty() || known_name.count(id)) return false;
            if (it->second.how == HOW_CONVERT) return conv_certain(conv_of(it->second.src)).empty();   // 转换成哪张不确定
            const CardGen* gn = gen_any(it->second.src);
            return gn && !gn->shown && gen_certain(gn).empty();     // 洗入卡组且游戏明示的（如巨人计算机）卡名可见
        };

        // 已知的隐藏区牌：明牌（isRevealed）> 效果置顶 > 洗入 > 记忆（曾公开后回到手牌 / 牌库）。
        // 只有明牌与置顶给出距顶位置（玩家确实知道顺序）；洗入 / 曾公开回库的牌只知道“在牌库里”。
        known.clear();
        // 明牌的卡面数值：读取层已由 buffsFromCards 算出精确花费（cost_exact）时直接采用；否则按改费记录回退推算
        auto face = [&](KnownRow& k, const KnownCard& kc) {
            k.atk = kc.atk; k.def = kc.def; k.cost_exact = kc.cost_exact;
            if (kc.cost_exact) k.cost = kc.cost;
            else k.cost = opp_cost_fix(k.id, kc.name, kc.cost, nullptr, &k.maybe_cost);
        };
        std::map<int32_t, const KnownCard*> rev, plc;
        for (const auto& kc : v.opp_deck_revealed) rev[kc.id] = &kc;
        for (const auto& kc : v.opp_deck_placed) plc[kc.id] = &kc;
        bool positioned = v.deck_top != TOP_UNKNOWN;
        std::map<int32_t, bool> listed;
        for (size_t i = 0; i < v.opp_deck_ids_top_first.size(); ++i) {
            int32_t id = v.opp_deck_ids_top_first[i];
            int pos = positioned ? (int)i + 1 : -1;
            auto r = rev.find(id);
            auto p = plc.find(id);
            auto kn = known_name.find(id);
            std::string nm = kn != known_name.end() ? kn->second : "";
            if (r != rev.end()) { known.push_back({KNOWN_OPP_DECK, pos, id, r->second->name, WHY_REVEALED}); face(known.back(), *r->second); }
            else if (p != plc.end())
                known.push_back({KNOWN_OPP_DECK, pos, id,
                                 uncertain(id) ? "" : p->second->name.empty() ? nm : p->second->name, WHY_PLACED});
            else continue;
            listed[id] = true;
        }
        for (const auto& kc : v.opp_deck_revealed)
            if (!listed.count(kc.id)) { known.push_back({KNOWN_OPP_DECK, kc.pos, kc.id, kc.name, WHY_REVEALED}); face(known.back(), kc); listed[kc.id] = true; }
        for (const auto& kc : v.opp_deck_shuffled)
            if (!listed.count(kc.id) && !uncertain(kc.id)) {   // 不确定的开发牌放到“衍生牌”提示里
                auto gr = gen_rec.find(kc.id);
                known.push_back({KNOWN_OPP_DECK, -1, kc.id, kc.name, WHY_SHUFFLED, gr != gen_rec.end() ? gr->second.src : "",
                                 -1, -1, gr != gen_rec.end() ? gr->second.how : -1, gr != gen_rec.end() && gr->second.exact});
                listed[kc.id] = true;
            }
        for (int32_t id : v.opp_deck_ids_top_first) {
            auto kn = known_name.find(id);
            if (kn != known_name.end() && !listed.count(id)) known.push_back({KNOWN_OPP_DECK, -1, id, kn->second, WHY_SEEN});
        }
        std::map<int32_t, bool> hand_rev;
        for (const auto& kc : v.opp_hand_revealed) {
            hand_rev[kc.id] = true;
            known.push_back({KNOWN_OPP_HAND, -1, kc.id, kc.name, WHY_REVEALED}); face(known.back(), kc);
        }
        for (int32_t id : v.opp_hand_ids) {
            auto kn = known_name.find(id);
            if (kn != known_name.end() && !hand_rev.count(id)) {
                auto w = known_why.find(id);
                known.push_back({KNOWN_OPP_HAND, -1, id, kn->second, w != known_why.end() ? w->second : WHY_SEEN});
            }
        }
        std::map<int32_t, bool> my_listed;
        for (const auto& kc : v.my_deck_placed) {
            my_listed[kc.id] = true;
            known.push_back({KNOWN_MY_DECK, kc.pos, kc.id, kc.name, WHY_PLACED});
        }
        auto my_src_of = [&](KnownRow& k) {                  // 我方衍生牌的来源
            auto ms = my_src.find(k.id);
            if (ms != my_src.end() && !ms->second.src.empty()) { k.src = ms->second.src; k.how = ms->second.how; k.exact = ms->second.exact; }
        };
        for (const auto& kc : v.my_deck_revealed)
            if (!my_listed.count(kc.id)) {
                known.push_back({KNOWN_MY_DECK, kc.pos, kc.id, kc.name, WHY_REVEALED}); my_listed[kc.id] = true;
                KnownRow& k = known.back();
                k.atk = kc.atk; k.def = kc.def; k.cost_exact = kc.cost_exact;
                if (kc.cost_exact) k.cost = kc.cost;
                else {
                    const int fix = my_cost_fix(kc.id);
                    k.cost = fix >= 0 ? fix : kc.cost;
                }
            }
        for (const auto& kc : v.my_deck_shuffled)
            if (!my_listed.count(kc.id)) known.push_back({KNOWN_MY_DECK, -1, kc.id, kc.name, WHY_SHUFFLED});

        // 我方牌库实例费用（优先 buffsFromCards 精确值 eff_cost，否则按 my_cost_fix / kredits 回退）
        const Zone& ids = (v.mine == 0) ? s.deck_ids_left : s.deck_ids_right;
        const Zone& deck = ids.empty() ? s.zones[v.mine][LOC_DECK] : ids;
        std::map<int32_t, int> cost_of, eff_of;
        for (const auto& c : s.zones[v.mine][LOC_DECK]) {
            if (c.cost >= 0) cost_of[c.id] = c.cost;
            if (c.eff_cost >= 0) eff_of[c.id] = c.eff_cost;
        }
        for (const auto& c : ids) {
            if (c.cost >= 0) cost_of.emplace(c.id, c.cost);
            if (c.eff_cost >= 0) eff_of.emplace(c.id, c.eff_cost);
        }
        auto my_deck_cost = [&](int32_t id) {
            auto ef = eff_of.find(id);
            if (ef != eff_of.end()) return ef->second;
            const int fix = my_cost_fix(id);
            if (fix >= 0) return fix;
            auto it = cost_of.find(id); return it != cost_of.end() ? it->second : -1;
        };

        for (auto& k : known) {
            if (k.section == KNOWN_MY_DECK) {
                my_src_of(k);
                if (k.why != WHY_REVEALED && !k.name.empty()) {
                    const int mc = my_deck_cost(k.id);
                    const CardDetail* d = detail_of(k.name);
                    if (mc >= 0 && d && d->cost >= 0 && mc != d->cost) k.cost = mc;
                }
            } else if (k.why != WHY_REVEALED && !k.name.empty()) {
                // 对方非揭示但已知卡名的牌（置顶 / 洗入 / 曾公开回手）：由公开来源规则与改费记录推算已知改动
                const int fc = opp_cost_fix(k.id, k.name, -1, nullptr, &k.maybe_cost);
                const CardDetail* d = detail_of(k.name);
                if (fc >= 0 && d && d->cost >= 0 && fc != d->cost) k.cost = fc;
            }
            auto st = k.section != KNOWN_OPP_HAND && !k.name.empty() ? v.deck_stats.find(k.id) : v.deck_stats.end();
            if (st != v.deck_stats.end()) { k.atk = st->second.first; k.def = st->second.second; }
        }
        std::stable_sort(known.begin(), known.end(), [](const KnownRow& a, const KnownRow& b) {
            if (a.section != b.section) return a.section < b.section;
            int pa = a.pos < 0 ? INT_MAX : a.pos, pb = b.pos < 0 ? INT_MAX : b.pos;
            return pa < pb;
        });

        // 衍生牌提示：仍在对方手牌 / 牌库的衍生牌。牌库里已作为已知牌列出的（置顶 / 洗入且卡名确定）不重复
        gen_hints.clear();
        {
            std::set<int32_t> hand_set(v.opp_hand_ids.begin(), v.opp_hand_ids.end());
            std::set<int32_t> deck_set(v.opp_deck_ids_top_first.begin(), v.opp_deck_ids_top_first.end());
            std::set<int32_t> deck_listed;
            for (const auto& k : known) if (k.section == KNOWN_OPP_DECK && !k.name.empty()) deck_listed.insert(k.id);
            for (const auto& [id, h] : gen_rec) {
                int where = hand_set.count(id) ? LOC_HAND : deck_set.count(id) ? LOC_DECK : -1;
                if (where < 0 || (where == LOC_DECK && deck_listed.count(id))) continue;
                GenHint out = h;
                out.where = where;
                auto wx = v.opp_weather.find(id);
                if (wx != v.opp_weather.end()) {
                    out.wx = wx->second;
                    const CardGen* gn = gen_of(out.src);
                    if (out.how != HOW_CONVERT && (!gn || gn->kind != GEN_FORECAST)) {      // 没归因到 / 归到了不会预报的牌：改找预报来源
                        out.src = forecast_source(id, v);
                        out.exact = false; out.how = HOW_TIME;
                    }
                }
                auto kn = known_name.find(id);
                out.name = kn != known_name.end() ? kn->second
                         : h.how == HOW_CONVERT ? conv_certain(conv_of(h.src)) : gen_certain(gen_any(h.src));
                gen_hints.push_back(out);
            }
            std::sort(gen_hints.begin(), gen_hints.end(),
                      [](const GenHint& a, const GenHint& b) { return a.frame != b.frame ? a.frame > b.frame : a.id > b.id; });
        }

        // 我方牌库汇总（优先权威 DeckCardIDs）
        // 身材公开的牌（流星等）按身材分开计数
        // 费用被效果改过的（警察辅助信使队开发的牌费用为 0）与同名原价牌分开计数
        using Key = std::tuple<std::string, std::pair<int, int>, int, std::string>;
        auto stats = [&](int32_t id) { auto it = v.deck_stats.find(id); return it != v.deck_stats.end() ? it->second : std::make_pair(-1, -1); };
        auto cost = my_deck_cost;
        // 来源键：开局套牌为空；局内生成的为 "g|how|exact|来源"（同名牌按来源分行）
        auto src_key = [&](int32_t id) -> std::string {
            if (!id_generated(id)) return "";
            auto ms = my_src.find(id);
            if (ms == my_src.end() || ms->second.src.empty()) return "g|";
            const MySrc& m = ms->second;
            return "g|" + std::to_string(m.how) + "|" + (m.exact ? "1" : "0") + "|" + m.src;
        };
        std::map<Key, int> cnt, shuf;
        std::map<Key, int32_t> sample;               // 每组任取一个 id（取来源）
        for (const auto& c : deck) {
            Key dk{c.name.empty() ? ("#" + std::to_string(c.id)) : c.name, stats(c.id), cost(c.id), src_key(c.id)};
            cnt[dk]++;
            sample[dk] = c.id;
        }
        for (const auto& kc : v.my_deck_shuffled) shuf[{kc.name, stats(kc.id), cost(kc.id), src_key(kc.id)}]++;
        my_deck.clear();
        for (auto& [dk, k] : cnt) {
            DeckEntry e{std::get<0>(dk), k, std::min(k, shuf.count(dk) ? shuf[dk] : 0),
                        std::get<1>(dk).first, std::get<1>(dk).second, std::get<2>(dk)};
            int32_t id = sample[dk];
            e.gen = id_generated(id);
            auto ms = my_src.find(id);
            if (e.gen && ms != my_src.end()) { e.src = ms->second.src; e.how = ms->second.how; e.exact = ms->second.exact; }
            my_deck.push_back(std::move(e));
        }
        // 从低费到高费；同费按卡名（中文），费用未知的放最后
        auto shown_cost = [](const DeckEntry& e) {
            if (e.cost >= 0) return e.cost;
            const CardDetail* d = detail_of(e.name);
            return d && d->cost >= 0 ? d->cost : INT_MAX;
        };
        std::stable_sort(my_deck.begin(), my_deck.end(), [&](const DeckEntry& a, const DeckEntry& b) {
            int ca = shown_cost(a), cb = shown_cost(b);
            if (ca != cb) return ca < cb;
            std::string za = zh_of(a.name), zb = zh_of(b.name);
            if (za != zb) return za < zb;
            if (a.gen != b.gen) return !a.gen;           // 同名：开局套牌在前，衍生的在后
            return a.count > b.count;
        });
        my_deck_total = (int)deck.size();
    }
};
