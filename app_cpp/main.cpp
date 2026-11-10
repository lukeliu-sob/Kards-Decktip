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

#include <windows.h>
#include <windowsx.h>
#include <objbase.h>   
#include <commctrl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <string>
#include <vector>
#include <map>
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

using namespace kards;
using Gdiplus::REAL;

static const wchar_t* WINDOW_TITLE = L"KARDS 对局助手 · 独立重写版（C++）";
static const int POLL_MS = 250;     // 原版 refresh_interval_ms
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
        std::string base = id.substr(p + 1);
        static const std::regex variant("_(bal\\d*|cam\\d*|tut|test\\d*|skirm|inv|new\\d*|eg|brawl.*)$");
        base = std::regex_replace(base, variant, "");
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
static const CardGen* gen_of(const std::string& id) { return id.empty() ? nullptr : find_by_id(kCardGens, kCardGensCount, id); }
enum GenKind { GEN_FIXED = 0, GEN_FORECAST = 1, GEN_POOL = 2, GEN_NOTE = 3 };
// 卡牌实例 id 规则（实测）：开局套牌 / 总部为小号（< 1000）；局内生成的牌 = 生成回合 × 1000 + 本回合第几张生成
// （双方共用计数，如第 4 回合生成 4001、4002…）。变形 / 复制出的新实例同样走这个规则
static bool id_generated(int32_t id) { return id >= 1000; }
static int id_gen_turn(int32_t id) { return id >= 1000 ? id / 1000 : -1; }
static int id_gen_seq(int32_t id) { return id >= 1000 ? id % 1000 : -1; }
static std::vector<std::string> gen_cands(const CardGen* gn) {
    std::vector<std::string> out;
    if (!gn) return out;
    std::string s = gn->cands;
    size_t a = 0;
    while (a < s.size()) {
        size_t b = s.find('|', a);
        if (b == std::string::npos) b = s.size();
        if (b > a) out.push_back(s.substr(a, b - a));
        a = b + 1;
    }
    return out;
}
// 玩家能确定是哪张牌：卡面指定、且只有 1 种可能
static std::string gen_certain(const CardGen* gn) {
    if (!gn || gn->kind != GEN_FIXED) return "";
    auto c = gen_cands(gn);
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
//   · 对方手牌、对方牌库：只保留张数；卡名只保留游戏标记为明牌（isRevealed）的那几张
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

struct PlacedRec { int32_t id; std::string name; int end; int turn; };   // end：插入到原始数组的哪一端（TOP_*）

struct DeckWatch {
    int top = TOP_UNKNOWN;
    int front_votes = 0, back_votes = 0;
    uint64_t key = 0;
    bool primed = false;
    std::vector<int32_t> prev[2];
    std::set<int32_t> ever, pub_prev;               // 本局出现过的 id / 上一帧公开区的 id
    // 开局时已存在的 id（初始套牌 + 起手）。这些牌从手牌回到牌库（起手换牌）仍是初始卡牌：
    // 永不算“洗入”；第 1 回合及以前也不算“置顶”。上一帧在公开区的除外（打出后被放回）。
    std::set<int32_t> original;
    bool original_set = false;
    std::map<int32_t, PlacedRec> placed[2];         // 按牌库归属（0 left, 1 right）
    // 洗入记录：新出现在牌库中段的 id（效果把卡洗入牌库），以及洗牌后失去位置的置顶牌。
    // 只知道“在牌库里”，不知道位置；卡名规则同置顶。
    std::map<int32_t, PlacedRec> shuffled[2];

    void observe(const Snapshot& raw) {
        if (raw.match_key != key) {
            key = raw.match_key; primed = false;
            prev[0].clear(); prev[1].clear(); ever.clear(); pub_prev.clear();
            placed[0].clear(); placed[1].clear(); shuffled[0].clear(); shuffled[1].clear();
            original.clear(); original_set = false;
        }
        const Zone* decks[2] = {&raw.deck_ids_left, &raw.deck_ids_right};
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
                        bool name_known = own || !ever.count(id) || pub_prev.count(id);
                        return PlacedRec{id, name_known && c ? c->name : "", end, raw.turn};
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
            prev[k] = std::move(cur);
        }
        pub_prev.clear();
        for (int side = 0; side < 2; ++side)
            for (int l = 0; l <= ZONE_FRONT; ++l)
                for (const auto& c : raw.zones[side][l]) {
                    ever.insert(c.id);
                    if (l == ZONE_HQ || l == ZONE_FRONT || l == ZONE_GRAVE) pub_prev.insert(c.id);
                }
        for (auto* d : decks) for (const auto& c : *d) ever.insert(c.id);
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
    // 游戏标记为明牌（isRevealed，主要是手牌明牌）的隐藏区卡牌：保留卡名
    std::vector<KnownCard> opp_deck_revealed, opp_hand_revealed, my_deck_revealed;
    // 效果置于牌库顶的确定卡牌（DeckWatch）：距顶位置实时；name 为空 = 玩家不知道是哪张
    std::vector<KnownCard> opp_deck_placed, my_deck_placed;
    // 已知在牌库但位置未知（洗入 / 洗牌后的置顶牌 / 放到库底）：只含有名字的，pos 恒为 -1
    std::vector<KnownCard> opp_deck_shuffled, my_deck_shuffled;
    std::vector<KnownCard> opp_placed_named;      // 对方牌库有名字的置顶记录（含已被抽走的），供手牌记忆
    // 生成者字段（reader 反射到时）：对方手牌 / 牌库里的牌 → 生成它的卡牌 id。只给 id，不含被生成牌的卡名
    std::map<int32_t, int32_t> opp_spawner;
    // 玩家看得到的卡名：双方公开区 + 我方全部牌，用于把生成者 id 解析成卡名
    std::map<int32_t, std::string> visible_names;
    // 对方公开区卡牌的 spawnCardChosen 哈希（0 = 空）：只用“变化时机”定位刚完成开发 / 选择的来源卡
    std::map<int32_t, uint32_t> opp_spawn_sig;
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
        v.opp_deck_count = 0;
        return v;
    }
    const Zone& opp_ids = (v.opp == 0) ? raw.deck_ids_left : raw.deck_ids_right;
    const Zone& my_ids  = (v.mine == 0) ? raw.deck_ids_left : raw.deck_ids_right;
    // 对方：id 基线 + 明牌
    {
        std::map<int32_t, bool> all;
        for (int l = 0; l <= LOC_FRONT; ++l) for (const auto& c : raw.zones[v.opp][l]) all[c.id] = true;
        for (const auto& c : opp_ids) all[c.id] = true;
        for (const auto& [id, _] : all) v.opp_all_ids.push_back(id);
    }
    for (const auto& c : raw.zones[v.opp][LOC_HAND]) {
        v.opp_hand_ids.push_back(c.id);
        if (c.revealed) v.opp_hand_revealed.push_back({c.id, c.name, -1});
        if (c.spawner > 0) v.opp_spawner[c.id] = c.spawner;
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
        // 只有位置确定的置顶牌被抽走后才认得（洗入的牌被抽走玩家无从得知）
        for (const auto& [id, pr] : watch->placed[v.opp])
            if (!pr.name.empty()) v.opp_placed_named.push_back({id, pr.name, -1});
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

struct DeckEntry { std::string name; int count; int shuffled = 0; };   // shuffled：其中局内洗入的张数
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
struct KnownRow { int section; int pos; int32_t id; std::string name; int why; std::string src = ""; };   // name 为空 = 未知卡牌；src = 衍生来源卡
// 对方衍生牌：src 为来源卡（空 = 未能归因）；name 为玩家能确定的卡名（明牌 / 曾公开 / 卡面唯一指定），否则为空
// exact：来源已确定（how：1 按本回合出牌顺序对齐 id 序号 / 2 生成者字段 / 3 开发选择时机）；否则为时间窗口推断
enum GenHow { HOW_TIME = 0, HOW_ORDER = 1, HOW_FIELD = 2, HOW_SPAWN = 3 };
struct GenHint { int32_t id; std::string src; int turn; int where; int frame; std::string name; bool exact = false;
                 int how = HOW_TIME; };

static bool is_hq_card(const std::string& name) { return name.rfind("card_location_", 0) == 0; }

struct MatchTracker {
    uint64_t key = 0;
    int last_turn = -1;
    std::vector<PlayedCopy> opp_copies;          // 首次出现顺序
    std::map<int32_t, size_t> index;             // card_id → opp_copies 下标
    std::map<int32_t, std::string> known_name;   // 对方曾公开 / 明牌 / 置顶过的 id → 卡名
    std::map<int32_t, int> known_why;            // id → KnownWhy（手牌记忆的原因）
    std::vector<int32_t> baseline;               // 已排序
    bool baseline_set = false, baseline_exact = false;
    std::vector<PlayedGroup> opp_groups;         // 最近出现的在前
    std::vector<KnownRow> known;                 // 牌库顶 / 手牌已知
    std::vector<DeckEntry> my_deck;              // 按数量降序、卡名升序
    int my_deck_total = 0;
    int resets = 0, seq = 0;
    // 对方衍生牌提示：局内新生成、落在对方手牌 / 牌库（隐藏区）的牌，归因到生成它的公开来源卡
    std::map<int32_t, GenHint> gen_rec;          // id → 归因记录（跨帧）
    std::vector<GenHint> gen_hints;              // 当前仍在对方手牌 / 牌库的，最新的在前
    struct PubEvent { int frame; std::string name; int turn; };
    std::vector<PubEvent> recent_pub;            // 对方牌首次公开（帧号、卡名、回合）
    std::map<int32_t, std::string> seen_names;   // 本局玩家见过卡名的 id（公开区 + 我方），解析生成者用
    // 按出牌顺序对齐：双方卡牌首次公开的顺序（≈ 出牌记录），以及本局见过的每个衍生 id（可见时带卡名）
    struct Play { int frame; int turn; int32_t id; std::string name; };
    std::vector<Play> plays;
    std::set<int32_t> pub_seen_all;
    std::map<int32_t, std::string> gen_vis;      // 衍生 id → 玩家可见的卡名（空 = 一直在对方隐藏区）
    std::map<int32_t, std::string> order_src;    // 对齐结果：衍生 id → 来源卡名
    std::map<int32_t, uint32_t> sig_prev;        // 对方公开卡 → 上次见到的 spawnCardChosen 哈希
    struct SpawnEvent { int frame; int32_t src; bool used; };
    std::vector<SpawnEvent> spawn_events;        // 该卡刚完成开发 / 选择；一次事件只归给一张衍生牌
    int frame = 0;

    void reset(uint64_t k) {
        key = k; last_turn = -1; opp_copies.clear(); index.clear(); known_name.clear(); known_why.clear();
        baseline.clear(); baseline_set = baseline_exact = false;
        opp_groups.clear(); known.clear(); seq = 0; ++resets;
        gen_rec.clear(); gen_hints.clear(); recent_pub.clear(); seen_names.clear();
        sig_prev.clear(); spawn_events.clear(); frame = 0;
        plays.clear(); pub_seen_all.clear(); gen_vis.clear(); order_src.clear();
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
        if (!any.empty()) return any;
        if (ct >= 0 && ct != v.s.turn) return "";   // 接入前的回合生成的：无从推测
        for (int loc : {LOC_FRONT, LOC_HQ})
            for (const auto& c : v.s.zones[v.opp][loc]) {
                const CardGen* gn = gen_of(c.name);
                if (gn && (gn->deck != 0) == (h.where == LOC_DECK)) return c.name;
            }
        return "";
    }

    // 本回合出牌顺序 × id 序号对齐：id = 回合 × 1000 + 本回合第几张生成（双方共用计数）。
    // 把回合 T 里的衍生 id 按序号排好，依次分给回合 T 里按顺序打出的来源卡（每张来源卡按卡面占 count 个序号）。
    // 可见的衍生牌（公开 / 我方 / 已知卡名）是锚点：它只能来自候选里有它的来源卡，用来纠正对不齐的地方
    // （漏记的触发效果、条件性的生成张数）。隐藏的衍生牌按当前对齐位置分配。
    void align_by_order() {
        order_src.clear();
        std::map<int, std::vector<int32_t>> by_turn;
        for (const auto& [id, nm] : gen_vis) by_turn[id_gen_turn(id)].push_back(id);
        for (auto& [turn, ids] : by_turn) {
            std::sort(ids.begin(), ids.end());
            std::vector<const Play*> src;
            for (const auto& p : plays) if (p.turn == turn && gen_of(p.name)) src.push_back(&p);
            if (src.empty()) continue;
            auto produces = [&](const Play* p, const std::string& nm) {
                const CardGen* gn = gen_of(p->name);
                auto c = gen_cands(gn);
                if (c.empty()) return true;                       // 只有规则说明（如巨人计算机）：无法否定
                return std::find(c.begin(), c.end(), nm) != c.end();
            };
            size_t si = 0;
            int rem = gen_of(src[0]->name)->count;
            auto advance = [&] { if (--rem <= 0 && ++si < src.size()) rem = gen_of(src[si]->name)->count; };
            for (int32_t id : ids) {
                std::string nm = gen_vis[id];
                auto kn = known_name.find(id);
                if (nm.empty() && kn != known_name.end()) nm = kn->second;
                if (!nm.empty()) {
                    size_t j = si;
                    while (j < src.size() && !produces(src[j], nm)) ++j;
                    if (j == src.size()) continue;                // 来自没记录到的效果：不占位
                    if (j != si) { si = j; rem = gen_of(src[si]->name)->count; }
                    order_src[id] = src[si]->name;
                    advance();
                } else if (si < src.size()) {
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
        // 换局：GameState 对象变化，或回合数倒退
        if ((s.match_key && s.match_key != key) || (s.turn >= 0 && last_turn >= 0 && s.turn < last_turn))
            reset(s.match_key);
        if (s.turn >= 0) last_turn = s.turn;
        ++frame;
        if (!v.in_match) { my_deck.clear(); my_deck_total = 0; known.clear(); return; }   // 保留上局记录直至新局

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
                    opp_copies.push_back({c.id, c.name, s.turn, loc, origin_of(c.id), ++seq});
                    if (frame > 1) {                          // 接入第一帧已在场的不算“刚公开”
                        recent_pub.push_back({frame, c.name, s.turn});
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
        for (int side = 0; side < 2; ++side)
            for (int loc : {LOC_HQ, LOC_FRONT, LOC_GRAVE})
                for (const auto& c : s.zones[side][loc]) {
                    if (is_hq_card(c.name) || !pub_seen_all.insert(c.id).second || frame <= 1) continue;
                    plays.push_back({frame, s.turn, c.id, c.name});
                }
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
        align_by_order();

        // 开发 / 选择时机：对方公开卡的 spawnCardChosen 由空变有、或换了值 → 这张卡刚生成了牌。
        // 指令在结算时（还没进弃牌区）就写入了值，所以“本帧首次公开且已有值”也算事件；
        // 接入时就已在场且有值的不算（那是之前的开发），避免误配
        for (const auto& [id, sig] : v.opp_spawn_sig) {
            auto it = sig_prev.find(id);
            bool changed = it != sig_prev.end() && it->second != sig;
            bool fresh = it == sig_prev.end() && new_pub.count(id);
            if (sig && (changed || fresh)) spawn_events.push_back({frame, id, false});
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
                if (h.how == HOW_FIELD || h.how == HOW_SPAWN) continue;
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
            const CardGen* gn = gen_of(it->second.src);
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
                known.push_back({KNOWN_OPP_DECK, -1, kc.id, kc.name, WHY_SHUFFLED, gr != gen_rec.end() ? gr->second.src : ""});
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
        for (const auto& kc : v.my_deck_revealed)
            if (!my_listed.count(kc.id)) { known.push_back({KNOWN_MY_DECK, kc.pos, kc.id, kc.name, WHY_REVEALED}); my_listed[kc.id] = true; }
        for (const auto& kc : v.my_deck_shuffled)
            if (!my_listed.count(kc.id)) known.push_back({KNOWN_MY_DECK, -1, kc.id, kc.name, WHY_SHUFFLED});
        std::stable_sort(known.begin(), known.end(), [](const KnownRow& a, const KnownRow& b) {
            if (a.section != b.section) return a.section < b.section;
            int pa = a.pos < 0 ? INT_MAX : a.pos, pb = b.pos < 0 ? INT_MAX : b.pos;
            return pa < pb;
        });

        // 衍生牌提示：仍在对方手牌 / 牌库的衍生牌。牌库里已作为已知牌列出的（置顶 / 洗入且卡名确定）不重复
        gen_hints.clear();
        {
            std::set<int32_t> in_hand(v.opp_hand_ids.begin(), v.opp_hand_ids.end());
            std::set<int32_t> in_deck(v.opp_deck_ids_top_first.begin(), v.opp_deck_ids_top_first.end());
            std::set<int32_t> deck_listed;
            for (const auto& k : known) if (k.section == KNOWN_OPP_DECK && !k.name.empty()) deck_listed.insert(k.id);
            for (const auto& [id, h] : gen_rec) {
                int where = in_hand.count(id) ? LOC_HAND : in_deck.count(id) ? LOC_DECK : -1;
                if (where < 0 || (where == LOC_DECK && deck_listed.count(id))) continue;
                GenHint out = h;
                out.where = where;
                auto kn = known_name.find(id);
                out.name = kn != known_name.end() ? kn->second : gen_certain(gen_of(h.src));
                gen_hints.push_back(out);
            }
            std::sort(gen_hints.begin(), gen_hints.end(),
                      [](const GenHint& a, const GenHint& b) { return a.frame != b.frame ? a.frame > b.frame : a.id > b.id; });
        }

        // 我方牌库汇总（优先权威 DeckCardIDs）
        const Zone& ids = (v.mine == 0) ? s.deck_ids_left : s.deck_ids_right;
        const Zone& deck = ids.empty() ? s.zones[v.mine][LOC_DECK] : ids;
        std::map<std::string, int> cnt;
        for (const auto& c : deck) cnt[c.name.empty() ? ("#" + std::to_string(c.id)) : c.name]++;
        std::map<std::string, int> shuf;
        for (const auto& kc : v.my_deck_shuffled) shuf[kc.name]++;
        my_deck.clear();
        for (auto& [n, k] : cnt) my_deck.push_back({n, k, std::min(k, shuf.count(n) ? shuf[n] : 0)});
        std::stable_sort(my_deck.begin(), my_deck.end(),
                         [](const DeckEntry& a, const DeckEntry& b) { return a.count > b.count; });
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
    TrackerView view;                  // 最后一帧（已过滤）
    MatchTracker tracker;              // 本局累计记录
    std::vector<HoverInfo> hovers;     // 卡牌悬停矩形
    // 渲染缓存
    std::map<std::string, Gdiplus::Image*> images;
    std::atomic<bool> stop{false};
    std::atomic<bool> reconnect{false};   // “重新连接”按钮
};
static AppState g;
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
    std::lock_guard<std::mutex> lk(g.mtx);
    CreateDirectoryW(g_live_dir.c_str(), nullptr);
    const TrackerView& v = g.view;
    const Snapshot& s = v.s;
    const MatchTracker& tr = g.tracker;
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
            << ",\"shuffled_in\":" << e.shuffled << "}";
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
        static const char* HOW_NAMES[4] = {"time_window", "play_order", "spawner_field", "spawn_timing"};
        out << (i ? "," : "") << "{\"id\":" << h.id << ",\"source\":\"" << h.src << "\",\"source_exact\":"
            << (h.exact ? "true" : "false") << ",\"source_by\":\"" << HOW_NAMES[h.how] << "\",\"turn\":" << h.turn
            << ",\"where\":\"" << LOC_NAMES[h.where] << "\",\"name\":\"" << h.name << "\"}";
    }
    out << "]}}";
    std::ofstream f(narrow(g_live_dir) + "\\snapshot.json", std::ios::binary);
    f << out.str();
}

// --demo：布局预览（原版“示例布局”同义）——用合成对局数据填充界面，不连接游戏
static void fill_demo() {
    auto deck_of = [](int from, int n, const char* nm) { Zone z; for (int k = 0; k < n; ++k) z.push_back({from + k, nm, k, false}); return z; };
    Snapshot f; f.local_side = 0; f.match_key = 0xD3; f.turn = 1; f.client = "steam"; f.pid = 4242;
    f.revealed_supported = true;
    f.deck_ids_right = deck_of(200, 30, "");
    f.zones[1][LOC_HAND] = {{240, "", 0, true}, {241, "", 1, true}, {242, "", 2, true}, {243, "", 3, true}};
    f.deck_ids_left = {{101, "card_unit_panzer_iii_f", 0, false}, {102, "card_unit_panzer_iii_f", 1, false},
                       {103, "card_event_blackout", 2, false}, {104, "card_unit_ju_87_stuka", 3, false},
                       {105, "card_unit_ju_87_stuka", 4, false}, {106, "card_event_barrage", 5, false},
                       {107, "card_unit_panzer_38_t", 6, false}, {108, "card_event_ambush", 7, false},
                       {109, "card_unit_panzer_ii_c", 8, false}, {110, "card_unit_panzer_ii_c", 9, false},
                       {111, "card_event_fog_of_war", 10, false}};
    DeckWatch w; w.top = TOP_FRONT; w.front_votes = 2;      // 演示：方向视为已识别
    auto step = [&] { w.observe(f); TrackerView v = make_tracker_view(f, w.top, &w); g.tracker.update(v); g.view = v; };
    step();
    f.turn = 7;
    f.zones[0][LOC_HAND] = {{101, "card_unit_panzer_iii_f", 0, true}, {103, "card_event_blackout", 1, true},
                            {109, "card_unit_panzer_ii_c", 2, true}, {111, "card_event_fog_of_war", 3, true},
                            {108, "card_event_ambush", 4, true}};
    f.deck_ids_left.erase(f.deck_ids_left.begin(), f.deck_ids_left.begin() + 2);
    f.zones[1][LOC_HQ] = {{204, "card_unit_panzer_iii_g_desert", 0, true}, {206, "card_unit_ju_87_b2", 1, true}};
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
        f.turn = 8;
        f.zones[1][LOC_GRAVE].push_back({210 + 25, "card_event_blitzkrieg", 3, true});
        f.zones[1][LOC_GRAVE].push_back({903, "card_event_air_superiority", 4, true});
        f.zones[1][LOC_FRONT].push_back({904, "card_unit_panzer_ii_a", 2, true});
        f.zones[1][LOC_FRONT].push_back({905, "card_unit_panzer_ii_a", 3, true});
    }
    step();
    // 衍生：对方使用美国气象局（预报 → 天气牌进手）、警察辅助信使队（开发 → 进牌库）、激怒（开发“惩戒”进手）
    f.turn = 9;
    f.zones[1][LOC_GRAVE].push_back({980, "card_event_us_weather_bureau", 5, true});
    f.zones[1][LOC_HAND].push_back({9001, "card_event_rain1_mist", 5, false});
    step();
    f.zones[1][LOC_GRAVE].push_back({982, "card_event_pams", 6, true});
    f.deck_ids_right.insert(f.deck_ids_right.begin() + 8, ZoneCard{9002, "card_event_dilemma", 0, false});
    step();
    f.zones[1][LOC_GRAVE].push_back({984, "card_event_retribution", 7, true});
    f.zones[1][LOC_HAND].push_back({9003, "card_event_retribution1", 6, false});
    step();
    g.status = L"已连接 · steam 客户端 · PID 4242"; g.status_kind = 1;
}

// --------------------------------------------------------------- poll thread
static void poll_loop() {
    Reader reader;
    DeckWatch orient;                 // 牌库顶方向（引擎常量，跨局保留）+ 置顶记录
    bool attached = false;
    while (!g.stop.load()) {
        Snapshot s;
        if (g.reconnect.exchange(false)) { reader.detach(); attached = false; }
        try {
            if (!attached) { reader.attach(); attached = true; }
            s = reader.take_snapshot();
            orient.observe(s);            // 只用原始快照判定方向 / 置顶，不向下游泄露牌序
            TrackerView v = make_tracker_view(s, orient.top, &orient);
            {
                std::lock_guard<std::mutex> lk(g.mtx);
                g.view = std::move(v);
                g.tracker.update(g.view);
                g.status = std::wstring(L"已连接 · ") + widen(s.client) + L" 客户端 · PID "
                           + std::to_wstring(s.pid);
                g.status_kind = 1;
                std::ostringstream d;
                if (!g.view.in_match) d << "不在对局中";
                else d << "回合 " << s.turn << " · 对方手牌 " << g.view.opp_hand_count
                       << " 张 · 对方牌库 " << g.view.opp_deck_count << " 张";
                if (!s.stable) d << " · 读数不稳定：" << reader.last_read_error();
                g.status_detail = d.str();
            }
            write_snapshot();
        } catch (const ReaderError& e) {
            attached = false;
            std::string msg = e.what();
            std::lock_guard<std::mutex> lk(g.mtx);
            g.view = TrackerView();
            g.view.s.error = msg;
            if (msg == MSG_NOT_RUNNING) {
                g.status = WAITING; g.status_kind = 0; g.status_detail.clear();
                write_status_snapshot("waiting_or_error", "\u7b49\u5f85\u6e38\u620f\u4e2d\u7684 KARDS \u5ba2\u6237\u7aef");
            } else if (msg == MSG_MULTIPLE) {
                g.status = widen(MSG_MULTIPLE); g.status_kind = 2;
            } else if (msg.rfind(MSG_UNSUPPORTED, 0) == 0) {
                g.status = L"未知客户端构建 — 已停止连接"; g.status_kind = 2;
                g.status_detail = msg.substr(strlen(MSG_UNSUPPORTED));
            } else {
                g.status = std::wstring(L"读取错误：") + widen(msg); g.status_kind = 2;
                g.status_detail.clear();
            }
        } catch (const std::exception& e) {
            attached = false;
            std::lock_guard<std::mutex> lk(g.mtx);
            g.status = std::wstring(L"引擎错误：") + widen(e.what()); g.status_kind = 2;
        }
        InvalidateRect(g_hwnd, nullptr, FALSE);
        for (int i = 0; i < POLL_MS / 50 && !g.stop.load(); ++i) Sleep(50);
    }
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
    auto it = g.images.find(id);
    if (it != g.images.end()) return it->second;
    std::wstring path = g_assets_dir + L"\\" + widen(id) + L".png";
    Gdiplus::Image* img = nullptr;
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
        img = new Gdiplus::Image(path.c_str());
    g.images[id] = img;    // 可为 null（无图）
    return img;
}

// ------------------------------------------------------------------ UI 风格
// 配色 / 布局取样自原版截图 verification/ui/*.png（粉色浅色主题、无边框圆角窗口、
// 左侧栏 + 标题区 + 白色圆角卡片 + 圆角列表行）。坐标均为 96 DPI 逻辑像素，
// 绘制时按窗口 DPI 统一缩放。
namespace ui {
using Gdiplus::Color;
static const Color BG(0xFFFFF7FA), BLOB(0xFFFBEEF4), SIDEBAR(0xFFFCECF4), SIDEBAR_EDGE(0xFFF6DDE8),
    LOGO(0xFFDC87AE), TITLE(0xFF713D56), HEAD(0xFF714358), SUB(0xFFAD8198), NAV(0xFFAF7D96),
    NAV_ACT_BG(0xFFEFBFD5), NAV_ACT(0xFF9B3F6C), CARD(0xFFFFFFFF), CARD_EDGE(0xFFF5E4EC),
    CARD_SHADOW(0xFFF8EAF0), PRIMARY(0xFFD96D9A), LIGHT_BTN(0xFFF7E8EF), LIGHT_TXT(0xFF94546F),
    PILL(0xFFF2DEE7), ROW(0xFFFCF8FA), ROW_SEL(0xFFF4D6E5), NAME(0xFF79475F), SMALL(0xFFBA98AA),
    NUM(0xFFB17C98), TILE(0xFFF1DEE7), TILE_ICON(0xFFCDA2B7), STATUS_BG(0xFFFEFAFC), BODY(0xFFA1768D),
    WHITE(0xFFFFFFFF), OK(0xFF7DBE99), WAIT(0xFFE0B06A), ERR(0xFFD96D6D), SCROLL(0xFFDDB3C6);
static const wchar_t* FONT = L"Microsoft YaHei UI";
}

enum ButtonId { BTN_NONE = 0, BTN_MIN, BTN_CLOSE, BTN_RECONNECT, BTN_TOPMOST, BTN_DETAIL_CLOSE, BTN_DETAIL_BACK };
struct UiButton { Gdiplus::RectF rc; int id; };
static std::vector<UiButton> g_buttons;        // 逻辑坐标；仅 UI 线程读写
static Gdiplus::PointF g_mouse(-1, -1);        // 逻辑坐标
static float g_scale = 1.0f;                   // DPI / 96
static bool g_topmost = false;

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
    float w = text_width(g, s, px, true) + 12;
    Gdiplus::RectF r(right - w, cy - 10, w, 20);
    fill_round(g, r, 10, bg);
    text(g, s, r, px, fg, true, 1);
    return r.X;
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
        tb.ScaleTransform((float)w / img->GetWidth(), (float)h / img->GetHeight());
        bg.FillPath(&tb, &p);
        Gdiplus::Pen pen(Gdiplus::Color(0x30B17C98), 1.0f);
        Gdiplus::GraphicsPath p2; round_rect_path(p2, Gdiplus::RectF(0.5f, 0.5f, w - 1.0f, h - 1.0f), rad_px);
        bg.DrawPath(&pen, &p2);
    }
    return cache[key] = bmp;
}
static void card_tile(Gdiplus::Graphics& g, const std::string& name, Gdiplus::RectF r, float rad) {
    Gdiplus::Bitmap* bmp = nullptr;
    int dx = (int)lround(r.X * g_scale), dy = (int)lround(r.Y * g_scale);
    int dw = (int)lround(r.Width * g_scale), dh = (int)lround(r.Height * g_scale);
    if (!name.empty()) bmp = tile_bitmap(name, dw, dh, rad * g_scale);
    if (bmp) {
        // 设备像素 1:1 贴图（暂时去掉缩放变换；裁剪区保持不变）
        Gdiplus::Matrix m; g.GetTransform(&m);
        g.ResetTransform();
        g.DrawImage(bmp, Gdiplus::Rect(dx, dy, dw, dh), 0, 0, dw, dh, Gdiplus::UnitPixel);
        g.SetTransform(&m);
    } else {
        fill_round(g, r, rad, ui::TILE);
        doc_icon(g, r.X + r.Width / 2, r.Y + r.Height / 2, r.Height * 0.46f, ui::TILE_ICON);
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
static const wchar_t* where_label(int loc) {
    return loc == LOC_HQ ? L"在场·总部" : loc == LOC_FRONT ? L"在场·前线" : loc == LOC_GRAVE ? L"弃牌区"
         : loc == LOC_HAND ? L"回到手牌" : loc == LOC_DECK ? L"回到牌库" : L"已移出";
}

static std::wstring card_label(const std::string& name, int32_t id) {
    std::string zh = zh_of(name);
    if (zh.empty()) zh = name.empty() ? ("#" + std::to_string(id)) : name;
    return widen(zh);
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

// 白色圆角卡片 + 标题 + 右侧计数；返回内容区
static Gdiplus::RectF panel(Gdiplus::Graphics& g, Gdiplus::RectF r, const std::wstring& title, const std::wstring& count) {
    fill_round(g, Gdiplus::RectF(r.X, r.Y + 2, r.Width, r.Height), 18, ui::CARD_SHADOW);
    fill_round(g, r, 18, ui::CARD);
    stroke_round(g, r, 18, ui::CARD_EDGE);
    text(g, title, Gdiplus::RectF(r.X + 18, r.Y + 14, r.Width - 36, 28), 17, ui::HEAD, true);
    if (!count.empty())
        text(g, count, Gdiplus::RectF(r.X + 18, r.Y + 14, r.Width - 36, 28), 12, ui::SUB, false, 2);
    return Gdiplus::RectF(r.X + 12, r.Y + 50, r.Width - 24, r.Height - 62);
}
// 原版列表行：编号列 + 图标砖 + 名称/副行；返回行矩形
static Gdiplus::RectF list_row(Gdiplus::Graphics& g, Gdiplus::RectF r, const std::wstring& badge, Gdiplus::Color badge_c,
                               const std::string& art, const std::wstring& name, const std::wstring& sub,
                               float right_pad, int hl = -1) {
    fill_round(g, r, 10, (hl < 0 ? hovered(r) : hl != 0) ? ui::ROW_SEL : ui::ROW);
    text(g, badge, Gdiplus::RectF(r.X + 4, r.Y, 34, r.Height), 12, badge_c, true, 1);
    float t = r.Height - 10;
    card_tile(g, art, Gdiplus::RectF(r.X + 40, r.Y + 5, t, t), 8);
    float nx = r.X + 48 + t, nw = r.Width - (nx - r.X) - right_pad;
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
    Gdiplus::Color bg = primary ? ui::PRIMARY : (h ? ui::ROW_SEL : ui::LIGHT_BTN);
    fill_round(g, r, r.Height / 2, bg);
    if (!primary) stroke_round(g, r, r.Height / 2, Gdiplus::Color(0xFFF0DCE5));
    text(g, label, r, 13, primary ? ui::WHITE : ui::LIGHT_TXT, true, 1);
    g_buttons.push_back({r, id});
}

// ------------------------------------------------------------------ 面板滚动
// 每个面板的内容区都可滚动：滚轮（悬停在面板上）或拖动右侧滚动条。逻辑坐标；仅 UI 线程读写。
enum PanelId { PNL_MY_DECK = 0, PNL_OPP_DECK, PNL_HINTS, PNL_PLAYED, PNL_DETAIL, PNL_COUNT };
// 点击卡牌 → 详情层。g_clicks 每帧重建（逻辑坐标）；详情层打开时只登记详情层内的点击
struct ClickInfo { Gdiplus::RectF rc; std::string card; };
static std::vector<ClickInfo> g_clicks;
static std::vector<std::string> g_detail;       // 详情栈（卡牌 id），空 = 未打开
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
        if (Gdiplus::RectF::Intersect(c, r, ps.view)) ::g.hovers.push_back({to_rect(c), tip});
    }
    void click(const Gdiplus::RectF& r, const std::string& card) {
        Gdiplus::RectF c;
        if (!card.empty() && Gdiplus::RectF::Intersect(c, r, ps.view)) g_clicks.push_back({c, card});
    }
    // 分组小标题
    void section(const std::wstring& title, const std::wstring& right = L"") {
        Gdiplus::RectF r(x() + 4, y, w() - 8, 22);
        if (visible(r)) {
            text(gr, title, r, 11.5f, ui::SUB, true);
            if (!right.empty()) text(gr, right, r, 11, ui::SMALL, false, 2);
        }
        y += 24;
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
        fill_round(gr, ps.track, 3, ui::ROW);
        float th = std::max(28.f, ps.view.Height * ps.view.Height / ps.content);
        float ty = ps.view.Y + (ps.view.Height - th) * (ps.off / ps.max_off());
        ps.thumb = Gdiplus::RectF(ps.track.X, ty, 6, th);
        bool hl = g_drag >= 0 ? (&g_scroll[g_drag] == &ps)
                              : Gdiplus::RectF(ps.track.X - 6, ps.track.Y, 18, ps.track.Height).Contains(g_mouse);
        fill_round(gr, ps.thumb, 3, hl ? ui::PRIMARY : ui::SCROLL);
    }
};

static const wchar_t* origin_short(int o) {
    return o == ORIGIN_DECK ? L"套牌" : o == ORIGIN_DECK_GUESS ? L"套牌?" : o == ORIGIN_GENERATED ? L"衍生" : L"未知";
}
static const wchar_t* WHY_LBL[4] = {L"明牌", L"曾公开", L"置顶", L"洗入"};
static const wchar_t* WHY_TIP[4] = {L"游戏标记为明牌（isRevealed）", L"本局曾公开过，之后回到隐藏区",
                                    L"效果将这张确定的卡牌置于牌库顶", L"效果将这张卡洗入牌库（位置未知，公开打出后扣除）"};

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
    g.hovers.clear(); g_clicks.clear(); g_buttons.clear();   // 背后的面板不可交互
    { Gdiplus::SolidBrush dim(Gdiplus::Color(0x803A1F2C)); gfx.FillRectangle(&dim, 0.f, 0.f, W, H); }
    float bw = std::min(580.f, W - 80), bh = std::min(700.f, H - 60);
    Gdiplus::RectF box((W - bw) / 2, (H - bh) / 2, bw, bh);
    g_detail_box = box;
    fill_round(gfx, Gdiplus::RectF(box.X, box.Y + 3, box.Width, box.Height), 20, Gdiplus::Color(0x40000000));
    fill_round(gfx, box, 20, ui::CARD);
    stroke_round(gfx, box, 20, ui::CARD_EDGE);

    const std::string id = g_detail.back();
    const CardDetail* d = detail_of(id);
    const CardGen* gn = gen_of(id);
    card_tile(gfx, id, Gdiplus::RectF(box.X + 24, box.Y + 24, 88, 88), 14);
    float tx = box.X + 128, tw = box.Width - 128 - 120;
    text(gfx, card_label(id, 0), Gdiplus::RectF(tx, box.Y + 24, tw + 60, 32), 21, ui::TITLE, true);
    std::wstring meta;
    if (d) for (const char* p : {d->type, d->nation, d->rarity})
        if (p && p[0]) meta += (meta.empty() ? L"" : L" · ") + widen(p);
    text(gfx, meta.empty() ? widen(id) : meta, Gdiplus::RectF(tx, box.Y + 58, tw + 100, 20), 12, ui::SUB);
    text(gfx, stats_line(d), Gdiplus::RectF(tx, box.Y + 82, tw + 100, 24), 14, ui::NAME, true);
    // 关闭 / 返回
    Gdiplus::RectF bc(box.X + box.Width - 48, box.Y + 18, 30, 30);
    fill_round(gfx, bc, 15, hovered(bc) ? ui::ROW_SEL : ui::LIGHT_BTN);
    {
        Gdiplus::Pen pen(ui::LIGHT_TXT, 1.5f);
        float mx = bc.X + 15, my = bc.Y + 15;
        gfx.DrawLine(&pen, mx - 5, my - 5, mx + 5, my + 5); gfx.DrawLine(&pen, mx - 5, my + 5, mx + 5, my - 5);
    }
    g_buttons.push_back({bc, BTN_DETAIL_CLOSE});
    if (g_detail.size() > 1)
        add_button(gfx, Gdiplus::RectF(box.X + box.Width - 132, box.Y + 18, 76, 30), L"‹ 返回", BTN_DETAIL_BACK, false);

    Scroller sc(gfx, PNL_DETAIL, box, Gdiplus::RectF(box.X + 22, box.Y + 128, box.Width - 40, box.Height - 146));
    auto para = [&](const std::wstring& s, float px, Gdiplus::Color c) {
        float h = text_height(gfx, s, sc.w() - 8, px) + 4;
        Gdiplus::RectF r(sc.x() + 4, sc.y, sc.w() - 8, h);
        if (sc.visible(r)) text(gfx, s, r, px, c, false, 0, true);
        sc.y += h + 8;
    };
    sc.section(L"卡牌描述");
    para(d && d->text[0] ? widen(d->text) : L"暂无描述数据", 13.5f, ui::NAME);
    if (gn) {
        auto cands = gen_cands(gn);
        sc.y += 4;
        sc.section(gn->kind == GEN_FORECAST ? L"预报 · 可能的天气" : gn->kind == GEN_FIXED ? L"衍生 · 卡面指定"
                   : L"开发 / 随机 · 可能选项", cands.empty() ? L"" : (std::to_wstring(cands.size()) + L" 种"));
        para(widen(gn->label) + (gn->deck ? L"（进入卡组）" : L"（加入手牌）"), 12, ui::BODY);
        const float RH = 44;
        for (const auto& c : cands) {
            Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
            sc.y += RH + 5;
            if (!sc.visible(r)) continue;
            const CardDetail* cd = detail_of(c);
            std::wstring badge = cd && cd->cost >= 0 ? (L"K" + std::to_wstring(cd->cost)) : L"";
            list_row(gfx, r, badge, ui::NUM, c, card_label(c, 0), cd ? first_line(cd->text) : L"", 8, sc.hot(r) ? 1 : 0);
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
    g_scroll[PNL_DETAIL].off = 0;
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

    // ---- 背景：浅粉底 + 右上柔和色块（整窗抗锯齿曲线很贵：按窗口尺寸缓存成位图，1:1 贴图）----
    {
        static Gdiplus::Bitmap* bg = nullptr;
        static int bgw = 0, bgh = 0;
        if (!bg || bgw != rc.right || bgh != rc.bottom) {
            delete bg;
            bgw = rc.right; bgh = rc.bottom;
            bg = new Gdiplus::Bitmap(std::max(1, bgw), std::max(1, bgh), PixelFormat32bppPARGB);
            Gdiplus::Graphics bgg(bg);
            bgg.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            bgg.ScaleTransform(g_scale, g_scale);
            Gdiplus::SolidBrush b0(ui::BG); bgg.FillRectangle(&b0, 0.f, 0.f, W, H);
            Gdiplus::SolidBrush b(ui::BLOB);
            Gdiplus::PointF pts[4] = {{W * 0.55f, 0}, {W, 0}, {W, H * 0.72f}, {W * 0.80f, H * 0.30f}};
            Gdiplus::GraphicsPath p;
            p.AddBezier(pts[0], Gdiplus::PointF(W * 0.66f, H * 0.12f), Gdiplus::PointF(W * 0.80f, H * 0.18f), pts[3]);
            p.AddBezier(pts[3], Gdiplus::PointF(W * 0.88f, H * 0.42f), Gdiplus::PointF(W * 0.95f, H * 0.62f), pts[2]);
            p.AddLine(pts[2], pts[1]);
            p.CloseFigure();
            bgg.FillPath(&b, &p);
            bgg.FillEllipse(&b, W * 0.62f, H * 0.80f, W * 0.7f, H * 0.6f);
        }
        gfx.ResetTransform();
        gfx.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
        gfx.DrawImage(bg, Gdiplus::Rect(0, 0, bgw, bgh), 0, 0, bgw, bgh, Gdiplus::UnitPixel);
        gfx.SetCompositingMode(Gdiplus::CompositingModeSourceOver);
        gfx.ScaleTransform(g_scale, g_scale);
    }

    std::lock_guard<std::mutex> lk(g.mtx);
    g.hovers.clear();
    const TrackerView& v = g.view;
    const Snapshot& s = v.s;
    const MatchTracker& tr = g.tracker;

    // ---- 侧栏 ----
    Gdiplus::RectF side(18, 18, 184, H - 36);
    fill_round(gfx, side, 22, ui::SIDEBAR);
    stroke_round(gfx, side, 22, ui::SIDEBAR_EDGE);
    fill_round(gfx, Gdiplus::RectF(38, 44, 40, 40), 11, ui::LOGO);
    doc_icon(gfx, 58, 64, 19, ui::WHITE, 1.8f);
    text(gfx, L"KARDS", Gdiplus::RectF(88, 42, 110, 28), 22, ui::TITLE, true);
    text(gfx, L"对局助手", Gdiplus::RectF(89, 70, 110, 18), 11.5f, ui::NAV);
    text(gfx, L"工作台", Gdiplus::RectF(40, 120, 100, 18), 11, ui::SUB);
    Gdiplus::RectF nav(30, 152, 160, 44);
    fill_round(gfx, nav, 12, ui::NAV_ACT_BG);
    doc_icon(gfx, 54, nav.Y + 22, 17, ui::NAV_ACT);
    text(gfx, L"实时记牌", Gdiplus::RectF(76, nav.Y, 110, 44), 15, ui::NAV_ACT, true);

    // 状态卡
    Gdiplus::RectF st(32, H - 232, 156, 130);
    fill_round(gfx, st, 16, ui::STATUS_BG);
    {
        Gdiplus::Color dc = g.status_kind == 1 ? ui::OK : g.status_kind == 2 ? ui::ERR : ui::WAIT;
        Gdiplus::SolidBrush db(dc);
        gfx.FillEllipse(&db, st.X + 14, st.Y + 20, 8.f, 8.f);
        std::wstring head = g.status_kind == 1 ? (L"已连接 · " + widen(s.client))
                          : g.status_kind == 2 ? L"连接异常" : L"等待游戏";
        text(gfx, head, Gdiplus::RectF(st.X + 28, st.Y + 12, st.Width - 36, 24), 13, ui::NAV);
        std::wstring turn = (g.status_kind == 1 && v.in_match) ? (L"第 " + std::to_wstring(s.turn) + L" 回合")
                          : g.status_kind == 1 ? L"不在对局中" : L"—";
        text(gfx, turn, Gdiplus::RectF(st.X + 14, st.Y + 42, st.Width - 24, 22), 12, ui::BODY);
        std::wstring det = g.status_kind == 1 ? (L"PID " + std::to_wstring(s.pid)) : g.status;
        if (g.status_kind == 1 && !s.stable) det += L" · 读数不稳定";
        text(gfx, det, Gdiplus::RectF(st.X + 14, st.Y + 66, st.Width - 24, 56), 10.5f, ui::SMALL, false, 0, true);
    }
    add_button(gfx, Gdiplus::RectF(32, H - 92, 156, 34), g_topmost ? L"已置顶" : L"窗口置顶", BTN_TOPMOST, false);
    text(gfx, L"V5 · 250 ms 实时刷新", Gdiplus::RectF(18, H - 52, 184, 20), 10.5f, ui::SMALL, false, 1);

    // ---- 标题区 ----
    float cx0 = 222, cx1 = W - 28;
    text(gfx, L"实时记牌", Gdiplus::RectF(cx0, 30, 400, 40), 28, ui::TITLE, true);
    text(gfx, L"只显示游戏界面可见、或本局公开过的信息；滚轮或拖动右侧滚动条查看全部",
         Gdiplus::RectF(cx0 + 2, 74, 520, 22), 12.5f, ui::SUB);
    // 右上：最小化 / 关闭
    for (int k = 0; k < 2; ++k) {
        Gdiplus::RectF b(W - 78 + k * 36, 20, 28, 28);
        fill_round(gfx, b, 14, hovered(b) ? ui::ROW_SEL : ui::LIGHT_BTN);
        stroke_round(gfx, b, 14, Gdiplus::Color(0xFFF0DCE5));
        Gdiplus::Pen pen(ui::LIGHT_TXT, 1.4f);
        float mx = b.X + 14, my = b.Y + 14;
        if (k == 0) gfx.DrawLine(&pen, mx - 5, my, mx + 5, my);
        else { gfx.DrawLine(&pen, mx - 4, my - 4, mx + 4, my + 4); gfx.DrawLine(&pen, mx - 4, my + 4, mx + 4, my - 4); }
        g_buttons.push_back({b, k == 0 ? BTN_MIN : BTN_CLOSE});
    }
    add_button(gfx, Gdiplus::RectF(W - 138, 64, 110, 34), L"重新连接", BTN_RECONNECT, false);
    {
        std::wstring lbl = g.status_kind == 1 ? (widen(s.client) + L" 客户端") : L"未连接";
        pill(gfx, lbl, W - 150, 81, ui::PILL, ui::LIGHT_TXT);
    }

    // ---- 内容卡片 ----
    // 布局：我方牌库剩余（最宽，整列）｜ 对方牌库剩余（整列）｜ 对方衍生牌 + 对方本局已出牌
    float y0 = 118, y1 = H - 20, gap = 16;
    float avail = cx1 - cx0 - 2 * gap;
    float wMy = avail * 0.36f, wOpp = avail * 0.30f, wR = avail - wMy - wOpp;
    Gdiplus::RectF rMy(cx0, y0, wMy, y1 - y0), rOpp(cx0 + wMy + gap, y0, wOpp, y1 - y0);
    float rx = rOpp.X + wOpp + gap;
    float hint_h = std::max(140.f, std::min((y1 - y0) * 0.48f, 74.f + std::max<size_t>(1, tr.gen_hints.size()) * 50.f));
    Gdiplus::RectF rHints(rx, y0, wR, hint_h), rPlayed(rx, y0 + hint_h + gap, wR, y1 - y0 - hint_h - gap);

    // 对方衍生牌：局内生成、落在对方手牌 / 牌库的牌，按来源卡给出可能选项（点击看全部选项）
    {
        Gdiplus::RectF in = panel(gfx, rHints, L"对方衍生牌",
                                  tr.gen_hints.empty() ? L"" : (std::to_wstring(tr.gen_hints.size()) + L" 张"));
        Scroller sc(gfx, PNL_HINTS, rHints, in);
        if (tr.gen_hints.empty())
            sc.note(v.in_match ? L"对方通过预报、开发等效果获得的牌会显示在这里" : L"对局开始后显示");
        const float RH = 44;
        for (const auto& h : tr.gen_hints) {
            Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
            sc.y += RH + 6;
            if (!sc.visible(r)) continue;
            const CardGen* gn = gen_of(h.src);
            auto cands = gen_cands(gn);
            std::wstring title = !h.name.empty() ? card_label(h.name, h.id)
                               : !gn ? L"未知衍生牌"
                               : gn->kind == GEN_FORECAST ? L"天气牌（预报）"
                               : L"未知 · " + std::to_wstring(cands.size()) + L" 种可能";
            std::wstring preview;
            if (gn && h.name.empty()) {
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
            std::wstring sub = h.src.empty() ? L"来源未能判断"
                             : (h.exact ? L"来自 " : L"推测来自 ") + card_label(h.src, 0) + (preview.empty() ? L"" : L" · " + preview);
            list_row(gfx, r, L"T" + std::to_wstring(h.turn), ui::NUM, h.name.empty() ? h.src : h.name, title, sub, 58,
                     sc.hot(r) ? 1 : 0);
            bool hand = h.where == LOC_HAND;
            pill(gfx, hand ? L"手牌" : L"牌库", r.X + r.Width - 10, r.Y + RH / 2,
                 hand ? ui::PRIMARY : ui::LIGHT_BTN, hand ? ui::WHITE : ui::LIGHT_TXT, 10.5f);
            std::wstring extra = std::wstring(L"第 ") + std::to_wstring(h.turn) + L" 回合进入对方" + (hand ? L"手牌" : L"牌库");
            if (gn) extra += L"\n" + widen(gn->label);
            if (!h.name.empty()) extra += L"\n已确定：" + card_label(h.name, h.id);
            if (!h.src.empty())
                extra += h.how == HOW_ORDER ? L"\n来源：本回合出牌顺序与 id 序号（回合×1000+第几张）对齐"
                       : h.how == HOW_FIELD ? L"\n来源：游戏记录的生成者（精确）"
                       : h.how == HOW_SPAWN ? L"\n来源：开发选择时机"
                                            : L"\n来源：按出牌时间推测（可能不准）";
            if (id_generated(h.id))
                extra += L"\n第 " + std::to_wstring(id_gen_turn(h.id)) + L" 回合第 " + std::to_wstring(id_gen_seq(h.id))
                       + L" 张生成";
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
        std::wstring sub = k.pos > 0 ? (L"距牌库顶第 " + std::to_wstring(k.pos) + L" 张") : L"位置未知";
        std::wstring nm = k.name.empty() ? L"未知卡牌" : card_label(k.name, k.id);
        list_row(gfx, r, badge, k.pos == 1 ? ui::PRIMARY : ui::NUM, k.name, nm, sub, 58, sc.hot(r) ? 1 : 0);
        bool strong = k.why != WHY_SEEN;
        pill(gfx, WHY_LBL[k.why], r.X + r.Width - 10, r.Y + RH / 2,
             strong ? ui::PRIMARY : ui::LIGHT_BTN, strong ? ui::WHITE : ui::LIGHT_TXT, 10.5f);
        std::wstring extra = std::wstring(sec) + L" · " + WHY_TIP[k.why];
        if (k.name.empty()) extra += L"\n来自隐藏区，玩家无从得知是哪张牌";
        extra += k.pos > 0 ? (L"\n距牌库顶第 " + std::to_wstring(k.pos) + L" 张") : L"\n位置未知（牌库顶方向尚未识别）";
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
        const float RH = 38, GAP = 5;
        for (const auto& e : tr.my_deck) {
            Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
            sc.y += RH + GAP;
            if (!sc.visible(r)) continue;
            std::wstring sub = e.shuffled ? (L"含局内洗入 " + std::to_wstring(e.shuffled) + L" 张") : L"";
            list_row(gfx, r, L"", ui::NUM, e.name, card_label(e.name, 0), sub, 64, sc.hot(r) ? 1 : 0);
            text(gfx, L"×" + std::to_wstring(e.count), Gdiplus::RectF(r.X, r.Y, r.Width - 14, RH), 17,
                 e.count > 1 ? ui::PRIMARY : ui::NUM, true, 2);
            std::wstring extra = L"牌库剩余 " + std::to_wstring(e.count) + L" 张";
            if (e.shuffled) extra += L"（其中局内洗入 " + std::to_wstring(e.shuffled) + L" 张）";
            sc.hover(r, card_tip(e.name, 0, extra));
            sc.click(r, e.name);
        }
        if (tr.my_deck.empty())
            sc.note(v.in_match ? L"牌库已空" : L"对局开始后显示");
        sc.finish();
    }

    // 对方牌库剩余：未知张数 + 牌库顶（按顺序）+ 已知在库（洗入 / 曾公开放回）
    {
        std::vector<const KnownRow*> tops;
        struct InDeck { std::string name; int why; std::string src; int n; };   // 按 (卡名, 原因, 来源) 汇总，按首次出现
        std::vector<InDeck> inside;
        int named = 0;
        for (const auto& k : tr.known) {
            if (k.section != KNOWN_OPP_DECK) continue;
            if (k.why == WHY_REVEALED || k.why == WHY_PLACED) { tops.push_back(&k); named += !k.name.empty(); continue; }
            ++named;
            auto it = std::find_if(inside.begin(), inside.end(), [&](const InDeck& p) {
                return p.name == k.name && p.why == k.why && p.src == k.src; });
            if (it == inside.end()) inside.push_back({k.name, k.why, k.src, 1}); else ++it->n;
        }
        int total = v.in_match ? std::max(0, v.opp_deck_count) : 0;
        int unknown = std::max(0, total - named);
        Gdiplus::RectF in = panel(gfx, rOpp, L"对方牌库剩余", v.in_match ? (std::to_wstring(total) + L" 张") : L"");
        Scroller sc(gfx, PNL_OPP_DECK, rOpp, in);
        {
            float bw = (sc.w() - 8) / 2;
            auto stat = [&](float x, const std::wstring& label, const std::wstring& val, Gdiplus::Color c) {
                Gdiplus::RectF b(x, sc.y, bw, 58);
                fill_round(gfx, b, 12, ui::ROW);
                text(gfx, label, Gdiplus::RectF(b.X + 12, b.Y + 5, b.Width - 20, 18), 11, ui::BODY);
                text(gfx, val, Gdiplus::RectF(b.X + 12, b.Y + 22, b.Width - 20, 30), 22, c, true);
                return b;
            };
            Gdiplus::RectF bu = stat(sc.x(), L"未知卡牌", v.in_match ? std::to_wstring(unknown) : L"—", ui::TITLE);
            stat(sc.x() + bw + 8, L"已知卡牌", v.in_match ? std::to_wstring(named) : L"—", ui::PRIMARY);
            sc.hover(bu, L"牌库总数减去已知卡名的牌\n洗入的牌在被公开打出前一直计为已知（玩家看不到它何时被抽走）");
            sc.y += 66;
        }
        sc.section(L"牌库顶 · 按顺序", tops.empty() ? L"" : (std::to_wstring(tops.size()) + L" 张"));
        if (tops.empty()) sc.note(L"效果置顶或游戏明牌的牌会按顺序显示在这里");
        for (const KnownRow* k : tops) top_row(sc, *k, L"对方牌库");
        sc.y += 4;
        int inside_n = 0;
        for (const auto& p : inside) inside_n += p.n;
        sc.section(L"已知在库 · 位置未知", inside.empty() ? L"" : (std::to_wstring(inside_n) + L" 张"));
        if (inside.empty()) sc.note(L"洗入对方牌库的牌（如衍生加入的牌、抵抗）会汇总在这里");
        const float RH = 38;
        for (const auto& row : inside) {
            Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
            sc.y += RH + 5;
            if (!sc.visible(r)) continue;
            const std::string& nm = row.name;
            int why = row.why, n = row.n;
            std::wstring sub = why == WHY_SHUFFLED ? L"局内洗入" : L"曾公开后回库";
            if (!row.src.empty()) sub += L" · 来自 " + card_label(row.src, 0);
            list_row(gfx, r, L"×" + std::to_wstring(n), ui::PRIMARY, nm, card_label(nm, 0), sub, 58, sc.hot(r) ? 1 : 0);
            bool strong = why == WHY_SHUFFLED;
            pill(gfx, WHY_LBL[why], r.X + r.Width - 10, r.Y + RH / 2,
                 strong ? ui::PRIMARY : ui::LIGHT_BTN, strong ? ui::WHITE : ui::LIGHT_TXT, 10.5f);
            sc.hover(r, card_tip(nm, 0, L"对方牌库 · 已知 " + std::to_wstring(n) + L" 张\n" + WHY_TIP[why]));
            sc.click(r, nm);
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
        text(gfx, L"首出", Gdiplus::RectF(in.X + 4, in.Y - 2, 34, 16), 10.5f, ui::SMALL, false, 1);
        text(gfx, L"卡牌", Gdiplus::RectF(in.X + 78, in.Y - 2, 80, 16), 10.5f, ui::SMALL);
        text(gfx, L"已出", Gdiplus::RectF(x_cnt, in.Y - 2, 40, 16), 10.5f, ui::SMALL, false, 1);
        text(gfx, L"最后来源", Gdiplus::RectF(x_src, in.Y - 2, 60, 16), 10.5f, ui::SMALL, false, 1);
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
            fill_round(gfx, r, 10, hot ? ui::ROW_SEL : ui::ROW);
            Gdiplus::RectF rr = r; rr.Width = x_cnt - r.X - 4;
            list_row(gfx, rr, L"T" + std::to_wstring(gp.first_turn), ui::NUM, gp.name, card_label(gp.name, id0),
                     L"", 0, hot ? 1 : 0);
            text(gfx, L"×" + std::to_wstring(gp.copies), Gdiplus::RectF(x_cnt, r.Y, 40, RH), 16, ui::PRIMARY, true, 1);
            bool gen = gp.last_origin == ORIGIN_GENERATED;
            std::wstring src = origin_short(gp.last_origin);
            float pw = text_width(gfx, src, 10.5f, true) + 12;
            pill(gfx, src, x_src + 30 + pw / 2, r.Y + RH / 2, gen ? ui::PRIMARY : ui::LIGHT_BTN,
                 gen ? ui::WHITE : ui::LIGHT_TXT, 10.5f);
            std::wstring extra = L"第 " + std::to_wstring(gp.first_turn) + L" 回合首次打出 · 共 "
                               + std::to_wstring(gp.copies) + L" 张\n最后一张来源：" + origin_label(gp.last_origin);
            for (size_t r2 : gp.recs) {
                const PlayedCopy& p = tr.opp_copies[r2];
                extra += L"\n  T" + std::to_wstring(p.first_turn) + L"  " + origin_label(p.origin);
            }
            sc.hover(r, card_tip(gp.name, 0, extra));
            sc.click(r, gp.name);
        }
        sc.finish();
    }
    draw_detail(gfx, W, H);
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

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_scale = GetDpiForWindow(hwnd) / 96.0f;
        // Win11：圆角 + 系统阴影（无边框）
        int corner = 2;  // DWMWCP_ROUND
        DwmSetWindowAttribute(hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
        MARGINS m{0, 0, 0, 1};
        DwmExtendFrameIntoClientArea(hwnd, &m);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
        g_tip = CreateWindowW(TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                              CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                              hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (g_tip) {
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
            std::lock_guard<std::mutex> lk(g.mtx);
            for (size_t k = 0; k < g.hovers.size(); ++k)
                if (PtInRect(&g.hovers[k].rc, pt)) { tip = g.hovers[k].tip; hover_idx = (int)k; break; }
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
        if (btn == BTN_DETAIL_CLOSE) g_detail.clear();
        else if (btn == BTN_DETAIL_BACK) { if (!g_detail.empty()) g_detail.pop_back(); }
        else if (btn == BTN_NONE) {
            const ClickInfo* hit = nullptr;
            for (const auto& c : g_clicks) if (c.rc.Contains(p)) hit = &c;
            if (!g_detail.empty() && !g_detail_box.Contains(p)) g_detail.clear();     // 点详情层外部：关闭
            else if (hit) open_detail(hit->card, !g_detail.empty());
        }
        switch (btn) {
        case BTN_MIN: ShowWindow(hwnd, SW_MINIMIZE); break;
        case BTN_CLOSE: PostMessageW(hwnd, WM_CLOSE, 0, 0); break;
        case BTN_RECONNECT: g.reconnect.store(true); break;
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
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int wmain(int argc, wchar_t** argv) {
    // GUI 子系统构建：默认不弹控制台；带诊断参数（--demo 除外）时挂到父进程控制台输出
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--demo") == 0) continue;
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
            raw.zones[0][LOC_HAND] = {{1, "opp_hand_a", 0, true}, {2, "opp_hand_b", 1, false, true}};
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
            check(s.zones[0][LOC_HAND].empty() && v.opp_hand_count == 2, "opp hand -> count only");
            check(s.zones[0][LOC_DECK].empty() && s.deck_ids_left.empty() && v.opp_deck_count == 25, "opp deck -> count only");
            check(s.zones[0][5].empty(), "opp unknown zone dropped");
            check(s.zones[0][LOC_HQ].size() == 1 && s.zones[0][LOC_GRAVE].size() == 1, "opp board/grave kept");
            check(s.zones[1][LOC_HAND].size() == 1, "my hand kept");
            check(s.deck_ids_right.size() == 2 && s.deck_ids_right[0].name == "aa_next"
                  && s.deck_ids_right[0].slot == -1 && s.deck_ids_right[1].slot == -1, "my deck sorted, order hidden");
            check(v.opp_deck_revealed.size() == 1 && v.opp_deck_revealed[0].name == "opp_top_revealed"
                  && v.opp_deck_revealed[0].pos == 2, "opp revealed deck card kept with pos (top=back)");
            check(v.opp_hand_revealed.size() == 1 && v.opp_hand_revealed[0].name == "opp_hand_b", "opp revealed hand card kept");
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

            // ---- MatchTracker：复制 / 来源 / 去向 / 换局 ----
            auto deck_of = [](int from, int n) { Zone z; for (int k = 0; k < n; ++k) z.push_back({from + k, "", k, false}); return z; };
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
            f2.zones[0][LOC_HAND] = {{600, "secret_in_hand", 0, true}};
            tr.update(make_tracker_view(f2, TOP_FRONT));
            check(tr.opp_groups.size() == 1 && tr.opp_groups[0].copies == 3, "copies counted per card id");
            check(tr.opp_groups[0].from_deck == 2 && tr.opp_groups[0].generated == 1, "origin: deck vs generated");
            Snapshot f3 = f2; f3.turn = 4;
            f3.zones[0][LOC_HQ] = {{99, "card_location_berlin", 0, true}};
            f3.zones[0][LOC_FRONT].clear();
            f3.zones[0][LOC_GRAVE] = {{101, "card_unit_x", 0, true}, {103, "card_order_y", 1, true}};
            f3.zones[0][LOC_HAND] = {{600, "secret_in_hand", 0, true}, {500, "card_unit_x", 1, true}};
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
            Snapshot f4 = f3; f4.turn = 4;
            f4.deck_ids_left = deck_of(104, 8);
            f4.deck_ids_left[0].revealed = true;           // 游戏揭示对方牌库顶（名字由 AllCardsInBattle 提供）
            f4.deck_ids_left[0].name = "card_event_fog";
            tr.update(make_tracker_view(f4, TOP_FRONT));
            bool rev_top = false;
            for (const auto& k : tr.known) if (k.section == KNOWN_OPP_DECK && k.why == WHY_REVEALED && k.pos == 1 && k.name == "card_event_fog") rev_top = true;
            check(rev_top, "revealed top-of-deck card shown at top 1");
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
                r.debug_probe_map("AllCardsInBattle");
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
    // 快照输出：独立部署（exe 旁有 assets）写 exe 旁 live；bin/ 构建目录写 ../live
    { std::wstring d = exe_dir() + L"\\live";
      if (GetFileAttributesW((exe_dir() + L"\\assets").c_str()) != INVALID_FILE_ATTRIBUTES) g_live_dir = d;
      else g_live_dir = exe_dir() + L"\\..\\live"; }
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

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"KardsReplicaWindow";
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

    bool demo = false;
    for (int i = 1; i < argc; ++i) if (wcscmp(argv[i], L"--demo") == 0) demo = true;
    if (demo) fill_demo();
    std::thread poll(demo ? [] {} : poll_loop);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    // 窗口关闭即结束整个进程：给轮询线程 1.5s 正常退出，卡住（如读内存阻塞）则直接终止
    g.stop.store(true);
    HANDLE th = (HANDLE)poll.native_handle();
    if (WaitForSingleObject(th, 1500) != WAIT_OBJECT_0) {
        TerminateProcess(GetCurrentProcess(), 0);
    }
    poll.join();

    for (auto& [k, img] : g.images) delete img;
    Gdiplus::GdiplusShutdown(gdp);
    ExitProcess(0);
}
