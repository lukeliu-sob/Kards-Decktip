// ============================================================================
// main.cpp — KARDS 对局助手 · 独立重写版（C++ / Win32 / GDI+）
//
// 记牌器形态的窗口：状态栏（等待/已连接客户端/错误）+ 五个面板
// （我方手牌 / 我方牌库剩余 / 牌库顶·已知牌；对方概况 / 对方本局已出牌），
// 卡图 + 中文名 + 350ms 悬停提示。不显示双方场上；只显示游戏界面可见、
// 或本局公开过而记得住的信息（见 make_tracker_view / MatchTracker）。
// 1.5s 轮询，快照写 live/snapshot.json（ostringstream 直写，原版风格）。
// 读取引擎见 reader.hpp（逆向复刻）。素材：exe 同目录 assets\cards\。
// ============================================================================
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00   // GetDpiForWindow / Per-Monitor V2
#endif
#include "reader.hpp"
#include <iostream>
#include "card_titles.inc"
#include "card_details.inc"
#include "app_version.h"   // CMake 由 app_version.h.in 生成（版本号唯一来源：CMakeLists.txt 的 project VERSION）

#include <windows.h>
#include <windowsx.h>
#include <objbase.h>   
#include <commctrl.h>
#include <commdlg.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <string>
#include <vector>
#include <map>
#include <tuple>
#include <set>
#include <mutex>
#include <thread>
#include <atomic>
#include <sstream>
#include <fstream>
#include <algorithm>
#include <climits>
#include <regex>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "comdlg32.lib")

using namespace kards;
using Gdiplus::REAL;

static const wchar_t* WINDOW_TITLE = L"KARDS 对局助手 · 独立重写版（C++）";
static const int POLL_MS = 250;     // 原版 refresh_interval_ms
static const int UNSTABLE_SHOW = 8; // 连续这么多帧读数不稳定才提示（8 × 250ms = 2 秒）
static const wchar_t* WAITING = L"等待游戏中的 KARDS 客户端";

// ---------------------------------------------------------------- utilities
// 卡牌详情 / 衍生来源表（card_details.inc，按 id 排序生成）
static const CardKey* find_by_key(const std::string& key) {
    int lo = 0, hi = (int)kCardKeysCount - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(kCardKeys[mid].key, key.c_str());
        if (c == 0) return &kCardKeys[mid];
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return nullptr;
}
template <class T>
static const T* find_by_id(const T* arr, size_t n, const std::string& id) {
    int lo = 0, hi = (int)n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(arr[mid].id, id.c_str());
        if (c == 0) return &arr[mid];
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return nullptr;
}
// 去掉变体后缀（_bal 平衡版、_cam 战役版等）；与 gen_data_inc.py 同一规则
static std::string strip_variant(const std::string& id) {
    static const std::regex variant("_(bal\\d*|cam\\d*|tut|test\\d*|skirm|inv|new\\d*|eg|brawl.*)$");
    return std::regex_replace(id, variant, "");
}
// 拼写容错查找：游戏报出数据里没有的内部名（新卡 / 网站 id 与内部名拼写不同）时，
// 去掉 card_<类型>_ 前缀与变体后缀，依次按“字母数字归一”“辅音骨架”在 kCardKeys 里找唯一匹配
// （与 gen_data_inc.py 同一规则）。结果缓存（轮询线程与 UI 线程都会查，加锁）
static const CardDetail* detail_fuzzy(const std::string& id) {
    static std::mutex mtx;
    static std::map<std::string, const CardDetail*> cache;
    std::lock_guard<std::mutex> lk(mtx);
    auto it = cache.find(id);
    if (it != cache.end()) return it->second;
    const CardDetail* out = nullptr;
    size_t p = id.rfind("card_", 0) == 0 ? id.find('_', 5) : std::string::npos;
    if (p != std::string::npos) {
        std::string base = strip_variant(id.substr(p + 1));
        std::string n, s;
        for (char ch : base) if (isalnum((unsigned char)ch)) n += (char)tolower((unsigned char)ch);
        for (char ch : n) if (!strchr("aeiou", ch)) s += ch;
        for (const std::string& key : {"n" + n, "s" + s}) {
            if (key.size() <= 3) continue;
            if (const CardKey* k = find_by_key(key)) { out = &kCardDetails[k->idx]; break; }
        }
    }
    return cache[id] = out;
}
static const CardDetail* detail_of(const std::string& id) {
    if (id.empty()) return nullptr;
    if (const CardDetail* d = find_by_id(kCardDetails, kCardDetailsCount, id)) return d;
    return detail_fuzzy(id);
}
// 生成规则查找：数据里只登记了本体时，变体（如 card_event_overcast_bal）沿用本体的规则。结果缓存（加锁）。
// gen_of 只返回生成进出牌方自己手牌 / 卡组的规则；生成进对手那边的（enemy，如解放把“抵抗”洗入敌方卡组）用 gen_enemy_of，
// 不分方向用 gen_any（卡名是否确定、详情页说明）
static const CardGen* gen_any(const std::string& id) {
    if (id.empty()) return nullptr;
    if (const CardGen* g = find_by_id(kCardGens, kCardGensCount, id)) return g;
    static std::mutex mtx;
    static std::map<std::string, const CardGen*> cache;
    std::lock_guard<std::mutex> lk(mtx);
    auto it = cache.find(id);
    if (it != cache.end()) return it->second;
    std::string base = strip_variant(id);
    return cache[id] = base != id ? find_by_id(kCardGens, kCardGensCount, base) : nullptr;
}
// 竞技场卡池（data/draft_pool.json → kDraftPool，tools/build_draft_pool.py 生成）：不在卡池返回 nullptr。
// rarity 1 标准 2 限定 3 特殊 4 精英；nations = EFactionEnum 位掩码
static const DraftCard* draft_of(const std::string& id) {
    return id.empty() ? nullptr : find_by_id(kDraftPool, kDraftPoolCount, id);
}
// 总部卡的国家（data/hq_nations.json → kHqNations）：EFactionEnum，没有返回 0
static int hq_nation_of(const std::string& id) {
    if (id.empty()) return 0;
    const HqNation* h = find_by_id(kHqNations, kHqNationsCount, id);
    if (!h && strip_variant(id) != id) h = find_by_id(kHqNations, kHqNationsCount, strip_variant(id));
    return h ? h->nation : 0;
}
// 卡组代码标识（data/import_ids.json → kImportIds，tools/extract_import_ids.py 生成）：2 字符；没有返回 nullptr
static const char* import_id_of(const std::string& id) {
    if (id.empty()) return nullptr;
    const ImportId* m = find_by_id(kImportIds, kImportIdsCount, id);
    if (!m && strip_variant(id) != id) m = find_by_id(kImportIds, kImportIdsCount, strip_variant(id));
    return m ? m->code : nullptr;
}
static const CardGen* gen_of(const std::string& id) { const CardGen* g = gen_any(id); return g && !g->enemy ? g : nullptr; }
static const CardGen* gen_enemy_of(const std::string& id) { const CardGen* g = gen_any(id); return g && g->enemy ? g : nullptr; }
enum GenKind { GEN_FIXED = 0, GEN_FORECAST = 1, GEN_POOL = 2, GEN_NOTE = 3 };
// 天气（预报）：打出预报牌 → 先选系别（雨 / 风暴 / 晴，选择动画对双方公开）→ 再从该系 2/4/6 费三种里选一张
// （对方选了哪张不公开）→ 选择方下个回合开始时入手。天气牌内部名 card_event_<rain|storm|sunny><阶>_…，
// 系别由名字前缀给出；信息隔离层只放出系别（opp_weather），不放卡名
enum WeatherCat { WX_NONE = 0, WX_RAIN = 1, WX_STORM = 2, WX_SUNNY = 3 };
static const wchar_t* WX_NAMES[4] = {L"", L"雨", L"风暴", L"晴"};
static const char* WX_KEYS[4] = {"", "rain", "storm", "sunny"};
static int weather_cat(const std::string& id) {
    static const char* PFX = "card_event_";
    if (id.compare(0, strlen(PFX), PFX) != 0) return WX_NONE;
    for (int k = WX_RAIN; k <= WX_SUNNY; ++k) {
        size_t n = strlen(PFX) + strlen(WX_KEYS[k]);
        if (id.size() > n && id.compare(strlen(PFX), strlen(WX_KEYS[k]), WX_KEYS[k]) == 0 && isdigit((unsigned char)id[n]))
            return k;
    }
    return WX_NONE;
}
// 某系可能入手的天气牌（按 2 / 4 / 6 费；同名的几种形态只列本体）
static std::vector<std::string> weather_options(int wx) {
    switch (wx) {
    case WX_RAIN:  return {"card_event_rain2_deluge", "card_event_rain3_torrential_rain", "card_event_rain4_monsoon_rain"};
    case WX_STORM: return {"card_event_storm2_thunderstorm", "card_event_storm3_tropical_storm", "card_event_storm4_cyclone"};
    case WX_SUNNY: return {"card_event_sunny2_heatwave", "card_event_sunny3_jungle_fever", "card_event_sunny4_scorching_sun"};
    default: return {};
    }
}
// 卡牌实例 id 规则（实测）：开局套牌 / 总部为小号（< 1000）；局内生成的牌 = 生成回合 × 1000 + 本回合第几张生成
// （双方共用计数，如第 4 回合生成 4001、4002…）。变形 / 复制出的新实例同样走这个规则
static bool id_generated(int32_t id) { return id >= 1000; }
// 游戏的回合计数每方行动一次加 1；界面上双方都行动过才算一个完整回合：游戏回合 1、2 → 第 1 回合（0 = 开局前）
static int turn_round(int turn) { return turn <= 0 ? 0 : (turn + 1) / 2; }
static int id_gen_turn(int32_t id) { return id >= 1000 ? id / 1000 : -1; }
static int id_gen_seq(int32_t id) { return id >= 1000 ? id % 1000 : -1; }
// reserved 的卡（游戏类默认对象 isReserved，来自 tools/extract_generators.py）
static bool is_reserved_card(const std::string& id) {
    int lo = 0, hi = (int)kReservedCardsCount - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(kReservedCards[mid], id.c_str());
        if (c == 0) return true;
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return false;
}
// 预备模式：本局我方卡组里有 reserved 的开局牌（标准模式的卡组不能带 reserved 牌）。由 MatchTracker 每帧设置。
// 预备模式下服务器开发 / 随机会给 reserved 的牌，候选并入 rcands
static std::atomic<bool> g_reserve_mode{false};
static void split_ids(const char* s, std::vector<std::string>& out) {
    std::string str = s ? s : "";
    size_t a = 0;
    while (a < str.size()) {
        size_t b = str.find('|', a);
        if (b == std::string::npos) b = str.size();
        if (b > a) out.push_back(str.substr(a, b - a));
        a = b + 1;
    }
}
static std::vector<std::string> gen_cands(const CardGen* gn) {
    std::vector<std::string> out;
    if (!gn) return out;
    split_ids(gn->cands, out);
    if (g_reserve_mode.load()) split_ids(gn->rcands, out);
    return out;
}
// 当前模式下比规则池多出来的候选数（界面标注用）
static size_t gen_reserve_extra(const CardGen* gn) {
    if (!gn || !g_reserve_mode.load()) return 0;
    std::vector<std::string> r;
    split_ids(gn->rcands, r);
    return r.size();
}
// 多段开发（贝克街分队、直布罗陀巨岩、英国太平洋舰队…）：每段单独的说明与候选（当前模式下）。
// 不是多段开发时为空；界面分段查看，归因仍用 gen_cands 的合并候选
struct GenStage { std::string label; std::vector<std::string> cands; size_t reserve_extra = 0; };
static std::vector<GenStage> gen_stages(const CardGen* gn) {
    std::vector<GenStage> out;
    if (!gn) return out;
    for (size_t i = 0; i < kCardGenStagesCount; ++i) {
        const CardGenStage& s = kCardGenStages[i];
        if (strcmp(s.id, gn->id) != 0) continue;
        GenStage g;
        g.label = s.label;
        split_ids(s.cands, g.cands);
        if (g_reserve_mode.load()) {
            size_t n = g.cands.size();
            split_ids(s.rcands, g.cands);
            g.reserve_extra = g.cands.size() - n;
        }
        out.push_back(std::move(g));
    }
    return out;
}
// 玩家能确定是哪张牌：卡面指定、且只有 1 种可能
static std::string gen_certain(const CardGen* gn) {
    if (!gn || gn->kind != GEN_FIXED) return "";
    auto c = gen_cands(gn);
    return c.size() == 1 ? c[0] : "";
}
// 转换（ConvertCard，data/converters.json）：被转换的牌换成新实例（新 id），新牌的来源是执行转换的卡，
// 不是被转换的原卡。变体沿用本体
enum ConvZone { CONV_HAND = 0, CONV_DECK = 1, CONV_BOARD = 2 };
static const CardConv* conv_of(const std::string& id) {
    if (id.empty()) return nullptr;
    if (const CardConv* c = find_by_id(kCardConvs, kCardConvsCount, id)) return c;
    std::string base = strip_variant(id);
    return base != id ? find_by_id(kCardConvs, kCardConvsCount, base) : nullptr;
}
static std::vector<std::string> conv_into(const CardConv* cv) {
    std::vector<std::string> out;
    if (cv) split_ids(cv->into, out);
    return out;
}
// 转换结果玩家能确定：卡面指定且只有 1 种
static std::string conv_certain(const CardConv* cv) {
    auto c = conv_into(cv);
    return c.size() == 1 ? c[0] : "";
}

static std::string zh_of(const std::string& id) {
    if (const CardDetail* d = detail_of(id)) if (d->title[0]) return d->title;   // 悬停表卡名更准
    // 二分（kCardTitles 按 id 排序生成）
    int lo = 0, hi = (int)kCardTitlesCount - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(kCardTitles[mid].id, id.c_str());
        if (c == 0) {
            // 旧卡名表里有提取错位的垃圾值（两位导入码如“2L”、别的卡牌 id）：当作没有卡名
            std::string zh = kCardTitles[mid].zh;
            bool junk = zh.size() <= 2 || zh.rfind("card_", 0) == 0 || zh.find('_') != std::string::npos;
            return junk ? "" : zh;
        }
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return "";
}

static std::wstring widen(const std::string& utf8) {
    if (utf8.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), (int)utf8.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), (int)utf8.size(), w.data(), n);
    return w;
}
static std::string narrow(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

// ------------------------------------------------------------ tracker filter
// 记牌器只保留玩家在游戏界面本来就能看到 / 记得住的信息。读到快照后立刻过滤，
// 下游（界面 / snapshot.json / --attach-test）拿不到隐藏信息：
//   · 对方手牌、对方牌库：只保留张数；卡名只保留游戏标记为明牌的那几张
//     （牌库：isRevealed；手牌：isRevealed 或 cardSeen——情报揭示的手牌明牌由 cardSeen 标记）
//   · 对方卡牌 id（不含卡名）：保留，供跨帧记忆（曾公开的牌回手/回牌库后仍能认出）与来源判定
//   · 我方牌库：内容保留（自己组的卡组），按卡名排序并抹掉 slot，不暴露抽牌顺序；
//     只有明牌给出距顶位置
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

// end：插入到原始数组的哪一端（TOP_*）；name_ok：玩家知道是哪张（name 可能晚几帧才读到，由 DeckWatch 补上）
struct PlacedRec { int32_t id; std::string name; int end; int turn; bool name_ok = false; };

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

struct DeckWatch {
    int top = TOP_UNKNOWN;
    int front_votes = 0, back_votes = 0;
    uint64_t key = 0;
    bool primed = false;
    std::vector<int32_t> prev[2];
    std::set<int32_t> ever, pub_prev;               // 本局出现过的 id / 上一帧公开区的 id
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
            prev[0].clear(); prev[1].clear(); ever.clear(); pub_prev.clear();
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
                    auto initial = [&](int32_t id) { return (!id_generated(id) || original.count(id)) && !pub_prev.count(id); };
                    auto rec_of = [&](int32_t id, int end) {
                        const ZoneCard* c = by_id[id];
                        bool name_known = own || fresh(id) || pub_prev.count(id);
                        return PlacedRec{id, name_known && c ? c->name : "", end, raw.turn, name_known};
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
            // 卡名晚到（DeckCardIDs 里有、卡牌表这一帧还没有）：玩家知道是哪张的记录补上卡名
            for (auto* m : {&placed[k], &shuffled[k]})
                for (auto& [id, pr] : *m)
                    if (pr.name_ok && pr.name.empty()) {
                        auto c = by_id.find(id);
                        if (c != by_id.end() && c->second && !c->second->name.empty()) pr.name = c->second->name;
                    }
            prev[k] = std::move(cur);
        }
        pub_prev.clear();
        for (int side = 0; side < 2; ++side)
            for (int l = 0; l <= ZONE_FRONT; ++l)
                for (const auto& c : raw.zones[side][l]) {
                    ever.insert(c.id);
                    first_seen.emplace(c.id, frame);
                    if (l != ZONE_DECK) off_deck.insert(c.id);
                    if (l == ZONE_HQ || l == ZONE_FRONT || l == ZONE_GRAVE) pub_prev.insert(c.id);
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

struct KnownCard { int32_t id; std::string name; int pos; };   // pos：距牌库顶第几张（1=顶），-1=未知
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
            out.push_back({order[i]->id, order[i]->name, top == TOP_UNKNOWN ? -1 : (int)i + 1});
    }
    for (const auto& c : zone_deck)   // 在牌库区但不在 DeckCardIDs 里的明牌（无位置）
        if (c.revealed && !listed.count(c.id)) out.push_back({c.id, c.name, -1});
    return out;
}

// 对方手牌里玩家看得到卡面的明牌。情报（Intel）揭示的手牌明牌，游戏置的是 cardSeen 而不是 isRevealed
// （实测：对方手牌 cardSeen 计数与界面明牌张数一致，isRevealed 始终为 0）；两者任一为真即视为明牌。
static bool opp_hand_shown(const ZoneCard& c) { return c.revealed || c.seen; }
// 在牌库里的身材玩家能由公开信息推出的牌：流星——攻击结算之后，按结算后的身材（已计入反击伤害，如攻击单位后
// 剩 3-1）移除本单位，把身材翻倍的复制（6-2）加入友方卡组。翻倍所依据的结算后身材在战场上是公开的
static bool deck_stats_public(const std::string& name) { return strip_variant(name) == "card_unit_meteor"; }

// 动作流的过滤（make_tracker_view 调用）。visible：玩家看得到卡名的牌（我方全部、双方公开区、对方明牌）。
//  · 类型缩写（对方的操作）展开成完整名；行动方按玩家 id：本地发出的动作（action_id < 0）的玩家是我方，
//    读不到时按回合开始动作的 side 认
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

static TrackerView make_tracker_view(const Snapshot& raw, int deck_top = TOP_UNKNOWN,
                                     const DeckWatch* watch = nullptr) {
    TrackerView v;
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
        if (opp_hand_shown(c)) v.opp_hand_revealed.push_back({c.id, c.name, -1});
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
        // 流星的复制：游戏在攻击结算之后（OnAfterAttack）取 getTotalAttack / getTotalDefense（结算后的身材，
        // 已计入反击伤害）×2 写到新复制上
        // （字节码实测），这里直接读复制的身材，不自己推算。翻倍前的身材是公开的，所以不算泄露
        // 先查权威 DeckCardIDs（元素带卡牌表里的身材）：刚生成的复制可能还没映射到牌库区；再查牌库区
        auto stats_of = [&](int side, int32_t id) {
            auto take = [&](const ZoneCard& c) {
                if (c.id != id || c.max_attack < 0 || c.max_defense <= 0) return false;
                v.deck_stats[id] = {c.max_attack, c.max_defense};
                return true;
            };
            for (const auto& c : (side == v.mine ? my_ids : opp_ids)) if (take(c)) return;
            for (const auto& c : raw.zones[side][LOC_DECK]) if (take(c)) return;
        };
        for (const auto& c : my_ids) if (deck_stats_public(c.name)) stats_of(v.mine, c.id);
        for (const auto& c : raw.zones[v.mine][LOC_DECK]) if (deck_stats_public(c.name)) stats_of(v.mine, c.id);
        for (const auto* lst : {&v.opp_deck_shuffled, &v.opp_deck_placed, &v.opp_deck_revealed})
            for (const auto& kc : *lst) if (deck_stats_public(kc.name)) stats_of(v.opp, kc.id);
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

// ------------------------------------------------------------ match tracker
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
struct KnownRow { int section; int pos; int32_t id; std::string name; int why; std::string src = "";
                  int atk = -1, def = -1; int how = -1; bool exact = false; };   // how / exact：src 的归因方式（GenHow；-1 = 无）   // atk/def：牌库里的身材（只有 TrackerView.deck_stats 里的牌）   // name 为空 = 未知卡牌；src = 衍生来源卡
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
    {"card_event_hit_the_drop_point", CMT_DEPLOY, 0},
    {"card_event_evasive_action", CMT_DEPLOY, CMC_NOT_HIDDEN | CMC_DEPLOY_ABL},
    {"card_event_close_call", CMT_DEPLOY, CMC_NOT_HIDDEN | CMC_TGT_UNIT}, {"card_event_close_call", CMT_ORDER, CMC_TGT_UNIT},
    {"card_event_missing", CMT_MOVE_FRONT, 0},             {"card_event_envelop", CMT_MOVE_FRONT, 0},
    {"card_event_unexpected_resistance", CMT_MOVE_FRONT, 0}, {"card_event_hold_the_line", CMT_MOVE_FRONT, 0},
    {"card_event_enemy_spotted", CMT_OCCUPY, 0},
    {"card_event_scatter_tactics", CMT_ATTACK, 0},         {"card_event_entrapment", CMT_ATTACK, 0},
    {"card_event_air_defense", CMT_ATTACK, 0},             {"card_event_sniped", CMT_ATTACK, 0},
    {"card_event_merchant_navy", CMT_ATTACK, 0},           {"card_event_friendly_fire_fin", CMT_ATTACK, 0},
    {"card_event_against_the_odds", CMT_ATTACK, 0},        {"card_event_cold_trap", CMT_ATTACK, CMC_ROOM},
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
    // 直布罗陀巨岩（第 1 段开发的是对方卡组里的牌）得到的牌，说明那时对方牌库里有同名的牌。
    // 一次出牌一条观察：记下当时对方牌库的 id（只有 id）；复制按我方衍生牌的来源（my_src）认，卡名本来可见
    struct IntelObs { std::string src; int turn; std::vector<int32_t> deck; std::map<int32_t, std::string> copies; };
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
        dead.clear(); dead_ids[0].clear(); dead_ids[1].clear(); attach_turn = -1;
        dr_grants.clear(); dr_stripped.clear(); dr_board_prev.clear(); dr_pending.clear();
        dr_unresolved.clear(); dr_gen_zero.clear();
        ops_prev.clear(); ops.clear(); ops_unsure.clear();
        cmod.clear(); cost_pending.clear(); cost_notes.clear(); cost_log_done.clear();
        cost_dead_seen[0].clear(); cost_dead_seen[1].clear(); cost_prev_hand.clear(); cost_prev_out.clear();
        opp_hand_mods.clear(); opp_deck_mods.clear(); ohm_log_done.clear(); ohm_dead_seen[0].clear(); ohm_dead_seen[1].clear();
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
    std::map<int32_t, std::pair<int, int>> cm_mine_prev;   // 我方牌 id → {区, attack_count}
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
        std::map<int32_t, std::pair<int, int>> mine;
        for (int l : {LOC_HAND, LOC_HQ, LOC_FRONT, LOC_GRAVE})
            for (const auto& c : s.zones[v.mine][l]) {
                if (is_hq_card(c.name)) continue;
                mine[c.id] = {l, c.attack_count};
                auto pv = cm_mine_prev.find(c.id);
                if (pv == cm_mine_prev.end()) continue;
                const int from = pv->second.first;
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
                    int cost = my_cost_fix(c.id);
                    if (cost < 0) cost = d->cost;
                    unsigned cond = tgt_cond(c.target) & (CMC_TGT_UNIT | CMC_TGT_ANY);
                    if (cost >= 4) cond |= CMC_ORDER_GE4;
                    if (cm_orders == 2) cond |= CMC_SECOND;
                    ev(CMT_ORDER, c.name, cond);
                } else if (from == LOC_HQ && l == LOC_FRONT && unit) {
                    ev(CMT_MOVE_FRONT, c.name, 0);
                    if (cm_front_prev == 0) ev(CMT_OCCUPY, c.name, 0);
                }
                const int a0 = pv->second.second;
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

    // 对方牌库情报。复制：来源为巨人计算机的我方衍生牌（只认指令），来源为直布罗陀巨岩的按 id 顺序每次出牌的第 1 张。
    // 巨人计算机可以重复复制同一张牌，所以一次观察里卡名 X 不论有几张复制，只说明当时对方牌库里至少 1 张 X。
    // 之后扣掉：当时在库的 id 里已有玩家认出是 X 的（公开打出 / 明牌 / 置顶等，已在别处列出）就不再算——那张可能就是被复制的；
    // 当时在库、现在仍在库且卡名未知的 id 没有了也不算。同名牌跨多次观察也只算 1 张（可能是同一张牌被看到两次）
    void track_intel(const TrackerView& v) {
        static const char* COLOSSUS = "card_event_colossus";
        static const char* GIBRALTAR = "card_event_the_rock_of_gibraltar";
        std::map<std::pair<std::string, int>, std::vector<int32_t>> by_play;   // {来源, 回合} → 复制 id（升序）
        for (const auto& [id, m] : my_src) {
            if (m.src.empty()) continue;
            const std::string b = strip_variant(m.src);
            if (b == COLOSSUS || b == GIBRALTAR) by_play[{b, id_gen_turn(id)}].push_back(id);
        }
        for (auto& [o, ob] : intel_obs) ob.copies.clear();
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
                auto nm = seen_names.find(ids[i]);
                if (nm == seen_names.end() || nm->second.empty()) continue;
                if (!gib) {                                       // 巨人计算机只复制指令：不是指令 = 归因错了
                    const CardDetail* d = detail_of(nm->second);
                    if (d && d->type[0] && strcmp(d->type, "指令")) continue;
                }
                auto ok = intel_obs.emplace(std::make_tuple(play_key.first, play_key.second, (int)(i / per)), IntelObs{});
                IntelObs& ob = ok.first->second;
                if (ok.second) { ob.src = play_key.first; ob.turn = play_key.second; ob.deck = v.opp_deck_ids_top_first; }
                ob.copies[ids[i]] = nm->second;
            }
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
    void track_opp_hand_costs(const TrackerView& v, const std::vector<std::pair<int, ZoneCard>>& fresh) {
        const Snapshot& s = v.s;
        std::set<int32_t> hand(v.opp_hand_ids.begin(), v.opp_hand_ids.end());
        const bool pre = frame <= 1;
        // 作用于对方手牌：卡牌归属方是对方且改的是友方牌，或归属方是我方且改的是对手的牌
        auto hits = [&](int owner, const CostRule& r) { return owner >= 0 && (owner == v.opp) != r.enemy && (r.scope & CS_HAND); };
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
        // 打出 / 触发：本帧首次公开（接入那一帧：已在场 / 弃牌区的，当时手里有谁不知道）
        auto hits_deck = [&](int owner, const CostRule& r) { return owner >= 0 && (owner == v.opp) != r.enemy; };
        auto on_play = [&](int side, const std::string& nm) {
            for (const CostRule* r : cost_rules_of(nm)) {
                if ((r->trig == CT_PLAY || r->trig == CT_RANDOM) && hits(side, *r)) add(nm, *r, hand, pre);
                if (r->trig == CT_PLAY && hits_deck(side, *r)) add_deck(nm, *r);
            }
        };
        if (pre) {
            for (int side = 0; side < 2; ++side)
                for (int l : {LOC_HQ, LOC_FRONT, LOC_GRAVE}) for (const auto& c : s.zones[side][l]) on_play(side, c.name);
        } else {
            for (const auto& [side, c] : fresh) on_play(side, c.name);
        }
        for (int k = 0; k < 2; ++k)
            for (int32_t id : s.destroyed[k]) {
                if (!ohm_dead_seen[k].insert(id).second) continue;
                auto nm = seen_names.find(id);
                if (nm == seen_names.end()) continue;
                for (const CostRule* r : cost_rules_of(nm->second)) {
                    if (r->trig == CT_DEATH && hits(k, *r)) add(nm->second, *r, hand, pre);
                    if (r->trig == CT_DEATH && hits_deck(k, *r)) add_deck(nm->second, *r);
                }
            }
        // 战斗日志：选中 1 张（choosecard）/ 亡计抽出（drawcard）/ 打中对方总部（attack / damage）
        std::set<int32_t> opp_hq;
        for (const auto& c : s.zones[v.opp][LOC_HQ]) if (is_hq_card(c.name)) opp_hq.insert(c.id);
        for (const auto& e : s.battle_log) {
            if (ohm_log_done.count(e.idx)) continue;
            auto nm = seen_names.find(e.inst);
            if (nm == seen_names.end()) continue;
            const int owner = e.owner == 1 ? v.mine : e.owner == 0 ? v.opp : -1;
            for (const CostRule* r : cost_rules_of(nm->second)) {
                if (!hits(owner, *r)) continue;
                if ((r->trig == CT_CHOSEN && e.type == "choosecard") || (r->trig == CT_DRAWN && e.type == "drawcard")) {
                    if (e.affected.empty()) continue;            // 结果可能晚几帧写入
                    add(nm->second, *r, in_hand(e.affected), false);
                    ohm_log_done.insert(e.idx);
                } else if (r->trig == CT_HQ_HIT && (e.type == "attack" || e.type == "damage")) {
                    for (int32_t a : e.affected) if (opp_hq.count(a)) { add(nm->second, *r, hand, e.turn < 0); break; }
                    ohm_log_done.insert(e.idx);
                }
            }
        }
        // 离开手牌的牌：打出 / 弃掉后再回来已重置
        for (auto& m : opp_hand_mods)
            for (auto it = m.ids.begin(); it != m.ids.end();) it = hand.count(*it) ? std::next(it) : m.ids.erase(it);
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
            if (r != rev.end()) known.push_back({KNOWN_OPP_DECK, pos, id, r->second->name, WHY_REVEALED});
            else if (p != plc.end())
                known.push_back({KNOWN_OPP_DECK, pos, id,
                                 uncertain(id) ? "" : p->second->name.empty() ? nm : p->second->name, WHY_PLACED});
            else continue;
            listed[id] = true;
        }
        for (const auto& kc : v.opp_deck_revealed)
            if (!listed.count(kc.id)) { known.push_back({KNOWN_OPP_DECK, kc.pos, kc.id, kc.name, WHY_REVEALED}); listed[kc.id] = true; }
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
            known.push_back({KNOWN_OPP_HAND, -1, kc.id, kc.name, WHY_REVEALED});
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
            if (!my_listed.count(kc.id)) { known.push_back({KNOWN_MY_DECK, kc.pos, kc.id, kc.name, WHY_REVEALED}); my_listed[kc.id] = true; }
        for (const auto& kc : v.my_deck_shuffled)
            if (!my_listed.count(kc.id)) known.push_back({KNOWN_MY_DECK, -1, kc.id, kc.name, WHY_SHUFFLED});
        for (auto& k : known) {
            if (k.section == KNOWN_MY_DECK) my_src_of(k);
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
        const Zone& ids = (v.mine == 0) ? s.deck_ids_left : s.deck_ids_right;
        const Zone& deck = ids.empty() ? s.zones[v.mine][LOC_DECK] : ids;
        // 身材公开的牌（流星）按身材分开计数
        // 费用被效果改过的（警察辅助信使队开发的牌费用为 0）与同名原价牌分开计数
        using Key = std::tuple<std::string, std::pair<int, int>, int, std::string>;
        auto stats = [&](int32_t id) { auto it = v.deck_stats.find(id); return it != v.deck_stats.end() ? it->second : std::make_pair(-1, -1); };
        std::map<int32_t, int> cost_of;              // 实例的当前费用（我方牌，本来可见）
        for (const auto& c : s.zones[v.mine][LOC_DECK]) if (c.cost >= 0) cost_of[c.id] = c.cost;
        for (const auto& c : ids) if (c.cost >= 0) cost_of.emplace(c.id, c.cost);   // 还没映射到牌库区的新牌
        auto cost = [&](int32_t id) {
            const int fix = my_cost_fix(id);         // 信使队开发的牌：读到的是卡面花费，实际为 0
            if (fix >= 0) return fix;
            auto it = cost_of.find(id); return it != cost_of.end() ? it->second : -1;
        };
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
// ------------------------------------------------------------------ states
struct HoverInfo { RECT rc; std::wstring tip; };

struct AppState {
    std::mutex mtx;
    // 连接与快照
    std::wstring status = WAITING;
    int status_kind = 0;               // 0 等待 1 连接 2 错误
    std::string status_detail;
    // 连续读数不稳定的帧数：两次读 AllCardsInBattle 结果不同（游戏正在结算动画 / 效果，边读边改）。
    // 单帧不稳定很常见、下一帧就恢复，持续 UNSTABLE_SHOW 帧（约 2 秒）以上才在界面提示
    int unstable_run = 0;
    TrackerView view;                  // 最后一帧（已过滤）
    MatchTracker tracker;              // 本局累计记录
    std::vector<HoverInfo> hovers;     // 卡牌悬停矩形
    // 渲染缓存
    std::map<std::string, Gdiplus::Image*> images;
    std::atomic<bool> stop{false};
    std::atomic<bool> reconnect{false};   // “重新连接”按钮
};
static AppState g_app;
static HWND g_hwnd = nullptr;
static HWND g_tip = nullptr;

// ---------------------------------------------------------------- snapshot io
static std::wstring g_live_dir;     // 快照输出目录：exe 同目录 live（bin/ 时 ../live）
static std::wstring g_assets_dir;   // 初始化于 main：exe 同目录 assets，

static long long unix_ms() {
    FILETIME ft; GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u; u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
    return (long long)((u.QuadPart - 116444736000000000ULL) / 10000ULL);
}

static void write_status_snapshot(const std::string& status, const std::string& message) {
    CreateDirectoryW(g_live_dir.c_str(), nullptr);
    std::ostringstream out;
    out << "{\"schema\":1,\"status\":\"" << status << "\",\"captured_unix_ms\":" << unix_ms()
        << ",\"message\":\"" << message << "\"}";
    std::ofstream f(narrow(g_live_dir) + "\\snapshot.json", std::ios::binary);
    f << out.str();
}

static void write_snapshot() {
    std::lock_guard<std::mutex> lk(g_app.mtx);
    CreateDirectoryW(g_live_dir.c_str(), nullptr);
    const TrackerView& v = g_app.view;
    const Snapshot& s = v.s;
    const MatchTracker& tr = g_app.tracker;
    std::ostringstream out;
    out << "{\"schema\":3,\"mode\":\"tracker\",\"status\":\"" << (s.error.empty() ? "ok" : "error")
        << "\",\"client\":\"" << s.client << "\",\"pid\":" << s.pid
        << ",\"captured_unix_ms\":" << unix_ms()
        << ",\"meta\":{\"local_side\":" << s.local_side << ",\"turn\":" << s.turn
        << ",\"finished\":" << (s.finished ? "true" : "false")
        << ",\"revealed_supported\":" << (s.revealed_supported ? "true" : "false")
        << ",\"spawner_field\":\"" << s.spawner_prop << "\""
        << ",\"spawn_chosen_supported\":" << (s.spawn_chosen_supported ? "true" : "false")
        << ",\"deck_top\":\"" << DECK_TOP_NAMES[v.deck_top] << "\""
        << ",\"origin_baseline\":\"" << (!tr.baseline_set ? "none" : tr.baseline_exact ? "exact" : "approx") << "\""
        << ",\"reserve_mode\":" << (tr.reserve_mode ? "true" : "false")
        << "},\"opponent\":{\"hand_count\":" << v.opp_hand_count
        << ",\"deck_count\":" << v.opp_deck_count << "},\"zones\":{";
    auto emit_zone = [&](const Zone& z) {
        out << "[";
        bool f = true;
        for (const auto& c : z) {
            if (!f) out << ",";
            f = false;
            out << "{\"id\":" << c.id << ",\"name\":\"" << c.name << "\"";
            if (c.slot >= 0) out << ",\"slot\":" << c.slot;
            out << "}";
        }
        out << "]";
    };
    // 场上（总部/前线）不再输出：记牌器只给手牌 / 牌库 / 弃牌区
    for (int k = 0; k < 2; ++k) {
        int side = (k == 0) ? v.mine : v.opp;
        if (k) out << ",";
        out << "\"" << (k == 0 ? "mine" : "opponent") << "\":{";
        bool first = true;
        for (int l : {LOC_HAND, LOC_DECK, LOC_GRAVE}) {
            if (s.zones[side][l].empty()) continue;
            if (!first) out << ",";
            first = false;
            out << "\"" << LOC_NAMES[l] << "\":";
            emit_zone(s.zones[side][l]);
        }
        out << "}";
    }
    out << "},\"tracker\":{\"my_deck_total\":" << tr.my_deck_total << ",\"my_deck\":[";
    for (size_t i = 0; i < tr.my_deck.size(); ++i) {
        const auto& e = tr.my_deck[i];
        out << (i ? "," : "") << "{\"name\":\"" << e.name << "\",\"count\":" << e.count
            << ",\"shuffled_in\":" << e.shuffled;
        if (e.cost >= 0) out << ",\"cost\":" << e.cost;
        if (e.gen) {
            static const char* SRC_BY[5] = {"time_window", "play_order", "spawner_field", "spawn_timing", "convert"};
            out << ",\"generated\":true,\"source\":\"" << e.src << "\",\"source_exact\":" << (e.exact ? "true" : "false")
                << ",\"source_by\":\"" << (e.how >= 0 && e.how < 5 ? SRC_BY[e.how] : "") << "\"";
        }
        if (e.atk >= 0) out << ",\"attack\":" << e.atk << ",\"defense\":" << e.def;
        out << "}";
    }
    static const char* SECTION_NAMES[3] = {"opponent_deck", "opponent_hand", "my_deck"};
    out << "],\"known\":[";
    for (size_t i = 0; i < tr.known.size(); ++i) {
        const auto& k = tr.known[i];
        out << (i ? "," : "") << "{\"where\":\"" << SECTION_NAMES[k.section] << "\",\"id\":" << k.id
            << ",\"name\":\"" << k.name << "\",\"pos_from_top\":" << k.pos
            << ",\"why\":\"" << WHY_NAMES[k.why] << "\"}";
    }
    out << "],\"opponent_played\":[";
    for (size_t i = 0; i < tr.opp_groups.size(); ++i) {
        const auto& gp = tr.opp_groups[i];
        out << (i ? "," : "") << "{\"name\":\"" << gp.name << "\",\"first_turn\":" << gp.first_turn
            << ",\"copies\":" << gp.copies << ",\"last_origin\":\"" << ORIGIN_NAMES[gp.last_origin] << "\""
            << ",\"from_deck\":" << gp.from_deck
            << ",\"generated\":" << gp.generated << ",\"origin_unknown\":" << gp.unknown
            << ",\"now\":{\"board\":" << gp.on_board << ",\"discard\":" << gp.in_grave
            << ",\"hand\":" << gp.in_hand << ",\"deck\":" << gp.in_deck << ",\"gone\":" << gp.gone
            << "},\"cards\":[";
        for (size_t j = 0; j < gp.recs.size(); ++j) {
            const PlayedCopy& p = tr.opp_copies[gp.recs[j]];
            out << (j ? "," : "") << "{\"id\":" << p.id << ",\"first_turn\":" << p.first_turn
                << ",\"origin\":\"" << ORIGIN_NAMES[p.origin] << "\",\"now\":\""
                << (p.loc_now < 0 ? "gone" : LOC_NAMES[p.loc_now]) << "\"}";
        }
        out << "]}";
    }
    out << "],\"opponent_generated\":[";
    for (size_t i = 0; i < tr.gen_hints.size(); ++i) {
        const auto& h = tr.gen_hints[i];
        static const char* HOW_NAMES[5] = {"time_window", "play_order", "spawner_field", "spawn_timing", "convert"};
        out << (i ? "," : "") << "{\"id\":" << h.id << ",\"source\":\"" << h.src << "\",\"source_exact\":"
            << (h.exact ? "true" : "false") << ",\"source_by\":\"" << HOW_NAMES[h.how] << "\",\"turn\":" << h.turn
            << ",\"where\":\"" << LOC_NAMES[h.where] << "\",\"name\":\"" << h.name
            << "\",\"weather\":\"" << WX_KEYS[h.wx] << "\"}";
    }
    out << "]}}";
    std::ofstream f(narrow(g_live_dir) + "\\snapshot.json", std::ios::binary);
    f << out.str();
}

// ------------------------------------------------------------ match recorder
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
                int cost = -1; };                                           // 我方牌的当前费用（kredits）
    std::wstring dir;                          // 输出目录；空 = 只写 capture（自检用）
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
    std::map<int32_t, int> act_wait;            // 自己最新的一条操作还没有子动作：已等的帧数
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
                           c.attack_count, c.target, fix >= 0 ? fix : c.cost};
            }
        for (const auto& c : (v.mine == 0 ? s.deck_ids_left : s.deck_ids_right))
            if (!m.count(c.id)) m[c.id] = {0, LOC_DECK, c.name, -1};
        for (int l : {LOC_HQ, LOC_FRONT, LOC_GRAVE})
            for (const auto& c : s.zones[v.opp][l])
                m[c.id] = {1, l, c.name, l == LOC_GRAVE ? -1 : c.slot, c.max_attack, c.max_defense, c.attack_count, c.target};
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
                } else if (side == 0) r += ",\"cost\":" + num(c.cost);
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
            file.open(path, std::ios::binary | std::ios::app);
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
        act_out.clear(); act_wait.clear(); act_pre.clear(); act_started = false; act_gap.clear(); act_attack_seen.clear();
        opp_deck_out = false;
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
        SYSTEMTIME st; GetLocalTime(&st);
        char stamp[32], iso[32];
        snprintf(stamp, sizeof stamp, "%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        snprintf(iso, sizeof iso, "%04d-%02d-%02dT%02d:%02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        if (!dir.empty() && !resumed) {
            CreateDirectoryW(dir.c_str(), nullptr);
            std::wstring path = dir + L"\\" + widen(stamp) + L".jsonl";   // 同一秒里开了两局：加序号，不写进别的局
            for (int k = 2; GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES && k < 100; ++k)
                path = dir + L"\\" + widen(stamp) + L"-" + std::to_wstring(k) + L".jsonl";
            file.open(path, std::ios::binary | std::ios::app);
        }
        state = visible(v, tr);
        if (!resumed) {
        std::ostringstream o;
        o << "{\"type\":\"header\",\"schema\":3,\"client\":" << qs(s.client) << ",\"start\":\"" << iso
          << "\",\"start_unix_ms\":" << start_ms << ",\"pid\":" << s.pid << ",\"match_key\":\"" << key_hex(s.match_key)
          << "\",\"game_build\":" << qs(s.exe_digest.substr(0, 16)) << ",\"card_data\":" << qs(kCardDataHash)
          << ",\"mode\":{\"selected\":" << (s.game_mode >= 0 ? std::to_string(s.game_mode) : "null")
          << ",\"name\":" << qs(game_mode_key(s.game_mode, tr.reserve_mode))
          << ",\"reserve\":" << (tr.reserve_mode ? "true" : "false") << ",\"raw\":" << qs(s.mode_raw) << "}"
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
            if (e.kind.empty() && e.amount == 0) continue;          // 读到正在写入的队列元素（全 0），丢弃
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
    static const long long DISCONNECT_GRACE_MS = 60000;
    void on_disconnect(const MatchTracker* tr) {
        if (!enabled || !open) return;
        long long now = unix_ms();
        if (!disc_ms) disc_ms = now;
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
    void action_events(const TrackerView& v) {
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
            // 自己的操作先进数组，服务器结算的子动作稍后才补上：最新一条还没有子动作时等几帧
            if (a.subs.empty() && a.action_id < 0 && k + 1 == n && !first && ++act_wait[a.idx] < LOG_SETTLE) continue;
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
                std::string nm = visible_target(state, id);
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
        if (disc_ms && open) {
            if (!v.in_match && unix_ms() - disc_ms < DISCONNECT_GRACE_MS) return;   // 重连后的过渡帧
            if (v.in_match && s.match_key == key) {
                char b[32]; snprintf(b, sizeof b, "%.2f", (unix_ms() - disc_ms) / 1000.0);
                emit(head("gap", s.turn) + ",\"kind\":\"disconnect\",\"seconds\":" + b + "}");   // 断开期间的变化会在下一帧作为普通事件补出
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
            o << ",\"origin\":\"" << origin_of(tr, side, id) << "\"";
            if (id_generated(id)) o << ",\"gen_turn\":" << id_gen_turn(id);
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
        action_events(v);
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

// --demo：布局预览（原版“示例布局”同义）——用合成对局数据填充界面，不连接游戏
static void fill_demo() {
    auto deck_of = [](int from, int n, const char* nm) { Zone z; for (int k = 0; k < n; ++k) z.push_back({from + k, nm, k, false}); return z; };
    Snapshot f; f.local_side = 0; f.match_key = 0xD3; f.turn = 1; f.client = "steam"; f.pid = 4242;
    f.revealed_supported = true;
    f.main_faction[0] = f.main_faction[1] = 1;                // 双方主国德国（对方盟国苏联：打出“弹幕”后才标注）
    f.deck_ids_right = deck_of(200, 30, "");
    f.zones[1][LOC_HAND] = {{240, "", 0, true}, {241, "", 1, true}, {242, "", 2, true}, {243, "", 3, true}};
    f.deck_ids_left = {{101, "card_unit_panzer_iii_f", 0, false}, {102, "card_unit_panzer_iii_f", 1, false},
                       {103, "card_event_blackout", 2, false}, {104, "card_unit_ju_87_stuka", 3, false},
                       {105, "card_unit_ju_87_stuka", 4, false}, {106, "card_event_barrage", 5, false},
                       {107, "card_unit_panzer_38_t", 6, false}, {108, "card_event_ambush", 7, false},
                       {109, "card_unit_panzer_ii_c", 8, false}, {110, "card_unit_panzer_ii_c", 9, false},
                       {111, "card_event_fog_of_war", 10, false}};
    DeckWatch w; w.top = TOP_FRONT; w.front_votes = 2;      // 演示：方向视为已识别
    auto step = [&] { w.observe(f); TrackerView v = make_tracker_view(f, w.top, &w); g_app.tracker.update(v); g_app.view = v; };
    step();
    f.turn = 7;
    f.zones[0][LOC_HAND] = {{101, "card_unit_panzer_iii_f", 0, true}, {103, "card_event_blackout", 1, true},
                            {109, "card_unit_panzer_ii_c", 2, true}, {111, "card_event_fog_of_war", 3, true},
                            {108, "card_event_ambush", 4, true}};
    f.deck_ids_left.erase(f.deck_ids_left.begin(), f.deck_ids_left.begin() + 2);
    f.zones[1][LOC_HQ] = {{201, "card_unit_45mm_anti_tank_gun", 2, true},    // 支援线火炮（盟国苏联）：远程可打总部
                          {204, "card_unit_panzer_iii_g_desert", 0, true}, {206, "card_unit_ju_87_b2", 1, true}};
    f.zones[1][LOC_FRONT] = {{205, "card_unit_panzer_iii_g_desert", 0, true}, {900, "card_unit_panzer_i_brothers", 1, true}};
    f.zones[1][LOC_GRAVE] = {{207, "card_event_barrage", 0, true}, {901, "card_event_ambush", 1, true},
                             {208, "card_unit_panzer_35_t", 2, true}};
    f.zones[1][LOC_HAND] = {{240, "", 0, true}, {241, "", 1, true}, {209, "card_event_blackout", 2, true, true},
                            {902, "card_unit_panzer_i_brothers", 3, true}};
    f.deck_ids_right = deck_of(210, 20, "");
    step();
    // 本方效果：把对方场上的斯图卡、对方一张未知手牌、以及一张新生成的二号坦克放到对方牌库顶；
    // 另把一张战争迷雾放到我方牌库顶
    f.zones[1][LOC_FRONT].pop_back();                       // 衍生单位被弹回手牌
    f.zones[1][LOC_HAND].push_back({900, "card_unit_panzer_i_brothers", 4, true});
    f.zones[1][LOC_HQ].pop_back();
    f.zones[1][LOC_HAND].erase(f.zones[1][LOC_HAND].begin() + 1);   // 241 离开手牌
    f.deck_ids_right.insert(f.deck_ids_right.begin(), {ZoneCard{950, "card_unit_panzer_ii_a", 0, false},
                                                       ZoneCard{206, "card_unit_ju_87_b2", 1, false},
                                                       ZoneCard{241, "card_event_barrage", 2, false}});
    f.deck_ids_left.insert(f.deck_ids_left.begin(), ZoneCard{120, "card_event_fog_of_war", 0, false});
    step();
    // 洗入：对方牌库中段洗入 3 张抵抗 + 1 张衍生卡；我方牌库洗入 2 张
    {
        Zone& od = f.deck_ids_right;
        od.insert(od.begin() + 6, ZoneCard{8001, "card_event_unexpected_resistance", 0, false});
        od.insert(od.begin() + 11, ZoneCard{8002, "card_event_unexpected_resistance", 0, false});
        od.insert(od.begin() + 15, ZoneCard{8003, "card_event_unexpected_resistance", 0, false});
        od.insert(od.begin() + 9, ZoneCard{8004, "card_unit_resistance_fighter", 0, false});
        Zone& md = f.deck_ids_left;
        md.insert(md.begin() + 4, ZoneCard{8005, "card_event_arming_resistance", 0, false});
        md.insert(md.begin() + 7, ZoneCard{8006, "card_event_arming_resistance", 0, false});
        // 流星攻击单位、结算后剩 3-1 → 移除，按结算后身材翻倍（6-2）的复制只加入其拥有者（友方）的卡组。
        // 演示里我方、对方各有一张自己的流星攻击过，所以各自卡组里各有一张自己的复制：牌库里按身材显示
        ZoneCard m1{8007, "card_unit_meteor", 0, false}; m1.max_attack = 6; m1.max_defense = 2;
        ZoneCard m2 = m1; m2.id = 8008;
        md.insert(md.begin() + 5, m1); f.zones[0][LOC_DECK].push_back(m1);
        od.insert(od.begin() + 12, m2); f.zones[1][LOC_DECK].push_back(m2);
        f.turn = 8;
        f.zones[1][LOC_GRAVE].push_back({210 + 25, "card_event_blitzkrieg", 3, true});
        f.zones[1][LOC_GRAVE].push_back({903, "card_event_air_superiority", 4, true});
        f.zones[1][LOC_FRONT].push_back({904, "card_unit_panzer_ii_a", 2, true});
        f.zones[1][LOC_FRONT].push_back({905, "card_unit_panzer_ii_a", 3, true});
        f.slots_lost[1] = 1;                                   // 对方失去 1 个指挥点槽
        f.fatigue[0] = 1; f.fatigue[1] = 2;                    // 下一次疲劳伤害：我方 1、对方 2（对方受过 1 次）
    }
    step();
    // 衍生：对方使用美国气象局（预报 → 天气牌进手）、警察辅助信使队（开发 → 进牌库）、激怒（开发“惩戒”进手）
    f.turn = 9;
    f.zones[1][LOC_GRAVE].push_back({980, "card_event_us_weather_bureau", 5, true});
    f.zones[1][LOC_HAND].push_back({9001, "card_event_storm3_tropical_storm2", 5, false});
    step();
    f.zones[1][LOC_GRAVE].push_back({982, "card_event_pams", 6, true});
    f.deck_ids_right.insert(f.deck_ids_right.begin() + 8, ZoneCard{9002, "card_event_dilemma", 0, false});
    step();
    f.zones[1][LOC_GRAVE].push_back({984, "card_event_retribution", 7, true});
    f.zones[1][LOC_HAND].push_back({9003, "card_event_retribution1", 6, false});
    step();
    // 亡计 / 起义：我方打出远大目标（场上单位获得“亡计：抽 1 张牌”），之后两个单位被消灭（其一为波兰单位）；
    // 我方手里有步兵第七十三联队和起义
    f.turn = 10;
    f.zones[0][LOC_HQ] = {{130, "card_unit_573rd_rifles", 0, true}, {131, "card_unit_12th_uan", 1, true}};
    step();
    f.zones[0][LOC_GRAVE] = {{132, "card_event_greater_purpose", 0, true}};
    step();
    f.turn = 11;
    f.zones[0][LOC_HQ].clear();
    f.zones[0][LOC_GRAVE].push_back({130, "card_unit_573rd_rifles", 1, true});
    f.zones[0][LOC_GRAVE].push_back({131, "card_unit_12th_uan", 2, true});
    f.destroyed[0] = {130, 131};
    f.zones[0][LOC_HAND].push_back({133, "card_unit_73rd_infantry_regiment", 5, true});
    f.zones[0][LOC_HAND].push_back({134, "card_event_uprising", 6, true});
    step();
    // 上一个阵亡 / 乌拉尔类：我方手里有 KV-85、乌拉尔工厂、改装，场上有三个坦克
    f.zones[0][LOC_HAND].push_back({135, "card_unit_kv_85", 7, true});
    f.zones[0][LOC_HAND].push_back({136, "card_event_ural_factories", 8, true});
    f.zones[0][LOC_HAND].push_back({140, "card_event_refit", 9, true});
    f.zones[0][LOC_HQ] = {{139, "card_unit_king_tiger_ii", 0, true},    // 虎王 12 费 +1：衍生池不合法
                          {137, "card_unit_su_76", 1, true}, {138, "card_unit_panzer_iii_f", 2, true}};
    f.zones[1][LOC_HQ].push_back({907, "card_unit_ju_87_b2", 2, true});
    step();
    // 对方：先一个坦克、后一个轰炸机被消灭（上一个单位是空军，上一个陆军另起一行）
    f.zones[1][LOC_FRONT].pop_back();
    f.zones[1][LOC_HQ].pop_back();
    f.zones[1][LOC_GRAVE].push_back({905, "card_unit_panzer_ii_a", 8, true});
    f.zones[1][LOC_GRAVE].push_back({907, "card_unit_ju_87_b2", 9, true});
    f.destroyed[1] = {905, 907};
    step();
    // 坟场：我方打出女武神的骑行、对方打出统治天空（都是使敌方总部获得能力 → 持续生效）；对方暴风雪是限时效果，不提示
    f.zones[0][LOC_GRAVE].push_back({141, "card_event_ride_of_the_valkyries", 3, true});
    f.zones[1][LOC_GRAVE].push_back({908, "card_event_snowstorm", 10, true});
    f.zones[1][LOC_GRAVE].push_back({909, "card_event_rule_the_skies", 11, true});
    step();
    // 对方牌库情报：我方打出巨人计算机，对方卡组里 3 张指令的复制洗入我方卡组 → 那时对方牌库里有这几张
    f.turn = 12;
    step();
    f.zones[0][LOC_GRAVE].push_back({142, "card_event_colossus", 4, true});
    step();
    {
        Zone& md = f.deck_ids_left;
        md.insert(md.begin() + 2, ZoneCard{12001, "card_event_blitzkrieg", 0, false});
        md.insert(md.begin() + 4, ZoneCard{12002, "card_event_air_superiority", 0, false});
        md.insert(md.begin() + 6, ZoneCard{12003, "card_event_blitzkrieg", 0, false});
    }
    step();
    // 我方主动声呐：对方当时手里的牌 +3（对方手牌条底部提示）
    f.zones[0][LOC_GRAVE].push_back({143, "card_event_active_sonar", 5, true});
    step();
    // 我方回合，对方剩 5 费：反制提示列出对方（德国）手里可能有、5 费够触发的反制（声呐 +3 后）
    f.local_turn = 1; f.ui_kredits_enemy = 5;
    step();
    // 我方部署三号坦克 F 型，对方 5 费没有反制触发 → 部署类反制（声呐后最高 5 费以内的）本回合排除
    {
        auto& h = f.zones[0][LOC_HAND];
        auto it = std::find_if(h.begin(), h.end(), [](const ZoneCard& c) { return c.id == 101; });
        if (it != h.end()) { ZoneCard c = *it; h.erase(it); c.slot = 3; f.zones[0][LOC_HQ].push_back(c); }
        for (int i = 0; i < 14; ++i) step();
    }
    g_app.status =L"已连接 · steam 客户端"; g_app.status_kind = 1;
}

// ------------------------------------------------------------ arena ratings
// 竞技场评分（B-030）：给竞技场卡池（kDraftPool）的卡打分，按“这是选到的第几张”分区间：
//   ratings: [{"range": [A, B], "rating": C}] = 选第 A~B 张（含两端）这张卡时评分为 C。
// 本地存 live/arena_ratings.json；导入 / 导出同一格式（完整定义见 docs/ARENA_RATINGS.md）：assets/arena_pool.json 的格式
// （meta + cards[{id, name, rarity, nations}]）每张卡多一个 ratings 字段。导入时按 id 认卡，没有 id 时按中文卡名（卡池内唯一）；
// 区间键也接受 "rage"；只有 rating 没有 range = 不区分张数（[1, 上限]）。
// 张数上限按稀有度（arena_max_copies）：精英 1、特殊 2、限定 3、标准 4；所有入口（界面输入、导入、读本地文件）都截到上限内。
// 仅 UI 线程读写（自检除外）。
struct ArenaRange { int lo = 1, hi = 1; double rating = 0; };
using ArenaRatings = std::map<std::string, std::vector<ArenaRange>>;   // 卡牌内部名 → 区间（按 lo 排序）
static ArenaRatings g_arena;
static const int ARENA_MAX_RANGES = 8;                                 // 每张卡最多几个区间（界面按钮编号用）
static const char* const kNationKeys[11] = {"", "germany", "britain", "japan", "soviet", "usa", "france", "italy",
                                            "poland", "finland", "anzac"};   // EFactionEnum 1..10 = DraftCard.nations 的位
static const wchar_t* const kNationZh[11] = {L"全部", L"德国", L"英国", L"日本", L"苏联", L"美国", L"法国", L"意大利",
                                             L"波兰", L"芬兰", L"澳新"};
static const char* const kRarityKeys[5] = {"", "Standard", "Limited", "Special", "Elite"};   // DraftCard.rarity 1..4
static const wchar_t* const kRarityZh[5] = {L"全部", L"标准", L"限定", L"特殊", L"精英"};
static const int kRarityMaxCopies[5] = {4, 4, 3, 2, 1};                // 一副竞技场卡组里同名卡的张数上限（按稀有度）
// 国家评分（选牌提示在选总部那一轮用）：存在同一张评分表里，键为 "nation:<国家>"（kNationKeys），只有一个区间 [1, 1]；
// 文件里是单独的 nations 段（docs/ARENA_RATINGS.md）
static bool arena_is_nation(const std::string& id) { return id.rfind("nation:", 0) == 0; }
static std::string arena_nation_id(int n) { return std::string("nation:") + kNationKeys[n]; }
static int arena_nation_of_id(const std::string& id) {
    if (!arena_is_nation(id)) return 0;
    for (int n = 1; n <= 10; ++n) if (id.compare(7, std::string::npos, kNationKeys[n]) == 0) return n;
    return 0;
}
// 这张卡最多能选几张：按竞技场卡池里的稀有度；不在卡池（稀有度未知）时按标准卡的 4 张；国家评分 1
static int arena_max_copies(const std::string& id) {
    if (arena_is_nation(id)) return 1;
    const DraftCard* d = draft_of(id);
    return d && d->rarity >= 1 && d->rarity <= 4 ? kRarityMaxCopies[d->rarity] : kRarityMaxCopies[1];
}
// 只有一个区间且覆盖全部张数 = “不区分张数”的评分（快速评分写出的就是这种）
static bool arena_is_flat(const std::vector<ArenaRange>& v, int maxc) {
    return v.size() == 1 && v[0].lo == 1 && v[0].hi >= maxc;
}

static void arena_sort(std::vector<ArenaRange>& v) {
    std::stable_sort(v.begin(), v.end(), [](const ArenaRange& a, const ArenaRange& b) { return a.lo < b.lo; });
}
// 区间有重叠时返回提示（区间本身总是 1 <= lo <= hi <= arena_max_copies）；没问题返回空
static std::wstring arena_overlap(const std::vector<ArenaRange>& v) {
    std::vector<ArenaRange> s = v;
    arena_sort(s);
    for (size_t k = 1; k < s.size(); ++k)
        if (s[k].lo <= s[k - 1].hi)
            return L"区间重叠：第 " + std::to_wstring(s[k].lo) + L" 张同时落在两个区间里（按靠前的区间计分）";
    return L"";
}
// 第 n 张（从 1 起）这张卡的评分；没有覆盖 n 的区间返回 false。选卡提示用
static bool arena_rating_of(const ArenaRatings& m, const std::string& id, int n, double& out) {
    auto it = m.find(id);
    if (it == m.end()) return false;
    for (const auto& r : it->second) if (n >= r.lo && n <= r.hi) { out = r.rating; return true; }
    return false;
}
static std::string arena_num(double d) {
    char b[32];
    snprintf(b, sizeof(b), "%.6g", d);
    return b;
}

// ---- 竞技场选牌提示（B-033）：本轮每个候选按“再选它是第几张”（已选张数 + 1）取各启用评分方案的评分（一个方案一列）。
// 读取层给的是选牌界面上本来就看得到的候选与已选的牌（Snapshot.draft），不涉及对局
struct DraftScore {
    bool rated = false;        // 第 nth 张在这个方案里有评分
    bool best = false;         // 这个方案里本轮最高分（至少两个候选有评分且分数不全相同时才标）
    double rating = 0;
};
struct DraftPick {
    std::string card;          // 内部卡名；空 = 读不出
    int nth = 1, max = 4;      // 再选它是第几张 / 张数上限（稀有度）
    int copies = 1;            // 这次选它得到几张（“×2”的候选）
    // 评分取哪一张：选完后手里是第几张（nth + copies - 1，超过上限按上限）。评分是张数的分段函数，不累加
    int kth() const { return std::min(nth + std::max(1, copies) - 1, max); }
    int nation = 0;            // 总部（选国家那一轮）：EFactionEnum，评分取该国家的国家评分
    float cx = -1, cy = -1, w = 0, h = 0;   // 卡牌在画面上的矩形（视口比例，见 DraftOption）；cx < 0 = 未知
    bool full = false;         // 已选满上限（游戏里一般不会再给出）
    bool top = false;          // 每个标出了最高分的方案里它都是最高分（整行强调）
    std::vector<DraftScore> sc;    // 每个启用的评分方案一项（顺序同 DraftHint.cols）
};
struct DraftHint {
    bool active = false;       // 在选牌界面且读到了候选
    std::vector<DraftPick> opts;   // 按界面位置 A / B / C …
    std::vector<std::wstring> cols;   // 启用的评分方案（列名）
    int picked = 0;            // 已选张数
    bool picked_known = false; // 读到了已选的牌（否则 nth 都按第 1 张算）
};
// 总部卡（选国家那一轮的候选）的国家（kHqNations）；不是总部 / 不认得返回 0
static int draft_hq_nation(const std::string& id) {
    if (!is_hq_card(id)) return 0;
    const int n = hq_nation_of(id);
    return n >= 1 && n <= 10 ? n : 0;
}
// sets：每个启用方案的评分（nullptr = 读不到，整列未评分）
static DraftHint draft_hint(const DraftState& ds, const std::vector<const ArenaRatings*>& sets) {
    DraftHint h;
    if (!ds.found || ds.options.empty()) return h;
    h.active = true;
    h.picked = ds.picked_total;
    h.picked_known = ds.picked_supported;
    for (const auto& o : ds.options) {
        DraftPick p;
        p.card = o.name;
        p.sc.resize(sets.size());
        if (!o.name.empty()) {
            auto it = ds.picked.find(o.name);
            p.nth = (it == ds.picked.end() ? 0 : it->second) + 1;
            p.max = arena_max_copies(o.name);
            p.full = p.nth > p.max;
            p.copies = std::max(1, o.copies);
            p.nation = draft_hq_nation(o.name);
            const std::string base = strip_variant(o.name);
            for (size_t c = 0; c < sets.size() && !p.full; ++c) {
                if (!sets[c]) continue;
                DraftScore& x = p.sc[c];
                if (p.nation) { x.rated = arena_rating_of(*sets[c], arena_nation_id(p.nation), 1, x.rating); continue; }
                const int k = p.kth();                // 评分是张数的分段函数：选完后手里是第 k 张，就取第 k 张的分
                x.rated = arena_rating_of(*sets[c], o.name, k, x.rating);
                if (!x.rated && base != o.name) x.rated = arena_rating_of(*sets[c], base, k, x.rating);
            }
        }
        p.cx = o.cx; p.cy = o.cy; p.w = o.w; p.h = o.h;
        h.opts.push_back(p);
    }
    bool any_best = false;
    for (size_t c = 0; c < sets.size(); ++c) {
        int rated = 0;
        double hi = 0, lo = 0;
        for (const auto& p : h.opts) {
            if (!p.sc[c].rated) continue;
            hi = rated ? std::max(hi, p.sc[c].rating) : p.sc[c].rating;
            lo = rated ? std::min(lo, p.sc[c].rating) : p.sc[c].rating;
            ++rated;
        }
        if (rated < 2 || hi <= lo) continue;
        any_best = true;
        for (auto& p : h.opts) p.sc[c].best = p.sc[c].rated && p.sc[c].rating >= hi;
    }
    for (auto& p : h.opts) {
        p.top = any_best;
        for (size_t c = 0; c < sets.size(); ++c) {
            bool col_has_best = false;
            for (const auto& q : h.opts) col_has_best = col_has_best || q.sc[c].best;
            if (col_has_best && !p.sc[c].best) p.top = false;
        }
    }
    return h;
}
// 演示 / 测试用的一轮选牌（--render-overlay-png ... draft、--overlay-test）：已选过一张 Pak 36，第三个候选没有评分
static DraftState demo_draft(ArenaRatings& m) {
    m["card_unit_tiger_i_e"] = {{1, 1, 8.5}};
    m["card_unit_pak_36"] = {{1, 1, 7}, {2, 4, 4.5}};
    DraftState d;
    d.supported = d.found = d.picked_supported = true;
    d.can_pick = 1;
    d.total = 40;
    d.options = {{"card_unit_tiger_i_e", 0}, {"card_unit_pak_36", 1}, {"card_event_aans", 2}};
    // 画面位置取自一次实测（3120×1939 的选牌界面）：三张候选横排在画面左侧，右边是卡组栏
    const float xs[3] = {0.1955f, 0.3882f, 0.5809f};
    for (int k = 0; k < 3; ++k) { d.options[(size_t)k].cx = xs[k]; d.options[(size_t)k].cy = 0.4825f; d.options[(size_t)k].w = 0.1435f; d.options[(size_t)k].h = 0.3265f; }
    d.options[2].copies = 2;
    d.picked = {{"card_unit_pak_36", 1}};
    d.picked_total = 1;
    return d;
}

// ---- 最小 JSON 解析（只用于评分文件）：对象 / 数组 / 字符串（含 \u 转义，转 UTF-8）/ 数字 / true false null
struct JVal {
    enum Type { NUL, BOOL, NUM, STR, ARR, OBJ } t = NUL;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<JVal> items;          // ARR 的元素；OBJ 的值（与 keys 对应）
    std::vector<std::string> keys;    // OBJ 的键
    const JVal* get(const char* k) const {
        if (t != OBJ) return nullptr;
        for (size_t i = 0; i < keys.size(); ++i) if (keys[i] == k) return &items[i];
        return nullptr;
    }
};
struct JParser {
    const char* p;
    const char* e;
    std::string err;
    int depth = 0;
    void ws() { while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p; }
    bool fail(const char* what) { if (err.empty()) err = what; return false; }
    static void put_utf8(std::string& o, uint32_t c) {
        if (c < 0x80) o += (char)c;
        else if (c < 0x800) { o += (char)(0xC0 | (c >> 6)); o += (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { o += (char)(0xE0 | (c >> 12)); o += (char)(0x80 | ((c >> 6) & 0x3F)); o += (char)(0x80 | (c & 0x3F)); }
        else { o += (char)(0xF0 | (c >> 18)); o += (char)(0x80 | ((c >> 12) & 0x3F)); o += (char)(0x80 | ((c >> 6) & 0x3F));
               o += (char)(0x80 | (c & 0x3F)); }
    }
    bool hex4(uint32_t& c) {
        if (e - p < 4) return false;
        c = 0;
        for (int k = 0; k < 4; ++k, ++p) {
            char h = *p;
            c <<= 4;
            if (h >= '0' && h <= '9') c |= (uint32_t)(h - '0');
            else if (h >= 'a' && h <= 'f') c |= (uint32_t)(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') c |= (uint32_t)(h - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool str(std::string& o) {
        ++p;   // 开头的引号
        while (p < e && *p != '"') {
            if ((unsigned char)*p < 0x20) return fail("字符串里有控制字符");
            if (*p != '\\') { o += *p++; continue; }
            if (++p >= e) break;
            char c = *p++;
            switch (c) {
            case '"': o += '"'; break;
            case '\\': o += '\\'; break;
            case '/': o += '/'; break;
            case 'b': o += '\b'; break;
            case 'f': o += '\f'; break;
            case 'n': o += '\n'; break;
            case 'r': o += '\r'; break;
            case 't': o += '\t'; break;
            case 'u': {
                uint32_t u;
                if (!hex4(u)) return fail("\\u 转义不完整");
                if (u >= 0xD800 && u < 0xDC00 && e - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    const char* save = p;
                    p += 2;
                    uint32_t lo;
                    if (hex4(lo) && lo >= 0xDC00 && lo < 0xE000) u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                    else p = save;
                }
                put_utf8(o, u);
                break;
            }
            default: return fail("未知的转义字符");
            }
        }
        if (p >= e) return fail("字符串没有结束");
        ++p;
        return true;
    }
    bool val(JVal& v) {
        ws();
        if (p >= e) return fail("内容不完整");
        if (++depth > 64) return fail("嵌套太深");
        bool ok = true;
        if (*p == '{') {
            v.t = JVal::OBJ;
            ++p; ws();
            if (p < e && *p == '}') ++p;
            else for (;;) {
                ws();
                if (p >= e || *p != '"') { ok = fail("对象的键应为字符串"); break; }
                std::string k;
                if (!(ok = str(k))) break;
                ws();
                if (p >= e || *p != ':') { ok = fail("缺少冒号"); break; }
                ++p;
                v.keys.push_back(k);
                v.items.emplace_back();
                if (!(ok = val(v.items.back()))) break;
                ws();
                if (p < e && *p == ',') { ++p; continue; }
                if (p < e && *p == '}') { ++p; break; }
                ok = fail("对象缺少逗号或右花括号");
                break;
            }
        } else if (*p == '[') {
            v.t = JVal::ARR;
            ++p; ws();
            if (p < e && *p == ']') ++p;
            else for (;;) {
                v.items.emplace_back();
                if (!(ok = val(v.items.back()))) break;
                ws();
                if (p < e && *p == ',') { ++p; continue; }
                if (p < e && *p == ']') { ++p; break; }
                ok = fail("数组缺少逗号或右方括号");
                break;
            }
        } else if (*p == '"') {
            v.t = JVal::STR;
            ok = str(v.s);
        } else if (e - p >= 4 && !strncmp(p, "true", 4)) { v.t = JVal::BOOL; v.b = true; p += 4; }
        else if (e - p >= 5 && !strncmp(p, "false", 5)) { v.t = JVal::BOOL; p += 5; }
        else if (e - p >= 4 && !strncmp(p, "null", 4)) { p += 4; }
        else if (*p == '-' || (*p >= '0' && *p <= '9')) {
            const char* q = p;
            while (q < e && (strchr("+-.eE", *q) || (*q >= '0' && *q <= '9'))) ++q;
            std::string num(p, q);
            char* end = nullptr;
            v.t = JVal::NUM;
            v.n = strtod(num.c_str(), &end);
            if (!end || *end) ok = fail("数字格式不对");
            p = q;
        } else ok = fail("无法识别的内容");
        --depth;
        return ok;
    }
};
// 解析整个文本；失败时 err 给出原因和大致位置
static bool json_parse(const std::string& text, JVal& out, std::string& err) {
    const char* b = text.data();
    const char* e = b + text.size();
    if (e - b >= 3 && (unsigned char)b[0] == 0xEF && (unsigned char)b[1] == 0xBB && (unsigned char)b[2] == 0xBF) b += 3;
    JParser ps{b, e};
    bool ok = ps.val(out);
    if (ok) { ps.ws(); if (ps.p != e) ok = ps.fail("末尾有多余内容"); }
    if (!ok) {
        int line = 1;
        for (const char* q = b; q < ps.p && q < e; ++q) line += *q == '\n';
        err = ps.err + "（第 " + std::to_string(line) + " 行附近）";
    }
    return ok;
}
static void json_escape(std::string& o, const std::string& s) {
    o += '"';
    for (unsigned char c : s) {
        if (c == '"') o += "\\\"";
        else if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else if (c == '\t') o += "\\t";
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    o += '"';
}

// ---- 评分文件 ↔ ArenaRatings
struct ArenaImportStats {
    int cards = 0;        // 读到评分的卡
    int ranges = 0;       // 读到的区间
    int unknown = 0;      // 对不上卡池的条目（id 不在卡池、卡名找不到或有歧义）
    int bad = 0;          // 格式不对、被跳过的区间
    int over = 0;         // 起始张数超过该卡稀有度上限、被跳过的区间
    int clamped = 0;      // 结束张数超过上限、截到上限的区间
    int outside = 0;      // id 不在当前卡池、但照样保留评分的卡
    int nations = 0;      // 读到评分的国家（nations 段）
};
// 中文卡名 → 卡池内部名（卡池内同名的不收，导入时算对不上）
static const std::map<std::string, std::string>& arena_name_index() {
    static std::map<std::string, std::string> m;
    static bool built = false;
    if (!built) {
        built = true;
        std::set<std::string> dup;
        for (size_t k = 0; k < kDraftPoolCount; ++k) {
            const char* id = kDraftPool[k].id;
            if (!id[0]) continue;
            std::string zh = zh_of(id);
            if (zh.empty()) continue;
            if (!m.emplace(zh, id).second) dup.insert(zh);
        }
        for (const auto& d : dup) m.erase(d);
    }
    return m;
}
// 一个区间：{"range": [A, B], "rating": C}；range 也可写成单个数字（= [A, A]），键也接受 "rage"；
// 没有 range 只有 rating = 不区分张数（[1, maxc]）。张数按 maxc（该卡稀有度的上限）检查：
// 返回 0 = 收下（B 超出上限时截到上限，clamped 置 true）、1 = 格式不对、2 = A 超出上限
static int arena_parse_range(const JVal& r, int maxc, ArenaRange& out, bool& clamped) {
    const JVal* rg = r.get("range");
    if (!rg) rg = r.get("rage");
    const JVal* rt = r.get("rating");
    if (r.t != JVal::OBJ || !rt || rt->t != JVal::NUM || !std::isfinite(rt->n)) return 1;
    double a, b;
    if (!rg) { a = 1; b = maxc; }
    else if (rg->t == JVal::NUM) a = b = rg->n;
    else if (rg->t == JVal::ARR && rg->items.size() == 2 && rg->items[0].t == JVal::NUM && rg->items[1].t == JVal::NUM) {
        a = rg->items[0].n; b = rg->items[1].n;
    } else return 1;
    if (a != std::floor(a) || b != std::floor(b) || a < 1 || b < a || b > 1000) return 1;
    if (a > maxc) return 2;
    clamped = b > maxc;
    out.lo = (int)a; out.hi = (int)std::min(b, (double)maxc); out.rating = rt->n;
    return 0;
}
// 解析评分文件。只收有 ratings 字段的卡（空数组 = 这张卡没有评分）；同一张卡出现多次时以后面的为准
static bool arena_parse(const std::string& text, ArenaRatings& out, ArenaImportStats& st, std::string& err) {
    JVal root;
    if (!json_parse(text, root, err)) return false;
    const JVal* cards = root.t == JVal::ARR ? &root : root.get("cards");
    if (!cards || cards->t != JVal::ARR) { err = "找不到 cards 数组（应为竞技场卡池 json 的格式）"; return false; }
    const auto& names = arena_name_index();
    for (const JVal& c : cards->items) {
        if (c.t != JVal::OBJ) { ++st.unknown; continue; }
        const JVal* rs = c.get("ratings");
        if (!rs) continue;
        std::string id;
        if (const JVal* jid = c.get("id"); jid && jid->t == JVal::STR) id = jid->s;
        if (id.empty()) {
            const JVal* jn = c.get("name");
            auto it = jn && jn->t == JVal::STR ? names.find(jn->s) : names.end();
            if (it == names.end()) { ++st.unknown; continue; }
            id = it->second;
        }
        if (rs->t != JVal::ARR) { ++st.bad; continue; }
        const int maxc = arena_max_copies(id);
        std::vector<ArenaRange> v;
        for (const JVal& r : rs->items) {
            ArenaRange a;
            bool cl = false;
            const int res = arena_parse_range(r, maxc, a, cl);
            if (res == 2) { ++st.over; continue; }
            if (res != 0 || (int)v.size() >= ARENA_MAX_RANGES) { ++st.bad; continue; }
            st.clamped += cl ? 1 : 0;
            v.push_back(a);
        }
        arena_sort(v);
        if (!draft_of(id)) ++st.outside;
        ++st.cards;
        st.ranges += (int)v.size();
        out[id] = v;
    }
    // 国家评分：nations: [{"nation": "soviet", "rating": 8}]（name 只是说明；rating 缺省 / null = 没有评分）
    if (const JVal* ns = root.t == JVal::OBJ ? root.get("nations") : nullptr; ns && ns->t == JVal::ARR)
        for (const JVal& e : ns->items) {
            const JVal* jn = e.t == JVal::OBJ ? e.get("nation") : nullptr;
            int n = 0;
            if (jn && jn->t == JVal::STR) for (int k = 1; k <= 10; ++k) if (jn->s == kNationKeys[k]) n = k;
            if (!n) { ++st.unknown; continue; }
            const JVal* jr = e.get("rating");
            if (!jr || jr->t == JVal::NUL) continue;
            if (jr->t != JVal::NUM || !std::isfinite(jr->n)) { ++st.bad; continue; }
            out[arena_nation_id(n)] = {ArenaRange{1, 1, jr->n}};
            ++st.nations;
        }
    return true;
}
// 写出：卡池里每张卡一行（没评分的 ratings 为 []），按内部名排序；不在当前卡池但有评分的卡排在后面，照样保留
static std::string arena_json(const ArenaRatings& m) {
    int rated = 0;
    for (const auto& kv : m) rated += kv.second.empty() || arena_is_nation(kv.first) ? 0 : 1;
    std::string o = "{\n \"meta\": {\"total\": " + std::to_string(kDraftPoolCount) + ", \"rated\": " + std::to_string(rated)
                  + ", \"source\": ";
    json_escape(o, std::string("KardsTip ") + narrow(APP_VERSION_W) + " 竞技场评分");
    o += ", \"format\": ";
    json_escape(o, "ratings[].range = [A, B]：选到第 A~B 张（含两端）时这张卡的评分为 rating；"
                   "张数上限 精英 1 / 特殊 2 / 限定 3 / 标准 4；range 为 [1, 上限] = 不区分张数。见 docs/ARENA_RATINGS.md");
    o += "},\n \"cards\": [";
    bool first = true;
    auto card = [&](const std::string& id, const DraftCard* dc) {
        o += first ? "\n  {" : ",\n  {";
        first = false;
        o += "\"id\": "; json_escape(o, id);
        o += ", \"name\": "; json_escape(o, zh_of(id));
        if (dc) {
            o += ", \"rarity\": "; json_escape(o, dc->rarity >= 1 && dc->rarity <= 4 ? kRarityKeys[dc->rarity] : "");
            o += ", \"nations\": [";
            bool f2 = true;
            for (int n = 1; n <= 10; ++n)
                if (dc->nations & (1 << n)) { if (!f2) o += ", "; f2 = false; json_escape(o, kNationKeys[n]); }
            o += "]";
        }
        o += ", \"ratings\": [";
        auto it = m.find(id);
        if (it != m.end())
            for (size_t k = 0; k < it->second.size(); ++k) {
                const ArenaRange& r = it->second[k];
                o += (k ? ", " : "") + std::string("{\"range\": [") + std::to_string(r.lo) + ", " + std::to_string(r.hi)
                   + "], \"rating\": " + arena_num(r.rating) + "}";
            }
        o += "]}";
    };
    for (size_t k = 0; k < kDraftPoolCount; ++k) if (kDraftPool[k].id[0]) card(kDraftPool[k].id, &kDraftPool[k]);
    for (const auto& kv : m) if (!kv.second.empty() && !draft_of(kv.first) && !arena_is_nation(kv.first)) card(kv.first, nullptr);
    o += "\n ],\n \"nations\": [";
    for (int n = 1; n <= 10; ++n) {
        o += n > 1 ? ",\n  {" : "\n  {";
        o += "\"nation\": "; json_escape(o, kNationKeys[n]);
        o += ", \"name\": "; json_escape(o, narrow(kNationZh[n]));
        auto it = m.find(arena_nation_id(n));
        o += ", \"rating\": " + (it != m.end() && !it->second.empty() ? arena_num(it->second[0].rating) : std::string("null")) + "}";
    }
    o += "\n ]\n}\n";
    return o;
}
static bool read_file(const std::wstring& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}
// 先写 .tmp 再替换，写到一半退出不会弄坏原文件
static bool write_file_atomic(const std::wstring& path, const std::string& data) {
    std::wstring tmp = path + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(data.data(), (std::streamsize)data.size());
        if (!f) return false;
    }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}
// ---- 评分方案（B-032）：可以有多套评分，切换使用。
//   用户方案：live/arena/<方案名>.json（用户数据，不在发布包里，更新程序不会覆盖；开发端 live/ 已 gitignore）
//   内置方案：assets/arena_ratings/<方案名>.json（随发布包附带，只读；要改先复制成用户方案）
//   当前方案与快速评分开关记在 live/arena.ini（[arena] set / set_builtin / quick）。
//   每个方案的备份 / 读坏副本是同目录的 <方案名>.json.bak / .json.broken（扩展名不是 .json，不会被当成方案）。
//   旧版的单文件 live/arena_ratings.json 在 live/arena/ 里还没有方案时自动迁成“默认”方案。
struct ArenaSet { std::wstring name; bool builtin = false; };
static std::vector<ArenaSet> g_arena_sets;   // 用户方案（按名字）在前，内置方案在后
static std::wstring g_arena_set = L"默认";    // 当前方案
static bool g_arena_set_builtin = false;
static std::wstring g_arena_builtin_dir;     // assets/arena_ratings（wmain 里按 exe 位置解析）
static bool g_arena_loaded = false;   // 当前方案文件读坏时为 false：不自动保存，免得覆盖掉（已另存一份 .broken）
static bool g_arena_persist = true;   // false = 不读写任何评分文件（演示渲染）
static bool g_arena_recycle = true;   // 删除方案时移到回收站（--arena-test 设 false：直接删临时目录里的文件）
static bool g_arena_quick = false;    // 快速评分：不区分张数，一张卡一个评分（存 live/arena.ini 的 quick）
static std::wstring g_arena_msg;      // 竞技场页底部的状态提示
static bool g_arena_msg_err = false;
static void arena_set_msg(const std::wstring& m, bool err) { g_arena_msg = m; g_arena_msg_err = err; }
static std::wstring arena_user_dir() { return g_live_dir + L"\\arena"; }
static std::wstring arena_ini() { return g_live_dir + L"\\arena.ini"; }
static std::wstring arena_set_path(const std::wstring& name, bool builtin) {
    return (builtin ? g_arena_builtin_dir : arena_user_dir()) + L"\\" + name + L".json";
}
static std::wstring arena_file() { return arena_set_path(g_arena_set, g_arena_set_builtin); }
static bool arena_readonly() { return g_arena_set_builtin; }
static bool file_exists(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
// 选牌提示启用的评分方案（按启用顺序成列，最多 DRAFT_SETS_MAX 个）：current = 跟随竞技场页的当前方案；
// 其余按方案名（用户 / 内置）。存 live/arena.ini 的 draft_sets（“@” = 当前方案，“u:名” / “b:名”，用“|”分隔；没有这一行 = 只用当前方案）
struct DraftSetRef {
    std::wstring name;
    bool builtin = false, current = false;
    bool operator==(const DraftSetRef& o) const { return current == o.current && (current || (name == o.name && builtin == o.builtin)); }
};
static std::vector<DraftSetRef> g_draft_sets = {DraftSetRef{L"", false, true}};
static const int DRAFT_SETS_MAX = 4;
static std::string draft_sets_text() {
    std::string t;
    for (const auto& r : g_draft_sets) {
        if (!t.empty()) t += "|";
        t += r.current ? std::string("@") : (r.builtin ? "b:" : "u:") + narrow(r.name);
    }
    return t;
}
static void draft_sets_parse(const std::wstring& v) {
    g_draft_sets.clear();
    size_t a = 0;
    while (a <= v.size()) {
        size_t b = v.find(L'|', a);
        if (b == std::wstring::npos) b = v.size();
        const std::wstring e = v.substr(a, b - a);
        DraftSetRef r;
        if (e == L"@") r.current = true;
        else if (e.size() > 2 && (e.compare(0, 2, L"u:") == 0 || e.compare(0, 2, L"b:") == 0)) { r.builtin = e[0] == L'b'; r.name = e.substr(2); }
        else { a = b + 1; continue; }
        if ((int)g_draft_sets.size() < DRAFT_SETS_MAX && std::find(g_draft_sets.begin(), g_draft_sets.end(), r) == g_draft_sets.end())
            g_draft_sets.push_back(r);
        a = b + 1;
    }
}
// live/arena.ini 自己按 UTF-8 读写：WritePrivateProfileString 新建的 ini 是 ANSI 编码，方案名在非中文系统
// （或含 GBK 以外的字符时）会变成“?”，下次启动就找不到当前方案
static void arena_ini_save() {
    if (!g_arena_persist || g_live_dir.empty()) return;
    CreateDirectoryW(g_live_dir.c_str(), nullptr);
    write_file_atomic(arena_ini(), "[arena]\r\nquick=" + std::string(g_arena_quick ? "1" : "0") + "\r\nset=" + narrow(g_arena_set)
                                   + "\r\nset_builtin=" + (g_arena_set_builtin ? "1" : "0") + "\r\ndraft_sets=" + draft_sets_text() + "\r\n");
}
// 读 live/arena.ini 的 [arena] 段：键 → 值（UTF-8，可带 BOM）；没有文件时为空
static std::map<std::string, std::wstring> arena_ini_read() {
    std::map<std::string, std::wstring> kv;
    std::string text;
    if (!read_file(arena_ini(), text)) return kv;
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) text.erase(0, 3);
    std::istringstream in(text);
    std::string line;
    bool sec = false;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty() && line[0] == '[') { sec = line == "[arena]"; continue; }
        const size_t eq = line.find('=');
        if (sec && eq != std::string::npos) kv[line.substr(0, eq)] = widen(line.substr(eq + 1));
    }
    return kv;
}
static void arena_quick_save() { arena_ini_save(); }
// 方案名：去掉首尾空白；不能为空、不超过 32 个字符、不能含文件名非法字符、不能以“.”结尾、不能是设备名
static std::wstring arena_name_error(std::wstring& name) {
    while (!name.empty() && iswspace(name.back())) name.pop_back();
    while (!name.empty() && iswspace(name.front())) name.erase(name.begin());
    if (name.empty()) return L"方案名不能为空";
    if (name.size() > 32) return L"方案名最多 32 个字";
    for (wchar_t c : name) if (c < 32 || wcschr(L"\\/:*?\"<>|", c)) return L"方案名不能含 \\ / : * ? \" < > |";
    if (name.back() == L'.') return L"方案名不能以“.”结尾";
    std::wstring up = name;
    for (auto& c : up) c = (wchar_t)towupper(c);
    static const wchar_t* kDev[] = {L"CON", L"PRN", L"AUX", L"NUL", L"COM1", L"COM2", L"COM3", L"COM4", L"LPT1", L"LPT2", L"LPT3"};
    for (const wchar_t* d : kDev) if (up == d) return L"方案名不能是 " + up;
    return L"";
}
static bool arena_set_exists(const std::wstring& name, bool builtin) {
    for (const auto& s : g_arena_sets) if (s.builtin == builtin && _wcsicmp(s.name.c_str(), name.c_str()) == 0) return true;
    return false;
}
// 没被占用的用户方案名：base、base 2、base 3…
static std::wstring arena_free_name(const std::wstring& base) {
    if (!arena_set_exists(base, false)) return base;
    for (int k = 2;; ++k) {
        std::wstring n = base + L" " + std::to_wstring(k);
        if (!arena_set_exists(n, false)) return n;
    }
}
static std::vector<std::wstring> arena_list_dir(const std::wstring& dir) {
    std::vector<std::wstring> names;
    if (dir.empty()) return names;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*.json").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return names;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring n = fd.cFileName;
        if (n.size() <= 5 || _wcsicmp(n.c_str() + n.size() - 5, L".json") != 0) continue;   // *.json 也会匹配 *.json.bak 的短名
        names.push_back(n.substr(0, n.size() - 5));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(names.begin(), names.end());
    return names;
}
// 重新列出两个目录里的方案（当前方案即使还没写过文件也列出）
static void arena_scan_sets() {
    g_arena_sets.clear();
    if (g_arena_persist && !g_live_dir.empty())
        for (auto& n : arena_list_dir(arena_user_dir())) g_arena_sets.push_back({n, false});
    if (!g_arena_set_builtin && !arena_set_exists(g_arena_set, false)) {
        auto at = std::upper_bound(g_arena_sets.begin(), g_arena_sets.end(), g_arena_set,
                                   [](const std::wstring& n, const ArenaSet& x) { return n < x.name; });
        g_arena_sets.insert(at, {g_arena_set, false});
    }
    if (g_arena_persist) for (auto& n : arena_list_dir(g_arena_builtin_dir)) g_arena_sets.push_back({n, true});
    if (g_arena_set_builtin && !arena_set_exists(g_arena_set, true)) g_arena_sets.push_back({g_arena_set, true});
}
static bool arena_save() {
    if (!g_arena_persist || arena_readonly()) return true;            // 内置方案只读：不写 assets
    if (g_live_dir.empty()) return false;
    if (!g_arena_loaded) {
        arena_set_msg(L"方案“" + g_arena_set + L"”的文件损坏，改动未保存", true);
        return false;
    }
    CreateDirectoryW(g_live_dir.c_str(), nullptr);
    CreateDirectoryW(arena_user_dir().c_str(), nullptr);
    if (!write_file_atomic(arena_file(), arena_json(g_arena))) { arena_set_msg(L"保存失败：无法写入 " + arena_file(), true); return false; }
    return true;
}
// 打开一个方案：读进 g_arena，记为当前方案。文件不存在 = 空方案；读坏时另存 .broken 并停止自动保存
static void arena_open_set(const std::wstring& name, bool builtin) {
    g_arena.clear();
    g_arena_set = name;
    g_arena_set_builtin = builtin;
    g_arena_loaded = true;
    arena_ini_save();
    std::string text;
    if (!g_arena_persist || !read_file(arena_file(), text)) return;
    ArenaRatings m;
    ArenaImportStats st;
    std::string err;
    if (!arena_parse(text, m, st, err)) {
        if (!builtin) {
            CopyFileW(arena_file().c_str(), (arena_file() + L".broken").c_str(), FALSE);
            g_arena_loaded = false;
        }
        arena_set_msg(L"方案“" + name + L"”读取失败：" + widen(err)
                      + (builtin ? L"" : L"。可以导入（替换）一份评分来恢复"), true);
        return;
    }
    for (auto& kv : m) if (!kv.second.empty()) g_arena[kv.first] = std::move(kv.second);
}
// 启动：读开关与当前方案；旧版单文件迁成“默认”方案；记下的方案不存在时用第一个用户方案（都没有就是空的“默认”）
static void arena_load() {
    g_arena.clear();
    g_arena_loaded = true;
    if (g_live_dir.empty() || !g_arena_persist) { arena_scan_sets(); return; }
    const auto ini = arena_ini_read();
    auto ini_get = [&](const char* k) { auto it = ini.find(k); return it == ini.end() ? std::wstring() : it->second; };
    g_arena_quick = ini_get("quick") == L"1";
    if (ini.count("draft_sets")) draft_sets_parse(ini_get("draft_sets"));   // 要在 arena_open_set（会写 ini）之前
    const std::wstring legacy = g_live_dir + L"\\arena_ratings.json";
    std::wstring note;
    if (arena_list_dir(arena_user_dir()).empty() && file_exists(legacy)) {
        CreateDirectoryW(arena_user_dir().c_str(), nullptr);
        if (MoveFileExW(legacy.c_str(), arena_set_path(L"默认", false).c_str(), MOVEFILE_COPY_ALLOWED))
            note = L"以前的评分已转为方案“默认”";
    }
    std::wstring want = ini_get("set");
    const bool want_builtin = ini_get("set_builtin") == L"1";
    std::wstring name = L"默认";
    bool builtin = false;
    const auto users = arena_list_dir(arena_user_dir());
    if (!want.empty() && arena_name_error(want).empty() && file_exists(arena_set_path(want, want_builtin))) { name = want; builtin = want_builtin; }
    else if (!users.empty()) name = users[0];
    arena_open_set(name, builtin);
    arena_scan_sets();
    if (!note.empty() && g_arena_msg.empty()) arena_set_msg(note, false);
}
// 切换到已有的方案（先保存不需要：每次修改都已即时保存）
static void arena_switch(const std::wstring& name, bool builtin) {
    if (name == g_arena_set && builtin == g_arena_set_builtin) return;
    arena_set_msg(L"", false);
    arena_open_set(name, builtin);
    arena_scan_sets();
    if (g_arena_msg.empty())
        arena_set_msg(L"已切换到" + std::wstring(builtin ? L"内置方案“" : L"方案“") + name + L"”"
                      + (builtin ? L"（只读，复制后可编辑）" : L""), false);
}
// 新建用户方案：from = 初始评分（空 = 空方案）。返回是否成功（失败时已设提示）
static bool arena_create_set(std::wstring name, const ArenaRatings& from) {
    const std::wstring e = arena_name_error(name);
    if (!e.empty()) { arena_set_msg(e, true); return false; }
    if (arena_set_exists(name, false)) { arena_set_msg(L"已经有叫“" + name + L"”的方案了", true); return false; }
    if (g_arena_persist) {
        CreateDirectoryW(g_live_dir.c_str(), nullptr);
        CreateDirectoryW(arena_user_dir().c_str(), nullptr);
        if (!write_file_atomic(arena_set_path(name, false), arena_json(from))) {
            arena_set_msg(L"新建失败：无法写入 " + arena_set_path(name, false), true);
            return false;
        }
    }
    g_arena = from;
    g_arena_set = name;
    g_arena_set_builtin = false;
    g_arena_loaded = true;
    arena_ini_save();
    arena_scan_sets();
    return true;
}
static bool arena_rename_set(std::wstring name) {
    if (arena_readonly()) { arena_set_msg(L"内置方案不能改名", true); return false; }
    const std::wstring e = arena_name_error(name);
    if (!e.empty()) { arena_set_msg(e, true); return false; }
    if (name == g_arena_set) return true;
    if (arena_set_exists(name, false) && _wcsicmp(name.c_str(), g_arena_set.c_str()) != 0) {
        arena_set_msg(L"已经有叫“" + name + L"”的方案了", true);
        return false;
    }
    const std::wstring from = arena_file(), to = arena_set_path(name, false);
    if (g_arena_persist && file_exists(from) && !MoveFileExW(from.c_str(), to.c_str(), 0)) {
        arena_set_msg(L"改名失败：无法把 " + from + L" 改为 " + to, true);
        return false;
    }
    const std::wstring old = g_arena_set;
    g_arena_set = name;
    for (auto& r : g_draft_sets) if (!r.current && !r.builtin && r.name == old) r.name = name;   // 选牌提示启用的方案跟着改名
    arena_ini_save();
    arena_scan_sets();
    arena_set_msg(L"方案“" + old + L"”已改名为“" + name + L"”", false);
    return true;
}
// 删除当前用户方案（移到回收站）；之后切到第一个剩下的用户方案，没有就新建空的“默认”
static bool arena_delete_set() {
    if (arena_readonly()) { arena_set_msg(L"内置方案不能删除", true); return false; }
    const std::wstring old = g_arena_set, path = arena_file();
    if (g_arena_persist && file_exists(path) && !g_arena_recycle) DeleteFileW(path.c_str());
    else if (g_arena_persist && file_exists(path)) {
        std::wstring dbl = path + L'\0';                            // SHFileOperation 要求双 0 结尾
        SHFILEOPSTRUCTW op{};
        op.wFunc = FO_DELETE;
        op.pFrom = dbl.c_str();
        op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
        if (SHFileOperationW(&op) != 0 || op.fAnyOperationsAborted) { arena_set_msg(L"删除失败：" + path, true); return false; }
    }
    g_arena_sets.erase(std::remove_if(g_arena_sets.begin(), g_arena_sets.end(),
                                      [&](const ArenaSet& s) { return !s.builtin && s.name == old; }), g_arena_sets.end());
    g_draft_sets.erase(std::remove_if(g_draft_sets.begin(), g_draft_sets.end(),
                                      [&](const DraftSetRef& r) { return !r.current && !r.builtin && r.name == old; }), g_draft_sets.end());
    std::wstring next;
    for (const auto& s : g_arena_sets) if (!s.builtin) { next = s.name; break; }
    if (next.empty()) arena_create_set(L"默认", {});
    else arena_open_set(next, false);
    arena_scan_sets();
    arena_set_msg(L"已删除方案“" + old + L"”（在回收站里可以找回），当前方案：" + g_arena_set, false);
    return true;
}
// 选牌提示用的各方案评分：当前方案用内存里的 g_arena（编辑即时生效），其他方案读文件（按修改时间缓存）。仅 UI 线程
static const ArenaRatings* draft_set_ratings(const DraftSetRef& r) {
    if (r.current || (r.name == g_arena_set && r.builtin == g_arena_set_builtin)) return &g_arena;
    if (!g_arena_persist) return nullptr;
    struct Cached { FILETIME mt{}; ArenaRatings m; };
    static std::map<std::wstring, Cached> cache;
    const std::wstring path = arena_set_path(r.name, r.builtin);
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return nullptr;
    auto it = cache.find(path);
    if (it == cache.end() || CompareFileTime(&it->second.mt, &fa.ftLastWriteTime) != 0) {
        Cached c;
        c.mt = fa.ftLastWriteTime;
        std::string text, err;
        ArenaImportStats st;
        if (read_file(path, text)) arena_parse(text, c.m, st, err);   // 读坏的方案按空评分
        it = cache.insert_or_assign(path, std::move(c)).first;
    }
    return &it->second.m;
}
static std::wstring draft_set_label(const DraftSetRef& r) { return r.current ? g_arena_set : r.name; }
static DraftHint draft_hint_enabled(const DraftState& ds) {
    std::vector<const ArenaRatings*> sets;
    for (const auto& r : g_draft_sets) sets.push_back(draft_set_ratings(r));
    DraftHint h = draft_hint(ds, sets);
    for (const auto& r : g_draft_sets) h.cols.push_back(draft_set_label(r));
    return h;
}
static void arena_import_msg(const ArenaImportStats& st, int n, const std::wstring& head, const std::wstring& tail) {
    std::wstring msg = head + std::to_wstring(n) + L" 张卡、" + std::to_wstring(st.ranges) + L" 个区间";
    if (st.outside) msg += L"；" + std::to_wstring(st.outside) + L" 张不在当前卡池（已保留）";
    if (st.unknown) msg += L"；" + std::to_wstring(st.unknown) + L" 条对不上卡牌（已跳过）";
    if (st.bad) msg += L"；" + std::to_wstring(st.bad) + L" 个区间格式不对（已跳过）";
    if (st.over) msg += L"；" + std::to_wstring(st.over) + L" 个区间超出稀有度张数上限（已跳过）";
    if (st.clamped) msg += L"；" + std::to_wstring(st.clamped) + L" 个区间截到稀有度张数上限";
    arena_set_msg(msg + tail, st.unknown || st.bad || st.over || st.clamped);
}
static bool arena_read_import(const std::wstring& path, ArenaRatings& m, ArenaImportStats& st) {
    std::string text, err;
    if (!read_file(path, text)) { arena_set_msg(L"导入失败：无法读取 " + path, true); return false; }
    if (!arena_parse(text, m, st, err)) { arena_set_msg(L"导入失败：" + widen(err), true); return false; }
    return true;
}
// 导入到当前方案：replace = 先清空当前方案；否则只覆盖文件里有评分的卡（文件里 ratings 为 [] 的卡不动）。
// 导入前把当前方案文件备份为 <方案名>.json.bak。内置方案只读，不能导入
static void arena_import(const std::wstring& path, bool replace) {
    if (arena_readonly()) { arena_set_msg(L"内置方案只读：先“复制”成自己的方案，或用“导入为新方案”", true); return; }
    ArenaRatings m;
    ArenaImportStats st;
    if (!arena_read_import(path, m, st)) return;
    if (g_arena_persist && file_exists(arena_file())) CopyFileW(arena_file().c_str(), (arena_file() + L".bak").c_str(), FALSE);
    if (replace) g_arena.clear();
    int n = 0;
    for (auto& kv : m) {
        if (kv.second.empty()) continue;
        g_arena[kv.first] = std::move(kv.second);
        ++n;
    }
    g_arena_loaded = true;   // 导入后以导入结果为准（文件读坏时也能用导入恢复）
    if (arena_save())
        arena_import_msg(st, n, replace ? L"已替换为导入的评分：" : L"已导入（合并）：",
                         L"。原评分已自动备份");
}
// 导入为新方案：方案名取文件名（重名时加序号），导入后切换过去
static void arena_import_new(const std::wstring& path) {
    ArenaRatings m;
    ArenaImportStats st;
    if (!arena_read_import(path, m, st)) return;
    std::wstring base = path.substr(path.find_last_of(L"\\/") + 1);
    if (base.size() > 5 && _wcsicmp(base.c_str() + base.size() - 5, L".json") == 0) base.resize(base.size() - 5);
    if (!arena_name_error(base).empty()) base = L"导入的方案";
    ArenaRatings keep;
    int n = 0;
    for (auto& kv : m) if (!kv.second.empty()) { keep[kv.first] = std::move(kv.second); ++n; }
    const std::wstring name = arena_free_name(base);
    if (arena_create_set(name, keep)) arena_import_msg(st, n, L"已导入为新方案“" + name + L"”：", L"");
}
static void arena_export(const std::wstring& path) {
    if (write_file_atomic(path, arena_json(g_arena))) {
        int rated = 0;
        for (const auto& kv : g_arena) rated += kv.second.empty() ? 0 : 1;
        arena_set_msg(L"已导出方案“" + g_arena_set + L"”（" + std::to_wstring(rated) + L" 张卡的评分）：" + path, false);
    } else arena_set_msg(L"导出失败：无法写入 " + path, true);
}

// --------------------------------------------------------------- poll thread
static void poll_loop() {
    Reader reader;
    DeckWatch orient;                 // 牌库顶方向（引擎常量，跨局保留）+ 置顶记录
    bool attached = false;
    while (!g_app.stop.load()) {
        Snapshot s;
        if (g_app.reconnect.exchange(false)) { reader.detach(); attached = false; }
        try {
            if (!attached) { reader.attach(); attached = true; }
            s = reader.take_snapshot();
            orient.observe(s);            // 只用原始快照判定方向 / 置顶，不向下游泄露牌序
            TrackerView v = make_tracker_view(s, orient.top, &orient);
            {
                std::lock_guard<std::mutex> lk(g_app.mtx);
                g_app.view = std::move(v);
                g_app.tracker.update(g_app.view);
                g_rec.update(g_app.view, g_app.tracker);
                g_app.status = std::wstring(L"已连接 · ") + widen(s.client) + L" 客户端";
                g_app.status_kind = 1;
                std::ostringstream d;
                if (!g_app.view.in_match) d << "不在对局中";
                else d << "回合 " << s.turn << " · 对方手牌 " << g_app.view.opp_hand_count
                       << " 张 · 对方牌库 " << g_app.view.opp_deck_count << " 张";
                g_app.unstable_run = s.stable ? 0 : g_app.unstable_run + 1;
                if (g_app.unstable_run >= UNSTABLE_SHOW) d << " · 读数持续不稳定：" << reader.last_read_error();
                g_app.status_detail = d.str();
            }
            write_snapshot();
        } catch (const ReaderError& e) {
            attached = false;
            std::string msg = e.what();
            std::lock_guard<std::mutex> lk(g_app.mtx);
            g_rec.on_disconnect(&g_app.tracker);
            g_app.unstable_run = 0;
            g_app.view = TrackerView();
            g_app.view.s.error = msg;
            if (msg == MSG_NOT_RUNNING) {
                g_app.status = WAITING; g_app.status_kind = 0; g_app.status_detail.clear();
                write_status_snapshot("waiting_or_error", "\u7b49\u5f85\u6e38\u620f\u4e2d\u7684 KARDS \u5ba2\u6237\u7aef");
            } else if (msg == MSG_MULTIPLE) {
                g_app.status = widen(MSG_MULTIPLE); g_app.status_kind = 2;
            } else if (msg.rfind(MSG_UNSUPPORTED, 0) == 0) {
                g_app.status = L"未知客户端构建 — 已停止连接"; g_app.status_kind = 2;
                g_app.status_detail = msg.substr(strlen(MSG_UNSUPPORTED));
            } else {
                g_app.status = std::wstring(L"读取错误：") + widen(msg); g_app.status_kind = 2;
                g_app.status_detail.clear();
            }
        } catch (const std::exception& e) {
            attached = false;
            std::lock_guard<std::mutex> lk(g_app.mtx);
            g_app.status = std::wstring(L"引擎错误：") + widen(e.what()); g_app.status_kind = 2;
        }
        InvalidateRect(g_hwnd, nullptr, FALSE);
        for (int i = 0; i < POLL_MS / 50 && !g_app.stop.load(); ++i) Sleep(50);
    }
    { std::lock_guard<std::mutex> lk(g_app.mtx); g_rec.finish("app_exit", &g_app.tracker); }
    reader.detach();
}

// ------------------------------------------------------------------ rendering
static std::wstring exe_dir() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring dir(buf);
    size_t slash = dir.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : dir.substr(0, slash);
}

                                    // 或 ../assets（bin/ 构建目录运行）

static Gdiplus::Image* load_card_art(const std::string& id) {
    auto it = g_app.images.find(id);
    if (it != g_app.images.end()) return it->second;
    std::wstring path = g_assets_dir + L"\\" + widen(id) + L".png";
    Gdiplus::Image* img = nullptr;
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
        img = new Gdiplus::Image(path.c_str());
    g_app.images[id] = img;    // 可为 null（无图）
    return img;
}

// ------------------------------------------------------------------ UI 风格
// 布局沿用原版截图 verification/ui/*.png（无边框圆角窗口、左侧栏 + 标题区 + 圆角卡片 + 圆角列表行），
// 配色为暗色主题：深紫灰底 + 玫瑰粉强调色。坐标均为 96 DPI 逻辑像素，绘制时按窗口 DPI 统一缩放。
namespace ui {
using Gdiplus::Color;
static const Color
    // 底色 / 容器（由深到浅：背景 < 侧栏 / 面板 < 抬升表面 < 列表行悬停）
    BG_TOP(0xFF1B1519), BG_BOT(0xFF141014), GLOW(0x30C24C80), GLOW2(0x266C4CA0),
    SIDEBAR(0xFF231B21), SIDEBAR2(0xFF1E171C), SIDEBAR_EDGE(0xFF34272F),
    CARD(0xFF221B20), CARD_EDGE(0xFF34282F), SURFACE(0xFF2D2329),
    ROW(0xFF2A2127), ROW_HOT(0xFF3A2632), HAIR(0xFF392C34),
    // 文字（由强到弱）
    TITLE(0xFFF7E6EE), HEAD(0xFFF1DDE7), NAME(0xFFE5D2DB), BODY(0xFFBDA3B0), NAV(0xFFB89DAB),
    SUB(0xFFA4899A), NUM(0xFFB08FA1), SMALL(0xFF86717C), LIGHT_TXT(0xFFD9BCCA), NAV_ACT(0xFFF5C4DA),
    // 强调色 / 标签 / 图标砖
    ACCENT(0xFFDE6A98), ACCENT2(0xFFF094B8), ACCENT_SOFT(0xFF3F2534), ACCENT_TXT(0xFFF59BC0),
    MUTED_BG(0xFF30272D), MUTED_TXT(0xFFB29AA6), TILE(0xFF33262E), TILE2(0xFF3D2D37), TILE_ICON(0xFF8C6A7C),
    // 其他
    WHITE(0xFFFFFFFF), OK(0xFF62C08F), WAIT(0xFFE6AF5C), ERR(0xFFE0636E), SCROLL(0x667A6070),
    SHADOW(0xFF000000), DIM(0xA00A0709), ART_EDGE(0x26FFFFFF), HAIR_HI(0xFF4A3842);
static const wchar_t* FONT = L"Microsoft YaHei UI";
}

enum ButtonId { BTN_NONE = 0, BTN_MIN, BTN_CLOSE, BTN_RECONNECT, BTN_TOPMOST, BTN_DETAIL_CLOSE, BTN_DETAIL_BACK,
                BTN_OVERLAY, BTN_CM_EXCLUDE /* 反制提示的次级开关：按本回合操作排除 */, BTN_OPP_INTEL /* 对方牌库窗的次级开关：牌库情报 */, BTN_STAGE0 = 100 /* 详情层多段开发的分段按钮：BTN_STAGE0 + 段号 */, BTN_STAGE_END = 108,
                BTN_PAGE0 = 120 /* 侧栏页面：BTN_PAGE0 + AppPage */,
                BTN_OVW0 = 130 /* 悬浮窗页：开关 BTN_OVW0 + 窗号 */, BTN_OVMIN0 = 160 /* 最小化 / 还原 */,
                BTN_OVRESET0 = 190 /* 复位位置 */, BTN_OVCAT0 = 220 /* 悬浮窗页左侧分类：BTN_OVCAT0 + 分类号 */,
                BTN_DRAFT_SET0 = 240 /* 选牌提示启用的评分方案：0 = 当前方案，k = g_arena_sets[k - 1]（至 299） */,
                // 竞技场页：筛选（国家 / 稀有度 / 是否已评分）、搜索框、评分区间输入框（+ 行号 × 3 + 列）/ 删除（+ 行号）、
                // 卡池列表行（BTN_AR_ROW0 + 筛选结果里的序号，放在最后，不设上限）
                BTN_AR_NAT0 = 300, BTN_AR_RAR0 = 320, BTN_AR_RATED0 = 330, BTN_AR_SEARCH = 340, BTN_AR_SEARCH_CLR,
                BTN_AR_ADD, BTN_AR_CLEAR, BTN_AR_IMPORT, BTN_AR_IMPORT_REPLACE, BTN_AR_EXPORT, BTN_AR_OPEN_DIR,
                BTN_AR_PREV, BTN_AR_NEXT, BTN_AR_QUICK /* 快速评分开关 */, BTN_AR_QUICK_FIELD /* 快速评分输入框 */,
                // 评分方案：更多（弹出菜单）/ 新建 / 复制 / 改名 / 删除 / 导入为新方案 / 方案名输入的确定、取消、输入框；
                // 方案胶囊 BTN_AR_SET0 + g_arena_sets 序号
                BTN_AR_SET_MORE, BTN_AR_SET_NEW, BTN_AR_SET_COPY, BTN_AR_SET_RENAME, BTN_AR_SET_DEL, BTN_AR_IMPORT_NEW,
                BTN_AR_NAME_OK, BTN_AR_NAME_CANCEL, BTN_AR_NAME_FIELD, BTN_AR_FIELD0 = 400, BTN_AR_DEL0 = 440,
                BTN_HI_REFRESH = 1900 /* 对局记录页：刷新 / 打开文件夹 / 复制卡组代码 */, BTN_HI_OPEN_DIR, BTN_HI_COPY_MY, BTN_HI_COPY_OPP,
                BTN_AR_SET0 = 2000, BTN_AR_ROW0 = 10000, BTN_HI_ROW0 = 20000 /* 对局记录页列表行：+ g_hist 序号 */ };
// 侧栏“工作台”的页面：实时记牌（四个面板）/ 悬浮窗（各悬浮窗的开关、最小化、复位）/ 竞技场（卡池评分）/ 对局记录（历史对局）
enum AppPage { PAGE_LIVE = 0, PAGE_OVERLAY, PAGE_ARENA, PAGE_HISTORY, PAGE_COUNT };
static int g_page = PAGE_LIVE;
// 悬浮窗设置页（定义在悬浮窗代码之后）：总开关一栏 + 各窗一栏
static void draw_overlay_page(Gdiplus::Graphics& gfx, Gdiplus::RectF rMaster, Gdiplus::RectF rWins);
// 竞技场页（定义在悬浮窗设置页之后）：卡池列表 / 评分编辑 / 评分文件
static void draw_arena_page(Gdiplus::Graphics& gfx, Gdiplus::RectF rList, Gdiplus::RectF rEdit, Gdiplus::RectF rData);
// 对局记录页（定义在 wndproc 之前）：对局列表 / 双方卡组 / 详细记录
static void draw_history_page(Gdiplus::Graphics& gfx, Gdiplus::RectF rList, Gdiplus::RectF rDeck, Gdiplus::RectF rLog);
struct UiButton { Gdiplus::RectF rc; int id; };
static std::vector<UiButton> g_buttons;        // 逻辑坐标；仅 UI 线程读写
static Gdiplus::PointF g_mouse(-1, -1);        // 逻辑坐标
static float g_scale = 1.0f;                   // DPI / 96
static bool g_topmost = false;
// 项目版本（发布包 Kards-Decktip-V2.x.zip）；侧栏底部显示。发布新版本时改 CMakeLists.txt 的 project VERSION 和 README 顶部
static const wchar_t* APP_VERSION = APP_VERSION_W;
static bool g_overlay_on = true;              // 游戏内叠加层开关（主窗口按钮 / Ctrl+Shift+K）

static void round_rect_path(Gdiplus::GraphicsPath& p, Gdiplus::RectF r, float rad) {
    float d = std::min(rad * 2, std::min(r.Width, r.Height));
    p.Reset();
    if (d <= 0) { p.AddRectangle(r); return; }
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
}
static void fill_round(Gdiplus::Graphics& g, Gdiplus::RectF r, float rad, Gdiplus::Color c) {
    Gdiplus::GraphicsPath p; round_rect_path(p, r, rad);
    Gdiplus::SolidBrush b(c); g.FillPath(&b, &p);
}
static void stroke_round(Gdiplus::Graphics& g, Gdiplus::RectF r, float rad, Gdiplus::Color c, float w = 1) {
    Gdiplus::GraphicsPath p; round_rect_path(p, r, rad);
    Gdiplus::Pen pen(c, w); g.DrawPath(&pen, &p);
}
// 渐变圆角填充（默认上→下；horizontal 为左→右）。画刷矩形外扩 1px，避免 GDI+ 渐变边缘回绕出杂色线
static void fill_round_grad(Gdiplus::Graphics& g, Gdiplus::RectF r, float rad, Gdiplus::Color a, Gdiplus::Color b,
                            bool horizontal = false) {
    if (r.Width <= 0 || r.Height <= 0) return;
    Gdiplus::GraphicsPath p; round_rect_path(p, r, rad);
    Gdiplus::RectF br(r.X - 1, r.Y - 1, r.Width + 2, r.Height + 2);
    Gdiplus::LinearGradientBrush lb(br, a, b, horizontal ? Gdiplus::LinearGradientModeHorizontal
                                                         : Gdiplus::LinearGradientModeVertical);
    g.FillPath(&lb, &p);
}
static Gdiplus::Color with_alpha(Gdiplus::Color c, BYTE a) { return Gdiplus::Color(a, c.GetR(), c.GetG(), c.GetB()); }
// 多层柔和投影（暗色主题下为黑色，alpha 按 3 倍放大），spread 为扩散半径，dy 为下移，alpha 为中心处累计不透明度的近似值
static void soft_shadow(Gdiplus::Graphics& g, Gdiplus::RectF r, float rad, float spread, float dy, BYTE alpha) {
    const int N = spread > 16 ? 7 : 4;               // 大扩散需要更多层，否则能看出分层台阶
    for (int i = 0; i < N; ++i) {
        float e = spread * (float)(N - i) / N;
        Gdiplus::RectF s(r.X - e * 0.6f, r.Y - e * 0.4f + dy, r.Width + e * 1.2f, r.Height + e * 1.2f);
        fill_round(g, s, rad + e * 0.6f, with_alpha(ui::SHADOW, (BYTE)std::max(1, std::min(255, alpha * 3) / N)));
    }
}
static void hline(Gdiplus::Graphics& g, float x0, float x1, float y, Gdiplus::Color c) {
    if (x1 <= x0) return;
    Gdiplus::Pen pen(c, 1.0f);
    g.DrawLine(&pen, x0, y, x1, y);
}
// 字体 / 排版格式缓存：GDI+ 每次新建 Font 很贵（每帧几百次文字）。仅 UI 线程使用
static Gdiplus::Font* font_of(float px, bool bold) {
    static std::map<int, Gdiplus::Font*> cache;
    int key = (int)(px * 10) * 2 + (bold ? 1 : 0);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    return cache[key] = new Gdiplus::Font(ui::FONT, px, bold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular,
                                          Gdiplus::UnitPixel);
}
static Gdiplus::StringFormat* format_of(int align, bool wrap) {
    static Gdiplus::StringFormat* cache[6] = {};
    Gdiplus::StringFormat*& sf = cache[align * 2 + (wrap ? 1 : 0)];
    if (!sf) {
        sf = new Gdiplus::StringFormat();
        sf->SetAlignment(align == 0 ? Gdiplus::StringAlignmentNear : align == 1 ? Gdiplus::StringAlignmentCenter
                                                                                : Gdiplus::StringAlignmentFar);
        sf->SetLineAlignment(wrap ? Gdiplus::StringAlignmentNear : Gdiplus::StringAlignmentCenter);
        if (!wrap) { sf->SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap); sf->SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter); }
    }
    return sf;
}
// 文本：单行，超出省略；align 0 左 1 中 2 右
static void text(Gdiplus::Graphics& g, const std::wstring& s, Gdiplus::RectF r, float px, Gdiplus::Color c,
                 bool bold = false, int align = 0, bool wrap = false) {
    if (s.empty()) return;
    Gdiplus::SolidBrush b(c);
    g.DrawString(s.c_str(), -1, font_of(px, bold), r, format_of(align, wrap), &b);
}
static float text_width(Gdiplus::Graphics& g, const std::wstring& s, float px, bool bold = false) {
    Gdiplus::RectF m;
    g.MeasureString(s.c_str(), -1, font_of(px, bold), Gdiplus::PointF(0, 0), &m);
    return m.Width;
}
// 胶囊标签，右对齐到 right；返回左边界
static float pill(Gdiplus::Graphics& g, const std::wstring& s, float right, float cy, Gdiplus::Color bg,
                  Gdiplus::Color fg, float px = 11) {
    float w = text_width(g, s, px, true) + 10;
    Gdiplus::RectF r(right - w, cy - 9.5f, w, 19);
    fill_round(g, r, 9.5f, bg);
    stroke_round(g, r, 9.5f, with_alpha(fg, 0x2A));
    text(g, s, Gdiplus::RectF(r.X, r.Y + 0.5f, r.Width, r.Height), px, fg, true, 1);
    return r.X;
}
// 标签两档：strong = 强调色淡底 + 强调色字；否则中性淡底 + 灰紫字
static float tag(Gdiplus::Graphics& g, const std::wstring& s, float right, float cy, bool strong, float px = 10.5f) {
    return pill(g, s, right, cy, strong ? ui::ACCENT_SOFT : ui::MUTED_BG, strong ? ui::ACCENT_TXT : ui::MUTED_TXT, px);
}
// 数量徽章“×n”：n>1 时强调色淡底，n==1 时只显示淡色文字。右对齐到 right
static void count_chip(Gdiplus::Graphics& g, int n, float right, float cy) {
    std::wstring s = L"×" + std::to_wstring(n);
    float w = std::max(30.f, text_width(g, s, 13, true) + 12);
    Gdiplus::RectF r(right - w, cy - 11, w, 22);
    if (n > 1) {
        fill_round(g, r, 11, ui::ACCENT_SOFT);
        text(g, s, r, 13, ui::ACCENT_TXT, true, 1);
    } else {
        text(g, s, r, 13, ui::SMALL, true, 1);
    }
}
// 原版的“文档”图标（圆角矩形 + 两条横线）
static void doc_icon(Gdiplus::Graphics& g, float cx, float cy, float h, Gdiplus::Color c, float w = 1.6f) {
    float wd = h * 0.74f;
    stroke_round(g, Gdiplus::RectF(cx - wd / 2, cy - h / 2, wd, h), h * 0.22f, c, w);
    Gdiplus::Pen pen(c, w);
    pen.SetStartCap(Gdiplus::LineCapRound); pen.SetEndCap(Gdiplus::LineCapRound);
    g.DrawLine(&pen, cx - wd * 0.22f, cy - h * 0.08f, cx + wd * 0.22f, cy - h * 0.08f);
    g.DrawLine(&pen, cx - wd * 0.22f, cy + h * 0.16f, cx + wd * 0.22f, cy + h * 0.16f);
}
// 卡图圆角缩略图；无图时画原版图标砖
// 卡图缩略图缓存：按设备像素尺寸预先缩放、裁好圆角、描好边（32bppPARGB），绘制时 1:1 贴图，
// 不再每帧做双三次缩放 + 路径裁剪。仅 UI 线程使用；DPI 变化时按新尺寸另建条目
static Gdiplus::Bitmap* tile_bitmap(const std::string& name, int w, int h, float rad_px) {
    static std::map<std::string, Gdiplus::Bitmap*> cache;
    std::string key = name + "#" + std::to_string(w) + "x" + std::to_string(h) + "r" + std::to_string((int)rad_px);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    Gdiplus::Image* img = load_card_art(name);
    Gdiplus::Bitmap* bmp = nullptr;
    if (img && w > 0 && h > 0) {
        bmp = new Gdiplus::Bitmap(w, h, PixelFormat32bppPARGB);
        Gdiplus::Graphics bg(bmp);
        bg.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        bg.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        bg.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        Gdiplus::RectF r(0, 0, (float)w, (float)h);
        Gdiplus::GraphicsPath p; round_rect_path(p, r, rad_px);
        Gdiplus::TextureBrush tb(img, Gdiplus::WrapModeClamp);   // 用纹理画刷填圆角路径：边缘抗锯齿
        // 等比“铺满”：按较大的缩放比填满目标，居中裁掉多余部分（非正方形目标不变形）
        float sc = std::max((float)w / img->GetWidth(), (float)h / img->GetHeight());
        Gdiplus::Matrix fit(sc, 0, 0, sc, (w - img->GetWidth() * sc) / 2, (h - img->GetHeight() * sc) / 2);
        tb.SetTransform(&fit);
        bg.FillPath(&tb, &p);
        Gdiplus::Pen pen(ui::ART_EDGE, 1.0f);
        Gdiplus::GraphicsPath p2; round_rect_path(p2, Gdiplus::RectF(0.5f, 0.5f, w - 1.0f, h - 1.0f), rad_px);
        bg.DrawPath(&pen, &p2);
    }
    return cache[key] = bmp;
}
// scale：当前 Graphics 的“逻辑→设备”缩放（须为纯缩放、无平移）；<=0 用主窗口的 g_scale
static void card_tile(Gdiplus::Graphics& g, const std::string& name, Gdiplus::RectF r, float rad, float scale = 0) {
    const float sc = scale > 0 ? scale : g_scale;
    Gdiplus::Bitmap* bmp = nullptr;
    int dx = (int)lround(r.X * sc), dy = (int)lround(r.Y * sc);
    int dw = (int)lround(r.Width * sc), dh = (int)lround(r.Height * sc);
    if (!name.empty()) bmp = tile_bitmap(name, dw, dh, rad * sc);
    if (bmp) {
        // 设备像素 1:1 贴图（暂时去掉缩放变换；裁剪区保持不变）
        Gdiplus::Matrix m; g.GetTransform(&m);
        g.ResetTransform();
        g.DrawImage(bmp, Gdiplus::Rect(dx, dy, dw, dh), 0, 0, dw, dh, Gdiplus::UnitPixel);
        g.SetTransform(&m);
    } else {
        fill_round_grad(g, r, rad, ui::TILE2, ui::TILE);
        doc_icon(g, r.X + r.Width / 2, r.Y + r.Height / 2, r.Height * 0.42f, ui::TILE_ICON, r.Height > 60 ? 2.2f : 1.4f);
    }
}
static bool hovered(const Gdiplus::RectF& r) { return r.Contains(g_mouse); }
static RECT to_rect(const Gdiplus::RectF& r) {
    return {(LONG)r.X, (LONG)r.Y, (LONG)(r.X + r.Width), (LONG)(r.Y + r.Height)};
}

static const wchar_t* origin_label(int o) {
    return o == ORIGIN_DECK ? L"套牌内" : o == ORIGIN_DECK_GUESS ? L"套牌内?"
         : o == ORIGIN_GENERATED ? L"局内衍生" : L"来源未知";
}

static std::wstring card_label(const std::string& name, int32_t id) {
    std::string zh = zh_of(name);
    if (zh.empty()) zh = name.empty() ? ("#" + std::to_string(id)) : name;
    return widen(zh);
}
// 衍生来源的说明：“由 X 转换” / “来自 X”（精确）/ “推测来自 X”；src 空时为空
static std::wstring src_text(const std::string& src, int how, bool exact) {
    if (src.empty()) return L"";
    if (how == HOW_CONVERT) return L"由 " + card_label(src, 0) + L" 转换";
    return (exact ? L"来自 " : L"推测来自 ") + card_label(src, 0);
}
// 我方牌库行的来源：开局套牌为空；衍生牌给来源，来源未知时注明
static std::wstring deck_src_note(const DeckEntry& e) {
    if (!e.gen) return L"";
    return e.src.empty() ? L"衍生 · 来源未知" : src_text(e.src, e.how, e.exact);
}
// 改了我方某张牌的花费、但不知道是哪张（雷暴等随机效果 / 日志没对上被选中的牌）
static std::wstring cost_note_text(const MatchTracker::CostNote& n) {
    return (n.turn >= 0 ? L"T" + std::to_wstring(turn_round(n.turn)) + L" " : L"") + card_label(n.src, 0) + L"：" + n.what + L"，" + n.tail;
}
// 我方牌库行：费用被效果改过时注明（“花费 0（卡面 4）”）；没改过 / 读不到时为空
static std::wstring deck_cost_note(const DeckEntry& e) {
    const CardDetail* d = detail_of(e.name);
    if (e.cost < 0 || !d || d->cost < 0 || d->cost == e.cost) return L"";
    return L"花费 " + std::to_wstring(e.cost) + L"（卡面 " + std::to_wstring(d->cost) + L"）";
}
// 某系天气的可能选项：“暴雨 2 / 骤雨 4 / 季风雨 6”（with_cost = false 时只列卡名）
static std::wstring weather_options_label(int wx, bool with_cost = true) {
    std::wstring s;
    for (const auto& c : weather_options(wx)) {
        s += (s.empty() ? L"" : L" / ") + card_label(c, 0);
        if (with_cost) if (const CardDetail* d = detail_of(c)) if (d->cost >= 0) s += L" " + std::to_wstring(d->cost);
    }
    return s;
}
static std::wstring card_tip(const std::string& name, int32_t id, const std::wstring& extra) {
    std::ostringstream t;
    t << zh_of(name) << "\n" << name;
    if (id) t << "\nid=" << id;
    std::wstring w = widen(t.str());
    if (!extra.empty()) w += L"\n" + extra;
    if (!name.empty()) w += L"\n（点击查看详情）";
    return w;
}

// 面板标题 + 右侧计数（外观见 panel_chrome）；返回内容区
static Gdiplus::RectF panel(Gdiplus::Graphics& g, Gdiplus::RectF r, const std::wstring& title, const std::wstring& count) {
    text(g, title, Gdiplus::RectF(r.X + 30, r.Y + 13, r.Width - 48, 28), 16, ui::HEAD, true);
    if (!count.empty()) {
        float cw = text_width(g, count, 11, true) + 14;
        Gdiplus::RectF cr(r.X + r.Width - 18 - cw, r.Y + 17, cw, 20);
        fill_round(g, cr, 10, ui::MUTED_BG);
        text(g, count, cr, 11, ui::MUTED_TXT, true, 1);
    }
    return Gdiplus::RectF(r.X + 12, r.Y + 60, r.Width - 24, r.Height - 72);
}
// 面板外观（投影 / 白底 / 描边 / 标题竖条 / 分隔线）：静态，烘焙进背景缓存位图
static void panel_chrome(Gdiplus::Graphics& g, Gdiplus::RectF r) {
    soft_shadow(g, r, 18, 14, 4, 0x16);
    fill_round(g, r, 18, ui::CARD);
    stroke_round(g, r, 18, ui::CARD_EDGE);
    fill_round_grad(g, Gdiplus::RectF(r.X + 18, r.Y + 19, 4, 17), 2, ui::ACCENT2, ui::ACCENT);
    hline(g, r.X + 18, r.X + r.Width - 18, r.Y + 50.5f, ui::HAIR);
}
// 原版列表行：编号列 + 图标砖 + 名称/副行；返回行矩形
static Gdiplus::RectF list_row(Gdiplus::Graphics& g, Gdiplus::RectF r, const std::wstring& badge, Gdiplus::Color badge_c,
                               const std::string& art, const std::wstring& name, const std::wstring& sub,
                               float right_pad, int hl = -1) {
    bool hot = hl < 0 ? hovered(r) : hl != 0;
    fill_round(g, r, 10, hot ? ui::ROW_HOT : ui::ROW);
    stroke_round(g, r, 10, hot ? with_alpha(ui::ACCENT, 0x40) : ui::HAIR);
    if (hot) fill_round_grad(g, Gdiplus::RectF(r.X + 1.5f, r.Y + 9, 3, r.Height - 18), 1.5f, ui::ACCENT2, ui::ACCENT);
    float bx = badge.empty() ? r.X + 10 : r.X + 40;    // 无编号列时图标砖左移，不留空白
    if (!badge.empty()) text(g, badge, Gdiplus::RectF(r.X + 4, r.Y, 34, r.Height), 11.5f, badge_c, true, 1);
    float t = r.Height - 12;
    card_tile(g, art, Gdiplus::RectF(bx, r.Y + 6, t, t), 7);
    float nx = bx + t + 10, nw = r.Width - (nx - r.X) - right_pad;
    if (sub.empty()) {
        text(g, name, Gdiplus::RectF(nx, r.Y, nw, r.Height), 13, ui::NAME);
    } else {
        text(g, name, Gdiplus::RectF(nx, r.Y + 3, nw, r.Height / 2), 13, ui::NAME);
        text(g, sub, Gdiplus::RectF(nx, r.Y + r.Height / 2 - 1, nw, r.Height / 2 - 2), 10.5f, ui::SMALL);
    }
    return r;
}
static void add_button(Gdiplus::Graphics& g, Gdiplus::RectF r, const std::wstring& label, int id, bool primary) {
    bool h = hovered(r);
    if (primary) {
        soft_shadow(g, r, r.Height / 2, 8, 3, 0x30);
        fill_round_grad(g, r, r.Height / 2, h ? ui::ACCENT : ui::ACCENT2, h ? ui::ACCENT_TXT : ui::ACCENT, true);
    } else {
        fill_round(g, r, r.Height / 2, h ? ui::ACCENT_SOFT : ui::SURFACE);
        stroke_round(g, r, r.Height / 2, h ? with_alpha(ui::ACCENT, 0x55) : ui::CARD_EDGE);
    }
    text(g, label, r, 12.5f, primary ? ui::WHITE : (h ? ui::ACCENT_TXT : ui::LIGHT_TXT), true, 1);
    g_buttons.push_back({r, id});
}

// ------------------------------------------------------------------ 面板滚动
// 每个面板的内容区都可滚动：滚轮（悬停在面板上）或拖动右侧滚动条。逻辑坐标；仅 UI 线程读写。
enum PanelId { PNL_MY_DECK = 0, PNL_OPP_DECK, PNL_HINTS, PNL_PLAYED, PNL_DETAIL, PNL_ARENA, PNL_ARENA_EDIT, PNL_OVERLAY,
               PNL_HIST, PNL_HIST_DECK, PNL_HIST_LOG, PNL_COUNT };
// 点击卡牌 → 详情层。g_clicks 每帧重建（逻辑坐标）；详情层打开时只登记详情层内的点击
struct ClickInfo { Gdiplus::RectF rc; std::string card; };
static std::vector<ClickInfo> g_clicks;
static std::vector<std::string> g_detail;       // 详情栈（卡牌 id），空 = 未打开
static int g_detail_stage = 0;                  // 多段开发：详情层正在看第几段（换卡 / 返回时归零）
static Gdiplus::RectF g_detail_box;
static const float SCROLLBAR_W = 10;
struct PanelScroll {
    Gdiplus::RectF frame, view, track, thumb;   // 面板外框 / 内容可视区 / 滚动条轨道 / 滑块
    float off = 0, content = 0;
    bool scrollable() const { return content > view.Height + 0.5f; }
    float max_off() const { return std::max(0.f, content - view.Height); }
    void clamp() { off = std::max(0.f, std::min(off, max_off())); }
};
static PanelScroll g_scroll[PNL_COUNT];
static int g_drag = -1;                          // 正在拖动滚动条的面板
static float g_drag_y0 = 0, g_drag_off0 = 0;

struct Scroller {
    Gdiplus::Graphics& gr;
    PanelScroll& ps;
    float y;                                     // 内容游标（屏幕逻辑坐标）
    Gdiplus::Region saved;
    Scroller(Gdiplus::Graphics& gfx, int id, Gdiplus::RectF frame, Gdiplus::RectF view)
        : gr(gfx), ps(g_scroll[id]) {
        ps.frame = frame; ps.view = view;
        ps.clamp();
        gr.GetClip(&saved);
        gr.SetClip(view, Gdiplus::CombineModeIntersect);
        y = view.Y - ps.off;
    }
    float x() const { return ps.view.X; }
    float w() const { return ps.view.Width - SCROLLBAR_W; }      // 右侧留给滚动条
    bool visible(const Gdiplus::RectF& r) const { return r.Y + r.Height > ps.view.Y && r.Y < ps.view.Y + ps.view.Height; }
    bool hot(const Gdiplus::RectF& r) const { return hovered(r) && ps.view.Contains(g_mouse); }
    void hover(const Gdiplus::RectF& r, const std::wstring& tip) {
        Gdiplus::RectF c;
        if (Gdiplus::RectF::Intersect(c, r, ps.view)) ::g_app.hovers.push_back({to_rect(c), tip});
    }
    void click(const Gdiplus::RectF& r, const std::string& card) {
        Gdiplus::RectF c;
        if (!card.empty() && Gdiplus::RectF::Intersect(c, r, ps.view)) g_clicks.push_back({c, card});
    }
    // 分组小标题
    void section(const std::wstring& title, const std::wstring& right = L"") {
        Gdiplus::RectF r(x() + 4, y, w() - 8, 22);
        if (visible(r)) {
            text(gr, title, r, 11, ui::SUB, true);
            float x0 = r.X + text_width(gr, title, 11, true) + 6, x1 = r.X + r.Width;
            if (!right.empty()) {
                text(gr, right, r, 10.5f, ui::SMALL, false, 2);
                x1 -= text_width(gr, right, 10.5f) + 6;
            }
            hline(gr, x0, x1, r.Y + r.Height / 2 + 0.5f, ui::HAIR);   // 标题与计数之间的细分隔线
        }
        y += 25;
    }
    void note(const std::wstring& s, float h = 26) {
        Gdiplus::RectF r(x() + 4, y, w() - 8, h);
        if (visible(r)) text(gr, s, r, 11.5f, ui::SMALL, false, 0, h > 26);
        y += h + 4;
    }
    void finish() {
        ps.content = y - (ps.view.Y - ps.off);
        ps.clamp();
        gr.SetClip(&saved, Gdiplus::CombineModeReplace);
        ps.track = Gdiplus::RectF(ps.view.X + ps.view.Width - 6, ps.view.Y, 6, ps.view.Height);
        if (!ps.scrollable()) { ps.thumb = Gdiplus::RectF(); return; }
        float th = std::max(28.f, ps.view.Height * ps.view.Height / ps.content);
        float ty = ps.view.Y + (ps.view.Height - th) * (ps.off / ps.max_off());
        ps.thumb = Gdiplus::RectF(ps.track.X, ty, 6, th);    // 命中区仍按 6px 宽
        bool hl = g_drag >= 0 ? (&g_scroll[g_drag] == &ps)
                              : Gdiplus::RectF(ps.track.X - 6, ps.track.Y, 18, ps.track.Height).Contains(g_mouse);
        if (hl) fill_round(gr, ps.track, 3, with_alpha(ui::ACCENT, 0x14));
        float tw = hl ? 6.f : 4.f;                           // 细滚动条，悬停时加宽
        fill_round(gr, Gdiplus::RectF(ps.track.X + 6 - tw, ty, tw, th), tw / 2, hl ? ui::ACCENT : ui::SCROLL);
    }
};

static const wchar_t* origin_short(int o) {
    return o == ORIGIN_DECK ? L"套牌" : o == ORIGIN_DECK_GUESS ? L"套牌?" : o == ORIGIN_GENERATED ? L"衍生" : L"未知";
}
static const wchar_t* WHY_LBL[4] = {L"明牌", L"曾公开", L"置顶", L"洗入"};
static const wchar_t* WHY_TIP[4] = {L"游戏里已公开（如情报揭示）", L"本局曾公开过，之后回到隐藏区",
                                    L"效果将这张确定的卡牌置于牌库顶", L"效果将这张卡洗入牌库（位置未知）"};

static float text_height(Gdiplus::Graphics& g, const std::wstring& s, float width, float px) {
    Gdiplus::Font f(ui::FONT, px, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat sf;
    Gdiplus::RectF m;
    g.MeasureString(s.c_str(), -1, &f, Gdiplus::RectF(0, 0, width, 10000), &sf, &m);
    return m.Height;
}
static std::wstring first_line(const char* s) {
    std::string t = s ? s : "";
    size_t n = t.find('\n');
    return widen(n == std::string::npos ? t : t.substr(0, n));
}
static std::wstring stats_line(const CardDetail* d) {
    if (!d) return L"";
    std::wstring s;
    if (d->cost >= 0) s += L"花费 " + std::to_wstring(d->cost);
    if (d->op >= 0) s += L" · 行动 " + std::to_wstring(d->op);
    if (d->atk >= 0 && d->def >= 0) s += L" · 攻 " + std::to_wstring(d->atk) + L" / 防 " + std::to_wstring(d->def);
    return s;
}

// 卡牌详情层：描述 + 数值；来源卡再列出衍生 / 开发的可能选项（可继续点开，“返回”回到上一张）
static void draw_detail(Gdiplus::Graphics& gfx, float W, float H) {
    if (g_detail.empty()) { g_detail_box = Gdiplus::RectF(); return; }
    g_app.hovers.clear(); g_clicks.clear(); g_buttons.clear();   // 背后的面板不可交互
    { Gdiplus::SolidBrush dim(ui::DIM); gfx.FillRectangle(&dim, 0.f, 0.f, W, H); }
    float bw = std::min(580.f, W - 80), bh = std::min(700.f, H - 60);
    Gdiplus::RectF box((W - bw) / 2, (H - bh) / 2, bw, bh);
    g_detail_box = box;
    soft_shadow(gfx, box, 22, 24, 8, 0x46);
    fill_round(gfx, box, 22, ui::CARD);
    {   // 顶部淡色渐变头图带（仅上半圆角）
        Gdiplus::GraphicsPath clip; round_rect_path(clip, box, 22);
        Gdiplus::Region saved; gfx.GetClip(&saved);
        gfx.SetClip(&clip, Gdiplus::CombineModeIntersect);
        Gdiplus::RectF band(box.X, box.Y, box.Width, 136);
        Gdiplus::LinearGradientBrush lb(Gdiplus::RectF(band.X, band.Y - 1, band.Width, band.Height + 2),
                                        ui::ACCENT_SOFT, ui::CARD, Gdiplus::LinearGradientModeVertical);
        gfx.FillRectangle(&lb, band);
        gfx.SetClip(&saved, Gdiplus::CombineModeReplace);
    }
    stroke_round(gfx, box, 22, ui::HAIR_HI);   // 比面板描边亮一档，和暗化后的背景分开

    const std::string id = g_detail.back();
    const CardDetail* d = detail_of(id);
    const CardGen* gn = gen_any(id);
    Gdiplus::RectF art(box.X + 26, box.Y + 26, 88, 88);
    soft_shadow(gfx, art, 14, 10, 4, 0x28);
    card_tile(gfx, id, art, 14);
    float tx = box.X + 132, tw = box.Width - 132 - 120;
    text(gfx, card_label(id, 0), Gdiplus::RectF(tx, box.Y + 26, tw + 60, 32), 21, ui::TITLE, true);
    std::wstring meta;
    if (d) for (const char* p : {d->type, d->nation, d->rarity})
        if (p && p[0]) meta += (meta.empty() ? L"" : L" · ") + widen(p);
    text(gfx, meta.empty() ? widen(id) : meta, Gdiplus::RectF(tx, box.Y + 60, tw + 100, 20), 12, ui::SUB);
    {   // 数值：每项一个小胶囊
        float px = tx;
        auto stat_pill = [&](const std::wstring& k, int v) {
            std::wstring s = k + L" " + std::to_wstring(v);
            float w = text_width(gfx, s, 12, true) + 16;
            Gdiplus::RectF r(px, box.Y + 86, w, 24);
            fill_round(gfx, r, 12, ui::SURFACE);
            stroke_round(gfx, r, 12, with_alpha(ui::ACCENT, 0x40));
            text(gfx, s, r, 12, ui::ACCENT_TXT, true, 1);
            px += w + 6;
        };
        if (d && d->cost >= 0) stat_pill(L"花费", d->cost);
        if (d && d->op >= 0) stat_pill(L"行动", d->op);
        if (d && d->atk >= 0 && d->def >= 0) { stat_pill(L"攻", d->atk); stat_pill(L"防", d->def); }
    }
    // 关闭 / 返回
    Gdiplus::RectF bc(box.X + box.Width - 48, box.Y + 18, 30, 30);
    fill_round(gfx, bc, 15, hovered(bc) ? ui::ACCENT_SOFT : ui::SURFACE);
    stroke_round(gfx, bc, 15, hovered(bc) ? with_alpha(ui::ACCENT, 0x55) : ui::CARD_EDGE);
    {
        Gdiplus::Pen pen(hovered(bc) ? ui::ACCENT_TXT : ui::LIGHT_TXT, 1.5f);
        pen.SetStartCap(Gdiplus::LineCapRound); pen.SetEndCap(Gdiplus::LineCapRound);
        float mx = bc.X + 15, my = bc.Y + 15;
        gfx.DrawLine(&pen, mx - 5, my - 5, mx + 5, my + 5); gfx.DrawLine(&pen, mx - 5, my + 5, mx + 5, my - 5);
    }
    g_buttons.push_back({bc, BTN_DETAIL_CLOSE});
    if (g_detail.size() > 1)
        add_button(gfx, Gdiplus::RectF(box.X + box.Width - 132, box.Y + 18, 76, 30), L"‹ 返回", BTN_DETAIL_BACK, false);

    Scroller sc(gfx, PNL_DETAIL, box, Gdiplus::RectF(box.X + 22, box.Y + 136, box.Width - 40, box.Height - 154));
    auto para = [&](const std::wstring& s, float px, Gdiplus::Color c) {
        float h = text_height(gfx, s, sc.w() - 8, px) + 4;
        Gdiplus::RectF r(sc.x() + 4, sc.y, sc.w() - 8, h);
        if (sc.visible(r)) text(gfx, s, r, px, c, false, 0, true);
        sc.y += h + 8;
    };
    sc.section(L"卡牌描述");
    para(d && d->text[0] ? widen(d->text) : L"暂无描述数据", 13.5f, ui::NAME);
    if (gn) {
        // 多段开发：按段查看（分段按钮），每段只列该段的候选
        const auto stages = gen_stages(gn);
        const int si = stages.size() > 1 ? std::max(0, std::min(g_detail_stage, (int)stages.size() - 1)) : -1;
        const auto cands = si >= 0 ? stages[si].cands : gen_cands(gn);
        const size_t extra = si >= 0 ? stages[si].reserve_extra : gen_reserve_extra(gn);
        sc.y += 4;
        sc.section(gn->kind == GEN_FORECAST ? L"预报 · 可能的天气" : gn->kind == GEN_FIXED ? L"衍生 · 卡面指定"
                   : L"开发 / 随机 · 可能选项", cands.empty() ? L"" : (std::to_wstring(cands.size()) + L" 种"));
        if (si < 0) para(widen(gn->label) + (gn->deck ? L"（进入卡组）" : L"（加入手牌）"), 12, ui::BODY);
        else {
            para(L"分 " + std::to_wstring(stages.size()) + L" 段开发，每段的候选不同，选择要查看的一段：", 12, ui::BODY);
            float bx = sc.x() + 4;
            for (size_t i = 0; i < stages.size() && BTN_STAGE0 + (int)i < BTN_STAGE_END; ++i) {
                std::wstring t = L"第 " + std::to_wstring(i + 1) + L" 段";
                if (!stages[i].cands.empty()) t += L" · " + std::to_wstring(stages[i].cands.size()) + L" 种";
                float w = text_width(gfx, t, 12.5f, true) + 28;
                Gdiplus::RectF r(bx, sc.y, w, 30);
                if (sc.visible(r)) add_button(gfx, r, t, BTN_STAGE0 + (int)i, (int)i == si);
                bx += w + 8;
            }
            sc.y += 38;
            para(widen(stages[si].label) + (gn->deck ? L"（进入卡组）" : L"（加入手牌）"), 12, ui::NAME);
            if (stages[si].cands.empty()) para(L"候选取决于对局中的卡组，无法列出", 11, ui::SUB);
        }
        if (extra)
            para(L"预备模式：另含 " + std::to_wstring(extra) + L" 张预备卡牌", 11, ui::SUB);
        const float RH = 44;
        const size_t first_reserve = cands.size() - std::min(cands.size(), extra);   // rcands 追加在末尾
        for (size_t ci = 0; ci < cands.size(); ++ci) {
            const std::string& c = cands[ci];
            Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
            sc.y += RH + 5;
            if (!sc.visible(r)) continue;
            const CardDetail* cd = detail_of(c);
            std::wstring badge = cd && cd->cost >= 0 ? (L"K" + std::to_wstring(cd->cost)) : L"";
            std::wstring sub = (ci >= first_reserve ? L"预备 · " : L"") + (cd ? first_line(cd->text) : L"");
            list_row(gfx, r, badge, ui::NUM, c, card_label(c, 0), sub, 8, sc.hot(r) ? 1 : 0);
            std::wstring tip = cd ? widen(cd->text) : L"";
            if (cd && !stats_line(cd).empty()) tip = stats_line(cd) + L"\n" + tip;
            sc.hover(r, card_tip(c, 0, tip));
            sc.click(r, c);
        }
    }
    sc.finish();
}

static void open_detail(const std::string& card, bool push) {
    if (!push) g_detail.clear();
    if (!g_detail.empty() && g_detail.back() == card) return;
    g_detail.push_back(card);
    g_detail_stage = 0;
    g_scroll[PNL_DETAIL].off = 0;
}

// 牌库里的身材（流星等）：“身材 4/4”；不适用时为空
static std::wstring stats_text(int atk, int def) {
    return atk >= 0 && def > 0 ? L"身材 " + std::to_wstring(atk) + L"/" + std::to_wstring(def) : L"";
}
static std::wstring join_sub(const std::wstring& a, const std::wstring& b) { return a.empty() ? b : b.empty() ? a : a + L" · " + b; }

// ------------------------------------------------------- 主窗口 / 游戏内叠加层共用的汇总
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
    L"我方打出巨人计算机 / 直布罗陀巨岩时，得到的复制来自对方当时的卡组。\n"
    L"巨人计算机可能重复复制同一张牌，所以同名复制不论几张都只算至少 1 张。\n"
    L"对方之后公开打出 / 明牌了同名的牌，或当时在库的牌都已离开牌库时扣除；之后被抽走的看不到，可能已在对方手里";

// 对方牌库：牌库顶（明牌 / 置顶，按顺序）+ 已知在库（洗入 / 曾公开放回，按卡名·原因·来源汇总）+ 未知张数
struct OppDeckSummary {
    struct InDeck { std::string name; int why; std::string src; int n; int atk = -1, def = -1; };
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
            return p.name == k.name && p.why == k.why && p.src == k.src && p.atk == k.atk && p.def == k.def; });
        if (it == o.inside.end()) o.inside.push_back({k.name, k.why, k.src, 1, k.atk, k.def}); else ++it->n;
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
};
static std::vector<HandSlot> opp_hand_slots(const TrackerView& v, const MatchTracker& tr) {
    std::vector<HandSlot> out;
    if (!v.in_match) return out;
    for (int32_t id : v.opp_hand_ids) {
        HandSlot h; h.id = id;
        for (const auto& k : tr.known)
            if (k.section == KNOWN_OPP_HAND && k.id == id) { h.name = k.name; h.why = k.why; break; }
        for (const auto& gh : tr.gen_hints)
            if (gh.id == id && gh.where == LOC_HAND) {
                h.gen = true; h.src = gh.src; h.turn = gh.turn; h.wx = gh.wx; h.conv = gh.how == HOW_CONVERT;
                if (h.name.empty()) h.name = gh.name;
                break;
            }
        if (!h.gen && id_generated(id)) h.gen = true;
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
                return x.name == h.name && x.gen == h.gen && x.src == h.src && x.conv == h.conv; });
            if (it == named.end()) {
                HandGroup x; x.kind = HG_NAMED; x.name = h.name; x.src = h.src; x.why = h.why; x.gen = h.gen; x.turn = h.turn;
                x.conv = h.conv;
                named.push_back(x);
                it = named.end() - 1;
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

    std::lock_guard<std::mutex> lk(g_app.mtx);
    g_app.hovers.clear();
    const TrackerView& v = g_app.view;
    const Snapshot& s = v.s;
    const MatchTracker& tr = g_app.tracker;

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
    Gdiplus::RectF side(18, 18, 184, H - 36), logo(38, 44, 40, 40), nav(30, 148 + g_page * 48.f, 160, 42);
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

    // ---- 背景 + 静态外观：渐变底、柔光、侧栏、各面板投影与白底（大面积抗锯齿 / 多层投影很贵：
    //      按窗口尺寸 + 面板布局缓存成位图，1:1 贴图）----
    {
        static Gdiplus::Bitmap* bg = nullptr;
        static int bgw = 0, bgh = 0;
        static float bg_hint = -1;
        static int bg_page = -1;
        if (!bg || bgw != rc.right || bgh != rc.bottom || bg_hint != hint_h || bg_page != g_page) {
            bg_page = g_page;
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
            fill_round_grad(bgg, Gdiplus::RectF(nav.X + 6, nav.Y + 11, 3, 20), 1.5f, ui::ACCENT2, ui::ACCENT);
            if (g_page == PAGE_OVERLAY) for (const auto& r : {rMaster, rWins}) panel_chrome(bgg, r);
            else if (g_page == PAGE_ARENA) for (const auto& r : {rArList, rArEdit, rArData}) panel_chrome(bgg, r);
            else if (g_page == PAGE_HISTORY) for (const auto& r : {rHiList, rHiDeck, rHiLog}) panel_chrome(bgg, r);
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
        const wchar_t* names[PAGE_COUNT] = {L"实时记牌", L"悬浮窗", L"竞技场", L"对局记录"};
        for (int pg = 0; pg < PAGE_COUNT; ++pg) {
            Gdiplus::RectF r(30, 148 + pg * 48.f, 160, 42);
            const bool act = pg == g_page;
            if (!act && hovered(r)) fill_round(gfx, r, 12, with_alpha(ui::SURFACE, 0x90));
            Gdiplus::Color ic = act ? ui::ACCENT : ui::NAV;
            if (pg == PAGE_LIVE) doc_icon(gfx, 54, r.Y + 21, 16, ic);
            else if (pg == PAGE_ARENA) {   // 竞技场图标：五角星（评分）
                Gdiplus::PointF pts[10];
                for (int k = 0; k < 10; ++k) {
                    const float a = -1.5707963f + k * 0.6283185f, rad = k % 2 ? 3.6f : 8.5f;
                    pts[k] = Gdiplus::PointF(54 + rad * std::cos(a), r.Y + 22 + rad * std::sin(a));
                }
                Gdiplus::Pen pen(ic, 1.6f);
                pen.SetLineJoin(Gdiplus::LineJoinRound);
                gfx.DrawPolygon(&pen, pts, 10);
            } else if (pg == PAGE_HISTORY) {   // 对局记录图标：时钟
                Gdiplus::Pen pen(ic, 1.6f);
                pen.SetStartCap(Gdiplus::LineCapRound); pen.SetEndCap(Gdiplus::LineCapRound);
                gfx.DrawEllipse(&pen, 46.f, r.Y + 13, 16.f, 16.f);
                gfx.DrawLine(&pen, 54.f, r.Y + 21, 54.f, r.Y + 16.5f);
                gfx.DrawLine(&pen, 54.f, r.Y + 21, 57.5f, r.Y + 23);
            } else {   // 悬浮窗图标：两个叠放的小窗
                Gdiplus::Pen pen(ic, 1.6f);
                gfx.DrawRectangle(&pen, 46.f, r.Y + 13, 13.f, 10.f);
                gfx.DrawRectangle(&pen, 50.f, r.Y + 18, 13.f, 10.f);
            }
            text(gfx, names[pg], Gdiplus::RectF(74, r.Y, 110, 42), 14, act ? ui::NAV_ACT : ui::NAV, act);
            if (!act) g_buttons.push_back({r, BTN_PAGE0 + pg});
        }
    }

    // 状态卡
    Gdiplus::RectF st(32, H - 268, 156, 122);
    fill_round(gfx, st, 16, ui::SURFACE);
    stroke_round(gfx, st, 16, ui::HAIR);
    {
        Gdiplus::Color dc = g_app.status_kind == 1 ? ui::OK : g_app.status_kind == 2 ? ui::ERR : ui::WAIT;
        Gdiplus::SolidBrush halo(with_alpha(dc, 0x38)), db(dc);
        gfx.FillEllipse(&halo, st.X + 12, st.Y + 17, 14.f, 14.f);   // 状态点外圈光晕
        gfx.FillEllipse(&db, st.X + 15.5f, st.Y + 20.5f, 7.f, 7.f);
        std::wstring head = g_app.status_kind == 1 ? (L"已连接 · " + widen(s.client))
                          : g_app.status_kind == 2 ? L"连接异常" : L"等待游戏";
        text(gfx, head, Gdiplus::RectF(st.X + 32, st.Y + 12, st.Width - 40, 24), 12.5f, ui::HEAD, true);
        hline(gfx, st.X + 14, st.X + st.Width - 14, st.Y + 44.5f, ui::HAIR);
        std::wstring turn = (g_app.status_kind == 1 && v.in_match) ? (L"第 " + std::to_wstring(turn_round(s.turn)) + L" 回合")
                          : g_app.status_kind == 1 ? L"不在对局中" : L"—";
        text(gfx, turn, Gdiplus::RectF(st.X + 14, st.Y + 52, st.Width - 24, 22), 13, ui::NAME, true);
        std::wstring det = g_app.status_kind == 1 ? std::wstring() : g_app.status;
        if (g_app.status_kind == 1 && g_app.unstable_run >= UNSTABLE_SHOW) det = L"游戏正在结算，稍后自动恢复";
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
    text(gfx, g_page == PAGE_OVERLAY ? L"悬浮窗" : g_page == PAGE_ARENA ? L"竞技场" : g_page == PAGE_HISTORY ? L"对局记录" : L"实时记牌",
         Gdiplus::RectF(cx0, 32, 400, 40), 26, ui::TITLE, true);
    text(gfx, g_page == PAGE_OVERLAY ? L"选择在游戏画面上显示哪些悬浮窗；悬浮窗标题栏的“–”可把它最小化成小条"
            : g_page == PAGE_ARENA ? L"给竞技场卡池的卡打分，选牌时在候选卡上方显示；可保存多套评分方案"
            : g_page == PAGE_HISTORY ? L"查看以前的对局：胜负、双方卡组和每回合的记录，点卡牌看详情"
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
        std::wstring lbl = g_app.status_kind == 1 ? (widen(s.client) + L" 客户端") : L"未连接";
        float lw = text_width(gfx, lbl, 11, true) + 28;
        Gdiplus::RectF pr(W - 150 - lw, 69, lw, 24);
        fill_round(gfx, pr, 12, ui::SURFACE);
        stroke_round(gfx, pr, 12, ui::CARD_EDGE);
        Gdiplus::SolidBrush db(g_app.status_kind == 1 ? ui::OK : g_app.status_kind == 2 ? ui::ERR : ui::WAIT);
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
        std::wstring sub = join_sub(join_sub(src_text(k.src, k.how, k.exact), stats_text(k.atk, k.def)),
                                    k.pos > 0 ? (L"距牌库顶第 " + std::to_wstring(k.pos) + L" 张") : L"位置未知");
        std::wstring nm = k.name.empty() ? L"未知卡牌" : card_label(k.name, k.id);
        list_row(gfx, r, badge, k.pos == 1 ? ui::ACCENT_TXT : ui::NUM, k.name, nm, sub, 58, sc.hot(r) ? 1 : 0);
        tag(gfx, WHY_LBL[k.why], r.X + r.Width - 10, r.Y + RH / 2, k.why != WHY_SEEN);
        std::wstring extra = std::wstring(sec) + L" · " + WHY_TIP[k.why];
        if (k.name.empty()) extra += L"\n不知道是哪张牌";
        extra += k.pos > 0 ? (L"\n距牌库顶第 " + std::to_wstring(k.pos) + L" 张") : L"\n位置暂时未知";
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
            std::wstring sub = join_sub(join_sub(join_sub(deck_src_note(e), deck_cost_note(e)), stats_text(e.atk, e.def)),
                                        e.shuffled ? (L"含局内洗入 " + std::to_wstring(e.shuffled) + L" 张") : L"");
            list_row(gfx, r, L"", ui::NUM, e.name, card_label(e.name, 0), sub, 64, sc.hot(r) ? 1 : 0);
            count_chip(gfx, e.count, r.X + r.Width - 10, r.Y + RH / 2);
            std::wstring extra = L"牌库剩余 " + std::to_wstring(e.count) + L" 张";
            if (e.shuffled) extra += L"（其中局内洗入 " + std::to_wstring(e.shuffled) + L" 张）";
            if (!deck_cost_note(e).empty()) extra += L"\n当前" + deck_cost_note(e);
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
            std::wstring sub = join_sub(stats_text(row.atk, row.def), why == WHY_SHUFFLED ? L"局内洗入" : L"曾公开后回库");
            if (!row.src.empty()) sub += L" · 来自 " + card_label(row.src, 0);
            list_row(gfx, r, L"×" + std::to_wstring(n), ui::ACCENT_TXT, nm, card_label(nm, 0), sub, 58, sc.hot(r) ? 1 : 0);
            tag(gfx, WHY_LBL[why], r.X + r.Width - 10, r.Y + RH / 2, why == WHY_SHUFFLED);
            sc.hover(r, card_tip(nm, 0, L"对方牌库 · 已知 " + std::to_wstring(n) + L" 张\n" + WHY_TIP[why]));
            sc.click(r, nm);
        }
        if (!tr.intel.empty()) {                     // 巨人计算机 / 直布罗陀巨岩看到的对方卡组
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
            list_row(gfx, r, L"T" + std::to_wstring(turn_round(gp.first_turn)), ui::NUM, gp.name, card_label(gp.name, id0),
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

// ------------------------------------------------------------ 局内计数（悬浮窗用）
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
// 对方牌库窗的次级开关：列出“牌库情报”一段（巨人计算机 / 直布罗陀巨岩看到的对方卡组；存 overlay.ini 的 opp_intel）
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
// 一张对方手牌如果是反制 cm（卡面 base），它当前最低（want_max：最高）可能的花费；by 收集改过花费的来源
static int counter_cost(const MatchTracker& tr, int32_t id, const std::string& cm, int base, std::vector<std::string>& by,
                        bool want_max = false) {
    int c = base;
    auto apply = [&](const CostRule* r, const std::string& src, bool unsure) {
        if (!r || c < 0 || !cost_filter_ok(r->filter, cm, c)) return;
        int nc = r->set ? r->val : c + r->val;
        if (r->val < 0 && !r->set && nc < r->floor) nc = std::min(c, r->floor);   // “花费至少为 1”
        nc = std::max(0, nc);
        if (unsure && (want_max ? nc < c : nc > c)) return;   // 不一定作用到这张：求最低时加费不算，求最高时减费不算
        if (nc != c && std::find(by.begin(), by.end(), src) == by.end()) by.push_back(src);
        c = nc;
    };
    for (const auto& m : tr.opp_deck_mods) if (m.ids.count(id)) apply(m.rule, m.src, m.pre);   // 在卡组里时受到的先发生
    for (const auto& m : tr.opp_hand_mods) if (m.ids.count(id)) apply(m.rule, m.src, m.random || m.pre);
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
    auto consider = [&](int32_t id, const std::string& cm, bool known, const std::string& gsrc) {
        const CardDetail* d = detail_of(cm);
        if (!d || d->cost < 0) return;
        std::vector<std::string> by, by_max;
        const int c = counter_cost(tr, id, cm, d->cost, by);
        const int cmax = counter_cost(tr, id, cm, d->cost, by_max, true);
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
        for (const auto& c : cands) consider(h.id, c, known, any ? std::string() : gsrc);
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
// ================================================================ 游戏内悬浮窗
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
static const float SLOTS_W = PANEL_W, SLOTS_HEAD = CARD_HEAD, SLOTS_LINE = 24;   // 炸槽计数（信息卡）：每行高
static const float ATK_W = COUNTER_W, ATK_H = COUNTER_H;          // 场攻（计数器）
static const float FAT_W = COUNTER_W, FAT_H = COUNTER_H;          // 疲劳（计数器）
static const float UP_W = PANEL_W, UP_HEAD = CARD_HEAD, UP_BODY = 48;        // 起义（信息卡）：内容高
static const float D73_W = PANEL_W, D73_HEAD = CARD_HEAD, D73_MAX = 0.6f;    // 七十三联队（信息卡）：最高占画面比例
static const float LAST_W = PANEL_W, LAST_HEAD = CARD_HEAD;                  // 上一个阵亡（信息卡）
static const float UPG_W = PANEL_W, UPG_HEAD = CARD_HEAD, UPG_MAX = 0.6f;    // 乌拉尔类卡牌（信息卡）：最高占画面比例
static const float CHIP_H = 20, CHIP_GAP = 4;                     // 候选卡名小标签：高 / 间距
static const float GRAVE_W = PANEL_W, GRAVE_MAX = 0.5f;           // 坟场（列表面板）：默认最高占画面比例
static const float CM_W = PANEL_W, CM_MAX = 0.3f;                                  // 反制提示（列表面板）：默认最高占画面比例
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
    r.sub = join_sub(src_text(k.src, k.how, k.exact), stats_text(k.atk, k.def));
    r.right = WHY_LBL[k.why];
    r.strong = k.why != WHY_SEEN;
    return r;
}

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
            r.sub = join_sub(join_sub(join_sub(deck_src_note(e), deck_cost_note(e)), stats_text(e.atk, e.def)),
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
                r.sub = join_sub(stats_text(p.atk, p.def), p.why == WHY_SHUFFLED ? L"局内洗入" : L"曾公开后回库");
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
        // 牌库情报（巨人计算机 / 直布罗陀巨岩看到的对方卡组）：对方牌库窗里的一段，次级开关 g_opp_intel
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
// 起义 / 七十三联队 / 上一个阵亡 / 乌拉尔工厂只在相关时显示；坟场（我方 / 对方各一个）在对局中一直显示，可拖底边调高
enum OvPanelId { OVP_HAND = 0, OVP_MY, OVP_OPP, OVP_SLOTS, OVP_ATK_MY, OVP_ATK_OPP, OVP_FAT_MY, OVP_FAT_OPP,
                 OVP_UPRISING, OVP_D73_MY, OVP_D73_OPP, OVP_LAST_MY, OVP_LAST_OPP, OVP_UPGRADE, OVP_GRAVE_MY, OVP_GRAVE_OPP,
                 OVP_COUNTER, OVP_DRAFT, OVP_DETAIL, OVP_COUNT };
static const int OVP_SAVED = OVP_DETAIL;      // 详情窗之前的窗保存位置；详情窗跟随点击处，不保存
static_assert(OVP_COUNT <= BTN_OVMIN0 - BTN_OVW0 && OVP_COUNT <= BTN_OVRESET0 - BTN_OVMIN0 && OVP_COUNT <= BTN_OVCAT0 - BTN_OVRESET0,
              "overlay page button id ranges overlap: widen BTN_OVW0 / BTN_OVMIN0 / BTN_OVRESET0 / BTN_OVCAT0");
static bool ov_pill(int id) { return id == OVP_ATK_MY || id == OVP_ATK_OPP || id == OVP_FAT_MY || id == OVP_FAT_OPP; }
static bool ov_minimizable(int id) { return !ov_pill(id) && id != OVP_DRAFT; }   // 场攻 / 疲劳只有一行、选牌提示附在卡牌上，不需要最小化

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
    // 运行时
    float scroll = 0, content = 0, view = 0; // 设计坐标
    RECT rc{};                               // 屏幕矩形（设备像素）
    bool shown = false;
    HDC mem = nullptr; HBITMAP bmp = nullptr, old = nullptr; void* bits = nullptr; int bw = 0, bh = 0;
    Gdiplus::RectF head;                     // 拖动移动区（设计坐标，窗口内）
    Gdiplus::RectF grip;                     // 拖动调高区（底边；空 = 不可调高）
    Gdiplus::RectF sbar, thumb;              // 滚动条命中区（轨道 / 滑块；空 = 内容放得下）
    std::vector<OvClick> clicks;             // 每次绘制重建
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
        // 右上：明置卡的费用
        float cost_w = 0;
        if (const CardDetail* cd = named ? detail_of(hg.name) : nullptr)
            if (cd->cost >= 0) {
                Gdiplus::RectF cc(s.X + s.Width - 25, s.Y + 7, 19, 18);
                fill_round(g, cc, 5, ui::ACCENT);
                text(g, std::to_wstring(cd->cost), cc, 10.5f, ui::WHITE, true, 1);
                cost_w = 24;
            }
        // 标题
        if (hg.kind == HG_UNKNOWN) {
            text(g, L"未知卡牌", Gdiplus::RectF(s.X + 11, s.Y + 6, s.Width - 17, 22), 13, ui::LIGHT_TXT, true);
            text(g, L"×" + std::to_wstring(hg.n), Gdiplus::RectF(s.X + 11, s.Y + 26, s.Width - 40, 30), 22, ui::TITLE, true);
        } else if (named) {
            text(g, card_label(hg.name, 0), Gdiplus::RectF(s.X + 11, s.Y + 6, s.Width - 17 - cost_w, 22), 13, ui::TITLE, true);
            if (hg.gen && !hg.src.empty())
                text(g, L"由 " + card_label(hg.src, 0) + (hg.conv ? L" 转换" : L" 衍生"), Gdiplus::RectF(s.X + 11, s.Y + 29, s.Width - 17, 18),
                     10, ui::BODY);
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
    if (p.minimized) ov_paint_mini(gfx, id, p, w / k, h / k, g_ov_data);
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
    else if (id == OVP_DRAFT) ov_paint_draft(gfx, p, w / k, h / k, g_ov_data);
    else if (id == OVP_DETAIL) ov_paint_detail(gfx, p, w / k, h / k, k, false);
    else ov_paint_side(gfx, id, p, w / k, h / k, g_ov_data, k);
}
static void ov_present(int id) {
    OvWin& p = g_ov[id];
    if (!p.hwnd || !p.mem) return;
    POINT pos{p.rc.left, p.rc.top}, src{0, 0};
    SIZE sz{p.bw, p.bh};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    HDC screen = GetDC(nullptr);
    UpdateLayeredWindow(p.hwnd, screen, &pos, &sz, p.mem, &src, 0, &bf, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
    if (!p.shown) { ShowWindow(p.hwnd, SW_SHOWNOACTIVATE); p.shown = true; }
    SetWindowPos(p.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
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
                                          L"grave_my", L"grave_opp", L"counter", L"draft", L"detail"};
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
        wchar_t buf[16];
        swprintf(buf, 16, L"%d %d", g_ov[i].enabled ? 1 : 0, g_ov[i].minimized ? 1 : 0);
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
        int e = 1, m = 0;
        if (swscanf_s(buf, L"%d %d", &e, &m) == 2) { g_ov[i].enabled = e != 0; g_ov[i].minimized = m != 0; }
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
    OvLayout L = ov_layout(G, k, g_ov_data);
    g_ov_hand_sw = L.hand_sw;
    for (int id = 0; id < OVP_COUNT; ++id) {
        OvWin& p = g_ov[id];
        if (!L.show[id]) { ov_hide(id); continue; }
        const RECT& r = L.rc[id];
        bool sized = (r.right - r.left) != (p.rc.right - p.rc.left) || (r.bottom - r.top) != (p.rc.bottom - p.rc.top);
        bool moved = r.left != p.rc.left || r.top != p.rc.top;
        p.rc = r;
        if (redraw || sized || rescale || !p.shown || !p.mem) ov_paint(id);
        if (redraw || sized || moved || rescale || !p.shown) ov_present(id);
    }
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
    ov_save();
    overlay_tick(false);
}

// ---- 主窗口“悬浮窗”页
// 开关：开 = 强调色底、圆钮在右；关 = 灰底、圆钮在左。登记为按钮 id
static void draw_switch(Gdiplus::Graphics& g, Gdiplus::RectF r, bool on, int id) {
    const bool h = hovered(r);
    if (on) fill_round_grad(g, r, r.Height / 2, ui::ACCENT2, ui::ACCENT, true);
    else { fill_round(g, r, r.Height / 2, h ? ui::ACCENT_SOFT : ui::MUTED_BG); stroke_round(g, r, r.Height / 2, ui::CARD_EDGE); }
    const float d = r.Height - 6;
    Gdiplus::SolidBrush kb(on ? ui::WHITE : ui::LIGHT_TXT);
    g.FillEllipse(&kb, on ? r.X + r.Width - 3 - d : r.X + 3, r.Y + 3, d, d);
    g_buttons.push_back({r, id});
}
// 悬浮窗页左侧的分类栏：每类列出哪些窗（每个窗恰好属于一类，--filter-selftest 检查）
struct OvCat { const wchar_t* name; std::vector<int> ids; };
static const OvCat kOvCats[] = {
    {L"卡牌计数", {OVP_ATK_MY, OVP_ATK_OPP, OVP_FAT_MY, OVP_FAT_OPP, OVP_SLOTS, OVP_UPRISING, OVP_D73_MY, OVP_D73_OPP,
                  OVP_LAST_MY, OVP_LAST_OPP, OVP_UPGRADE}},
    {L"牌库、手牌与坟场", {OVP_HAND, OVP_MY, OVP_OPP, OVP_COUNTER, OVP_GRAVE_MY, OVP_GRAVE_OPP}},
    {L"竞技场", {OVP_DRAFT}},
    {L"卡牌详情", {OVP_DETAIL}},
};
static const int OV_CAT_COUNT = (int)(sizeof(kOvCats) / sizeof(kOvCats[0]));
static int g_ov_cat = 0;                     // 悬浮窗页当前选中的分类
static void draw_overlay_page(Gdiplus::Graphics& gfx, Gdiplus::RectF rMaster, Gdiplus::RectF rWins) {
    // 总开关
    {
        Gdiplus::RectF in = panel(gfx, rMaster, L"游戏内悬浮窗", g_overlay_on ? L"已开启" : L"已关闭");
        text(gfx, L"总开关：关闭后全部悬浮窗隐藏", Gdiplus::RectF(in.X + 8, in.Y + 2, in.Width - 100, 24), 13.5f, ui::NAME, true);
        text(gfx, L"悬浮窗贴合游戏窗口，只在游戏处于前台时显示，不抢游戏焦点 · 快捷键 Ctrl+Shift+K",
             Gdiplus::RectF(in.X + 8, in.Y + 28, in.Width - 100, 36), 11.5f, ui::SUB, false, 0, true);
        draw_switch(gfx, Gdiplus::RectF(in.X + in.Width - 62, in.Y + 14, 52, 28), g_overlay_on, BTN_OVERLAY);
    }
    // 各悬浮窗：左侧分类栏（点击切换），右侧是该分类下各窗的开关 / 最小化 / 复位
    int on_total = 0;
    for (const auto& w : g_ov) on_total += w.enabled ? 1 : 0;
    Gdiplus::RectF in = panel(gfx, rWins, L"各个悬浮窗",
                              std::to_wstring(OVP_COUNT) + L" 个 · 已开 " + std::to_wstring(on_total));
    struct Item { const wchar_t* name; const wchar_t* desc; };
    static const Item items[OVP_COUNT] = {
        {L"对方手牌条", L"画面上方：对方手牌张数，已知 / 衍生卡位带卡图"},
        {L"我方牌库", L"默认在左侧：牌库顶顺序、剩余卡牌"},
        {L"对方牌库", L"默认在右侧：牌库顶、已知在库、衍生入库、盟国"},
        {L"炸槽计数", L"双方失去过的指挥点槽；只在炸槽对局有用，默认关闭"},
        {L"我方场攻", L"“友方场攻：X”，够斩杀敌方总部时标红"},
        {L"对方场攻", L"“敌方场攻：X”，够斩杀我方总部时标红"},
        {L"我方疲劳", L"“友方下一次疲劳伤害：X”，牌库空时强调"},
        {L"对方疲劳", L"“敌方下一次疲劳伤害：X”，牌库空时强调"},
        {L"起义", L"本局被消灭的波兰单位数；有起义或对方是波兰时出现"},
        {L"七十三联队 · 我方", L"会触发的亡计（含授予的）；手牌 / 牌库有它时出现"},
        {L"七十三联队 · 对方", L"对方打出它会触发的亡计；对方是日本时出现"},
        {L"上一个阵亡 · 我方", L"上一个被消灭的友方单位 / 陆军（荣誉称号、特殊增援、KV-85、伊尔-10）；有这些牌时出现"},
        {L"上一个阵亡 · 对方", L"对方上一个被消灭的单位 / 陆军；对方是苏联或打出过这些牌时出现"},
        {L"乌拉尔类卡牌", L"手里有乌拉尔工厂 / 红色旗帜 / 改装 / 同仇敌忾时出现：我方场上单位会随机变成哪些单位"},
        {L"坟场 · 我方", L"打出的指令 / 反制、阵亡、弃置、移出对局的牌（按费用、合并计数、标来源），生效中的持续效果"},
        {L"坟场 · 对方", L"对方的坟场：只列公开过的牌；对方仍在生效的持续效果"},
        {L"可能的反制", L"我方回合：对方手里可能有、剩余指挥点够触发的反制（含减费）；对方有反制国家时出现"},
        {L"选牌提示", L"竞技场选牌时附在每张候选卡上方：“方案名：分数”，每个启用的方案一行；选总部时给国家评分"},
        {L"卡牌详情窗", L"点击悬浮窗里的卡牌时弹出；关闭后不再弹出"},
    };
    const int cat = std::max(0, std::min(g_ov_cat, OV_CAT_COUNT - 1));
    // 左侧分类栏
    const float SW = 168, CH = 56;
    for (int c = 0; c < OV_CAT_COUNT; ++c) {
        Gdiplus::RectF r(in.X, in.Y + c * (CH + 6), SW, CH);
        const bool act = c == cat;
        int n = 0, on = 0;
        for (int id : kOvCats[c].ids) if (id >= 0) { ++n; on += g_ov[id].enabled ? 1 : 0; }
        if (act) {
            fill_round(gfx, r, 14, ui::ACCENT_SOFT);
            fill_round_grad(gfx, Gdiplus::RectF(r.X + 7, r.Y + 14, 3, CH - 28), 1.5f, ui::ACCENT2, ui::ACCENT);
        } else fill_round(gfx, r, 14, hovered(r) ? ui::SURFACE : with_alpha(ui::SURFACE, 0x60));
        text(gfx, kOvCats[c].name, Gdiplus::RectF(r.X + 18, r.Y + 7, SW - 24, 22), 13.5f, act ? ui::ACCENT_TXT : ui::HEAD, true);
        text(gfx, L"开启 " + std::to_wstring(on) + L" / " + std::to_wstring(n), Gdiplus::RectF(r.X + 18, r.Y + 30, SW - 24, 18),
             11, ui::SUB);
        if (!act) g_buttons.push_back({r, BTN_OVCAT0 + c});
    }
    // 右侧：当前分类的各窗（放不下时滚动：滚轮 / 拖右侧滚动条；滚出可视区的按钮不登记）
    const Gdiplus::RectF view(in.X + SW + 14, in.Y, in.Width - SW - 14, in.Height);
    Scroller list(gfx, PNL_OVERLAY, view, view);
    const float RX = view.X, RW = view.Width - SCROLLBAR_W - 4, RH = 54;
    float ry = list.y;
    const size_t btn0 = g_buttons.size();
    for (int i : kOvCats[cat].ids) {
        const OvWin& p = g_ov[i];
        Gdiplus::RectF r(RX, ry, RW, RH);
        ry += RH + 6;
        fill_round(gfx, r, 14, hovered(r) ? ui::SURFACE : with_alpha(ui::SURFACE, 0x80));
        stroke_round(gfx, r, 14, ui::HAIR);
        const bool mini = p.minimized && ov_minimizable(i) && i != OVP_DETAIL;
        std::wstring st = !p.enabled ? L"已关闭" : mini ? L"已最小化" : L"显示";
        Gdiplus::Color sc = !p.enabled ? ui::SMALL : mini ? ui::WAIT : ui::OK;
        float nw = text_width(gfx, items[i].name, 13.5f, true);
        text(gfx, items[i].name, Gdiplus::RectF(r.X + 16, r.Y + 6, nw + 4, 22), 13.5f, ui::HEAD, true);
        {
            Gdiplus::SolidBrush db(sc);
            gfx.FillEllipse(&db, r.X + 26 + nw, r.Y + 14, 6.f, 6.f);
            text(gfx, st, Gdiplus::RectF(r.X + 36 + nw, r.Y + 6, 120, 22), 11, sc, true);
        }
        // 右侧：开关；左边是“最小化 / 还原”与“复位位置”（详情窗随点击弹出，没有这两项）
        const float sx = r.X + r.Width - 66;
        float bx = sx - 12;
        draw_switch(gfx, Gdiplus::RectF(sx, r.Y + RH / 2 - 14, 52, 28), p.enabled, BTN_OVW0 + i);
        if (i != OVP_DETAIL && p.enabled) {
            if (ov_minimizable(i)) {
                bx -= 80;
                add_button(gfx, Gdiplus::RectF(bx, r.Y + RH / 2 - 15, 80, 30), p.minimized ? L"还原" : L"最小化",
                           BTN_OVMIN0 + i, false);
                bx -= 8;
            }
            bx -= 84;
            add_button(gfx, Gdiplus::RectF(bx, r.Y + RH / 2 - 15, 84, 30), L"复位位置", BTN_OVRESET0 + i, false);
        }
        text(gfx, items[i].desc, Gdiplus::RectF(r.X + 16, r.Y + 29, bx - r.X - 24, 20), 11, ui::SUB);
        if (i == OVP_DRAFT) {                    // 次级开关：启用哪些评分方案（每个一列），第一行是“跟随当前方案”
            const float SH = 40;
            const int on_n = (int)g_draft_sets.size();
            const int n = std::min(1 + (int)g_arena_sets.size(), BTN_AR_NAT0 - BTN_DRAFT_SET0);
            for (int k = 0; k < n; ++k) {
                DraftSetRef ref;
                std::wstring nm, sub;
                if (k == 0) { ref.current = true; nm = L"当前方案"; sub = L"跟随竞技场页正在用的方案：" + g_arena_set; }
                else {
                    const ArenaSet& a = g_arena_sets[(size_t)k - 1];
                    ref.name = a.name; ref.builtin = a.builtin;
                    nm = a.name;
                    sub = a.builtin ? L"内置方案" : L"我的方案";
                }
                auto pos = std::find(g_draft_sets.begin(), g_draft_sets.end(), ref);
                const bool on = pos != g_draft_sets.end();
                if (on) sub += L" · 第 " + std::to_wstring(pos - g_draft_sets.begin() + 1) + L" 行";
                else if (on_n >= DRAFT_SETS_MAX) sub += L" · 最多同时启用 " + std::to_wstring(DRAFT_SETS_MAX) + L" 个";
                Gdiplus::RectF q(RX + 28, ry, RW - 28, SH);
                ry += SH + 4;
                fill_round(gfx, q, 12, with_alpha(ui::SURFACE, 0x50));
                stroke_round(gfx, q, 12, ui::HAIR);
                text(gfx, nm, Gdiplus::RectF(q.X + 14, q.Y + 2, q.Width - 90, 20), 12.5f, p.enabled ? ui::HEAD : ui::SMALL, true);
                text(gfx, sub, Gdiplus::RectF(q.X + 14, q.Y + 20, q.Width - 90, 18), 10.5f, ui::SUB);
                draw_switch(gfx, Gdiplus::RectF(q.X + q.Width - 58, q.Y + SH / 2 - 12, 44, 24), on, BTN_DRAFT_SET0 + k);
            }
            ry += 2;
        }
        if (i == OVP_OPP) {                      // 次级开关：缩进的一行，牌库窗末尾是否列出牌库情报
            const float SH = 48;
            Gdiplus::RectF q(RX + 28, ry, RW - 28, SH);
            ry += SH + 6;
            fill_round(gfx, q, 12, with_alpha(ui::SURFACE, 0x50));
            stroke_round(gfx, q, 12, ui::HAIR);
            text(gfx, L"牌库情报", Gdiplus::RectF(q.X + 14, q.Y + 4, q.Width - 90, 20), 12.5f, p.enabled ? ui::HEAD : ui::SMALL, true);
            text(gfx, L"我方巨人计算机 / 直布罗陀巨岩看到的对方卡组里的牌，列在对方牌库窗末尾",
                 Gdiplus::RectF(q.X + 14, q.Y + 25, q.Width - 90, 18), 10.5f, ui::SUB);
            draw_switch(gfx, Gdiplus::RectF(q.X + q.Width - 58, q.Y + SH / 2 - 12, 44, 24), g_opp_intel.load(), BTN_OPP_INTEL);
        }
        if (i == OVP_COUNTER) {                  // 次级开关：缩进的一行，标“实验性功能”
            const float SH = 48;
            Gdiplus::RectF q(RX + 28, ry, RW - 28, SH);
            ry += SH + 6;
            fill_round(gfx, q, 12, with_alpha(ui::SURFACE, 0x50));
            stroke_round(gfx, q, 12, ui::HAIR);
            const bool on = g_cm_exclude.load();
            const std::wstring nm = L"按本回合操作排除";
            const float qw = text_width(gfx, nm, 12.5f, true);
            text(gfx, nm, Gdiplus::RectF(q.X + 14, q.Y + 4, qw + 4, 20), 12.5f, p.enabled ? ui::HEAD : ui::SMALL, true);
            tag(gfx, L"实验性功能", q.X + 14 + qw + 8 + text_width(gfx, L"实验性功能", 9.5f, true) + 16, q.Y + 14, true, 9.5f);
            text(gfx, L"部署 / 攻击 / 使用指令等时机对方费用够却没触发的反制，本回合不再列出",
                 Gdiplus::RectF(q.X + 14, q.Y + 25, q.Width - 90, 18), 10.5f, ui::SUB);
            draw_switch(gfx, Gdiplus::RectF(q.X + q.Width - 58, q.Y + SH / 2 - 12, 44, 24), on, BTN_CM_EXCLUDE);
        }
    }
    if (!g_overlay_on) {
        text(gfx, L"总开关已关闭：以上设置会保留，打开总开关后生效", Gdiplus::RectF(RX + 4, ry, RW - 8, 22),
             11, ui::WAIT);
        ry += 26;
    }
    for (size_t b = btn0; b < g_buttons.size();) {
        Gdiplus::RectF c;
        if (Gdiplus::RectF::Intersect(c, g_buttons[b].rc, view)) { g_buttons[b].rc = c; ++b; }
        else g_buttons.erase(g_buttons.begin() + (std::ptrdiff_t)b);
    }
    list.y = ry;
    list.finish();
}
// 悬浮窗页的按钮：开关 / 最小化 / 复位（主窗口 UI 线程）
static bool overlay_page_button(int btn) {
    if (btn >= BTN_OVW0 && btn < BTN_OVW0 + OVP_COUNT) {
        OvWin& p = g_ov[btn - BTN_OVW0];
        p.enabled = !p.enabled;
        if (btn - BTN_OVW0 == OVP_DETAIL && !p.enabled) g_ov_detail.clear();
    } else if (btn >= BTN_OVMIN0 && btn < BTN_OVMIN0 + OVP_COUNT) {
        OvWin& p = g_ov[btn - BTN_OVMIN0];
        p.minimized = !p.minimized;
        p.toggled = GetTickCount();
        p.scroll = 0;
    } else if (btn >= BTN_OVRESET0 && btn < BTN_OVRESET0 + OVP_COUNT) {
        ov_reset(btn - BTN_OVRESET0);
        return true;
    } else if (btn == BTN_CM_EXCLUDE) {
        g_cm_exclude.store(!g_cm_exclude.load());
    } else if (btn == BTN_OPP_INTEL) {
        g_opp_intel.store(!g_opp_intel.load());
    } else if (btn >= BTN_DRAFT_SET0 && btn < BTN_AR_NAT0) {   // 选牌提示：启用 / 停用一个评分方案（启用的排在最后一列）
        const int k = btn - BTN_DRAFT_SET0;
        if (k > (int)g_arena_sets.size()) return false;
        DraftSetRef ref;
        if (k == 0) ref.current = true;
        else { ref.name = g_arena_sets[(size_t)k - 1].name; ref.builtin = g_arena_sets[(size_t)k - 1].builtin; }
        auto pos = std::find(g_draft_sets.begin(), g_draft_sets.end(), ref);
        if (pos != g_draft_sets.end()) g_draft_sets.erase(pos);
        else if ((int)g_draft_sets.size() < DRAFT_SETS_MAX) g_draft_sets.push_back(ref);
        else return true;                                        // 已到上限：不变
        arena_ini_save();
    } else if (btn >= BTN_OVCAT0 && btn < BTN_OVCAT0 + OV_CAT_COUNT) {
        g_ov_cat = btn - BTN_OVCAT0;           // 只切换右侧列表，不改悬浮窗
        g_scroll[PNL_OVERLAY].off = 0;
        return true;
    } else return false;
    ov_save();
    overlay_tick(true);
    return true;
}

static LRESULT CALLBACK overlay_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    const int id = ov_id_of(hwnd);
    if (id < 0) return DefWindowProcW(hwnd, msg, wp, lp);
    OvWin& p = g_ov[id];
    auto design = [](LPARAM l) { return Gdiplus::PointF(GET_X_LPARAM(l) / g_ov_k, GET_Y_LPARAM(l) / g_ov_k); };
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;                // 点击不激活：游戏保持前台与键盘焦点
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT c; GetCursorPos(&c); ScreenToClient(hwnd, &c);
            Gdiplus::PointF q(c.x / g_ov_k, c.y / g_ov_k);
            bool clickable = false;
            for (const auto& ck : p.clicks) if (ck.rc.Contains(q)) { clickable = true; break; }
            LPCWSTR cur = p.sbar.Contains(q) ? IDC_ARROW : p.grip.Contains(q) ? IDC_SIZENS : clickable ? IDC_HAND
                        : p.head.Contains(q) ? IDC_SIZEALL : IDC_ARROW;
            SetCursor(LoadCursorW(nullptr, cur));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN: {
        Gdiplus::PointF q = design(lp);
        if (p.sbar.Contains(q)) {             // 滚动条：抓住滑块拖动；点轨道 = 滑块中心跳到该处，接着可拖
            g_ov_sgrab = p.thumb.Contains(q) ? q.Y - p.thumb.Y : p.thumb.Height / 2;
            if (!p.thumb.Contains(q)) ov_scroll_to_thumb(p, q.Y - g_ov_sgrab);
            g_ov_sdrag = id;
            SetCapture(hwnd);
            ov_paint(id); ov_present(id);
            return 0;
        }
        bool resize = p.grip.Contains(q);
        if (resize || p.head.Contains(q)) {
            g_ov_drag = id;
            g_ov_resizing = resize;
            g_ov_grab = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            g_ov_down = g_ov_grab; ClientToScreen(hwnd, &g_ov_down);
            g_ov_h0 = p.rc.bottom - p.rc.top;
            g_ov_moved = false;
            SetCapture(hwnd);
        } else ov_click(id, q);              // 列表 / 详情窗：按下即点击
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g_ov_sdrag == id) {
            ov_scroll_to_thumb(p, design(lp).Y - g_ov_sgrab);
            ov_paint(id); ov_present(id);
            return 0;
        }
        if (g_ov_drag == id) {
            POINT s{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(hwnd, &s);
            if (!g_ov_moved && std::abs(s.x - g_ov_down.x) + std::abs(s.y - g_ov_down.y) < 4) return 0;
            g_ov_moved = true;
            if (g_ov_resizing) ov_resize_to(id, g_ov_h0 + (s.y - g_ov_down.y));
            else ov_drag_to(id, POINT{s.x - g_ov_grab.x, s.y - g_ov_grab.y});
            return 0;
        }
        break;
    case WM_LBUTTONUP:
        if (g_ov_sdrag == id) {
            g_ov_sdrag = -1;
            ReleaseCapture();
            ov_paint(id); ov_present(id);
            return 0;
        }
        if (g_ov_drag == id) {
            bool moved = g_ov_moved, resizing = g_ov_resizing;
            g_ov_drag = -1;
            ReleaseCapture();
            if (moved) ov_save();
            else if (!resizing) ov_click(id, design(lp));   // 标题区（手牌条整条）没有拖动 = 单击
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        g_ov_drag = -1;
        if (g_ov_sdrag == id) { g_ov_sdrag = -1; ov_paint(id); ov_present(id); }
        break;
    case WM_LBUTTONDBLCLK: {
        if (GetTickCount() - p.toggled < 600) return 0;   // 刚最小化 / 还原：第二下不再切换，也不复位位置
        Gdiplus::PointF q = design(lp);
        for (const auto& ck : p.clicks)              // 双击卡牌：第一下已打开详情，第二下忽略（不复位窗口、不关掉）；
            if (ck.rc.Contains(q)) { if (ck.btn != OVB_NONE) ov_click(id, q); return 0; }   // 详情窗按钮照常响应
        if (p.head.Contains(q)) { ov_reset(id); return 0; }
        break;
    }
    case WM_MOUSEWHEEL:
        if (id != OVP_HAND && p.content > p.view) {   // 牌库窗 / 详情窗
            p.scroll -= GET_WHEEL_DELTA_WPARAM(wp) / (float)WHEEL_DELTA * 48;
            p.scroll = std::max(0.f, std::min(p.scroll, p.content - p.view));
            ov_paint(id);
            ov_present(id);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void overlay_create(HINSTANCE inst) {
    WNDCLASSW wc{};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = overlay_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"KardsOverlayWindow";
    RegisterClassW(&wc);
    const wchar_t* names[OVP_COUNT] = {L"KARDS 记牌器 · 对方手牌", L"KARDS 记牌器 · 我方牌库", L"KARDS 记牌器 · 对方牌库",
                                       L"KARDS 记牌器 · 炸槽计数", L"KARDS 记牌器 · 我方场攻", L"KARDS 记牌器 · 对方场攻",
                                       L"KARDS 记牌器 · 我方疲劳", L"KARDS 记牌器 · 对方疲劳", L"KARDS 记牌器 · 起义",
                                       L"KARDS 记牌器 · 七十三联队（我方）", L"KARDS 记牌器 · 七十三联队（对方）",
                                       L"KARDS 记牌器 · 上一个阵亡（我方）", L"KARDS 记牌器 · 上一个阵亡（对方）",
                                       L"KARDS 记牌器 · 乌拉尔类卡牌", L"KARDS 记牌器 · 坟场（我方）", L"KARDS 记牌器 · 坟场（对方）",
                                       L"KARDS 记牌器 · 可能的反制", L"KARDS 记牌器 · 选牌提示", L"KARDS 记牌器 · 卡牌详情"};
    for (int i = 0; i < OVP_COUNT; ++i)
        g_ov[i].hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
                                       wc.lpszClassName, names[i], WS_POPUP, 0, 0, 1, 1,
                                       nullptr, nullptr, inst, nullptr);
    g_ov[OVP_SLOTS].enabled = false;           // 炸槽计数只在炸槽对局有用：默认关闭，在“悬浮窗”页打开
    ov_load();
}
static void overlay_destroy() {
    for (auto& p : g_ov)
        if (p.hwnd) { DestroyWindow(p.hwnd); p.hwnd = nullptr; p.shown = false; }
}

static void overlay_toggle(HWND main) {
    g_overlay_on = !g_overlay_on;
    overlay_tick(true);
    InvalidateRect(main, nullptr, FALSE);
}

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

// --------------------------------------------------------------------- wndproc
static int button_at(Gdiplus::PointF p) {
    for (const auto& b : g_buttons) if (b.rc.Contains(p)) return b.id;
    return BTN_NONE;
}
static Gdiplus::PointF logical(LPARAM lp, HWND hwnd, bool screen) {
    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    if (screen) ScreenToClient(hwnd, &pt);
    return Gdiplus::PointF(pt.x / g_scale, pt.y / g_scale);
}

// ------------------------------------------------------------------ 对局记录页（B-039）
// live\matches\*.jsonl（MatchRecorder 写的对局记录）→ 列表（胜负 / 开局时间 / 时长 / 回合 / 国家）、双方卡组、按回合的详细记录。
// 记录本身只含玩家看得到的信息；整理时对方的牌只用该事件自己记下的卡名，不拿之后才公开的卡名回填之前的事件
// （否则会知道“当时对方抽到 / 选中的是哪张”）。我方的牌本来可见，按 id 补全卡名。仅 UI 线程。
struct HistCard { std::string name; int count = 0; };
enum HistKind { HE_PLAY = 0, HE_ATTACK, HE_MOVE, HE_DRAW, HE_DEATH, HE_HQ, HE_MULL, HE_OTHER, HE_END };
struct HistEvent {
    int turn = 0;                        // 0 = 开局（调度）
    int side = -1;                       // 0 我方 1 对方 -1 不分
    int kind = HE_OTHER;
    std::string card;                    // 主卡（卡图 / 点击看详情），空 = 无
    std::wstring line;                   // 一行说明
    // 调度行（HE_MULL）：标题 + 每张牌一个卡图标签（像卡组列表那样），tail 为补充说明
    std::wstring head, tail;
    std::vector<std::string> cards;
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
        } else if (t == "action") has_actions = true;
        else if (t == "mulligan" && boolean(r, "known")) has_mull = true;
        if (str(r, "side") == "me" && r.get("id") && !str(r, "card").empty()) my_names[(int32_t)num(r, "id")] = str(r, "card");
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
    for (const JVal& r : rows) {
        const std::string t = str(r, "type");
        const int turn = (int)num(r, "turn", 0);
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
            const std::string act = str(r, "act");
            const bool mine = side == 0;
            const std::string card = name_of(r, "id", "card", mine);
            std::wstring line;
            int kind = HE_OTHER;
            if (act == "play") {
                kind = HE_PLAY;
                line = L"打出 " + label(card);
                if (r.get("target_id")) {
                    line += L" → " + target_label(name_of(r, "target_id", "target_card", false));
                }
            } else if (act == "attack") {
                kind = HE_ATTACK;
                line = label(card) + L" 攻击 " + target_label(name_of(r, "target_id", "target_card", false));
            } else if (act == "move") {
                kind = HE_MOVE; line = label(card) + L" 移到前线";
            } else if (act == "choose") {
                line = label(card) + L"：开发 / 选择";
                if (r.get("choice")) line += L"（第 " + std::to_wstring((int)num(r, "choice") + 1) + L" 个）";
            } else if (act == "hand_target") {
                line = label(card) + L" 选中手牌";
                if (r.get("selected_id")) line += L" " + label(name_of(r, "selected_id", "selected_card", mine));
            } else if (act == "turn_end") {
                const std::string why = str(r, "reason");
                if (why.empty() || why == "endTurnButton") continue;
                line = L"回合结束（" + widen(why) + L"）";
            } else if (act == "end_match") {
                const std::string why = str(r, "reason"), win = str(r, "winner_side");
                if (why == "surrender") m.end_note = win.empty() ? L"投降" : win == my_lr ? L"对方投降" : L"我方投降";
                continue;
            } else continue;
            const int32_t idx = (int32_t)num(r, "idx");
            auto ip = act_pos.find(idx);
            if (ip != act_pos.end()) { m.events[ip->second].line = line; m.events[ip->second].card = card; continue; }
            act_pos[idx] = m.events.size();
            push(kind, card, line);
        } else if (t == "move") {
            const std::string a = str(r, "action");
            const bool mine = side == 0;
            const std::string card = name_of(r, "id", "card", mine);
            if (a == "draw") { if (mine) push(HE_DRAW, card, L"抽到 " + label(card)); }
            else if (a == "mulligan_return" || a == "mulligan_draw") {
                if (!has_mull && mine) push(HE_MULL, card, (a == "mulligan_return" ? L"调度退回 " : L"调度换上 ") + label(card));
            } else if (a == "destroyed") {
                std::wstring line = label(card) + L" 被消灭";
                if (!str(r, "destroyed_by_card").empty()) line += L"（" + label(str(r, "destroyed_by_card")) + L"）";
                push(HE_DEATH, card, line);
            } else if (a == "discard" || a == "discard_from_deck") {
                if (!card.empty() || mine) push(HE_DEATH, card, label(card) + L" 被弃置");
            } else if (!has_actions && a == "play") {
                std::wstring line = L"打出 " + label(card);
                if (!str(r, "target_card").empty()) line += L" → " + target_label(str(r, "target_card"));
                push(HE_PLAY, card, line);
            } else if (!has_actions && a == "advance") push(HE_MOVE, card, label(card) + L" 移到前线");
            else if (a == "to_hand" && !card.empty()) push(HE_OTHER, card, label(card) + L" 回到手牌");
            else if (a == "created" && !card.empty()) {
                const std::string to = str(r, "to");
                if (to == "hq" || to == "frontline") push(HE_PLAY, card, label(card) + L" 进场（衍生）");
                else if (mine) push(HE_DRAW, card, L"获得 " + label(card) + (to == "deck" ? L"（洗入牌库）" : L""));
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
        } else if (t == "hq_damage") {
            std::wstring line = L"总部受到 " + std::to_wstring((int)num(r, "amount", 0)) + L" 点伤害";
            const double left = num(r, "hq_left_est", -1);
            if (left >= 0) line += L"（剩余约 " + std::to_wstring((int)left) + L"）";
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

static std::vector<HistMatch> g_hist;           // 新的在前
static std::wstring g_hist_sel;                 // 选中的对局（文件名）
static bool g_hist_scan_on = true;              // false：演示 / 自检数据，不扫描目录
static ULONGLONG g_hist_scanned = 0;
static std::wstring hist_dir() { return g_live_dir + L"\\matches"; }
// 扫描对局记录目录：文件大小 / 修改时间没变的沿用上次的解析结果（正在进行的一局每次都会重读）
static void hist_scan(bool force = false) {
    if (!g_hist_scan_on) return;
    const ULONGLONG now = GetTickCount64();
    if (!force && g_hist_scanned && now - g_hist_scanned < 3000) return;
    g_hist_scanned = now;
    std::vector<HistMatch> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((hist_dir() + L"\\*.jsonl").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            const uint64_t size = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            const HistMatch* old = nullptr;
            for (const auto& x : g_hist) if (x.file == fd.cFileName) old = &x;
            if (old && old->size == size && CompareFileTime(&old->mtime, &fd.ftLastWriteTime) == 0) { out.push_back(*old); continue; }
            std::string body;
            if (!read_file(hist_dir() + L"\\" + fd.cFileName, body)) continue;
            HistMatch m = hist_parse(body);
            if (m.schema == 0) continue;                     // 没有 header：不是对局记录
            m.file = fd.cFileName; m.size = size; m.mtime = fd.ftLastWriteTime;
            out.push_back(std::move(m));
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(out.begin(), out.end(), [](const HistMatch& a, const HistMatch& b) { return a.file > b.file; });
    g_hist = std::move(out);
    bool found = false;
    for (const auto& x : g_hist) if (x.file == g_hist_sel) found = true;
    if (!found) g_hist_sel = g_hist.empty() ? L"" : g_hist[0].file;
}
static const HistMatch* hist_selected() {
    for (const auto& x : g_hist) if (x.file == g_hist_sel) return &x;
    return nullptr;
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
    const HistMatch* sel = hist_selected();
    // ---- 左：对局列表
    {
        int wins = 0, losses = 0;
        for (const auto& x : g_hist) { wins += x.result == "win"; losses += x.result == "loss"; }
        Gdiplus::RectF in = panel(gfx, rList, L"对局列表",
                                  g_hist.empty() ? L"" : std::to_wstring(g_hist.size()) + L" 局 · " + std::to_wstring(wins) + L" 胜 "
                                                             + std::to_wstring(losses) + L" 负");
        float y = in.Y - 4;
        add_button(gfx, Gdiplus::RectF(in.X, y, 80, 30), L"刷新", BTN_HI_REFRESH, false);
        add_button(gfx, Gdiplus::RectF(in.X + 88, y, 104, 30), L"打开文件夹", BTN_HI_OPEN_DIR, false);
        y += 40;
        Gdiplus::RectF view(in.X, y, in.Width, in.Y + in.Height - y);
        Scroller sc(gfx, PNL_HIST, rList, view);
        if (g_hist.empty())
            sc.note(L"还没有对局记录。连接游戏后，每局对局都会自动保存。", 60);
        const float RH = 60;
        for (size_t k = 0; k < g_hist.size(); ++k) {
            const HistMatch& m = g_hist[k];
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
            std::wstring l2 = hist_factions(m.me_main, m.me_ally) + L"  vs  " + hist_factions(m.opp_main, m.opp_ally);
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
                std::wstring l2 = hist_time(sel->start);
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
            std::wstring my_sub = sel->my_hq.empty() ? L"" : L"总部 " + card_label(sel->my_hq, 0);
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
        Scroller sc(gfx, PNL_HIST_LOG, rLog, in);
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
                if (e.kind == HE_MULL && !e.head.empty()) {
                    // 调度行：标题 + 每张牌一个卡图标签（卡图 + 卡名），放不下就换行；点卡牌看详情
                    const float CH = 28, GAP = 4, LW = 70;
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
                    fill_round(gfx, pr, 9, ui::ACCENT_SOFT);
                    text(gfx, hist_side_text(0), pr, 10.5f, ui::ACCENT_TXT, true, 1);
                    text(gfx, e.head, Gdiplus::RectF(r.X + 4 + 42, r.Y + 2, LW - 4, CH), 11.5f, ui::SUB, true);
                    for (const Chip& c : chips) {
                        Gdiplus::RectF cr(cx0 + c.x, r.Y + 2 + c.y, c.w, CH);
                        fill_round(gfx, cr, 7, sc.hot(cr) ? ui::ROW_HOT : ui::ROW);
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
                                       : e.kind == HE_ATTACK ? ui::ACCENT_TXT : e.kind == HE_DRAW || e.kind == HE_MULL ? ui::SUB : ui::NAME;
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
    if (btn == BTN_HI_OPEN_DIR) {
        CreateDirectoryW(g_live_dir.c_str(), nullptr);
        CreateDirectoryW(hist_dir().c_str(), nullptr);
        ShellExecuteW(hwnd, L"open", hist_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return true;
    }
    return false;
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_scale = GetDpiForWindow(hwnd) / 96.0f;
        // Win11：圆角 + 系统阴影（无边框）
        int corner = 2;  // DWMWCP_ROUND
        DwmSetWindowAttribute(hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
        BOOL dark = TRUE;    // 暗色标题栏 / 边框（系统圆角边框颜色随之变暗）
        DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
        COLORREF border = RGB(0x34, 0x27, 0x2F);
        DwmSetWindowAttribute(hwnd, 34 /*DWMWA_BORDER_COLOR*/, &border, sizeof(border));
        MARGINS m{0, 0, 0, 1};
        DwmExtendFrameIntoClientArea(hwnd, &m);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
        g_tip = CreateWindowW(TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                              CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                              hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (g_tip) {
            SetWindowTheme(g_tip, L"DarkMode_Explorer", nullptr);       // 暗色悬停提示（Win10 1809+）
            SendMessageW(g_tip, TTM_SETDELAYTIME, TTDT_INITIAL, 350);   // 原版悬停时序
            SendMessageW(g_tip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 8000);
            SendMessageW(g_tip, TTM_SETMAXTIPWIDTH, 0, 460);
            TOOLINFOW ti{};
            ti.cbSize = sizeof(ti); ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            ti.hwnd = hwnd; ti.uId = (UINT_PTR)hwnd;
            ti.lpszText = (LPWSTR)L"";
            SendMessageW(g_tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
        }
        return 0;
    }
    case WM_NCCALCSIZE:
        if (wp) return 0;            // 客户区占满整个窗口（自绘标题区）
        break;
    case WM_NCHITTEST: {
        Gdiplus::PointF p = logical(lp, hwnd, true);
        RECT rc; GetClientRect(hwnd, &rc);
        float W = rc.right / g_scale, H = rc.bottom / g_scale, e = 6;
        bool l = p.X < e, r = p.X > W - e, t = p.Y < e, b = p.Y > H - e;
        if (t && l) return HTTOPLEFT;
        if (t && r) return HTTOPRIGHT;
        if (b && l) return HTBOTTOMLEFT;
        if (b && r) return HTBOTTOMRIGHT;
        if (l) return HTLEFT;
        if (r) return HTRIGHT;
        if (t) return HTTOP;
        if (b) return HTBOTTOM;
        if (button_at(p) != BTN_NONE) return HTCLIENT;
        if (!g_detail.empty()) return HTCLIENT;                          // 详情层打开时整窗可点（点外部关闭）
        if (p.Y < 110 || (p.X < 202 && p.Y < 100)) return HTCAPTION;   // 标题区 / 侧栏顶部拖动
        return HTCLIENT;
    }
    case WM_GETMINMAXINFO: {
        auto* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize.x = (LONG)(980 * g_scale);
        mm->ptMinTrackSize.y = (LONG)(680 * g_scale);
        return 0;
    }
    case WM_DPICHANGED: {
        g_scale = HIWORD(wp) / 96.0f;
        const RECT* r = (const RECT*)lp;
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        Gdiplus::PointF p = logical(lp, hwnd, true);
        for (int i = 0; i < PNL_COUNT; ++i) {
            PanelScroll& ps = g_scroll[i];
            if ((i == PNL_DETAIL) != !g_detail.empty()) continue;   // 详情层打开时只滚详情层
            if (ps.frame.Contains(p) && ps.scrollable()) {
                ps.off -= GET_WHEEL_DELTA_WPARAM(wp) / (float)WHEEL_DELTA * 60;
                ps.clamp();
                InvalidateRect(hwnd, nullptr, FALSE);
                break;
            }
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE && !g_detail.empty()) { g_detail.pop_back(); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
        if (arena_key(wp)) { InvalidateRect(hwnd, nullptr, FALSE); return 0; }
        break;
    case WM_CHAR:
        if (arena_char((wchar_t)wp)) { InvalidateRect(hwnd, nullptr, FALSE); return 0; }
        break;
    case WM_LBUTTONDOWN: {
        Gdiplus::PointF p = logical(lp, hwnd, false);
        for (int i = 0; i < PNL_COUNT; ++i) {
            PanelScroll& ps = g_scroll[i];
            if ((i == PNL_DETAIL) != !g_detail.empty()) continue;
            if (!ps.scrollable()) continue;
            Gdiplus::RectF hit(ps.track.X - 6, ps.track.Y, 18, ps.track.Height);   // 加宽点击区
            if (!hit.Contains(p)) continue;
            if (p.Y < ps.thumb.Y || p.Y > ps.thumb.Y + ps.thumb.Height) {        // 点轨道：滑块中心跳到此处
                ps.off = (p.Y - ps.view.Y - ps.thumb.Height / 2) / (ps.view.Height - ps.thumb.Height) * ps.max_off();
                ps.clamp();
            }
            g_drag = i; g_drag_y0 = p.Y; g_drag_off0 = ps.off;
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        break;
    }
    case WM_CAPTURECHANGED:
        g_drag = -1;
        break;
    case WM_MOUSEMOVE: {
        g_mouse = logical(lp, hwnd, false);
        if (g_drag >= 0) {
            PanelScroll& ps = g_scroll[g_drag];
            float span = ps.view.Height - ps.thumb.Height;
            if (span > 0) ps.off = g_drag_off0 + (g_mouse.Y - g_drag_y0) / span * ps.max_off();
            ps.clamp();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        POINT pt{(LONG)g_mouse.X, (LONG)g_mouse.Y};
        std::wstring tip;
        int hover_idx = -1;
        {
            std::lock_guard<std::mutex> lk(g_app.mtx);
            for (size_t k = 0; k < g_app.hovers.size(); ++k)
                if (PtInRect(&g_app.hovers[k].rc, pt)) { tip = g_app.hovers[k].tip; hover_idx = (int)k; break; }
        }
        // 只在悬停目标（行 / 按钮 / 可点击项 / 滚动条）变化时重绘：整窗重绘约 10~20ms，逐像素移动不必重画
        {
            int btn = -1, clk = -1, trk = -1;
            for (size_t k = 0; k < g_buttons.size(); ++k) if (g_buttons[k].rc.Contains(g_mouse)) { btn = (int)k; break; }
            for (size_t k = 0; k < g_clicks.size(); ++k) if (g_clicks[k].rc.Contains(g_mouse)) { clk = (int)k; break; }
            for (int k = 0; k < PNL_COUNT; ++k) {
                const PanelScroll& ps = g_scroll[k];
                if (ps.scrollable() && Gdiplus::RectF(ps.track.X - 6, ps.track.Y, 18, ps.track.Height).Contains(g_mouse)) { trk = k; break; }
            }
            static long long last_sig = LLONG_MIN;
            long long sig = (((long long)(hover_idx + 1) * 4096 + (btn + 1)) * 4096 + (clk + 1)) * 64 + (trk + 1);
            if (sig != last_sig) { last_sig = sig; InvalidateRect(hwnd, nullptr, FALSE); }
        }
        if (!g_tip) break;
        TOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.hwnd = hwnd; ti.uId = (UINT_PTR)hwnd;
        ti.lpszText = (LPWSTR)(tip.empty() ? L"" : tip.c_str());
        SendMessageW(g_tip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti);
        break;
    }
    case WM_MOUSELEAVE:
        g_mouse = Gdiplus::PointF(-1, -1);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        if (g_drag >= 0) { g_drag = -1; ReleaseCapture(); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
        Gdiplus::PointF p = logical(lp, hwnd, false);
        int btn = button_at(p);
        // 竞技场页：点输入框以外的地方 = 确认正在编辑的内容
        if (g_ar_edit.field != AF_NONE && btn != ar_field_btn(g_ar_edit.field, g_ar_edit.row)) ar_commit();
        if (btn == BTN_DETAIL_CLOSE) g_detail.clear();
        else if (btn == BTN_DETAIL_BACK) { if (!g_detail.empty()) g_detail.pop_back(); g_detail_stage = 0; }
        else if (btn >= BTN_STAGE0 && btn < BTN_STAGE_END) g_detail_stage = btn - BTN_STAGE0;
        else if (btn == BTN_NONE) {
            const ClickInfo* hit = nullptr;
            for (const auto& c : g_clicks) if (c.rc.Contains(p)) hit = &c;
            if (!g_detail.empty() && !g_detail_box.Contains(p)) g_detail.clear();     // 点详情层外部：关闭
            else if (hit) open_detail(hit->card, !g_detail.empty());
        }
        switch (btn) {
        case BTN_MIN: ShowWindow(hwnd, SW_MINIMIZE); break;
        case BTN_CLOSE: PostMessageW(hwnd, WM_CLOSE, 0, 0); break;
        case BTN_RECONNECT: g_app.reconnect.store(true); break;
        case BTN_OVERLAY: overlay_toggle(hwnd); break;
        default:
            if (btn >= BTN_PAGE0 && btn < BTN_PAGE0 + PAGE_COUNT) {
                g_page = btn - BTN_PAGE0; g_detail.clear();
                if (g_page == PAGE_HISTORY) hist_scan(true);
            }
            else if (g_page == PAGE_ARENA) arena_page_button(hwnd, btn);
            else if (g_page == PAGE_HISTORY) history_page_button(hwnd, btn);
            else overlay_page_button(btn);
            break;
        case BTN_TOPMOST:
            g_topmost = !g_topmost;
            SetWindowPos(hwnd, g_topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            break;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        // 常驻 32 位 DIB 后台缓冲（GDI+ 画 DIB 比画设备相关位图快），尺寸变化才重建
        static HDC mem = nullptr;
        static HBITMAP bmp = nullptr, old = nullptr;
        static LONG bw = 0, bh = 0;
        if (!mem || bw != rc.right || bh != rc.bottom) {
            if (mem) { SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem); }
            mem = CreateCompatibleDC(hdc);
            BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = std::max(1L, rc.right);
            bi.bmiHeader.biHeight = -std::max(1L, rc.bottom); bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
            void* bits = nullptr;
            bmp = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            old = (HBITMAP)SelectObject(mem, bmp);
            bw = rc.right; bh = rc.bottom;
        }
        draw(mem, rc);
        BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_TIMER:
        if (wp == 1) {                       // 数据刷新：主窗口重绘 + 叠加层重画
            InvalidateRect(hwnd, nullptr, FALSE);
            overlay_tick(true);
        } else if (wp == 2) {                // 高频：叠加层只跟随游戏窗口位置
            overlay_tick(false);
        }
        return 0;
    case WM_HOTKEY:
        if (wp == HOTKEY_OVERLAY) overlay_toggle(hwnd);
        return 0;
    case WM_DESTROY:
        UnregisterHotKey(hwnd, HOTKEY_OVERLAY);
        overlay_destroy();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// 内置评分方案目录（assets\arena_ratings）与快照输出目录（live）：独立部署（exe 旁有 assets）用 exe 旁的；
// bin/ 构建目录回退到 ..\assets\arena_ratings、..\live
static void init_data_dirs() {
    const bool here = GetFileAttributesW((exe_dir() + L"\\assets").c_str()) != INVALID_FILE_ATTRIBUTES;
    g_arena_builtin_dir = (here ? exe_dir() : exe_dir() + L"\\..") + L"\\assets\\arena_ratings";
    g_live_dir = here ? exe_dir() + L"\\live" : exe_dir() + L"\\..\\live";
}
int wmain(int argc, wchar_t** argv) {
    // GUI 子系统构建：默认不弹控制台；带诊断参数（--demo 除外）时挂到父进程控制台输出
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--demo") == 0 || wcscmp(argv[i], L"--no-overlay") == 0
            || wcscmp(argv[i], L"--no-record") == 0) continue;
        HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        bool redirected = out && out != INVALID_HANDLE_VALUE;   // 已重定向到文件/管道则保持
        if (!redirected && AttachConsole(ATTACH_PARENT_PROCESS)) {
            FILE* f = nullptr;
            freopen_s(&f, "CONOUT$", "w", stdout);
            freopen_s(&f, "CONOUT$", "w", stderr);
            std::cout.clear(); std::cerr.clear();
        }
        break;
    }
    // 控制台验证模式：完整 attach + 快照，输出 JSON 后退出
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--filter-selftest") == 0) {
            // 合成快照，验证隐藏信息不会进入 TrackerView
            Snapshot raw;
            raw.local_side = 1; raw.deck_left = 25; raw.deck_right = 30;
            raw.zones[0][LOC_HAND] = {{1, "opp_hand_a", 0, true}, {2, "opp_hand_b", 1, false, true},
                                      {11, "opp_hand_hidden", 2, false}};
            raw.zones[0][LOC_DECK] = {{3, "opp_deck_a", 0, false}};
            raw.zones[0][LOC_HQ] = {{4, "opp_board", 0, true}};
            raw.zones[0][LOC_GRAVE] = {{5, "opp_grave", 0, true}};
            raw.zones[0][5] = {{6, "opp_unknown", 0, false}};
            raw.deck_ids_left = {{7, "opp_deckid", 0, false}, {70, "opp_top_revealed", 1, false, true},
                                 {71, "opp_deck_hidden", 2, false}};
            raw.zones[1][LOC_HAND] = {{8, "my_hand", 0, true}};
            raw.deck_ids_right = {{9, "zz_top", 0, false}, {10, "aa_next", 1, false}};
            TrackerView v = make_tracker_view(raw, TOP_BACK);
            const Snapshot& s = v.s;
            int fails = 0;
            auto check = [&](bool ok, const char* what) { printf("%s %s\n", ok ? "PASS" : "FAIL", what); fails += !ok; };
            check(v.mine == 1 && v.opp == 0, "side mapping");
            check(s.zones[0][LOC_HAND].empty() && v.opp_hand_count == 3, "opp hand -> count only");
            check(s.zones[0][LOC_DECK].empty() && s.deck_ids_left.empty() && v.opp_deck_count == 25, "opp deck -> count only");
            check(s.zones[0][5].empty(), "opp unknown zone dropped");
            check(s.zones[0][LOC_HQ].size() == 1 && s.zones[0][LOC_GRAVE].size() == 1, "opp board/grave kept");
            check(s.zones[1][LOC_HAND].size() == 1, "my hand kept");
            check(s.deck_ids_right.size() == 2 && s.deck_ids_right[0].name == "aa_next"
                  && s.deck_ids_right[0].slot == -1 && s.deck_ids_right[1].slot == -1, "my deck sorted, order hidden");
            check(v.opp_deck_revealed.size() == 1 && v.opp_deck_revealed[0].name == "opp_top_revealed"
                  && v.opp_deck_revealed[0].pos == 2, "opp revealed deck card kept with pos (top=back)");
            {
                bool a = false, b = false, leak = false;
                for (const auto& kc : v.opp_hand_revealed) {
                    a |= kc.name == "opp_hand_a"; b |= kc.name == "opp_hand_b"; leak |= kc.name == "opp_hand_hidden";
                }
                check(b, "opp revealed (isRevealed) hand card kept");
                check(a, "opp intel-revealed (cardSeen) hand card kept");
                check(!leak && v.opp_hand_revealed.size() == 2, "opp unrevealed hand card stays hidden");
            }
            check(v.opp_deck_ids_top_first.size() == 3 && v.opp_deck_ids_top_first[0] == 71, "opp deck ids top-first");
            TrackerView vu = make_tracker_view(raw, TOP_UNKNOWN);
            check(vu.opp_deck_revealed.size() == 1 && vu.opp_deck_revealed[0].pos == -1, "unknown orientation -> no position");

            // ---- 牌库顶方向识别 ----
            DeckOrientation ori;
            Snapshot d0; d0.match_key = 1;
            d0.deck_ids_left = {{1, "", 0, false}, {2, "", 1, false}, {3, "", 2, false}, {4, "", 3, false}};
            ori.observe(d0);
            d0.deck_ids_left.erase(d0.deck_ids_left.begin()); ori.observe(d0);
            check(ori.top == TOP_UNKNOWN, "orientation needs two draws");
            d0.deck_ids_left.erase(d0.deck_ids_left.begin()); d0.deck_ids_left.push_back({5, "", 0, false});
            ori.observe(d0);   // 同时加一张（非抽牌）不计票
            d0.deck_ids_left.erase(d0.deck_ids_left.begin()); ori.observe(d0);
            check(ori.top == TOP_FRONT, "orientation front detected");

            // ---- 局内计数：对方盟国（打出第一张盟国牌前不公开）/ 场上可打总部的攻击力 ----
            {
                auto zc = [](int32_t id, const char* nm, int atk = -1) {
                    ZoneCard z{id, nm, 0, true}; z.max_attack = atk; return z;
                };
                MatchTracker at;
                Snapshot a1; a1.local_side = 1; a1.match_key = 0xB; a1.turn = 1;
                a1.main_faction[0] = 1; a1.ally_faction[0] = 7;          // 对方：德国 + 意大利（盟国是隐藏信息）
                a1.deck_ids_left = {zc(300, "card_unit_125th_la_spezia"), zc(301, "card_unit_panzer_ii_a"),
                                    zc(302, "card_unit_cannone_da_47"), zc(303, "card_unit_panzer_iii_g_desert")};
                a1.zones[0][LOC_HQ] = {zc(99, "card_location_berlin")};
                a1.zones[0][LOC_HAND] = {{304, "card_unit_18th_bersaglieri", 0, false}};   // 意大利，在手里（未公开）
                TrackerView av = make_tracker_view(a1, TOP_FRONT);
                at.update(av);
                AllyInfo ai = opp_ally_info(av, at);
                check(ai.main == "德国" && ai.ally.empty(), "ally hidden until the first ally card is shown");
                Snapshot a2 = a1; a2.turn = 3;
                a2.deck_ids_left = {zc(303, "card_unit_panzer_iii_g_desert")};
                a2.zones[0][LOC_FRONT] = {zc(300, "card_unit_125th_la_spezia", 3), zc(301, "card_unit_panzer_ii_a")};
                a2.zones[0][LOC_HQ] = {zc(99, "card_location_berlin"), zc(3001, "card_unit_cannone_da_47"),   // 局内生成
                                       zc(305, "card_unit_panzer_iii_g_desert", 3)};                          // 支援线坦克
                a2.zones[0][LOC_GRAVE] = {zc(302, "card_unit_cannone_da_47")};
                av = make_tracker_view(a2, TOP_FRONT);
                at.update(av);
                ai = opp_ally_info(av, at);
                check(ai.ally == "意大利" && ai.seen == 2, "ally named after first shown; only opening-deck copies counted");
                BoardThreat bt = board_threat(av, av.opp);
                const CardDetail* pz = detail_of("card_unit_panzer_ii_a");
                const CardDetail* cn = detail_of("card_unit_cannone_da_47");
                int fr = 3 + (pz ? pz->atk : 0), rg = cn ? cn->atk : 0;
                check(bt.front == fr && bt.ranged == rg && bt.total == fr + rg,
                      "HQ threat: front-line units + support-line artillery/air; support tanks excluded");
                check(board_threat(av, av.mine).total == 0, "HQ threat: empty board -> 0");
            }

            // ---- 局内计数：起义（被消灭的波兰单位）/ 步兵第七十三联队（窗口内被消灭的友方单位的亡计，含授予）----
            {
                check(own_deathrattle("card_unit_573rd_rifles") == L"将 2 个“步兵第 16 团”加入支援阵线。", "deathrattle text: own");
                check(own_deathrattle("card_unit_40th_cavalry_regiment") == L"使手牌获得 -1 花费。", "deathrattle text: after deploy");
                check(own_deathrattle("card_unit_106th_infantry_regiment").empty(), "deathrattle text: none");
                check(granted_deathrattle("card_event_greater_purpose") == L"抽 1 张牌。", "deathrattle text: granted");
                MatchTracker dt;
                Snapshot q; q.local_side = 1; q.match_key = 0xC; q.turn = 3; q.starting_side = 2;   // 我方（右）先手：奇数回合
                q.main_faction[0] = 3;                                                              // 对方主国日本
                q.zones[1][LOC_HQ] = {{300, "card_unit_573rd_rifles", 0, true}, {301, "card_unit_12th_uan", 1, true},
                                      {306, "card_unit_15th_wolves_regiment", 2, true}};
                q.zones[1][LOC_HAND] = {{302, "card_unit_73rd_infantry_regiment", 0, true}, {303, "card_event_uprising", 1, true}};
                q.zones[0][LOC_HQ] = {{50, "card_unit_106th_infantry_regiment", 0, true}};
                q.zones[0][LOC_HAND] = {{60, "card_unit_1st_recon", 0, false}, {62, "card_unit_12th_uan", 1, false}};
                auto dstep = [&] { TrackerView w = make_tracker_view(q, TOP_FRONT); dt.update(w); return w; };
                dstep();
                q.zones[1][LOC_GRAVE] = {{304, "card_event_greater_purpose", 0, true}};          // 远大目标：场上三个单位获得亡计
                dstep();
                ZoneCard ret{305, "card_event_retribution7", 1, true}; ret.target = 301;          // 惩戒指定 301
                q.zones[1][LOC_GRAVE].push_back(ret);
                q.zones[1][LOC_HQ].pop_back();                                                     // 306 回到手牌：重置
                q.zones[1][LOC_HAND].push_back({306, "card_unit_15th_wolves_regiment", 2, true});
                dstep();
                q.turn = 4;                                                                         // 对方回合
                q.zones[1][LOC_HAND].pop_back();
                q.zones[1][LOC_HQ] = {{306, "card_unit_15th_wolves_regiment", 0, true}};
                dstep();
                q.zones[1][LOC_HQ].clear();
                for (auto c : {ZoneCard{300, "card_unit_573rd_rifles", 2, true}, ZoneCard{301, "card_unit_12th_uan", 3, true},
                               ZoneCard{306, "card_unit_15th_wolves_regiment", 4, true}})
                    q.zones[1][LOC_GRAVE].push_back(c);
                q.destroyed[1] = {300, 301, 306};
                q.zones[0][LOC_GRAVE] = {{61, "card_event_yamato", 0, true}};                     // 对方大和号：场上 / 手牌日本单位
                dstep();
                q.zones[0][LOC_HQ].clear();
                q.zones[0][LOC_GRAVE].push_back({50, "card_unit_106th_infantry_regiment", 1, true});
                q.destroyed[0] = {50, 62};                                                          // 62 在对方手里被消灭（卡名不可见）
                TrackerView dv = dstep();
                DrSummary me = deathrattle_summary(dv, dt, dv.mine);
                check(me.relevant && me.from_turn == 3 && me.dead == 3 && me.rows.size() == 2,
                      "73rd: friendly units destroyed since my last turn; units without deathrattle skipped");
                bool own_and_grant = false, two_grants = false;
                for (const auto& e : me.rows) {
                    if (e.id == 300) own_and_grant = e.lines.size() == 2 && e.lines[0].src.empty() && e.lines[1].src == "card_event_greater_purpose";
                    if (e.id == 301) two_grants = e.lines.size() == 2 && e.lines[1].src == "card_event_retribution7";
                }
                check(own_and_grant, "73rd: own deathrattle + granted (greater purpose)");
                check(two_grants, "73rd: targeted grant via CurrentTarget (retribution)");
                check(me.triggers == 4, "73rd: trigger count; returning to hand resets granted deathrattle");
                DrSummary op = deathrattle_summary(dv, dt, dv.opp);
                check(op.relevant && op.rows.size() == 1 && op.rows[0].id == 50 && op.rows[0].lines.size() == 1
                      && op.rows[0].lines[0].src == "card_event_yamato", "73rd (opp): yamato grant on a Japanese unit");
                UprisingInfo up = uprising_info(dv, dt);
                check(up.relevant && up.total == 2 && up.side[0] == 2 && up.side[1] == 0,
                      "uprising: visible Polish units counted; hidden destroyed card not");
                LastDeadInfo lm = last_dead_info(dv, dt, dv.mine), lo = last_dead_info(dv, dt, dv.opp);
                check(lm.count == 3 && lm.id == 306 && lm.name == "card_unit_15th_wolves_regiment" && lm.gid == 306 && !lm.relevant,
                      "last dead: last friendly unit (infantry = also last ground); not relevant without Soviet cards");
                check(lo.count == 2 && lo.id == 62 && lo.name.empty() && lo.gid == 50 && lo.ground_unsure && !lo.relevant,
                      "last dead (opp): hidden-name unit is last, name stays empty; earlier known ground unit kept, flagged unsure");
                q.turn = 7;                                                                        // 我方第 4 个回合：窗口从第 5 回合起
                dv = dstep();
                me = deathrattle_summary(dv, dt, dv.mine);
                check(me.from_turn == 5 && me.rows.empty() && uprising_info(dv, dt).total == 2, "73rd: window moves; uprising stays");
            }

            // ---- 授予亡计的目标：战斗日志的 customability 条目（对方出牌没有 CurrentTarget）/ 接入前的授予 ----
            {
                MatchTracker gt;
                Snapshot q; q.local_side = 1; q.match_key = 0x11; q.turn = 4;
                q.zones[0][LOC_HQ] = {{50, "card_unit_106th_infantry_regiment", 0, true}};
                q.zones[1][LOC_HQ] = {{300, "card_unit_573rd_rifles", 0, true}};
                q.zones[1][LOC_GRAVE] = {{71, "card_event_greater_purpose", 0, true}};
                q.battle_log = {{1, "customability", 71, 1, -1, {300}}};               // 接入前我方远大目标给了 300
                auto gstep = [&] { TrackerView w = make_tracker_view(q, TOP_FRONT); gt.update(w); };
                gstep();
                auto has_grant = [&](int32_t id, const char* src, int turn) {
                    auto it = gt.dr_grants.find(id);
                    if (it == gt.dr_grants.end()) return false;
                    for (const auto& g : it->second) if (g.src == src && g.turn == turn) return true;
                    return false;
                };
                check(has_grant(300, "card_event_greater_purpose", -1), "deathrattle grant before attach recovered from the battle log");
                q.zones[0][LOC_GRAVE] = {{70, "card_event_persian_corridor", 0, true}};     // 对方波斯走廊：没有 CurrentTarget
                gstep();
                q.battle_log.push_back({2, "customability", 70, 0, 4, {50}});               // 日志晚一帧写入
                gstep();
                for (int k = 0; k < 16; ++k) gstep();
                check(has_grant(50, "card_event_persian_corridor", 4) && gt.dr_unresolved.empty(),
                      "targeted grant (opp, no CurrentTarget) resolved from the battle log");
            }

            // ---- 上一个阵亡 / 乌拉尔工厂 · 红色旗帜 ----
            {
                MatchTracker ut;
                Snapshot q; q.local_side = 0; q.match_key = 0xD; q.turn = 3;
                q.zones[0][LOC_HQ] = {{10, "card_unit_su_76", 0, true}, {11, "card_location_moscow", 1, true}};
                q.zones[0][LOC_FRONT] = {{12, "card_unit_573rd_rifles", 0, true}};
                q.zones[0][LOC_HAND] = {{13, "card_event_ural_factories", 0, true}, {14, "card_event_red_banner", 1, true},
                                        {15, "card_unit_ilyushin_10", 2, true}};
                q.zones[1][LOC_HAND] = {{40, "card_event_ural_factories", 0, false}};               // 对方隐藏手牌：不影响
                TrackerView uv = make_tracker_view(q, TOP_FRONT);
                ut.update(uv);
                UpgradeInfo U = upgrade_info(uv, ut);
                bool rules = U.relevant && U.secs.size() == 2 && U.secs[0].delta == 1 && U.secs[1].delta == 2
                          && U.secs[0].targets.size() == 2 && !U.secs[0].targets[0].front && U.secs[0].targets[1].front;
                for (const auto& S : U.secs)
                    for (const auto& t : S.targets) {
                        rules = rules && t.cost == 3 && !t.cands.empty();
                        for (const auto& c : t.cands) {
                            const PoolUnit* pu = pool_unit(c);
                            rules = rules && pu && pu->active && pu->faction == pool_unit(t.name)->faction
                                 && pu->cost == 3 + S.delta && !pu->reserved;
                        }
                    }
                check(rules, "ural / red banner: per friendly unit, same-nation units costing +1 / +2; HQ card skipped; no reserved");
                check(upgrade_title(U) == L"乌拉尔工厂 / 红色旗帜", "ural / red banner: title lists both when both in hand");
                {   // 改装：只能指向坦克，+3 同国坦克（来源卡 reserved：含 reserved 的单位）；同仇敌忾：步兵 → 同花费苏联坦克
                    Snapshot r = q;
                    r.zones[0][LOC_HAND] = {{18, "card_event_refit", 0, true}, {19, "card_event_stand_together_brothers", 1, true}};
                    const TrackerView rv = make_tracker_view(r, TOP_FRONT);
                    const UpgradeInfo R = upgrade_info(rv, ut);
                    bool ok = R.secs.size() == 2 && upgrade_title(R) == L"同仇敌忾 / 改装";
                    for (const auto& S : R.secs) {
                        const bool refit = S.delta == 3;
                        ok = ok && S.targets.size() == 1 && S.targets[0].name == (refit ? "card_unit_su_76" : "card_unit_573rd_rifles")
                             && !S.targets[0].cands.empty();
                        for (const auto& t : S.targets)
                            for (const auto& c : t.cands) {
                                const PoolUnit* pu = pool_unit(c);
                                ok = ok && pu->type == 3 && pu->faction == 4 && pu->cost == (refit ? 6 : 3);
                            }
                    }
                    check(ok, "refit: tank -> same-nation tank +3; stand together: infantry -> Soviet tank of the same cost");
                }
                q.zones[0][LOC_HAND].erase(q.zones[0][LOC_HAND].begin(), q.zones[0][LOC_HAND].begin() + 2);
                uv = make_tracker_view(q, TOP_FRONT);
                check(!upgrade_info(uv, ut).relevant, "ural / red banner: hidden when not in my hand");
                check(last_dead_info(uv, ut, uv.mine).relevant && last_dead_info(uv, ut, uv.mine).id < 0,
                      "last dead: relevant with Il-10 in hand; nothing destroyed yet");
                q.zones[0][LOC_HQ].erase(q.zones[0][LOC_HQ].begin());
                q.zones[0][LOC_GRAVE] = {{10, "card_unit_su_76", 0, true}};
                q.destroyed[0] = {10};
                ut.update(make_tracker_view(q, TOP_FRONT));
                q.turn = 4;
                q.zones[0][LOC_HQ].push_back({16, "card_unit_ju_87_b2", 1, true});
                ut.update(make_tracker_view(q, TOP_FRONT));
                q.zones[0][LOC_HQ].pop_back();
                q.zones[0][LOC_GRAVE].push_back({16, "card_unit_ju_87_b2", 1, true});
                q.destroyed[0] = {10, 16};
                uv = make_tracker_view(q, TOP_FRONT);
                ut.update(uv);
                LastDeadInfo L = last_dead_info(uv, ut, uv.mine);
                check(L.count == 2 && L.id == 16 && L.turn == 4 && L.gid == 10 && L.gname == "card_unit_su_76" && L.gturn == 3,
                      "last dead: bomber is last unit, earlier tank is last ground unit");
                // 豹式防磁：行动 n 次后花费 = 3 + n(n+1)/2；回到手牌清零。花费 +1 没有候选的单位：衍生池不合法
                q.zones[0][LOC_HAND].push_back({17, "card_event_ural_factories", 3, true});
                ZoneCard zm{20, "card_unit_panther_a_zimm", 0, true}; zm.attack_count = 0;
                q.zones[0][LOC_HQ] = {zm, {21, "card_unit_king_tiger_ii", 1, true}};
                ut.update(make_tracker_view(q, TOP_FRONT));
                auto zimm_cost = [&] {
                    uv = make_tracker_view(q, TOP_FRONT);
                    ut.update(uv);
                    const UpgradeInfo ui = upgrade_info(uv, ut);                                      // 先存下：不要遍历临时对象的成员
                    for (const auto& t : ui.secs[0].targets) if (t.id == 20) return t.cost;
                    return -2;
                };
                check(zimm_cost() == 3, "zimmerit: printed cost before acting");
                check(upgrade_title(upgrade_info(uv, ut)) == L"乌拉尔工厂" && upgrade_info(uv, ut).secs.size() == 1,
                      "ural only in hand: title and sections show only Ural Factories");
                q.zones[0][LOC_HQ].erase(q.zones[0][LOC_HQ].begin());
                q.zones[0][LOC_FRONT] = {zm};                                                      // 移至前线：第 1 次
                const int c1 = zimm_cost();
                q.zones[0][LOC_FRONT][0].attack_count = 1;                                         // 攻击：第 2 次
                const int c2 = zimm_cost();
                q.turn = 5; q.zones[0][LOC_FRONT][0].attack_count = 0; zimm_cost();                // 新回合清零
                q.turn = 6; q.zones[0][LOC_FRONT][0].attack_count = 1;                             // 第 3 次
                const int c3 = zimm_cost();
                bool cands_ok = true;
                const UpgradeInfo u3 = upgrade_info(uv, ut);
                for (const auto& t : u3.secs[0].targets)
                    if (t.id == 20) for (const auto& c : t.cands) cands_ok = cands_ok && pool_unit(c)->cost == 10;
                check(c1 == 4 && c2 == 6 && c3 == 9 && cands_ok, "zimmerit: cost grows by the action count (move + attacks), pool uses it");
                bool invalid = false;
                for (const auto& t : u3.secs[0].targets) if (t.id == 21) invalid = t.cost == 12 && t.cands.empty();
                check(invalid, "ural: no legal candidate (12-cost +1) -> empty pool");
                q.zones[0][LOC_FRONT].clear();
                q.zones[0][LOC_HAND].push_back({20, "card_unit_panther_a_zimm", 4, true});           // 回到手牌：清零
                ut.update(make_tracker_view(q, TOP_FRONT));
                q.zones[0][LOC_HAND].pop_back();
                q.zones[0][LOC_HQ].push_back(zm);
                check(zimm_cost() == 3, "zimmerit: returning to hand resets the count");
                // 游戏自己存的次数（customJson.operationCount）优先：中途接入 / 攻击次数读不到也准
                q.zones[0][LOC_HQ].back().op_count = 2;
                q.zones[0][LOC_HQ].back().attack_count = -1;
                check(zimm_cost() == 6 && !ut.ops_unsure.count(20), "zimmerit: operationCount from customJson wins over counting");
            }

            // ---- 坟场：类别（打出 / 阵亡 / 弃置 / 移出）、按费用排序、合并计数、来源、持续效果；对方不认得的牌不列出 ----
            {
                MatchTracker gt;
                Snapshot q; q.local_side = 0; q.match_key = 0xE; q.turn = 3;
                q.zones[0][LOC_HAND] = {{10, "card_event_blitzkrieg", 0, true}, {11, "card_unit_panzer_iii_f", 1, true},
                                        {15, "card_event_blitzkrieg", 2, true}, {16, "card_event_ride_of_the_valkyries", 3, true},
                                        {14, "card_event_scatter_tactics", 4, true}};
                q.zones[0][LOC_HQ] = {{12, "card_unit_su_76", 0, true}};
                q.deck_ids_left = {{13, "card_event_barrage", 0, false}, {17, "card_unit_panzer_ii_a", 1, false}};
                q.zones[0][LOC_DECK] = q.deck_ids_left;
                q.zones[1][LOC_HAND] = {{40, "card_event_ambush", 0, false}, {42, "card_event_snowstorm", 1, false}};
                q.zones[1][LOC_HQ] = {{41, "card_unit_panzer_ii_a", 0, true}};
                q.deck_ids_right = {{43, "card_event_air_superiority", 0, false}};
                q.zones[1][LOC_DECK] = q.deck_ids_right;
                auto gstep = [&] { TrackerView gv = make_tracker_view(q, TOP_FRONT); gt.update(gv); return gv; };
                gstep();
                // 我方：打出两张闪电战、女武神的骑行；放下分散战术（离开手牌、不进公开区）；SU-76 被消灭；
                // 牌库里的二号坦克被弃掉；一张局内生成的单位直接进弃牌区。对方：打出猛烈伏击、单位被消灭、一张不认得的手牌消失
                q.zones[0][LOC_HAND] = {{11, "card_unit_panzer_iii_f", 0, true}};
                q.zones[0][LOC_HQ].clear();
                q.zones[0][LOC_GRAVE] = {{10, "card_event_blitzkrieg", 0, true}, {15, "card_event_blitzkrieg", 1, true},
                                         {16, "card_event_ride_of_the_valkyries", 2, true}, {12, "card_unit_su_76", 3, true},
                                         {17, "card_unit_panzer_ii_a", 4, true}, {3001, "card_unit_panzer_ii_a", 5, true}};
                q.destroyed[0] = {12};
                q.deck_ids_left = {{13, "card_event_barrage", 0, false}};
                q.zones[0][LOC_DECK] = q.deck_ids_left;
                q.zones[1][LOC_HAND].clear();
                q.zones[1][LOC_HQ].clear();
                q.zones[1][LOC_GRAVE] = {{40, "card_event_ambush", 0, true}, {41, "card_unit_panzer_ii_a", 1, true}};
                q.destroyed[1] = {41};
                gstep();
                // 手牌里的三号坦克被弃掉；牌库里的弹幕被移出对局
                q.zones[0][LOC_HAND].clear();
                q.zones[0][LOC_GRAVE].push_back({11, "card_unit_panzer_iii_f", 6, true});
                q.deck_ids_left.clear();
                q.zones[0][LOC_DECK].clear();
                TrackerView gv = gstep();
                {   // 不稳定帧：卡牌暂时读不到也不算移出
                    Snapshot u = q; u.stable = false; u.zones[0][LOC_GRAVE].clear();
                    gt.update(make_tracker_view(u, TOP_FRONT));
                }
                check(grave_info(gv, gt, gv.mine).n[GC_GONE] == 0, "grave: just-missing card not yet gone (debounce)");
                for (int t = 0; t < 4; ++t) gv = gstep();
                const GraveInfo M = grave_info(gv, gt, gv.mine), O = grave_info(gv, gt, gv.opp);
                check(M.relevant && M.total == 8 && M.n[GC_PLAYED] == 3 && M.n[GC_DEAD] == 2 && M.n[GC_DISCARD] == 2 && M.n[GC_GONE] == 1,
                      "grave (mine): played / dead / discarded / removed by previous zone; placed countermeasure not listed");
                std::vector<std::string> order;
                for (const auto& r : M.rows) order.push_back(r.name + "x" + std::to_string(r.count));
                check(order.size() == 7 && order[0] == "card_event_ride_of_the_valkyriesx1" && order[1] == "card_event_blitzkriegx2"
                      && order[4] == "card_unit_panzer_ii_ax1" && order[5] == "card_unit_panzer_iii_fx1" && order[6] == "card_event_barragex1",
                      "grave: grouped by category, cost ascending inside, same name + source merged");
                bool gen_row = false, deck_row = false;
                for (const auto& r : M.rows)
                    if (r.cat == GC_DEAD && r.name == "card_unit_panzer_ii_a") gen_row = r.gen;
                    else if (r.cat == GC_DEAD && r.name == "card_unit_su_76") deck_row = !r.gen && r.turn == 3;
                check(gen_row && deck_row, "grave: source marked (deck vs generated), entry turn kept");
                check(M.auras.size() == 1 && M.auras[0].name == "card_event_ride_of_the_valkyries" && M.auras[0].turn == 3,
                      "grave auras: only the HQ-grant order; this-turn buff and placed countermeasure not shown");
                check(O.total == 2 && O.n[GC_PLAYED] == 1 && O.n[GC_DEAD] == 1 && O.auras.empty(),
                      "grave (opp): public cards only; vanished unknown hand card not listed");
                bool leak = false;
                for (const auto& r : O.rows) leak = leak || r.name == "card_event_snowstorm" || r.name == "card_event_air_superiority";
                check(!leak, "grave (opp): hidden card names never appear");
                check(hq_grant_card("card_event_island_hopping") && hq_grant_card("card_event_yank_the_army_weekly")
                      && hq_grant_card("card_event_front_formation") && !hq_grant_card("card_event_snowstorm")
                      && !hq_grant_card("card_event_frontal_defense") && !hq_grant_card("card_event_supply_shortage")
                      && !hq_grant_card("card_unit_su_76"),
                      "persistent: only orders giving an HQ an ability; timed effects / unit grants / units not");
                q.turn = 4;
                gv = gstep();
                const GraveInfo M4 = grave_info(gv, gt, gv.mine);
                check(M4.auras.size() == 1, "grave auras: HQ grant stays on later turns");
                q.zones[0][LOC_HAND] = {{13, "card_event_barrage", 0, true}};                    // 回到手牌：不再算移出
                gv = gstep();
                check(grave_info(gv, gt, gv.mine).n[GC_GONE] == 0, "grave: removed card reappears -> no longer listed");
            }

            // ---- MatchTracker：复制 / 来源 / 去向 / 换局 ----
            auto deck_of =[](int from, int n) { Zone z; for (int k = 0; k < n; ++k) z.push_back({from + k, "", k, false}); return z; };
            MatchTracker tr;
            Snapshot f1; f1.local_side = 1; f1.match_key = 0xA; f1.turn = 1;
            f1.deck_ids_left = deck_of(100, 12);                         // 对方套牌 id 100..111
            f1.zones[0][LOC_HQ] = {{99, "card_location_berlin", 0, true}};
            f1.deck_ids_right = {{20, "card_b", 0, false}, {21, "card_a", 1, false}, {22, "card_b", 2, false}};
            tr.update(make_tracker_view(f1, TOP_FRONT));
            check(tr.baseline_set && tr.baseline_exact, "origin baseline captured at turn 1");
            check(tr.opp_groups.empty(), "HQ card not logged as played");
            check(tr.my_deck_total == 3 && tr.my_deck[0].name == "card_b" && tr.my_deck[0].count == 2,
                  "my deck grouped by card");
            Snapshot f2 = f1; f2.turn = 3;
            f2.deck_ids_left = deck_of(102, 10);
            f2.zones[0][LOC_HQ] = {{99, "card_location_berlin", 0, true}, {100, "card_unit_x", 1, true}};
            f2.zones[0][LOC_FRONT] = {{101, "card_unit_x", 0, true}, {500, "card_unit_x", 1, true}};  // 500 = 局内衍生
            f2.zones[0][LOC_HAND] = {{600, "secret_in_hand", 0, false}};
            tr.update(make_tracker_view(f2, TOP_FRONT));
            check(tr.opp_groups.size() == 1 && tr.opp_groups[0].copies == 3, "copies counted per card id");
            check(tr.opp_groups[0].from_deck == 2 && tr.opp_groups[0].generated == 1, "origin: deck vs generated");
            Snapshot f3 = f2; f3.turn = 4;
            f3.zones[0][LOC_HQ] = {{99, "card_location_berlin", 0, true}};
            f3.zones[0][LOC_FRONT].clear();
            f3.zones[0][LOC_GRAVE] = {{101, "card_unit_x", 0, true}, {103, "card_order_y", 1, true}};
            f3.zones[0][LOC_HAND] = {{600, "secret_in_hand", 0, false}, {500, "card_unit_x", 1, true}};
            Zone dk = deck_of(104, 8); dk.insert(dk.begin(), ZoneCard{100, "card_unit_x", 0, false});  // 100 被放回牌库顶
            f3.deck_ids_left = dk;
            tr.update(make_tracker_view(f3, TOP_FRONT));
            const PlayedGroup* gx = nullptr;
            for (const auto& gp : tr.opp_groups) if (gp.name == "card_unit_x") gx = &gp;
            check(tr.opp_groups.size() == 2 && tr.opp_groups[0].name == "card_order_y", "new card listed first");
            check(gx && gx->in_grave == 1 && gx->in_hand == 1 && gx->in_deck == 1, "whereabouts: grave / back to hand / back to deck");
            bool top_known = false, hand_known = false, leaked = false;
            for (const auto& k : tr.known) {
                if (k.section == KNOWN_OPP_DECK && k.id == 100 && k.pos == -1 && k.why == WHY_SEEN) top_known = true;
                if (k.section == KNOWN_OPP_HAND && k.id == 500) hand_known = true;
                if (k.name == "secret_in_hand") leaked = true;
            }
            check(top_known, "seen card back in deck (no watch) -> known in deck, no position");
            check(hand_known, "seen card returned to hand -> known");
            for (const auto& p : tr.opp_copies) if (p.name == "secret_in_hand") leaked = true;
            check(!leaked, "opp hand never enters played log / known list");
            {   // 游戏内叠加层的手牌条：隐藏手牌只给“未知”，曾公开后回手的牌给卡名
                TrackerView hv = make_tracker_view(f3, TOP_FRONT);
                auto slots = opp_hand_slots(hv, tr);
                bool ok = slots.size() == 2, slot_leak = false;
                for (const auto& h : slots) {
                    if (h.name == "secret_in_hand") slot_leak = true;
                    if (h.id == 600 && !h.name.empty()) ok = false;      // 是否算衍生由基线决定，这里只验证不泄露卡名
                    if (h.id == 500 && h.name != "card_unit_x") ok = false;
                }
                check(ok && !slot_leak, "overlay hand strip: hidden card unnamed, seen card named");
                auto groups = group_hand(slots);
                int total = 0;
                bool group_leak = false, seen_named = false;
                for (const auto& hg : groups) {
                    total += hg.n;
                    if (hg.name == "secret_in_hand") group_leak = true;
                    if (hg.kind == HG_NAMED && hg.name == "card_unit_x" && hg.n == 1) seen_named = true;
                    if (hg.kind != HG_NAMED && !hg.name.empty()) group_leak = true;
                }
                check(total == 2 && seen_named && !group_leak, "hand groups: counts add up, only known cards named");
            }
            {   // 分组规则：未知 ×N 在前，同名明置合并，同来源衍生合并，来源未知单独一组
                std::vector<HandSlot> slots6(6);
                slots6[0].id = 1;                                                     // 未知（套牌）
                slots6[1].id = 2;                                                     // 未知（套牌）
                slots6[2].id = 3; slots6[2].name = "card_a"; slots6[2].why = WHY_REVEALED;      // 明牌
                slots6[3].id = 4; slots6[3].name = "card_a"; slots6[3].why = WHY_REVEALED;      // 同名明牌
                slots6[4].id = 9001; slots6[4].gen = true; slots6[4].src = "card_src"; slots6[4].turn = 9;
                slots6[5].id = 9002; slots6[5].gen = true; slots6[5].src = "card_src"; slots6[5].turn = 9;
                std::vector<HandSlot> s2 = slots6;
                HandSlot lone; lone.id = 9003; lone.gen = true; s2.push_back(lone);  // 来源未知的衍生
                auto gs = group_hand(s2);
                check(gs.size() == 4 && gs[0].kind == HG_UNKNOWN && gs[0].n == 2 && gs[1].kind == HG_NAMED && gs[1].n == 2 &&
                      gs[2].kind == HG_DERIVED && gs[2].src == "card_src" && gs[2].n == 2 &&
                      gs[3].kind == HG_DERIVED && gs[3].src.empty() && gs[3].n == 1,
                      "hand groups: unknown xN, named merged, derived merged by source");
            }
            Snapshot f4 = f3; f4.turn = 4;
            f4.deck_ids_left = deck_of(104, 8);
            f4.deck_ids_left[0].revealed = true;           // 游戏揭示对方牌库顶（名字由 AllCardsInBattle 提供）
            f4.deck_ids_left[0].name = "card_event_fog";
            tr.update(make_tracker_view(f4, TOP_FRONT));
            bool rev_top = false;
            for (const auto& k : tr.known) if (k.section == KNOWN_OPP_DECK && k.why == WHY_REVEALED && k.pos == 1 && k.name == "card_event_fog") rev_top = true;
            check(rev_top, "revealed top-of-deck card shown at top 1");
            // ---- 换局复用 GameState 地址（match_key 不变）：上局的置顶记录不得按 id 套到新一局的牌上 ----
            {
                DeckWatch dw;
                Snapshot q; q.local_side = 0; q.match_key = 0x5A; q.turn = 1;
                q.deck_ids_left = deck_of(1, 10); q.deck_ids_right = deck_of(100, 10);
                dw.observe(q);
                q.deck_ids_right.erase(q.deck_ids_right.begin()); dw.observe(q);
                q.deck_ids_left.erase(q.deck_ids_left.begin()); dw.observe(q);
                q.turn = 6;
                q.deck_ids_right.insert(q.deck_ids_right.begin(), ZoneCard{150, "card_old_top", 0, false});
                dw.observe(q);
                TrackerView a = make_tracker_view(q, dw.top, &dw);
                check(a.opp_deck_placed.size() == 1 && a.opp_deck_placed[0].id == 150, "rematch: placed seen in old match");
                q.finished = true; dw.observe(q);                       // 上局结束
                // 新一局：同一 match_key、回合回到 1；对方套牌 id 又从小号编起，150 恰好在牌库顶
                Snapshot n; n.local_side = 0; n.match_key = 0x5A; n.turn = 1;
                n.deck_ids_left = deck_of(1, 12);
                n.deck_ids_right = deck_of(140, 12);
                std::swap(n.deck_ids_right[0], n.deck_ids_right[10]);  // 150 放到 [0]
                dw.observe(n);
                TrackerView b = make_tracker_view(n, dw.top, &dw);
                bool stale = !b.opp_deck_placed.empty() || !b.opp_placed_named.empty() || !b.opp_deck_shuffled.empty();
                check(!stale && dw.top == TOP_FRONT, "rematch with reused match_key: old placed records cleared, orientation kept");
                // 同理：只有回合倒退（上局未标记结束）、或换边，也算新一局
                MatchEdge e;
                Snapshot m; m.local_side = 0; m.match_key = 0x77; m.turn = 7;
                bool r1 = e.step(m); m.turn = 2; bool r2 = e.step(m);
                m.turn = 3; bool r3 = e.step(m); m.local_side = 1; bool r4 = e.step(m);
                m.local_side = -1; m.turn = -1; bool r5 = e.step(m);
                check(!r1 && r2 && !r3 && r4 && !r5, "match edge: turn back / side switch = new match; menu frames ignored");
            }
            // ---- 流星：牌库里的复制按身材显示；对方未知的牌不带出身材 ----
            {
                auto mz = [](int32_t id, const char* nm, int a, int d) { ZoneCard z{id, nm, 0, false}; z.max_attack = a; z.max_defense = d; return z; };
                DeckWatch dw;
                Snapshot q; q.local_side = 0; q.match_key = 0x6E; q.turn = 1;
                q.zones[0][LOC_DECK] = {mz(1, "card_unit_meteor", 1, 1), mz(2, "card_unit_meteor", 1, 1), mz(3, "card_x", 2, 2),
                                        mz(4, "card_y", 3, 3), mz(5, "card_z", 1, 1)};
                q.zones[1][LOC_DECK] = {mz(101, "card_unit_meteor", 1, 1), mz(102, "card_o", 2, 2), mz(103, "card_p", 1, 1),
                                        mz(104, "card_q", 1, 1)};
                q.deck_ids_left = q.zones[0][LOC_DECK]; q.deck_ids_right = q.zones[1][LOC_DECK];
                dw.observe(q);
                q.deck_ids_left.erase(q.deck_ids_left.begin() + 4); q.zones[0][LOC_DECK].pop_back(); dw.observe(q);
                q.deck_ids_right.erase(q.deck_ids_right.begin() + 3); q.zones[1][LOC_DECK].pop_back(); dw.observe(q);
                // 第 6 回合：我方、对方各有一张自己的流星攻击过，各自的复制只进入拥有者自己的卡组中段
                // （我方的流星攻击结算后为 1-1 → 复制 2/2；对方的攻击结算后剩 3-1 → 复制 6/2）
                q.turn = 6;
                auto ins = [&](Zone& ids, Zone& z, ZoneCard c) { ids.insert(ids.begin() + 2, c); z.push_back(c); };
                ins(q.deck_ids_left, q.zones[0][LOC_DECK], mz(6001, "card_unit_meteor", 2, 2));
                ins(q.deck_ids_right, q.zones[1][LOC_DECK], mz(6002, "card_unit_meteor", 6, 2));   // 对方的流星攻击后为 3-1
                dw.observe(q);
                TrackerView tv = make_tracker_view(q, dw.top, &dw);
                MatchTracker mt; mt.update(tv);
                int m11 = 0, m22 = 0;
                for (const auto& e : mt.my_deck) if (e.name == "card_unit_meteor") {
                    if (e.atk == 1 && e.def == 1) m11 = e.count;
                    if (e.atk == 2 && e.def == 2) m22 = e.count;
                }
                check(m11 == 2 && m22 == 1, "meteor: my deck groups copies by stats (2x 1/1, 1x 2/2)");
                bool opp22 = false;
                for (const auto& k : mt.known)
                    if (k.section == KNOWN_OPP_DECK && k.id == 6002 && k.atk == 6 && k.def == 2) opp22 = true;
                bool leak = tv.deck_stats.count(101) || tv.deck_stats.count(102);   // 对方未知的开局牌（含流星本体）
                check(opp22 && !leak, "meteor: opp copy of a damaged 3-1 meteor shows 6/2; unknown opp deck cards carry none");
                check(stats_text(4, 4) == L"身材 4/4" && stats_text(-1, -1).empty(), "meteor: stats text");
            }
            // ---- 流星：刚生成的复制只在 DeckCardIDs 里 / 先出现在牌库区 / 卡名晚一帧 ----
            {
                auto mz = [](int32_t id, const char* nm, int a, int d) { ZoneCard z{id, nm, 0, false}; z.max_attack = a; z.max_defense = d; return z; };
                DeckWatch dw;
                Snapshot q; q.local_side = 0; q.match_key = 0x6F; q.turn = 1;
                q.deck_ids_left = deck_of(1, 8); q.deck_ids_right = deck_of(100, 8);
                dw.observe(q);
                q.turn = 6;
                // 我方：复制只在 DeckCardIDs 里（卡牌表里还没映射到牌库区）：身材取 DeckCardIDs 元素上的
                q.deck_ids_left.insert(q.deck_ids_left.begin() + 3, mz(6001, "card_unit_meteor", 4, 4));
                // 对方：复制先出现在卡牌表的牌库区，下一帧才进 DeckCardIDs，且那一帧卡名还没读到
                q.zones[1][LOC_DECK].push_back(mz(6002, "card_unit_meteor", 6, 2));
                dw.observe(q);
                q.deck_ids_right.insert(q.deck_ids_right.begin() + 3, ZoneCard{6002, "", 0, false});
                dw.observe(q);
                q.deck_ids_right[3] = mz(6002, "card_unit_meteor", 6, 2);
                dw.observe(q);
                TrackerView tv = make_tracker_view(q, dw.top, &dw);
                MatchTracker mt; mt.update(tv);
                bool my44 = false, opp62 = false;
                for (const auto& e : mt.my_deck) if (e.name == "card_unit_meteor" && e.atk == 4 && e.def == 4) my44 = true;
                for (const auto& k : mt.known)
                    if (k.section == KNOWN_OPP_DECK && k.id == 6002 && k.name == "card_unit_meteor" && k.atk == 6 && k.def == 2) opp62 = true;
                check(my44, "meteor: copy only in DeckCardIDs (zone not mapped yet) still shows its stats");
                check(opp62, "meteor: opp copy seen in deck zone a frame early / name late is still known with stats");
                // 对方牌库里本来就有、一直没公开的牌被洗回中段：仍是未知卡牌
                DeckWatch d2;
                Snapshot r; r.local_side = 0; r.match_key = 0x71; r.turn = 1;
                r.deck_ids_left = deck_of(1, 8); r.deck_ids_right = deck_of(100, 8);
                r.zones[1][LOC_HAND] = {{150, "card_hidden", 0, false}};
                for (int rep = 0; rep < 6; ++rep) d2.observe(r);
                r.turn = 6;
                r.zones[1][LOC_HAND].clear();
                r.deck_ids_right.insert(r.deck_ids_right.begin() + 3, ZoneCard{150, "card_hidden", 0, false});
                d2.observe(r);
                TrackerView rv = make_tracker_view(r, d2.top, &d2);
                bool hid = true;
                for (const auto& kc : rv.opp_deck_shuffled) if (kc.id == 150 && !kc.name.empty()) hid = false;
                check(hid, "deck watch: opp hidden hand card shuffled back stays unknown");
            }
            // ---- 战斗日志：局内生成的牌 → 生成它的牌 ----
            {
                using HE = Reader::HistEntry;
                std::map<int32_t, HE> h;
                h[1] = {"drawcard", {{1001, 75}, {1002, 75}}, 1};          // 第 46 突击队加入 BLAST / 计划
                h[2] = {"damage", {{3005, 1001}}, 3};                       // 伤害条目不是生成
                h[3] = {"choosecard", {{3001, 60}}, 3};                     // 开发
                h[4] = {"drawcard", {{3001, 77}}, 5};                       // 之后被别的牌抽到：保留最早的来源
                h[5] = {"drawcard", {{7002, 50}}, 9};                       // 生成回合 7 的牌第 9 回合才出现在日志：不认
                h[6] = {"customability", {{9001, 22}, {9002, 9002}}, -1};   // 接入前的条目：回合未知也认；自己不是自己的来源
                h[7] = {"abilitydebuff", {{3006, 40}}, 3};                  // 去掉关键词 / 压制之类：不是生成
                h[8] = {"multipledamage", {{3007, 41}}, 3};
                h[9] = {"multipletargets", {{3008, 42}, {3009, 43}}, 3};    // 42 与 3008 同方：一次生成多张；43 压制敌方 3009
                std::map<int32_t, int> sides = {{42, 1}, {3008, 1}, {43, 1}, {3009, 2}};
                auto src = Reader::history_sources(h, sides);
                check(src.size() == 5 && src[1001] == 75 && src[1002] == 75 && src[3001] == 60 && src[9001] == 22
                      && !src.count(3005) && !src.count(7002) && !src.count(9002),
                      "battle log: generated id -> earliest creating entry's instigator; damage / late / self entries ignored");
                check(!src.count(3006) && !src.count(3007) && src[3008] == 42 && !src.count(3009),
                      "battle log: non-creating types skipped; multipletargets counts only for the instigator's own side");
                // 时机规则（实测 2026-11-13）：对方“解放”把 3 张“抵抗”洗入我方卡组，记在它的 gaindefense 条目里（与总部加防合并），
                // 下一回合我方恩尼格玛抽牌的 drawcard 条目又列出其中一张；11003 生成后才被蓝色军团加防
                std::map<int32_t, HE> h2;
                h2[11] = {"gaindefense", {{8001, 5}, {8002, 5}, {8003, 5}, {1, 5}}, 8};
                h2[11].listed = {{8001, 300}, {8002, 300}, {8003, 300}, {1, 300}};
                h2[12] = {"drawcard", {{8001, 51}}, 9};
                h2[12].listed = {{8001, 340}};
                h2[50] = {"gaindefense", {{11003, 11004}}, 11};
                h2[50].listed = {{11003, 520}};
                std::map<int32_t, int64_t> first = {{8001, 299}, {8002, 300}, {8003, 301}, {1, -1}, {11003, 480}};
                auto src2 = Reader::history_sources(h2, {}, first);
                check(src2[8001] == 5 && src2[8002] == 5 && src2[8003] == 5 && !src2.count(11003),
                      "battle log: source = entry listing the card when it first appears (merged entry type ignored); later entries not");
                // 我方衍生牌：生成者（来自战斗日志）是见过的牌 → 精确来源，优先于时间窗口
                DeckWatch dw;
                MatchTracker mt;
                Snapshot q; q.local_side = 0; q.match_key = 0x73; q.turn = 1;
                q.deck_ids_left = deck_of(1, 10); q.deck_ids_right = deck_of(100, 10);
                auto step = [&] { dw.observe(q); TrackerView tv = make_tracker_view(q, dw.top, &dw); mt.update(tv); };
                step(); step();
                q.turn = 3; step();
                q.zones[0][LOC_HQ].push_back({35, "card_unit_no_46_commando", 0, true});
                q.zones[0][LOC_GRAVE].push_back({36, "card_event_pams", 0, true});   // 同回合另一张会生成的牌
                step();
                ZoneCard tok{3001, "card_event_blast", 0, true}; tok.spawner = 35;
                q.zones[0][LOC_HAND].push_back(tok);
                step(); step();
                auto ms = mt.my_src.find(3001);
                check(ms != mt.my_src.end() && ms->second.src == "card_unit_no_46_commando" && ms->second.exact
                      && ms->second.how == HOW_FIELD, "battle log: my token's source from the log (exact), not the time window");
            }
            // ---- 对方牌库情报：巨人计算机 / 直布罗陀巨岩看到的对方卡组 ----
            {
                DeckWatch dw;
                MatchTracker mt;
                Snapshot q; q.local_side = 0; q.match_key = 0x72; q.turn = 1;
                q.deck_ids_left = deck_of(1, 10); q.deck_ids_right = deck_of(100, 10);
                auto step = [&] { dw.observe(q); TrackerView tv = make_tracker_view(q, dw.top, &dw); mt.update(tv); };
                auto row = [&](const char* nm) -> const MatchTracker::IntelRow* {
                    for (const auto& r : mt.intel) if (r.name == nm) return &r;
                    return nullptr;
                };
                step(); step();
                q.turn = 4;
                step();                                                // 回合交界那一帧的出牌算上一回合
                q.zones[0][LOC_GRAVE].push_back({20, "card_event_colossus", 0, true});   // 我方打出巨人计算机
                step();
                Zone& md = q.deck_ids_left;
                md.insert(md.begin() + 2, ZoneCard{4001, "card_event_blitzkrieg", 0, false});
                md.insert(md.begin() + 4, ZoneCard{4002, "card_event_air_superiority", 0, false});
                md.insert(md.begin() + 6, ZoneCard{4003, "card_event_blitzkrieg", 0, false});
                step(); step();
                const auto* bz = row("card_event_blitzkrieg");
                const auto* as = row("card_event_air_superiority");
                check(bz && bz->n == 1 && bz->copies == 2 && bz->turn == 4 && bz->src == "card_event_colossus" && as && as->n == 1
                      && as->copies == 1,
                      "intel: colossus copies may repeat -> 2 blitzkrieg copies only mean >= 1 in opp deck (turn 4)");
                // 对方之后打出一张当时在库的闪击战 → 那张可能就是被复制的，不再算
                q.deck_ids_right.erase(q.deck_ids_right.begin() + 5);
                q.zones[1][LOC_GRAVE].push_back({105, "card_event_blitzkrieg", 0, true});
                step();
                check(!row("card_event_blitzkrieg") && row("card_event_air_superiority"),
                      "intel: opp plays a blitzkrieg that was in deck -> blitzkrieg intel gone, others kept");
                // 对方打出巨人计算机（复制我方卡组洗入对方卡组）：我方卡组里的牌不是情报
                q.turn = 5;
                step();
                q.zones[1][LOC_GRAVE].push_back({106, "card_event_colossus", 1, true});
                q.deck_ids_right.erase(q.deck_ids_right.begin() + 5);
                step();
                md.insert(md.begin() + 3, ZoneCard{5001, "card_event_barrage", 0, false});
                step(); step();
                check(!row("card_event_barrage"), "intel: opp's colossus / unrelated cards in my deck are not intel");
                // 直布罗陀巨岩：第 1 段（对方卡组）计入，第 2 段（我方卡组）不计
                q.turn = 6;
                step();
                q.zones[0][LOC_GRAVE].push_back({21, "card_event_the_rock_of_gibraltar", 1, true});
                step();
                q.zones[0][LOC_HAND].push_back({6001, "card_unit_ju_87_stuka", 0, true});
                step();
                q.zones[0][LOC_HAND].push_back({6002, "card_unit_panzer_ii_c", 1, true});
                step(); step();
                check(row("card_unit_ju_87_stuka") && !row("card_unit_panzer_ii_c"),
                      "intel: rock of gibraltar -> first develop is from opp deck, second (own deck) is not");
                // 当时在库的牌都已离开牌库 → 全部扣除
                q.deck_ids_right.clear();
                step();
                check(mt.intel.empty(), "intel: all ids that were in opp deck are gone -> nothing left");
            }
            // ---- 多段开发：分段候选（贝克街分队：先特种单位，再英国指令）----
            {
                const auto st = gen_stages(gen_of("card_event_baker_street_irregulars"));
                bool ok = st.size() == 2 && !st[0].cands.empty() && !st[1].cands.empty();
                if (ok) {
                    auto has = [](const std::vector<std::string>& v, const char* c) { return std::find(v.begin(), v.end(), c) != v.end(); };
                    ok = has(st[0].cands, "card_unit_no_9_commando") && !has(st[0].cands, "card_event_raid")
                      && has(st[1].cands, "card_event_raid") && !has(st[1].cands, "card_unit_no_9_commando");
                }
                check(ok, "develop stages: baker street split into units / orders");
                check(gen_stages(gen_of("card_event_the_rock_of_gibraltar")).size() == 2 &&
                      gen_stages(gen_of("card_event_monty")).empty(), "develop stages: gibraltar 2 stages, single-stage cards none");
            }
            // ---- 效果置顶（DeckWatch）----
            {
                DeckWatch dw;
                Snapshot q; q.local_side = 0; q.match_key = 0x51; q.turn = 1;
                q.deck_ids_left = deck_of(1, 10);                       // 我方
                q.deck_ids_right = deck_of(100, 10);                    // 对方
                q.zones[1][LOC_HAND] = {{600, "opp_secret", 0, false}};
                q.zones[1][LOC_FRONT] = {{700, "card_unit_public", 0, true}};
                dw.observe(q);
                q.deck_ids_right.erase(q.deck_ids_right.begin()); dw.observe(q);      // 对方抽牌
                q.deck_ids_left.erase(q.deck_ids_left.begin()); dw.observe(q);        // 我方抽牌
                check(dw.top == TOP_FRONT, "deck watch: orientation from draws");
                // 对方牌库顶依次放入：新生成卡 777、公开过的 700、对方隐藏手牌 600；我方牌库底放入一张
                q.turn = 3;
                q.zones[1][LOC_FRONT].clear(); q.zones[1][LOC_HAND].clear();
                q.deck_ids_right.insert(q.deck_ids_right.begin(), {ZoneCard{777, "card_new_token", 0, false},
                                        ZoneCard{700, "card_unit_public", 0, false}, ZoneCard{600, "opp_secret", 0, false}});
                q.deck_ids_left.push_back({888, "card_my_bottom", 0, false});
                q.deck_ids_left.insert(q.deck_ids_left.begin(), ZoneCard{889, "card_my_top", 0, false});
                dw.observe(q);
                TrackerView pv = make_tracker_view(q, dw.top, &dw);
                bool p777 = false, p700 = false, p600_hidden = false, leak600 = false;
                for (const auto& kc : pv.opp_deck_placed) {
                    if (kc.id == 777 && kc.pos == 1 && kc.name == "card_new_token") p777 = true;
                    if (kc.id == 700 && kc.pos == 2 && kc.name == "card_unit_public") p700 = true;
                    if (kc.id == 600 && kc.pos == 3 && kc.name.empty()) p600_hidden = true;
                    if (kc.name == "opp_secret") leak600 = true;
                }
                check(p777, "placed: newly created card on top keeps name, pos 1");
                check(p700, "placed: previously public card keeps name, pos 2");
                check(p600_hidden && !leak600, "placed: hidden hand card -> position only, no name");
                check(pv.my_deck_placed.size() == 1 && pv.my_deck_placed[0].name == "card_my_top"
                      && pv.my_deck_placed[0].pos == 1, "placed: my own top placement shown, bottom ignored");
                MatchTracker mt; mt.update(pv);
                int rows = 0; bool unknown_row = false;
                for (const auto& k : mt.known) if (k.section == KNOWN_OPP_DECK && k.why == WHY_PLACED) {
                    ++rows; if (k.id == 600 && k.name.empty()) unknown_row = true;
                }
                check(rows == 3 && unknown_row, "tracker: placed rows incl. unknown card");
                // 对方抽走顶牌 777 → 进入手牌后仍认得
                q.deck_ids_right.erase(q.deck_ids_right.begin());
                q.zones[1][LOC_HAND] = {{777, "card_new_token", 0, false}};
                dw.observe(q);
                mt.update(make_tracker_view(q, dw.top, &dw));
                bool hand777 = false, top700 = false;
                for (const auto& k : mt.known) {
                    if (k.section == KNOWN_OPP_HAND && k.id == 777 && k.why == WHY_PLACED) hand777 = true;
                    if (k.section == KNOWN_OPP_DECK && k.id == 700 && k.pos == 1) top700 = true;
                }
                check(hand777 && top700, "placed card drawn -> known in hand; next placed moves to top");
                // 洗牌 → 置顶记录失去位置，有名字的转为“已知在库”
                std::reverse(q.deck_ids_right.begin(), q.deck_ids_right.end());
                dw.observe(q);
                TrackerView sv = make_tracker_view(q, dw.top, &dw);
                bool moved700 = false;
                for (const auto& kc : sv.opp_deck_shuffled) if (kc.id == 700 && kc.pos == -1) moved700 = true;
                check(sv.opp_deck_placed.empty() && moved700, "shuffle clears placed positions, named card stays known in deck");
                // 洗入：3 张新生成的抵抗插到中段（其中一张恰好落在顶端，也不给位置）
                Zone& od = q.deck_ids_right;
                od.insert(od.begin() + 3, ZoneCard{5001, "card_event_resist", 0, false});
                od.insert(od.begin() + 6, ZoneCard{5002, "card_event_resist", 0, false});
                od.insert(od.begin(), ZoneCard{5003, "card_event_resist", 0, false});
                dw.observe(q);
                TrackerView iv = make_tracker_view(q, dw.top, &dw);
                int res = 0; bool res_on_top = false;
                for (const auto& kc : iv.opp_deck_shuffled) if (kc.name == "card_event_resist") ++res;
                for (const auto& kc : iv.opp_deck_placed) if (kc.id == 5003) res_on_top = true;
                check(res == 3 && !res_on_top, "shuffled-in cards known by name, no position");
                MatchTracker it; it.update(iv);
                int shuf_rows = 0;
                for (const auto& k : it.known) if (k.section == KNOWN_OPP_DECK && k.why == WHY_SHUFFLED && k.pos == -1) ++shuf_rows;
                check(shuf_rows >= 3, "tracker: shuffled-in rows without position");
                // 对方抽走 5003（玩家看不到）→ 仍计为已知；5003 公开打出后才扣除
                od.erase(od.begin());
                q.zones[1][LOC_HAND] = {{5003, "card_event_resist", 0, false}};
                dw.observe(q);
                TrackerView dv = make_tracker_view(q, dw.top, &dw);
                int res2 = 0; bool hand_leak = false;
                for (const auto& kc : dv.opp_deck_shuffled) if (kc.name == "card_event_resist") ++res2;
                for (const auto& kc : dv.opp_placed_named) if (kc.id == 5003) hand_leak = true;
                check(res2 == 3 && !hand_leak, "drawn shuffled card: still counted, not revealed in hand");
                q.zones[1][LOC_HAND].clear();
                q.zones[1][LOC_GRAVE] = {{5003, "card_event_resist", 0, true}};
                dw.observe(q);
                TrackerView pv2 = make_tracker_view(q, dw.top, &dw);
                int res3 = 0;
                for (const auto& kc : pv2.opp_deck_shuffled) if (kc.name == "card_event_resist") ++res3;
                check(res3 == 2, "shuffled card played publicly -> removed from known deck");
            }
            // ---- 起手换牌：初始手牌回到牌库（中段 / 顶端）不算洗入、不算置顶 ----
            {
                DeckWatch dw;
                Snapshot q; q.local_side = 0; q.match_key = 0x61; q.turn = 0;
                q.deck_ids_left = deck_of(1, 12);
                q.deck_ids_right = deck_of(100, 12);
                q.zones[0][LOC_HAND] = {{50, "card_my_a", 0, true}, {51, "card_my_b", 1, true}};
                q.zones[1][LOC_HAND] = {{150, "", 0, false}, {151, "", 1, false}};
                dw.observe(q);
                q.zones[0][LOC_HAND].clear(); q.zones[1][LOC_HAND].clear();
                q.deck_ids_left.insert(q.deck_ids_left.begin() + 5, ZoneCard{50, "card_my_a", 0, false});
                q.deck_ids_left.insert(q.deck_ids_left.begin(), ZoneCard{51, "card_my_b", 0, false});
                q.deck_ids_right.insert(q.deck_ids_right.begin() + 4, ZoneCard{150, "x", 0, false});
                q.deck_ids_right.insert(q.deck_ids_right.begin(), ZoneCard{151, "y", 0, false});
                dw.observe(q);
                TrackerView mv2 = make_tracker_view(q, TOP_FRONT, &dw);
                check(mv2.my_deck_shuffled.empty() && mv2.opp_deck_shuffled.empty()
                      && mv2.my_deck_placed.empty() && mv2.opp_deck_placed.empty(), "mulligan: returned cards are not shuffled-in / placed");
                MatchTracker mt; mt.update(mv2);
                bool any_shuf = false;
                for (const auto& e : mt.my_deck) if (e.shuffled) any_shuf = true;
                check(!any_shuf, "mulligan: my deck list shows no shuffled-in count");
            }
            // ---- 对方衍生牌归因 ----
            {
                DeckWatch dw;
                MatchTracker mt;
                Snapshot q; q.local_side = 0; q.match_key = 0x71; q.turn = 1;
                q.deck_ids_left = deck_of(1, 12);
                q.deck_ids_right = deck_of(100, 12);
                auto upd = [&] { dw.observe(q); mt.update(make_tracker_view(q, TOP_FRONT, &dw)); };
                upd();
                q.turn = 5;
                q.zones[1][LOC_GRAVE] = {{500, "card_event_us_weather_bureau", 0, true}};
                q.zones[1][LOC_HAND] = {{501, "card_event_rain1_mist", 0, false}};
                upd();
                bool wx = false, leak = false;
                for (const auto& h : mt.gen_hints)
                    if (h.id == 501 && h.src == "card_event_us_weather_bureau" && h.where == LOC_HAND && h.name.empty()) wx = true;
                check(wx, "generated: forecast card in hand attributed to source, name hidden");
                q.zones[1][LOC_GRAVE].push_back({502, "card_event_pams", 1, true});
                q.deck_ids_right.insert(q.deck_ids_right.begin() + 5, ZoneCard{503, "card_event_cup_of_tea", 0, false});
                upd();
                bool dev = false;
                for (const auto& h : mt.gen_hints) if (h.id == 503 && h.src == "card_event_pams" && h.where == LOC_DECK) dev = true;
                for (const auto& k : mt.known) if (k.name == "card_event_cup_of_tea") leak = true;
                check(dev && !leak, "generated: developed card into deck -> hint, chosen card not leaked");
                q.zones[1][LOC_GRAVE].push_back({504, "card_event_retribution", 2, true});
                q.zones[1][LOC_HAND].push_back({505, "card_event_retribution1", 1, false});
                upd();
                bool fixed = false;
                for (const auto& h : mt.gen_hints) if (h.id == 505 && h.name == "card_event_retribution1") fixed = true;
                check(fixed, "generated: single fixed candidate -> name known");
                q.zones[1][LOC_HAND].erase(q.zones[1][LOC_HAND].begin());   // 天气牌打出
                q.zones[1][LOC_GRAVE].push_back({501, "card_event_rain1_mist", 3, true});
                upd();
                bool gone = true;
                for (const auto& h : mt.gen_hints) if (h.id == 501) gone = false;
                check(gone, "generated: played card leaves hint list");
            }
            // ---- 生成者字段：精确归因，优先于时间窗口 ----
            {
                DeckWatch dw;
                MatchTracker mt;
                Snapshot q; q.local_side = 0; q.match_key = 0x81; q.turn = 1;
                q.deck_ids_left = deck_of(1, 12);
                q.deck_ids_right = deck_of(100, 12);
                q.zones[1][LOC_HAND] = {{150, "card_event_secret_hand", 0, false}};
                auto upd = [&] { dw.observe(q); mt.update(make_tracker_view(q, TOP_FRONT, &dw)); };
                upd();
                q.turn = 5;
                // 同一帧公开了两张来源卡：时间窗口会选最近的信使队；生成者字段指向气象局
                q.zones[1][LOC_GRAVE] = {{500, "card_event_us_weather_bureau", 0, true}, {502, "card_event_pams", 1, true}};
                ZoneCard w{501, "card_event_rain1_mist", 1, false}; w.spawner = 500;
                ZoneCard x{503, "card_event_dilemma", 2, false}; x.spawner = 150;   // 生成者在对方手牌（隐藏）
                q.zones[1][LOC_HAND].push_back(w);
                q.zones[1][LOC_HAND].push_back(x);
                upd();
                bool exact = false, leak = false;
                for (const auto& h : mt.gen_hints) {
                    if (h.id == 501 && h.exact && h.src == "card_event_us_weather_bureau") exact = true;
                    if (h.id == 503 && (h.exact || h.src == "card_event_secret_hand")) leak = true;
                }
                check(exact, "spawner field: exact source overrides time window");
                check(!leak, "spawner field: hidden spawner name not leaked");
            }
            // ---- 转换：新牌归执行转换的卡，被转换的原卡不是来源 ----
            {
                DeckWatch dw;
                MatchTracker mt;
                Snapshot q; q.local_side = 0; q.match_key = 0x83; q.turn = 1;
                q.deck_ids_left = deck_of(1, 12);
                q.deck_ids_right = deck_of(100, 12);
                q.zones[1][LOC_HAND] = {{150, "card_event_pams", 0, false}, {151, "card_event_retribution", 1, false}};
                auto upd = [&] { dw.observe(q); mt.update(make_tracker_view(q, TOP_FRONT, &dw)); };
                upd();
                // 我方回合：我方四号坦克歼击车把对方手牌里的信使队转换为“生产”（原卡进弃牌区，新 id 进手牌）
                q.turn = 5; q.local_turn = 1;
                q.zones[0][LOC_HQ] = {{20, "card_unit_jagdpanzer_iv", 0, true}};
                upd();
                q.zones[1][LOC_HAND] = {{151, "card_event_retribution", 0, false}, {5003, "card_event_production", 1, false}};
                q.zones[1][LOC_GRAVE] = {{150, "card_event_pams", 0, true}};
                upd(); upd();
                bool by_conv = false, by_orig = false, named = false;
                for (const auto& h : mt.gen_hints)
                    if (h.id == 5003) {
                        by_conv = h.src == "card_unit_jagdpanzer_iv" && h.how == HOW_CONVERT;
                        by_orig = h.src == "card_event_pams";
                        named = h.name == "card_event_production";
                    }
                check(by_conv && !by_orig, "convert: new card attributed to the converting card, not the converted original");
                check(named, "convert: fixed result (Production) known to the player");
                bool orig_play = false;
                for (const auto& p : mt.plays) if (p.id == 150) orig_play = true;
                check(!orig_play, "convert: converted original is not counted as a play");
                // 对方回合：对方正常打出生成牌（离开手牌进弃牌区 + 新牌进手牌），场上的歼击车不算转换
                q.turn = 6; q.local_turn = 0;
                upd();
                q.zones[1][LOC_HAND] = {{5003, "card_event_production", 0, false}, {6001, "card_event_retribution1", 1, false}};
                q.zones[1][LOC_GRAVE].push_back({151, "card_event_retribution", 1, true});
                upd(); upd();
                bool wrong = false, right = false;
                for (const auto& h : mt.gen_hints)
                    if (h.id == 6001) { wrong = h.how == HOW_CONVERT; right = h.src == "card_event_retribution"; }
                check(right && !wrong, "convert: ordinary generator play on the owner's turn is not taken as a conversion");
                // 对方回合：对方打出的生成指令被我方 HMS 权杖号反制、转换为“计划”返回其手牌
                q.turn = 7;
                q.zones[1][LOC_HAND].push_back({152, "card_event_retribution", 2, false});
                upd();
                q.zones[1][LOC_HAND].pop_back();
                q.zones[1][LOC_HAND].push_back({7001, "card_event_plan", 2, false});
                q.zones[1][LOC_GRAVE].push_back({152, "card_event_retribution", 2, true});
                q.zones[0][LOC_GRAVE] = {{30, "card_event_hms_spectre", 0, true}};
                upd(); upd();
                bool spectre = false;
                for (const auto& h : mt.gen_hints)
                    if (h.id == 7001) spectre = h.src == "card_event_hms_spectre" && h.how == HOW_CONVERT && h.name == "card_event_plan";
                check(spectre, "convert: countered order converted by my countermeasure -> source is the countermeasure");
            }
            // ---- 我方牌库：从低费到高费；被效果改过的费用（信使队开发的牌为 0）按实例费用显示、单独计数 ----
            {
                MatchTracker mt;
                Snapshot q; q.local_side = 0; q.match_key = 0x84; q.turn = 3;
                auto mk = [](int32_t id, const char* n, int cost) { ZoneCard c{id, n, 0, false}; c.cost = cost; return c; };
                q.zones[0][LOC_DECK] = {mk(1, "card_event_anzac_spirit", 8), mk(2, "card_event_aans", 3),
                                        mk(3, "card_event_pams", 1), mk(2001, "card_event_aans", 0)};
                q.deck_ids_left = q.zones[0][LOC_DECK];
                q.deck_ids_right = deck_of(100, 12);
                mt.update(make_tracker_view(q, TOP_FRONT, nullptr));
                const auto& d = mt.my_deck;
                bool order = d.size() == 4 && d[0].name == "card_event_aans" && d[0].cost == 0 && d[1].name == "card_event_pams"
                          && d[2].name == "card_event_aans" && d[2].cost == 3 && d[3].name == "card_event_anzac_spirit";
                check(order, "my deck: sorted by cost low -> high, cost-0 developed copy listed separately at its real cost");
                check(!d.empty() && deck_cost_note(d[0]) == L"花费 0（卡面 3）" && d.size() > 2 && deck_cost_note(d[2]).empty(),
                      "my deck: changed cost noted, unchanged cost not");
            }
            // ---- 我方牌库里的衍生牌：显示来源；与同名的开局套牌分行 ----
            {
                DeckWatch dw;
                MatchTracker mt;
                Snapshot q; q.local_side = 0; q.match_key = 0x85; q.turn = 1;
                auto mk = [](int32_t id, const char* n, int cost) { ZoneCard c{id, n, 0, false}; c.cost = cost; return c; };
                q.zones[0][LOC_DECK] = {mk(1, "card_event_anzac_spirit", 8), mk(7, "card_event_cup_of_tea", 1)};
                q.deck_ids_left = q.zones[0][LOC_DECK];
                q.deck_ids_right = deck_of(100, 12);
                q.zones[0][LOC_HAND] = {mk(5, "card_event_pams", 1)};
                auto upd = [&] { dw.observe(q); mt.update(make_tracker_view(q, TOP_FRONT, &dw)); };
                upd();
                q.turn = 4; q.local_turn = 1;
                upd();
                q.zones[0][LOC_HAND].clear();
                q.zones[0][LOC_GRAVE] = {mk(5, "card_event_pams", 1)};
                q.zones[0][LOC_DECK].push_back(mk(4001, "card_event_cup_of_tea", 1));   // 实测：读到的仍是卡面花费
                q.deck_ids_left = q.zones[0][LOC_DECK];
                upd(); upd();
                const DeckEntry *base = nullptr, *dev = nullptr;
                for (const auto& e : mt.my_deck)
                    if (e.name == "card_event_cup_of_tea") (e.gen ? dev : base) = &e;
                check(base && dev && base->count == 1 && dev->count == 1 && dev->cost == 0,
                      "my deck: developed copy listed apart from the starting-deck copy; PAMS card shown at cost 0 although read as 1");
                check(dev && dev->src == "card_event_pams" && dev->exact && deck_src_note(*dev) == L"来自 警察辅助信使队"
                      && base && deck_src_note(*base).empty(), "my deck: developed card shows its source");
            }
            // ---- 出牌顺序 × id 序号对齐 ----
            {
                DeckWatch dw;
                MatchTracker mt;
                Snapshot q; q.local_side = 0; q.match_key = 0xA1; q.turn = 5;
                q.deck_ids_left = deck_of(1, 12);
                q.deck_ids_right = deck_of(40, 12);
                auto upd = [&] { dw.observe(q); mt.update(make_tracker_view(q, TOP_FRONT, &dw)); };
                upd();
                // 第 6 回合：同一帧先后打出激怒、美国气象局，各生成 1 张进手牌（6001、6002）
                q.turn = 6;
                upd();   // 回合号先推进（真实对局里回合号变化那一帧的动作属于上一回合）
                q.zones[1][LOC_GRAVE] = {{60, "card_event_retribution", 0, true}, {61, "card_event_us_weather_bureau", 1, true}};
                q.zones[1][LOC_HAND] = {{6001, "card_event_retribution1", 0, false}, {6002, "card_event_rain1_mist", 1, false}};
                upd();
                std::string s1, s2;
                for (const auto& h : mt.gen_hints) {
                    if (h.id == 6001 && h.how == HOW_ORDER) s1 = h.src;
                    if (h.id == 6002 && h.how == HOW_ORDER) s2 = h.src;
                }
                check(s1 == "card_event_retribution" && s2 == "card_event_us_weather_bureau",
                      "play order: same-frame sources matched to id sequence");
                // 第 8 回合：先有一张来自未记录效果的公开衍生牌 8001（锚点：不在任何候选里，不占位）
                q.turn = 8;
                upd();   // 回合号先推进（真实对局里回合号变化那一帧的动作属于上一回合）
                q.zones[1][LOC_GRAVE].push_back({62, "card_event_us_weather_bureau", 2, true});
                q.zones[1][LOC_GRAVE].push_back({63, "card_event_retribution", 3, true});
                q.zones[1][LOC_FRONT] = {{8001, "card_unit_some_token", 0, true}};
                q.zones[1][LOC_HAND].push_back({8002, "card_event_rain1_mist", 2, false});
                q.zones[1][LOC_HAND].push_back({8003, "card_event_retribution1", 3, false});
                upd();
                std::string a, b;
                for (const auto& h : mt.gen_hints) {
                    if (h.id == 8002) a = h.src;
                    if (h.id == 8003) b = h.src;
                }
                check(a == "card_event_us_weather_bureau" && b == "card_event_retribution",
                      "play order: visible untracked generated card does not shift alignment");
                // 第 9 回合：对方打出巨人计算机，把我方 3 张指令的复制洗入其卡组（游戏明示）→ 卡名可见、注明来源
                q.turn = 9;
                upd();   // 回合号先推进（真实对局里回合号变化那一帧的动作属于上一回合）
                q.zones[1][LOC_GRAVE].push_back({64, "card_event_colossus", 4, true});
                Zone& od = q.deck_ids_right;
                od.insert(od.begin() + 2, ZoneCard{9001, "card_event_blackout", 0, false});
                od.insert(od.begin() + 5, ZoneCard{9002, "card_event_barrage", 0, false});
                od.insert(od.begin() + 8, ZoneCard{9003, "card_event_ambush", 0, false});
                upd();
                int shown = 0; bool hinted = false;
                for (const auto& k : mt.known)
                    if (k.section == KNOWN_OPP_DECK && k.why == WHY_SHUFFLED && k.src == "card_event_colossus" && !k.name.empty()) ++shown;
                for (const auto& h : mt.gen_hints) if (h.id >= 9001 && h.id <= 9003) hinted = true;
                check(shown == 3 && !hinted, "colossus: shuffled-in copies shown by name with source");
            }
            // ---- spawnCardChosen 时机：同帧两张来源卡，按“刚完成开发 / 选择”的那张归因 ----
            {
                DeckWatch dw;
                MatchTracker mt;
                Snapshot q; q.local_side = 0; q.match_key = 0x91; q.turn = 1;
                q.deck_ids_left = deck_of(1, 12);
                q.deck_ids_right = deck_of(100, 12);
                auto upd = [&] { dw.observe(q); mt.update(make_tracker_view(q, TOP_FRONT, &dw)); };
                upd();
                q.turn = 6;
                ZoneCard a{600, "card_event_retribution", 0, true}; a.spawn_sig = 0x1234;   // 刚开发过
                ZoneCard b{601, "card_event_us_weather_bureau", 1, true};                   // 时间窗口会选它（后公开）
                q.zones[1][LOC_GRAVE] = {a, b};
                q.zones[1][LOC_HAND] = {{602, "card_event_retribution1", 0, false}};
                upd();
                bool ok = false;
                for (const auto& h : mt.gen_hints) if (h.id == 602 && h.exact && h.src == "card_event_retribution") ok = true;
                check(ok, "spawnCardChosen timing: picks the card that just developed");
                // 之后公开区来源卡的值变化 → 新事件；旧值不再触发
                q.zones[1][LOC_HAND].push_back({603, "card_event_rain1_mist", 1, false});
                upd();
                bool infer = false;
                for (const auto& h : mt.gen_hints) if (h.id == 603 && !h.exact && h.src == "card_event_us_weather_bureau") infer = true;
                check(infer, "spawnCardChosen timing: one event claims one card, later card falls back");
            }
            // ---- 天气：系别公开、卡名隐藏；下回合入手仍归因到预报来源 ----
            {
                DeckWatch dw;
                MatchTracker mt;
                Snapshot q; q.local_side = 0; q.match_key = 0xC1; q.turn = 1;
                q.deck_ids_left = deck_of(1, 12);
                q.deck_ids_right = deck_of(100, 12);
                auto upd = [&] { dw.observe(q); mt.update(make_tracker_view(q, TOP_FRONT, &dw)); };
                upd();
                // 第 4 回合：对方打出阴天（平衡版，数据里只登记了本体）并预报；第 6 回合开始时天气牌入手
                q.turn = 4;
                upd();   // 回合号先推进（真实对局里回合号变化那一帧的动作属于上一回合）
                q.zones[1][LOC_GRAVE] = {{40, "card_event_overcast_bal", 0, true}};
                upd();
                for (int k = 0; k < 30; ++k) upd();                 // 过了时间窗口
                q.turn = 6;
                q.zones[1][LOC_HAND] = {{4001, "card_event_storm3_tropical_storm2", 0, false}};
                TrackerView wv = make_tracker_view(q, TOP_FRONT, &dw);
                bool leak = false;
                for (const auto& kc : wv.opp_hand_revealed) leak |= kc.name.find("storm") != std::string::npos;
                check(!leak && wv.opp_weather.count(4001) && wv.opp_weather[4001] == WX_STORM,
                      "weather: view exposes category only, not the card");
                upd();
                bool ok = false, named = false;
                for (const auto& h : mt.gen_hints) {
                    if (h.id == 4001 && h.wx == WX_STORM && h.src == "card_event_overcast_bal") ok = true;
                    if (h.id == 4001 && !h.name.empty()) named = true;
                }
                check(ok && !named, "weather: next-turn arrival attributed to forecast source (variant), name hidden");
                // 第 8 回合：场上的两栖卡车移至前线时预报（出牌回合早于预报回合）
                q.turn = 7;
                q.zones[1][LOC_FRONT] = {{70, "card_unit_duck_us", 0, true}};
                upd();
                q.turn = 8;
                upd();
                for (int k = 0; k < 30; ++k) upd();
                q.turn = 10;
                q.zones[1][LOC_HAND].push_back({8001, "card_event_sunny2_heatwave2", 1, false});
                upd();
                bool trig = false;
                for (const auto& h : mt.gen_hints) if (h.id == 8001 && h.wx == WX_SUNNY && h.src == "card_unit_duck_us") trig = true;
                check(trig, "weather: triggered forecast (unit on board) attributed");
                auto slots = opp_hand_slots(make_tracker_view(q, TOP_FRONT, &dw), mt);
                auto gs = group_hand(slots);
                int wgroups = 0;
                for (const auto& hg : gs) if (hg.kind == HG_DERIVED && hg.wx) ++wgroups;
                check(wgroups == 2, "weather: hand groups split by category");
                check(weather_cat("card_event_rain4_monsoon_rain_bal") == WX_RAIN && weather_cat("card_event_rainbow") == WX_NONE
                      && weather_options(WX_STORM).size() == 3, "weather: category from internal name");
            }
            Snapshot f5 = f4; f5.match_key = 0xB; f5.turn = 1;
            f5.zones[0][LOC_GRAVE].clear();
            tr.update(make_tracker_view(f5, TOP_FRONT));
            check(tr.opp_groups.empty() && tr.key == 0xB, "new match resets log");
            // ---- 中途接入：id 规则下来源仍精确 ----
            MatchTracker t3;
            Snapshot mid; mid.local_side = 0; mid.match_key = 0xD; mid.turn = 9;
            mid.deck_ids_right = deck_of(20, 12);
            mid.zones[1][LOC_FRONT] = {{30, "opp_front_unit", 0, true}, {7001, "opp_token_unit", 1, true}};
            mid.zones[1][LOC_HAND] = {{7002, "card_event_secret", 0, false}};   // 第 7 回合生成，接入前就在手里
            t3.update(make_tracker_view(mid));
            int deck_n = 0, gen_n = 0;
            bool guess = false;
            for (const auto& gp : t3.opp_groups) { deck_n += gp.from_deck; gen_n += gp.generated; guess |= gp.guess; }
            check(t3.baseline_set && deck_n == 1 && gen_n == 1 && !guess, "mid-match attach -> exact origin by id rule");
            bool pre = false;
            for (const auto& h : t3.gen_hints) if (h.id == 7002 && h.turn == 7 && h.src.empty() && h.name.empty()) pre = true;
            check(pre, "mid-match attach -> pre-attach generated hand card: turn from id, no guessed source");
            check(id_gen_turn(11002) == 11 && id_gen_seq(11002) == 2 && !id_generated(78), "id rule: turn * 1000 + seq");
            // ---- 卡牌数据：拼写容错 / 垃圾卡名 / 同 stem 串号 ----
            {
                const CardDetail* a = detail_of("card_unit_panzer_iic");          // 网站 id 写法 → 本地 panzer_ii_c
                const CardDetail* b = detail_of("card_unit_48e_rgiment");          // 网站丢了重音字母 → 辅音骨架
                check(a && std::string(a->title) == "二号坦克 C 型", "card data: spelling-normalized lookup");
                check(b && std::string(b->title) == "第 48 团", "card data: consonant-skeleton lookup (dropped accent)");
                check(zh_of("card_unit_resistance_fighter").empty(), "card data: junk import-code title ignored");
                const CardDetail* s1 = detail_of("card_event_sally");
                const CardDetail* s2 = detail_of("card_unit_sally");
                check(s1 && s2 && std::string(s1->title) == "出动" && std::string(s2->title) == "Ki-21 九七重爆",
                      "card data: same-stem unit / order kept apart");
                check(!detail_of("card_unit_no_such_card_xyz"), "card data: unknown name stays unknown");
                {   // 候选池来自游戏字节码（tools/extract_generators.py）：闪击战法 = 德国坦克且总花费 ≤3，竞争战法 ≥4
                    auto all_cost = [](const char* src, bool le3) {
                        const CardGen* gn = gen_of(src);
                        auto c = gen_cands(gn);
                        if (!gn || gn->kind != GEN_POOL || c.empty()) return false;
                        for (const auto& n : c) {
                            const CardDetail* d = detail_of(n);
                            if (n == "card_event_contest_doctrine" || !d || d->cost < 0) continue;   // 另外指定的牌 / 卡牌数据缺失的新卡
                            if (le3 ? d->cost > 3 : d->cost < 4) return false;
                        }
                        return true;
                    };
                    check(all_cost("card_event_blitz_doctrine", true) && all_cost("card_event_contest_doctrine", false),
                          "generators: develop pools from bytecode (blitz <=3, contest >=4)");
                }
                {   // 预备模式：我方开局牌里有 reserved 的牌 → 候选并入 rcands；局内生成的 reserved 牌不算依据
                    auto has = [](const char* src, const char* card) {
                        auto c = gen_cands(gen_of(src));
                        return std::find(c.begin(), c.end(), card) != c.end();
                    };
                    Snapshot rs; rs.local_side = 1; rs.match_key = 0x5E5; rs.turn = 1;
                    rs.deck_ids_left = deck_of(100, 12);
                    rs.deck_ids_right = {{20, "card_unit_panzer_iii_e", 0, false}, {21, "card_event_contest_doctrine", 1, false}};
                    rs.zones[1][LOC_HAND] = {{2001, "card_unit_panzer_iv_g", 0, true}};   // 局内生成的 reserved 牌
                    MatchTracker rt;
                    rt.update(make_tracker_view(rs, TOP_FRONT));
                    bool std_ok = !rt.reserve_mode && !has("card_event_contest_doctrine", "card_unit_panzer_iv_g");
                    rs.deck_ids_right.push_back({22, "card_unit_panzer_iv_g", 2, false});       // 开局卡组里的 reserved 牌
                    rt.update(make_tracker_view(rs, TOP_FRONT));
                    bool res_ok = rt.reserve_mode && has("card_event_contest_doctrine", "card_unit_panzer_iv_g")
                               && has("card_event_contest_doctrine", "card_unit_panzer_iv_h");
                    Snapshot rs2 = rs; rs2.match_key = 0x5E6;                                   // 换局：重新判定
                    rs2.deck_ids_right.pop_back();
                    rt.update(make_tracker_view(rs2, TOP_FRONT));
                    check(std_ok && res_ok && !rt.reserve_mode && !g_reserve_mode.load(),
                          "reserve mode: from reserved cards in my starting deck, adds reserved candidates, resets per match");
                    g_reserve_mode.store(false);
                }
            }
            {   // 回合交界：来源卡与回合号变化同帧公开，衍生 id 为上一回合 → 仍归因到来源卡
                Snapshot q; q.local_side = 0; q.match_key = 0xF;
                MatchTracker te2;
                Snapshot r = q; r.turn = 3;
                r.deck_ids_right = deck_of(40, 12);
                r.zones[1][LOC_HAND] = {{60, "card_unit_no_46_commando", 0, false}};
                r.zones[1][LOC_HQ].clear();
                te2.update(make_tracker_view(r, TOP_FRONT));
                te2.update(make_tracker_view(r, TOP_FRONT));
                r.turn = 4;
                r.zones[1][LOC_HAND] = {{3001, "card_event_blast", 0, false}, {3002, "card_event_plan", 1, false}};
                r.zones[1][LOC_HQ] = {{60, "card_unit_no_46_commando", 0, true}};
                te2.update(make_tracker_view(r, TOP_FRONT));
                int ok = 0;
                for (const auto& h : te2.gen_hints) ok += h.src == "card_unit_no_46_commando";
                check(ok == 2, "turn edge: source played in the frame the turn advanced still attributed");
                bool ft = false;
                for (const auto& p : te2.opp_copies) ft |= p.id == 60 && p.first_turn == 3;
                check(ft, "turn edge: play recorded in the previous turn");
                r.turn = 5; te2.update(make_tracker_view(r, TOP_FRONT));
                r.turn = 6; te2.update(make_tracker_view(r, TOP_FRONT));
                r.zones[1][LOC_HAND] = {{3002, "card_event_plan", 1, false}};           // 第 3 回合生成的 3001 第 6 回合才打出
                r.zones[1][LOC_GRAVE] = {{3001, "card_event_blast", 0, true}};
                te2.update(make_tracker_view(r, TOP_FRONT));
                bool late = false;
                for (const auto& p : te2.opp_copies) late |= p.id == 3001 && p.first_turn == 6;
                check(late, "generated card made earlier, played later -> first_turn is the play turn");
            }
            // ---- 对局记录（MatchRecorder）：事件与信息隔离 ----
            {
                MatchTracker rt; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
                Snapshot q; q.local_side = 1; q.match_key = 0xE; q.turn = 1; q.deck_right = 2;
                q.deck_ids_left = deck_of(100, 12);
                q.zones[0][LOC_HQ] = {{99, "card_location_berlin", 0, true}};
                q.zones[0][LOC_HAND] = {{600, "card_event_barrage", 0, false}, {101, "secret_hidden", 1, false}};
                q.zones[1][LOC_HQ] = {{98, "card_location_london", 0, true}};
                q.zones[1][LOC_HAND] = {{20, "card_a", 0, true}, {25, "card_e", 1, true}};
                q.deck_ids_right = {{21, "card_b", 0, false}, {22, "card_c", 1, false}, {24, "card_d", 2, false}};
                auto step = [&] { TrackerView rv = make_tracker_view(q, TOP_FRONT); rt.update(rv); rec.update(rv, rt); };
                step();
                q.zones[1][LOC_HAND] = {{20, "card_a", 0, true}};                            // 调度：先退回 25
                q.deck_ids_right = {{21, "card_b", 0, false}, {22, "card_c", 1, false}, {24, "card_d", 2, false},
                                    {25, "card_e", 3, false}};
                step();
                q.zones[1][LOC_HAND] = {{20, "card_a", 0, true}, {24, "card_d", 1, true}};   // 下一帧换上 24
                q.deck_ids_right = {{21, "card_b", 0, false}, {22, "card_c", 1, false}, {25, "card_e", 2, false}};
                step();
                q.turn = 2;                                               // 我方抽 21、打出 20；对方从牌库召出 100
                q.zones[1][LOC_HAND] = {{21, "card_b", 0, true}, {24, "card_d", 1, true}};
                q.zones[1][LOC_FRONT] = {{20, "card_a", 0, true}};
                q.deck_ids_right = {{22, "card_c", 0, false}, {25, "card_e", 1, false}};
                q.deck_ids_left = deck_of(101 + 1, 10);
                q.zones[0][LOC_HQ].push_back({100, "card_unit_x", 1, true});
                step();
                Snapshot keep = q;
                q.zones[1][LOC_FRONT].clear(); q.stable = false; step();  // 不稳定帧：忽略
                q = keep; q.zones[1][LOC_FRONT].clear(); step();          // 单帧缺失：去抖，不记移出
                q = keep; step();
                q.turn = 3;                                               // 对方打出指令 600、100 推进；我方 20 阵亡
                q.zones[0][LOC_HAND] = {{101, "secret_hidden", 1, false}};
                q.zones[0][LOC_GRAVE] = {{600, "card_event_barrage", 0, true}};
                q.zones[0][LOC_HQ].pop_back();
                q.zones[0][LOC_FRONT] = {{100, "card_unit_x", 0, true}};
                q.zones[1][LOC_FRONT].clear();
                q.zones[1][LOC_GRAVE] = {{20, "card_a", 0, true}};
                step();
                q.zones[0][LOC_FRONT].clear();                            // 100 被弹回对方手牌（玩家认得）
                q.zones[0][LOC_HAND].push_back({100, "card_unit_x", 2, false});
                step();
                q.zones[0][LOC_HAND].pop_back();                          // 再从手牌打出
                q.zones[0][LOC_HQ].push_back({100, "card_unit_x", 1, true});
                step();
                q.finished = true; step();
                std::string all;
                for (const auto& l : lines)                                              // 对局结束后的完整卡组（opp_deck）本就公开，不算泄露
                    if (l.find("\"type\":\"opp_deck\"") == std::string::npos) all += l + "\n";
                auto has = [&](const std::string& t) { return all.find(t) != std::string::npos; };
                check(!lines.empty() && lines[0].find("\"type\":\"header\"") != std::string::npos
                      && has("\"card\":\"card_b\",\"zh\":null,\"count\":1"), "recorder: header with my deck summary");
                check(has("\"action\":\"draw\",\"id\":21,") && has("\"action\":\"play\",\"id\":20,"), "recorder: my draw / play");
                check(has("\"side\":\"opp\",\"action\":\"from_deck\",\"id\":100,"), "recorder: opp card from deck");
                check(has("\"action\":\"play\",\"id\":600,\"card\":\"card_event_barrage\"") && has("\"from\":\"hand\",\"to\":\"discard\""),
                      "recorder: opp order played from hand");
                check(has("\"action\":\"advance\",\"id\":100,") && has("\"action\":\"destroyed\",\"id\":20,"), "recorder: advance / destroyed");
                check(has("\"action\":\"to_hand\",\"id\":100,\"card\":\"card_unit_x\""), "recorder: bounced card keeps name");
                check(has("\"action\":\"play\",\"id\":100,\"card\":\"card_unit_x\",\"zh\":null,\"from\":\"hand\""),
                      "recorder: remembered card replayed from hand");
                check(!has("secret_hidden") && !has("\"id\":101,") && !has("\"id\":102,"), "recorder: opp hidden cards never named / identified");
                check(!has("\"action\":\"removed\""), "recorder: unstable / one-frame-missing cards not logged as removed");
                check(all.find("\"action\":\"play\",\"id\":600,") < all.find("\"action\":\"destroyed\",\"id\":20,")
                      && all.find("\"action\":\"destroyed\",\"id\":20,") != std::string::npos,
                      "recorder: same-frame events in causal order (play before what it destroys)");
                check(has("\"type\":\"opp_hidden\"") && has("\"type\":\"turn\",\"t\":"), "recorder: turn + opp hidden counts");
                check(lines.back().find("\"reason\":\"finished\"") != std::string::npos, "recorder: footer on finish");
                check(has("\"action\":\"mulligan_return\",\"id\":25,") && has("\"action\":\"mulligan_draw\",\"id\":24,"),
                      "recorder: mulligan swaps labeled (return and draw in different frames)");
                check(has("\"turn\":1,\"side\":\"me\",\"action\":\"play\",\"id\":20,")
                      && has("\"turn\":2,\"side\":\"opp\",\"action\":\"play\",\"id\":600,"),
                      "recorder: turn-edge frame events go to the previous turn");
                check(has("\"type\":\"turn\",\"t\":") && has("\"turn\":3,\"active\":\"me\"")
                      && has("\"odd_turns\":\"me\",\"even_turns\":\"opp\""), "recorder: active side from play parity");
                size_t n = lines.size(); step();
                check(lines.size() == n, "recorder: nothing after finish until next match");
            }
            // ---- 对局记录：header 的版本 / 模式字段，每回合局面快照（state） ----
            {
                MatchTracker st; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
                Snapshot q; q.local_side = 0; q.match_key = 0x51; q.turn = 1;
                q.exe_digest = "0123456789abcdef0123456789abcdef"; q.mode_raw = "KardsGameInstance2.MatchType=x"; q.game_mode = 2;
                q.deck_ids_left = deck_of(100, 5);
                q.deck_ids_right = {{30, "secret_deck", 0, false}};
                q.zones[0][LOC_HQ] = {{90, "card_location_berlin", 0, true}};
                q.zones[0][LOC_HAND] = {{110, "card_event_barrage", 0, false, false, -1, 0, -1, -1, -1, -1, 2}};
                q.zones[0][LOC_FRONT] = {{111, "card_unit_x", 0, true, false, -1, 0, 3, 4}};
                q.zones[1][LOC_HQ] = {{91, "card_location_london", 0, true}, {112, "card_unit_y", 1, true, false, -1, 0, 2, 5}};
                q.zones[1][LOC_HAND] = {{20, "secret_opp", 0, false}};
                auto step = [&] { TrackerView rv = make_tracker_view(q, TOP_FRONT); st.update(rv); rec.update(rv, st); };
                auto count_state = [&] { int k = 0; for (const auto& l : lines) k += l.find("\"type\":\"state\"") != std::string::npos; return k; };
                step();
                check(lines[0].find("\"game_build\":\"0123456789abcdef\",\"card_data\":\"" + std::string(kCardDataHash) + "\"") != std::string::npos
                      && lines[0].find("\"mode\":{\"selected\":2,\"name\":\"classic\",\"reserve\":true,\"raw\":\"KardsGameInstance2.MatchType=x\"}") != std::string::npos
                      && lines[0].find("\"schema\":3") != std::string::npos, "recorder: header has game build / card data / mode");
                for (int k = 0; k < 4; ++k) step();
                check(count_state() == 0, "state: waits for the turn start to settle");
                for (int k = 0; k < 6; ++k) step();
                check(count_state() == 1, "state: one snapshot for the turn joined in");
                q.turn = 2;
                for (int k = 0; k < 12; ++k) step();
                check(count_state() == 2, "state: one snapshot per turn");
                std::string sl;
                for (const auto& l : lines) if (l.find("\"type\":\"state\"") != std::string::npos) sl = l;
                check(sl.find("\"turn\":2,") != std::string::npos
                      && sl.find("\"hand\":[{\"id\":110,\"card\":\"card_event_barrage\"") != std::string::npos
                      && sl.find("\"cost\":2}") != std::string::npos
                      && sl.find("{\"id\":111,\"card\":\"card_unit_x\",\"zh\":null,\"slot\":0,\"atk\":3,\"def\":4,\"hp\":null}") != std::string::npos
                      && sl.find("{\"id\":112,\"card\":\"card_unit_y\",\"zh\":null,\"slot\":1,\"atk\":2,\"def\":5,\"hp\":null}") != std::string::npos
                      && sl.find("\"hand_count\":1,\"deck_count\":1") != std::string::npos
                      && sl.find("\"deck_count\":5,") != std::string::npos, "state: hand with cost, both boards, counts");
                std::string all; for (const auto& l : lines) all += l;
                check(all.find("secret_opp") == std::string::npos && all.find("secret_deck") == std::string::npos
                      && sl.find("\"hand_known\":[]") != std::string::npos, "state: opp hidden hand / deck never named");
                q.turn = 3; step(); q.turn = 4;                          // 快照还没写就又换回合：只写新回合的
                for (int k = 0; k < 12; ++k) step();
                check(count_state() == 3, "state: turn skipped before settling gets no stale snapshot");
                // 费用补满动画：界面停在回合切换时的值期间不写，跳到满费后写，est 已按界面值校正
                MatchTracker st2; MatchRecorder rec2; std::vector<std::string> l2; rec2.capture = &l2;
                Snapshot w = q; w.match_key = 0x52; w.turn = 1; w.starting_side = 1; w.ui_kredits_mine = 1; w.ui_kredits_enemy = 0;
                auto step2 = [&] { TrackerView rv = make_tracker_view(w, TOP_FRONT); st2.update(rv); rec2.update(rv, st2); };
                auto last_state = [&] { std::string r; for (const auto& l : l2) if (l.find("\"type\":\"state\"") != std::string::npos) r = l; return r; };
                for (int k = 0; k < 10; ++k) step2();
                w.turn = 2; for (int k = 0; k < 10; ++k) step2();
                w.turn = 3; w.ui_kredits_mine = 0;                       // 我方第 2 个回合：界面先停在上回合剩的 0
                for (int k = 0; k < 12; ++k) step2();
                check(last_state().find("\"turn\":3,") == std::string::npos, "state: waits while kredits refill animation runs");
                w.ui_kredits_mine = 3;                                    // 跳到 3（含加费效果，比规则推算的 2 多）
                for (int k = 0; k < 3; ++k) step2();
                const std::string ls = last_state();
                check(ls.find("\"turn\":3,") != std::string::npos && ls.find("\"kredits\":{\"est\":3,\"slots\":2,\"ui\":3}") != std::string::npos,
                      "state: written after refill, est corrected from the UI value");
            }
            // ---- 对局记录第二阶段：攻击 / 总部伤害 / 攻防 / 胜负 / 国家 / 行动方 ----
            {
                MatchTracker bt; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
                Snapshot q; q.local_side = 0; q.match_key = 0x10; q.turn = 3;
                q.starting_side = 2; q.local_turn = 1; q.winner_side = 0; q.pregame_state = 4;
                q.main_faction[0] = 5; q.ally_faction[0] = 4; q.main_faction[1] = 2; q.ally_faction[1] = 10;
                q.hq_damaged_turn[0] = 0; q.hq_damaged_turn[1] = 0; q.destroyed_supported = true;
                q.fatigue[0] = 1; q.fatigue[1] = 1;
                q.deck_ids_left = deck_of(1, 10);
                q.deck_ids_right = deck_of(100, 12);
                auto unit = [](int32_t id, const char* nm, int slot, int a, int d, int cnt, int32_t tgt = -1) {
                    ZoneCard z{id, nm, slot, true}; z.max_attack = a; z.max_defense = d; z.attack_count = cnt; z.target = tgt; return z;
                };
                q.zones[0][LOC_HQ] = {unit(98, "card_location_london", 0, 0, 20, 0)};
                q.zones[0][LOC_FRONT] = {unit(10, "card_unit_mine", 0, 3, 3, 0)};
                q.zones[1][LOC_HQ] = {unit(41, "card_location_berlin", 0, 0, 20, 0)};
                q.zones[1][LOC_FRONT] = {unit(50, "card_unit_theirs", 1, 2, 2, 0)};
                { ZoneCard h = unit(60, "secret_unit", 0, 9, 9, 0); h.seen = false; q.zones[1][LOC_HAND] = {h}; }
                q.zones[0][LOC_HAND] = {unit(3005, "card_event_blast", 0, -1, -1, 0), unit(11, "card_unit_arty", 1, 2, 2, 0)};
                auto step = [&] { TrackerView bv = make_tracker_view(q, TOP_FRONT); bt.update(bv); rec.update(bv, bt); };
                step();
                q.zones[0][LOC_FRONT] = {unit(10, "card_unit_mine", 0, 3, 3, 1, 50)};   // 我方攻击 50，50 被摧毁
                q.zones[1][LOC_FRONT].clear();
                q.zones[1][LOC_GRAVE] = {unit(50, "card_unit_theirs", 0, 2, 2, 0)};
                q.destroyed[1] = {50};
                step();
                q.turn = 4; q.local_turn = 0;                                           // 对方回合
                q.zones[0][LOC_FRONT] = {unit(10, "card_unit_mine", 0, 3, 3, 0)};
                step();
                q.zones[1][LOC_HQ].push_back(unit(51, "card_unit_bomber", 1, 4, 4, 0)); // 对方打出 51
                step();
                q.zones[1][LOC_HQ][1] = unit(51, "card_unit_bomber", 1, 4, 4, 1);       // 51 攻击我方总部（无 CurrentTarget）
                q.hq_damaged_turn[0] = 4;
                step();
                {   // 显示层伤害条目：我方总部 20→16（攻击者 51）；对方隐藏手牌 60 的条目、隐藏攻击者都不能出现
                    DamageEntry a; a.id = 98; a.amount = 4; a.new_value = 16; a.attacker = 51; a.kind = "damage"; a.time = 1.5;
                    DamageEntry b; b.id = 60; b.amount = 1; b.new_value = 8; b.kind = "damage"; b.time = 1.6;
                    DamageEntry c; c.id = 10; c.amount = 1; c.new_value = 4; c.attacker = 60; c.kind = "gain"; c.time = 1.7;
                    q.damage = {a, b, c}; q.damage_supported = true;
                }
                step();
                step();                                                                 // 同一条不重复记
                q.damage.clear();
                q.zones[1][LOC_HQ][1] = unit(51, "card_unit_bomber", 1, 5, 4, 1);       // 增益
                step();
                {   // 51 攻击我方 10 的那几帧被跳过、只看到 51 吃了 10 的反击伤害 → 推断 51 攻击了 10（51 本回合已记过攻击：不重复）
                    DamageEntry r; r.id = 51; r.amount = 3; r.new_value = 1; r.attacker = 10; r.kind = "damage"; r.time = 2.5;
                    q.damage = {r};
                }
                step();
                q.damage.clear();
                q.zones[0][LOC_HAND] = {unit(11, "card_unit_arty", 1, 2, 2, 0)};       // 第 3 回合生成的 3005 现在才打出
                q.zones[0][LOC_GRAVE] = {unit(3005, "card_event_blast", 0, -1, -1, 0)};
                step();
                q.zones[0][LOC_HAND].clear();                                           // 打出 11（闪击）当帧攻击对方总部
                q.zones[0][LOC_HQ].push_back(unit(11, "card_unit_arty", 1, 2, 2, 1, 41));
                q.hq_damaged_turn[1] = 2;
                step();
                q.fatigue[0] = 2; step();                                               // 我方受到 1 点疲劳
                q.zones[0][LOC_FRONT] = {unit(10, "card_unit_mine", 0, 3, 3, 0)};
                q.zones[1][LOC_HQ][1] = unit(51, "card_unit_bomber", 1, 5, 4, 2);       // 再攻击：我方 10 被摧毁
                q.zones[0][LOC_FRONT].clear();
                q.zones[0][LOC_GRAVE] = {unit(3005, "card_event_blast", 0, -1, -1, 0), unit(10, "card_unit_mine", 1, 3, 3, 0)};
                q.destroyed[0] = {10};
                step();
                const size_t pre_fin = lines.size();
                q.finished = true; step();                                              // winnerSide 还没写
                size_t before = lines.size();
                q.winner_side = 1; step();
                std::string all, deck_line;
                size_t deck_at = 0;
                for (size_t li = 0; li < lines.size(); ++li) {                              // 对局结束后的完整卡组另外检查
                    if (lines[li].find("\"type\":\"opp_deck\"") != std::string::npos) { deck_line = lines[li]; deck_at = li; continue; }
                    all += lines[li] + "\n";
                }
                check(!deck_line.empty() && deck_at >= pre_fin && deck_line.find("\"card\":\"secret_unit\"") != std::string::npos
                      && deck_line.find("card_unit_bomber") != std::string::npos && deck_line.find("card_location_") == std::string::npos
                      && deck_line.find("card_event_blast") == std::string::npos,
                      "battle: opponent's full starting deck (hidden hand included, HQ / generated excluded) only after MatchFinished");
                auto has = [&](const std::string& t) { return all.find(t) != std::string::npos; };
                check(has("\"first\":\"opp\",\"me_faction\":{\"main\":\"usa\",\"ally\":\"soviet\"},\"opp_faction\":{\"main\":\"britain\",\"ally\":\"anzac\"}"),
                      "battle: header has first player and factions");
                check(has("\"type\":\"attack\",\"t\":") && has("\"side\":\"me\",\"id\":10,\"card\":\"card_unit_mine\",\"zh\":null,\"atk\":3,\"target\":\"unit\",\"target_id\":50,")
                      && has("\"by\":\"current_target\""), "battle: my attack with CurrentTarget");
                check(has("\"side\":\"opp\",\"id\":51,\"card\":\"card_unit_bomber\",\"zh\":null,\"atk\":4,\"target\":\"hq\",\"by\":\"hq_damage\""),
                      "battle: opp attack on HQ inferred from HQ damage");
                check(has("\"type\":\"hq_damage\"") && has("\"side\":\"me\",\"amount\":4,\"turn_total\":4,\"match_total\":4,\"hq_left_est\":16,\"by_attack\":51"),
                      "battle: HQ damage attributed to the attack");
                check(has("\"target\":\"unit\",\"target_id\":10,\"target_card\":\"card_unit_mine\",\"target_zh\":null,\"by\":\"destroyed\""),
                      "battle: opp attack target inferred from destroyed unit");
                check(has("\"type\":\"stats\"") && has("\"atk\":5,\"def\":4,\"prev_atk\":4,\"prev_def\":4"), "battle: stat change");
                check(has("\"action\":\"created\",\"id\":51,\"card\":\"card_unit_bomber\",\"zh\":null,\"from\":null,\"to\":\"hq\",\"slot\":1,\"atk\":4,\"def\":4,"),
                      "battle: board entry carries atk / def");                check(has("\"turn\":4,\"active\":\"opp\""), "battle: active side from IsLocalClientTurn");
                check(lines.size() == before + 1 && lines.back().find("\"result\":\"win\",\"winner\":\"me\",\"hq_damage_taken\":{\"me\":4,\"opp\":2}") != std::string::npos,
                      "battle: footer waits for winnerSide, result + HQ damage totals");
                check(!has("secret_unit") && !has("\"atk\":9") && !has("\"id\":60,") && !has("\"by_id\":60"),
                      "battle: opp hidden hand stats / damage / attacker never leak");
                check(has("\"type\":\"hp\"") && has("\"id\":98,\"card\":\"card_location_london\",\"zh\":\"亚历山大港\",\"hq\":true,\"kind\":\"damage\",\"amount\":4,\"change\":-4,\"hp\":16,\"by_id\":51,\"by_card\":\"card_unit_bomber\"")
                      && has("\"id\":10,\"card\":\"card_unit_mine\",\"zh\":null,\"kind\":\"gain\",\"amount\":1,\"change\":1,\"hp\":4}"),
                      "battle: damage entries give exact HP and attacker (hidden attacker masked)");
                {
                    size_t n = 0, at = 0;
                    while ((at = all.find("\"type\":\"hp\"", at)) != std::string::npos) { ++n; ++at; }
                    check(n == 3, "battle: each damage entry logged once");
                check(!has("\"by\":\"counter_damage\""), "battle: no inferred attack when the attack was already logged this turn");
                }
                check(has("\"turn\":4,\"side\":\"me\",\"action\":\"play\",\"id\":3005,"),
                      "battle: generated card played later uses the current turn, not its generation turn");
                {
                    size_t pl = all.find("\"action\":\"play\",\"id\":11,");
                    size_t at = all.find("\"side\":\"me\",\"id\":11,\"card\":\"card_unit_arty\",\"zh\":null,\"atk\":2,\"target\":\"hq\",\"by\":\"current_target\",\"just_played\":true");
                    size_t hd = all.find("\"side\":\"opp\",\"amount\":2,");
                    check(pl != std::string::npos && at != std::string::npos && hd != std::string::npos && pl < at && at < hd
                          && all.find("\"target_id\":41") == std::string::npos,
                          "battle: blitz attack in the deploy frame logged after the play, play carries no duplicate target");
                }
                check(has("\"type\":\"fatigue\"") && has("\"side\":\"me\",\"damage\":1,\"next_damage\":2"), "battle: fatigue event");
                check(lines.back().find("\"hq_left_est\":{\"me\":16,\"opp\":18},\"hq_hp\":{\"me\":16,\"opp\":null},\"end\":\"other\"") != std::string::npos,
                      "battle: footer HQ estimate, end kind");
            }
            // ---- 费用估算：费用槽增长 / 出牌 / 单位行动 / 对方疑似反制 / 界面值 ----
            {
                MatchTracker kt; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
                Snapshot q; q.local_side = 0; q.match_key = 0x20; q.turn = 1; q.starting_side = 1; q.local_turn = 1;
                q.winner_side = 0; q.op_kredits_spent = 0; q.hq_damaged_turn[0] = q.hq_damaged_turn[1] = 0;
                q.deck_ids_left = deck_of(1, 10);
                q.deck_ids_right = deck_of(100, 12);
                ZoneCard mine{20, "card_unit_cheap", 0, true}; mine.cost = 1;
                q.zones[0][LOC_HAND] = {mine};
                q.zones[1][LOC_HAND] = {{150, "", 0, false}, {151, "", 1, false}, {152, "", 2, false}};
                auto step = [&] { TrackerView kv = make_tracker_view(q, TOP_FRONT); kt.update(kv); rec.update(kv, kt); };
                step();                                                      // 第 1 回合（我方先手）：1 费
                q.zones[0][LOC_HAND].clear();
                { ZoneCard b = mine; b.cost = 0; q.zones[0][LOC_HQ] = {b}; }   // 打出 1 费单位（进场后 kredits 为 0）
                step();
                q.turn = 2; q.local_turn = 0; step();                        // 对方第 1 个回合：1 费
                q.zones[1][LOC_HAND] = {{151, "", 1, false}, {152, "", 2, false}};   // 手牌少一张、无公开出牌
                step();
                q.turn = 3; q.local_turn = 1; q.op_kredits_spent = 0; q.ui_kredits_mine = 2; step();   // 我方第 2 个回合：2 费
                q.op_kredits_spent = 1; q.ui_kredits_mine = 1; step();      // 单位行动花 1
                q.ui_kredits_mine = 4; step(); step();                       // 卡牌效果加 3 费：界面值稳定两帧后校正估算
                q.turn = 4; q.local_turn = 0; q.op_kredits_spent = 0; q.ui_kredits_enemy = 1; step();   // 对方界面停在上回合剩下的 1
                step(); step();
                q.zones[1][LOC_HAND] = {{152, "", 2, false}};
                q.zones[1][LOC_HQ] = {{151, "card_unit_panzergrenadier", 0, true}};    // 对方打出 2 费单位
                step();
                std::string all;
                for (const auto& l : lines) all += l + "\n";
                auto has = [&](const std::string& t) { return all.find(t) != std::string::npos; };
                check(lines[0].find("\"type\":\"header\"") != std::string::npos && lines[1].find("\"type\":\"kredits\"") != std::string::npos
                      && has("\"turn\":1,\"side\":\"me\",\"est\":1,\"slots\":1,")
                      && has("\"turn\":1,\"side\":\"me\",\"est\":0,\"slots\":1,"), "kredits: first turn 1 slot, card cost spent");
                check(has("\"action\":\"play\",\"id\":20,") && has("\"cost\":1"), "kredits: play event carries the cost used");
                check(has("\"turn\":2,\"side\":\"opp\",\"est\":1,\"slots\":1,\"ui\":null}")
                      && has("\"side\":\"opp\",\"est\":1,\"slots\":1,\"ui\":null,\"uncertain\":true"),
                      "kredits: opponent turn; hidden hand decrease marks uncertain");
                check(has("\"turn\":3,\"side\":\"me\",\"est\":2,\"slots\":2,\"ui\":2}") && has("\"turn\":3,\"side\":\"me\",\"est\":1,\"slots\":2,\"ui\":1}"),
                      "kredits: second own turn 2 slots, operation cost spent, UI value alongside");
                check(has("\"turn\":4,\"side\":\"opp\",\"est\":0,\"slots\":2,"), "kredits: opponent public play uses card data cost");
                check(has("\"turn\":4,\"side\":\"opp\",\"est\":2,\"slots\":2,\"ui\":1") && !has("\"turn\":4,\"side\":\"opp\",\"est\":1,"),
                      "kredits: UI still showing last turn's leftover at the turn start does not override the refill");
                check(has("\"turn\":3,\"side\":\"me\",\"est\":1,\"slots\":2,\"ui\":4}") && has("\"turn\":3,\"side\":\"me\",\"est\":4,\"slots\":2,\"ui\":4}"),
                      "kredits: kredit gain seen in UI corrects the estimate once stable");
            }
            // ---- 反击推断：攻击那几帧被跳过，只看到攻击者吃了反击 ----
            {
                MatchTracker ct; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
                Snapshot q; q.local_side = 0; q.match_key = 0x40; q.turn = 8; q.starting_side = 1; q.local_turn = 0;
                q.deck_ids_left = deck_of(1, 10);
                q.deck_ids_right = deck_of(100, 12);
                ZoneCard mine{24, "card_unit_mine", 0, true}; mine.max_attack = 2; mine.max_defense = 3; mine.attack_count = 0;
                ZoneCard theirs{61, "card_unit_theirs", 0, true}; theirs.max_attack = 3; theirs.max_defense = 4; theirs.attack_count = 0;
                q.zones[0][LOC_FRONT] = {mine};
                q.zones[1][LOC_HQ] = {theirs};
                auto step = [&] { TrackerView cv = make_tracker_view(q, TOP_FRONT); ct.update(cv); rec.update(cv, ct); };
                for (int k = 0; k < 16; ++k) step();                                 // 离开回合开始的 3 秒窗口
                q.zones[0][LOC_FRONT].clear(); q.zones[0][LOC_GRAVE] = {mine};      // 第 8 回合（对方）：24 阵亡，61 吃 2 点反击
                DamageEntry r; r.id = 61; r.amount = 2; r.new_value = 2; r.attacker = 24; r.kind = "damage"; r.time = 9.0;
                q.damage = {r};
                step();
                std::string all;
                for (const auto& l : lines) all += l + "\n";
                check(all.find("\"type\":\"attack\",\"t\":") != std::string::npos
                      && all.find("\"turn\":8,\"side\":\"opp\",\"id\":61,\"card\":\"card_unit_theirs\",\"zh\":null,\"target\":\"unit\",\"target_id\":24,\"target_card\":\"card_unit_mine\",\"target_zh\":null,\"by\":\"counter_damage\",\"inferred\":true") != std::string::npos,
                      "recorder: missed attack inferred from counter damage on the active side's unit");
            }
            // ---- 反击推断的误判防护 / 半写入条目 / 结束方式按精确血量 ----
            {
                MatchTracker gt; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
                Snapshot q; q.local_side = 0; q.match_key = 0x50; q.turn = 9; q.starting_side = 1; q.local_turn = 1; q.winner_side = 0;
                q.hq_damaged_turn[0] = q.hq_damaged_turn[1] = 0;
                q.deck_ids_left = deck_of(1, 10);
                q.deck_ids_right = deck_of(100, 12);
                auto mk = [](int32_t id, const char* nm, int a, int d) { ZoneCard z{id, nm, 0, true}; z.max_attack = a; z.max_defense = d; z.attack_count = 0; return z; };
                q.zones[0][LOC_HQ] = {mk(1, "card_location_london", 0, 20)};
                q.zones[1][LOC_HQ] = {mk(41, "card_location_berlin", 0, 20), mk(61, "card_unit_theirs", 3, 4)};
                q.zones[0][LOC_FRONT] = {mk(24, "card_unit_mine", 2, 3)};
                q.zones[1][LOC_GRAVE] = {mk(4001, "card_event_blast", -1, -1), mk(62, "card_unit_dead", 2, 2)};
                auto step = [&] { TrackerView gv = make_tracker_view(q, TOP_FRONT); gt.update(gv); rec.update(gv, gt); };
                for (int k = 0; k < 16; ++k) step();                                 // 离开回合开始的 3 秒窗口
                DamageEntry a; a.id = 24; a.amount = 1; a.new_value = 2; a.attacker = 4001; a.kind = "damage"; a.time = 1.0;   // 对方指令伤害
                DamageEntry b; b.id = 24; b.amount = 1; b.new_value = 1; b.attacker = 62; b.kind = "damage"; b.time = 1.1;     // 来自弃牌堆里的单位（亡语等）
                DamageEntry z; z.id = 24; z.time = 1.2;                                                                        // 半写入（全 0）
                q.damage = {a, b, z}; step(); q.damage.clear();
                // 我方 24 打 61 吃了反击（推断），24 的真实攻击计数随后到达（同一目标 → 不重复）
                DamageEntry c; c.id = 24; c.amount = 3; c.new_value = -1; c.attacker = 61; c.kind = "damage"; c.time = 1.3;
                q.zones[1][LOC_HQ][1].max_defense = 4;
                q.damage = {c}; step(); q.damage.clear();
                q.zones[0][LOC_FRONT][0].attack_count = 1; q.zones[0][LOC_FRONT][0].target = 61; step();
                // 对方总部：受伤 6 → 14，之后回 7 → 21，再受伤 9 → 12；对方投降（不是总部被摧毁）
                q.hq_damaged_turn[1] = 6; step();
                DamageEntry h1; h1.id = 41; h1.amount = 6; h1.new_value = 14; h1.kind = "damage"; h1.time = 2.0; q.damage = {h1}; step();
                DamageEntry h2; h2.id = 41; h2.amount = 7; h2.new_value = 21; h2.kind = "gain"; h2.time = 2.1; q.damage = {h2}; step();
                q.hq_damaged_turn[1] = 15; step();
                DamageEntry h3; h3.id = 41; h3.amount = 9; h3.new_value = 12; h3.kind = "damage"; h3.time = 2.2; q.damage = {h3}; step();
                q.damage.clear();
                q.finished = true; q.winner_side = 1; step();
                std::string all;
                for (const auto& l : lines) all += l + "\n";
                auto has = [&](const std::string& t) { return all.find(t) != std::string::npos; };
                size_t n_att = 0, at = 0;
                while ((at = all.find("\"type\":\"attack\"", at)) != std::string::npos) { ++n_att; ++at; }
                check(!has("\"target_card\":\"card_event_blast\"") && !has("\"target_card\":\"card_unit_dead\""),
                      "counter inference: order damage / effects from the discard pile are not counter damage");
                check(!has("\"hp\":0}") && !has("\"kind\":null"), "hp: half-written all-zero queue entries dropped");
                check(n_att == 1 && has("\"by\":\"counter_damage\""), "counter inference: later real attack count does not duplicate it");
                check(lines.back().find("\"hq_hp\":{\"me\":null,\"opp\":12},\"end\":\"other\"") != std::string::npos,
                      "end kind: exact HQ hp (with heals) wins over the damage-sum estimate");
            }
            // ---- 对局记录：短暂断开不拆分对局 ----
            {
                MatchTracker dt; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
                Snapshot q; q.local_side = 0; q.match_key = 0x30; q.turn = 5;
                q.deck_ids_left = deck_of(1, 10);
                q.deck_ids_right = deck_of(100, 12);
                q.zones[0][LOC_HAND] = {{20, "card_a", 0, true}};
                auto step = [&] { TrackerView dv = make_tracker_view(q, TOP_FRONT); dt.update(dv); rec.update(dv, dt); };
                step(); step();
                rec.on_disconnect(&dt); rec.on_disconnect(&dt);            // 读取层出错两次
                { Snapshot m; m.local_side = -1; TrackerView mv = make_tracker_view(m); rec.update(mv, dt); }   // 重连过渡帧：不在对局
                q.zones[0][LOC_HAND].clear(); q.zones[0][LOC_HQ] = {{20, "card_a", 0, true}};   // 断开期间打出了 20
                step();
                std::string all;
                for (const auto& l : lines) all += l + "\n";
                auto has = [&](const std::string& t) { return all.find(t) != std::string::npos; };
                check(has("\"type\":\"gap\"") && !has("\"type\":\"footer\"") && has("\"action\":\"play\",\"id\":20,")
                      && all.find("\"type\":\"header\"") == all.rfind("\"type\":\"header\""),
                      "recorder: brief disconnect -> same match continues with a gap event");
                rec.on_disconnect(&dt);
                q.match_key = 0x31; q.turn = 1;                             // 回来已是另一局
                step();
                std::string all2;
                for (const auto& l : lines) all2 += l + "\n";
                check(all2.find("\"reason\":\"disconnected\"") != std::string::npos
                      && all2.find("\"type\":\"header\"") != all2.rfind("\"type\":\"header\""),
                      "recorder: reconnect into another match -> footer disconnected, new header");
            }
            // ---- 战斗日志 → 对局记录 log 事件：对方被抽到的牌只给 id；被效果消灭的单位记消灭者 ----
            {
                MatchTracker lt; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
                Snapshot q; q.local_side = 1; q.match_key = 0x10; q.turn = 3; q.deck_left = 5; q.deck_right = 5;
                q.deck_ids_left = deck_of(1, 5); q.deck_ids_right = deck_of(500, 5);
                q.zones[0][LOC_HQ] = {{98, "card_location_berlin", 0, true}};
                q.zones[0][LOC_FRONT] = {{40, "card_unit_opp_tank", 0, true}};
                q.zones[0][LOC_GRAVE] = {{17, "card_event_minor_nation_conquest", 0, true}};
                q.zones[0][LOC_HAND] = {{30, "card_secret_drawn", 0, false}};
                q.zones[1][LOC_HQ] = {{99, "card_location_london", 0, true}, {70, "card_unit_mine", 1, true}};
                q.zones[1][LOC_GRAVE] = {{71, "card_event_corps_command", 0, true}};
                q.battle_log_supported = true;
                q.battle_log = {{1, "drawcard", 17, 0, 3, {30}}, {2, "choosecard", 70, 1, 3, {}}};
                auto step = [&] { TrackerView rv = make_tracker_view(q, TOP_FRONT); lt.update(rv); rec.update(rv, lt); };
                step(); step();
                q.battle_log[1].affected = {3001};                            // 开发结果晚两帧写入
                q.zones[1][LOC_HAND] = {{3001, "card_event_blast", 0, true}};
                step();
                q.battle_log.push_back({3, "destroy", 71, 1, 3, {40}});       // 我方指令消灭对方 40
                q.zones[0][LOC_FRONT].clear();
                q.zones[0][LOC_GRAVE].push_back({40, "card_unit_opp_tank", 1, true});
                for (int k = 0; k < 6; ++k) step();
                std::string all;
                for (const auto& l : lines) all += l + "\n";
                auto has = [&](const std::string& t) { return all.find(t) != std::string::npos; };
                auto count = [&](const std::string& t) { size_t n = 0, p = 0; while ((p = all.find(t, p)) != std::string::npos) { ++n; ++p; } return n; };
                check(has("\"kind\":\"drawcard\",\"side\":\"opp\",\"inst\":17,\"card\":\"card_event_minor_nation_conquest\"")
                      && has("\"affected\":[{\"id\":30,\"card\":null,\"zh\":null}]") && !has("card_secret_drawn"),
                      "battle log: opp effect draw -> drawn card id only, never its name");
                check(count("\"kind\":\"choosecard\"") == 1 && has("{\"id\":3001,\"card\":\"card_event_blast\"") && !has("\"revised\""),
                      "battle log: entry emitted once after its result settles");
                check(has("\"action\":\"destroyed\",\"id\":40,") && has("\"destroyed_by\":71,\"destroyed_by_card\":\"card_event_corps_command\""),
                      "battle log: unit destroyed by an effect records the destroyer");
                Snapshot off = q; off.local_side = -1;
                check(make_tracker_view(off).s.battle_log.empty(), "battle log: dropped when not in a match");
            }
            // ---- 战斗日志：弃牌（discard）与打出分开；转换（multipletargets）认执行转换的卡；战争财（target） ----
            {
                MatchTracker wt; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
                Snapshot q; q.local_side = 0; q.match_key = 0x12; q.turn = 5; q.local_turn = 1;
                q.deck_ids_left = deck_of(1, 6); q.deck_ids_right = deck_of(100, 6);
                q.zones[0][LOC_HQ] = {{98, "card_location_berlin", 0, true}};
                q.zones[0][LOC_HAND] = {{60, "card_event_barrage", 0, true}, {61, "card_event_blitzkrieg", 1, true}};
                q.zones[1][LOC_HAND] = {{150, "card_event_pams", 0, false}};
                q.battle_log_supported = true;
                auto step = [&] { TrackerView w = make_tracker_view(q, TOP_FRONT); wt.update(w); rec.update(w, wt); return w; };
                step(); step();
                q.zones[0][LOC_HAND] = {{61, "card_event_blitzkrieg", 1, true}};            // 60 被弃掉、61 打出
                q.zones[0][LOC_GRAVE] = {{60, "card_event_barrage", 0, true}, {61, "card_event_blitzkrieg", 1, true}};
                q.zones[0][LOC_HAND].clear();
                q.battle_log = {{1, "discard", 77, 0, 5, {60}}};
                TrackerView w = step(); w = step();
                GraveInfo G = grave_info(w, wt, w.mine);
                int disc = -1, play = -1;
                for (const auto& r : G.rows) {
                    if (r.name == "card_event_barrage") disc = r.cat;
                    if (r.name == "card_event_blitzkrieg") play = r.cat;
                }
                check(disc == GC_DISCARD && play == GC_PLAYED, "battle log: order discarded from hand listed as discarded, not played");
                std::string all; for (const auto& l : lines) all += l + "\n";
                check(all.find("\"action\":\"discard\",\"id\":60,") != std::string::npos
                      && all.find("\"action\":\"play\",\"id\":61,") != std::string::npos, "battle log: recorder tells discard from play");
                // 转换：两张会转换的牌先后打出，时间上更近的是 HMS 权杖号，日志说是快乐时光
                q.zones[0][LOC_GRAVE].push_back({31, "card_event_happy_time", 2, true});
                step();
                q.zones[0][LOC_GRAVE].push_back({30, "card_event_hms_spectre", 3, true});
                q.zones[1][LOC_HAND] = {{5003, "card_event_plan", 0, false}};
                q.zones[1][LOC_GRAVE] = {{150, "card_event_pams", 0, true}};
                q.battle_log.push_back({2, "multipletargets", 31, 1, 5, {150}});
                step(); step();
                auto cv = wt.conv.find(5003);
                check(cv != wt.conv.end() && cv->second.src == "card_event_happy_time" && wt.converted_from.count(150),
                      "battle log: conversion paired to the converter named in the log");
            }
            // ---- 动作流（B-040）：过滤（卡牌代码 / 对方开发选项 / 对方隐藏牌的卡名不带出）与对局记录（action 事件、攻击去重、序号缺口）----
            {
                auto kv = [](const char* n, const char* t, int32_t val = -1) { return ActionKV{n, val, t}; };
                auto act = [](int32_t idx, int32_t id, const char* type, int32_t pid, std::vector<ActionKV> d,
                              std::vector<MatchSubAction> subs = {}) { return MatchAction{idx, id, type, pid, std::move(d), std::move(subs)}; };
                Snapshot q; q.local_side = 0; q.match_key = 0x40; q.turn = 1; q.local_turn = 1;
                q.deck_ids_left = deck_of(1, 6); q.deck_ids_right = deck_of(100, 6);
                q.zones[0][LOC_HQ] = {{98, "card_location_berlin", 0, true}};
                q.zones[1][LOC_HQ] = {{198, "card_location_moscow", 0, true}};
                q.zones[0][LOC_HAND] = {{5, "card_event_blitzkrieg", 0, true}};
                q.zones[1][LOC_HAND] = {{151, "card_event_pams", 0, false}};
                q.actions_supported = true;
                q.actions = {
                    act(0, -1, "XStartOfGame", 7, {kv("playerID", "", 7)}),
                    act(1, -1, "XActionStartOfTurn", 7, {kv("side", "left"), kv("23", "20")},
                        {{"ZActionDrawCardFromDeck", {kv("side", "left"), kv("cardID", "", 5), kv("cardType", "card_event_blitzkrieg")}},
                         {"ZActionCreateNonVisualCard", {kv("cardID", "", 151), kv("card_type", "card_event_pams"), kv("side", "right")}},
                         {"ZActionPersistCustomFields", {kv("cardID", "", 151), kv("customName1", "card_event_pams"), kv("customJson", "{\"x\":1}")}}}),
                    act(2, -1, "XActionEndOfTurn", 7, {kv("side", "left"), kv("reason", "endTurnButton")}),
                    act(3, 3, "XActionStartOfTurn", 9, {kv("side", "right")}),
                    act(4, 4, "CS", 9, {kv("0", "160"), kv("1", "2"), kv("2", "1V")}),
                    act(5, 5, "PC", 9, {kv("0", "151"), kv("1", "0"), kv("2", "0"), kv("3", "0"), kv("4", "wc"), kv("23", "20")}),
                };
                TrackerView w = make_tracker_view(q, TOP_FRONT);
                bool no_code = true, no_choice = true;
                for (const auto& a : w.actions)
                    for (const auto& [k2, x] : a.args) {
                        if (x == "1V" || x == "wc" || x == "20") no_code = false;
                        if (a.side == 1 && k2 == "choice") no_choice = false;
                    }
                check(w.actions.size() == 6 && w.s.actions.empty(), "actions: filtered copy in view, raw actions dropped from view snapshot");
                check(no_code, "actions: two-letter card codes and timer keys are not passed through");
                check(no_choice, "actions: opponent's develop choice index is not passed through");
                check(w.actions[4].type == "XActionCardToDrawSelected" && w.actions[5].type == "XActionPlayCardFromHand",
                      "actions: compact opponent action types expanded");
                check(w.actions[1].side == 0 && w.actions[5].side == 1 && w.actions[0].turn == 0 && w.actions[1].turn == 1
                      && w.actions[3].turn == 2 && w.actions[5].turn == 2, "actions: side by player id, turn by start-of-turn count");
                const auto& subs = w.actions[1].subs;
                auto text_of = [&](size_t j, const char* key) {
                    for (const auto& x : subs[j].values) if (x.name == key) return x.text;
                    return std::string("?");
                };
                check(subs.size() == 3 && text_of(0, "cardType") == "card_event_blitzkrieg", "actions: own drawn card keeps its name");
                check(text_of(1, "card_type").empty() && text_of(2, "customName1").empty() && text_of(2, "customJson").empty(),
                      "actions: opponent hidden card's name / custom fields cleared in sub-actions");
                // 对局记录：action 事件；攻击由动作流记下，逐帧比对随后检测到同一次攻击时不重复
                MatchTracker at; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
                auto step = [&] { TrackerView x = make_tracker_view(q, TOP_FRONT); at.update(x); rec.update(x, at); return x; };
                step(); step();
                q.turn = 2; q.local_turn = 0;
                ZoneCard ou{150, "card_unit_panther_a_zimm", 0, true}; ou.attack_count = 0;
                ZoneCard mu{10, "card_unit_panther_a_zimm", 1, true}; mu.attack_count = 0;
                q.zones[1][LOC_FRONT] = {ou}; q.zones[0][LOC_FRONT] = {mu};
                step(); step();
                q.actions.push_back(act(6, 6, "AC", 9, {kv("0", "150"), kv("1", "10"), kv("2", "xx"), kv("3", "yy")}));
                step();
                q.zones[1][LOC_FRONT][0].attack_count = 1; q.zones[1][LOC_FRONT][0].target = 98;   // 逐帧比对：同一次攻击（CurrentTarget 不可靠）
                step(); step();
                q.actions.push_back(act(8, 7, "XActionEndOfTurn", 9, {kv("side", "right")}));     // 序号对不上：中间缺了一条
                for (int k = 0; k < 6; ++k) step();
                int attacks = 0; bool by_action = false, gap = false, leak = false, pre_seen = false, play = false;
                for (const auto& l : lines) {
                    if (l.find("\"type\":\"attack\"") != std::string::npos) {
                        ++attacks;
                        by_action = l.find("\"by\":\"action\"") != std::string::npos && l.find("\"target_id\":10,") != std::string::npos;
                    }
                    if (l.find("\"kind\":\"action_index\",\"idx\":8,\"action_id\":7") != std::string::npos) gap = true;
                    if (l.find("1V") != std::string::npos || l.find("card_event_pams") != std::string::npos || l.find("\"wc\"") != std::string::npos) leak = true;
                    if (l.find("\"type\":\"action\"") != std::string::npos && l.find("\"idx\":1,") != std::string::npos
                        && l.find("\"pre_attach\":true") != std::string::npos) pre_seen = true;
                    if (l.find("\"act\":\"play\",\"side\":\"opp\",\"id\":151") != std::string::npos) play = true;
                }
                check(attacks == 1 && by_action, "actions: attack recorded once, from the action stream with the server's target");
                check(gap, "actions: gap event when a received action's id skips");
                check(!leak, "actions: recorder output has no card codes / opponent hidden card names");
                check(pre_seen && play, "actions: actions before recording marked pre_attach; opponent play recorded");
            }
            // ---- 调度汇总（mulligan 事件）：开局手牌 / 退回 / 换上 / 留下；先手第 1 回合的抽牌（动作流）不算换上的；调度后才接入 = 未知 ----
            {
                auto kv = [](const char* n, const char* t, int32_t val = -1) { return ActionKV{n, val, t}; };
                MatchTracker mt; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
                Snapshot q; q.local_side = 0; q.match_key = 0x41; q.turn = 1; q.pregame_state = 2; q.starting_side = 1;
                q.zones[0][LOC_HQ] = {{98, "card_location_berlin", 0, true}};
                q.zones[1][LOC_HQ] = {{198, "card_location_moscow", 0, true}};
                q.deck_ids_left = {{21, "card_a", 0, false}, {22, "card_b", 1, false}, {23, "card_c", 2, false},
                                   {30, "card_d", 3, false}, {31, "card_e", 4, false}};
                q.deck_ids_right = deck_of(100, 6);
                auto step = [&] { TrackerView x = make_tracker_view(q, TOP_FRONT); mt.update(x); rec.update(x, mt); return x; };
                auto to_hand = [&](int32_t id) {
                    for (auto it = q.deck_ids_left.begin(); it != q.deck_ids_left.end(); ++it)
                        if (it->id == id) { q.zones[0][LOC_HAND].push_back({id, it->name, 0, true}); q.deck_ids_left.erase(it); return; }
                };
                step();                                                   // 开场：还没发牌
                to_hand(21); to_hand(22); step();                         // 发牌动画：陆续到手
                q.pregame_state = 3; to_hand(23); step(); step();         // 调度界面
                q.deck_ids_left.push_back({22, "card_b", 9, false});      // 退回 22
                q.zones[0][LOC_HAND].erase(q.zones[0][LOC_HAND].begin() + 1);
                step(); step();
                q.pregame_state = 4; q.local_turn = 1;                    // 进入对战：第 1 回合抽牌（动作流）先于换上的牌到达
                q.actions_supported = true;
                q.actions = {MatchAction{0, -1, "XStartOfGame", 7, {kv("playerID", "", 7)}, {}},
                             MatchAction{1, -1, "XActionStartOfTurn", 7, {kv("side", "left")},
                                         {{"ZActionDrawCardFromDeck", {kv("side", "left"), kv("cardID", "", 31), kv("cardType", "card_e")}}}}};
                to_hand(31); step();
                to_hand(30); step();                                      // 换上的牌
                for (int k = 0; k < 6; ++k) step();
                std::string mull;
                bool draw31 = false, mdraw30 = false; int n_mull = 0;
                for (const auto& l : lines) {
                    if (l.find("\"type\":\"mulligan\"") != std::string::npos) { mull += l; ++n_mull; }
                    if (l.find("\"action\":\"draw\",\"id\":31,") != std::string::npos) draw31 = true;
                    if (l.find("\"action\":\"mulligan_draw\",\"id\":30,") != std::string::npos) mdraw30 = true;
                }
                check(draw31 && mdraw30, "mulligan: turn-start draw from the action stream is not labeled a mulligan draw");
                check(mull.find("\"known\":true,\"opening\":[{\"id\":21,") != std::string::npos
                      && mull.find("{\"id\":22,") != std::string::npos && mull.find("\"returned\":[{\"id\":22,") != std::string::npos
                      && mull.find("\"drawn\":[{\"id\":30,") != std::string::npos
                      && mull.find("\"kept\":[{\"id\":21,\"card\":\"card_a\",\"zh\":null},{\"id\":23,") != std::string::npos
                      && mull.find("\"id\":31,") == std::string::npos && mull.find("incomplete") == std::string::npos && n_mull == 1,
                      "mulligan: summary with opening / returned / drawn / kept, emitted once");
                // 调度结束后才接入
                MatchTracker mt2; MatchRecorder rec2; std::vector<std::string> lines2; rec2.capture = &lines2;
                q.match_key = 0x42; q.turn = 3;
                TrackerView x2 = make_tracker_view(q, TOP_FRONT); mt2.update(x2); rec2.update(x2, mt2);
                bool late = false;
                for (const auto& l : lines2) if (l.find("\"type\":\"mulligan\"") != std::string::npos && l.find("\"known\":false,\"reason\":\"late_attach\"") != std::string::npos) late = true;
                check(late, "mulligan: attached after mulligan -> known false");
            }
            // ---- 对局记录页：整理一局记录（胜负 / 时长 / 双方卡组 / 按回合的事件；对方的牌不拿之后公开的卡名回填）----
            {
                const std::string rec =
                    "{\"type\":\"header\",\"schema\":2,\"start\":\"2026-11-16T10:04:00\",\"local_side\":\"left\",\"joined_turn\":1,\"first\":\"me\","
                    "\"me_faction\":{\"main\":\"germany\",\"ally\":\"france\"},\"opp_faction\":{\"main\":\"soviet\",\"ally\":null},"
                    "\"me\":{\"hand\":[{\"id\":5,\"card\":\"card_event_blitzkrieg\"}],\"hq\":[{\"id\":1,\"card\":\"card_location_berlin\"}],"
                    "\"frontline\":[],\"discard\":[],\"deck\":[{\"card\":\"card_event_barrage\",\"count\":2}]},"
                    "\"opp\":{\"hand_count\":4,\"deck_count\":35,\"hq\":[{\"id\":101,\"card\":\"card_location_moscow\"}],\"frontline\":[],\"discard\":[]}}\n"
                    "{\"type\":\"turn\",\"t\":1,\"turn\":1,\"active\":\"me\"}\n"
                    "{\"type\":\"action\",\"t\":2,\"turn\":1,\"idx\":2,\"act\":\"play\",\"side\":\"me\",\"id\":5}\n"
                    "{\"type\":\"action\",\"t\":3,\"turn\":1,\"idx\":2,\"act\":\"play\",\"side\":\"me\",\"id\":5,\"revised\":true}\n"
                    "{\"type\":\"mulligan\",\"t\":3,\"turn\":1,\"known\":true,\"opening\":[{\"id\":5,\"card\":\"card_event_blitzkrieg\"},{\"id\":6,\"card\":\"card_event_barrage\"}],"
                    "\"returned\":[{\"id\":6,\"card\":\"card_event_barrage\"}],\"drawn\":[{\"id\":7,\"card\":\"card_event_barrage\"}],\"kept\":[]}\n"
                    "{\"type\":\"turn\",\"t\":10,\"turn\":2,\"active\":\"opp\"}\n"
                    "{\"type\":\"action\",\"t\":11,\"turn\":2,\"idx\":5,\"act\":\"play\",\"side\":\"opp\",\"id\":160}\n"
                    "{\"type\":\"action\",\"t\":12,\"turn\":2,\"idx\":6,\"act\":\"play\",\"side\":\"opp\",\"id\":150,\"card\":\"card_unit_panther_a_zimm\","
                    "\"target_id\":1,\"target_card\":\"card_location_berlin\"}\n"
                    "{\"type\":\"move\",\"t\":13,\"turn\":2,\"side\":\"opp\",\"action\":\"destroyed\",\"id\":160,\"card\":\"card_unit_king_tiger_ii\"}\n"
                    "{\"type\":\"hq_damage\",\"t\":14,\"turn\":2,\"side\":\"opp\",\"amount\":3,\"hq_left_est\":17}\n"
                    "{\"type\":\"action\",\"t\":15,\"turn\":2,\"idx\":9,\"act\":\"end_match\",\"side\":\"opp\",\"reason\":\"surrender\",\"winner_side\":\"left\"}\n"
                    "not json\n"
                    "{\"type\":\"footer\",\"t\":100.5,\"reason\":\"finished\",\"last_turn\":2,\"result\":\"win\",\"end\":\"other\"}\n";
                HistMatch hm = hist_parse(rec);
                check(hm.schema == 2 && hm.result == "win" && hm.turns == 2 && (int)hm.dur == 100 && hm.end_note == L"对方投降",
                      "history: result / turns / duration / surrender note");
                check(hm.my_total == 3 && hm.my_hq == "card_location_berlin" && hm.opp_hq == "card_location_moscow"
                      && hm.opp_total == 2, "history: both decks (mine from header, opponent's revealed cards)");
                int plays_me = 0; bool early_unknown = false, hq_target = false;
                for (const auto& e : hm.events) {
                    if (e.side == 0 && e.kind == HE_PLAY) { ++plays_me; if (e.card != "card_event_blitzkrieg") plays_me += 100; }
                    if (e.side == 1 && e.kind == HE_PLAY && e.card.empty() && e.line.find(L"未知卡牌") != std::wstring::npos) early_unknown = true;
                    if (e.side == 1 && e.line.find(L"我方总部") != std::wstring::npos) hq_target = true;
                }
                check(plays_me == 1, "history: revised action listed once; my card named by id");
                check(early_unknown, "history: opponent's hidden play not back-filled with a name revealed later");
                check(hq_target, "history: HQ target shown as my / opponent's HQ");
                check(hm.events.size() > 4 && hm.events[0].kind == HE_MULL && hm.events[3].kind == HE_MULL && hm.events[4].kind != HE_MULL
                      && hm.events[0].turn == 0 && hm.events[0].line.rfind(L"换前起手：", 0) == 0
                      && hm.events[1].line.rfind(L"换出卡牌：", 0) == 0 && hm.events[2].line.rfind(L"换回卡牌：", 0) == 0
                      && hm.events[3].line.rfind(L"换后起手：", 0) == 0 && hm.events[0].cards.size() == 2 && hm.events[1].cards.size() == 1
                      && hm.events.back().kind == HE_END,
                      "history: mulligan as four rows (before / out / in / after) first, match end last");
                {
                    HistMatch g = hist_parse(rec + "{\"type\":\"gap\",\"t\":120,\"turn\":3,\"kind\":\"restart\",\"seconds\":75.5}\n");
                    bool restart = false;
                    for (const auto& e : g.events) if (e.line.find(L"记牌器中断了约 1 分 16 秒") != std::wstring::npos) restart = true;
                    check(restart, "history: tracker restart gap shown");
                }
                HistMatch broken = hist_parse("{\"type\":\"header\",\"schema\":1,\"start\":\"2026-11-15T13:36:46\"}\n{\"type\":\"turn\",\"t\":42,\"turn\":3}\n");
                check(broken.schema == 1 && !broken.has_footer && broken.result.empty() && (int)broken.dur == 42
                      && broken.end_note == L"未完成（记录中断）", "history: record without footer still opens");
                check(hist_round(0) == 0 && hist_round(1) == 1 && hist_round(2) == 1 && hist_round(3) == 2 && hist_round(14) == 7,
                      "history: a round = both players' turns (game turns 1, 2 -> round 1)");
                std::string rec2 = rec;
                rec2.insert(rec2.find("{\"type\":\"footer\""),
                            "{\"type\":\"opp_deck\",\"t\":99,\"turn\":2,\"cards\":[{\"card\":\"card_unit_king_tiger_ii\",\"count\":2},"
                            "{\"card\":\"card_unit_panther_a_zimm\",\"count\":3},{\"card\":\"card_event_barrage\",\"count\":35}],\"total\":40}\n");
                HistMatch full = hist_parse(rec2);
                check(full.opp_full && !hm.opp_full && full.opp_total == 40 && full.opp_deck.size() == 3,
                      "history: opp_deck event gives the opponent's full deck (else only revealed cards)");
            }
            // ---- 卡组代码：%%主国盟国|1 张;2 张;3 张;4 张（2 字符 import_id 拼接，澳新写 a，不含总部）----
            {
                check(import_id_of("card_unit_13e_dragons") && std::string(import_id_of("card_unit_13e_dragons")) == "rV"
                      && import_id_of("card_location_moscow") == nullptr, "deck code: import id lookup (HQ has none)");
                std::vector<HistCard> dc_cards = {{"card_unit_13e_dragons", 1}, {"card_unit_554th_rifles", 2}, {"card_event_7075_aluminium", 4}};
                int miss = -1;
                check(deck_code("soviet", "usa", dc_cards, &miss) == "%%45|rV;8N;;CN" && miss == 0, "deck code: groups by copy count, nation digits");
                check(deck_code("britain", "anzac", dc_cards, &miss) == "%%2a|rV;8N;;CN", "deck code: ANZAC written as a");
                dc_cards.push_back({"card_unit_no_such_card", 1});
                check(deck_code("soviet", "usa", dc_cards, &miss) == "%%45|rV;8N;;CN" && miss == 1, "deck code: card without a code counted as missing");
                check(deck_code("soviet", "", dc_cards, &miss).empty(), "deck code: needs both nations");
            }
            // ---- 记牌器重启后接着记同一局：崩溃（没有 footer）/ 正常关闭（app_exit footer）都接着写原文件；
            //      游戏复用对局对象地址：同地址但记录已结束 / 离开过 / 回合更大的，是新的一局 ----
            {
                wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
                const std::wstring rd = std::wstring(tmp) + L"kardstip_resume_test";
                CreateDirectoryW(rd.c_str(), nullptr);
                auto clear_dir = [&] {
                    WIN32_FIND_DATAW fd;
                    HANDLE h = FindFirstFileW((rd + L"\\*.jsonl").c_str(), &fd);
                    if (h == INVALID_HANDLE_VALUE) return;
                    do DeleteFileW((rd + L"\\" + fd.cFileName).c_str()); while (FindNextFileW(h, &fd));
                    FindClose(h);
                };
                auto files = [&] {
                    std::vector<std::wstring> o;
                    WIN32_FIND_DATAW fd;
                    HANDLE h = FindFirstFileW((rd + L"\\*.jsonl").c_str(), &fd);
                    if (h == INVALID_HANDLE_VALUE) return o;
                    do o.push_back(fd.cFileName); while (FindNextFileW(h, &fd));
                    FindClose(h);
                    return o;
                };
                clear_dir();
                Snapshot q; q.local_side = 0; q.match_key = 0xABC0; q.pid = 777; q.turn = 3; q.local_turn = 1; q.starting_side = 1;
                q.pregame_state = 4; q.winner_side = 0;
                for (int k = 0; k < 10; ++k) { q.deck_ids_left.push_back({1 + k, "card_unit_mine", k, false}); q.deck_ids_right.push_back({100 + k, "", k, false}); }
                q.zones[0][LOC_HQ] = {{98, "card_location_london", 0, true}};
                q.zones[1][LOC_HQ] = {{41, "card_location_berlin", 0, true}};
                auto run = [&](MatchRecorder& rec) { MatchTracker t; TrackerView rv = make_tracker_view(q, TOP_FRONT); t.update(rv); rec.update(rv, t); };
                { MatchRecorder r1; r1.dir = rd; run(r1); q.turn = 4; q.local_turn = 0; run(r1); }        // 记牌器崩溃：没有 footer
                q.turn = 5; q.local_turn = 1;
                { MatchRecorder r2; r2.dir = rd; run(r2); run(r2); r2.finish("app_exit", nullptr); }      // 重开接着记，然后正常关闭
                { MatchRecorder r3; r3.dir = rd; run(r3); q.finished = true; q.winner_side = 1; run(r3); }   // 再重开，对局结束
                q.finished = false; q.winner_side = 0; q.turn = 2;
                { MatchRecorder r4; r4.dir = rd; run(r4); r4.finish("left_match", nullptr); }           // 同地址的新一局（上一局已结束）：新文件
                { MatchRecorder r6; r6.dir = rd; run(r6); }                                              // 再同地址一局（上一局是离开的）：新文件
                q.turn = 5;
                Snapshot q2 = q; q2.match_key = 0xDEF0;                                                    // 另一局：新文件
                std::swap(q, q2);
                { MatchRecorder r5; r5.dir = rd; run(r5); }
                std::swap(q, q2);
                const auto fs = files();
                std::string body;
                std::wstring first_file;
                for (const auto& f : fs) {
                    std::string b2;
                    read_file(rd + L"\\" + f, b2);
                    if (b2.find("\"match_key\":\"abc0\"") != std::string::npos && b2.find("\"reason\":\"finished\"") != std::string::npos) { body = b2; first_file = f; }
                }
                auto count = [&](const std::string& t) { size_t n = 0, at = 0; while ((at = body.find(t, at)) != std::string::npos) { ++n; ++at; } return n; };
                check(fs.size() == 4 && !body.empty(), "resume: one file per match (restarts reuse it; reused address after finished / left match gets its own)");
                check(count("\"type\":\"header\"") == 1 && count("\"kind\":\"restart\"") == 2 && count("\"type\":\"mulligan\"") == 1
                      && count("\"type\":\"footer\"") == 1 && count("\"reason\":\"finished\"") == 1 && count("\"reason\":\"app_exit\"") == 0,
                      "resume: single header, restart gaps, app_exit footer dropped, finished footer kept");
                check(count("\"turn\":4,\"active\"") == 1 && count("\"turn\":5,\"active\"") == 1,
                      "resume: turn reached while the tracker was closed is still logged");
                HistMatch hr = hist_parse(body);
                check(hr.has_footer && hr.result == "win" && hr.joined == 3, "resume: history reads the joined record as one match");
                clear_dir();
                // ---- 重新同步（B-052）：游戏重连后换了对局对象、快速回放重建局面，接着写原文件；回放期间的牌区变化不记 ----
                auto kv = [](const char* n, const char* t, int32_t val = -1) { return ActionKV{n, val, t}; };
                auto acts = [&](int n) {                                 // 开局 + 双方交替的回合开始 / 结束
                    std::vector<MatchAction> o{MatchAction{0, 0, "XStartOfGame", 7, {kv("playerID", "", 7)}, {}}};
                    for (int i = 1; i < n; ++i) {
                        const int t = (i + 1) / 2;
                        o.push_back(MatchAction{i, i, i % 2 ? "XActionStartOfTurn" : "XActionEndOfTurn", t % 2 ? 7 : 9,
                                                {kv("side", t % 2 ? "left" : "right")}, {}});
                    }
                    return o;
                };
                Snapshot y; y.local_side = 0; y.match_key = 0xA1; y.pid = 555; y.turn = 6; y.pregame_state = 4; y.starting_side = 1;
                y.actions_supported = true; y.actions = acts(13);
                for (int k = 0; k < 10; ++k) { y.deck_ids_left.push_back({50 + k, "card_unit_mine", k, false}); y.deck_ids_right.push_back({150 + k, "", k, false}); }
                y.zones[0][LOC_HQ] = {{98, "card_location_london", 0, true}};
                y.zones[1][LOC_HQ] = {{41, "card_location_berlin", 0, true}};
                MatchTracker yt; MatchRecorder ry; ry.dir = rd;
                auto ystep = [&] { TrackerView rv = make_tracker_view(y, TOP_FRONT); yt.update(rv); ry.update(rv, yt); };
                ystep(); ystep();
                Snapshot gone = y; gone.local_side = -1; { TrackerView rv = make_tracker_view(gone, TOP_FRONT); yt.update(rv); ry.update(rv, yt); }
                y.match_key = 0xB2; y.turn = 3; y.actions = acts(11);     // 新的对局对象：回放从小回合数起
                ystep();
                y.turn = 4; y.actions = acts(12);
                y.deck_ids_left.erase(y.deck_ids_left.begin()); y.zones[0][LOC_GRAVE] = {{50, "card_unit_mine", 0, true}};   // 回放重建出来的牌区变化
                ystep();
                y.turn = 6; y.actions = acts(13); ystep();
                y.turn = 7; y.actions = acts(15); ystep();                 // 断开期间真正发生的两条新动作（13、14）
                for (int k = 0; k < 6; ++k) ystep();                       // 回放结束、读数稳定
                y.deck_ids_left.erase(y.deck_ids_left.begin()); y.zones[0][LOC_HAND] = {{51, "card_unit_mine", 0, false}};   // 之后真实的抽牌
                ystep(); ystep();
                const auto yf = files();
                std::string yb; if (!yf.empty()) read_file(rd + L"\\" + yf[0], yb);
                auto ycount = [&](const std::string& t) { size_t n = 0, at = 0; while ((at = yb.find(t, at)) != std::string::npos) { ++n; ++at; } return n; };
                check(yf.size() == 1 && ycount("\"type\":\"header\"") == 1 && ycount("\"kind\":\"resync\"") == 1 && ycount("\"type\":\"footer\"") == 0,
                      "resync: same match continues in the same file (left_match footer dropped, resync gap)");
                check(ycount("\"type\":\"action\"") == 15 && ycount("\"idx\":13,") == 1 && ycount("\"idx\":14,") == 1,
                      "resync: actions not duplicated, new ones from the disconnect still logged");
                check(ycount("\"id\":50,") == 0 && ycount("\"action\":\"draw\",\"id\":51,") == 1,
                      "resync: board changes while the game replays are not logged, later ones are");
                check(ycount("\"type\":\"turn\",\"t\":") == 1 && yb.find("\"turn\":7,\"active\"") != std::string::npos,
                      "resync: one turn event for the turn reached after the replay");
                { TrackerView rv = make_tracker_view(gone, TOP_FRONT); yt.update(rv); ry.update(rv, yt); }   // 离开
                y.match_key = 0xC3; y.turn = 1; y.actions = acts(3); ystep();   // 马上开新的一局：动作太少，不认作重连
                check(files().size() == 2, "resync: a new match right after leaving gets its own file");
                clear_dir();
                RemoveDirectoryW(rd.c_str());
            }
            // ---- 对方完整卡组：只在对局结束（MatchFinished）后进入视图；被转换掉、之后读不到的原卡也算 ----
            {
                DeckWatch w;
                Snapshot q; q.local_side = 0; q.match_key = 0x77; q.turn = 3;
                for (int k = 0; k < 12; ++k) q.deck_ids_left.push_back({1 + k, "card_unit_mine", k, false});
                for (int k = 0; k < 12; ++k) q.deck_ids_right.push_back({100 + k, k < 6 ? "card_unit_theirs" : "card_event_blast", k, false});
                q.zones[1][LOC_HQ] = {{140, "card_location_berlin", 0, true}};
                q.zones[1][LOC_HAND] = {{120, "card_unit_converted_away", 0, false}, {3001, "card_unit_generated", 1, false}};
                w.observe(q);
                TrackerView a = make_tracker_view(q, w.top, &w);
                q.zones[1][LOC_HAND] = {{3002, "card_unit_converted_into", 0, false}};   // 120 被转换：原卡从对局里消失
                w.observe(q);
                q.finished = true;
                w.observe(q);
                TrackerView b = make_tracker_view(q, w.top, &w);
                std::map<std::string, int> got(b.opp_decklist.begin(), b.opp_decklist.end());
                check(a.opp_decklist.empty() && got.size() == 3 && got["card_unit_theirs"] == 6 && got["card_event_blast"] == 6
                      && got["card_unit_converted_away"] == 1 && !got.count("card_location_berlin") && !got.count("card_unit_generated"),
                      "view: opponent's full deck only after MatchFinished (converted-away original kept; HQ / generated excluded)");
            }
            // ---- 中途接入：按整局战斗日志回放接入前的弃牌 / 改费（选中、整片手牌和卡组）/ 转换 ----
            {
                MatchTracker mt;
                const CardDetail* kt = detail_of("card_unit_king_tiger_ii");
                Snapshot q; q.local_side = 0; q.match_key = 0x14; q.turn = 7; q.local_turn = 1;
                const CardDetail* pz = detail_of("card_unit_panther_a_zimm");
                q.deck_ids_left = {{20, "card_unit_panther_a_zimm", 0, false}, {21, "card_event_blitzkrieg", 1, false},
                                   {6002, "card_unit_panther_a_zimm", 2, false}};    // 6002：牌库里比标准弹药晚生成的
                q.deck_ids_right = deck_of(100, 6);
                q.zones[0][LOC_HQ] = {{98, "card_location_berlin", 0, true}};
                q.zones[1][LOC_HQ] = {{99, "card_location_london", 0, true}};
                q.zones[0][LOC_HAND] = {{12, "card_unit_king_tiger_ii", 0, true}, {13, "card_unit_king_tiger_ii", 1, true},
                                        {6001, "card_unit_panther_a_zimm", 2, true},    // 6001：局内生成，在标准弹药之后
                                        {4001, "card_unit_panther_a_zimm", 3, true}};   // 4001：比标准弹药（5002）早生成
                q.zones[0][LOC_GRAVE] = {{62, "card_unit_panther_a_zimm", 0, true}, {63, "card_unit_panther_a_zimm", 1, true},
                                         {32, "card_event_observer_corps", 2, true}, {31, "card_event_happy_time", 3, true},
                                         {5002, "card_event_standard_ammo", 4, true}};  // 接入前打出（苏联军事研发开发得到）：手牌和卡组中的友方单位 -1
                q.zones[1][LOC_HAND] = {{5003, "card_event_plan", 0, false}};
                q.battle_log_supported = true;
                q.battle_log = {{1, "discard", 77, 1, -1, {62}},                    // 接入前：62 从手牌弃掉（63 是阵亡）
                                {2, "choosecard", 32, 1, -1, {12}},                 // 观察团选中 12
                                {3, "choosecard", 32, 1, -1, {13}},                 // 13 也被选过，但之后上过场（又回到手牌）：已重置
                                {4, "attack", 13, 1, -1, {99}},
                                {6, "drawcard", 40, 1, -1, {12}},                   // 效果抽牌也记 drawcard：不算重置
                                {5, "multipletargets", 31, 1, -1, {150, 5003}}};    // 快乐时光把对方的 150 转换成 5003
                TrackerView w;
                for (int rep = 0; rep < 2; ++rep) { w = make_tracker_view(q, TOP_FRONT); mt.update(w); }
                GraveInfo G = grave_info(w, mt, w.mine);
                int disc = 0, dead = 0;
                for (const auto& r : G.rows)
                    if (r.name == "card_unit_panther_a_zimm") (r.cat == GC_DISCARD ? disc : r.cat == GC_DEAD ? dead : disc) += r.count;
                check(disc == 1 && dead == 1, "mid-match attach: unit discarded before attach (battle log) listed as discarded, others as dead");
                check(kt && mt.my_cost_fix(12) == kt->cost - 3 && mt.my_cost_fix(13) < 0,
                      "mid-match attach: standard ammo + chosen-card change before attach replayed; card back from the board is not");
                bool ammo_note = false;
                for (const auto& n : mt.cost_notes) if (n.src == "card_event_standard_ammo" && n.turn < 0) ammo_note = true;
                check(pz && mt.my_cost_fix(20) == pz->cost - 1 && mt.my_cost_fix(21) < 0 && mt.my_cost_fix(6001) < 0
                      && mt.my_cost_fix(6002) < 0 && ammo_note,
                      "mid-match attach: standard ammo exact for starting-deck cards in hand / deck; later generated card in deck only noted");
                check(pz && mt.my_cost_fix(4001) == pz->cost - 1,
                      "mid-match attach: generated card older than the (generated) standard ammo is exact");
                bool ammo_aura = false, obs_aura = false;
                for (const auto& a : G.auras) {
                    if (a.name == "card_event_standard_ammo" && !a.cost.empty()) ammo_aura = true;
                    if (a.name == "card_event_observer_corps") obs_aura = true;
                }
                check(ammo_aura && !obs_aura, "grave active effects: global cost change listed (standard ammo), single-target one not");
                auto cv = mt.conv.find(5003);
                check(cv != mt.conv.end() && cv->second.src == "card_event_happy_time" && cv->second.from == 150
                      && mt.converted_from.count(150), "mid-match attach: conversion before attach paired from the battle log");
            }
            // ---- 对方手牌受到的改费：手牌条“手牌中有 X 张牌受到 A 影响”；离开手牌去掉；有筛选条件 / 随机的只给上限 ----
            {
                MatchTracker ht;
                Snapshot q; q.local_side = 0; q.match_key = 0x15; q.turn = 4; q.local_turn = 1;
                q.deck_ids_left = deck_of(1, 6); q.deck_ids_right = deck_of(100, 6);
                q.zones[0][LOC_HQ] = {{98, "card_location_berlin", 0, true}};
                q.zones[1][LOC_HQ] = {{99, "card_location_london", 0, true}};
                q.zones[1][LOC_HAND] = {{200, "card_event_blitzkrieg", 0, false}, {201, "card_event_blitzkrieg", 1, false},
                                        {202, "card_unit_panther_a_zimm", 2, false}, {203, "card_unit_panther_a_zimm", 3, false}};
                q.battle_log_supported = true;
                auto hstep = [&] { TrackerView w = make_tracker_view(q, TOP_FRONT); ht.update(w); return w; };
                hstep(); hstep();
                check(opp_hand_cost_notes(ht).empty(), "opp hand cost: nothing yet");
                q.zones[0][LOC_GRAVE] = {{30, "card_event_active_sonar", 0, true}};          // 我方主动声呐：对手手牌 +3
                hstep();
                auto has = [&](const std::wstring& t) {
                    for (const auto& n : opp_hand_cost_notes(ht)) if (n.find(t) != std::wstring::npos) return true;
                    return false;
                };
                const std::wstring sonar = card_label("card_event_active_sonar", 0);
                check(has(L"手牌中有 4 张牌受到 " + sonar + L" 影响"), "opp hand cost: my active sonar -> all 4 cards in opp hand");
                q.zones[1][LOC_HAND].pop_back();                                            // 对方打出 203、又抽到 204
                q.zones[1][LOC_FRONT] = {{203, "card_unit_panther_a_zimm", 0, true}};
                q.zones[1][LOC_HAND].push_back({204, "card_event_blitzkrieg", 3, false});
                hstep();
                check(has(L"手牌中有 3 张牌受到 " + sonar), "opp hand cost: played card leaves, newly drawn card is not counted");
                q.zones[1][LOC_GRAVE] = {{120, "card_event_aerial_reconaissance", 0, true}}; // 对方空中侦察：只改指令 → 上限
                q.zones[1][LOC_HAND].erase(q.zones[1][LOC_HAND].begin());
                hstep();
                check(has(L"手牌中有最多 3 张牌受到 " + card_label("card_event_aerial_reconaissance", 0)),
                      "opp hand cost: filtered effect on hidden cards -> upper bound");
                q.zones[1][LOC_GRAVE].push_back({121, "card_event_storm2_thunderstorm2", 1, true});   // 对方雷暴：随机 1 张
                hstep();
                bool leak = false;
                for (const auto& n : opp_hand_cost_notes(ht))
                    if (n.find(card_label("card_event_blitzkrieg", 0)) != std::wstring::npos
                        || n.find(card_label("card_unit_panther_a_zimm", 0)) != std::wstring::npos) leak = true;
                check(has(L"手牌中可能有 1 张牌受到 " + card_label("card_event_storm2_thunderstorm2", 0)) && !leak,
                      "opp hand cost: random target noted without naming hidden cards");
                check(ht.cost_notes.empty(), "opp hand cost: thunderstorm's +1 on my hand is not a deck-window note (game shows my hand costs)");
                auto sonar_aura = [&]() -> const AuraRow* {
                    static GraveInfo G; G = grave_info(make_tracker_view(q, TOP_FRONT), ht, 0);
                    for (const auto& a : G.auras) if (a.name == "card_event_active_sonar") return &a;
                    return nullptr;
                };
                const AuraRow* sa = sonar_aura();
                check(sa && sa->left == 2, "grave active effects: sonar listed with the 2 opp hand cards still affected");
                for (const auto& c : q.zones[1][LOC_HAND]) q.zones[1][LOC_GRAVE].push_back({c.id, c.name, 9, true});   // 对方打完手牌
                q.zones[1][LOC_HAND].clear();
                hstep();
                check(opp_hand_cost_notes(ht).empty() && !sonar_aura(),
                      "opp hand cost: all affected cards played -> hand note and grave active effect both cleared");
            }
            // ---- 反制提示：我方回合、对方国家卡池里剩余指挥点够触发的反制；卡组减费扩大范围；对方手牌真名不影响结果 ----
            {
                auto run = [&](const char* hidden0, bool quiet) {   // quiet：只取结果，不重复检查
                    MatchTracker ct;
                    Snapshot q; q.local_side = 0; q.match_key = 0x16; q.turn = 4; q.local_turn = 0;
                    q.main_faction[0] = 1; q.main_faction[1] = 2;                      // 对方主国英国，盟国未公开
                    q.deck_ids_left = deck_of(1, 6); q.deck_ids_right = deck_of(100, 6);
                    q.zones[0][LOC_HQ] = {{98, "card_location_berlin", 0, true}};
                    q.zones[1][LOC_HQ] = {{99, "card_location_london", 0, true}};
                    q.zones[1][LOC_HAND] = {{200, hidden0, 0, false}, {201, "card_event_blitzkrieg", 1, false}};
                    q.ui_kredits_enemy = 0;
                    auto cstep = [&] { TrackerView w = make_tracker_view(q, TOP_FRONT); ct.update(w); return counter_info(w, ct); };
                    cstep();
                    CounterInfo c = cstep();
                    std::vector<std::string> trace;
                    auto names = [](const CounterInfo& x) {
                        std::string o;
                        for (const auto& op : x.opts) o += op.name + ":" + std::to_string(op.cost) + ";";
                        return o + "|" + std::to_string(x.over) + "|" + std::to_string(x.hand_n);
                    };
                    trace.push_back(names(c));
                    if (!quiet) check(!c.relevant, "counter hint: opponent's turn -> not shown");
                    q.local_turn = 1;
                    c = cstep();
                    trace.push_back(names(c));
                    auto has = [&](const CounterInfo& x, const char* nm, int cost) {
                        for (const auto& op : x.opts) if (op.name == nm && op.cost == cost) return true;
                        return false;
                    };
                    bool only0 = c.relevant && !c.opts.empty() && c.over > 0 && c.ally_unknown && c.hand_n == 2;
                    for (const auto& op : c.opts) only0 = only0 && op.cost == 0 && !is_reserved_card(op.name);
                    if (!quiet) check(only0 && has(c, "card_event_evasive_action", 0) && !has(c, "card_event_against_the_odds", 0),
                                     "counter hint: my turn, 0 kredits left -> only 0-cost British countermeasures (no reserved ones)");
                    q.ui_kredits_enemy = 1;
                    c = cstep();
                    trace.push_back(names(c));
                    if (!quiet) check(has(c, "card_event_interception", 1) && !has(c, "card_event_hms_spectre", 2) && c.over > 0,
                                     "counter hint: 1 kredit left -> 1-cost ones listed, 2-cost ones not");
                    // 对方打出国民服役（卡组中的英国指令和反制 -1），之后抽到 2 张：抽到的牌里的 2 费反制 1 费就能触发
                    q.local_turn = 0;
                    q.zones[1][LOC_GRAVE] = {{120, "card_event_national_service_home", 0, true}};
                    cstep();
                    for (int k = 0; k < 2; ++k) {
                        ZoneCard dc = q.deck_ids_right.front(); dc.slot = 2 + k;
                        q.deck_ids_right.erase(q.deck_ids_right.begin());
                        q.zones[1][LOC_HAND].push_back(dc);
                    }
                    q.local_turn = 1;
                    cstep();
                    c = cstep();
                    trace.push_back(names(c));
                    const CounterOpt* sp = nullptr;
                    for (const auto& op : c.opts) if (op.name == "card_event_hms_spectre") sp = &op;
                    if (!quiet) check(sp && sp->cost == 1 && sp->base == 2 && sp->by.size() == 1 && sp->by[0] == "card_event_national_service_home"
                                     && c.hand_n == 4,
                                     "counter hint: national service -> British countermeasures drawn after it cost 1 less (pool expands)");
                    return trace;
                };
                auto a = run("card_event_hms_spectre", false);
                auto b = run("card_unit_panther_a_zimm", true);
                check(a == b, "counter hint: hidden names of the opponent's hand do not change the hint");
                // 对方是苏联（没有反制）、盟国未公开 → 不提示
                MatchTracker ct;
                Snapshot q; q.local_side = 0; q.match_key = 0x17; q.turn = 4; q.local_turn = 1;
                q.main_faction[1] = 4; q.ui_kredits_enemy = 9;
                q.zones[1][LOC_HQ] = {{99, "card_location_moscow", 0, true}};
                q.zones[1][LOC_HAND] = {{200, "card_event_hms_spectre", 0, false}};
                TrackerView w = make_tracker_view(q, TOP_FRONT); ct.update(w); ct.update(w);
                check(!counter_info(w, ct).relevant, "counter hint: Soviet opponent with no ally revealed -> nothing");
            }
            // ---- 反制排除：我方回合内的操作（部署 / 指令）时对方费用够却没触发 → 排除；触发了 → 这次不用，触发的那张排除；换回合清空 ----
            {
                struct Cm { MatchTracker t; Snapshot q; };
                auto setup = [&](Cm& c) {
                    Snapshot& q = c.q;
                    q.local_side = 0; q.match_key = 0x18; q.turn = 6; q.local_turn = 1;
                    q.main_faction[0] = 2; q.main_faction[1] = 1;                      // 对方德国
                    q.deck_ids_left = deck_of(1, 6); q.deck_ids_right = deck_of(100, 6);
                    q.zones[0][LOC_HQ] = {{98, "card_location_london", 0, true}};
                    q.zones[1][LOC_HQ] = {{99, "card_location_berlin", 0, true}};
                    q.zones[0][LOC_HAND] = {{10, "card_unit_panzer_iii_f", 0, true}, {11, "card_unit_panzer_iii_f", 1, true},
                                            {12, "card_event_blitzkrieg", 2, true}};
                    q.zones[1][LOC_HAND] = {{200, "card_event_careless_talk", 0, false}, {201, "card_event_blitzkrieg", 1, false}};
                    q.ui_kredits_enemy = 2;
                };
                auto step = [](Cm& c, int n = 1) {
                    CounterInfo r;
                    for (int i = 0; i < n; ++i) { TrackerView w = make_tracker_view(c.q, TOP_FRONT); c.t.update(w); r = counter_info(w, c.t); }
                    return r;
                };
                auto in = [](const std::vector<CounterOpt>& xs, const char* nm) -> const CounterOpt* {
                    for (const auto& o : xs) if (o.name == nm) return &o;
                    return nullptr;
                };
                auto play = [](Snapshot& q, int32_t id, int to) {
                    auto& h = q.zones[0][LOC_HAND];
                    for (auto it = h.begin(); it != h.end(); ++it)
                        if (it->id == id) { ZoneCard c = *it; h.erase(it); q.zones[0][to].push_back(c); return; }
                };
                {
                    Cm c; setup(c);
                    CounterInfo r = step(c, 2);
                    check(in(r.opts, "card_event_careless_talk") && in(r.opts, "card_event_from_the_deep") && r.excluded.empty(),
                          "counter exclusion: nothing excluded before I act");
                    play(c.q, 10, LOC_HQ);                                                   // 部署三号坦克，对方剩 2 费、没有反制触发
                    r = step(c, 3);
                    check(in(r.opts, "card_event_from_the_deep"), "counter exclusion: not before the trigger window has passed");
                    r = step(c, 12);
                    const CounterOpt* ft = in(r.excluded, "card_event_from_the_deep");
                    check(ft && !in(r.opts, "card_event_from_the_deep") && in(r.excluded, "card_event_careless_talk")
                          && ft->why.find(L"部署") != std::wstring::npos && in(r.opts, "card_event_foiled_plans"),
                          "counter exclusion: deploy with 2 kredits left and no trigger -> deploy countermeasures <= 2 excluded, order ones kept");
                    play(c.q, 12, LOC_GRAVE);                                                // 使用闪电战：轻虑浅谋（敌方指令使用时）没触发
                    r = step(c, 14);
                    check(in(r.excluded, "card_event_foiled_plans") && !in(r.opts, "card_event_foiled_plans"),
                          "counter exclusion: order played without trigger -> foiled plans excluded");
                    g_cm_exclude.store(false);                                             // 次级开关关掉：不排除，记录保留
                    r = step(c);
                    const bool off_ok = r.excluded.empty() && in(r.opts, "card_event_from_the_deep") && in(r.opts, "card_event_foiled_plans");
                    g_cm_exclude.store(true);
                    r = step(c);
                    check(off_ok && in(r.excluded, "card_event_from_the_deep"),
                          "counter exclusion: sub-switch off -> nothing excluded; back on -> exclusions return (events kept)");
                    c.q.turn = 7; c.q.local_turn = 0; step(c, 2);                           // 对方回合可以再放
                    c.q.turn = 8; c.q.local_turn = 1;
                    r = step(c, 2);
                    check(r.excluded.empty() && in(r.opts, "card_event_from_the_deep"), "counter exclusion: cleared on the next turn");
                }
                {
                    Cm c; setup(c);
                    step(c, 2);
                    play(c.q, 10, LOC_HQ);                                                   // 部署 → 对方无心漫谈触发（2 → 1 费）
                    step(c);
                    { auto& h = c.q.zones[1][LOC_HAND]; ZoneCard x = h.front(); h.erase(h.begin()); x.seen = true;
                      c.q.zones[1][LOC_GRAVE].push_back(x); }
                    c.q.ui_kredits_enemy = 1;
                    CounterInfo r = step(c, 14);
                    const CounterOpt* ct = in(r.excluded, "card_event_careless_talk");
                    check(ct && ct->why == L"本回合已触发" && in(r.opts, "card_event_from_the_deep") == nullptr && !in(r.excluded, "card_event_from_the_deep"),
                          "counter exclusion: a countermeasure fired -> it is excluded, the event rules out nothing else");
                    play(c.q, 11, LOC_HQ);                                                   // 再部署：对方只剩 1 费，2 费的来自深处不能排除
                    r = step(c, 14);
                    check(!in(r.excluded, "card_event_from_the_deep"), "counter exclusion: kredits below its cost at the time -> not excluded");
                }
                {   // 主动声呐让对方手牌 +3：手里这张如果是无心漫谈要 4 费，对方剩 2 费时没触发说明不了什么
                    Cm c; setup(c);
                    step(c, 2);
                    c.q.zones[0][LOC_GRAVE] = {{30, "card_event_active_sonar", 0, true}};
                    step(c, 2);
                    play(c.q, 10, LOC_HQ);
                    CounterInfo r = step(c, 16);
                    check(!in(r.excluded, "card_event_careless_talk"),
                          "counter exclusion: uses the highest possible cost (sonar +3) -> not excluded at 2 kredits");
                }
            }
            // ---- 我方手牌 / 牌库的改费：前线与家乡 / 标准弹药 / 主动声呐 / 观察团（日志选中）/ 雷暴（只提示）/ 回手重置 ----
            {
                MatchTracker ct;
                const CardDetail* pz = detail_of("card_unit_panther_a_zimm");     // 德国坦克 3 费
                const CardDetail* kt = detail_of("card_unit_king_tiger_ii");
                Snapshot q; q.local_side = 0; q.match_key = 0x13; q.turn = 3; q.local_turn = 1;
                q.zones[0][LOC_HQ] = {{98, "card_location_berlin", 0, true}};
                q.zones[1][LOC_HQ] = {{99, "card_location_london", 0, true}};
                q.zones[0][LOC_HAND] = {{10, "card_unit_panther_a_zimm", 0, true}, {11, "card_event_blitzkrieg", 1, true},
                                        {12, "card_unit_king_tiger_ii", 2, true}};
                q.deck_ids_left = {{20, "card_unit_panther_a_zimm", 0, false}, {21, "card_event_blitzkrieg", 1, false}};
                q.deck_ids_right = deck_of(100, 5);
                q.battle_log_supported = true;
                auto cstep = [&] { TrackerView w = make_tracker_view(q, TOP_FRONT); ct.update(w); return w; };
                cstep(); cstep();
                check(pz && pz->cost == 3 && ct.my_cost_fix(10) < 0, "cost mods: nothing changed yet");
                q.zones[0][LOC_GRAVE] = {{30, "card_event_front_and_homeland", 0, true}};   // 卡组中奇数花费的德国牌 -1
                cstep();
                const bool fh = ct.my_cost_fix(20) == 2 && ct.my_cost_fix(10) < 0;
                q.zones[0][LOC_GRAVE].push_back({31, "card_event_standard_ammo", 1, true});  // 手牌和卡组中的友方单位 -1
                cstep();
                const CardDetail* bz = detail_of("card_event_blitzkrieg");
                const bool bz_odd_de = bz && !strcmp(bz->nation, "德国") && bz->cost % 2 == 1;   // 前线与家乡也减德国指令
                check(fh && ct.my_cost_fix(20) == 1 && ct.my_cost_fix(10) == 2 && ct.my_cost_fix(11) < 0
                      && (bz_odd_de ? ct.my_cost_fix(21) == bz->cost - 1 : ct.my_cost_fix(21) < 0),
                      "cost mods: front and homeland (deck, odd German) then standard ammo (units in hand and deck) stack");
                q.zones[1][LOC_GRAVE] = {{130, "card_event_active_sonar", 0, true}};          // 对方主动声呐：我方手牌 +3
                cstep();
                check(ct.my_cost_fix(10) == 5 && ct.my_cost_fix(11) >= 0 && ct.my_cost_fix(20) == 1,
                      "cost mods: opponent's active sonar raises my hand only");
                // 观察团：选中 1 张花费不小于 5 的手牌 -2，被选中的是哪张由战斗日志给出
                q.zones[0][LOC_GRAVE].push_back({32, "card_event_observer_corps", 2, true});
                cstep();
                q.battle_log = {{1, "choosecard", 32, 1, 3, {12}}};
                cstep();
                const int k12 = kt ? std::max(0, kt->cost - 1) + 3 - 2 : -99;              // 标准弹药 -1、声呐 +3、观察团 -2
                check(ct.my_cost_fix(12) == k12, "cost mods: observer corps applies to the card the battle log says was chosen");
                // 回到手牌：卡牌重置
                q.zones[0][LOC_HAND].erase(q.zones[0][LOC_HAND].begin());
                q.zones[0][LOC_HQ].push_back({10, "card_unit_panther_a_zimm", 1, true});
                cstep();
                q.zones[0][LOC_HQ].pop_back();
                q.zones[0][LOC_HAND].push_back({10, "card_unit_panther_a_zimm", 3, true});
                cstep();
                check(ct.my_cost_fix(10) < 0, "cost mods: a card returning to hand from the board is reset");
                // 雷暴：随机 1 张友方牌 -1，只提示
                q.zones[0][LOC_GRAVE].push_back({33, "card_event_storm2_thunderstorm2", 3, true});
                cstep();
                check(ct.cost_notes.size() == 1 && ct.cost_notes[0].src == "card_event_storm2_thunderstorm2",
                      "cost mods: random target -> note only, no card changed");
                // 对方自己打出的我方规则（标准弹药）不改我方的牌
                q.zones[1][LOC_GRAVE].push_back({131, "card_event_standard_ammo", 1, true});
                cstep();
                check(ct.my_cost_fix(20) == 1, "cost mods: opponent's own-side effect does not touch my cards");
            }
            // ---- 生成进对手卡组的牌（解放把 3 张“抵抗”洗入敌方卡组）：来源、卡名可见性、我方的后备推测 ----
            {
                check(gen_of("card_event_liberation") == nullptr && gen_enemy_of("card_event_liberation")
                      && gen_certain(gen_any("card_event_liberation")) == "card_event_resistance_new",
                      "enemy generators: liberation puts a fixed card into the opponent's deck");
                MatchTracker et;
                Snapshot q; q.local_side = 0; q.match_key = 0x14; q.turn = 7; q.local_turn = 1;
                q.zones[0][LOC_HQ] = {{98, "card_location_paris", 0, true}};
                q.zones[1][LOC_HQ] = {{99, "card_location_berlin", 0, true}};
                q.deck_ids_left = deck_of(1, 8); q.deck_ids_right = deck_of(100, 8);
                auto estep = [&] { TrackerView w = make_tracker_view(q, TOP_FRONT); et.update(w); return w; };
                estep(); estep();
                q.zones[0][LOC_GRAVE] = {{5, "card_event_liberation", 0, true}};             // 我方打出解放
                estep();
                for (int k = 1; k <= 3; ++k) q.deck_ids_right.push_back({7000 + k, "card_event_resistance_new", 7 + k, false});
                estep(); estep();
                int named = 0, by_lib = 0;
                for (const auto& h : et.gen_hints)
                    if (h.id > 7000 && h.id < 7004) { by_lib += h.src == "card_event_liberation"; named += h.name == "card_event_resistance_new"; }
                bool listed = false;
                for (const auto& k : et.known)
                    if (k.section == KNOWN_OPP_DECK && k.id > 7000 && k.id < 7004 && k.name == "card_event_resistance_new") listed = true;
                check((by_lib == 3 && named == 3) || listed,
                      "enemy generators: my liberation -> 3 cards in opp deck from liberation, known to be Resistance");
                // 对方回合：对方打出解放，“抵抗”出现在我方卡组（没有战斗日志时按时间窗口推测）
                q.turn = 8; q.local_turn = 0;
                estep();
                q.zones[1][LOC_GRAVE] = {{105, "card_event_liberation", 0, true}};
                estep();
                for (int k = 1; k <= 3; ++k) q.deck_ids_left.push_back({8000 + k, "card_event_resistance_new", 8 + k, false});
                estep(); estep();
                auto ms = et.my_src.find(8001);
                check(ms != et.my_src.end() && ms->second.src == "card_event_liberation",
                      "enemy generators: opp liberation -> Resistance in my deck attributed to it");
            }
            // ---- 出牌顺序对齐：张数取决于对局的来源（武装抵抗洗入张数 = 溢出伤害）不按序号猜 ----
            {
                const CardGen* ar = gen_any("card_event_arming_resistance");
                check(ar && ar->enemy && ar->count == 0, "generators: arming resistance count depends on the match (excess damage)");
                MatchTracker at;
                Snapshot q; q.local_side = 0; q.match_key = 0x15; q.turn = 9; q.local_turn = 1;
                q.zones[0][LOC_HQ] = {{98, "card_location_paris", 0, true}};
                q.zones[1][LOC_HQ] = {{99, "card_location_berlin", 0, true}};
                q.zones[1][LOC_FRONT] = {{120, "card_unit_panzer_ii_a", 0, true}};
                q.deck_ids_left = deck_of(1, 6); q.deck_ids_right = deck_of(100, 6);
                auto astep = [&] { TrackerView w = make_tracker_view(q, TOP_FRONT); at.update(w); return w; };
                astep(); astep();
                q.zones[0][LOC_GRAVE] = {{7, "card_event_arming_resistance", 0, true}};      // 溢出 2 点：洗入 2 张
                q.deck_ids_right.push_back({9001, "card_event_resistance_new", 6, false});
                q.deck_ids_right.push_back({9002, "card_event_resistance_new", 7, false});
                astep();
                q.zones[0][LOC_HQ].push_back({8, "card_unit_no_46_commando", 1, true});       // 再打出第 46 突击队
                q.zones[0][LOC_HAND] = {{9003, "card_event_blast", 0, true}, {9004, "card_event_plan", 1, true}};
                astep(); astep();
                auto os = [&](int32_t id) { auto it = at.order_src.find(id); return it != at.order_src.end() ? it->second : std::string(); };
                check(os(9001).empty() && os(9002).empty() && os(9003) == "card_unit_no_46_commando" && os(9004) == "card_unit_no_46_commando",
                      "play order: variable-count source takes no hidden ids; visible cards after it still aligned");
            }
            // ---- 不在对局 / 枚举 ----
            Snapshot m; m.local_side = -1;
            m.zones[0][LOC_HAND] = {{1, "menu_card", 0, false}};
            TrackerView mv = make_tracker_view(m);
            check(!mv.in_match && mv.s.zones[0][LOC_HAND].empty(), "not in match -> nothing shown");
            int o, z;
            check(map_card_zone(1, 4, o, z) && o == 0 && z == ZONE_HAND, "enum: side left + Hand_Right -> owner by side");
            check(map_card_zone(0, 6, o, z) && o == 1 && z == ZONE_HQ, "enum: Board_HQRight implies right");
            check(!map_card_zone(0, 7, o, z) && !map_card_zone(1, 0, o, z), "enum: frontline w/o side / NotAvailable rejected");
            // ---- 竞技场评分：评分文件的解析 / 导出、稀有度张数上限（不读写磁盘）----
            {
                std::string by_r[5];                                 // 每种稀有度一张卡池里中文名唯一的卡（按卡名导入用）
                std::string std2;                                    // 另一张标准卡
                for (const auto& kv : arena_name_index()) {
                    const DraftCard* d = draft_of(kv.second);
                    if (!d || d->rarity < 1 || d->rarity > 4) continue;
                    if (by_r[d->rarity].empty()) by_r[d->rarity] = kv.second;
                    else if (d->rarity == 1 && std2.empty()) std2 = kv.second;
                }
                const std::string& sa = by_r[1];
                const std::string& el = by_r[4];
                check(kDraftPoolCount > 900 && !sa.empty() && !by_r[2].empty() && !by_r[3].empty() && !el.empty() && !std2.empty(),
                      "arena: draft pool has uniquely named cards of every rarity");
                check(arena_max_copies(sa) == 4 && arena_max_copies(by_r[2]) == 3 && arena_max_copies(by_r[3]) == 2
                      && arena_max_copies(el) == 1 && arena_max_copies("card_not_in_pool") == 4,
                      "arena: copy limit by rarity (standard 4 / limited 3 / special 2 / elite 1; unknown 4)");
                std::string txt = "\xEF\xBB\xBF{\"meta\": {}, \"cards\": ["
                    "{\"id\": \"" + sa + "\", \"ratings\": [{\"rage\": [2, 3], \"rating\": 5}, {\"range\": [1, 1], \"rating\": 8.5}]},"
                    "{\"name\": \"" + zh_of(el) + "\", \"ratings\": [{\"range\": 2, \"rating\": -1.25}, {\"range\": [1, 4], \"rating\": 3},"
                    " {\"range\": [3, 1], \"rating\": 1}, {\"range\": [1.5, 2], \"rating\": 1}, {\"range\": [1, 1], \"rating\": \"x\"}]},"
                    "{\"id\": \"" + std2 + "\", \"ratings\": [{\"rating\": 6}]},"
                    "{\"id\": \"card_not_in_pool\", \"ratings\": [{\"range\": [1, 2], \"rating\": 3}]},"
                    "{\"name\": \"\\u4e0d\\u5b58\\u5728\", \"ratings\": []},"
                    "{\"id\": \"" + sa + "x\"}"
                    "]}";
                ArenaRatings ar;
                ArenaImportStats st;
                std::string err;
                check(arena_parse(txt, ar, st, err), "arena: parse rating file (BOM, rage / range, number range)");
                const auto& va = ar[sa];
                check(va.size() == 2 && va[0].lo == 1 && va[0].hi == 1 && va[0].rating == 8.5 && va[1].lo == 2 && va[1].hi == 3,
                      "arena: ranges sorted by start, values kept");
                const auto& ve = ar[el];
                check(ve.size() == 1 && ve[0].lo == 1 && ve[0].hi == 1 && ve[0].rating == 3 && st.over == 1 && st.clamped == 1,
                      "arena: elite card by name: copy 2 rejected, [1,4] clamped to [1,1]");
                check(ar[std2].size() == 1 && ar[std2][0].lo == 1 && ar[std2][0].hi == 4 && ar[std2][0].rating == 6
                      && arena_is_flat(ar[std2], 4) && !arena_is_flat(va, 4),
                      "arena: rating without range = not by copy count ([1, limit])");
                check(st.bad == 3 && st.unknown == 1 && st.outside == 1 && st.cards == 4 && ar.count("card_not_in_pool"),
                      "arena: bad ranges / unknown names counted; cards outside the pool kept; card without ratings skipped");
                double r = 0;
                check(arena_rating_of(ar, sa, 3, r) && r == 5 && arena_rating_of(ar, sa, 1, r) && r == 8.5 && !arena_rating_of(ar, sa, 4, r)
                      && arena_rating_of(ar, std2, 4, r) && r == 6, "arena: rating of the n-th copy");
                check(arena_overlap(va).empty() && !arena_overlap({{1, 2, 1}, {2, 3, 1}}).empty(), "arena: overlapping ranges detected");
                ArenaRatings back;
                ArenaImportStats st2;
                const std::string out = arena_json(ar);
                check(arena_parse(out, back, st2, err) && back[sa].size() == 2 && back[sa][1].rating == 5 && back[el][0].hi == 1
                      && arena_is_flat(back[std2], 4) && back.count("card_not_in_pool") && st2.bad == 0 && st2.unknown == 0
                      && st2.over == 0 && st2.clamped == 0, "arena: export -> import round trip");
                check(st2.cards == (int)kDraftPoolCount + 1 && out.find("\"ratings\": [{\"range\": [1, 1], \"rating\": 8.5}") != std::string::npos
                      && out.find("\"ratings\": [{\"range\": [1, 4], \"rating\": 6}]") != std::string::npos,
                      "arena: export lists every pool card, ratings as range / rating (flat = [1, limit])");
                JVal jv;
                check(json_parse("{\"s\": \"\\u4e2d\\ud83d\\ude00\"}", jv, err) && jv.get("s") && jv.get("s")->s == "\xE4\xB8\xAD\xF0\x9F\x98\x80",
                      "arena: json \\u escapes incl. surrogate pair -> UTF-8");
                ArenaRatings bad;
                check(!arena_parse("{\"cards\": [{\"id\": \"x\", }]}", bad, st, err) && !err.empty()
                      && !arena_parse("{\"meta\": 1}", bad, st, err), "arena: malformed json / missing cards rejected");
            }
            // ---- 竞技场选牌提示：候选按“再选它是第几张”取评分，最高分强调；不在对局时视图保留选牌信息 ----
            {
                std::string by_r[5];
                for (size_t k = 0; k < kDraftPoolCount; ++k) {
                    const DraftCard& c = kDraftPool[k];
                    if (c.id[0] && c.rarity >= 1 && c.rarity <= 4 && by_r[c.rarity].empty()) by_r[c.rarity] = c.id;
                }
                const std::string &sa = by_r[1], &li = by_r[2], &el = by_r[4];
                ArenaRatings ar;
                ar[sa] = {{1, 1, 8}, {2, 4, 5}};
                ar[li] = {{1, 3, 6.5}};
                ar[el] = {{1, 1, 9}};
                DraftState ds;
                ds.found = true;
                ds.picked_supported = true;
                ds.options = {{sa, 0}, {li, 1}, {"", 2}};
                ArenaRatings ar2;                                    // 第二个方案：只给 Pak 36 以外的限定卡评分且更高
                ar2[li] = {{1, 3, 9.5}};
                DraftHint h = draft_hint(ds, {&ar});
                check(h.active && h.opts.size() == 3 && h.opts[0].sc[0].rated && h.opts[0].sc[0].rating == 8 && h.opts[0].nth == 1
                      && h.opts[0].sc[0].best && h.opts[0].top && !h.opts[1].sc[0].best && !h.opts[2].sc[0].rated && h.opts[2].card.empty(),
                      "draft: first copy rating; best of the round marked; unreadable slot kept unrated");
                ds.picked = {{sa, 1}, {el, 1}};
                ds.picked_total = 2;
                ds.options = {{sa, 0}, {li, 1}, {el, 2}};
                h = draft_hint(ds, {&ar});
                check(h.opts[0].nth == 2 && h.opts[0].sc[0].rating == 5 && h.opts[1].sc[0].best && !h.opts[0].sc[0].best && h.picked == 2,
                      "draft: already picked once -> 2nd copy rating (ranges by copy count)");
                check(h.opts[2].full && !h.opts[2].sc[0].rated && !h.opts[2].sc[0].best, "draft: elite already picked -> full, not rated");
                h = draft_hint(ds, {&ar, &ar2, nullptr});
                check(h.opts[1].sc.size() == 3 && h.opts[1].sc[1].rating == 9.5 && !h.opts[0].sc[1].rated && !h.opts[1].sc[1].best
                      && !h.opts[1].sc[2].rated && h.opts[1].top && !h.opts[0].top,
                      "draft: one column per enabled set; set with one rated option marks no best; missing set unrated");
                ar2[sa] = {{1, 4, 9.9}};
                h = draft_hint(ds, {&ar, &ar2});
                check(h.opts[1].sc[0].best && h.opts[0].sc[1].best && !h.opts[0].top && !h.opts[1].top,
                      "draft: sets disagree on the best -> per-column marks, no whole-row highlight");
                check(draft_hint(ds, {}).opts.size() == 3 && draft_hint(ds, {}).opts[0].sc.empty(), "draft: no set enabled -> options without scores");
                ds.picked = {};
                ds.options = {{sa, 0}, {sa + "_bal", 1}};
                h = draft_hint(ds, {&ar});
                check(h.opts[1].sc[0].rated && h.opts[1].sc[0].rating == 8 && !h.opts[0].sc[0].best && !h.opts[1].top,
                      "draft: variant suffix falls back to base id; equal ratings -> no highlight");
                check(!draft_hint(DraftState(), {&ar}).active, "draft: no draft screen -> inactive");
                {   // ×2 的候选：评分 = 两张的评分之和；超出上限的那张不计
                    DraftState d2;
                    d2.found = true;
                    d2.options = {{sa, 0}, {li, 1}};
                    d2.options[0].copies = 2;
                    d2.options[1].copies = 2;
                    d2.picked = {{li, 2}};
                    const DraftHint x = draft_hint(d2, {&ar});
                    check(x.opts[0].sc[0].rating == 5 && x.opts[0].kth() == 2 && x.opts[1].nth == 3 && x.opts[1].kth() == 3
                          && x.opts[1].sc[0].rating == 6.5,
                          "draft: x2 option = rating of the copy count after picking (piecewise, not summed); capped at the limit");
                }
                {   // 选总部那一轮：按总部的国家取国家评分
                    check(hq_nation_of("card_location_stalingrad") == 4 && hq_nation_of("card_location_berlin") == 1
                          && hq_nation_of("card_unit_kv_ii") == 0, "draft: HQ nations from the game export (kHqNations)");
                    ArenaRatings an = ar;
                    an[arena_nation_id(4)] = {{1, 1, 7.5}};
                    DraftState d3;
                    d3.found = true;
                    d3.options = {{"card_location_stalingrad", 0}, {"card_location_berlin", 1}};
                    const DraftHint x = draft_hint(d3, {&an});
                    check(x.opts[0].nation == 4 && x.opts[0].sc[0].rated && x.opts[0].sc[0].rating == 7.5 && x.opts[1].nation == 1
                          && !x.opts[1].sc[0].rated && !x.opts[0].sc[0].best, "draft: HQ option shows its nation's rating");
                    check(arena_max_copies(arena_nation_id(4)) == 1 && arena_nation_of_id("nation:soviet") == 4 && arena_nation_of_id("card_x") == 0,
                          "arena: nation rating ids");
                    ArenaRatings back;
                    ArenaImportStats st3;
                    std::string err3;
                    const std::string js = arena_json(an);
                    check(js.find("\"nations\": [") != std::string::npos && js.find("{\"nation\": \"soviet\", \"name\": \"\xE8\x8B\x8F\xE8\x81\x94\", \"rating\": 7.5}") != std::string::npos
                          && js.find("\"rating\": null") != std::string::npos && js.find("\"id\": \"nation:") == std::string::npos,
                          "arena: export writes a nations section (unrated = null), not as cards");
                    check(arena_parse(js, back, st3, err3) && back[arena_nation_id(4)].size() == 1 && back[arena_nation_id(4)][0].rating == 7.5
                          && !back.count(arena_nation_id(1)) && st3.nations == 1, "arena: nations section round trip");
                    ArenaRatings bad3;
                    ArenaImportStats st4;
                    check(arena_parse("{\"cards\": [], \"nations\": [{\"nation\": \"mars\", \"rating\": 1}, {\"nation\": \"usa\", \"rating\": \"x\"},"
                                      " {\"nation\": \"japan\"}, {\"nation\": \"italy\", \"rating\": -2}]}", bad3, st4, err3)
                          && st4.unknown == 1 && st4.bad == 1 && st4.nations == 1 && bad3[arena_nation_id(7)][0].rating == -2,
                          "arena: nations import skips unknown nation / bad rating, rating may be omitted");
                }
                {
                    const auto saved = g_draft_sets;
                    draft_sets_parse(L"@|u:我的|b:内置|u:我的|x|u:a|u:b");
                    check(g_draft_sets.size() == 4 && g_draft_sets[0].current && g_draft_sets[1].name == L"我的" && !g_draft_sets[1].builtin
                          && g_draft_sets[2].builtin && g_draft_sets[3].name == L"a" && draft_sets_text() == "@|u:\xE6\x88\x91\xE7\x9A\x84|b:\xE5\x86\x85\xE7\xBD\xAE|u:a",
                          "draft sets: ini value parsed (dedup, bad entries skipped, at most 4) and written back");
                    draft_sets_parse(L"");
                    check(g_draft_sets.empty() && draft_sets_text().empty(), "draft sets: empty value = none enabled");
                    g_draft_sets = saved;
                }
                Snapshot dsnap;
                dsnap.local_side = -1;
                dsnap.draft = ds;
                TrackerView dview = make_tracker_view(dsnap);
                check(!dview.in_match && dview.s.draft.found && dview.s.draft.options.size() == 2,
                      "draft: options pass the view filter outside matches");
            }
            // ---- 悬浮窗设置页：每个悬浮窗恰好属于一个分类 ----
            {
                int seen[OVP_COUNT] = {};
                for (const auto& c : kOvCats) for (int id : c.ids) if (id >= 0 && id < OVP_COUNT) ++seen[id];
                bool once = OV_CAT_COUNT == 4;
                for (int id = 0; id < OVP_COUNT; ++id) once = once && seen[id] == 1;
                check(once, "overlay page: 4 categories, every window listed exactly once");
            }
            return fails ? 1 : 0;
        }
        if (wcscmp(argv[i], L"--diag-revealed") == 0) {
            // 只输出计数：各牌区里 isRevealed / cardSeen 为真的张数，用于在真实对局中核对明牌语义
            Reader r;
            try {
                r.attach();
                Snapshot s = r.take_snapshot();
                printf("revealed_supported=%d local_side=%d turn=%d\n", (int)s.revealed_supported, s.local_side, s.turn);
                for (int side = 0; side < 2; ++side)
                    for (int loc = 0; loc <= LOC_FRONT; ++loc) {
                        const Zone& zz = s.zones[side][loc];
                        if (zz.empty()) continue;
                        int rv = 0, sn = 0;
                        for (const auto& c : zz) { rv += c.revealed; sn += c.seen; }
                        printf("side=%d %-9s n=%3zu revealed=%d seen=%d\n", side, LOC_NAMES[loc], zz.size(), rv, sn);
                    }
                for (int side = 0; side < 2; ++side) {
                    const Zone& ids = side == 0 ? s.deck_ids_left : s.deck_ids_right;
                    std::string idx;
                    for (size_t k = 0; k < ids.size(); ++k) if (ids[k].revealed) idx += " " + std::to_string(k);
                    printf("deck_ids side=%d n=%zu revealed_at_index:%s\n", side, ids.size(), idx.empty() ? " -" : idx.c_str());
                }
                return 0;
            } catch (const ReaderError& e) { printf("ReaderError: %s\n", e.what()); return 1; }
        }
        if (wcscmp(argv[i], L"--diag-spawner") == 0 && i + 1 < argc && iswdigit(argv[i + 1][0])) {
            // 观察模式：--diag-spawner <秒>。每 100ms 读一次，打印 spawnCardChosen 的写入 / 清空和新出现的牌，
            // 用于确认该字段是否只在选择瞬间短暂写入。只输出 set / cleared，不输出值；对方隐藏牌不输出卡名
            int secs = _wtoi(argv[i + 1]);
            Reader r;
            try {
                r.attach();
                std::map<int32_t, uint32_t> prev_sig;
                std::set<int32_t> known_ids;
                bool first = true;
                DWORD t0 = GetTickCount();
                printf("watching %d s ... play a develop card now\n", secs);
                fflush(stdout);
                while (GetTickCount() - t0 < (DWORD)secs * 1000) {
                    Snapshot s = r.take_snapshot();
                    int opp = s.local_side == 1 ? 0 : 1;
                    double t = (GetTickCount() - t0) / 1000.0;
                    for (int side = 0; side < 2; ++side)
                        for (int l = 0; l <= LOC_FRONT; ++l)
                            for (const auto& c : s.zones[side][l]) {
                                bool hidden = side == opp && (l == LOC_HAND || l == LOC_DECK);
                                std::string nm = hidden ? "(hidden)" : c.name;
                                const char* who = side == opp ? "opponent" : "mine";
                                if (!first && !known_ids.count(c.id))
                                    printf("%7.1fs new      %-8s %-9s id=%-6d %s\n", t, who, LOC_NAMES[l], c.id, nm.c_str());
                                known_ids.insert(c.id);
                                uint32_t was = prev_sig.count(c.id) ? prev_sig[c.id] : 0;
                                if (!first && was != c.spawn_sig)
                                    printf("%7.1fs %-8s %-8s %-9s id=%-6d %s\n", t,
                                           c.spawn_sig ? (was ? "changed" : "set") : "cleared",
                                           who, LOC_NAMES[l], c.id, nm.c_str());
                                prev_sig[c.id] = c.spawn_sig;
                            }
                    first = false;
                    fflush(stdout);
                    Sleep(100);
                }
                printf("done\n");
                return 0;
            } catch (const ReaderError& e) { printf("ReaderError: %s\n", e.what()); return 1; }
        }
        if (wcscmp(argv[i], L"--diag-spawner") == 0) {
            // 生成者字段实测：反射到的候选属性 + 对局中带生成者的牌。对方隐藏区的卡名不输出
            Reader r;
            try {
                r.attach();
                Snapshot s = r.take_snapshot();
                for (auto& l : r.layout_report())
                    if (l.find("spawner") != std::string::npos) printf("%s\n", l.c_str());
                printf("spawner_field=%s local_side=%d turn=%d\n", s.spawner_prop.empty() ? "(none)" : s.spawner_prop.c_str(),
                       s.local_side, s.turn);
                int opp = s.local_side == 1 ? 0 : 1;
                std::map<int32_t, std::pair<int, int>> where;   // id → (owner, zone)
                std::map<int32_t, std::string> names;
                for (int side = 0; side < 2; ++side)
                    for (int l = 0; l <= LOC_FRONT; ++l)
                        for (const auto& c : s.zones[side][l]) { where[c.id] = {side, l}; names[c.id] = c.name; }
                auto shown = [&](int32_t id) -> std::string {
                    auto w = where.find(id);
                    if (w == where.end()) return "?";
                    bool hidden = w->second.first == opp && (w->second.second == LOC_HAND || w->second.second == LOC_DECK);
                    return hidden ? "(hidden)" : names[id];
                };
                int n = 0;
                for (int side = 0; side < 2; ++side)
                    for (int l = 0; l <= LOC_FRONT; ++l)
                        for (const auto& c : s.zones[side][l]) {
                            if (c.spawner <= 0) continue;
                            ++n;
                            printf("%-8s %-9s id=%-6d %-40s <- spawner id=%-6d %s\n", side == opp ? "opponent" : "mine",
                                   LOC_NAMES[l], c.id, shown(c.id).c_str(), c.spawner, shown(c.spawner).c_str());
                        }
                printf("cards with spawner: %d\n", n);
                // spawnCardChosen：只输出“已写入”，不输出值（选中的牌属于隐藏信息）
                printf("spawnCardChosen supported=%d\n", (int)s.spawn_chosen_supported);
                int m = 0;
                for (int side = 0; side < 2; ++side)
                    for (int l = 0; l <= LOC_FRONT; ++l)
                        for (const auto& c : s.zones[side][l]) {
                            if (!c.spawn_sig) continue;
                            ++m;
                            printf("%-8s %-9s id=%-6d %-40s spawnCardChosen=set\n", side == opp ? "opponent" : "mine",
                                   LOC_NAMES[l], c.id, shown(c.id).c_str());
                        }
                printf("cards with spawnCardChosen set: %d\n", m);
                return 0;
            } catch (const ReaderError& e) { printf("ReaderError: %s\n", e.what()); return 1; }
        }
        if (wcscmp(argv[i], L"--diag-map") == 0) {
            Reader r;
            try {
                r.attach();
                r.take_snapshot();
                r.debug_probe_map();
                return 0;
            } catch (const ReaderError& e) { std::cout << "ReaderError: " << e.what() << std::endl; return 1; }
        }
        if (wcscmp(argv[i], L"--diag-layout") == 0) {
            Reader r;
            try {
                r.attach();
                for (auto& l : r.layout_report()) printf("%s\n", l.c_str());
                return 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        if (wcscmp(argv[i], L"--diag-props") == 0) {
            std::string cls = (i + 1 < argc) ? narrow(argv[i + 1]) : "BaseCardObject";
            Reader r;
            try {
                r.attach();
                for (auto& l : r.diag_props(cls)) printf("%s\n", l.c_str());
                return 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        if (wcscmp(argv[i], L"--diag-enums") == 0) {
            std::string filter = (i + 1 < argc) ? narrow(argv[i + 1]) : "location";
            Reader r;
            try {
                r.attach();
                for (auto& l : r.diag_enums(filter)) printf("%s\n", l.c_str());
                return 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        if (wcscmp(argv[i], L"--diag-battle") == 0) {
            // 第二阶段字段探查：先打印全部候选值，之后每 250ms 只打印变化（带秒数）。只读公开区与全局字段
            int secs = (i + 1 < argc) ? _wtoi(argv[i + 1]) : 0;
            Reader r;
            try {
                r.attach();
                auto prev = r.diag_battle_values();
                for (const auto& [k, v] : prev) printf("%s = %s\n", k.c_str(), v.c_str());
                fflush(stdout);
                long long t0 = unix_ms();
                while (secs > 0 && unix_ms() - t0 < secs * 1000LL) {
                    Sleep(250);
                    std::map<std::string, std::string> cur;
                    try { cur = r.diag_battle_values(); } catch (const ReaderError&) { continue; }
                    double t = (unix_ms() - t0) / 1000.0;
                    for (const auto& [k, v] : cur) {
                        auto it = prev.find(k);
                        if (it == prev.end()) printf("[%7.2f] + %s = %s\n", t, k.c_str(), v.c_str());
                        else if (it->second != v) printf("[%7.2f] %s: %s -> %s\n", t, k.c_str(), it->second.c_str(), v.c_str());
                    }
                    for (const auto& [k, v] : prev)
                        if (!cur.count(k) && k.rfind("card.", 0) == 0) printf("[%7.2f] - %s\n", t, k.c_str());
                    fflush(stdout);
                    prev = std::move(cur);
                }
                return 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        if (wcscmp(argv[i], L"--diag-array") == 0) {
            // 开发 / 诊断用：TArray 属性的元素类型与内容（类默认对象 + 全部实例）
            std::string cls = (i + 1 < argc) ? narrow(argv[i + 1]) : "card_event_blitz_doctrine_C";
            std::string prop = (i + 2 < argc) ? narrow(argv[i + 2]) : "possibleCards";
            Reader r;
            try {
                r.attach();
                for (auto& l : r.diag_array(cls, prop)) printf("%s\n", l.c_str());
                return 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        if (wcscmp(argv[i], L"--diag-dump") == 0 && i + 2 < argc) {
            // 开发 / 诊断用：递归展开某类全部实例上的属性（数组 / 映射 / 结构体）。属性用逗号分隔；
            // 带秒数时每 500ms 读一次，只打印变化的行。输出含对方隐藏信息，只用于本地研究
            std::string cls = narrow(argv[i + 1]);
            std::vector<std::string> props;
            {
                std::string all = narrow(argv[i + 2]);
                size_t b = 0;
                for (size_t e; (e = all.find(',', b)) != std::string::npos; b = e + 1) props.push_back(all.substr(b, e - b));
                props.push_back(all.substr(b));
            }
            int secs = (i + 3 < argc) ? _wtoi(argv[i + 3]) : 0;
            Reader r;
            try {
                r.attach();
                std::map<std::string, std::string> last;   // 行首（实例 + 属性）→ 上次的值
                const DWORD t0 = GetTickCount();
                do {
                    r.diag_refresh_cards();
                    std::string inst;
                    for (auto& l : r.diag_dump(cls, props)) {
                        if (l.rfind("  ", 0) != 0) { inst = l; if (!secs) printf("%s\n", l.c_str()); continue; }
                        if (!secs) { printf("%s\n", l.c_str()); continue; }
                        size_t eq = l.find(" = ");
                        std::string key = inst + l.substr(0, eq);
                        if (last[key] != l) {
                            last[key] = l;
                            printf("[%6.1fs] %s\n%s\n", (GetTickCount() - t0) / 1000.0, inst.c_str(), l.c_str());
                            fflush(stdout);
                        }
                    }
                    if (secs) Sleep(500);
                } while (secs && GetTickCount() - t0 < (DWORD)secs * 1000);
                return 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        if (wcscmp(argv[i], L"--diag-json") == 0) {
            // 开发 / 诊断用：某类全部实例的 customJson 键值（豹式防磁的 operationCount 等）
            std::string cls = (i + 1 < argc) ? narrow(argv[i + 1]) : "BaseCardObject";
            Reader r;
            try {
                r.attach();
                for (auto& l : r.diag_json(cls)) printf("%s\n", l.c_str());
                return 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        if (wcscmp(argv[i], L"--diag-value") == 0) {
            // 开发 / 诊断用：某类（含子类）全部实例上一个属性的值
            std::string cls = (i + 1 < argc) ? narrow(argv[i + 1]) : "KardsGameInstance2";
            std::string prop = (i + 2 < argc) ? narrow(argv[i + 2]) : "MatchType";
            Reader r;
            try {
                r.attach();
                for (auto& l : r.diag_value(cls, prop)) printf("%s\n", l.c_str());
                return 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        if (wcscmp(argv[i], L"--diag-draft") == 0) {
            // 诊断：竞技场选牌界面（BP_DraftDeckCreation_C / BP_DraftingCard_C）的原始字段与解析结果，以及按当前评分方案给出的提示。
            // 在选牌界面运行。返回 0 = 读到候选，2 = 没读到候选，1 = 读取失败
            Reader r;
            try {
                r.attach();
                Snapshot s = r.take_snapshot();
                for (const auto& l : r.diag_draft()) printf("%s\n", l.c_str());
                const DraftState& d = s.draft;
                printf("parsed: supported=%d found=%d can_pick=%d total=%d source=%s picked=%d%s\n", d.supported, d.found, d.can_pick,
                       d.total, d.source.empty() ? "-" : d.source.c_str(), d.picked_total, d.picked_supported ? "" : " (PickedCards not read)");
                for (const auto& kv : d.picked) printf("  picked %s x%d %s\n", kv.first.c_str(), kv.second, zh_of(kv.first).c_str());
                init_data_dirs();
                arena_load();
                arena_scan_sets();
                const DraftHint h = draft_hint_enabled(d);
                std::string cols;
                for (const auto& c : h.cols) cols += " [" + narrow(c) + "]";
                printf("rating sets enabled:%s\n", cols.empty() ? " (none)" : cols.c_str());
                for (size_t k = 0; k < h.opts.size(); ++k) {
                    const DraftPick& o = h.opts[k];
                    std::string vals;
                    for (const auto& x : o.sc) vals += std::string(" ") + (x.rated ? arena_num(x.rating) : "-") + (x.best ? "*" : "");
                    printf("  %c %s %s  copy %d/%d x%d%s %s%s\n", (char)('A' + k), o.card.empty() ? "(?)" : o.card.c_str(), zh_of(o.card).c_str(),
                           o.nth, o.max, o.copies, o.nation ? " (HQ: nation rating)" : "", o.full ? " full" : vals.c_str(), o.top ? "  <- best" : "");
                    if (o.cx >= 0) printf("      on screen: centre (%.3f, %.3f) size %.3f x %.3f of the viewport\n", o.cx, o.cy, o.w, o.h);
                    else printf("      on screen: unknown (camera not found)\n");
                }
                return d.options.empty() ? 2 : 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        if (wcscmp(argv[i], L"--diag-draft-pool") == 0) {
            // 开发 / 诊断用：收藏界面只勾“竞技场卡池”筛选时，把游戏筛选出的卡与内置卡池（kDraftPool）比对。
            // 返回 0 = 一致，2 = 有差异，1 = 读取失败 / 筛选条件不对
            Reader r;
            try {
                r.attach();
                Reader::CollectionFilterView cv = r.read_collection_filter();
                printf("filters: %s\n", cv.filters.empty() ? "(没有收藏界面实例：先打开收藏界面)" : cv.filters.c_str());
                if (cv.draft_filter != 1) {
                    printf("收藏界面没有勾选“竞技场卡池”筛选（showDraftPool != true）：勾选后清空其他筛选再运行\n");
                    return 1;
                }
                std::set<std::string> game(cv.cards.begin(), cv.cards.end()), ours;
                for (size_t k = 0; k < kDraftPoolCount; ++k) if (kDraftPool[k].id[0]) ours.insert(kDraftPool[k].id);
                printf("game: %zu  built-in kDraftPool: %zu\n", game.size(), ours.size());
                int diff = 0;
                for (const auto& id : game) if (!draft_of(id)) { printf("  + 游戏有、内置没有: %s %s\n", id.c_str(), zh_of(id).c_str()); ++diff; }
                for (const auto& id : ours) if (!game.count(id)) { printf("  - 内置有、游戏没有: %s %s\n", id.c_str(), zh_of(id).c_str()); ++diff; }
                printf(diff ? "%d 处差异：更新 assets/arena_pool.json 后运行 tools/build_draft_pool.py\n" : "一致\n", diff);
                return diff ? 2 : 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        if (wcscmp(argv[i], L"--dump-draft-pool") == 0) {
            // 开发用（发新版前由开发端运行一次）：收藏界面只勾“竞技场卡池”筛选时，把游戏筛选出的卡（内部名）连同
            // 当时的筛选条件写成 JSON，交给 tools/build_draft_pool.py --from-game 更新 assets/arena_pool.json。
            // 发布端运行时不读卡池（用编进来的 kDraftPool）。返回 0 = 已写出，1 = 读取失败 / 筛选条件不对
            std::wstring path = (i + 1 < argc) ? argv[i + 1] : L"draft_pool_game.json";
            Reader r;
            try {
                r.attach();
                Reader::CollectionFilterView cv = r.read_collection_filter();
                printf("filters: %s\n", cv.filters.empty() ? "(没有收藏界面实例：先打开收藏界面)" : cv.filters.c_str());
                if (cv.draft_filter != 1) {
                    printf("收藏界面没有勾选“竞技场卡池”筛选（showDraftPool != true）：勾选后清空其他筛选再运行\n");
                    return 1;
                }
                // 其余筛选必须为空（字段见 MAINTENANCE.md 第 7 节）：*Filter(s) 数组为 [0:]、searchString 为空、
                // show* 开关除 showDraftPool / showAllCards（实测不影响结果）外都是 false
                std::vector<std::string> extra;
                static const std::regex kv(R"((\w+)=(\[[^\]]*\]|"[^"]*"|\w+))");
                for (std::sregex_iterator it(cv.filters.begin(), cv.filters.end(), kv), end; it != end; ++it) {
                    std::string k = (*it)[1], val = (*it)[2];
                    bool list = k.size() > 6 && (k.compare(k.size() - 6, 6, "Filter") == 0 || k.compare(k.size() - 7, 7, "Filters") == 0);
                    if ((list && val != "[0:]") || (k == "searchString" && val != "\"\"")
                        || (k.rfind("show", 0) == 0 && k != "showDraftPool" && k != "showAllCards" && val == "true"))
                        extra.push_back(k + "=" + val);
                }
                if (!extra.empty()) {
                    printf("还开着其他筛选，结果不是完整卡池：");
                    for (auto& e : extra) printf(" %s", e.c_str());
                    printf("\n");
                    return 1;
                }
                std::set<std::string> ids(cv.cards.begin(), cv.cards.end());
                if (ids.empty()) { printf("筛选结果为空\n"); return 1; }
                auto js = [](const std::string& s) {
                    std::string o = "\"";
                    for (char c : s) { if (c == '"' || c == '\\') o += '\\'; if ((unsigned char)c >= 0x20) o += c; }
                    return o + "\"";
                };
                std::ofstream f(path, std::ios::binary);
                if (!f) { printf("cannot write %s\n", narrow(path).c_str()); return 1; }
                f << "{\"source\":\"KardsTip " << narrow(APP_VERSION) << " --dump-draft-pool\",\"filters\":" << js(cv.filters)
                  << ",\"total\":" << ids.size() << ",\"cards\":[";
                bool first = true;
                for (const auto& id : ids) { f << (first ? "\n" : ",\n") << js(id); first = false; }
                f << "\n]}\n";
                printf("game: %zu 张 -> %s\n", ids.size(), narrow(path).c_str());
                return 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        if (wcscmp(argv[i], L"--dump-card-data") == 0) {
            // 离线数据导出：卡牌类默认对象属性 + 函数字节码 → JSON（tools/extract_generators.py 的输入）
            std::wstring path = (i + 1 < argc) ? argv[i + 1] : L"card_data.json";
            Reader r;
            try {
                r.attach();
                std::ofstream f(path, std::ios::binary);
                if (!f) { printf("cannot write %s\n", narrow(path).c_str()); return 1; }
                r.dump_card_data(f);
                printf("wrote %s\n", narrow(path).c_str());
                return 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        if (wcscmp(argv[i], L"--diag-script") == 0) {
            // 开发 / 诊断用：蓝图类函数字节码里引用的对象 / 属性（--diag-script <类> [Script 偏移] [hex]）
            std::string cls = (i + 1 < argc) ? narrow(argv[i + 1]) : "card_event_blitz_doctrine_C";
            int off = (i + 2 < argc) ? _wtoi(argv[i + 2]) : 0x60;
            bool hex = (i + 3 < argc) && wcscmp(argv[i + 3], L"hex") == 0;
            Reader r;
            try {
                r.attach();
                for (auto& l : r.diag_script(cls, off, hex)) printf("%s\n", l.c_str());
                return 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        if (wcscmp(argv[i], L"--diag-find-prop") == 0) {
            std::string filter = (i + 1 < argc) ? narrow(argv[i + 1]) : "kredit";
            Reader r;
            try {
                r.attach();
                for (auto& l : r.diag_find_prop(filter)) printf("%s\n", l.c_str());
                return 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        if (wcscmp(argv[i], L"--diag-classes") == 0) {
            std::string filter = (i + 1 < argc) ? narrow(argv[i + 1]) : "player";
            Reader r;
            try {
                r.attach();
                for (auto& l : r.diag_classes(filter)) printf("%s\n", l.c_str());
                return 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        // --diag-actions：本局动作流（过滤后，与对局记录的 action 事件同一份信息），一条一行
        if (wcscmp(argv[i], L"--diag-actions") == 0) {
            Reader r;
            try {
                r.attach();
                Snapshot s = r.take_snapshot();
                for (int k = 0; k < 3 && !s.stable; ++k) { Sleep(250); s = r.take_snapshot(); }
                TrackerView v = make_tracker_view(s);
                printf("in_match=%d turn=%d actions_supported=%d actions=%d\n", (int)v.in_match, s.turn,
                       (int)s.actions_supported, (int)v.actions.size());
                for (const auto& a : v.actions) {
                    printf("#%d id=%d turn=%d side=%s %s", a.idx, a.action_id, a.turn,
                           a.side == 0 ? "me" : a.side == 1 ? "opp" : "?", a.type.c_str());
                    for (const auto& [k2, x] : a.args) printf(" %s=%s", k2.c_str(), x.c_str());
                    printf("\n");
                    for (const auto& sa : a.subs) {
                        printf("    %s", sa.name.c_str());
                        for (const auto& kv : sa.values)
                            printf(" %s=%s", kv.name.c_str(), kv.value != -1 || kv.text.empty() ? std::to_string(kv.value).c_str() : kv.text.c_str());
                        printf("\n");
                    }
                }
                return v.actions.empty() ? 2 : 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        if (wcscmp(argv[i], L"--diag-cards") == 0) {
            Reader r;
            try {
                r.attach();
                Snapshot s = r.take_snapshot();
                printf("client=%s local_side=%d turn=%d finished=%d gs=%s deck_counts=%d/%d\n",
                       s.client.c_str(), s.local_side, s.turn, (int)s.finished,
                       s.match_key ? "yes" : "no", s.deck_left, s.deck_right);
                for (auto& [k, n] : r.diag_card_groups()) printf("%5d  %s\n", n, k.c_str());
                return 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        // --diag-scan <exe>：离线扫描磁盘上的游戏 EXE，打印特征码投票结果并与内置配置对比
        // --diag-scan       ：连接运行中的游戏，强制走特征码定位并做活进程校验
        if (wcscmp(argv[i], L"--diag-scan") == 0) {
            if (i + 1 < argc && wcsncmp(argv[i + 1], L"--", 2) != 0) {
                Votes gobj, pool;
                if (!scan_exe_file(argv[i + 1], gobj, pool)) { printf("cannot read PE file\n"); return 1; }
                auto dump = [](const char* what, const Votes& v, uint32_t known) {
                    printf("%s candidates:\n", what);
                    for (auto& [rva, n] : top_votes(v, 5))
                        printf("  0x%08x  votes=%d%s\n", rva, n, rva == known ? "  (= built-in profile)" : "");
                };
                dump("GObjects", gobj, kProfiles[1].gobjects_rva);
                dump("FNamePool", pool, kProfiles[1].name_pool_rva);
                auto g = top_votes(gobj, 1), p = top_votes(pool, 1);
                bool match = !g.empty() && !p.empty() && g[0].first == kProfiles[1].gobjects_rva
                             && p[0].first == kProfiles[1].name_pool_rva;
                printf("top candidates match built-in profile: %s\n", match ? "yes" : "no");
                return 0;
            }
            Reader r;
            r.force_scan = true;
            try {
                r.attach();
                printf("attached: %s pid=%lu gobjects=0x%08x namepool=0x%08x sha256=%s\n", r.client_id().c_str(),
                       r.pid_of(), r.gobjects_rva(), r.name_pool_rva(), r.exe_digest().c_str());
                if (const ClientProfile* pf = r.profile())
                    printf("built-in profile %s: gobjects=0x%08x namepool=0x%08x -> %s\n", pf->id, pf->gobjects_rva,
                           pf->name_pool_rva,
                           (pf->gobjects_rva == r.gobjects_rva() && pf->name_pool_rva == r.name_pool_rva()) ? "MATCH" : "DIFFER");
                return 0;
            } catch (const ReaderError& e) { printf("ReaderError: %s\n", e.what()); return 1; }
        }
        if (wcscmp(argv[i], L"--attach-test") == 0) {
            uint32_t pid = 0;
            if (i + 1 < argc && wcsncmp(argv[i + 1], L"--", 2) != 0) pid = (uint32_t)_wtoi(argv[i + 1]);
            Reader r;
            try {
                r.attach(pid);
                printf("attached: %s pid=%lu auto=%d gobjects=0x%08x namepool=0x%08x\n", r.client_id().c_str(),
                       r.pid_of(), (int)r.auto_located(), r.gobjects_rva(), r.name_pool_rva());
                TrackerView v = make_tracker_view(r.take_snapshot());
                const Snapshot& s = v.s;
                printf("in_match=%d local_side=%d turn=%d opp_hand=%zu opp_deck=%d stable=%d err=%s\n",
                       (int)v.in_match, s.local_side, s.turn, v.opp_hand_count, v.opp_deck_count,
                       (int)s.stable, r.last_read_error().c_str());
                for (int k = 0; k < 2; ++k)
                    for (int loc = 0; loc < 5; ++loc) {
                        int side = k == 0 ? v.mine : v.opp;
                        if (s.zones[side][loc].empty()) continue;
                        printf("%s/%s (%zu):", k == 0 ? "mine" : "opponent", LOC_NAMES[loc],
                               s.zones[side][loc].size());
                        size_t n = 0;
                        for (const auto& c : s.zones[side][loc]) {
                            if (n++ >= 6) { printf(" ..."); break; }
                            printf(" %s(id=%d)", c.name.c_str(), c.id);
                        }
                        printf("\n");
                    }
                return 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
    }
    // 素材目录解析：exe 同目录 assets\cards → bin/ 运行时回退 ..\assets\cards
    { std::wstring d = exe_dir() + L"\\assets\\cards";
      if (GetFileAttributesW(d.c_str()) != INVALID_FILE_ATTRIBUTES) g_assets_dir = d;
      else g_assets_dir = exe_dir() + L"\\..\\assets\\cards"; }
    init_data_dirs();
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);
    Gdiplus::GdiplusStartupInput gi;
    ULONG_PTR gdp = 0;
    Gdiplus::GdiplusStartup(&gdp, &gi, nullptr);

    // --bench-draw [scale]：离屏渲染演示数据，输出每帧耗时（性能回归用，不开窗口）
    for (int i = 1; i < argc; ++i)
        if (wcscmp(argv[i], L"--bench-draw") == 0) {
            g_scale = (i + 1 < argc) ? (float)_wtof(argv[i + 1]) : 2.0f;
            if (g_scale <= 0) g_scale = 2.0f;
            fill_demo();
            RECT rc{0, 0, (LONG)(1180 * g_scale), (LONG)(820 * g_scale)};
            HDC screen = GetDC(nullptr);
            HDC mem = CreateCompatibleDC(screen);
            BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = rc.right;
            bi.bmiHeader.biHeight = -rc.bottom; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
            void* bits = nullptr;
            HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            SelectObject(mem, bmp);
            g_mouse = Gdiplus::PointF(700, 300);
            draw(mem, rc);                                    // 预热（图片解码 / 缓存）
            LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f);
            const int N = 30;
            QueryPerformanceCounter(&a);
            for (int k = 0; k < N; ++k) draw(mem, rc);
            QueryPerformanceCounter(&b);
            printf("draw: %.1f ms/frame at scale %.2f (%ldx%ld)\n",
                   (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart / N, g_scale, rc.right, rc.bottom);
            return 0;
        }

    // --render-png <out.png> [scale] [detail]：离屏渲染演示数据为 PNG（检查界面美术用，不开窗口）
    for (int i = 1; i < argc; ++i)
        if (wcscmp(argv[i], L"--render-png") == 0 && i + 1 < argc) {
            const wchar_t* out = argv[i + 1];
            g_scale = (i + 2 < argc) ? (float)_wtof(argv[i + 2]) : 1.0f;
            if (g_scale <= 0) g_scale = 1.0f;
            fill_demo();
            if (i + 3 < argc && wcscmp(argv[i + 3], L"detail") == 0) {
                std::lock_guard<std::mutex> lk(g_app.mtx);
                for (const auto& h : g_app.tracker.gen_hints) if (!h.src.empty()) { g_detail.push_back(h.src); break; }
            }
            if (i + 3 < argc && wcsncmp(argv[i + 3], L"overlay", 7) == 0 && (!argv[i + 3][7] || argv[i + 3][7] == L':')) {
                g_page = PAGE_OVERLAY;                                                   // 悬浮窗设置页；overlay:<分类号> 选中左侧分类
                if (argv[i + 3][7] == L':') g_ov_cat = std::max(0, std::min(_wtoi(argv[i + 3] + 8), OV_CAT_COUNT - 1));
            }
            // arena[:搜索]：竞技场页（演示评分，不读写本地评分文件），选中筛选结果里的第一张
            if (i + 3 < argc && wcsncmp(argv[i + 3], L"arena", 5) == 0) {
                const wchar_t* q = argv[i + 3] + 5;
                g_page = PAGE_ARENA;
                g_arena_persist = false;
                if (!wcsncmp(q, L"-quick", 6)) { g_arena_quick = true; q += 6; }
                if (*q == L':') g_ar_search = q + 1;
                const auto& cs = ar_cards();
                for (size_t k = 0; k < cs.size() && k < 12; k += 2) {
                    const int mc = arena_max_copies(cs[k].id);
                    if (k % 4 == 2 || mc == 1) g_arena[cs[k].id] = {{1, mc, 7.0 - k * 0.25}};   // 不区分张数
                    else g_arena[cs[k].id] = {{1, 1, 9.0 - k * 0.5}, {2, mc, 6.5 - k * 0.25}};
                }
                if (cs.size() > 3 && arena_max_copies(cs[3].id) >= 2) g_arena[cs[3].id] = {{1, 2, 7}, {2, 2, 3}};   // 区间重叠：列表标红
                std::wstring nd = g_ar_search;
                for (auto& ch : nd) ch = (wchar_t)towlower(ch);
                for (const auto& c : cs) if (c.key.find(nd) != std::wstring::npos) { g_ar_sel = c.id; break; }
                if (g_arena.count(g_ar_sel) == 0) g_arena[g_ar_sel] = {{1, 1, 8.5}, {2, arena_max_copies(g_ar_sel), 5}};
                if (g_arena_quick) { g_ar_edit.field = AF_QUICK; g_ar_edit.buf = L"7"; }
                else { g_ar_edit.field = AF_RATING; g_ar_edit.row = 1; g_ar_edit.buf = L"5.5"; }
                g_arena_set = L"自用";
                g_arena_sets = {{L"默认", false}, {L"自用", false}, {L"轴心速攻", false}, {L"主播推荐", true}};
                arena_set_msg(L"已切换到方案“自用”", false);
            }
            // history[:序号]：对局记录页（读 live\matches 里的真实记录），选中列表里第几局（从 0 起，默认最新一局）
            if (i + 3 < argc && wcsncmp(argv[i + 3], L"history", 7) == 0) {
                g_page = PAGE_HISTORY;
                hist_scan(true);
                const size_t k = argv[i + 3][7] == L':' ? (size_t)_wtoi(argv[i + 3] + 8) : 0;
                if (k < g_hist.size()) g_hist_sel = g_hist[k].file;
            }
            // card:<卡牌 id>[#段号]：打开指定卡牌的详情层（多段开发可指定看第几段，从 0 起）
            if (i + 3 < argc && wcsncmp(argv[i + 3], L"card:", 5) == 0) {
                std::string a = narrow(argv[i + 3] + 5);
                size_t h = a.find('#');
                open_detail(a.substr(0, h), false);
                if (h != std::string::npos) g_detail_stage = atoi(a.c_str() + h + 1);
            }
            int pw = (int)(1180 * g_scale), ph = (int)(820 * g_scale);
            RECT rc{0, 0, pw, ph};
            HDC screen = GetDC(nullptr);
            HDC mem = CreateCompatibleDC(screen);
            BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = pw;
            bi.bmiHeader.biHeight = -ph; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
            void* bits = nullptr;
            HBITMAP hb = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            SelectObject(mem, hb);
            g_mouse = Gdiplus::PointF(560, 330);
            draw(mem, rc);
            Gdiplus::Bitmap png(pw, ph, pw * 4, PixelFormat32bppRGB, (BYTE*)bits);
            bool ok = save_png(png, out);
            printf("render-png: %s (%dx%d)\n", ok ? "ok" : "failed", pw, ph);
            return ok ? 0 : 1;
        }

    // --render-overlay-png <out.png> [宽] [高] [default|custom|detail|detail-hand|mini|draft]：离屏渲染游戏内悬浮窗
    //   （draft：竞技场选牌界面，不在对局，只有选牌提示 A / B / C 与状态条）
    //   （detail / detail-hand：模拟点击对方牌库最后一行 / 手牌条最后一个卡位，打开卡牌详情窗）
    //   （演示数据，叠在示意的游戏画面上；custom = 移动过位置、调过高度的布局），并输出三个窗每帧的绘制耗时
    for (int i = 1; i < argc; ++i)
        if (wcscmp(argv[i], L"--render-overlay-png") == 0 && i + 1 < argc) {
            const wchar_t* out = argv[i + 1];
            int pw = (i + 2 < argc) ? _wtoi(argv[i + 2]) : 1920, ph = (i + 3 < argc) ? _wtoi(argv[i + 3]) : 1080;
            if (pw < 320 || ph < 240) { pw = 1920; ph = 1080; }
            std::wstring state = (i + 4 < argc) ? argv[i + 4] : L"default";
            g_ov_persist = false;
            fill_demo();
            if (state == L"mini") {                                     // 我方牌库、手牌条最小化；对方牌库照常
                g_ov[OVP_MY].minimized = true; g_ov[OVP_HAND].minimized = true;
            }
            if (state == L"draft" || state == L"draft2") {              // 竞技场选牌界面（不在对局）：选牌提示 A / B / C
                g_arena.clear();                                        // draft2：多启用一个（读不到的）评分方案，看两列的样子
                g_arena_persist = false;
                if (state == L"draft2") g_draft_sets = {DraftSetRef{L"", false, true}, DraftSetRef{L"另一个方案", false, false}};
                std::lock_guard<std::mutex> lk(g_app.mtx);
                Snapshot raw;
                raw.local_side = -1;
                raw.draft = demo_draft(g_arena);
                g_app.view = make_tracker_view(raw);
            }
            if (state == L"custom") {
                g_ov[OVP_MY].fh = 0.30f;                                            // 我方牌库调矮（出现滚动条）
                g_ov[OVP_OPP].fx = 0.60f; g_ov[OVP_OPP].fy = 0.20f; g_ov[OVP_OPP].fh = 0.70f;   // 对方牌库移到中间、调高
                g_ov[OVP_HAND].fx = 0.42f; g_ov[OVP_HAND].fy = 0.66f;
            }
            Gdiplus::Bitmap canvas(pw, ph, PixelFormat32bppPARGB);
            {
                Gdiplus::Graphics bgg(&canvas);
                bgg.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                // 示意的游戏画面：深色桌面 + 中央战场 + 上下手牌卡背
                Gdiplus::LinearGradientBrush b0(Gdiplus::RectF(0, -1, (float)pw, ph + 2.f), Gdiplus::Color(0xFF3A4030),
                                                Gdiplus::Color(0xFF1C2018), Gdiplus::LinearGradientModeVertical);
                bgg.FillRectangle(&b0, 0, 0, pw, ph);
                float k = std::min(pw / 1920.f, ph / 1080.f);
                bgg.ScaleTransform(k, k);
                float W = pw / k, H = ph / k;
                fill_round(bgg, Gdiplus::RectF(W * 0.2f, H * 0.2f, W * 0.6f, H * 0.6f), 30, Gdiplus::Color(0xFF4A5240));
                for (int c = 0; c < 5; ++c) {
                    fill_round(bgg, Gdiplus::RectF(W / 2 - 330 + c * 135, H - 120, 120, 170), 10, Gdiplus::Color(0xFF8A7A5A));
                    fill_round(bgg, Gdiplus::RectF(W / 2 - 220 + c * 90, -60, 80, 120), 8, Gdiplus::Color(0xFF5A3A2A));
                }
            }
            RECT G{0, 0, pw, ph};
            g_ov_data = ov_collect();
            ov_d73_measure();
            ov_upgrade_measure();
            g_ov_game = G;
            g_ov_k = std::max(0.5f, std::min(pw / ov::BASE_W, ph / ov::BASE_H)) * ov::ZOOM;
            OvLayout L = ov_layout(G, g_ov_k, g_ov_data);
            g_ov_hand_sw = L.hand_sw;
            for (int id = 0; id < OVP_COUNT; ++id) if (L.show[id]) { g_ov[id].rc = L.rc[id]; ov_paint(id); }   // 预热
            if (state.compare(0, 5, L"card:") == 0) {            // card:<卡牌 id>[#段号]：在对方牌库旁打开指定卡牌的详情
                std::string a = narrow(state.substr(5));
                size_t h = a.find('#');
                g_ov_detail.assign(1, OvItem{a.substr(0, h)});
                g_ov_det_stage = h != std::string::npos ? atoi(a.c_str() + h + 1) : 0;
                g_ov_det_from = OVP_OPP;
                g_ov_det_ax = (g_ov[OVP_OPP].rc.left - G.left) / g_ov_k; g_ov_det_ay = 200;
                ov_detail_measure();
                L = ov_layout(G, g_ov_k, g_ov_data);
                for (int id = 0; id < OVP_COUNT; ++id) if (L.show[id]) { g_ov[id].rc = L.rc[id]; ov_paint(id); }
            }
            if (state == L"detail" || state == L"detail-hand") {   // 模拟点击：对方牌库最后一行 / 手牌条最后一个卡位
                const int from = state == L"detail" ? OVP_OPP : OVP_HAND;
                if (!g_ov[from].clicks.empty()) {
                    const Gdiplus::RectF r = g_ov[from].clicks.back().rc;
                    ov_click_apply(from, Gdiplus::PointF(r.X + r.Width / 2, r.Y + r.Height / 2));
                }
                L = ov_layout(G, g_ov_k, g_ov_data);
                for (int id = 0; id < OVP_COUNT; ++id) if (L.show[id]) { g_ov[id].rc = L.rc[id]; ov_paint(id); }
            }
            LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
            const int N = 10;
            for (int r = 0; r < N; ++r)
                for (int id = 0; id < OVP_COUNT; ++id) if (L.show[id]) ov_paint(id);
            QueryPerformanceCounter(&b);
            double ms = (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart / N;
            {
                Gdiplus::Graphics cg(&canvas);
                for (int id = 0; id < OVP_COUNT; ++id) {
                    if (!L.show[id]) continue;
                    const OvWin& p = g_ov[id];
                    Gdiplus::Bitmap layer(p.bw, p.bh, p.bw * 4, PixelFormat32bppPARGB, (BYTE*)p.bits);
                    cg.DrawImage(&layer, (INT)p.rc.left, (INT)p.rc.top, p.bw, p.bh);
                }
            }
            bool ok = save_png(canvas, out);
            printf("render-overlay-png: %s (%dx%d, %ls), windows draw %.1f ms/frame\n", ok ? "ok" : "failed", pw, ph,
                   state.c_str(), ms);
            for (int id = 0; id < OVP_COUNT; ++id)
                if (L.show[id]) printf("  %ls: %ldx%ld at (%ld,%ld)\n", OV_KEY[id], L.rc[id].right - L.rc[id].left,
                                       L.rc[id].bottom - L.rc[id].top, L.rc[id].left, L.rc[id].top);
            return ok ? 0 : 1;
        }

    // --arena-test：竞技场页的真实交互：隐藏的主窗口（wndproc）+ 窗口消息（点击 / 输入 / 按键 / 滚轮），每步前离屏重绘
    //   以重建按钮，逐项检查后退出。评分方案读写在临时目录里（%TEMP%\kardstip_arena_test_<pid>，结束时删掉），
    //   不碰本地的 live / assets
    for (int i = 1; i < argc; ++i)
        if (wcscmp(argv[i], L"--arena-test") == 0) {
            setvbuf(stdout, nullptr, _IONBF, 0);              // 不缓冲：中途崩溃时也能看到做到了哪一步
            wchar_t tmpd[MAX_PATH];
            GetTempPathW(MAX_PATH, tmpd);
            const std::wstring troot = std::wstring(tmpd) + L"kardstip_arena_test_" + std::to_wstring(GetCurrentProcessId());
            CreateDirectoryW(troot.c_str(), nullptr);
            g_live_dir = troot + L"\\live";
            g_arena_builtin_dir = troot + L"\\builtin";
            g_arena_persist = true;
            g_arena_recycle = false;
            CreateDirectoryW(g_arena_builtin_dir.c_str(), nullptr);
            const std::string bi_card = kDraftPool[0].id;                 // 内置方案“推荐”：给卡池第一张卡 9 分
            const std::string bi_text = "{\"cards\": [{\"id\": \"" + bi_card + "\", \"ratings\": [{\"rating\": 9}]}]}";
            write_file_atomic(g_arena_builtin_dir + L"\\推荐.json", bi_text);
            arena_load();
            WNDCLASSW wc{};
            wc.lpfnWndProc = wndproc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"KardsTipArenaTest";
            RegisterClassW(&wc);
            HWND hw = CreateWindowW(wc.lpszClassName, L"", WS_POPUP, 0, 0, 1180, 820, nullptr, nullptr, wc.hInstance, nullptr);
            g_hwnd = hw;
            g_scale = 1.0f;                                         // 逻辑坐标 = 客户区像素
            RECT rc{0, 0, 1180, 820};
            HDC screen = GetDC(nullptr);
            HDC mem = CreateCompatibleDC(screen);
            BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = rc.right;
            bi.bmiHeader.biHeight = -rc.bottom; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
            void* bits = nullptr;
            HBITMAP hb = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            SelectObject(mem, hb);
            int fails = 0;
            auto check = [&](bool c, const char* what) { printf("  %s  %s\n", c ? "PASS" : "FAIL", what); fails += !c; };
            auto paint = [&] { draw(mem, rc); };
            auto press = [&](int id) {                              // 点按钮中心；找不到按钮返回 false
                paint();
                for (const auto& b : g_buttons)
                    if (b.id == id) {
                        SendMessageW(hw, WM_LBUTTONUP, 0, MAKELPARAM((int)(b.rc.X + b.rc.Width / 2), (int)(b.rc.Y + b.rc.Height / 2)));
                        paint();
                        return true;
                    }
                return false;
            };
            auto type = [&](const wchar_t* s) { for (; *s; ++s) SendMessageW(hw, WM_CHAR, *s, 0); paint(); };
            auto key = [&](WPARAM vk) { SendMessageW(hw, WM_KEYDOWN, vk, 0); paint(); };
            auto rg = [&]() -> std::vector<ArenaRange> { auto it = g_arena.find(g_ar_sel); return it == g_arena.end() ? std::vector<ArenaRange>() : it->second; };

            check(press(BTN_PAGE0 + PAGE_ARENA) && g_page == PAGE_ARENA, "sidebar: third page opens the arena page");
            check(g_ar_list.size() == ar_cards().size() && ar_cards().size() > 900, "list: whole draft pool shown");
            g_arena_quick = false;
            check(press(BTN_AR_RAR0 + 1) && press(BTN_AR_ROW0) && g_ar_sel == g_ar_list[0] && arena_max_copies(g_ar_sel) == 4,
                  "list: clicking a row selects the card (standard)");
            const std::string first = g_ar_sel;
            check(press(BTN_AR_ADD) && rg().size() == 1 && g_ar_edit.field == AF_RATING && g_ar_edit.buf.empty(),
                  "add range: [1,1], focus goes to its rating");
            type(L"7.5"); key(VK_RETURN);
            check(rg().size() == 1 && rg()[0].lo == 1 && rg()[0].hi == 1 && rg()[0].rating == 7.5 && g_ar_edit.field == AF_NONE,
                  "type rating + Enter -> saved");
            check(press(BTN_AR_ADD) && rg().size() == 2 && rg()[1].lo == 2 && rg()[1].hi == 2, "second range starts after the first");
            type(L"\xFF15"); key(VK_TAB);                            // 全角 5；最后一个输入框 Tab -> 结束
            check(rg()[1].rating == 5 && g_ar_edit.field == AF_NONE, "full-width digit accepted; Tab on the last field ends editing");
            check(press(BTN_AR_FIELD0 + 1 * 3 + 1) && g_ar_edit.field == AF_HI && g_ar_edit.buf == L"2", "click 'to' field -> editing");
            type(L"\b3x");                                // 字母被忽略
            check(press(BTN_AR_FIELD0 + 0 * 3 + 2) && rg()[1].hi == 3 && g_ar_edit.field == AF_RATING,
                  "click another field commits (letters ignored): range 2~3");
            type(L"9"); key(VK_ESCAPE);
            check(rg()[0].rating == 7.5 && g_ar_edit.field == AF_NONE, "Esc cancels the edit");
            check(press(BTN_AR_FIELD0 + 1 * 3 + 0), "edit 'from' field of row 2");
            type(L"\b1"); key(VK_RETURN);
            check(rg().size() == 2 && rg()[1].lo == 1 && !arena_overlap(rg()).empty(), "overlapping ranges kept and flagged");
            check(press(BTN_AR_FIELD0 + 0 * 3 + 1), "edit 'to' field of row 1");
            type(L"\b0"); key(VK_TAB);                    // 0 -> 1（下限 1）；Tab -> 本行评分
            check(rg()[0].lo == 1 && rg()[0].hi == 1 && g_ar_edit.field == AF_RATING && g_ar_edit.row == 0,
                  "count clamped to 1; Tab moves to the rating of the same range");
            key(VK_ESCAPE);
            check(press(BTN_AR_FIELD0 + 1 * 3 + 1), "edit 'to' field of row 2 again");
            type(L"\b\b9"); key(VK_RETURN);
            check(rg()[1].hi == 4 && g_arena_msg_err, "standard card: 9 copies clamped to 4, user told why");
            check(press(BTN_AR_DEL0 + 1) && rg().size() == 1 && rg()[0].rating == 7.5, "delete a range");
            check(press(BTN_AR_RAR0 + 5) && g_ar_list.size() == 10
                  && std::all_of(g_ar_list.begin(), g_ar_list.end(), [](const std::string& id) { return arena_is_nation(id); }),
                  "filter: HQ shows only the 10 nation rows");
            press(BTN_AR_RAR0);                                       // 去掉稀有度筛选
            {
                const size_t k0 = (size_t)(std::find(g_ar_list.begin(), g_ar_list.end(), first) - g_ar_list.begin());
                key(VK_DOWN);
                check(k0 + 1 < g_ar_list.size() && g_ar_sel == g_ar_list[k0 + 1], "Down arrow selects the next card");
            }
            check(press(BTN_AR_PREV) && g_ar_sel == first, "previous-card button");
            {
                SendMessageW(hw, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)(-WHEEL_DELTA)), MAKELPARAM(400, 600));
                paint();
                check(g_scroll[PNL_ARENA].off > 0 && g_scroll[PNL_MY_DECK].off == 0, "wheel scrolls the arena list, not a hidden live panel");
            }
            check(press(BTN_AR_RATED0 + 1) && g_ar_list.size() == 1 && g_ar_list[0] == first, "filter: rated only");
            check(press(BTN_AR_RATED0 + 2) && std::find(g_ar_list.begin(), g_ar_list.end(), first) == g_ar_list.end(), "filter: unrated only");
            press(BTN_AR_RATED0);
            check(press(BTN_AR_NAT0 + 8) && !g_ar_list.empty()
                  && std::all_of(g_ar_list.begin(), g_ar_list.end(), [](const std::string& id) { return arena_is_nation(id) ? arena_nation_of_id(id) == 8 : (draft_of(id)->nations & (1 << 8)) != 0; }),
                  "filter: nation (Poland)");
            check(press(BTN_AR_RAR0 + 2) && !g_ar_list.empty()
                  && std::all_of(g_ar_list.begin(), g_ar_list.end(), [](const std::string& id) { return draft_of(id)->rarity == 2 && (draft_of(id)->nations & (1 << 8)); }),
                  "filter: nation + rarity (Polish limited)");
            press(BTN_AR_NAT0); press(BTN_AR_RAR0);
            check(press(BTN_AR_SEARCH) && g_ar_edit.field == AF_SEARCH, "search box takes focus");
            type(L"\x864E\x5F0F");                                    // “虎式”
            check(!g_ar_list.empty() && g_ar_list.size() < 10
                  && std::all_of(g_ar_list.begin(), g_ar_list.end(), [](const std::string& id) { return zh_of(id).find("\xE8\x99\x8E\xE5\xBC\x8F") != std::string::npos; }),
                  "search filters by Chinese name while typing");
            check(press(BTN_AR_SEARCH_CLR) && g_ar_search.empty() && g_ar_list.size() == ar_cards().size(), "clear search");
            {   // 国家评分：每个国家一行（排在该国卡牌前），只有一个分
                const auto at = std::find(g_ar_list.begin(), g_ar_list.end(), arena_nation_id(4));
                const int row = (int)(at - g_ar_list.begin());
                check(at != g_ar_list.end() && at + 1 != g_ar_list.end() && !arena_is_nation(*(at + 1)) && (draft_of(*(at + 1))->nations & (1 << 4)),
                      "nation rating row listed before that nation's cards");
                // 行可能在可视区外：先用键盘把选中移到它（↓ 从上一行）
                g_ar_sel = row > 0 ? g_ar_list[(size_t)row - 1] : g_ar_list[0];
                key(VK_DOWN);
                check(g_ar_sel == arena_nation_id(4) && arena_max_copies(g_ar_sel) == 1, "nation row selectable, limit 1");
                check(press(BTN_AR_ADD) && rg().size() == 1 && rg()[0].lo == 1 && rg()[0].hi == 1, "nation rating: one range [1, 1]");
                type(L"8"); key(VK_RETURN);
                check(g_arena.count(arena_nation_id(4)) && g_arena[arena_nation_id(4)][0].rating == 8, "nation rating saved");
                std::string text;
                check(read_file(arena_file(), text) && text.find("{\"nation\": \"soviet\", \"name\": \"\xE8\x8B\x8F\xE8\x81\x94\", \"rating\": 8}") != std::string::npos,
                      "nation rating written to the nations section of the rating file");
            }
            {   // 导入：合并只覆盖文件里有评分的卡；替换先清空
                wchar_t tmp[MAX_PATH];
                GetTempPathW(MAX_PATH, tmp);
                std::wstring path = std::wstring(tmp) + L"kardstip_arena_test.json";
                std::string other;                                   // 另一张卡（至少能选 2 张）
                for (const auto& id : g_ar_list) if (id != first && arena_max_copies(id) >= 2) { other = id; break; }
                std::string body = "{\"cards\": [{\"id\": \"" + other + "\", \"ratings\": [{\"range\": [1, 2], \"rating\": 4}]},"
                                   " {\"id\": \"" + first + "\", \"ratings\": []}]}";
                write_file_atomic(path, body);
                arena_import(path, false);
                check(g_arena.count(first) && g_arena[first][0].rating == 7.5 && g_arena.count(other) && g_arena[other][0].hi == 2
                      && !g_arena_msg_err, "import (merge): new card added, empty ratings in the file keep the local ones");
                arena_import(path, true);
                check(!g_arena.count(first) && g_arena.size() == 1, "import (replace): local ratings replaced");
                write_file_atomic(path, "{\"cards\": [");
                arena_import(path, true);
                check(g_arena.size() == 1 && g_arena_msg_err, "import of a broken file changes nothing and reports the error");
                DeleteFileW(path.c_str());
            }
            ar_select(g_arena.empty() ? g_ar_list[2] : g_arena.begin()->first);
            check(press(BTN_AR_CLEAR) && g_arena.empty(), "clear the selected card's ratings");
            {   // 精英卡：只能有第 1 张
                press(BTN_AR_RAR0 + 4);
                check(press(BTN_AR_ROW0) && arena_max_copies(g_ar_sel) == 1 && press(BTN_AR_ADD) && rg().size() == 1, "elite card: first range [1,1]");
                type(L"4"); key(VK_RETURN);
                check(press(BTN_AR_ADD) && rg().size() == 1 && g_arena_msg_err, "elite card: no second range (at most 1 copy)");
                press(BTN_AR_CLEAR);
            }
            {   // 快速评分：选中即输入，Enter 保存并跳下一张，空 Enter 跳过，旧的分区间评分被替换
                const std::string e0 = g_ar_list[0], e1 = g_ar_list[1], e2 = g_ar_list[2];
                g_arena[e2] = {{1, 1, 2}};
                check(press(BTN_AR_QUICK) && g_arena_quick && press(BTN_AR_ROW0) && g_ar_sel == e0 && g_ar_edit.field == AF_QUICK,
                      "quick mode: switch on; selecting a card focuses the rating box");
                type(L"8.5"); key(VK_RETURN);
                check(g_arena[e0].size() == 1 && g_arena[e0][0].lo == 1 && g_arena[e0][0].hi == 1 && g_arena[e0][0].rating == 8.5
                      && g_ar_sel == e1 && g_ar_edit.field == AF_QUICK, "quick mode: Enter saves [1, limit] and moves to the next card");
                key(VK_RETURN);
                check(!g_arena.count(e1) && g_ar_sel == e2, "quick mode: empty Enter skips the card");
                type(L"3"); key(VK_TAB);
                check(g_arena[e2].size() == 1 && g_arena[e2][0].rating == 3 && arena_is_flat(g_arena[e2], 1),
                      "quick mode: replaces a card's per-copy ranges");
                key(VK_UP);
                check(g_ar_sel == e2 && g_ar_edit.field == AF_QUICK, "quick mode: Up goes back");
                key(VK_ESCAPE);
                check(g_ar_edit.field == AF_NONE && press(BTN_AR_QUICK_FIELD) && g_ar_edit.field == AF_QUICK, "quick mode: Esc ends input; click the box to resume");
                check(press(BTN_AR_QUICK) && !g_arena_quick && g_ar_edit.field == AF_NONE, "quick mode: switch off");
                g_arena.clear();
                press(BTN_AR_RAR0);
            }
            {   // ---- 评分方案：新建 / 切换 / 复制 / 改名 / 删除 / 内置只读 / 记住当前方案 / 旧文件迁移
                auto set_idx = [](const std::wstring& n, bool b) {
                    for (size_t k = 0; k < g_arena_sets.size(); ++k) if (g_arena_sets[k].name == n && g_arena_sets[k].builtin == b) return (int)k;
                    return -1;
                };
                auto user_file = [](const std::wstring& n) { return file_exists(arena_set_path(n, false)); };
                auto clear_name = [&] { for (int k = 0; k < 40; ++k) SendMessageW(hw, WM_CHAR, 8, 0); };
                const std::string c0 = ar_cards()[0].id, c1 = ar_cards()[1].id;
                g_arena_quick = false;
                check(g_arena_set == L"默认" && !g_arena_set_builtin && set_idx(L"默认", false) == 0 && set_idx(L"推荐", true) == 1,
                      "sets: fresh start -> user set \"默认\", built-in set listed after it");
                ar_select(c0);
                check(press(BTN_AR_ADD), "sets: rate a card in \"默认\"");
                type(L"7"); key(VK_RETURN);
                check(user_file(L"默认") && g_arena.count(c0), "sets: \"默认\" saved to live\\arena\\默认.json");
                check(press(BTN_AR_SET_NEW) && g_ar_name_op == AN_NEW && g_ar_edit.field == AF_SETNAME && g_ar_name_buf == L"新方案",
                      "new set: name box focused, prefilled");
                clear_name(); type(L"测试"); key(VK_RETURN);
                check(g_arena_set == L"测试" && g_arena.empty() && user_file(L"测试") && g_ar_name_op == AN_NONE && set_idx(L"测试", false) >= 0,
                      "new set: created empty, switched to it, file written");
                check(press(BTN_AR_SET0 + set_idx(L"默认", false)) && g_arena_set == L"默认" && g_arena.count(c0) && g_arena[c0][0].rating == 7,
                      "switch set: ratings of \"默认\" back");
                check(press(BTN_AR_SET_NEW), "new set again");
                clear_name(); type(L"测试"); key(VK_RETURN);
                check(g_ar_name_op == AN_NEW && g_arena_msg_err && g_arena_set == L"默认", "new set: duplicate name refused, box stays open");
                clear_name(); type(L"a/b"); press(BTN_AR_NAME_OK);
                check(g_ar_name_op == AN_NEW && g_arena_msg_err && !user_file(L"a/b"), "new set: illegal file name refused (click OK)");
                key(VK_ESCAPE);
                check(g_ar_name_op == AN_NONE && g_ar_edit.field == AF_NONE, "new set: Esc cancels");
                check(press(BTN_AR_SET_COPY) && g_ar_name_buf == L"默认 副本", "copy set: name prefilled");
                key(VK_RETURN);
                check(g_arena_set == L"默认 副本" && g_arena.count(c0) && user_file(L"默认 副本") && user_file(L"默认"),
                      "copy set: copy has the same ratings, original kept");
                check(press(BTN_AR_SET_RENAME) && g_ar_name_buf == L"默认 副本", "rename: current name prefilled");
                clear_name(); type(L"改名后"); press(BTN_AR_NAME_OK);
                check(g_arena_set == L"改名后" && user_file(L"改名后") && !user_file(L"默认 副本") && set_idx(L"默认 副本", false) < 0,
                      "rename: file renamed, list updated (click OK)");
                check(press(BTN_AR_SET0 + set_idx(L"推荐", true)) && g_arena_set_builtin && g_arena.count(bi_card)
                      && g_arena[bi_card][0].rating == 9 && arena_is_flat(g_arena[bi_card], arena_max_copies(bi_card)),
                      "built-in set: switch, ratings from assets (rating without range)");
                {
                    std::string before;
                    read_file(arena_file(), before);
                    ar_select(c1);
                    const bool add = press(BTN_AR_ADD);                   // 只读：不画“添加区间”
                    SendMessageW(hw, WM_KEYDOWN, VK_RETURN, 0);
                    arena_import(L"nothing.json", false);
                    std::string after;
                    read_file(arena_file(), after);
                    check(!add && !g_arena.count(c1) && before == after && g_arena_msg_err, "built-in set: read-only (no add, no import, file untouched)");
                    g_arena_quick = true;
                    ar_select(c1);
                    check(g_ar_edit.field == AF_NONE, "built-in set: quick rating does not open the input box");
                    g_arena_quick = false;
                }
                check(press(BTN_AR_SET_COPY) && g_ar_name_buf == L"推荐", "copy built-in: prefilled with its name (free among user sets)");
                key(VK_RETURN);
                check(!g_arena_set_builtin && g_arena_set == L"推荐" && g_arena.count(bi_card) && user_file(L"推荐"),
                      "copy built-in: editable user set with its ratings");
                check(arena_delete_set() && !user_file(L"推荐") && set_idx(L"推荐", false) < 0 && !g_arena_set_builtin
                      && set_idx(g_arena_set, false) >= 0, "delete set: file gone, switched to another user set");
                press(BTN_AR_SET0 + set_idx(L"测试", false));
                arena_load();                                             // 重启：记住当前方案
                check(g_arena_set == L"测试" && !g_arena_set_builtin, "restart: current set remembered (live\\arena.ini)");
                arena_create_set(L"\xD55C\xAE00 \x65B9\x6848", {});        // “한글 方案”：韩文不在 GBK 里，ANSI ini 存不下
                arena_load();
                check(g_arena_set == L"\xD55C\xAE00 \x65B9\x6848", "restart: set name outside the ANSI code page remembered (UTF-8 ini)");
                {   // 旧版单文件 → “默认”
                    const std::wstring live2 = troot + L"\\live2";
                    CreateDirectoryW(live2.c_str(), nullptr);
                    write_file_atomic(live2 + L"\\arena_ratings.json", "{\"cards\": [{\"id\": \"" + c0 + "\", \"ratings\": [{\"range\": [1, 1], \"rating\": 4}]}]}");
                    g_live_dir = live2;
                    arena_load();
                    check(g_arena_set == L"默认" && g_arena.count(c0) && g_arena[c0][0].rating == 4 && file_exists(live2 + L"\\arena\\默认.json")
                          && !file_exists(live2 + L"\\arena_ratings.json"), "migration: old live\\arena_ratings.json becomes set \"默认\"");
                }
                g_arena.clear();
            }
            {   // 对局记录页：读临时目录里的两局记录，新的在前；点第二行选中
                const std::wstring md = g_live_dir + L"\\matches";
                CreateDirectoryW(g_live_dir.c_str(), nullptr);
                CreateDirectoryW(md.c_str(), nullptr);
                auto put = [&](const wchar_t* fn, const char* body) {
                    std::ofstream f(md + L"\\" + fn, std::ios::binary); f << body;
                };
                put(L"20261101-100000.jsonl", "{\"type\":\"header\",\"schema\":2,\"start\":\"2026-11-01T10:00:00\",\"first\":\"me\"}\n"
                                               "{\"type\":\"footer\",\"t\":60,\"reason\":\"finished\",\"last_turn\":5,\"result\":\"loss\",\"end\":\"hq_destroyed\"}\n");
                put(L"20261102-100000.jsonl", "{\"type\":\"header\",\"schema\":2,\"start\":\"2026-11-02T10:00:00\",\"first\":\"opp\"}\n"
                                               "{\"type\":\"footer\",\"t\":90,\"reason\":\"finished\",\"last_turn\":7,\"result\":\"win\",\"end\":\"hq_destroyed\"}\n");
                put(L"notes.jsonl", "hello\n");
                check(press(BTN_PAGE0 + PAGE_HISTORY) && g_page == PAGE_HISTORY, "sidebar: fourth page opens match history");
                check(g_hist.size() == 2 && g_hist[0].file == L"20261102-100000.jsonl" && g_hist_sel == g_hist[0].file
                      && g_hist[0].result == "win", "history: records listed newest first, newest selected, non-records skipped");
                check(press(BTN_HI_ROW0 + 1) && g_hist_sel == L"20261101-100000.jsonl", "history: clicking a row selects that match");
            }
            check(press(BTN_PAGE0 + PAGE_LIVE) && g_page == PAGE_LIVE, "back to the live page");
            {   // 删掉临时目录
                std::wstring dbl = troot + L'\0';
                SHFILEOPSTRUCTW op{};
                op.wFunc = FO_DELETE;
                op.pFrom = dbl.c_str();
                op.fFlags = FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
                SHFileOperationW(&op);
            }
            DestroyWindow(hw);
            printf("arena-test: %s (%d failed)\n", fails ? "FAIL" : "PASS", fails);
            return fails ? 1 : 0;
        }

    // --overlay-test [截图.png]：在主显示器上用演示数据真实显示三个悬浮窗，模拟操作（拖动移动 / 拖底边调高 /
    //   最小高度 / 双击复位 / 退出对局），逐项检查后退出（约 1 秒）。不读写 overlay.ini
    for (int i = 1; i < argc; ++i)
        if (wcscmp(argv[i], L"--overlay-test") == 0) {
            SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            g_demo = true;
            g_overlay_on = true;
            g_ov_persist = false;
            fill_demo();
            overlay_create(GetModuleHandleW(nullptr));
            for (auto& p : g_ov) { p.fx = p.fy = p.fh = -1; p.scroll = 0; p.enabled = true; p.minimized = false; }   // 忽略已保存的布局与开关
            auto pump = [](int n) {
                for (int t = 0; t < n; ++t) {
                    MSG m;
                    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
                    Sleep(15);
                }
            };
            overlay_tick(true);
            pump(20);
            int fails = 0;
            auto check = [&](bool c, const char* what) { printf("  %s  %s\n", c ? "PASS" : "FAIL", what); fails += !c; };
            const RECT G = g_ov_game;
            const float k = g_ov_k;
            OvWin &hand = g_ov[OVP_HAND], &my = g_ov[OVP_MY], &opp = g_ov[OVP_OPP];
            auto W = [](const RECT& r) { return r.right - r.left; };
            auto H = [](const RECT& r) { return r.bottom - r.top; };
            auto send = [](int id, UINT m, int x, int y) { SendMessageW(g_ov[id].hwnd, m, MK_LBUTTON, MAKELPARAM(x, y)); };
            printf("overlay-test: target %ldx%ld, scale %.3f\n", W(G), H(G), k);

            // 1) 默认布局
            bool styles = true;
            for (int w = 0; w < OVP_SAVED; ++w) {
                const OvWin& p = g_ov[w];
                if ((w == OVP_UPRISING && !g_ov_data.up.relevant) || (w == OVP_D73_MY && !g_ov_data.dr[0].relevant)
                    || (w == OVP_D73_OPP && !g_ov_data.dr[1].relevant) || (w == OVP_LAST_MY && !g_ov_data.last[0].relevant)
                    || (w == OVP_LAST_OPP && !g_ov_data.last[1].relevant) || (w == OVP_UPGRADE && !g_ov_data.upg.relevant)
                    || (w == OVP_COUNTER && !g_ov_data.cm.relevant)
                    || w == OVP_DRAFT) {   // 只在相关时显示的窗（选牌提示只在不在对局时）
                    styles = styles && !IsWindowVisible(p.hwnd);
                    continue;
                }
                LONG_PTR ex = GetWindowLongPtrW(p.hwnd, GWL_EXSTYLE);
                styles = styles && IsWindowVisible(p.hwnd) && (ex & WS_EX_LAYERED) && (ex & WS_EX_NOACTIVATE) &&
                         (ex & WS_EX_TOPMOST) && !(ex & WS_EX_TRANSPARENT);
            }
            check(styles, "windows visible: layered, topmost, no-activate, accept mouse");
            {   // 炸槽计数在左上；场攻贴在各自牌库窗下方（我方左对齐、对方右对齐）
                const OvWin& sl = g_ov[OVP_SLOTS]; const OvWin& am = g_ov[OVP_ATK_MY]; const OvWin& ao = g_ov[OVP_ATK_OPP];
                const OvWin& md = g_ov[OVP_MY]; const OvWin& od = g_ov[OVP_OPP];
                check(sl.rc.left - G.left < W(G) / 4 && sl.rc.top - G.top < H(G) / 8 && sl.rc.bottom <= md.rc.top,
                      "slot counter: own window, top-left above my deck");
                check(am.rc.left == md.rc.left && am.rc.top >= md.rc.bottom && ao.rc.right == od.rc.right && ao.rc.top >= od.rc.bottom,
                      "board attack: own windows under each deck window");
                check(g_ov_data.my_counts.empty() && g_ov_data.opp_counts.size() == 1, "deck windows keep only the ally count");
                const OvWin& fm = g_ov[OVP_FAT_MY]; const OvWin& fo = g_ov[OVP_FAT_OPP];
                check(fm.rc.left == am.rc.left && fm.rc.top >= am.rc.bottom && fo.rc.right == ao.rc.right && fo.rc.top >= ao.rc.bottom,
                      "fatigue: own windows under each board-attack pill");
                const OvWin& up = g_ov[OVP_UPRISING]; const OvWin& d7 = g_ov[OVP_D73_MY];
                check(g_ov_data.up.relevant && g_ov_data.dr[0].relevant && !g_ov_data.dr[1].relevant
                      && up.rc.left >= md.rc.right && d7.rc.left == up.rc.left && d7.rc.top >= up.rc.bottom,
                      "uprising / 73rd: own windows right of my deck, stacked; opp 73rd hidden when not relevant");
                const OvWin& lm = g_ov[OVP_LAST_MY]; const OvWin& lo = g_ov[OVP_LAST_OPP]; const OvWin& ug = g_ov[OVP_UPGRADE];
                check(g_ov_data.last[0].relevant && g_ov_data.last[1].relevant && lm.rc.left == up.rc.left && lm.rc.top >= d7.rc.bottom
                      && lo.rc.right <= od.rc.left && lo.rc.top == od.rc.top,
                      "last dead: own windows, mine under the 73rd window, opp left of opp deck");
                check(g_ov_data.upg.relevant && ug.rc.left == up.rc.left && ug.rc.top >= lm.rc.bottom && ug.rc.bottom <= G.bottom,
                      "ural / red banner: own window under last-dead, fits on screen");
                const OvWin& gm = g_ov[OVP_GRAVE_MY]; const OvWin& go = g_ov[OVP_GRAVE_OPP];
                check(g_ov_data.grave[0].total > 0 && g_ov_data.grave[1].total > 0 && gm.shown && go.shown
                      && gm.rc.left == up.rc.left && gm.rc.top >= ug.rc.bottom && gm.rc.bottom <= G.bottom && H(gm.rc) >= lround(ov::MIN_H * k) - 1
                      && go.rc.right <= od.rc.left && go.rc.top >= lo.rc.bottom && go.rc.bottom <= G.bottom,
                      "grave: own windows (mine / opp) at the bottom of each column, fit on screen");
                check(!g_ov_data.grave[0].auras.empty() && !g_ov_data.grave[1].auras.empty(), "grave: active auras listed (demo)");
                auto has_sec = [](const std::vector<OvRow>& rows, const wchar_t* t) {
                    for (const auto& r : rows) if (r.kind == OvRow::SECTION && r.name == t) return true;
                    return false;
                };
                check(has_sec(g_ov_data.opp_rows, L"牌库情报 · 曾在对方牌库"), "opp deck intel: a section inside the opp deck window");
                const OvWin& cm = g_ov[OVP_COUNTER];
                check(g_ov_data.cm.relevant && cm.shown && cm.rc.right <= od.rc.left && cm.rc.top >= lo.rc.bottom
                      && go.rc.top >= cm.rc.bottom && cm.rc.bottom <= G.bottom,
                      "counter hint: own window in the opp column, under last-dead, above the grave");
            }
            const LONG margin = lround(ov::SIDE_MARGIN * k);
            check(std::abs(my.rc.left - G.left - margin) <= 1 && H(my.rc) < H(G), "my deck: floating window, default at left");
            check(std::abs(G.right - opp.rc.right - margin) <= 1 && H(opp.rc) < H(G), "opp deck: floating window, default at right");
            check(std::abs((hand.rc.left + hand.rc.right) / 2 - (G.left + G.right) / 2) <= 2 && hand.rc.top - G.top <= (LONG)(12 * k),
                  "opp hand strip: top center");
            POINT mid{(G.left + G.right) / 2, (G.top + G.bottom) / 2};
            check(ov_id_of(WindowFromPoint(mid)) < 0, "board center not covered");
            check(load_card_art("card_unit_panzer_iii_f") != nullptr, "card art assets found");
            // 截图（CAPTUREBLT 含分层窗口）：手牌条上边距处应为面板暗色 → 系统确实合成了悬浮窗
            std::vector<uint32_t> shot((size_t)W(G) * H(G));
            {
                HDC screen = GetDC(nullptr);
                HDC mem = CreateCompatibleDC(screen);
                BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = W(G);
                bi.bmiHeader.biHeight = -H(G); bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
                void* bits = nullptr;
                HBITMAP hb = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
                HGDIOBJ o = SelectObject(mem, hb);
                BitBlt(mem, 0, 0, W(G), H(G), screen, G.left, G.top, SRCCOPY | CAPTUREBLT);
                memcpy(shot.data(), bits, shot.size() * 4);
                SelectObject(mem, o); DeleteObject(hb); DeleteDC(mem); ReleaseDC(nullptr, screen);
                uint32_t px = shot[(size_t)(hand.rc.top - G.top + (int)(4 * k)) * W(G) + (hand.rc.left - G.left + (int)(40 * k))];
                check(((px >> 16) & 0xFF) < 0x50 && ((px >> 8) & 0xFF) < 0x50 && (px & 0xFF) < 0x50, "composited on screen");
                if (i + 1 < argc && wcsncmp(argv[i + 1], L"--", 2) != 0) {
                    Gdiplus::Bitmap png(W(G), H(G), W(G) * 4, PixelFormat32bppRGB, (BYTE*)shot.data());
                    save_png(png, argv[i + 1]);
                }
            }
            // 2) 拖动我方牌库标题 → 移到放下的位置，高度不变
            const RECT r0 = my.rc;
            const int gx = (int)(60 * k), gy = (int)(20 * k);
            send(OVP_MY, WM_LBUTTONDOWN, gx, gy);
            send(OVP_MY, WM_MOUSEMOVE, gx + 400, gy + 150);
            send(OVP_MY, WM_LBUTTONUP, gx, gy);
            pump(3);
            check(std::abs(my.rc.left - (r0.left + 400)) <= 2 && std::abs(my.rc.top - (r0.top + 150)) <= 2 &&
                  std::abs(H(my.rc) - H(r0)) <= 2, "drag header -> moves to drop point, height unchanged");
            // 3) 拖动底边 → 任意调高；位置不变
            {
                const RECT r1 = my.rc;
                const int bx = W(r1) / 2, by = H(r1) - (int)(4 * k);           // 底边调高区
                send(OVP_MY, WM_LBUTTONDOWN, bx, by);
                send(OVP_MY, WM_MOUSEMOVE, bx, by + 260);
                send(OVP_MY, WM_LBUTTONUP, bx, by + 260);
                pump(3);
                check(std::abs(H(my.rc) - (H(r1) + 260)) <= 2 && my.rc.left == r1.left && my.rc.top == r1.top && my.fh > 0,
                      "drag bottom edge -> taller by the drag distance, position kept");
                const RECT r2 = my.rc;
                const int by2 = H(r2) - (int)(4 * k);
                send(OVP_MY, WM_LBUTTONDOWN, bx, by2);
                send(OVP_MY, WM_MOUSEMOVE, bx, by2 - 5000);
                send(OVP_MY, WM_LBUTTONUP, bx, by2 - 5000);
                pump(3);
                check(std::abs(H(my.rc) - lround(ov::MIN_H * k)) <= 2, "shrink stops at minimum height");
                bool scrollable = my.content > my.view;
                float s0 = my.scroll;
                SendMessageW(my.hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)(-WHEEL_DELTA)), 0);
                check(scrollable && my.scroll > s0, "short window -> list scrolls with the wheel");
                // 滚动条：拖滑块到底 = 滚到底；点轨道顶端 = 回到顶
                bool bar = !my.sbar.IsEmptyArea();
                if (bar) {
                    const int tx = (int)((my.thumb.X + my.thumb.Width / 2) * k), ty = (int)((my.thumb.Y + 2) * k);
                    send(OVP_MY, WM_LBUTTONDOWN, tx, ty);
                    send(OVP_MY, WM_MOUSEMOVE, tx, ty + 5000);
                    send(OVP_MY, WM_LBUTTONUP, tx, ty + 5000);
                    pump(2);
                }
                bool at_end = bar && std::abs(my.scroll - (my.content - my.view)) < 1;
                if (bar) {
                    send(OVP_MY, WM_LBUTTONDOWN, (int)((my.sbar.X + my.sbar.Width / 2) * k), (int)((my.sbar.Y + 1) * k));
                    send(OVP_MY, WM_LBUTTONUP, (int)((my.sbar.X + my.sbar.Width / 2) * k), (int)((my.sbar.Y + 1) * k));
                    pump(2);
                }
                check(at_end && my.scroll < 1 && g_ov_sdrag < 0, "scrollbar: drag thumb to the end, click track top -> back to top");
            }
            // 4) 双击标题 → 恢复默认位置与高度
            send(OVP_MY, WM_LBUTTONDBLCLK, gx, gy);
            pump(3);
            check(my.fx < 0 && my.fh < 0 && my.rc.left == r0.left && my.rc.top == r0.top && H(my.rc) == H(r0),
                  "double-click header -> default position and height");
            // 5) 拖动手牌条 → 双击复位
            {
                const RECT h0 = hand.rc;
                const int hx = (int)(30 * k), hy = (int)(30 * k);
                send(OVP_HAND, WM_LBUTTONDOWN, hx, hy);
                send(OVP_HAND, WM_MOUSEMOVE, hx - 300, hy + 500);
                send(OVP_HAND, WM_LBUTTONUP, hx, hy);
                pump(3);
                check(std::abs(hand.rc.left - (h0.left - 300)) <= 2 && std::abs(hand.rc.top - (h0.top + 500)) <= 2,
                      "drag hand strip anywhere");
                send(OVP_HAND, WM_LBUTTONDBLCLK, hx, hy);
                pump(3);
                check(hand.fx < 0 && hand.rc.left == h0.left && hand.rc.top == h0.top, "double-click header -> default position");
            }
            // 5b) 点击卡牌 → 卡牌详情窗（手牌条：单击不拖动；牌库列表：按下即点击；详情窗：候选 / 返回 / 关闭）
            OvWin& det = g_ov[OVP_DETAIL];
            auto click_at = [&](int id, const Gdiplus::RectF& r, bool up) {
                int x = (int)((r.X + r.Width / 2) * k), y = (int)((r.Y + r.Height / 2) * k);
                send(id, WM_LBUTTONDOWN, x, y);
                if (up) send(id, WM_LBUTTONUP, x, y);
                pump(2);
            };
            check(!det.shown, "detail window hidden until a card is clicked");
            auto first_card = [](const OvWin& w) -> const OvClick* {   // 第一个卡牌点击区（跳过最小化等按钮）
                for (const auto& c : w.clicks) if (c.btn == OVB_NONE) return &c;
                return nullptr;
            };
            auto button_of = [](const OvWin& w, int b) -> const OvClick* {
                for (const auto& c : w.clicks) if (c.btn == b) return &c;
                return nullptr;
            };
            if (const OvClick* hc = first_card(hand)) {
                const Gdiplus::RectF r = hc->rc;
                click_at(OVP_HAND, r, true);
                check(det.shown && g_ov_detail.size() == 1 && det.rc.top >= hand.rc.bottom && hand.fx < 0,
                      "click hand slot -> detail below the strip (strip not moved)");
                click_at(OVP_HAND, r, true);
                check(!det.shown && g_ov_detail.empty(), "click the same slot again -> detail closed");
            } else check(false, "hand strip has clickable slots");
            const OvClick* gen_click = nullptr;     // 衍生入库里卡名未知的那行（点开的是来源卡，详情里列出可能的卡牌）
            for (const auto& r : g_ov_data.opp_rows)
                if (!r.click.empty())
                    for (const auto& c : opp.clicks) if (c.item.card == r.click) { gen_click = &c; break; }
            if (gen_click) {
                click_at(OVP_OPP, gen_click->rc, false);
                check(det.shown && det.rc.right <= opp.rc.left, "click opp deck row -> detail left of the window");
                const OvClick* cand = nullptr;
                for (const auto& c : det.clicks) if (c.btn == OVB_NONE) { cand = &c; break; }
                if (cand) {
                    click_at(OVP_DETAIL, cand->rc, false);
                    check(g_ov_detail.size() == 2, "click a possible card -> opens it (stack 2)");
                    const OvClick* back = nullptr;
                    for (const auto& c : det.clicks) if (c.btn == OVB_BACK) back = &c;
                    if (back) click_at(OVP_DETAIL, back->rc, false);
                    check(back && g_ov_detail.size() == 1, "back button -> previous card");
                } else check(false, "derived source lists possible cards");
                for (const auto& c : det.clicks)
                    if (c.btn == OVB_CLOSE) { click_at(OVP_DETAIL, c.rc, false); break; }
                check(!det.shown && g_ov_detail.empty(), "close button -> detail hidden");
            } else check(false, "opp deck rows clickable");
            if (const OvClick* mc = first_card(my)) {
                click_at(OVP_MY, mc->rc, false);
                check(det.shown && det.rc.left >= my.rc.right, "click my deck row -> detail right of the window");
            }
            // 5b) 最小化 / 还原：标题栏“–”收成胶囊条（位置不变），单击胶囊条还原；双击不复位
            {
                const RECT r_min = my.rc;
                const OvClick* mb = button_of(my, OVB_MIN);
                if (mb) click_at(OVP_MY, mb->rc, true);
                check(mb && my.minimized && std::abs(H(my.rc) - lround(ov::MINI_H * k)) <= 2 &&
                      std::abs(W(my.rc) - lround(ov::MINI_W * k)) <= 2 && my.rc.left == r_min.left && my.rc.top == r_min.top,
                      "minimize my deck -> small bar at the same place");
                const OvClick* rb = button_of(my, OVB_RESTORE);
                if (rb) click_at(OVP_MY, rb->rc, true);
                send(OVP_MY, WM_LBUTTONDBLCLK, 10, 10);              // 紧跟着的双击：不应复位 / 再切换
                pump(2);
                check(rb && !my.minimized && H(my.rc) == H(r_min) && my.rc.left == r_min.left, "click the bar -> restored, double click ignored");
                const OvClick* hb = button_of(hand, OVB_MIN);
                if (hb) click_at(OVP_HAND, hb->rc, true);
                check(hb && hand.minimized && std::abs(H(hand.rc) - lround(ov::MINI_H * k)) <= 2, "minimize hand strip");
                if (const OvClick* hr = button_of(hand, OVB_RESTORE)) click_at(OVP_HAND, hr->rc, true);
                check(!hand.minimized, "restore hand strip");
                const OvClick* db = button_of(det, OVB_MIN);
                if (db) click_at(OVP_DETAIL, db->rc, false);
                check(db && det.shown && det.minimized && std::abs(H(det.rc) - lround(ov::MINI_H * k)) <= 2, "minimize detail window");
                if (const OvClick* oc = first_card(opp)) click_at(OVP_OPP, oc->rc, false);
                check(det.shown && !det.minimized && H(det.rc) > lround(ov::MINI_H * k) + 4, "opening another card restores the detail window");
            }
            // 5c) 主窗口“悬浮窗”页的开关：关掉对方牌库 → 隐藏；关掉详情窗 → 点卡牌不弹出；再打开恢复
            {
                overlay_page_button(BTN_OVW0 + OVP_OPP);
                pump(2);
                check(!opp.enabled && !opp.shown && my.shown, "switch off opp deck -> hidden, others kept");
                overlay_page_button(BTN_OVW0 + OVP_DETAIL);
                pump(2);
                if (const OvClick* mc = first_card(my)) click_at(OVP_MY, mc->rc, false);
                check(!det.shown && g_ov_detail.empty(), "detail window switched off -> clicking a card opens nothing");
                overlay_page_button(BTN_OVW0 + OVP_OPP);
                overlay_page_button(BTN_OVW0 + OVP_DETAIL);
                overlay_page_button(BTN_OVMIN0 + OVP_MY);
                pump(2);
                check(opp.shown && det.enabled && my.minimized, "switch back on; minimize from the settings page");
                overlay_page_button(BTN_OVMIN0 + OVP_MY);
                pump(2);
                check(!my.minimized, "restore from the settings page");
            }
            // 6) 退出对局 → 只留状态条，不显示任何牌
            { std::lock_guard<std::mutex> lk(g_app.mtx); g_app.view.in_match = false; }
            overlay_tick(true);
            pump(3);
            printf("        (status bar %ldx%ld, shown hand/my/opp = %d/%d/%d)\n", W(hand.rc), H(hand.rc), hand.shown, my.shown, opp.shown);
            check(hand.shown && !my.shown && !opp.shown && !det.shown && g_ov_detail.empty() &&
                  std::abs(W(hand.rc) - lround(ov::STATUS_W * k)) <= 2, "not in match: only status bar, no cards, detail closed");
            // 7) 竞技场选牌界面：一个选牌提示窗列出 A / B / C，默认水平居中在画面下部；可关掉；离开选牌界面隐藏
            {
                OvWin& dw = g_ov[OVP_DRAFT];
                {
                    std::lock_guard<std::mutex> lk(g_app.mtx);
                    g_arena.clear();
                    Snapshot raw;
                    raw.local_side = -1;
                    raw.draft = demo_draft(g_arena);
                    g_app.view = make_tracker_view(raw);
                }
                overlay_tick(true);
                pump(3);
                const DraftHint& dh = g_ov_data.draft;
                auto lbl = [&](size_t s) {               // 第 s 个标签的屏幕矩形
                    const Gdiplus::RectF r = g_ov_draft_lbl[s];
                    return RECT{dw.rc.left + (LONG)lround(r.X * k), dw.rc.top + (LONG)lround(r.Y * k),
                                dw.rc.left + (LONG)lround((r.X + r.Width) * k), dw.rc.top + (LONG)lround((r.Y + r.Height) * k)};
                };
                check(dh.active && dh.opts.size() == 3 && dw.shown && !my.shown && !opp.shown && g_ov_draft_lbl.size() == 3,
                      "draft: one label per option, deck windows hidden");
                bool above = true;
                for (size_t s = 0; s < 3; ++s) {
                    const RECT r = lbl(s);
                    const LONG cx = G.left + lround(dh.opts[s].cx * W(G)), top = G.top + lround((dh.opts[s].cy - dh.opts[s].h / 2) * H(G));
                    above = above && std::abs((r.left + r.right) / 2 - cx) <= 2 && r.bottom <= top && top - r.bottom <= lround(ov::DRAFT_GAP * k) + 4;
                }
                check(above, "draft: labels centred just above each card");
                check(std::abs(H(lbl(0)) - lround(ov_draft_label_h(g_ov_data) * k)) <= 1 && g_ov_data.draft.cols.size() == 1,
                      "draft: one row per enabled rating set");
                {   // 多启用一个评分方案 → 每个标签多一行
                    const auto saved = g_draft_sets;
                    g_draft_sets.push_back(DraftSetRef{L"不存在的方案", false, false});
                    overlay_tick(true);
                    pump(2);
                    check(g_ov_data.draft.cols.size() == 2 && std::abs(H(lbl(0)) - lround(ov_draft_label_h(g_ov_data) * k)) <= 1
                          && !g_ov_data.draft.opts[0].sc[1].rated, "draft: second enabled rating set -> second row");
                    g_draft_sets = saved;
                    overlay_tick(true);
                    pump(2);
                }
                check(dh.opts[0].sc[0].best && dh.opts[0].top && dh.opts[0].sc[0].rating == 8.5 && dh.opts[1].nth == 2
                      && dh.opts[1].sc[0].rating == 4.5 && !dh.opts[2].sc[0].rated && dh.opts[2].copies == 2,
                      "draft: ratings by copy count, best marked, unrated option");
                {   // 拖动 → 整组偏移；双击复位
                    const RECT a0 = lbl(0);
                    POINT tl{dw.rc.left + 40, dw.rc.top - 30};
                    ov_drag_to(OVP_DRAFT, tl);
                    const RECT a1 = lbl(0);
                    check(std::abs(a1.left - a0.left - 40) <= 2 && std::abs(a1.top - a0.top + 30) <= 2, "draft: drag moves all labels together");
                    ov_reset(OVP_DRAFT);
                    check(lbl(0).left == a0.left && lbl(0).top == a0.top, "draft: reset -> back above the cards");
                }
                overlay_page_button(BTN_OVW0 + OVP_DRAFT);
                pump(2);
                check(!dw.shown, "draft: switched off from the settings page");
                overlay_page_button(BTN_OVW0 + OVP_DRAFT);
                { std::lock_guard<std::mutex> lk(g_app.mtx); g_app.view.s.draft = DraftState(); }
                overlay_tick(true);
                pump(2);
                check(!dw.shown && hand.shown, "draft: left the draft screen -> hidden");
            }
            overlay_destroy();
            // 若游戏在运行：报告找到的游戏窗口（悬浮窗实际跟随的目标）
            std::vector<DWORD> pids;
            if (HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0); snap != INVALID_HANDLE_VALUE) {
                PROCESSENTRY32W pe{}; pe.dwSize = sizeof(pe);
                if (Process32FirstW(snap, &pe))
                    do { if (_wcsicmp(pe.szExeFile, kards::GAME_MODULE) == 0) pids.push_back(pe.th32ProcessID); }
                    while (Process32NextW(snap, &pe));
                CloseHandle(snap);
            }
            for (DWORD pid : pids) {
                HWND gw = find_game_window(pid);
                RECT c{}; POINT o{0, 0};
                if (gw) { GetClientRect(gw, &c); ClientToScreen(gw, &o); }
                printf("  game pid %u: window %s, client %ldx%ld at (%ld,%ld)%s\n", pid, gw ? "found" : "NOT found",
                       c.right, c.bottom, o.x, o.y, gw && IsIconic(gw) ? " [minimized]" : "");
            }
            if (pids.empty()) printf("  game not running: window lookup not checked\n");
            printf("overlay-test: %s (%d failed)\n", fails ? "FAIL" : "PASS", fails);
            return fails ? 1 : 0;
        }

    bool demo = false;
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--demo") == 0) demo = true;
        if (wcscmp(argv[i], L"--no-overlay") == 0) g_overlay_on = false;
        if (wcscmp(argv[i], L"--no-record") == 0) g_rec.enabled = false;
    }
    g_demo = demo;
    g_rec.dir = g_live_dir + L"\\matches";  // 对局记录（JSONL）
    arena_load();                           // 竞技场评分方案（live/arena/*.json + assets/arena_ratings/*.json）

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"KardsTipWindow";
    RegisterClassW(&wc);
    // 原版窗口：无边框圆角，1180×820（96 DPI），可拖动 / 缩放 / 最小化
    float sys_scale = GetDpiForSystem() / 96.0f;
    g_hwnd = CreateWindowW(wc.lpszClassName, WINDOW_TITLE,
                           WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_SYSMENU,
                           CW_USEDEFAULT, CW_USEDEFAULT, (int)(1180 * sys_scale), (int)(820 * sys_scale),
                           nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);
    SetTimer(g_hwnd, 1, POLL_MS, nullptr);
    overlay_create(wc.hInstance);
    SetTimer(g_hwnd, 2, 50, nullptr);              // 叠加层跟随游戏窗口移动
    RegisterHotKey(g_hwnd, HOTKEY_OVERLAY, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, 'K');

    if (demo) fill_demo();
    std::thread poll(demo ? [] {} : poll_loop);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    // 窗口关闭即结束整个进程：给轮询线程 1.5s 正常退出，卡住（如读内存阻塞）则直接终止
    g_app.stop.store(true);
    HANDLE th = (HANDLE)poll.native_handle();
    if (WaitForSingleObject(th, 1500) != WAIT_OBJECT_0) {
        TerminateProcess(GetCurrentProcess(), 0);
    }
    poll.join();

    for (auto& [k, img] : g_app.images) delete img;
    Gdiplus::GdiplusShutdown(gdp);
    ExitProcess(0);
}
