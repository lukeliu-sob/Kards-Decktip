// ============================================================================
// reader.hpp — 原版 KardsReaderV5（src/kards_reader.cpp）读取引擎的 C++ 代码级复刻
//
// 布局常量取自对 KardsReaderV5.exe 的逆向（attach 管线 0x1400295b0、FName 解码
// 0x14004f710、GObjects 遍历 0x1400741d0）并经活游戏实测；要点汇总见 docs/MAINTENANCE.md。
// 错误消息与原版二进制字符串表逐字一致。只读：OpenProcess(VM_READ|QUERY)。
// ============================================================================
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <bcrypt.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include <set>
#include <cstdio>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <algorithm>
#include <functional>
#include <memory>
#include <iostream>

#pragma comment(lib, "bcrypt.lib")

namespace kards {

// ---- 客户端配置（逆向自 client_profiles.hpp；与 CLIENT_COMPATIBILITY.md 一致）----
struct ClientProfile {
    const char* id;
    const char* sha256;        // 游戏 EXE 完整映像 SHA-256（门禁）
    uint32_t    timestamp;
    uint32_t    image_size;
    uint32_t    interpreter_rva;
    uint32_t    process_event_rva;
    uint32_t    gobjects_rva;
    uint32_t    name_pool_rva;
};

inline constexpr ClientProfile kProfiles[] = {
    {"official",
     "b6f4b6af2af3f9a596182df82abc4e87a2cb51abaff417f558d68e7bbb201305",
     2405152779u, 0x09CC1000u, 0x0159CF30u, 0x0159CA40u, 0x091F91E0u, 0x091156C0u},
    {"steam",
     "9373c561e6840c522e3135f2ec8235a6f71e72e69942e3e505de4e9d433b4391",
     2086439431u, 0x09CF4000u, 0u, 0u, 0x09228EE0u, 0x091453C0u},
    {"steam",
     "eecda7efaba911a62c56aac0a5f1084513798ace726a6296664caf72abf82fe1",
     1270921694u, 0x09CC1000u, 0x0159CEE0u, 0x0159C9F0u, 0x091F91E0u, 0x091156C0u},
};

// ---- 特征码自动定位（未知客户端构建时使用）------------------------------------
// 游戏更新后哈希不在 kProfiles 里：在游戏的可执行节里扫描引擎代码中引用 GObjects /
// FNamePool 的 RIP 相对指令，按命中次数投票，再用活进程校验（FName[0]=="None"、
// 对象数组 sanity、反射能找到核心类）。特征码是 UE5 引擎通用代码形态，
// 对当前 steam 构建实测全部命中正确目标、无误命中（docs/MAINTENANCE.md）。
struct Signature {
    const char* pattern;   // 十六进制字节，?? 为通配
    int disp_off;          // disp32 在匹配内的偏移
    int next_off;          // 引用指令结束位置（目标 = 匹配 RVA + next_off + disp32）
};
inline constexpr Signature kSigGObjects[] = {
    {"48 8B 05 ?? ?? ?? ?? 48 8B 0C C8", 3, 7},   // mov rax,[GObjects.Objects]; mov rcx,[rax+rcx*8]
    {"48 8B 05 ?? ?? ?? ?? 48 8B 14 C8", 3, 7},   // 同上，rdx 变体
};
inline constexpr Signature kSigNamePool[] = {
    {"48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 4C 8B C0 C6 05 ?? ?? ?? ?? 01", 3, 7},  // FNamePool 构造 + bNamePoolInitialized=1
    {"4C 8D 05 ?? ?? ?? ?? EB ?? 48 8D 0D ?? ?? ?? ?? E8", 3, 7},                // 惰性初始化分支
    {"48 8D 05 ?? ?? ?? ?? EB ?? 48 8D 0D ?? ?? ?? ?? E8", 3, 7},
};

using Votes = std::map<uint32_t, int>;   // 目标 RVA → 命中次数

inline std::vector<int> parse_pattern(const char* p) {
    std::vector<int> out;
    for (const char* s = p; *s;) {
        if (*s == ' ') { ++s; continue; }
        if (s[0] == '?') { out.push_back(-1); s += (s[1] == '?') ? 2 : 1; continue; }
        out.push_back((int)strtoul(std::string(s, 2).c_str(), nullptr, 16));
        s += 2;
    }
    return out;
}

// 在一段代码缓冲（起始 RVA = buf_rva）里扫描一组特征码，结果累加进 votes。
// 只统计落在镜像范围 [0, image_size) 内的目标。
template <size_t N>
inline void scan_votes(const uint8_t* buf, size_t n, uint32_t buf_rva, uint32_t image_size,
                       const Signature (&sigs)[N], Votes& votes) {
    for (const Signature& sg : sigs) {
        std::vector<int> pat = parse_pattern(sg.pattern);
        if (pat.empty() || pat[0] < 0 || n < pat.size()) continue;
        const uint8_t first = (uint8_t)pat[0];
        const uint8_t* end = buf + n - pat.size() + 1;
        for (const uint8_t* p = buf; p < end;) {
            p = (const uint8_t*)memchr(p, first, (size_t)(end - p));
            if (!p) break;
            bool ok = true;
            for (size_t k = 1; k < pat.size(); ++k)
                if (pat[k] >= 0 && p[k] != (uint8_t)pat[k]) { ok = false; break; }
            if (ok) {
                int32_t disp; memcpy(&disp, p + sg.disp_off, 4);
                int64_t t = (int64_t)buf_rva + (p - buf) + sg.next_off + disp;
                if (t > 0 && t < (int64_t)image_size) ++votes[(uint32_t)t];
            }
            ++p;
        }
    }
}

// 票数从高到低的候选（最多 max_n 个）
inline std::vector<std::pair<uint32_t, int>> top_votes(const Votes& v, size_t max_n = 3) {
    std::vector<std::pair<uint32_t, int>> out(v.begin(), v.end());
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.second > b.second; });
    if (out.size() > max_n) out.resize(max_n);
    return out;
}

// PE 节表遍历（hdr 为从镜像/文件开头读入的头部字节）
struct PeSection { uint32_t rva, vsize, raw_off, raw_size, flags; };
inline std::vector<PeSection> pe_sections(const uint8_t* hdr, size_t n) {
    std::vector<PeSection> out;
    if (n < 0x40 || hdr[0] != 'M' || hdr[1] != 'Z') return out;
    uint32_t lf; memcpy(&lf, hdr + 0x3C, 4);
    if ((size_t)lf + 0x18 > n || memcmp(hdr + lf, "PE\0\0", 4) != 0) return out;
    uint16_t nsec, opt; memcpy(&nsec, hdr + lf + 6, 2); memcpy(&opt, hdr + lf + 0x14, 2);
    size_t at = (size_t)lf + 0x18 + opt;
    for (uint16_t i = 0; i < nsec && at + 40 <= n; ++i, at += 40) {
        PeSection s;
        memcpy(&s.vsize, hdr + at + 8, 4);  memcpy(&s.rva, hdr + at + 12, 4);
        memcpy(&s.raw_size, hdr + at + 16, 4); memcpy(&s.raw_off, hdr + at + 20, 4);
        memcpy(&s.flags, hdr + at + 36, 4);
        out.push_back(s);
    }
    return out;
}
inline constexpr uint32_t SCN_EXECUTE = 0x20000000;

// 离线：对磁盘上的游戏 EXE 做同样的扫描（--diag-scan <exe> 用，便于游戏更新后先验证）
inline bool scan_exe_file(const std::wstring& path, Votes& gobj, Votes& pool) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{}; GetFileSizeEx(f, &sz);
    std::vector<uint8_t> file((size_t)sz.QuadPart);
    size_t got = 0;
    while (got < file.size()) {
        DWORD n = 0, want = (DWORD)std::min<size_t>(file.size() - got, 64u << 20);
        if (!ReadFile(f, file.data() + got, want, &n, nullptr) || n == 0) break;
        got += n;
    }
    CloseHandle(f);
    if (got != file.size()) return false;
    auto secs = pe_sections(file.data(), std::min<size_t>(file.size(), 0x1000));
    uint32_t lf; memcpy(&lf, file.data() + 0x3C, 4);
    uint32_t image_size; memcpy(&image_size, file.data() + lf + 0x50, 4);
    for (const PeSection& s : secs) {
        if (!(s.flags & SCN_EXECUTE) || (size_t)s.raw_off + s.raw_size > file.size()) continue;
        size_t n = std::min(s.raw_size, s.vsize);
        scan_votes(file.data() + s.raw_off, n, s.rva, image_size, kSigGObjects, gobj);
        scan_votes(file.data() + s.raw_off, n, s.rva, image_size, kSigNamePool, pool);
    }
    return !secs.empty();
}

// ---- 原版错误消息（EXE 字符串表复原）--------------------------------------
inline constexpr const char* MSG_NOT_RUNNING   = "KARDS is not running";
inline constexpr const char* MSG_MULTIPLE      = "Multiple KARDS processes; use --pid ID";
inline constexpr const char* MSG_OPEN_FAILED   = "OpenProcess read access failed: ";
inline constexpr const char* MSG_MODULE_ENUM   = "Module enumeration failed";
inline constexpr const char* MSG_MAIN_MODULE   = "Main module not found";
inline constexpr const char* MSG_PE_HEADER     = "Invalid remote PE header";
inline constexpr const char* MSG_NT_HEADER     = "Invalid remote NT header";
inline constexpr const char* MSG_UNSUPPORTED   = "Unsupported client SHA256: ";
inline constexpr const char* MSG_UPDATE        = "; update the client profile before connecting";
inline constexpr const char* MSG_SCAN_FAILED   = "; automatic offset discovery failed (see docs/MAINTENANCE.md)";
inline constexpr const char* MSG_IDENTITY      = "Remote image identity differs from the selected client profile";
inline constexpr const char* MSG_NAME_POOL     = "Name pool sanity check failed";
inline constexpr const char* MSG_OBJ_ARRAY     = "Object array sanity check failed";
inline constexpr const char* MSG_BLOCK_RANGE   = "Name block index out of range";
inline constexpr const char* MSG_FNAME_LEN     = "Invalid FName entry length";
inline constexpr const char* MSG_CORE_CLASSES  = "Core game classes were not found";
inline constexpr const char* MSG_READ_FAILED   = "Remote read failed";

// 对局模式（E_GameMode）从 read_mode_raw 的原值取：主菜单 WBP_NUI_Playbar_C.SelectedGameMode 优先；没有（游戏启动后直接
// 重连进对局、主菜单还没建）时用开战时传给对局关卡的 BP_LevelParameters_C.GameModeParameters.CurrentGameMode。-1 = 没读到
inline int game_mode_from_raw(const std::string& raw) {
    for (const char* key : {"SelectedGameMode=", "CurrentGameMode="}) {
        const size_t p = raw.find(key);
        const size_t q = p == std::string::npos ? p : p + strlen(key);
        if (q != std::string::npos && q < raw.size() && isdigit((unsigned char)raw[q])) return atoi(raw.c_str() + q);
    }
    return -1;
}

// ---- 字段偏移（runtime-metadata.json 反射实测）-----------------------------
inline constexpr uint32_t CARD_NAME_FIELD   = 80;    // NameProperty (FName)
inline constexpr uint32_t CARD_CARD_ID      = 612;   // IntProperty
inline constexpr uint32_t CARD_CARD_SEEN    = 608;   // BoolProperty
inline constexpr uint32_t CARD_LOCATION     = 629;   // EnumProperty(1B)
inline constexpr uint32_t CARD_SIDE         = 630;   // EnumProperty(1B)
inline constexpr uint32_t CARD_LOCATION_NUM = 632;   // IntProperty
inline constexpr uint32_t GS_DECK_LEFT      = 1184;  // TArray<int32>
inline constexpr uint32_t GS_DECK_RIGHT     = 1168;
inline constexpr uint32_t GS_TURN_NUMBER    = 1668;
inline constexpr uint32_t GS_MATCH_FINISHED = 1672;
inline constexpr uint32_t LOGIC_LOCAL_SIDE  = 1489;  // BP_Logic_C.LocalPlayerSide

inline constexpr const wchar_t* GAME_MODULE = L"kards-win64-shipping.exe";

struct ReaderError : std::runtime_error {
    explicit ReaderError(const std::string& m) : std::runtime_error(m) {}
};

struct Card {
    uint64_t    ptr = 0;
    int32_t     card_id = 0;
    std::string name;      // UObject FName 文本
    int         side = -1, location = -1, slot = -1;
    bool        seen = false;
    bool        revealed = false;   // BaseCardObject.isRevealed（游戏对本方公开的明牌，如牌库顶被揭示）
    int32_t     spawner = -1;       // 生成者 cardID（反射到生成者字段时才有；-1 = 无 / 不支持）
    uint32_t    spawn_sig = 0;      // spawnCardChosen 的哈希（0 = 空）。只用于检测“刚完成开发 / 选择”的时机，
                                    // 不保留文字：选中的是哪张牌属于隐藏信息
    // 战斗数值（仅反射，-1 = 不支持）。实测：maxAttack / maxDefense 随增益变化，是卡面显示的攻防上限；
    // attack / defense 是卡牌基础值，受伤不会改变它们（当前血量的字段尚未找到）
    int32_t     max_attack = -1, max_defense = -1;
    int32_t     attack_count = -1;  // attackCountThisTurn：本回合已攻击次数（回合开始清零）
    int32_t     op_count = -1;      // customJson 里的 operationCount（豹式防磁的本局行动次数，卡面显示的加费由它算）；-1 = 没有
    int32_t     target = -1;        // CurrentTarget → 卡牌 id（我方瞄准 / 攻击时才有；对方攻击时实测为空）
    int32_t     cost = -1, cost_buff = -1;   // kredits / kreditsBuff：手牌里的费用（实测进场后 kredits 变 0）
    int8_t      covert = -1;        // hasCovert（隐蔽）：1 / 0，-1 = 未反射到。隐蔽中 = covert == 1 且未 isRevealed（蓝图 IsUnrevealedCovertCard）
    int32_t     eff_cost = -1;      // 计入 buffsFromCards 后的实际花费（仅我方与对方已揭示明牌计算；-1 = 未反射 / 未计算）
};

// spawner：生成这张牌的卡牌实例 id（BaseCardObject 上的生成者字段，反射得到；-1 = 无 / 不支持）
// spawn_sig：spawnCardChosen 的哈希（0 = 空），见 Card
struct ZoneCard { int32_t id; std::string name; int slot; bool seen; bool revealed = false; int32_t spawner = -1;
                  uint32_t spawn_sig = 0;
                  int32_t max_attack = -1, max_defense = -1, attack_count = -1, target = -1;
                  int32_t cost = -1, cost_buff = -1; int32_t op_count = -1;
                  int8_t covert = -1;                        // hasCovert，见 Card::covert
                  int32_t eff_cost = -1; };                   // 实际花费，见 Card::eff_cost
using Zone = std::vector<ZoneCard>;

// 场上卡牌显示对象（BP_BoardCard_C）伤害队列里的一条（damageQueueStruct）：受伤 / 治疗动画排队用，
// 约 5 秒后清空。NewValue 是结算后的防御（当前血量），attackerID 是造成伤害的卡牌
struct DamageEntry {
    int32_t id = -1;          // 受伤的卡牌（总部卡也有显示对象）
    int amount = 0;
    bool heal = false;        // bPositive
    int new_value = -1;       // NewValue
    int32_t attacker = -1;    // attackerID（0 / -1 = 无）
    std::string kind;         // type（FString）
    bool shock = false;       // wasShock
    double time = 0;          // damageTime：同一条的唯一键
};

// 战斗日志（BP_History_C）的一条：画面左侧战斗日志的数据，整局累计（见 MAINTENANCE.md“战斗日志”）。
// 只有 id，不读条目里的卡牌快照对象（对方被抽到 / 被开发的牌的快照是隐藏信息）
struct BattleLogEntry {
    int32_t idx = 0;                 // 条目序号（从 1 起，按发生顺序）
    std::string type;                // EntryType：drawcard / choosecard / attack / damage / destroy ...
    int32_t inst = -1;               // 发起者（InstigatorID）
    int owner = -1;                  // OwnedByME：1 我方 0 对方 -1 未读到
    int turn = -1;                   // 第一次读到这条时的回合（接入时已有的为 -1）
    std::vector<int32_t> affected;   // 受影响的牌（新生成的牌 / 目标）
};

// 对局动作流（BP_OnlineMatch_C.AllMatchActions，见 MAINTENANCE.md“对局动作流”）：整局的玩家操作，按发生顺序。
// 自己的操作带服务器结算出的子动作（抽牌 / 生成 / 攻击结果……）；对方的操作只有操作本身（出哪张、打谁）。
// 原值含隐藏信息：动作参数里的两位卡牌代码可还原卡牌种类（对方开发选了哪张）、子动作的 cardType 可能是对方隐藏的牌，
// 只能由 make_tracker_view 过滤后使用
struct ActionKV { std::string name; int32_t value = -1; std::string text; };   // 数值在 value（-1 = 无），文字在 text
struct MatchSubAction { std::string name; std::vector<ActionKV> values; };       // ZAction*
struct MatchAction {
    int32_t idx = 0;                 // 在 AllMatchActions 里的下标（从 0 起）
    int32_t action_id = -1;          // 服务器序号（收到的动作 = 下标；本地发出的为 -1）
    std::string type;                // 动作类型：完整名或缩写（PC / AC / ML / HT / CS，见 XActionNamesCompactToFull）
    int32_t player = 0;              // 玩家 id
    std::vector<ActionKV> data;      // 动作参数（键名多为 "0" "1" …，按类型解释）
    std::vector<MatchSubAction> subs;
};

// 竞技场选牌界面（/Game/Maps/DraftDeck 的 BP_DraftDeckCreation_C，MAINTENANCE.md 第 7 节“选牌过程”）。
// 本轮候选与已选的牌都是选牌时画面上就有的信息，与对局无关（不在对局时也读）
struct DraftOption {
    std::string name;                // 内部卡名；空 = 这个位置读不出卡名
    int index = -1;                  // 界面上的位置（0 起 = A / B / C）
    int copies = 1;                  // 选它得到几张（BP_DraftingCard_C.CardCount，“×2”的候选为 2）
    // 卡牌在游戏画面上的矩形（占视口的比例：中心 x / y、宽、高）；cx < 0 = 没算出来（没找到相机）
    float cx = -1, cy = -1, w = 0, h = 0;
};
struct DraftState {
    bool supported = false;          // 选牌界面类已加载（进过选牌界面）
    bool found = false;              // 有选牌界面实例
    int can_pick = -1;               // CanPick：1 可以选 / 0 不可选（动画中）/ -1 未读到
    int total = -1;                  // TotalCardCount（-1 = 未读到）；含第一轮选的总部（40 = 总部 + 39 张）
    std::vector<DraftOption> options;     // 本轮候选，按界面位置
    std::map<std::string, int> picked;    // 已选的牌：内部卡名 → 张数
    int picked_total = 0;
    bool picked_supported = false;   // 读到了已选的牌（PickedCards）
    std::string source;              // 候选取自哪里："CurrentCards" / "BP_DraftingCard_C" / 空（诊断用）
};

// 排行榜（B-076，MAINTENANCE.md 第 8 节）：游戏里打开过的天梯 / 锦标赛排行榜，界面上本来就能看到的公开信息，与对局无关。
// 服务器回包（KardsSession.GetLeaders / GetOfficers / GetKnockoutLeaderboard）落在哪个对象上没实测过，所以按反射通用地找：
// 类名含 Leader / Officer / Knockout / Tourn / KardsSession 的运行时对象上，元素结构体名像排行榜条目的数组
struct LeaderRow {
    int rank = -1;                   // 名次（1 起）；读不到时按数组顺序
    std::string name;                // 玩家名
    long long score = -1;            // 分数（elo / 总分 / 星数，按读到的字段）；-1 = 没有
    int wins = -1;                   // 胜场；-1 = 没有
};
struct LeaderBoard {
    std::string kind;                // "ladder" 天梯（军官俱乐部）/ "knockout" 淘汰赛 / "tourney" 锦标赛
    std::string source;              // 来源（类名.属性名，诊断与去重用）
    std::string score_field;         // 分数取自哪个字段（elo / total_score / stars …）；空 = 没有分数
    int season = -1;                 // 赛季号（同一对象上的 Season ID，军官俱乐部有）；-1 = 没有
    std::vector<LeaderRow> rows;     // 按名次
};
// 对局结算（MatchControllerV2.EndDetails：EndOfMatchDetails）：段位 / 星 / 军官俱乐部名次与分数的前后值，-1 = 没读到。
// 服务器结算后才更新，下一局开始前保留上一局的值（竞技场实测全为 -1，MAINTENANCE.md 第 7 节）
struct RankEnd {
    bool supported = false;          // 反射到了 EndDetails
    int old_rank = -1, new_rank = -1, old_stars = -1, new_stars = -1;
    int old_club_rank = -1, new_club_rank = -1, old_club_elo = -1, new_club_elo = -1, season_wins = -1;
    bool valid() const { return new_rank >= 0 || new_club_rank >= 0 || new_stars >= 0; }
    std::string sig() const {        // 比较用：全部数值拼起来
        char b[128];
        snprintf(b, sizeof b, "%d,%d,%d,%d,%d,%d,%d,%d,%d", old_rank, new_rank, old_stars, new_stars, old_club_rank, new_club_rank,
                 old_club_elo, new_club_elo, season_wins);
        return b;
    }
};

// ---- 游戏枚举（运行时从 UEnum 对象读出，--diag-enums 可复核）--------------
// ESideEnum:         0 NotAvailable, 1 left, 2 right
// ECardLocationEnum: 0 NotAvailable, 1 Deck_Left, 2 Deck_Right, 3 Hand_Left, 4 Hand_Right,
//                    5 Board_HQLeft, 6 Board_HQRight, 7 Board_Frontline, 8 Discard, 9 Deck
enum : int { ZONE_HAND = 0, ZONE_DECK = 1, ZONE_HQ = 2, ZONE_GRAVE = 3, ZONE_FRONT = 4 };

// (side, location) → (归属方下标, 语义牌区)；返回 false 表示非对局 / 无效
inline bool map_card_zone(int side, int location, int& owner, int& zone) {
    owner = (side == 1) ? 0 : (side == 2) ? 1 : -1;
    switch (location) {
    case 1: zone = ZONE_DECK;  if (owner < 0) owner = 0; break;
    case 2: zone = ZONE_DECK;  if (owner < 0) owner = 1; break;
    case 3: zone = ZONE_HAND;  if (owner < 0) owner = 0; break;
    case 4: zone = ZONE_HAND;  if (owner < 0) owner = 1; break;
    case 5: zone = ZONE_HQ;    if (owner < 0) owner = 0; break;   // Board_HQLeft：总部区（含驻守单位）
    case 6: zone = ZONE_HQ;    if (owner < 0) owner = 1; break;   // Board_HQRight
    case 7: zone = ZONE_FRONT; break;                             // Board_Frontline：前线（双方共用）
    case 8: zone = ZONE_GRAVE; break;
    case 9: zone = ZONE_DECK;  break;
    default: return false;
    }
    return owner >= 0;
}

// 我方的一套卡组（B-078，游戏的 DeckHeader）：id 改卡组后不变；code 是游戏的卡组代码（含预备牌，见 deck_code_cards）；
// last_played 是 FDateTime 的 Ticks（0 = 没读到）
struct UserDeck { long long id = -1; std::string name, main, ally, code; long long last_played = 0; };

struct Snapshot {
    std::string client;         // "official"/"steam"
    uint32_t    pid = 0;
    std::string exe_digest;     // 游戏 EXE 的 SHA-256（游戏版本标识，对局记录 header 的 game_build）
    std::string mode_raw;       // 对局模式候选字段的原值（每局读一次，MAINTENANCE.md“预备模式”）
    std::string match_type;     // 服务器对局类型（MatchController.match.match_type：竞技场 "draft"）；空 = 没读到
    long long   match_id = -1;  // 服务器对局编号
    // 服务器下发的环境数据（B-082，对局记录 header 的 session / server_config，供离线模拟器重放）：卡池轮换计划 / 禁用卡 /
    // 登录时服务器时间（sim_session_json）与服务器配置（sim_config_json）的 JSON。登录级数据，不是对局信息；每局（match_id 变化时）
    // 读一次，各帧共用同一份；nullptr = 还没读到
    std::shared_ptr<const std::string> server_session, server_config;
    // 静态卡库顺序（B-084，离线模拟器用）：AllStaticCardsSortedByName 的卡名 JSON 数组与其 FNV-1a 哈希（16 位十六进制）。
    // 全局卡库数据，不含对局信息；每个 GameState 读一次，nullptr / 空 = 还没读到
    std::shared_ptr<const std::string> static_order; std::string static_order_hash;
    int ai_type = -1;           // 大厅类型 EAIMatchType（0 无 1 训练 2 教程 3 对战（匹配转人机）4 竞技场 5 战役 6 解锁）；-1 = 没读到
    int pvp_type = -1;          // 大厅类型 EPVPMatchType（0 无 1 对战 2 竞技场 3 挑战（好友）4 锦标赛 5 MiniSitNGo）；-1 = 没读到
    int tournament_id = -1;     // BP_MatchData_C.TournamentID（钢铁赛等淘汰赛里也是 0，用途未知）
    int unranked = -1;          // BP_MatchData_C.unranked（对战的休闲模式开关）；-1 = 没读到
    std::string knockout_status;   // 淘汰赛进度 KnockoutStatus.status：in_lobby / round_one / round_two / round_three / champion / loss_1..3
    int knockout_tourney = -1;     // 淘汰赛编号：KnockoutStatus.currentTournamentID（出局后为 -1），没有时取 current_knockout_tourney.ID
    // 我方全部套牌（B-078）：出战选卡组界面的卡组按钮（W_MatchDeckSelectionDeckButton_C.DeckHeader），不在对局时约每 10 秒读一次；
    // 只在读到的那一帧非空（由 g_decks 合并缓存）
    std::vector<UserDeck> decks;
    // 出战选卡组界面当前选中的我方套牌（B-078，W_UserDeckSelection_C.DeckHeader）：玩家自己的套牌名，菜单里读到后一直保留到换选；
    // id ≤ 0 = 没读到。开局时由对局记录核对国家后写进 header（对局中游戏可能已换了界面，所以不清空）
    long long my_deck_id = -1;
    std::string my_deck_name, my_deck_main, my_deck_ally;
    std::string knockout_name;     // 淘汰赛英文名（"Iron Tournament - November 2026"；钢铁赛 Iron / 闪击赛 Blitz / 练兵赛 Boot Camp / 经典赛 Classic / 乱斗赛 Brawl）
    int arena_wins = -1, arena_losses = -1;   // 本轮竞技场战绩（结算后约 8 秒更新；菜单里也读）；-1 = 没读到
    int         game_mode = -1; // WBP_NUI_Playbar_C.SelectedGameMode（E_GameMode：1 训练 2 对战 3 竞技场 4 战役 6 战斗代码 8 锦标赛）；-1 未读到
    int         local_side = -1;   // 0=left 1=right -1=不在对局（ESideEnum 1/2/0）
    int         turn = -1;
    int         deck_left = -1, deck_right = -1;
    bool        finished = false;
    Zone deck_ids_left, deck_ids_right;   // 权威牌库（GS.DeckCardIDs_*）
    // 归属方(0=left,1=right) × 语义牌区 ZONE_*（由 ECardLocationEnum 映射）
    Zone zones[2][8];
    int  total_cards = 0;
    uint64_t match_key = 0;    // BP_GameState_Battle_C 对象地址；换局即变化
    bool full_scan = false;    // 本帧是否重新扫描 GObjects 定位 Logic
    bool stable = true;        // 连读两次一致
    bool revealed_supported = false;   // isRevealed 反射成功（否则明牌功能不可用）
    bool covert_supported = false;     // hasCovert 反射成功（ZoneCard.covert 可用；否则隐蔽状态只能按卡面推测）
    std::string spawner_prop;          // 反射到的生成者字段名（空 = 不支持，衍生牌按时间窗口归因）
    bool spawn_chosen_supported = false;   // spawnCardChosen 反射成功（开发 / 选择时机可用）
    // ---- 对局状态（仅反射；-1 = 不支持 / 未读到）。side 值同 ESideEnum：1 left 2 right ----
    int winner_side = -1;          // BP_Logic_C.winnerSide：0 未分胜负
    int pregame_state = -1;        // BP_Logic_C.PreGameState：实测 2 开场、3 调度、4 对战
    int local_turn = -1;           // GS.IsLocalClientTurn：1 = 本地玩家的回合
    int starting_side = -1;        // GS.startingSide：先手方
    int main_faction[2] = {-1, -1}, ally_faction[2] = {-1, -1};   // [left,right]，EFactionEnum
    int hq_damaged_turn[2] = {-1, -1};   // GS.HQ_DamagedThisTurn_*：本回合该方总部累计受到的伤害
    int fatigue[2] = {-1, -1};           // GS.FatigueDamage*：下一次疲劳伤害
    std::vector<int32_t> destroyed[2];   // GS.DestroyedCardsIDs_*：本局被摧毁的卡牌 id（按归属方）
    bool destroyed_supported = false;
    int op_kredits_spent = -1;           // GS.OperationKreditsSpentThisTurn：本回合行动方在单位行动上花的费用
    int slots_lost[2] = {0, 0};          // 本局因卡牌效果失去过的指挥点槽数（GS.KreditSlotsLost_* 的绝对值；不支持时为 0）
    int ui_kredits_mine = -1, ui_kredits_enemy = -1;   // BP_Widget_Battle_HUD_C.my/enemyLastKreditVisuals（界面显示的费用）
    std::vector<DamageEntry> damage;     // 场上卡牌显示层当前排队的伤害 / 治疗（含隐藏信息过滤前的全部场上牌）
    bool damage_supported = false;
    std::vector<BattleLogEntry> battle_log;   // 本局战斗日志（按条目序号升序）；只有 id
    bool battle_log_supported = false;
    std::vector<MatchAction> actions;    // 本局动作流（原值，含隐藏信息）
    bool actions_supported = false;
    DraftState draft;                    // 竞技场选牌界面（不在对局时也读；玩家看得到的信息）
    std::vector<LeaderBoard> boards;     // 读到的排行榜（B-076；不在对局时约每 10 秒重新找一次，对局中沿用）
    bool boards_supported = false;       // 本次连接扫描过排行榜（false = 还没扫过）
    RankEnd rank_end;                    // 上一局的结算段位（EndDetails）
    std::string error;         // 空 = 成功
};

class Reader {
public:
    ~Reader() { detach(); }

    const ClientProfile* profile() const { return profile_; }   // 自动定位时为 nullptr
    const std::string& client_id() const { return client_id_; }
    bool auto_located() const { return auto_located_; }
    uint32_t gobjects_rva() const { return gobjects_rva_; }
    uint32_t name_pool_rva() const { return name_pool_rva_; }
    const std::string& exe_digest() const { return digest_; }
    uint32_t pid_of() const { return pid_; }
    // 已连接的游戏进程是否还在运行（读取出错时区分“进程退出”与“一帧读到正在回收的对象”）
    bool process_alive() const { DWORD c = 0; return handle_ && GetExitCodeProcess(handle_, &c) && c == STILL_ACTIVE; }
    bool force_scan = false;   // 诊断用：即使哈希已知也走特征码定位

    // 完整 attach 管线（复刻 0x1400295b0 顺序）
    void attach(uint32_t want_pid = 0) {
        profile_ = nullptr; base_ = 0; auto_located_ = false; client_id_.clear();
        fname_cache_.clear(); cls_name_cache_.clear(); super_cache_.clear();   // 重连可能是新进程
        gs_ = logic_ = card_cls_ = gs_scan_fallback_ = 0; layout_ = Layout(); frame_ = 0; last_logic_scan_ = -1000;
        mode_key_ = 0; mode_raw_.clear(); mc_ = ds_ = md_ = ks_ = 0; mc_found_ = false; mc_scan_ = mi_frame_ = -1000;
        ai_off_ = pvp_off_ = -1; lobby_tried_ = false;
        srv_mid_ = -1; srv_sess_.reset(); srv_cfg_.reset();
        so_key_ = 0; so_.reset(); so_hash_.clear(); so_off_ = -1; so_try_ = -1000;
        uds_ = 0; uds_scan_ = udk_scan_ = -1000; mi_deck_id_ = -1; mi_deck_name_.clear(); mi_deck_main_.clear(); mi_deck_ally_.clear();
        hist_ = 0; hist_cache_.clear(); card_first_.clear(); om_ = 0; act_cache_.clear();
        hud_cls_ = 0; huds_.clear(); hud_my_off_ = hud_enemy_off_ = -1;
        bc_cls_ = 0; bc_id_off_ = bc_q_off_ = -1; dq_ = DQ(); board_cards_.clear(); bc_ids_.clear();
        last_bc_scan_ = last_bc_resolve_ = -1000;
        draft_cls_ = dcard_cls_ = 0; draft_objs_.clear(); dcard_objs_.clear(); dl_ = DraftLayout();
        lb_cls_.clear(); lb_rows_.clear(); lb_found_.clear(); lb_cache_.clear(); lb_scan_ = lb_read_ = -1000; lb_scanned_ = false;
        mc_end_ = PropInfo{}; end_fields_.clear(); mi_rank_ = RankEnd();
        count_off_.clear(); cam_ = CamLayout(); cam_cls_ = 0; cam_objs_.clear(); pov_ = Pov();
        std::vector<uint32_t> pids = find_game_pids();
        if (pids.empty()) throw ReaderError(MSG_NOT_RUNNING);
        if (want_pid) {
            bool ok = false;
            for (uint32_t p : pids) if (p == want_pid) ok = true;
            if (!ok) throw ReaderError(MSG_NOT_RUNNING);
            pid_ = want_pid;
        } else {
            if (pids.size() > 1) throw ReaderError(MSG_MULTIPLE);
            pid_ = pids[0];
        }
        handle_ = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid_);
        if (!handle_) throw ReaderError(std::string(MSG_OPEN_FAILED) + std::to_string(GetLastError()));
        if (!find_main_module()) throw ReaderError(MSG_MAIN_MODULE);
        validate_remote_pe();
        profile_ = gate_remote_hash();
        if (profile_ && !force_scan) {
            gobjects_rva_ = profile_->gobjects_rva;
            name_pool_rva_ = profile_->name_pool_rva;
            client_id_ = profile_->id;
        } else {
            locate_by_signature();            // 未知构建：特征码定位 + 活进程校验，失败抛 MSG_UNSUPPORTED
        }
        if (fname(0) != "None") throw ReaderError(MSG_NAME_POOL);          // 原版 0x14002a335
        if (!object_array_ok()) throw ReaderError(MSG_OBJ_ARRAY);
        resolve_layout();
        find_logic();
    }

    void detach() {
        if (handle_) { CloseHandle(handle_); handle_ = nullptr; }
    }

    // ---- 对局快照 --------------------------------------------------------
    // 复刻原版读取路径（kards_reader.cpp 0x14005a5e0 / 0x14002cab0）：
    //   BP_Logic_C(GObjects) → GameStateRef → BP_GameState_Battle_C.AllCardsInBattle
    //   (TMap<int32 cardID, BaseCardObject*>)。不再遍历全部 BaseCardObject——
    //   菜单 / 旧局残留对象不在当前 GameState 的映射里，自然被排除。
    // 每帧连读两次，一致才采用（原版 stable_between_reads / "Card changed during read"）。
    static constexpr int LOGIC_RESCAN_FRAMES = 20;   // 250ms × 20 ≈ 5s 重新定位 Logic
    Snapshot take_snapshot() {
        // 布局不完整（启动时还在菜单，对局蓝图类未加载 → AllCardsInBattle 等反射不到）：每约 5 秒重新解析一次
        const bool incomplete = layout_.resolved && (layout_.gs_map < 0 || !layout_.gs_cls || !layout_.card_cls || !layout_.logic_cls);
        if (!layout_.resolved || (incomplete && frame_ - last_layout_try_ >= LOGIC_RESCAN_FRAMES)) {
            resolve_layout();
            last_layout_try_ = frame_;
        }
        ++frame_;
        const bool alive = logic_alive();
        const int scan_gap = !alive ? ((logic_ || !draft_objs_.empty()) ? 1 : 2) : LOGIC_RESCAN_FRAMES;
        if (frame_ - last_logic_scan_ >= scan_gap) find_logic();
        read_match();
        // 战斗日志：每帧增量读；没有生成者字段时，用它给局内生成的牌补上生成者 id
        bool from_log = false;
        if (hist_) {
            const bool fill_first = card_first_.empty();
            for (const Card& c : cards_) card_first_.emplace(c.card_id, fill_first ? -1 : frame_);
            read_history();
        }
        read_actions();
        if (layout_.c_spawner < 0 && hist_) {
            std::map<int32_t, int> side_of;
            for (const Card& c : cards_) side_of.emplace(c.card_id, c.side);
            const auto src = history_sources(hist_cache_, side_of, card_first_);
            from_log = !hist_cache_.empty();
            for (Card& c : cards_) {
                auto it = src.find(c.card_id);
                if (it != src.end()) c.spawner = it->second;
            }
        }

        Snapshot s;
        s.match_key = gs_;
        s.full_scan = (frame_ == last_logic_scan_);
        s.client = client_id_.empty() ? "?" : client_id_;
        s.pid = pid_;
        s.exe_digest = digest_;
        // 对局模式：换局时读一次；没读到就在对局进行中约每 5 秒重读（结束后不再读：那时的菜单可能已换了选择）
        if (gs_ && (gs_ != mode_key_ || (!finished_ && game_mode_from_raw(mode_raw_) < 0 && frame_ - mode_try_ >= LOGIC_RESCAN_FRAMES))) {
            if (gs_ != mode_key_) { cls_name_cache_.clear(); super_cache_.clear(); }   // 换局清类指针缓存，防 GC 复用地址
            mode_key_ = gs_; mode_raw_ = read_mode_raw(); mode_try_ = frame_;
        }
        if (gs_) {
            s.mode_raw = mode_raw_;
            s.game_mode = game_mode_from_raw(mode_raw_);
        }
        read_match_info(s);
        read_static_order();
        s.static_order = so_; s.static_order_hash = so_hash_;
        s.local_side = gs_ ? ((local_side_ == 1) ? 0 : (local_side_ == 2) ? 1 : -1) : -1;
        s.finished = finished_;
        s.turn = turn_; s.deck_left = deck_left_; s.deck_right = deck_right_;
        s.stable = stable_;
        s.revealed_supported = layout_.c_revealed >= 0;
        s.covert_supported = layout_.c_covert >= 0;
        s.spawner_prop = layout_.c_spawner >= 0 ? layout_.c_spawner_name : from_log ? "battlelog" : "";
        s.spawn_chosen_supported = layout_.c_spawn_chosen >= 0;
        s.battle_log_supported = hist_ && layout_.h_map >= 0;
        s.actions_supported = om_ && layout_.om_all >= 0;
        if (gs_) for (const auto& c : act_cache_) s.actions.push_back(c.a);
        if (gs_)
            for (const auto& [idx, h] : hist_cache_) {
                if (h.type.empty()) continue;
                BattleLogEntry e{idx, h.type, h.inst, h.owner, h.turn, {}};
                for (const auto& a : h.affected) e.affected.push_back(a.first);
                s.battle_log.push_back(std::move(e));
            }
        // DeckCardIDs 的元素从卡牌表取卡名等字段（同一 id 取第一份，与下面分区一致）。
        // 新生成进牌库的牌（如流星的复制）可能已在 DeckCardIDs 里、但归属方 / 位置还没映射到牌区，所以身材 / 费用也带上
        std::unordered_map<int32_t, const Card*> id2card;
        for (const Card& c : cards_) id2card.emplace(c.card_id, &c);
        std::unordered_set<int32_t> placed_ids;   // 一个 id 只进一个区一次（防御：读数里出现重复时只取第一份）
        for (const Card& c : cards_) {
            int owner, zone;
            if (!map_card_zone(c.side, c.location, owner, zone)) continue;
            if (!placed_ids.insert(c.card_id).second) continue;
            s.zones[owner][zone].push_back({c.card_id, c.name, c.slot, c.seen, c.revealed, c.spawner, c.spawn_sig,
                                            c.max_attack, c.max_defense, c.attack_count, c.target, c.cost, c.cost_buff, c.op_count,
                                            c.covert, c.eff_cost});
            s.total_cards++;
        }
        // 权威牌库：DeckCardIDs_Left/Right（TArray<int32>）
        if (gs_) {
            auto read_deck = [&](int32_t off, Zone& out) {
                if (off < 0) return;
                try {
                    uint64_t data = u64(gs_ + off);
                    int32_t n = i32(gs_ + off + 8);
                    if (!data || n < 0 || n > 200) return;
                    std::vector<int32_t> ids((size_t)n);
                    if (n && !read(data, ids.data(), ids.size() * 4)) return;
                    for (int i = 0; i < n; ++i) {
                        auto it = id2card.find(ids[i]);
                        if (it == id2card.end()) { out.push_back({ids[i], "", i, false}); continue; }
                        const Card& c = *it->second;
                        out.push_back({ids[i], c.name, i, c.seen, c.revealed, c.spawner, 0,
                                       c.max_attack, c.max_defense, -1, -1, c.cost, c.cost_buff, -1,
                                       c.covert, c.eff_cost});
                    }
                } catch (...) {}
            };
            read_deck(layout_.gs_deck_l, s.deck_ids_left);
            read_deck(layout_.gs_deck_r, s.deck_ids_right);
            read_battle_state(s);
        }
        read_draft(s.draft);
        read_leaderboards(s);
        for (auto& side : s.zones)
            for (auto& z : side)
                std::sort(z.begin(), z.end(), [](const ZoneCard& a, const ZoneCard& b){ return a.slot < b.slot; });
        return s;
    }

    // 对局状态字段（反射到才读；任何一项失败只留 -1，不影响卡牌读数）
    void read_battle_state(Snapshot& s) {
        const Layout& L = layout_;
        auto rd8 = [&](uint64_t obj, int32_t off) { int v = -1; if (obj && off >= 0) try { v = u8(obj + off); } catch (...) {} return v; };
        auto rd32 = [&](uint64_t obj, int32_t off) { int v = -1; if (obj && off >= 0) try { v = i32(obj + off); } catch (...) {} return v; };
        s.winner_side = rd8(logic_, L.lg_winner);
        s.pregame_state = rd8(logic_, L.lg_pregame);
        if (L.gs_local_turn >= 0) { int b = rd8(gs_, L.gs_local_turn); s.local_turn = b < 0 ? -1 : (b & L.gs_local_turn_mask) ? 1 : 0; }
        s.starting_side = rd8(gs_, L.gs_start_side);
        s.main_faction[0] = rd8(gs_, L.gs_fac_main_l); s.main_faction[1] = rd8(gs_, L.gs_fac_main_r);
        s.ally_faction[0] = rd8(gs_, L.gs_fac_ally_l); s.ally_faction[1] = rd8(gs_, L.gs_fac_ally_r);
        s.hq_damaged_turn[0] = rd32(gs_, L.gs_hq_dmg_l); s.hq_damaged_turn[1] = rd32(gs_, L.gs_hq_dmg_r);
        s.fatigue[0] = rd32(gs_, L.gs_fatigue_l); s.fatigue[1] = rd32(gs_, L.gs_fatigue_r);
        s.destroyed_supported = L.gs_destroyed_l >= 0 && L.gs_destroyed_r >= 0;
        auto rd_arr = [&](int32_t off, std::vector<int32_t>& out) {
            if (off < 0) return;
            try {
                uint64_t data = u64(gs_ + off);
                int32_t n = i32(gs_ + off + 8);
                if (!data || n <= 0 || n > 400) return;
                out.resize((size_t)n);
                if (!read(data, out.data(), out.size() * 4)) out.clear();
            } catch (...) { out.clear(); }
        };
        rd_arr(L.gs_destroyed_l, s.destroyed[0]);
        rd_arr(L.gs_destroyed_r, s.destroyed[1]);
        s.op_kredits_spent = rd32(gs_, L.gs_op_spent);
        // KreditSlotsLost_*：只有 LoseKreditSlot 会改它（失去时累计成负数，额外获得不动它）；游戏自己的
        // getKreditSlotsLostBySide 返回 Abs(...)（字节码实测），所以这里同样取绝对值
        if (L.gs_slots_lost_l >= 0) s.slots_lost[0] = std::abs(rd32(gs_, L.gs_slots_lost_l));
        if (L.gs_slots_lost_r >= 0) s.slots_lost[1] = std::abs(rd32(gs_, L.gs_slots_lost_r));
        read_board_damage(s);
        if (hud_cls_ && !huds_.empty()) {
            const HudCand* best = nullptr;
            for (auto& h : huds_) {
                if (!is_instance_of(h.ptr, hud_cls_, "BP_Widget_Battle_HUD_C")) { h.alive = false; continue; }
                h.alive = true;
                int a = rd32(h.ptr, hud_my_off_), b = rd32(h.ptr, hud_enemy_off_);
                if (a != h.my || b != h.enemy) { if (h.my != -2) h.changed = frame_; h.my = a; h.enemy = b; }
                if (!best || h.changed >= best->changed) best = &h;
            }
            if (best) { s.ui_kredits_mine = best->my; s.ui_kredits_enemy = best->enemy; }
        }
    }

    // ---- 场上卡牌显示对象：伤害队列 ----------------------------------------------------
    // BP_BoardCard_C 与卡牌 id 之间没有映射，只能扫对象表找实例（约 0.25s）：场上出现没见过的卡牌 id 时重扫
    // （最多每 2 秒一次），平时每帧只读缓存的十几个对象。类和结构体只在进入对局后加载，找不到就每 5 秒再试
    void resolve_board_layout() {
        if (bc_cls_ || frame_ - last_bc_resolve_ < LOGIC_RESCAN_FRAMES) return;
        last_bc_resolve_ = frame_;
        uint64_t cls = find_class("BP_BoardCard_C");
        uint64_t st = find_class("damageQueueStruct");
        if (!cls || !st) return;
        PropInfo id = find_property(cls, "CardID"), q = find_property(cls, "damage queue");
        if (id.offset < 0 || q.offset < 0) return;
        DQ d;
        try { d.size = i32(st + 0x58); } catch (...) { return; }
        for_each_property(st, [&](const std::string& nm, const PropInfo& p) {
            auto is = [&](const char* pre) { return nm.rfind(pre, 0) == 0; };
            if (is("Amount_")) d.amount = p.offset;
            else if (is("bPositive_")) { d.pos = p.offset; try { uint8_t bo = u8(p.field + 0x71), fm = u8(p.field + 0x73); if (fm) { d.pos += bo; d.pos_mask = fm; } } catch (...) {} }
            else if (is("NewValue_")) d.newv = p.offset;
            else if (is("attackerID_")) d.attacker = p.offset;
            else if (is("type_")) d.type = p.offset;
            else if (is("damageTime_")) d.time = p.offset;
            else if (is("wasShock_")) { d.shock = p.offset; try { uint8_t bo = u8(p.field + 0x71), fm = u8(p.field + 0x73); if (fm) { d.shock += bo; d.shock_mask = fm; } } catch (...) {} }
            return false;
        });
        if (d.size <= 0 || d.size > 256 || d.amount < 0 || d.newv < 0 || d.time < 0) return;
        bc_cls_ = cls; bc_id_off_ = id.offset; bc_q_off_ = q.offset; dq_ = d;
    }
    void scan_board_cards() {
        last_bc_scan_ = frame_;
        board_cards_.clear(); bc_ids_.clear();
        for_each_object([&](int32_t, uint64_t ptr) {
            UObjectHead u;
            if (!uobject(ptr, u) || !u.cls) return;
            if (u.cls != bc_cls_ && class_name_cached(u.cls).find("BoardCard") == std::string::npos) return;
            if (!is_subclass(u.cls, bc_cls_, "BP_BoardCard_C")) return;
            std::string on;
            try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
            if (on.rfind("Default__", 0) == 0) return;
            board_cards_.push_back(ptr);
            try { bc_ids_.insert(i32(ptr + bc_id_off_)); } catch (...) {}
        });
    }
    void read_board_damage(Snapshot& s) {
        resolve_board_layout();
        if (!bc_cls_) return;
        s.damage_supported = true;
        bool unseen = false;
        for (const Card& c : cards_) if (c.location >= 5 && c.location <= 7 && !bc_ids_.count(c.card_id)) unseen = true;
        if ((unseen && frame_ - last_bc_scan_ >= 8) || frame_ - last_bc_scan_ >= 4 * LOGIC_RESCAN_FRAMES) scan_board_cards();
        const DQ& d = dq_;
        for (uint64_t bc : board_cards_) {
            UObjectHead u;
            if (!uobject(bc, u) || !u.cls) continue;
            int32_t id; uint64_t data; int32_t n;
            if (!read(bc + bc_id_off_, &id, 4) || !read(bc + bc_q_off_, &data, 8) || !read(bc + bc_q_off_ + 8, &n, 4)) continue;
            if (!data || n <= 0 || n > 32) continue;
            std::vector<uint8_t> buf((size_t)n * d.size);
            if (!read(data, buf.data(), buf.size())) continue;
            for (int k = 0; k < n; ++k) {
                const uint8_t* e = buf.data() + (size_t)k * d.size;
                DamageEntry de;
                de.id = id;
                memcpy(&de.amount, e + d.amount, 4);
                memcpy(&de.new_value, e + d.newv, 4);
                memcpy(&de.time, e + d.time, 8);
                if (d.pos >= 0) de.heal = (e[d.pos] & d.pos_mask) != 0;
                if (d.shock >= 0) de.shock = (e[d.shock] & d.shock_mask) != 0;
                if (d.attacker >= 0) memcpy(&de.attacker, e + d.attacker, 4);
                if (d.type >= 0) {
                    uint64_t sp; int32_t sn;
                    memcpy(&sp, e + d.type, 8); memcpy(&sn, e + d.type + 8, 4);
                    if (sp && sn > 1 && sn <= 64) {
                        wchar_t w[64];
                        if (read(sp, w, (size_t)sn * 2))
                            for (int j = 0; j < sn - 1 && w[j]; ++j) de.kind += (w[j] < 128) ? (char)w[j] : '?';
                    }
                }
                s.damage.push_back(std::move(de));
            }
        }
    }

    // 布局诊断：反射得到的偏移与内置常量的对照
    std::vector<std::string> layout_report() {
        if (!layout_.resolved) resolve_layout();
        return layout_.notes;
    }

    // ---- 反射属性查找（偏移取证自原版 0x1400659f0，已在活游戏验证）----
    // UClass/UStruct: SuperStruct @+0x40, ChildProperties(FField*) @+0x50, PropertiesSize @+0x58
    // FField（本引擎自定义布局，非标准 UE5）:
    //   ClassPrivate(FFieldClass*) @+0x08（类型名 = u32@*ptr 的 FName）
    //   Next @+0x18，NamePrivate FName @+0x20(index)/+0x24(number)
    //   ElementSize @+0x34，Offset_Internal @+0x44
    // FBoolProperty: ByteOffset @+0x71, FieldMask @+0x73
    struct PropInfo { int32_t offset = -1, size = 0; std::string type; uint64_t field = 0; };

    uint64_t find_class(const std::string& name) {
        uint64_t found = 0;
        for_each_object([&](int32_t, uint64_t ptr) {
            if (found) return;
            UObjectHead u;
            if (!uobject(ptr, u) || !u.cls) return;
            const std::string& cn = class_name_cached(u.cls);
            if (cn != "Class" && cn != "BlueprintGeneratedClass" && cn != "WidgetBlueprintGeneratedClass"
                && cn != "UserDefinedStruct" && cn != "ScriptStruct") return;   // 结构体也有 ChildProperties，可同样列字段
            try { if (fname(u.name_idx, u.name_num) == name) found = ptr; } catch (...) {}
        });
        return found;
    }

    template <typename Fn>
    void for_each_property(uint64_t cls, Fn&& fn) {
        int guard_cls = 0;
        for (uint64_t st = cls; st && guard_cls < 64; st = super_of(st), ++guard_cls) {   // SuperStruct@+0x40
            int32_t class_size = -1;
            try { class_size = i32(st + 0x58); } catch (...) {}                 // PropertiesSize
            int guard = 0;
            for (uint64_t f = safe_u64(st + 0x50); f && guard < 4096; f = safe_u64(f + 0x18), ++guard) {  // ChildProperties/Next@+0x18
                PropInfo p;
                p.field = f;
                try {
                    p.offset = i32(f + 0x44);        // Offset_Internal
                    p.size   = i32(f + 0x34);        // ElementSize
                    uint64_t fc = safe_u64(f + 0x08); // ClassPrivate → 属性类型名
                    if (fc) p.type = fname(u32(fc), u32(fc + 4));
                    std::string nm = fname(u32(f + 0x20), u32(f + 0x24));  // NamePrivate
                    if (class_size >= 0 && p.offset >= 0 && p.size > 0 &&
                        (int64_t)p.offset + p.size > class_size) {
                        // 原版 "Property outside reflected object size" — 跳过越界项
                        continue;
                    }
                    if (fn(nm, p)) return;
                } catch (const ReaderError&) {
                    continue;   // 单字段读失败不中断整链（残句/游离 FField）
                }
            }
            if (guard >= 4096) throw ReaderError("Reflection field loop");
        }
        if (guard_cls >= 64) throw ReaderError("Class inheritance loop");
    }

    uint64_t safe_u64(uint64_t a) {
        try { return u64(a); } catch (const ReaderError&) { return 0; }
    }

    PropInfo find_property(uint64_t cls, const std::string& name) {
        PropInfo out;
        for_each_property(cls, [&](const std::string& nm, const PropInfo& p) {
            if (nm == name) { out = p; return true; }
            return false;
        });
        return out;
    }

    std::vector<std::string> diag_props(const std::string& cls_name) {
        std::vector<std::string> out;
        uint64_t cls = find_class(cls_name);
        if (!cls) { out.push_back("class not found: " + cls_name); return out; }
        for_each_property(cls, [&](const std::string& nm, const PropInfo& p) {
            out.push_back(nm + " offset=" + std::to_string(p.offset) + " size=" + std::to_string(p.size)
                          + " type=" + p.type);
            return false;
        });
        return out;
    }

    // 诊断：列出名字含 filter 的 UEnum / UserDefinedEnum 的枚举项。
    // UEnum: UField(0x30) → CppType FString(0x30,16B) → Names TArray<TPair<FName,int64>> @0x40
    std::vector<std::string> diag_enums(const std::string& filter) {
        std::vector<std::string> out;
        for_each_object([&](int32_t, uint64_t ptr) {
            UObjectHead u;
            if (!uobject(ptr, u) || !u.cls) return;
            const std::string& cn = class_name_cached(u.cls);
            if (cn != "Enum" && cn != "UserDefinedEnum") return;
            std::string nm;
            try { nm = fname(u.name_idx, u.name_num); } catch (...) { return; }
            std::string lower = nm, f = filter;
            for (auto& ch : lower) ch = (char)tolower((unsigned char)ch);
            for (auto& ch : f) ch = (char)tolower((unsigned char)ch);
            if (lower.find(f) == std::string::npos) return;
            std::string line = cn + " " + nm + ":";
            try {
                uint64_t data = u64(ptr + 0x40);
                int32_t n = i32(ptr + 0x48);
                if (!data || n <= 0 || n > 256) { line += " (names unreadable)"; out.push_back(line); return; }
                for (int32_t k = 0; k < n; ++k) {
                    uint32_t ni = u32(data + (uint64_t)k * 16), nn = u32(data + (uint64_t)k * 16 + 4);
                    int64_t val = (int64_t)u64(data + (uint64_t)k * 16 + 8);
                    line += " " + fname(ni, nn) + "=" + std::to_string(val);
                }
            } catch (...) { line += " (read error)"; }
            out.push_back(line);
        });
        return out;
    }

    // 诊断（第二阶段字段探查）：按名字反射读取 Logic / GameState / 场上卡牌的候选字段，返回 key → 值。
    // 只读公开信息：卡牌只取总部区 / 前线（location 5/6/7）上的，外加双方总部卡；手牌 / 牌库一律不读。
    std::map<std::string, std::string> diag_battle_values() {
        std::map<std::string, std::string> out;
        take_snapshot();
        auto val = [&](uint64_t obj, uint64_t cls, const std::string& prop) -> std::string {
            if (!obj || !cls) return "?";
            PropInfo p = find_property(cls, prop);
            if (p.offset < 0) return "n/a";
            try {
                if (p.type == "IntProperty") return std::to_string(i32(obj + p.offset));
                if (p.type == "EnumProperty" || p.type == "ByteProperty") return std::to_string(u8(obj + p.offset));
                if (p.type == "BoolProperty") {
                    int32_t off = p.offset; uint8_t mask = 0xFF;
                    try { uint8_t bo = u8(p.field + 0x71), fm = u8(p.field + 0x73); if (fm) { off += bo; mask = fm; } } catch (...) {}
                    return (u8(obj + off) & mask) ? "1" : "0";
                }
                if (p.type == "ObjectProperty") {
                    uint64_t o = u64(obj + p.offset);
                    if (!o) return "null";
                    for (const Card& c : cards_) if (c.ptr == o) return "card#" + std::to_string(c.card_id);
                    return "obj:" + class_of(o);
                }
                if (p.type == "ArrayProperty") return "len=" + std::to_string(i32(obj + p.offset + 8));
                if (p.type == "MapProperty" || p.type == "SetProperty") return "num=" + std::to_string(i32(obj + p.offset + 8));
            } catch (...) { return "err"; }
            return p.type;
        };
        static const char* LOGIC[] = {"winnerSide", "activeSide", "mySide", "enemySide", "PlayState", "PreGameState",
                                      "kreditsValidate_Left", "kreditsValidate_Right", "MaxKreditsConst",
                                      "numberOfMulligansDone", "myTurnHasStarted", "cardBeingPlayedFromHand",
                                      "myLocationCardID", "enemyLocationCardID", "OpponentIdleTurns", "LocalPlayerSide"};
        static const char* GS[] = {"IsLocalClientTurn", "startingSide", "ReconnectHiddenEnemyKreditsByTurnNumber", "CurrentTurnNumberInBattle", "MatchFinished",
                                   "FrontlineOwner", "LeftMainFaction", "LeftAllyFaction", "RightMainFaction", "RightAllyFaction",
                                   "HQ_DamagedThisTurn_Left", "HQ_DamagedThisTurn_Right", "KreditSlotsLost_Left",
                                   "KreditSlotsLost_Right", "FatigueDamageLeft", "FatigueDamageRight",
                                   "OperationKreditsSpentThisTurn", "Left_HQ_CardID", "Rgith_HQ_CardID",
                                   "Left_HQ_Card_Ref", "Right_HQ_Card_Ref", "DestroyedCardsIDs_Left", "DestroyedCardsIDs_Right",
                                   "DestroyedCardIDsByTurnNumber", "cardsPlayedTurnMapped", "ElapsedTime", "UnitDestroyedThisTurn"};
        static const char* CARD[] = {"attack", "defense", "maxAttack", "maxDefense", "kredits", "operationCost",
                                     "attackLeft", "attackCountThisTurn", "hasAttackedThisTurn", "hasBeenAttackedThisTurn",
                                     "pinnedTurns", "enterPlayOnTurn", "CurrentTarget", "targetOverride"};
        for (const char* k : LOGIC) out[std::string("logic.") + k] = val(logic_, layout_.logic_cls, k);
        for (const char* k : GS) out[std::string("gs.") + k] = val(gs_, layout_.gs_cls, k);
        {   // 界面层：费用控件 / 场上卡牌显示对象（BP_BoardCard_C 只为场上的公开牌创建）
            static const char* KCLS[] = {"BP_Widget_Battle_HUD_C", "W_BattleKredit_C", "BP_BoardCard_C"};
            uint64_t kc[3] = {0, 0, 0};
            for_each_object([&](int32_t, uint64_t ptr) {
                UObjectHead u;
                if (!uobject(ptr, u) || !u.cls) return;
                const std::string& cn = class_name_cached(u.cls);
                if (cn != "BlueprintGeneratedClass" && cn != "WidgetBlueprintGeneratedClass") return;
                std::string nm;
                try { nm = fname(u.name_idx, u.name_num); } catch (...) { return; }
                for (int k = 0; k < 3; ++k) if (nm == KCLS[k]) kc[k] = ptr;
            });
            static const char* P_HUD[] = {"myLastKreditVisuals", "enemyLastKreditVisuals"};
            static const char* P_KR[] = {"KreditsValue", "maxKreditsValue", "tmpNewKredit", "tmpNewMaxKredit", "kreditGap"};
            static const char* P_BC[] = {"CardID", "tmpBeforeDefense", "tmpDefenseChanged", "damage queue", "oldTotalOperationCost"};
            int n_kr = 0;
            for_each_object([&](int32_t idx, uint64_t ptr) {
                UObjectHead u;
                if (!uobject(ptr, u) || !u.cls) return;
                int k = -1;
                for (int j = 0; j < 3; ++j) if (kc[j] && is_instance_of(ptr, kc[j], KCLS[j])) k = j;
                if (k < 0) return;
                std::string on;
                try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
                if (on.rfind("Default__", 0) == 0) return;
                if (k == 0) for (const char* pn : P_HUD) out[std::string("hud.") + pn] = val(ptr, kc[0], pn);
                if (k == 1) { std::string pre = "kredit_widget" + std::to_string(n_kr++) + "(#" + std::to_string(idx) + ").";
                              for (const char* pn : P_KR) out[pre + pn] = val(ptr, kc[1], pn); }
                if (k == 2) {
                    std::string id = val(ptr, kc[2], "CardID");
                    for (const char* pn : P_BC) if (strcmp(pn, "CardID")) out["boardcard." + id + "." + pn] = val(ptr, kc[2], pn);
                }
            });
        }
        for (const Card& c : cards_) {
            if (c.location < 5 || c.location > 7) continue;
            std::string pre = "card." + std::to_string(c.card_id) + "(" + c.name + ",side" + std::to_string(c.side)
                              + ",loc" + std::to_string(c.location) + ").";
            for (const char* k : CARD) out[pre + k] = val(c.ptr, layout_.card_cls, k);
        }
        return out;
    }

    // 诊断：TArray 属性的元素类型与内容（类默认对象 + 全部实例）。FArrayProperty::Inner 的位置按
    // “指针指向的 FField 类型名以 Property 结尾”探测（本引擎 FProperty 基类 0x70 字节，Inner 预计在 +0x70）
    std::vector<std::string> diag_array(const std::string& cls_name, const std::string& prop) {
        std::vector<std::string> out;
        uint64_t cls = find_class(cls_name);
        if (!cls) { out.push_back("class not found: " + cls_name); return out; }
        PropInfo p = find_property(cls, prop);
        if (p.offset < 0) { out.push_back("property not found: " + prop); return out; }
        uint64_t inner = 0; std::string itype; int32_t isize = 0, ioff = -1;
        for (int32_t o = 0x48; o <= 0xA0 && !inner; o += 8) {
            uint64_t q = safe_u64(p.field + o);
            if (!q) continue;
            try {
                uint64_t fc = safe_u64(q + 0x08);
                if (!fc) continue;
                std::string t = fname(u32(fc), u32(fc + 4));
                if (t.size() > 8 && t.compare(t.size() - 8, 8, "Property") == 0) {
                    inner = q; itype = t; isize = i32(q + 0x34); ioff = o;
                }
            } catch (...) {}
        }
        out.push_back(prop + " offset=" + std::to_string(p.offset) + " inner@+" + std::to_string(ioff) + " type=" + itype
                      + " size=" + std::to_string(isize));
        // ClassProperty / ObjectProperty 的 PropertyClass（元素约束的基类），同样探测
        if (inner) for (int32_t o = 0x70; o <= 0x90; o += 8) {
            uint64_t q = safe_u64(inner + o);
            if (!q) continue;
            std::string c; try { c = class_of(q); } catch (...) { continue; }
            if (c == "Class" || c == "BlueprintGeneratedClass") {
                UObjectHead u; if (uobject(q, u)) try { out.push_back("  inner+" + std::to_string(o) + " -> " + c + " " + fname(u.name_idx, u.name_num)); } catch (...) {}
            }
        }
        if (isize <= 0 || isize > 64) isize = 8;
        auto elem = [&](const uint8_t* e) -> std::string {
            if (itype == "NameProperty") { uint32_t a, b; memcpy(&a, e, 4); memcpy(&b, e + 4, 4); try { return fname(a, b); } catch (...) { return "?name"; } }
            if (itype == "IntProperty") { int32_t v; memcpy(&v, e, 4); return std::to_string(v); }
            if (itype == "StrProperty") {
                uint64_t sp; int32_t sn; memcpy(&sp, e, 8); memcpy(&sn, e + 8, 4);
                std::string s; if (sp && sn > 1 && sn < 256) { std::vector<wchar_t> w((size_t)sn); if (read(sp, w.data(), w.size() * 2)) for (int j = 0; j < sn - 1; ++j) s += w[j] < 128 ? (char)w[j] : '?'; }
                return "\"" + s + "\"";
            }
            uint64_t o; memcpy(&o, e, 8);
            if (!o) return "null";
            UObjectHead u;
            if (!uobject(o, u)) return "ptr?";
            std::string nm; try { nm = fname(u.name_idx, u.name_num); } catch (...) { nm = "?"; }
            for (const Card& c : cards_) if (c.ptr == o) return "card#" + std::to_string(c.card_id) + "(" + c.name + ")";
            try { return class_of(o) + ":" + nm; } catch (...) { return "?:" + nm; }
        };
        for_each_object([&](int32_t idx, uint64_t ptr) {
            UObjectHead u;
            if (!uobject(ptr, u) || u.cls != cls) return;
            std::string on; try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
            std::string line = "#" + std::to_string(idx) + " " + on;
            try {
                uint64_t data = u64(ptr + p.offset); int32_t n = i32(ptr + p.offset + 8);
                line += " len=" + std::to_string(n) + ":";
                if (data && n > 0 && n <= 2000) {
                    std::vector<uint8_t> buf((size_t)n * isize);
                    if (read(data, buf.data(), buf.size()))
                        for (int k = 0; k < n; ++k) line += " " + elem(buf.data() + (size_t)k * isize);
                }
            } catch (...) { line += " err"; }
            out.push_back(line);
        });
        return out;
    }

    // 诊断：蓝图类的函数（UStruct::Children @+0x48，UField::Next @+0x28）与字节码（UStruct::Script，
    // TArray<uint8>，位置探测）。粗扫：字节码里每个 8 字节对齐无关的值若是有效 UObject 指针就打印其类型与名字
    // cls_name == "*"：扫描全部 card_* 蓝图类，只输出构建候选池的函数（引用 GetAllActiveStaticCards）
    std::vector<std::string> diag_script(const std::string& cls_name, int32_t script_off, bool hex) {
        std::vector<std::string> out;
        std::set<uint64_t> all;
        std::vector<std::pair<std::string, uint64_t>> classes;
        for_each_object([&](int32_t, uint64_t ptr) {
            all.insert(ptr);
            if (cls_name != "*") return;
            UObjectHead u;
            if (!uobject(ptr, u) || !u.cls || class_name_cached(u.cls) != "BlueprintGeneratedClass") return;
            try { std::string nm = fname(u.name_idx, u.name_num); if (nm.rfind("card_", 0) == 0) classes.push_back({nm, ptr}); } catch (...) {}
        });
        if (cls_name != "*") {
            uint64_t cls = find_class(cls_name);
            if (!cls) { out.push_back("class not found: " + cls_name); return out; }
            classes.push_back({cls_name, cls});
        }
        for (const auto& [cn, cls] : classes) {
            std::vector<std::string> part;
            bool pool = dump_class_script(cls, all, script_off, hex || cls_name == "*", cls_name == "*", part);
            if (cls_name == "*" && !pool) continue;
            out.push_back("class " + cn);
            out.insert(out.end(), part.begin(), part.end());
        }
        return out;
    }
    bool dump_class_script(uint64_t cls, const std::set<uint64_t>& all, int32_t script_off, bool hex, bool only_pool,
                           std::vector<std::string>& out) {
        bool any_pool = false;
        int guard = 0;
        for (uint64_t fn = safe_u64(cls + 0x48); fn && guard < 512; fn = safe_u64(fn + 0x28), ++guard) {
            std::string fname_s, fcls;
            try { UObjectHead u; if (!uobject(fn, u)) break; fname_s = fname(u.name_idx, u.name_num); fcls = class_of(fn); } catch (...) { break; }
            std::string line = fcls + " " + fname_s;
            uint64_t data = 0; int32_t n = 0;
            try { data = u64(fn + script_off); n = i32(fn + script_off + 8); } catch (...) {}
            line += " script@+" + std::to_string(script_off) + " len=" + std::to_string(n);
            if (!data || n <= 0 || n > 1 << 20) { out.push_back(line); continue; }
            std::vector<uint8_t> b((size_t)n);
            if (!read(data, b.data(), b.size())) { out.push_back(line); out.push_back("  (unreadable)"); continue; }
            size_t head = out.size();
            out.push_back(line);
            if (hex) {
                std::string h; char tmp[4];
                for (int k = 0; k < n; ++k) { snprintf(tmp, sizeof tmp, "%02x", b[k]); h += tmp; if (k % 32 == 31) { out.push_back("  " + h); h.clear(); } }
                if (!h.empty()) out.push_back("  " + h);
            }
            bool fn_pool = false;
            // FName 常量（EX_NameConst 0x21 / EX_VirtualFunction 0x1B / EX_LocalVirtualFunction 0x45 后的 FScriptName）
            for (int k = 0; k + 13 <= n; ++k) {
                if (b[k] != 0x21 && b[k] != 0x1B && b[k] != 0x45) continue;
                uint32_t ci, num; memcpy(&ci, b.data() + k + 1, 4); memcpy(&num, b.data() + k + 9, 4);
                if (num > 64) continue;
                try {
                    std::string nm = fname(ci, num);
                    if (nm.empty() || nm.size() >= 128) continue;
                    out.push_back("  name@" + std::to_string(k + 1) + " " + nm);
                    if (nm == "GetAllActiveStaticCards") fn_pool = true;
                } catch (...) {}
            }
            std::set<uint64_t> seen;
            for (int k = 0; k + 8 <= n; ++k) {
                uint64_t q; memcpy(&q, b.data() + k, 8);
                if (q < 0x10000 || (q >> 48) || !seen.insert(q).second) continue;
                UObjectHead u;
                if (all.count(q)) {
                    try {
                        if (!uobject(q, u)) continue;
                        std::string nm = fname(u.name_idx, u.name_num), c = class_of(q);
                        std::string on; if (u.outer) try { on = object_name(u.outer); } catch (...) {}
                        char hx[24]; snprintf(hx, sizeof hx, "%llx", (unsigned long long)q);
                        out.push_back("  sym " + std::string(hx) + " " + c + " " + (on.empty() ? "" : on + ".") + nm);
                    } catch (...) {}
                } else {
                    // 不是 UObject：可能是 FField*（属性引用）
                    try {
                        uint64_t fc = safe_u64(q + 0x08);
                        if (!fc) continue;
                        std::string t = fname(u32(fc), u32(fc + 4));
                        if (t.find("Property") == std::string::npos) continue;
                        std::string fnm = fname(u32(q + 0x20), u32(q + 0x24));
                        char hx[24]; snprintf(hx, sizeof hx, "%llx", (unsigned long long)q);
                        out.push_back("  sym " + std::string(hx) + " [" + t + "] " + fnm);
                    } catch (...) {}
                }
            }
            if (fn_pool) any_pool = true;
            else if (only_pool) out.resize(head + 1);
        }
        return any_pool;
    }

    // FJsonObject（卡牌 customJson 指向的对象，卡牌蓝图用 JSON_SetInt / JSON_GetInt 存自定义计数）：
    //   Values = TMap<FString, TSharedPtr<FJsonValue>> @+0，元素 40B：Key FString{ptr,num}@0  Value TSharedPtr{obj,ctrl}@16
    //   FJsonValue：vtable@0  EJson Type@8（2 String 3 Number 4 Boolean）  值@16（double / FString / bool）
    // 逐个键调 fn(key, type, number, text)；结构不合理时返回 false
    template <class F> bool json_each(uint64_t obj, F&& fn) {
        if (!obj) return false;
        uint8_t hdr[56];
        if (!read(obj, hdr, sizeof hdr)) return false;
        uint64_t data, secondary; int32_t num, max, max_bits;
        memcpy(&data, hdr, 8); memcpy(&num, hdr + 8, 4); memcpy(&max, hdr + 12, 4);
        memcpy(&secondary, hdr + 32, 8); memcpy(&max_bits, hdr + 44, 4);
        if (num == 0) return true;
        if (!data || num < 0 || num > max || max > 256 || max_bits < 0 || max_bits > 4096) return false;
        uint32_t bits[8] = {0};
        if (max_bits <= 128) memcpy(bits, hdr + 16, 16);
        else if (!secondary || !read(secondary, bits, std::min<size_t>(sizeof bits, ((size_t)max_bits + 31) / 32 * 4))) return false;
        const int32_t lim = std::min<int32_t>(max, 256);
        std::vector<uint8_t> el((size_t)lim * 40);
        if (!read(data, el.data(), el.size())) return false;
        auto rd_str = [&](uint64_t p, int32_t n, std::string& out) {
            if (!p || n <= 1 || n > 128) return false;
            wchar_t w[128];
            if (!read(p, w, (size_t)n * 2)) return false;
            for (int k = 0; k < n - 1; ++k) out += w[k] < 128 ? (char)w[k] : '?';
            return true;
        };
        for (int32_t i = 0; i < lim; ++i) {
            if (i < 256 && !((bits[i / 32] >> (i % 32)) & 1)) continue;
            const uint8_t* e = &el[(size_t)i * 40];
            uint64_t kp, vp; int32_t kn;
            memcpy(&kp, e, 8); memcpy(&kn, e + 8, 4); memcpy(&vp, e + 16, 8);
            std::string key;
            if (!rd_str(kp, kn, key) || !vp) continue;
            uint8_t v[32];
            if (!read(vp, v, sizeof v)) continue;
            int32_t type; memcpy(&type, v + 8, 4);
            double d = 0; std::string text;
            if (type == 3) memcpy(&d, v + 16, 8);
            else if (type == 4) d = v[16] ? 1 : 0;
            else if (type == 2) { uint64_t sp; int32_t sn; memcpy(&sp, v + 16, 8); memcpy(&sn, v + 24, 4); rd_str(sp, sn, text); }
            fn(key, type, d, text);
        }
        return true;
    }
    bool json_number(uint64_t obj, const char* want, double& out) {
        bool found = false;
        try {
            json_each(obj, [&](const std::string& k, int type, double d, const std::string&) {
                if (!found && type == 3 && k == want) { out = d; found = true; }
            });
        } catch (const ReaderError&) {}
        return found;
    }
    // 诊断：某类（含子类）全部实例的 customJson 键值（--diag-json）。输出含对方隐藏牌，只用于本地研究
    std::vector<std::string> diag_json(const std::string& cls_name) {
        std::vector<std::string> out;
        if (!layout_.resolved) resolve_layout();
        uint64_t cls = find_class(cls_name);
        if (!cls) { out.push_back("class not found: " + cls_name); return out; }
        if (layout_.c_json < 0) { out.push_back("customJson not reflected"); return out; }
        int total = 0, with = 0;
        for_each_object([&](int32_t idx, uint64_t ptr) {
            if (!is_instance_of(ptr, cls, cls_name.c_str())) return;
            ++total;
            uint64_t obj = safe_u64(ptr + layout_.c_json);
            if (!obj) return;
            std::string line;
            bool ok = false;
            try {
                ok = json_each(obj, [&](const std::string& k, int type, double d, const std::string& t) {
                    char b[64]; snprintf(b, sizeof b, "%g", d);
                    line += " " + k + "=" + (type == 2 ? "\"" + t + "\"" : type == 3 || type == 4 ? std::string(b) : "<type " + std::to_string(type) + ">");
                });
            } catch (const ReaderError&) {}
            ++with;
            std::string nm; try { nm = object_name(ptr); } catch (...) {}
            out.push_back("#" + std::to_string(idx) + " " + nm + (ok ? "" : " (unreadable)") + line);
        });
        out.push_back("instances=" + std::to_string(total) + " with customJson=" + std::to_string(with));
        return out;
    }

    // 诊断：某类（含子类）全部实例上一个属性的值（Int / Bool / Byte / Enum / Str / Name / Array 长度）
    std::vector<std::string> diag_value(const std::string& cls_name, const std::string& prop) {
        std::vector<std::string> out;
        uint64_t cls = find_class(cls_name);
        if (!cls) { out.push_back("class not found: " + cls_name); return out; }
        PropInfo p = find_property(cls, prop);
        if (p.offset < 0) { out.push_back("property not found: " + prop); return out; }
        out.push_back(prop + " offset=" + std::to_string(p.offset) + " type=" + p.type);
        for_each_object([&](int32_t idx, uint64_t ptr) {
            UObjectHead u;
            if (!uobject(ptr, u) || !u.cls || !is_instance_of(ptr, cls, cls_name.c_str())) return;
            std::string on; try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
            std::string v;
            try {
                const std::string& t = p.type;
                if (t == "IntProperty") v = std::to_string(i32(ptr + p.offset));
                else if (t == "ByteProperty" || t == "EnumProperty") v = std::to_string(u8(ptr + p.offset));
                else if (t == "FloatProperty") {
                    uint32_t b = u32(ptr + p.offset); float f; memcpy(&f, &b, 4);
                    char buf[32]; snprintf(buf, sizeof buf, "%g", (double)f); v = buf;
                } else if (t == "BoolProperty") {
                    int32_t o = p.offset; uint8_t m = 0xFF;
                    try { uint8_t bo = u8(p.field + 0x71), fm = u8(p.field + 0x73); if (fm) { o += bo; m = fm; } } catch (...) {}
                    v = (u8(ptr + o) & m) ? "1" : "0";
                } else if (t == "StrProperty") {
                    uint64_t sp = u64(ptr + p.offset); int32_t n = i32(ptr + p.offset + 8);
                    v = "\"";
                    if (sp && n > 1 && n < 512) { std::vector<wchar_t> w((size_t)n); if (read(sp, w.data(), w.size() * 2)) for (int j = 0; j < n - 1; ++j) v += w[j] < 128 ? (char)w[j] : '?'; }
                    v += "\"";
                } else if (t == "NameProperty") v = fname(u32(ptr + p.offset), u32(ptr + p.offset + 4));
                else if (t == "ArrayProperty" || t == "MapProperty" || t == "SetProperty") v = "num=" + std::to_string(i32(ptr + p.offset + 8));
                else v = t;
            } catch (...) { v = "err"; }
            char addr[24]; snprintf(addr, sizeof addr, " @%llx", (unsigned long long)ptr);
            out.push_back("#" + std::to_string(idx) + " " + class_name_cached(u.cls) + " " + on + addr + " = " + v);
        });
        return out;
    }

    // 诊断：递归展开一个属性的值（数组 / 映射 / 结构体 / 蓝图结构体），用于摸清对局历史、战斗日志等结构。
    // 元素类型从 FField 里按位置探测（与 diag_array 相同）：数组 / 映射的内层属性是类型名以 Property 结尾的 FField，
    // 结构体属性的 Struct 是 UserDefinedStruct / ScriptStruct 对象。卡牌对象打印成 card#id(内部名)
    std::vector<uint64_t> probe_inner_fields(uint64_t field, int want) {
        std::vector<uint64_t> got;
        // 本引擎实测：ArrayProperty 的 Inner @+0x78；MapProperty 的 KeyProp @+0x70、ValueProp @+0x78
        auto is_prop = [&](uint64_t q) {
            std::string t = q ? field_type(q) : "";
            return t.size() > 8 && t.size() < 40 && t.compare(t.size() - 8, 8, "Property") == 0;
        };
        {
            const std::string t = field_type(field);
            uint64_t a = safe_u64(field + 0x70), b = safe_u64(field + 0x78);
            if (t == "MapProperty" && is_prop(a) && is_prop(b)) return {a, b};
            if (t == "ArrayProperty" && is_prop(b)) return {b};
            if (t == "SetProperty" && is_prop(a)) return {a};
        }
        for (int32_t o = 0x48; o <= 0xA0 && (int)got.size() < want; o += 8) {
            uint64_t q = safe_u64(field + o);
            if (!q || q == field) continue;
            try {
                uint64_t fc = safe_u64(q + 0x08);
                if (!fc) continue;
                std::string t = fname(u32(fc), u32(fc + 4));
                if (t.size() > 8 && t.compare(t.size() - 8, 8, "Property") == 0
                    && std::find(got.begin(), got.end(), q) == got.end()) got.push_back(q);
            } catch (...) {}
        }
        return got;
    }
    uint64_t probe_struct_of(uint64_t field) {
        for (int32_t o = 0x60; o <= 0x98; o += 8) {
            uint64_t q = safe_u64(field + o);
            if (!q) continue;
            std::string c; try { c = class_of(q); } catch (...) { continue; }
            if (c == "UserDefinedStruct" || c == "ScriptStruct") return q;
        }
        return 0;
    }
    std::string field_type(uint64_t f) {
        try { uint64_t fc = safe_u64(f + 0x08); return fc ? fname(u32(fc), u32(fc + 4)) : ""; } catch (...) { return ""; }
    }
    std::string fstring_at(uint64_t a) { return "\"" + fstring_raw(a) + "\""; }   // 诊断输出用（带引号）
    std::string fstring_raw(uint64_t a) {
        uint64_t sp = u64(a); int32_t n = i32(a + 8);
        std::string s;
        if (sp && n > 1 && n < 4096) {
            std::vector<wchar_t> w((size_t)n);
            if (read(sp, w.data(), w.size() * 2)) {
                std::wstring ws(w.data(), (size_t)n - 1);
                int m = WideCharToMultiByte(CP_UTF8, 0, ws.data(), (int)ws.size(), nullptr, 0, nullptr, nullptr);
                s.resize((size_t)std::max(0, m));
                if (m > 0) WideCharToMultiByte(CP_UTF8, 0, ws.data(), (int)ws.size(), s.data(), m, nullptr, nullptr);
            }
        }
        return s;
    }
    static std::string short_name(const std::string& n) {   // 蓝图结构体字段名去掉 _数字_GUID 后缀
        size_t p = n.find('_');
        while (p != std::string::npos) {
            size_t q = p + 1;
            while (q < n.size() && isdigit((unsigned char)n[q])) ++q;
            if (q > p + 1 && q < n.size() && n[q] == '_' && n.size() - q - 1 == 32) return n.substr(0, p);
            p = n.find('_', p + 1);
        }
        return n;
    }
    // dump_value 展开数组 / 映射的元素上限：默认 60，环境变量 KARDSTIP_DUMP_MAX 可调大
    // （如完整导出竞技场卡池 CardLibrary.filteredCardsOrdered、收藏 CardLibrary.myCards）
    static int dump_max_elems() {
        static const int v = [] {
            char e[16] = {};
            int x = GetEnvironmentVariableA("KARDSTIP_DUMP_MAX", e, sizeof e) ? atoi(e) : 0;
            return x > 0 ? x : 60;
        }();
        return v;
    }
    static int dump_max_depth() {   // 嵌套展开层数（KARDSTIP_DUMP_DEPTH，默认 4）
        static const int v = [] {
            char e[16] = {};
            int x = GetEnvironmentVariableA("KARDSTIP_DUMP_DEPTH", e, sizeof e) ? atoi(e) : 0;
            return x > 0 ? x : 4;
        }();
        return v;
    }
    std::string dump_value(uint64_t a, uint64_t f, int depth) {
        const std::string t = field_type(f);
        int32_t size = 0; try { size = i32(f + 0x34); } catch (...) {}
        try {
            if (t == "IntProperty") return std::to_string(i32(a));
            if (t == "Int64Property") return std::to_string((long long)u64(a));
            if (t == "FloatProperty") { float v; read(a, &v, 4); return std::to_string(v); }
            if (t == "DoubleProperty") { double v; read(a, &v, 8); return std::to_string(v); }
            if (t == "ByteProperty" || t == "EnumProperty") return std::to_string(u8(a));
            if (t == "BoolProperty") {
                uint8_t bo = 0, fm = 0xFF;
                try { bo = u8(f + 0x71); uint8_t m = u8(f + 0x73); if (m) fm = m; else bo = 0; } catch (...) {}
                return (u8(a + bo) & fm) ? "true" : "false";
            }
            if (t == "StrProperty") return fstring_at(a);
            if (t == "NameProperty") return fname(u32(a), u32(a + 4));
            if (t == "TextProperty") return "<text>";
            if (t == "ObjectProperty" || t == "WeakObjectProperty") {
                uint64_t o = u64(a);
                if (t == "WeakObjectProperty") return "weak";
                if (!o) return "null";
                for (const Card& c : cards_) if (c.ptr == o) return "card#" + std::to_string(c.card_id) + "(" + c.name + ")";
                UObjectHead u; if (!uobject(o, u)) return "ptr?";
                std::string nm; try { nm = fname(u.name_idx, u.name_num); } catch (...) { nm = "?"; }
                std::string cn; try { cn = class_of(o); } catch (...) { cn = "?"; }
                if (layout_.card_cls && is_instance_of(o, layout_.card_cls, "BaseCardObject")) {
                    int32_t id = -1; try { id = i32(o + layout_.c_id); } catch (...) {}
                    std::string cnm; try { cnm = fname(u32(o + layout_.c_name), u32(o + layout_.c_name + 4)); } catch (...) {}
                    return "card#" + std::to_string(id) + "(" + cnm + ")";
                }
                return cn + ":" + nm;
            }
            if (depth > dump_max_depth()) return "...";
            if (t == "StructProperty") {
                uint64_t st = probe_struct_of(f);
                if (!st) return "struct?";
                std::string s = "{";
                bool first = true;
                for_each_property(st, [&](const std::string& nm, const PropInfo& p) {
                    if (!first) s += ", ";
                    first = false;
                    s += short_name(nm) + "=" + dump_value(a + p.offset, p.field, depth + 1);
                    return false;
                });
                return s + "}";
            }
            if (t == "ArrayProperty" || t == "SetProperty") {
                auto in = probe_inner_fields(f, 1);
                if (in.empty()) return "[?]";
                int32_t es = i32(in[0] + 0x34);
                uint64_t data = u64(a); int32_t n = i32(a + 8);
                int32_t stride = es;
                if (t == "SetProperty") stride = (es + 8 + 7) / 8 * 8;   // TSetElement：值 + HashNextId + HashIndex
                const int kMax = dump_max_elems();
                std::string s = "[" + std::to_string(n) + ":";
                for (int k = 0; data && k < n && k < kMax; ++k) s += " " + dump_value(data + (uint64_t)k * stride, in[0], depth + 1);
                if (n > kMax) s += " ...";
                return s + "]";
            }
            if (t == "MapProperty") {
                auto in = probe_inner_fields(f, 2);
                if (in.size() < 2) return "{map?}";
                int32_t ks = i32(in[0] + 0x34), vs = i32(in[1] + 0x34);
                int32_t valign = vs >= 8 ? 8 : vs >= 4 ? 4 : 1;
                int32_t voff = (ks + valign - 1) / valign * valign;
                int32_t stride = (voff + vs + 7) / 8 * 8 + 8;            // TPair + HashNextId + HashIndex
                uint64_t data = u64(a); int32_t n = i32(a + 8);
                // 稀疏数组的空槽：AllocationFlags（内联 4 个 dword @+16，超出时为二级指针 @+32）
                int32_t mx = i32(a + 12), max_bits = i32(a + 44);
                if (max_bits < 0 || max_bits > 65536) max_bits = 0;
                std::vector<uint32_t> bits(std::max<size_t>(4, (size_t)(std::max(max_bits, mx) + 31) / 32 + 1), 0);   // 内联标志读 16 字节
                if (max_bits <= 128) read(a + 16, bits.data(), 16);
                else { uint64_t sec = u64(a + 32); if (sec) read(sec, bits.data(), ((size_t)(max_bits + 31) / 32) * 4); }
                std::string s = "{" + std::to_string(n) + ":";
                int shown = 0;
                const int kMax = dump_max_elems();
                for (int k = 0; data && k < mx && shown < kMax; ++k) {
                    if (!((bits[(size_t)k / 32] >> (k % 32)) & 1)) continue;
                    uint64_t e = data + (uint64_t)k * stride;
                    s += " " + dump_value(e, in[0], depth + 1) + "=>" + dump_value(e + voff, in[1], depth + 1) + ";";
                    ++shown;
                }
                return s + "}";
            }
        } catch (...) { return "err"; }
        return t + "(" + std::to_string(size) + ")";
    }
    // 对局模式候选字段（尚未确认取值，MAINTENANCE.md“预备模式”）：取各类第一个非默认实例的原值（dump_value 格式），
    // 拼成“类.字段=值;…”。遍历全部对象，只在换局时调用一次
    std::string read_mode_raw() {
        static const char* const kCand[][2] = {{"KardsGameInstance2", "MatchType"}, {"WBP_NUI_Playbar_C", "SelectedGameMode"},
                                               {"BP_LevelParameters_C", "GameModeParameters"}};
        std::string out;
        for (const auto& c : kCand) {
            std::string val;
            try {
                const uint64_t cls = find_class(c[0]);
                const PropInfo p = cls ? find_property(cls, c[1]) : PropInfo{};
                if (p.offset >= 0)
                    for_each_object([&](int32_t, uint64_t ptr) {
                        if (!val.empty()) return;
                        UObjectHead u;
                        if (!uobject(ptr, u) || !u.cls || !is_instance_of(ptr, cls, c[0])) return;
                        std::string on; try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
                        if (on.rfind("Default__", 0) == 0) return;
                        // 控件蓝图 WidgetTree 里的模板实例是从包加载的（RF_WasLoaded），值恒为默认；只取运行时创建的
                        if (u.flags & 0x80000) return;
                        val = dump_value(ptr + p.offset, p.field, 0);
                        if (val.empty()) val = "\"\"";
                    });
            } catch (...) {}
            if (val.size() > 120) val.resize(120);
            if (!out.empty()) out += ";";
            out += std::string(c[0]) + "." + c[1] + "=" + val;
        }
        return out;
    }
    // ---- match info ----
    // 对局控制器（MatchControllerV2，蓝图子类 MatchController_C，在 StartingLevel 常驻）与竞技场开始界面
    // （W_DraftStartScreen_C，游戏实例下的运行时控件）上的对局 / 竞技场字段，2026-11-17 打两局竞技场实测（MAINTENANCE.md 第 7 节
    // “竞技场对局”）：match.match_type（竞技场 "draft"）/ match_id；DraftStatus {wins, losses} 与开始界面的 wins / losses
    // 是本轮竞技场的战绩，对局结束约 8 秒后（服务器回包）才更新。对象按需找一次（菜单里也读：结算后的战绩在离开对局后才到），
    // 之后每秒读一次标量
    // 对局控制器的大厅类型（B-072，MAINTENANCE.md 第 7 节“对局模式的原生字段”）：原生 MatchControllerV2 上两个没有反射的字节，
    // EAIMatchType（EnterAILobby 写）与 EPVPMatchType（EnterPVPLobby 写）。偏移不写死：找到 UFunction isAIMatch / isDraftMatch，
    // 取它的原生实现（UFunction 里指向模块代码、以 mov rax,[rdx+20h] 开头的指针），解析其中的 cmp byte ptr [rcx+disp32], imm8。
    // 实测 isAIMatch = [0xC28] != 0、isDraftMatch = [0xC29] == 2。want_imm 校验比较的常数；-1 = 没找到
    int32_t native_cmp_offset(uint64_t owner_cls, const char* fn, int want_imm) {
        int32_t found = -1;
        if (!owner_cls || !base_ || !size_of_image_) return -1;
        for_each_object([&](int32_t, uint64_t ptr) {
            if (found >= 0) return;
            UObjectHead u;
            if (!uobject(ptr, u) || u.outer != owner_cls) return;
            std::string on; try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
            if (on != fn) return;
            try { if (class_name_cached(u.cls) != "Function") return; } catch (...) { return; }
            uint8_t blk[0x100] = {};
            if (!read(ptr + 0x80, blk, sizeof blk)) return;
            for (size_t k = 0; k + 8 <= sizeof blk && found < 0; k += 8) {
                uint64_t q; memcpy(&q, blk + k, 8);
                if (q < base_ || q >= base_ + size_of_image_) continue;
                uint8_t code[48] = {};
                if (!read(q, code, sizeof code)) continue;
                if (!(code[0] == 0x48 && code[1] == 0x8B && code[2] == 0x42 && code[3] == 0x20)) continue;   // DECLARE_FUNCTION 的开头
                for (size_t j = 4; j + 7 <= sizeof code; ++j)
                    if (code[j] == 0x80 && code[j + 1] == 0xB9) {                                     // cmp byte ptr [rcx+disp32], imm8
                        int32_t disp; memcpy(&disp, code + j + 2, 4);
                        if (code[j + 6] == (uint8_t)want_imm && disp > 0 && disp < 0x10000) found = disp;
                        break;
                    }
            }
        });
        return found;
    }
    void find_match_ctrl() {
        mc_ = ds_ = md_ = ks_ = 0; mc_draft_ = mc_match_ = PropInfo{}; mt_type_ = mt_id_ = PropInfo{}; ds_w_ = ds_l_ = PropInfo{};
        auto runtime = [&](const char* cn, uint64_t& obj, uint64_t& cls_out) {
            const uint64_t cls = find_class(cn);
            if (!cls) return;
            for_each_object([&](int32_t, uint64_t ptr) {
                if (obj) return;
                UObjectHead u;
                if (!uobject(ptr, u) || !u.cls || !is_instance_of(ptr, cls, cn)) return;
                std::string on; try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
                if (on.rfind("Default__", 0) == 0 || (u.flags & 0x80000)) return;   // 跳过类默认对象与从包加载的控件模板
                obj = ptr; cls_out = u.cls;
            });
        };
        try {
            uint64_t mcls = 0, dcls = 0;
            runtime("MatchControllerV2", mc_, mcls);
            if (mc_ && ai_off_ < 0 && pvp_off_ < 0 && !lobby_tried_) {   // 每次连接解析一次（同一 EXE 偏移不变）
                lobby_tried_ = true;
                const uint64_t base_cls = find_class("MatchControllerV2");
                ai_off_ = native_cmp_offset(base_cls, "isAIMatch", 0);
                pvp_off_ = native_cmp_offset(base_cls, "isDraftMatch", 2);
            }
            if (mc_) {
                mc_draft_ = find_property(mcls, "DraftStatus");
                mc_match_ = find_property(mcls, "match");
                if (mc_match_.offset >= 0)
                    if (const uint64_t st = probe_struct_of(mc_match_.field)) {
                        mt_type_ = find_property(st, "match_type");
                        mt_id_ = find_property(st, "match_id");
                    }
                if (mc_draft_.offset >= 0)
                    if (const uint64_t st = probe_struct_of(mc_draft_.field)) {
                        md_w_ = find_property(st, "wins");
                        md_l_ = find_property(st, "losses");
                    }
            }
            // 对局结算（EndDetails：EndOfMatchDetails）的段位 / 星 / 军官俱乐部字段
            end_fields_.clear(); mc_end_ = PropInfo{};
            if (mc_) {
                mc_end_ = find_property(mcls, "EndDetails");
                if (const uint64_t st = mc_end_.offset >= 0 ? probe_struct_of(mc_end_.field) : 0)
                    for_each_property(st, [&](const std::string& nm, const PropInfo& q) {
                        const std::string sn = short_name(nm);
                        if (q.type == "IntProperty" || q.type == "Int64Property" || q.type == "ByteProperty")
                            for (const char* k : {"old_rank", "new_rank", "old_stars", "new_stars", "old_club_rank", "new_club_rank",
                                                  "old_club_elo", "new_club_elo", "season_wins"})
                                if (sn == k) end_fields_.push_back({sn, q});
                        return false;
                    });
            }
            runtime("W_DraftStartScreen_C", ds_, dcls);
            if (ds_) { ds_w_ = find_property(dcls, "wins"); ds_l_ = find_property(dcls, "losses"); }
            uint64_t mdcls = 0;
            runtime("BP_MatchData_C", md_, mdcls);                    // 锦标赛编号（BP_MatchData_C.TournamentID）
            if (md_) { md_tid_ = find_property(mdcls, "TournamentID"); md_unr_ = find_property(mdcls, "unranked"); }
            uint64_t kscls = 0;                                       // 淘汰赛进度（BP_KardsSession_C.KnockoutStatus：S_KnockoutStatus）
            runtime("BP_KardsSession_C", ks_, kscls);
            ko_status_ = ko_tid_ = PropInfo{}; ks_ko_ = PropInfo{};
            if (ks_) {
                ks_ko_ = find_property(kscls, "KnockoutStatus");
                if (const uint64_t st = ks_ko_.offset >= 0 ? probe_struct_of(ks_ko_.field) : 0)
                    for_each_property(st, [&](const std::string& nm, const PropInfo& q) {   // 蓝图结构体字段名带 _数字_GUID 后缀
                        const std::string sn = short_name(nm);
                        if (sn == "status") ko_status_ = q;
                        else if (sn == "currentTournamentID") ko_tid_ = q;
                        return false;
                    });
                // 淘汰赛列表（KardsSession.all_knockout_tourneys：{ID, Name, start_date, end_date, Rules, hasWon}）与当前选中的那个；
                // Name 是服务器给的英文名（"Iron Tournament - November 2026"），用来区分钢铁赛 / 闪击赛 / 练兵赛 / 经典赛 / 乱斗赛
                ks_all_ = find_property(kscls, "all_knockout_tourneys");
                ks_cur_ = find_property(kscls, "current_knockout_tourney");
                kt_size_ = 0; kt_id_ = kt_name_ = PropInfo{};
                uint64_t st = 0;
                if (ks_all_.offset >= 0) {
                    const auto in = probe_inner_fields(ks_all_.field, 1);
                    if (!in.empty()) { st = probe_struct_of(in[0]); kt_size_ = i32(in[0] + 0x34); }
                }
                if (!st && ks_cur_.offset >= 0) st = probe_struct_of(ks_cur_.field);
                if (st) { kt_id_ = find_property(st, "ID"); kt_name_ = find_property(st, "Name"); }
            }
        } catch (...) { mc_ = ds_ = 0; }
        mc_found_ = true;
    }
    // 出战选卡组界面（W_MatchDeckSelectionLayout_C）侧栏里的 W_UserDeckSelection_C：DeckHeader = {ID, Name, main_faction, ally_faction,
    // deck_code, …}，是当前选中出战的我方套牌。编辑卡组界面也有同类控件（不是出战用的），按外层链只取出战界面那个
    // DeckHeader 结构体的字段（两种控件共用同一结构体）
    void resolve_deck_header(uint64_t st) {
        dh_id_ = dh_name_ = dh_main_ = dh_ally_ = dh_code_ = dh_last_ = PropInfo{};
        for_each_property(st, [&](const std::string& nm, const PropInfo& q) {
            const std::string sn = short_name(nm);
            if (sn == "ID") dh_id_ = q;
            else if (sn == "Name") dh_name_ = q;
            else if (sn == "main_faction") dh_main_ = q;
            else if (sn == "ally_faction") dh_ally_ = q;
            else if (sn == "deck_code") dh_code_ = q;
            else if (sn == "last_played") dh_last_ = q;   // FDateTime { int64 Ticks }
            return false;
        });
    }
    bool read_deck_header(uint64_t h, UserDeck& d) {
        if (dh_id_.offset < 0 || dh_name_.offset < 0) return false;
        d.id = dh_id_.size == 8 ? (long long)u64(h + dh_id_.offset) : (long long)i32(h + dh_id_.offset);
        d.name = fstring_raw(h + dh_name_.offset);
        if (d.id <= 0 || d.name.empty() || d.name.size() > 200) return false;
        d.main = dh_main_.offset >= 0 ? fstring_raw(h + dh_main_.offset) : "";
        d.ally = dh_ally_.offset >= 0 ? fstring_raw(h + dh_ally_.offset) : "";
        d.code = dh_code_.offset >= 0 ? fstring_raw(h + dh_code_.offset) : "";
        d.last_played = dh_last_.offset >= 0 ? (long long)u64(h + dh_last_.offset) : 0;
        if (d.main.size() > 32) d.main.clear();
        if (d.ally.size() > 32) d.ally.clear();
        if (d.code.size() > 400) d.code.clear();
        return true;
    }
    // 全部套牌：出战选卡组界面每套一个 W_MatchDeckSelectionDeckButton_C（空位的 ID = -1），界面关掉后控件仍在
    void read_user_decks(Snapshot& s) {
        if (frame_ - udk_scan_ < 40) return;
        udk_scan_ = frame_;
        try {
            const uint64_t cls = find_class("W_MatchDeckSelectionDeckButton_C");
            if (!cls) return;
            const PropInfo h = find_property(cls, "DeckHeader");
            const uint64_t st = h.offset >= 0 ? probe_struct_of(h.field) : 0;
            if (!st) return;
            if (dh_id_.offset < 0) resolve_deck_header(st);
            std::vector<UserDeck> out;
            for_each_object([&](int32_t, uint64_t ptr) {
                if (out.size() >= 400) return;
                UObjectHead u;
                if (!uobject(ptr, u) || u.cls != cls || (u.flags & 0x80000)) return;
                UserDeck d;
                try { if (!read_deck_header(ptr + (uint64_t)h.offset, d)) return; } catch (...) { return; }
                for (const auto& x : out) if (x.id == d.id) return;
                out.push_back(std::move(d));
            });
            s.decks = std::move(out);
        } catch (...) {}
    }
    void find_user_deck() {
        uds_ = 0; uds_hdr_ = -1;
        const uint64_t cls = find_class("W_UserDeckSelection_C");
        if (!cls) return;
        for_each_object([&](int32_t, uint64_t ptr) {
            if (uds_) return;
            UObjectHead u;
            if (!uobject(ptr, u) || u.cls != cls || (u.flags & 0x80000)) return;   // 跳过从包加载的控件模板
            uint64_t o = u.outer;
            for (int d = 0; o && d < 8; ++d) {
                UObjectHead q;
                if (!uobject(o, q)) break;
                std::string cn; try { cn = object_name(q.cls); } catch (...) { break; }
                if (cn == "W_MatchDeckSelectionLayout_C") { uds_ = ptr; return; }
                o = q.outer;
            }
        });
        if (!uds_) return;
        uds_cls_ = cls;
        const PropInfo h = find_property(cls, "DeckHeader");
        const uint64_t st = h.offset >= 0 ? probe_struct_of(h.field) : 0;
        if (!st) { uds_ = 0; return; }
        uds_hdr_ = h.offset;
        resolve_deck_header(st);
        if (dh_id_.offset < 0 || dh_name_.offset < 0) uds_ = 0;
    }
    void read_user_deck() {
        if (!uds_ && frame_ - uds_scan_ >= 240) { uds_scan_ = frame_; try { find_user_deck(); } catch (...) { uds_ = 0; } }   // 约每分钟再找
        if (!uds_) return;
        try {
            UObjectHead u;
            if (!uobject(uds_, u) || u.cls != uds_cls_) { uds_ = 0; return; }   // 控件已销毁 / 地址被复用
            UserDeck d;
            if (!read_deck_header(uds_ + (uint64_t)uds_hdr_, d)) return;
            mi_deck_id_ = d.id; mi_deck_name_ = d.name; mi_deck_main_ = d.main; mi_deck_ally_ = d.ally;
        } catch (...) { uds_ = 0; }
    }
    void read_match_info(Snapshot& s) {
        if (!mc_found_ || frame_ - mc_scan_ >= 240) { mc_scan_ = frame_; if (!mc_ || !ds_) find_match_ctrl(); }   // 没找到：约每分钟再找
        if (frame_ - mi_frame_ >= 4) {   // 约每秒读一次
            mi_frame_ = frame_;
            mi_rank_ = RankEnd(); mi_rank_.supported = !end_fields_.empty();
            if (mc_ && mc_end_.offset >= 0)
                for (const auto& [k, q] : end_fields_) {
                    int v = -1;
                    try {
                        const uint64_t a = mc_ + mc_end_.offset + q.offset;
                        v = q.type == "ByteProperty" ? (int)u8(a) : q.type == "Int64Property" ? (int)(long long)u64(a) : i32(a);
                    } catch (...) { continue; }
                    if (v < -1 || v > 100000000) v = -1;
                    if (k == "old_rank") mi_rank_.old_rank = v; else if (k == "new_rank") mi_rank_.new_rank = v;
                    else if (k == "old_stars") mi_rank_.old_stars = v; else if (k == "new_stars") mi_rank_.new_stars = v;
                    else if (k == "old_club_rank") mi_rank_.old_club_rank = v; else if (k == "new_club_rank") mi_rank_.new_club_rank = v;
                    else if (k == "old_club_elo") mi_rank_.old_club_elo = v; else if (k == "new_club_elo") mi_rank_.new_club_elo = v;
                    else if (k == "season_wins") mi_rank_.season_wins = v;
                }
            mi_type_.clear(); mi_id_ = -1; mi_w_ = mi_l_ = -1; mi_ai_ = mi_pvp_ = mi_tid_ = mi_unr_ = mi_ko_tid_ = -1; mi_ko_.clear();
            try {
                if (mc_ && mc_match_.offset >= 0) {
                    if (mt_type_.offset >= 0) mi_type_ = fstring_raw(mc_ + mc_match_.offset + mt_type_.offset);
                    if (mt_id_.offset >= 0) mi_id_ = mt_id_.size == 8 ? (long long)u64(mc_ + mc_match_.offset + mt_id_.offset)
                                                                     : (long long)i32(mc_ + mc_match_.offset + mt_id_.offset);
                }
                if (mc_ && ai_off_ > 0) { const int v = u8(mc_ + ai_off_); mi_ai_ = v <= 6 ? v : -1; }      // EAIMatchType 0–6
                if (mc_ && pvp_off_ > 0) { const int v = u8(mc_ + pvp_off_); mi_pvp_ = v <= 5 ? v : -1; }  // EPVPMatchType 0–5
                if (md_ && md_tid_.offset >= 0) mi_tid_ = i32(md_ + md_tid_.offset);
                if (md_ && md_unr_.offset >= 0) mi_unr_ = dump_value(md_ + md_unr_.offset, md_unr_.field, 0) == "true" ? 1 : 0;
                if (ks_ && ks_ko_.offset >= 0) {
                    if (ko_status_.offset >= 0) mi_ko_ = fstring_raw(ks_ + ks_ko_.offset + ko_status_.offset);
                    if (ko_tid_.offset >= 0) mi_ko_tid_ = i32(ks_ + ks_ko_.offset + ko_tid_.offset);
                    if (mi_ko_.size() > 32) mi_ko_.clear();
                    // 赛事名：对局中按 currentTournamentID 在列表里找；找不到（出局后为 -1 等）用 current_knockout_tourney
                    mi_ko_name_.clear();
                    if (kt_id_.offset >= 0 && kt_name_.offset >= 0) {
                        if (mi_ko_tid_ > 0 && ks_all_.offset >= 0 && kt_size_ > 0) {
                            const uint64_t data = u64(ks_ + ks_all_.offset); const int32_t n = i32(ks_ + ks_all_.offset + 8);
                            for (int32_t k = 0; data && k < n && k < 32; ++k) {
                                const uint64_t e = data + (uint64_t)k * kt_size_;
                                if (i32(e + kt_id_.offset) == mi_ko_tid_) { mi_ko_name_ = fstring_raw(e + kt_name_.offset); break; }
                            }
                        }
                        if (mi_ko_name_.empty() && ks_cur_.offset >= 0) {
                            const uint64_t e = ks_ + ks_cur_.offset;
                            if (mi_ko_tid_ <= 0) mi_ko_tid_ = i32(e + kt_id_.offset);
                            mi_ko_name_ = fstring_raw(e + kt_name_.offset);
                        }
                        if (mi_ko_name_.size() > 120) mi_ko_name_.clear();
                    }
                }
                if (ds_ && ds_w_.offset >= 0 && ds_l_.offset >= 0) {   // 界面上显示的战绩优先
                    mi_w_ = i32(ds_ + ds_w_.offset); mi_l_ = i32(ds_ + ds_l_.offset);
                } else if (mc_ && mc_draft_.offset >= 0 && md_w_.offset >= 0 && md_l_.offset >= 0) {
                    mi_w_ = i32(mc_ + mc_draft_.offset + md_w_.offset); mi_l_ = i32(mc_ + mc_draft_.offset + md_l_.offset);
                }
            } catch (...) { mc_ = ds_ = 0; mc_found_ = false; }   // 对象失效：下一帧重新找
            if (mi_w_ < 0 || mi_w_ > 99 || mi_l_ < 0 || mi_l_ > 99) mi_w_ = mi_l_ = -1;
            read_user_deck();
        }
        if (mi_id_ >= 0 && mi_id_ != srv_mid_) {   // 新的一局：读一次服务器环境数据（两次全对象扫描）
            srv_mid_ = mi_id_;
            try { srv_sess_ = std::make_shared<const std::string>(sim_session_json()); } catch (...) { srv_sess_.reset(); }
            try { srv_cfg_ = std::make_shared<const std::string>(sim_config_json()); } catch (...) { srv_cfg_.reset(); }
        }
        s.server_session = srv_sess_; s.server_config = srv_cfg_;
        s.match_type = mi_type_; s.match_id = mi_id_; s.arena_wins = mi_w_; s.arena_losses = mi_l_;
        s.ai_type = mi_ai_; s.pvp_type = mi_pvp_; s.tournament_id = mi_tid_;
        s.unranked = mi_unr_; s.knockout_status = mi_ko_; s.knockout_tourney = mi_ko_tid_; s.knockout_name = mi_ko_name_;
        s.rank_end = mi_rank_;
        s.my_deck_id = mi_deck_id_; s.my_deck_name = mi_deck_name_; s.my_deck_main = mi_deck_main_; s.my_deck_ally = mi_deck_ally_;
        if (!gs_) read_user_decks(s);   // 不在对局时
    }
    // ---- leaderboards ----
    // 排行榜（B-076，MAINTENANCE.md 第 8 节）。服务器回包（KardsSession.GetLeaders / GetOfficers / GetKnockoutLeaderboard 的回调）
    // 存在哪个对象上没实测过，按反射通用地找：类名含 Leader / Officer / Knockout / Tourn / Ranked / KardsSession 的运行时对象，
    // 属性是“元素结构体名像排行榜条目”的数组（或包着这种数组的结构体）。元素里按字段名取名次 / 玩家名 / 分数 / 胜场。
    // 不在对局时约每 10 秒重新找一次对象、每 2 秒读一次；对局中沿用上次的结果（不扫描）
    // 条目结构体的行布局（字段偏移已含嵌套结构体的基址）/ 候选属性（arr_off：包装结构体里数组的偏移，直接是数组时为 0）
    struct LbRowLayout { bool ok = false; int32_t size = 0; PropInfo rank, score, wins, name; std::string score_field; };
    struct LbProp { PropInfo p; std::string label; int32_t arr_off = 0; uint64_t arr_field = 0; uint64_t elem_st = 0; std::string kind;
                    int32_t season_off = -1; };   // 同一对象上的赛季号（IntProperty "Season ID" / seasonID）
    // FText 的显示字符串：TextData 指向的对象里找第一个像 FString 的 {指针, 长度, 容量}（各版本布局不同，按值判断）
    std::string ftext_raw(uint64_t a) {
        const uint64_t d = safe_u64(a);
        if (!d) return "";
        auto try_block = [&](uint64_t base) -> std::string {
            uint8_t blk[0x80] = {};
            if (!read(base, blk, sizeof blk)) return "";
            for (size_t k = 0; k + 16 <= sizeof blk; k += 8) {
                uint64_t p; int32_t n, mx;
                memcpy(&p, blk + k, 8); memcpy(&n, blk + k + 8, 4); memcpy(&mx, blk + k + 12, 4);
                if (!p || n < 2 || n > 256 || mx < n || mx > 4096) continue;
                std::vector<wchar_t> w((size_t)n);
                if (!read(p, w.data(), w.size() * 2) || w[(size_t)n - 1] != 0) continue;
                bool ok = true;
                for (int i = 0; i + 1 < n && ok; ++i) ok = w[(size_t)i] >= 0x20;
                if (!ok) continue;
                std::wstring ws(w.data(), (size_t)n - 1);
                int m = WideCharToMultiByte(CP_UTF8, 0, ws.data(), (int)ws.size(), nullptr, 0, nullptr, nullptr);
                std::string s((size_t)std::max(0, m), '\0');
                if (m > 0) WideCharToMultiByte(CP_UTF8, 0, ws.data(), (int)ws.size(), s.data(), m, nullptr, nullptr);
                return s;
            }
            return "";
        };
        return try_block(d);
    }
    // FText 的本地化显示字符串（卡牌 title / Text）：
    // UE5 FTextHistory_Base 里 LocalizedString 是 TSharedPtr<FString>（优先读，含中文翻译），
    // 未命中时回退到对象内联 FString（SourceString / 无历史文本）。允许换行与长文本。
    std::string ftext_localized(uint64_t a) {
        const uint64_t d = safe_u64(a);
        if (!d) return "";
        auto read_fstr = [&](uint64_t p, int32_t n, int32_t mx) -> std::string {
            if (p < 0x10000ull || p > 0x00007FFFFFFFFFFFull || n < 2 || n > 1024 || mx < n || mx > 4096) return "";
            std::vector<wchar_t> w((size_t)n);
            if (!read(p, w.data(), w.size() * 2) || w[(size_t)n - 1] != 0) return "";
            for (int i = 0; i + 1 < n; ++i) {
                wchar_t c = w[(size_t)i];
                if (c < 0x20 && c != L'\n' && c != L'\r' && c != L'\t') return "";
            }
            std::wstring ws(w.data(), (size_t)n - 1);
            int m = WideCharToMultiByte(CP_UTF8, 0, ws.data(), (int)ws.size(), nullptr, 0, nullptr, nullptr);
            std::string s((size_t)std::max(0, m), '\0');
            if (m > 0) WideCharToMultiByte(CP_UTF8, 0, ws.data(), (int)ws.size(), s.data(), m, nullptr, nullptr);
            return s;
        };
        uint8_t blk[0x90] = {};
        if (!read(d, blk, sizeof blk)) return "";
        // 1. 优先找 TSharedPtr<FString>（LocalizedString：指向堆上的 FString）
        for (size_t k = 8; k + 16 <= sizeof blk; k += 8) {
            uint64_t sp = 0, ctrl = 0;
            memcpy(&sp, blk + k, 8); memcpy(&ctrl, blk + k + 8, 8);
            if (sp < 0x10000ull || sp > 0x00007FFFFFFFFFFFull) continue;
            if (ctrl < 0x10000ull || ctrl > 0x00007FFFFFFFFFFFull) continue;
            uint8_t fs[16] = {};
            if (!read(sp, fs, 16)) continue;
            uint64_t p = 0; int32_t n = 0, mx = 0;
            memcpy(&p, fs, 8); memcpy(&n, fs + 8, 4); memcpy(&mx, fs + 12, 4);
            std::string s = read_fstr(p, n, mx);
            if (!s.empty()) return s;
        }
        // 2. 回退：对象内联 FString（SourceString 等）
        for (size_t k = 8; k + 16 <= sizeof blk; k += 8) {
            uint64_t p = 0; int32_t n = 0, mx = 0;
            memcpy(&p, blk + k, 8); memcpy(&n, blk + k + 8, 4); memcpy(&mx, blk + k + 12, 4);
            std::string s = read_fstr(p, n, mx);
            if (!s.empty()) return s;
        }
        return "";
    }
    static bool lb_name_has(const std::string& n, std::initializer_list<const char*> keys) {
        std::string l = n;
        for (auto& ch : l) ch = (char)tolower((unsigned char)ch);
        for (const char* k : keys) if (l.find(k) != std::string::npos) return true;
        return false;
    }
    // 排行榜条目结构体的行布局（按字段短名；没有玩家名的不算）
    const LbRowLayout& lb_row_layout(uint64_t st) {
        auto it = lb_rows_.find(st);
        if (it != lb_rows_.end()) return it->second;
        LbRowLayout L;
        try { L.size = i32(st + 0x58); } catch (...) {}
        auto is_int = [](const std::string& t) { return t == "IntProperty" || t == "Int64Property" || t == "FloatProperty" || t == "DoubleProperty"; };
        auto is_str = [](const std::string& t) { return t == "StrProperty" || t == "TextProperty" || t == "NameProperty"; };
        int score_pri = 99;
        auto scan = [&](uint64_t s2, int32_t base, int depth, auto&& self) -> void {
            for_each_property(s2, [&](const std::string& nm, const PropInfo& p0) {
                PropInfo p = p0; p.offset += base;
                std::string sn = short_name(nm);
                for (auto& ch : sn) ch = (char)tolower((unsigned char)ch);
                if (is_int(p.type)) {
                    if (L.rank.offset < 0 && (sn == "position" || sn == "rank" || sn == "leaderboard_index" || sn == "place" || sn == "ranking"))
                        L.rank = p;
                    else if (L.wins.offset < 0 && (sn == "win_count" || sn == "wins" || sn == "season_wins")) L.wins = p;
                    else {
                        static const char* const kScore[] = {"officer_elo", "elo", "club_elo", "total_score", "score", "cups", "rating", "points", "stars"};
                        for (int k = 0; k < 9; ++k)
                            if (sn == kScore[k] && k < score_pri) { score_pri = k; L.score = p; L.score_field = kScore[k]; }
                    }
                } else if (is_str(p.type) && L.name.offset < 0
                           && (sn == "name" || sn == "player_name" || sn == "playername" || sn == "callsign" || sn == "username"
                               || sn == "display_name" || sn == "nickname" || sn == "nick")) {
                    L.name = p;
                } else if (p.type == "StructProperty" && depth == 0 && (sn == "player" || sn == "leader" || sn == "user" || sn == "profile")) {
                    if (const uint64_t inner = probe_struct_of(p.field)) self(inner, p.offset, depth + 1, self);
                }
                return false;
            });
        };
        try { scan(st, 0, 0, scan); } catch (...) {}
        L.ok = L.name.offset >= 0 && L.size > 0;
        return lb_rows_[st] = L;
    }
    // 一个类上的候选属性：元素结构体名像排行榜条目的数组；或结构体里的这种数组（Leaders / OfficerClubData 这类包装）
    const std::vector<LbProp>& lb_props_of(uint64_t cls, const std::string& cls_name) {
        auto it = lb_cls_.find(cls);
        if (it != lb_cls_.end()) return it->second;
        std::vector<LbProp> out;
        auto elem_kind = [&](const std::string& owner, const std::string& prop, const std::string& stn) -> std::string {
            const std::string all = owner + "|" + prop + "|" + stn;
            if (lb_name_has(all, {"knockout"})) return "knockout";
            if (lb_name_has(all, {"championship"})) return "championship";   // 世界锦标赛（championshipLeaderBoard_Widget_C）
            if (lb_name_has(all, {"tourn"})) return "tourney";
            return "ladder";
        };
        auto entry_like = [&](const std::string& stn) {
            return lb_name_has(stn, {"leader", "officer", "tourneyplayer", "tournamentplayer", "ranked"});
        };
        auto array_of = [&](uint64_t f, uint64_t& st, std::string& stn) {
            if (field_type(f) != "ArrayProperty") return false;
            auto in = probe_inner_fields(f, 1);
            if (in.empty() || field_type(in[0]) != "StructProperty") return false;
            st = probe_struct_of(in[0]);
            if (!st) return false;
            try { stn = object_name(st); } catch (...) { return false; }
            return entry_like(stn) && lb_row_layout(st).ok;
        };
        try {
            for_each_property(cls, [&](const std::string& nm, const PropInfo& p) {
                uint64_t st = 0; std::string stn;
                if (lb_name_has(nm, {"debug"})) return false;     // W_TournamentLeaderboard_C.DebugData：界面自带的测试数据
                if (array_of(p.field, st, stn)) {
                    out.push_back({p, cls_name + "." + nm, 0, p.field, st, elem_kind(cls_name, nm, stn)});
                } else if (p.type == "StructProperty") {
                    const uint64_t ws = probe_struct_of(p.field);
                    std::string wsn; try { wsn = ws ? object_name(ws) : ""; } catch (...) {}
                    if (ws && (entry_like(wsn) || lb_name_has(wsn, {"tourney", "tournament", "knockout"})))
                        for_each_property(ws, [&](const std::string& nm2, const PropInfo& q) {
                            uint64_t st2 = 0; std::string stn2;
                            if (array_of(q.field, st2, stn2))
                                out.push_back({p, cls_name + "." + nm + "." + short_name(nm2), q.offset, q.field, st2,
                                               elem_kind(cls_name, nm + wsn, stn2)});
                            return false;
                        });
                }
                return false;
            });
        } catch (...) {}
        int32_t season = -1;
        try {
            for_each_property(cls, [&](const std::string& nm, const PropInfo& p) {
                std::string k;
                for (char ch : short_name(nm)) if (ch != ' ' && ch != '_') k += (char)tolower((unsigned char)ch);
                if (p.type == "IntProperty" && (k == "seasonid" || k == "fetchedseasonid")) { season = p.offset; return true; }
                return false;
            });
        } catch (...) {}
        for (auto& lp : out) lp.season_off = season;
        return lb_cls_[cls] = std::move(out);
    }
    void lb_scan() {
        lb_scan_ = frame_; lb_scanned_ = true;
        std::vector<std::pair<uint64_t, LbProp>> found;
        for_each_object([&](int32_t, uint64_t ptr) {
            UObjectHead u;
            if (!uobject(ptr, u) || !u.cls) return;
            const std::string& cn = class_name_cached(u.cls);
            if (cn.find("Class") != std::string::npos || cn == "Function" || cn.find("Struct") != std::string::npos) return;
            if (!lb_name_has(cn, {"leader", "officer", "knockout", "tourn", "ranked", "kardssession", "championship"})) return;
            if (u.flags & 0x80000) return;                                     // 从包加载的控件模板
            std::string on; try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
            if (on.rfind("Default__", 0) == 0) return;
            for (const LbProp& lp : lb_props_of(u.cls, cn)) found.push_back({ptr, lp});
        });
        lb_found_ = std::move(found);
    }
    std::vector<LeaderRow> lb_read_rows(uint64_t arr, const LbRowLayout& L) {
        std::vector<LeaderRow> rows;
        const uint64_t data = u64(arr); const int32_t n = i32(arr + 8);
        if (!data || n <= 0 || n > 1000) return rows;
        std::vector<uint8_t> blob((size_t)n * (size_t)L.size);
        if (!read(data, blob.data(), blob.size())) return rows;
        auto num = [&](const uint8_t* e, const PropInfo& p) -> long long {
            const int32_t w = p.type == "Int64Property" || p.type == "DoubleProperty" ? 8 : 4;
            if (p.offset < 0 || p.offset + w > L.size) return -1;
            if (p.type == "IntProperty") { int32_t v; memcpy(&v, e + p.offset, 4); return v; }
            if (p.type == "Int64Property") { int64_t v; memcpy(&v, e + p.offset, 8); return v; }
            if (p.type == "FloatProperty") { float v; memcpy(&v, e + p.offset, 4); return (long long)std::llround(v); }
            if (p.type == "DoubleProperty") { double v; memcpy(&v, e + p.offset, 8); return (long long)std::llround(v); }
            return -1;
        };
        for (int32_t k = 0; k < n; ++k) {
            const uint8_t* e = blob.data() + (size_t)k * L.size;
            LeaderRow r;
            r.rank = L.rank.offset >= 0 ? (int)num(e, L.rank) : -1;
            r.score = L.score.offset >= 0 ? num(e, L.score) : -1;
            r.wins = L.wins.offset >= 0 ? (int)num(e, L.wins) : -1;
            const uint64_t na = data + (uint64_t)k * L.size + L.name.offset;
            try {
                r.name = L.name.type == "StrProperty" ? fstring_raw(na) : L.name.type == "NameProperty" ? fname(u32(na), u32(na + 4)) : ftext_raw(na);
            } catch (...) {}
            if (r.name.size() > 64) r.name.resize(64);
            if (r.name.empty()) continue;
            rows.push_back(std::move(r));
        }
        // leaderboard_index 这类从 0 起的名次：最小值是 0 时整体加 1；没有名次时按数组顺序
        bool zero = false, have = false;
        for (const auto& r : rows) { zero |= r.rank == 0; have |= r.rank >= 0; }
        for (size_t k = 0; k < rows.size(); ++k) rows[k].rank = !have ? (int)k + 1 : rows[k].rank + (zero ? 1 : 0);
        std::stable_sort(rows.begin(), rows.end(), [](const LeaderRow& a, const LeaderRow& b) { return a.rank < b.rank; });
        return rows;
    }
    void read_leaderboards(Snapshot& s) {
        const bool in_match = s.local_side == 0 || s.local_side == 1;
        if (!in_match && (!lb_scanned_ || frame_ - lb_scan_ >= 40)) { try { lb_scan(); } catch (...) { lb_found_.clear(); } }
        if (!in_match && frame_ - lb_read_ >= 8) {
            lb_read_ = frame_;
            std::vector<LeaderBoard> out;
            std::set<std::string> seen;                    // 同样的榜（会话对象与界面控件各一份）只留一份
            for (const auto& [obj, lp] : lb_found_) {
                const LbRowLayout& L = lb_row_layout(lp.elem_st);
                LeaderBoard b; b.kind = lp.kind; b.source = lp.label; b.score_field = L.score_field;
                if (lp.season_off >= 0) { try { const int v = i32(obj + lp.season_off); if (v > 0 && v < 100000) b.season = v; } catch (...) {} }
                try { b.rows = lb_read_rows(obj + lp.p.offset + lp.arr_off, L); } catch (...) { continue; }
                if (b.rows.empty()) continue;
                std::string sig = b.kind;
                for (size_t k = 0; k < b.rows.size() && k < 20; ++k) sig += "|" + b.rows[k].name + ":" + std::to_string(b.rows[k].score);
                if (!seen.insert(sig).second) continue;
                if (b.rows.size() > 200) b.rows.resize(200);
                out.push_back(std::move(b));
            }
            lb_cache_ = std::move(out);
        }
        s.boards = lb_cache_;
        s.boards_supported = lb_scanned_;
    }
    // 诊断（--diag-leaderboard）：候选对象 / 属性、条目结构体的字段对应、每个榜的前几行；对局结算（EndDetails）原值
    std::vector<std::string> diag_leaderboards() {
        std::vector<std::string> out;
        try { take_snapshot(); } catch (...) {}
        lb_cls_.clear(); lb_rows_.clear();
        try { lb_scan(); } catch (const std::exception& e) { out.push_back(std::string("scan failed: ") + e.what()); }
        out.push_back("candidates: " + std::to_string(lb_found_.size()));
        for (const auto& [obj, lp] : lb_found_) {
            const LbRowLayout& L = lb_row_layout(lp.elem_st);
            std::string stn; try { stn = object_name(lp.elem_st); } catch (...) {}
            out.push_back("  " + lp.label + " kind=" + lp.kind + (lp.season_off >= 0 ? " season@" + std::to_string(lp.season_off) : "") + " elem=" + stn + " size=" + std::to_string(L.size)
                          + " rank@" + std::to_string(L.rank.offset) + " name@" + std::to_string(L.name.offset) + "(" + L.name.type + ")"
                          + " score@" + std::to_string(L.score.offset) + "(" + L.score_field + ") wins@" + std::to_string(L.wins.offset));
            try {
                auto rows = lb_read_rows(obj + lp.p.offset + lp.arr_off, L);
                out.push_back("    rows=" + std::to_string(rows.size()));
                for (size_t k = 0; k < rows.size() && k < 5; ++k)
                    out.push_back("    #" + std::to_string(rows[k].rank) + " " + rows[k].name + " score=" + std::to_string(rows[k].score)
                                  + " wins=" + std::to_string(rows[k].wins));
            } catch (...) { out.push_back("    read failed"); }
        }
        // 类名像排行榜、但没有可解析数组的运行时对象（找数据落点用）
        std::map<std::string, int> other;
        for_each_object([&](int32_t, uint64_t ptr) {
            UObjectHead u;
            if (!uobject(ptr, u) || !u.cls) return;
            const std::string& cn = class_name_cached(u.cls);
            if (cn.find("Class") != std::string::npos || cn == "Function" || cn.find("Struct") != std::string::npos) return;
            if (lb_name_has(cn, {"leader", "officer", "knockout", "tourn", "ranked"})) ++other[cn];
        });
        for (const auto& [cn, n] : other) {
            out.push_back("  class " + cn + " x" + std::to_string(n));
            // 类上的结构体数组：元素结构体名与字段（找排行榜数据落点用；不需要界面实例）
            const uint64_t cls = find_class(cn);
            if (!cls) continue;
            try {
                for_each_property(cls, [&](const std::string& nm, const PropInfo& p) {
                    if (p.type != "ArrayProperty" && p.type != "StructProperty") return false;
                    uint64_t st = 0;
                    if (p.type == "ArrayProperty") {
                        auto in = probe_inner_fields(p.field, 1);
                        if (in.empty() || field_type(in[0]) != "StructProperty") return false;
                        st = probe_struct_of(in[0]);
                    } else st = probe_struct_of(p.field);
                    if (!st) return false;
                    std::string stn; try { stn = object_name(st); } catch (...) {}
                    if (stn == "PointerToUberGraphFrame" || stn == "Margin" || stn == "LinearColor" || stn == "SlateColor"
                        || stn == "Vector2D" || stn == "WidgetTransform" || stn == "EventReply" || stn == "Geometry") return false;
                    std::string f;
                    for_each_property(st, [&](const std::string& n2, const PropInfo& q) {
                        f += " " + short_name(n2) + ":" + q.type.substr(0, q.type.size() > 8 ? q.type.size() - 8 : q.type.size()) + "@" + std::to_string(q.offset);
                        return false;
                    });
                    out.push_back("    ." + nm + " " + p.type.substr(0, 5) + "<" + stn + "> size=" + std::to_string(i32(st + 0x58)) + " :" + f);
                    return false;
                });
            } catch (...) {}
        }
        if (mc_ && mc_end_.offset >= 0) out.push_back("EndDetails = " + dump_value(mc_ + mc_end_.offset, mc_end_.field, 0));
        else out.push_back("EndDetails: not found");
        return out;
    }
    std::vector<std::string> diag_dump(const std::string& cls_name, const std::vector<std::string>& props) {
        std::vector<std::string> out;
        uint64_t cls = find_class(cls_name);
        if (!cls) { out.push_back("class not found: " + cls_name); return out; }
        std::vector<std::pair<std::string, PropInfo>> ps;
        for (const auto& pn0 : props) {
            const bool raw = !pn0.empty() && pn0[0] == '?';          // ?属性：打印 FField 0x40..0xB0 处的指针及其类型
            const std::string pn = raw ? pn0.substr(1) : pn0;
            PropInfo p = find_property(cls, pn);
            if (p.offset < 0) { out.push_back("property not found: " + pn); continue; }
            if (raw) {
                for (int32_t o = 0x38; o <= 0xB0; o += 8) {
                    uint64_t q = safe_u64(p.field + o);
                    std::string d = "  field+" + std::to_string(o) + " = " + std::to_string(q);
                    if (q) {
                        std::string ft = field_type(q);
                        if (!ft.empty() && ft.size() < 40) {
                            std::string nm; try { nm = fname(u32(q + 0x20), u32(q + 0x24)); } catch (...) {}
                            d += "  FField " + ft + " " + nm + " size=" + std::to_string(safe_u64(q + 0x34) & 0xffffffff);
                        }
                        try { std::string c = class_of(q); UObjectHead u; if (uobject(q, u)) d += "  UObject " + c + " " + fname(u.name_idx, u.name_num); } catch (...) {}
                    }
                    out.push_back(d);
                }
                continue;
            }
            ps.push_back({pn, p});
        }
        for_each_object([&](int32_t idx, uint64_t ptr) {
            UObjectHead u;
            if (!uobject(ptr, u) || !u.cls || !is_instance_of(ptr, cls, cls_name.c_str())) return;
            std::string on; try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
            if (on.rfind("Default__", 0) == 0) return;
            std::string head = "#" + std::to_string(idx) + " " + on;
            {   // 对象标志与所属链（区分同类的多个实例，如菜单里残留的旧控件）
                char fl[24]; snprintf(fl, sizeof fl, " flags=0x%x", u.flags); head += fl;
                uint64_t o = u.outer;
                for (int k = 0; o && k < 4; ++k) {
                    UObjectHead uo; if (!uobject(o, uo)) break;
                    try { head += (k ? " < " : " outer: ") + class_of(o) + " " + fname(uo.name_idx, uo.name_num); } catch (...) { break; }
                    o = uo.outer;
                }
            }
            out.push_back(head);
            for (const auto& [pn, p] : ps) out.push_back("  " + pn + " = " + dump_value(ptr + p.offset, p.field, 0));
        });
        return out;
    }
    // 诊断用：读一帧卡牌表（dump_value 把卡牌对象解析成 id + 内部名）
    void diag_refresh_cards() { try { take_snapshot(); } catch (...) {} }

    // 诊断（--diag-draft-pool）：收藏界面当前筛选出的卡（CardLibrary.filteredCardsOrdered 各元素的 card_type）与筛选条件
    // （BP_CollectionDisplayController_C.currentFilters）。只勾“竞技场卡池”时就是竞技场卡池（MAINTENANCE.md 第 7 节）。
    // 收藏是玩家自己的公开信息，不涉及对局
    struct CollectionFilterView {
        bool library = false;          // 找到 CardLibrary 实例
        int draft_filter = -1;         // showDraftPool：-1 = 没有收藏界面控制器实例（没打开过收藏界面）
        std::string filters;           // currentFilters 全部字段（dump_value 格式）
        std::vector<std::string> cards;
    };
    CollectionFilterView read_collection_filter() {
        if (!layout_.resolved) resolve_layout();
        CollectionFilterView out;
        uint64_t lib = find_class("CardLibrary");
        if (!lib) throw ReaderError("CardLibrary not found");
        PropInfo arr = find_property(lib, "filteredCardsOrdered");
        if (arr.offset < 0) throw ReaderError("CardLibrary.filteredCardsOrdered not found");
        auto in = probe_inner_fields(arr.field, 1);
        uint64_t st = in.empty() ? 0 : probe_struct_of(in[0]);
        if (!st) throw ReaderError("filteredCardsOrdered element struct not found");
        const int32_t es = i32(in[0] + 0x34);
        int32_t ct = -1;
        for_each_property(st, [&](const std::string& nm, const PropInfo& p) {
            if (short_name(nm) == "card_type") { ct = p.offset; return true; }
            return false;
        });
        if (ct < 0 || es <= 0) throw ReaderError("filteredCardsOrdered element has no card_type");
        uint64_t ctl = find_class("BP_CollectionDisplayController_C");
        PropInfo cf = ctl ? find_property(ctl, "currentFilters") : PropInfo{};
        for_each_object([&](int32_t, uint64_t ptr) {
            UObjectHead u;
            if (!uobject(ptr, u) || !u.cls) return;
            std::string on; try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
            if (on.rfind("Default__", 0) == 0) return;
            if (is_instance_of(ptr, lib, "CardLibrary")) {
                out.library = true;
                uint64_t data = safe_u64(ptr + arr.offset); int32_t n = 0;
                try { n = i32(ptr + arr.offset + 8); } catch (...) {}
                for (int32_t k = 0; data && k < n && k < 100000; ++k) {
                    std::string s = fstring_at(data + (uint64_t)k * es + ct);
                    if (s.size() > 2) out.cards.push_back(s.substr(1, s.size() - 2));
                }
            } else if (ctl && cf.offset >= 0 && is_instance_of(ptr, ctl, "BP_CollectionDisplayController_C")) {
                out.filters = dump_value(ptr + cf.offset, cf.field, 0);
                uint64_t fs = probe_struct_of(cf.field);
                if (fs) for_each_property(fs, [&](const std::string& nm, const PropInfo& p) {
                    if (short_name(nm) != "showDraftPool") return false;
                    out.draft_filter = dump_value(ptr + cf.offset + p.offset, p.field, 1) == "true" ? 1 : 0;
                    return true;
                });
            }
        });
        return out;
    }

    // ---- 竞技场选牌（MAINTENANCE.md 第 7 节“选牌过程”）----------------------------------
    // 字段来自 kards-reverse 的反射导出，元素类型未逐一实测，所以卡名按值的类型通用地找：
    //   字符串 / FName：以 card_ 开头即卡名；卡牌对象：内部名；其他对象：它的第一个以 card_ 开头的字符串 / FName 字段
    //   （如 BP_DraftingCard_C.cardName）；结构体：第一个以 card_ 开头的字符串 / FName 字段 + 名为 count / card_count 的整数
    //   （没有卡名时向下找子数组 / 子结构体，如 DraftStatus.Cards）；数组：逐个元素
    static bool card_like(const std::string& s) { return s.size() > 5 && s.compare(0, 5, "card_") == 0; }
    std::string str_value(uint64_t a, const std::string& t) {
        try {
            if (t == "StrProperty") { std::string s = fstring_at(a); return s.size() >= 2 ? s.substr(1, s.size() - 2) : ""; }
            if (t == "NameProperty") return fname(u32(a), u32(a + 4));
        } catch (...) {}
        return {};
    }
    bool bool_value(uint64_t obj, const PropInfo& p) {
        uint8_t bo = 0, fm = 0xFF;
        try { bo = u8(p.field + 0x71); uint8_t m = u8(p.field + 0x73); if (m) fm = m; else bo = 0; } catch (...) {}
        return (u8(obj + p.offset + bo) & fm) != 0;
    }
    // 对象上的 CardCount（如 PickedCards 的值 / 候选卡 BP_DraftingCard_C：这次选到几张）；按类缓存偏移，没有时返回 dflt
    int obj_card_count(uint64_t o, int dflt) {
        UObjectHead u;
        if (!o || !uobject(o, u) || !u.cls) return dflt;
        auto it = count_off_.find(u.cls);
        if (it == count_off_.end()) {
            PropInfo pc = find_property(u.cls, "CardCount");
            it = count_off_.emplace(u.cls, pc.type == "IntProperty" ? pc.offset : -1).first;
        }
        if (it->second < 0) return dflt;
        int v = dflt;
        try { v = i32(o + it->second); } catch (...) {}
        return v > 0 && v < 100 ? v : dflt;
    }
    // 结构体属性 field 里名为 name 的字段（相对结构体起点的偏移，-1 = 没有）；sub 返回该字段的 FField
    int32_t sub_offset(uint64_t field, const char* name, uint64_t* sub = nullptr) {
        uint64_t st = probe_struct_of(field);
        int32_t off = -1;
        if (st) for_each_property(st, [&](const std::string& nm, const PropInfo& p) {
            if (nm != name) return false;
            off = p.offset;
            if (sub) *sub = p.field;
            return true;
        });
        return off;
    }
    // 读 FVector / FVector2D / FRotator（UE5 为 double；ElementSize 为 12 / 8 时按 float）
    bool read_vec(uint64_t a, int n, int32_t size, double* out) {
        if (size == n * 8) return read(a, out, (size_t)n * 8);
        float f[3] = {};
        if (size != n * 4 || !read(a, f, (size_t)n * 4)) return false;
        for (int k = 0; k < n; ++k) out[k] = f[k];
        return true;
    }
    // 当前相机（PlayerCameraManager.CameraCachePrivate.POV）。偏移在 find_logic 找到相机管理器时解析
    struct Pov { double loc[3] = {}, rot[3] = {}; float fov = 0, aspect = 0; bool ok = false; };
    Pov read_pov() {
        Pov v;
        if (cam_.pov < 0) return v;
        uint64_t o = 0;
        for (uint64_t c : cam_objs_) { UObjectHead u; if (uobject(c, u) && u.cls) o = c; }
        if (!o) return v;
        const uint64_t a = o + cam_.pov;
        if (!read_vec(a + cam_.loc, 3, cam_.loc_size, v.loc) || !read_vec(a + cam_.rot, 3, cam_.rot_size, v.rot)) return v;
        if (!read(a + cam_.fov, &v.fov, 4)) return v;
        if (cam_.aspect >= 0) read(a + cam_.aspect, &v.aspect, 4);
        v.ok = v.fov > 1 && v.fov < 170;
        return v;
    }
    void resolve_camera(uint64_t cls) {
        cam_ = CamLayout();
        cam_.tried = true;
        PropInfo cc = find_property(cls, "CameraCachePrivate");
        if (cc.offset < 0) return;
        uint64_t povf = 0;
        const int32_t pov = sub_offset(cc.field, "POV", &povf);
        if (pov < 0 || !povf) return;
        uint64_t lf = 0, rf = 0;
        cam_.loc = sub_offset(povf, "Location", &lf);
        cam_.rot = sub_offset(povf, "Rotation", &rf);
        cam_.fov = sub_offset(povf, "FOV");
        cam_.aspect = sub_offset(povf, "AspectRatio");
        if (cam_.loc < 0 || cam_.rot < 0 || cam_.fov < 0) return;
        try { cam_.loc_size = i32(lf + 0x34); cam_.rot_size = i32(rf + 0x34); } catch (...) { return; }
        cam_.pov = cc.offset + pov;
    }
    // 世界坐标 → 视口比例（UE 的 FRotationMatrix 轴；实测 KARDS 保持竖直视角：竖直半角正切 = tan(FOV/2) / AspectRatio）。
    // 返回 false = 在相机后面 / 参数不对
    static bool project(const Pov& v, const double p[3], double vw, double vh, double& fx, double& fy, double& px_per_unit) {
        const double R = 3.14159265358979323846 / 180;
        const double sp = sin(v.rot[0] * R), cp = cos(v.rot[0] * R), sy = sin(v.rot[1] * R), cy = cos(v.rot[1] * R);
        const double sr = sin(v.rot[2] * R), cr = cos(v.rot[2] * R);
        const double fwd[3] = {cp * cy, cp * sy, sp};
        const double right[3] = {sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp};
        const double up[3] = {-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp};
        const double d[3] = {p[0] - v.loc[0], p[1] - v.loc[1], p[2] - v.loc[2]};
        const double x = d[0] * fwd[0] + d[1] * fwd[1] + d[2] * fwd[2];
        if (x < 1 || vw < 16 || vh < 16) return false;
        const double y = d[0] * right[0] + d[1] * right[1] + d[2] * right[2];
        const double z = d[0] * up[0] + d[1] * up[1] + d[2] * up[2];
        const double aspect = v.aspect > 0.1f ? v.aspect : vw / vh;
        const double f = (vh / 2) / (tan(v.fov / 2 * R) / aspect);   // 像素焦距
        px_per_unit = f / x;
        fx = (vw / 2 + y * f / x) / vw;
        fy = (vh / 2 - z * f / x) / vh;
        return true;
    }
    void draft_collect(uint64_t a, uint64_t f, int depth, std::vector<std::pair<std::string, int>>& out) {
        if (depth > 5) return;
        const std::string t = field_type(f);
        try {
            if (t == "StrProperty" || t == "NameProperty") {
                std::string s = str_value(a, t);
                if (card_like(s)) out.push_back({s, 1});
            } else if (t == "ObjectProperty") {
                uint64_t o = u64(a);
                UObjectHead u;
                if (!o || !uobject(o, u) || !u.cls) return;
                if (layout_.card_cls && is_instance_of(o, layout_.card_cls, "BaseCardObject")) {
                    std::string s = fname(u32(o + layout_.c_name), u32(o + layout_.c_name + 4));
                    if (card_like(s)) out.push_back({s, 1});
                    return;
                }
                std::string nm;
                for_each_property(u.cls, [&](const std::string&, const PropInfo& p) {
                    if (p.type != "StrProperty" && p.type != "NameProperty") return false;
                    std::string s = str_value(o + p.offset, p.type);
                    if (card_like(s)) { nm = s; return true; }
                    return false;
                });
                if (!nm.empty()) out.push_back({nm, 1});
            } else if (t == "StructProperty") {
                uint64_t st = probe_struct_of(f);
                if (!st) return;
                std::string nm;
                int cnt = -1;
                std::vector<std::pair<uint64_t, uint64_t>> kids;
                for_each_property(st, [&](const std::string& n, const PropInfo& p) {
                    if (p.type == "StrProperty" || p.type == "NameProperty") {
                        if (nm.empty()) { std::string s = str_value(a + p.offset, p.type); if (card_like(s)) nm = s; }
                    } else if (p.type == "IntProperty") {
                        std::string sn = short_name(n);
                        for (char& c : sn) c = (char)tolower((unsigned char)c);
                        if (sn == "count" || sn == "card_count" || sn == "cardcount") { try { cnt = i32(a + p.offset); } catch (...) {} }
                    } else if (p.type == "ArrayProperty" || p.type == "StructProperty" || p.type == "ObjectProperty") {
                        kids.push_back({a + p.offset, p.field});
                    }
                    return false;
                });
                if (!nm.empty()) { out.push_back({nm, cnt > 0 && cnt < 100 ? cnt : 1}); return; }
                for (const auto& k : kids) draft_collect(k.first, k.second, depth + 1, out);
            } else if (t == "ArrayProperty") {
                auto in = probe_inner_fields(f, 1);
                if (in.empty()) return;
                const int32_t es = i32(in[0] + 0x34);
                const uint64_t data = u64(a);
                const int32_t n = i32(a + 8);
                if (!data || n <= 0 || n > 200 || es <= 0 || es > 4096) return;
                for (int32_t k = 0; k < n; ++k) draft_collect(data + (uint64_t)k * es, in[0], depth + 1, out);
            } else if (t == "MapProperty") {
                // 如 PickedCards（实测是 TMap）：键是卡名时值为整数就是张数；键不是卡名时从值里找（每项 1 张）。
                // 元素布局与稀疏数组的空槽判定同 dump_value
                auto in = probe_inner_fields(f, 2);
                if (in.size() < 2) return;
                const int32_t ks = i32(in[0] + 0x34), vs = i32(in[1] + 0x34);
                const int32_t valign = vs >= 8 ? 8 : vs >= 4 ? 4 : 1;
                const int32_t voff = (ks + valign - 1) / valign * valign;
                const int32_t stride = (voff + vs + 7) / 8 * 8 + 8;
                const uint64_t data = u64(a);
                const int32_t mx = i32(a + 12);
                int32_t max_bits = i32(a + 44);
                if (!data || mx <= 0 || mx > 512) return;
                if (max_bits < 0 || max_bits > 65536) max_bits = 0;
                std::vector<uint32_t> bits(std::max<size_t>(4, (size_t)(std::max(max_bits, mx) + 31) / 32 + 1), 0);
                if (max_bits <= 128) read(a + 16, bits.data(), 16);
                else { uint64_t sec = u64(a + 32); if (sec) read(sec, bits.data(), ((size_t)(max_bits + 31) / 32) * 4); }
                const bool int_val = field_type(in[1]) == "IntProperty";
                for (int32_t k = 0; k < mx; ++k) {
                    if (!((bits[(size_t)k / 32] >> (k % 32)) & 1)) continue;
                    const uint64_t e = data + (uint64_t)k * stride;
                    std::vector<std::pair<std::string, int>> key;
                    draft_collect(e, in[0], depth + 1, key);
                    if (!key.empty()) {
                        int cnt = 1;
                        if (int_val) { try { cnt = i32(e + voff); } catch (...) {} }
                        else if (field_type(in[1]) == "ObjectProperty") cnt = obj_card_count(safe_u64(e + voff), cnt);
                        out.push_back({key[0].first, cnt > 0 && cnt < 100 ? cnt : 1});
                    } else {
                        draft_collect(e + voff, in[1], depth + 1, out);
                    }
                }
            }
        } catch (...) {}
    }
    // 数组属性的每个元素各取一个卡名（读不出的元素为空串，保留位置）
    std::vector<std::string> draft_elems(uint64_t obj, const PropInfo& p, std::vector<uint64_t>* elem_objs = nullptr) {
        std::vector<std::string> out;
        if (p.offset < 0) return out;
        if (p.type != "ArrayProperty") {
            std::vector<std::pair<std::string, int>> v;
            draft_collect(obj + p.offset, p.field, 0, v);
            for (const auto& e : v) out.push_back(e.first);
            return out;
        }
        try {
            auto in = probe_inner_fields(p.field, 1);
            if (in.empty()) return out;
            const int32_t es = i32(in[0] + 0x34);
            const uint64_t data = u64(obj + p.offset);
            const int32_t n = i32(obj + p.offset + 8);
            if (!data || n <= 0 || n > 64 || es <= 0 || es > 4096) return out;
            const bool objs = field_type(in[0]) == "ObjectProperty";
            for (int32_t k = 0; k < n; ++k) {
                std::vector<std::pair<std::string, int>> v;
                draft_collect(data + (uint64_t)k * es, in[0], 1, v);
                out.push_back(v.empty() ? std::string() : v[0].first);
                if (objs && elem_objs) elem_objs->push_back(safe_u64(data + (uint64_t)k * es));
            }
        } catch (...) {}
        return out;
    }
    void resolve_draft() {
        if (draft_cls_ && !dl_.main) {
            dl_.cur = find_property(draft_cls_, "CurrentCards");
            dl_.picked = find_property(draft_cls_, "PickedCards");
            dl_.total = find_property(draft_cls_, "TotalCardCount");
            dl_.can = find_property(draft_cls_, "CanPick");
            dl_.card_size = find_property(draft_cls_, "CardSize");
            dl_.viewport = find_property(draft_cls_, "viewportSize");
            dl_.main = true;
        }
        if (dcard_cls_ && !dl_.card) {
            dl_.c_name = find_property(dcard_cls_, "cardName");
            dl_.c_index = find_property(dcard_cls_, "CardIndex");
            dl_.c_picked = find_property(dcard_cls_, "bHasBeenPicked");
            dl_.c_goal = find_property(dcard_cls_, "GoalLocation");
            dl_.c_scale = find_property(dcard_cls_, "GoalScale");
            dl_.card = true;
        }
    }
    // 候选卡在画面上的矩形：GoalLocation 投影到视口（viewportSize），大小 = CardSize × GoalScale
    void draft_geometry(uint64_t deck, uint64_t card, DraftOption& o) {
        if (!pov_.ok || !card || dl_.c_goal.offset < 0 || dl_.viewport.offset < 0) return;
        double g[3], vp[2], cs[2] = {0, 0}, sc = 1;
        if (!read_vec(card + dl_.c_goal.offset, 3, dl_.c_goal.size, g)) return;
        if (!read_vec(deck + dl_.viewport.offset, 2, dl_.viewport.size, vp)) return;
        if (dl_.card_size.offset >= 0) read_vec(deck + dl_.card_size.offset, 2, dl_.card_size.size, cs);
        if (dl_.c_scale.offset >= 0) {
            if (dl_.c_scale.type == "DoubleProperty") read(card + dl_.c_scale.offset, &sc, 8);
            else if (dl_.c_scale.type == "FloatProperty") { float f = 1; read(card + dl_.c_scale.offset, &f, 4); sc = f; }
        }
        if (!(sc > 0.05 && sc < 20)) sc = 1;
        double fx, fy, ppu;
        if (!project(pov_, g, vp[0], vp[1], fx, fy, ppu)) return;
        if (fx < -0.5 || fx > 1.5 || fy < -0.5 || fy > 1.5) return;
        o.cx = (float)fx; o.cy = (float)fy;
        o.w = (float)(cs[0] * sc * ppu / vp[0]);
        o.h = (float)(cs[1] * sc * ppu / vp[1]);
    }
    bool draft_alive(uint64_t o, uint64_t cls) {
        UObjectHead u;
        return o && cls && uobject(o, u) && u.cls == cls;
    }
    // 每帧：选牌界面实例（取最新的一个）的候选与已选；CurrentCards 读不出时退回各候选卡对象（BP_DraftingCard_C）
    void read_draft(DraftState& d) {
        d = DraftState();
        d.supported = draft_cls_ != 0;
        uint64_t obj = 0;
        for (uint64_t o : draft_objs_) if (draft_alive(o, draft_cls_)) obj = o;
        if (!obj) return;
        d.found = true;
        try {
            if (dl_.can.offset >= 0 && dl_.can.type == "BoolProperty") d.can_pick = bool_value(obj, dl_.can) ? 1 : 0;
            if (dl_.total.offset >= 0 && dl_.total.type == "IntProperty") d.total = i32(obj + dl_.total.offset);
        } catch (...) {}
        std::vector<uint64_t> cur_objs;
        std::vector<std::string> cur = draft_elems(obj, dl_.cur, &cur_objs);
        pov_ = read_pov();
        bool any = false;
        for (const auto& s : cur) any = any || !s.empty();
        if (any) {
            d.source = "CurrentCards";
            for (size_t k = 0; k < cur.size(); ++k) {
                DraftOption o;
                o.name = cur[k];
                o.index = (int)k;
                if (k < cur_objs.size()) { o.copies = obj_card_count(cur_objs[k], 1); draft_geometry(obj, cur_objs[k], o); }
                d.options.push_back(o);
            }
        } else if (dl_.c_name.offset >= 0) {
            for (uint64_t o : dcard_objs_) {
                if (!draft_alive(o, dcard_cls_)) continue;
                try {
                    if (dl_.c_picked.offset >= 0 && dl_.c_picked.type == "BoolProperty" && bool_value(o, dl_.c_picked)) continue;
                    std::vector<std::pair<std::string, int>> v;
                    draft_collect(o + dl_.c_name.offset, dl_.c_name.field, 0, v);
                    if (v.empty()) continue;
                    int idx = dl_.c_index.offset >= 0 && dl_.c_index.type == "IntProperty" ? i32(o + dl_.c_index.offset) : -1;
                    DraftOption op;
                    op.name = v[0].first;
                    op.index = idx;
                    op.copies = obj_card_count(o, 1);
                    draft_geometry(obj, o, op);
                    d.options.push_back(op);
                } catch (...) {}
            }
            std::stable_sort(d.options.begin(), d.options.end(),
                             [](const DraftOption& a, const DraftOption& b) { return a.index < b.index; });
            for (size_t k = 0; k < d.options.size(); ++k) d.options[k].index = (int)k;
            if (!d.options.empty()) d.source = "BP_DraftingCard_C";
        }
        if (dl_.picked.offset >= 0) {
            std::vector<std::pair<std::string, int>> v;
            draft_collect(obj + dl_.picked.offset, dl_.picked.field, 0, v);
            d.picked_supported = true;
            for (const auto& e : v) { d.picked[e.first] += e.second; d.picked_total += e.second; }
        }
    }
    // 诊断（--diag-draft）：选牌界面相关对象的原始字段（dump_value 格式），对照 read_draft 的解析结果
    std::vector<std::string> diag_draft() {
        std::vector<std::string> out;
        auto cls_line = [&](const char* nm, uint64_t c, size_t n) {
            out.push_back(std::string(nm) + (c ? ": class loaded, " + std::to_string(n) + " instance(s)" : ": class not loaded"));
        };
        cls_line("BP_DraftDeckCreation_C", draft_cls_, draft_objs_.size());
        if (draft_cls_)
            for (const auto& [nm, p] : std::vector<std::pair<const char*, PropInfo>>{
                     {"CurrentCards", dl_.cur}, {"PickedCards", dl_.picked}, {"TotalCardCount", dl_.total}, {"CanPick", dl_.can}})
                if (p.offset < 0) out.push_back(std::string("  property not found: ") + nm);
        for (uint64_t o : draft_objs_) {
            out.push_back("  #" + object_name(o) + (draft_alive(o, draft_cls_) ? "" : " (dead)"));
            for_each_property(draft_cls_, [&](const std::string& nm, const PropInfo& p) {
                if (p.type == "ObjectProperty" || p.type == "DelegateProperty" || p.type == "MulticastInlineDelegateProperty") return false;
                out.push_back("    " + nm + " (" + p.type + ") = " + dump_value(o + p.offset, p.field, 1));
                return false;
            });
        }
        out.push_back(std::string("camera: ") + (cam_.pov >= 0 ? "POV resolved" : "not found") + ", " + std::to_string(cam_objs_.size()) + " manager(s)");
        {
            const Pov v = read_pov();
            if (v.ok) {
                char b[200];
                snprintf(b, sizeof b, "  POV loc=(%.1f, %.1f, %.1f) rot=(%.1f, %.1f, %.1f) fov=%.2f aspect=%.3f",
                         v.loc[0], v.loc[1], v.loc[2], v.rot[0], v.rot[1], v.rot[2], v.fov, v.aspect);
                out.push_back(b);
            }
        }
        cls_line("BP_DraftingCard_C", dcard_cls_, dcard_objs_.size());
        for (uint64_t o : dcard_objs_) {
            std::string l = "  #" + object_name(o) + (draft_alive(o, dcard_cls_) ? "" : " (dead)");
            for (const auto& [nm, p] : std::vector<std::pair<const char*, PropInfo>>{
                     {"cardName", dl_.c_name}, {"CardIndex", dl_.c_index}, {"bHasBeenPicked", dl_.c_picked}})
                l += std::string(" ") + nm + "=" + (p.offset < 0 ? "?" : dump_value(o + p.offset, p.field, 1));
            out.push_back(l);
        }
        return out;
    }

    // 离线数据导出（tools/extract_generators.py 的输入）：全部 card_* 蓝图类的
    //   · 类默认对象上的卡牌属性（静态卡池：类型 / 国家 / 费用 / 攻防 / 稀有度 / 卡组 / reserved / 标签）
    //   · 父类名、每个函数的字节码（UStruct::Script @+0x60）与其中 FName 常量（按偏移）
    //   · 全局指针符号表：字节码里出现、且是 UObject（GObjects 里）或 FField（类型名以 Property 结尾）的指针
    // 只读类与类默认对象，不读任何对局实例。
    void dump_card_data(std::ostream& o) {
        if (!layout_.resolved) resolve_layout();
        uint64_t base = find_class("BaseCardObject");
        if (!base) throw ReaderError("BaseCardObject not found");
        auto off = [&](const char* n) { return find_property(base, n); };
        PropInfo pName = off("Name"), pTitle = off("title"), pText = off("Text"), pType = off("Type"), pFac = off("faction"), pKr = off("kredits"),
                 pAtk = off("attack"), pDef = off("defense"), pOp = off("operationCost"), pRar = off("rarity"),
                 pSet = off("cardSet"), pRes = off("isReserved"), pPerm = off("isInPermanentPool"),
                 pTags = off("GameplayTags"), pExile = off("exileNation"), pCipher = off("cipher"),
                 pDraftB = off("draftBaseWeight"), pDraftA = off("draftAllyWeight");
        std::set<uint64_t> all;
        std::map<uint64_t, std::string> classes;          // 类指针 → 名字
        std::map<uint64_t, uint64_t> cdo;                  // 类指针 → 类默认对象
        std::vector<std::pair<uint64_t, std::string>> objs;
        for_each_object([&](int32_t, uint64_t ptr) {
            all.insert(ptr);
            UObjectHead u;
            if (!uobject(ptr, u) || !u.cls) return;
            std::string nm;
            try { nm = fname(u.name_idx, u.name_num); } catch (...) { return; }
            if (class_name_cached(u.cls) == "BlueprintGeneratedClass" && nm.rfind("card_", 0) == 0) classes[ptr] = nm;
            else if (nm.rfind("Default__card_", 0) == 0) objs.push_back({ptr, nm});
        });
        for (auto& [ptr, nm] : objs) { UObjectHead u; if (uobject(ptr, u) && classes.count(u.cls)) cdo[u.cls] = ptr; }
        auto js = [](const std::string& s) {
            std::string r = "\"";
            for (char c : s) {
                if (c == '"' || c == '\\') { r += '\\'; r += c; }
                else if (c == '\n') r += "\\n";
                else if (c == '\t') r += "\\t";
                else if ((unsigned char)c >= 0x20) r += c;
            }
            return r + "\"";
        };
        auto rd_bool = [&](uint64_t obj, const PropInfo& p) {
            if (p.offset < 0) return -1;
            int32_t ofs = p.offset; uint8_t mask = 0xFF;
            try { uint8_t bo = u8(p.field + 0x71), fm = u8(p.field + 0x73); if (fm) { ofs += bo; mask = fm; } } catch (...) {}
            try { return (u8(obj + ofs) & mask) ? 1 : 0; } catch (...) { return -1; }
        };
        auto rd_i32 = [&](uint64_t obj, const PropInfo& p) { if (p.offset < 0) return -999; try { return i32(obj + p.offset); } catch (...) { return -999; } };
        auto rd_u8 = [&](uint64_t obj, const PropInfo& p) { if (p.offset < 0) return -1; try { return (int)u8(obj + p.offset); } catch (...) { return -1; } };
        auto rd_f32 = [&](uint64_t obj, const PropInfo& p) {
            float v = -1.f;
            if (p.offset >= 0) try { uint32_t b = u32(obj + p.offset); memcpy(&v, &b, 4); } catch (...) { v = -1.f; }
            return std::isfinite(v) ? (double)v : -1.0;
        };
        std::map<uint64_t, std::string> sym;
        o << "{\"classes\":{";
        bool first = true;
        for (auto& [cls, cn] : classes) {
            o << (first ? "" : ",") << "\n" << js(cn) << ":{";
            first = false;
            std::string sup;
            try { uint64_t sp = u64(cls + 0x40); if (sp) sup = object_name(sp); } catch (...) {}
            o << "\"super\":" << js(sup);
            auto c = cdo.find(cls);
            if (c != cdo.end()) {
                uint64_t d = c->second;
                std::string name, title, text;
                try { name = fname(u32(d + pName.offset), u32(d + pName.offset + 4)); } catch (...) {}
                if (pTitle.offset >= 0) try { title = ftext_localized(d + pTitle.offset); } catch (...) {}
                if (pText.offset >= 0)  try { text  = ftext_localized(d + pText.offset);  } catch (...) {}
                o << ",\"card\":{\"name\":" << js(name) << ",\"title\":" << js(title) << ",\"text\":" << js(text)
                  << ",\"type\":" << rd_u8(d, pType) << ",\"faction\":" << rd_u8(d, pFac)
                  << ",\"kredits\":" << rd_i32(d, pKr) << ",\"attack\":" << rd_i32(d, pAtk) << ",\"defense\":" << rd_i32(d, pDef)
                  << ",\"op\":" << rd_i32(d, pOp) << ",\"rarity\":" << rd_u8(d, pRar) << ",\"set\":" << rd_u8(d, pSet)
                  << ",\"reserved\":" << rd_bool(d, pRes) << ",\"permanent\":" << rd_bool(d, pPerm)
                  << ",\"exile\":" << rd_u8(d, pExile) << ",\"cipher\":" << rd_i32(d, pCipher)
                  << ",\"draft_w\":" << rd_f32(d, pDraftB) << ",\"draft_ally_w\":" << rd_f32(d, pDraftA) << ",\"tags\":[";
                if (pTags.offset >= 0) try {
                    uint64_t data = u64(d + pTags.offset); int32_t n = i32(d + pTags.offset + 8);
                    for (int32_t k = 0; data && k < n && k < 64; ++k)
                        o << (k ? "," : "") << js(fname(u32(data + (uint64_t)k * 8), u32(data + (uint64_t)k * 8 + 4)));
                } catch (...) {}
                o << "]}";
            }
            o << ",\"funcs\":{";
            int guard = 0; bool ff = true;
            for (uint64_t fn = safe_u64(cls + 0x48); fn && guard < 512; fn = safe_u64(fn + 0x28), ++guard) {
                std::string fnm;
                try { UObjectHead u; if (!uobject(fn, u)) break; fnm = fname(u.name_idx, u.name_num); } catch (...) { break; }
                uint64_t data = 0; int32_t n = 0;
                try { data = u64(fn + 0x60); n = i32(fn + 0x68); } catch (...) {}
                if (!data || n <= 0 || n > 1 << 20) continue;
                std::vector<uint8_t> b((size_t)n);
                if (!read(data, b.data(), b.size())) continue;
                o << (ff ? "" : ",") << js(fnm) << ":{\"hex\":\"";
                ff = false;
                static const char* HX = "0123456789abcdef";
                for (uint8_t x : b) { o << HX[x >> 4] << HX[x & 15]; }
                o << "\",\"names\":{";
                bool nf = true;
                for (int k = 0; k + 13 <= n; ++k) {
                    if (b[k] != 0x21 && b[k] != 0x1B && b[k] != 0x45) continue;
                    uint32_t ci, num; memcpy(&ci, b.data() + k + 1, 4); memcpy(&num, b.data() + k + 9, 4);
                    if (num > 64) continue;
                    try {
                        std::string nm = fname(ci, num);
                        if (nm.empty() || nm.size() >= 128) continue;
                        o << (nf ? "" : ",") << "\"" << (k + 1) << "\":" << js(nm);
                        nf = false;
                    } catch (...) {}
                }
                o << "}}";
                for (int k = 0; k + 8 <= n; ++k) {
                    uint64_t q; memcpy(&q, b.data() + k, 8);
                    if (q < 0x10000 || (q >> 48) || sym.count(q)) continue;
                    if (all.count(q)) {
                        try {
                            UObjectHead u; if (!uobject(q, u)) continue;
                            std::string nm = fname(u.name_idx, u.name_num), cc = class_of(q), on;
                            if (u.outer) try { on = object_name(u.outer); } catch (...) {}
                            sym[q] = cc + " " + (on.empty() ? "" : on + ".") + nm;
                        } catch (...) {}
                    } else {
                        try {
                            uint64_t fc = safe_u64(q + 0x08);
                            if (!fc) continue;
                            std::string t = fname(u32(fc), u32(fc + 4));
                            if (t.size() < 8 || t.compare(t.size() - 8, 8, "Property") != 0) continue;
                            sym[q] = "[" + t + "] " + fname(u32(q + 0x20), u32(q + 0x24));
                        } catch (...) {}
                    }
                }
            }
            o << "}}";
        }
        o << "\n},\"sym\":{";
        first = true;
        char hx[24];
        for (auto& [q, nm] : sym) { snprintf(hx, sizeof hx, "%llx", (unsigned long long)q); o << (first ? "" : ",") << "\n\"" << hx << "\":" << js(nm); first = false; }
        o << "\n}}\n";
    }

    // 模拟器导出用的反射序列化（dump_sim_data 与研究记录的会话数据共用）
    static std::string sim_js(const std::string& s) {
        std::string r = "\"";
        for (char c : s) { if (c == '"' || c == '\\') r += '\\'; if ((unsigned char)c >= 0x20) r += c; }
        return r + "\"";
    }
    std::string sim_obj_full(uint64_t q) {
        std::string nm = object_name(q), on;
        UObjectHead u;
        if (uobject(q, u) && u.outer) try { on = object_name(u.outer); } catch (...) {}
        return (on.empty() ? "" : on + ".") + nm;
    }
    std::string sim_field_type(uint64_t f) {
        uint64_t fc = safe_u64(f + 0x08);
        if (!fc) return std::string();
        try { return fname(u32(fc), u32(fc + 4)); } catch (...) { return std::string(); }
    }
    // 地址 a 处属性 f 的值 → JSON；all = 已知对象指针（对象引用只写集合里的，其余写 null）
    std::string sim_val_json(uint64_t a, uint64_t f, int depth, const std::set<uint64_t>& all) {
        const std::string t = sim_field_type(f);
        try {
            if (t == "IntProperty") return std::to_string(i32(a));
            if (t == "UInt32Property") return std::to_string(u32(a));
            if (t == "Int64Property" || t == "UInt64Property") return std::to_string((long long)u64(a));
            if (t == "Int16Property") { int16_t v; if (!read(a, &v, 2)) return "null"; return std::to_string(v); }
            if (t == "ByteProperty") return std::to_string(u8(a));
            if (t == "EnumProperty") { int32_t sz = i32(f + 0x34); return std::to_string(sz == 1 ? (int)u8(a) : sz == 2 ? (int)(u32(a) & 0xFFFF) : i32(a)); }
            if (t == "BoolProperty") { uint8_t m = u8(f + 0x73); return (u8(a + u8(f + 0x71) - 0) & (m ? m : 0xFF)) ? "true" : "false"; }
            if (t == "FloatProperty") { float v; uint32_t b = u32(a); memcpy(&v, &b, 4); char s[40]; snprintf(s, sizeof s, "%.9g", std::isfinite(v) ? v : 0.f); return s; }
            if (t == "DoubleProperty") { double v; uint64_t b = u64(a); memcpy(&v, &b, 8); char s[40]; snprintf(s, sizeof s, "%.17g", std::isfinite(v) ? v : 0.0); return s; }
            if (t == "NameProperty") return sim_js(fname(u32(a), u32(a + 4)));
            if (t == "StrProperty") {
                uint64_t d = u64(a); int32_t n = i32(a + 8);
                if (!d || n <= 0 || n > 4096) return "\"\"";
                std::vector<wchar_t> w((size_t)n);
                if (!read(d, w.data(), (size_t)n * 2)) return "null";
                const int wl = (int)wcsnlen(w.data(), (size_t)n);
                std::string u((size_t)wl * 3 + 1, '\0');
                const int ul = WideCharToMultiByte(CP_UTF8, 0, w.data(), wl, u.data(), (int)u.size(), nullptr, nullptr);
                u.resize(ul > 0 ? (size_t)ul : 0);
                return sim_js(u);
            }
            if (t == "ObjectProperty" || t == "ClassProperty" || t == "WeakObjectProperty" || t == "InterfaceProperty") {
                uint64_t q = u64(a);
                if (!q || !all.count(q)) return "null";
                return sim_js(class_of(q) + " " + sim_obj_full(q));
            }
            if (t == "StructProperty" && depth < 6) {
                uint64_t st = safe_u64(f + 0x70);
                if (!st) return "null";
                std::string r = "{";
                int g = 0;
                for (uint64_t c = safe_u64(st + 0x50); c && g < 512; c = safe_u64(c + 0x18), ++g) {
                    std::string nm; try { nm = fname(u32(c + 0x20), u32(c + 0x24)); } catch (...) { continue; }
                    r += (g ? "," : "") + sim_js(nm) + ":" + sim_val_json(a + (uint64_t)i32(c + 0x44), c, depth + 1, all);
                }
                return r + "}";
            }
            if ((t == "MapProperty" || t == "SetProperty") && depth < 6) {
                // TMap / TSet = TSparseArray<TSetElement>：元素 = TPair（或值）+ HashNextId + HashIndex；空槽看 AllocationFlags。
                // 布局同 dump_value。映射导出成 [[键, 值], …]（键可能不是字符串），集合导出成 [值, …]
                uint64_t kf = safe_u64(f + 0x70), vf = t == "MapProperty" ? safe_u64(f + 0x78) : 0;
                auto isp = [&](uint64_t q) { std::string it = q ? sim_field_type(q) : ""; return it.size() >= 8 && it.compare(it.size() - 8, 8, "Property") == 0; };
                if (!isp(kf) || (t == "MapProperty" && !isp(vf))) return "null";
                int32_t ks = i32(kf + 0x34), vs = vf ? i32(vf + 0x34) : 0;
                int32_t valign = vs >= 8 ? 8 : vs >= 4 ? 4 : 1;
                int32_t voff = vf ? (ks + valign - 1) / valign * valign : 0;
                int32_t stride = vf ? (voff + vs + 7) / 8 * 8 + 8 : (ks + 8 + 7) / 8 * 8;
                uint64_t data = u64(a); int32_t mx = i32(a + 12), max_bits = i32(a + 44);
                if (!data || mx <= 0) return "[]";
                if (mx > 4096) mx = 4096;
                if (max_bits < 0 || max_bits > 65536) max_bits = 0;
                std::vector<uint32_t> bits(std::max<size_t>(4, (size_t)(std::max(max_bits, mx) + 31) / 32 + 1), 0);
                if (max_bits <= 128) read(a + 16, bits.data(), 16);
                else { uint64_t sec = u64(a + 32); if (sec) read(sec, bits.data(), ((size_t)(max_bits + 31) / 32) * 4); }
                std::string r = "[";
                bool f1 = true;
                for (int32_t k = 0; k < mx; ++k) {
                    if (!((bits[(size_t)k / 32] >> (k % 32)) & 1)) continue;
                    uint64_t e = data + (uint64_t)k * stride;
                    r += (f1 ? "" : ",");
                    f1 = false;
                    if (vf) r += "[" + sim_val_json(e, kf, depth + 1, all) + "," + sim_val_json(e + voff, vf, depth + 1, all) + "]";
                    else r += sim_val_json(e, kf, depth + 1, all);
                }
                return r + "]";
            }
            if (t == "ArrayProperty" && depth < 6) {
                uint64_t inner = 0;
                for (int k = 0; k < 2 && !inner; ++k) {
                    uint64_t q = safe_u64(f + 0x70 + 8 * k);
                    std::string it = q ? sim_field_type(q) : "";
                    if (it.size() >= 8 && it.compare(it.size() - 8, 8, "Property") == 0) inner = q;
                }
                uint64_t d = u64(a); int32_t n = i32(a + 8);
                if (!inner || n <= 0) return "[]";
                if (n > 512) n = 512;
                int32_t es = i32(inner + 0x34);
                std::string r = "[";
                for (int32_t k = 0; k < n; ++k) r += (k ? "," : "") + sim_val_json(d + (uint64_t)k * es, inner, depth + 1, all);
                return r + "]";
            }
        } catch (...) { return "null"; }
        return "null";
    }
    // 服务器配置（B-054）：引擎子系统 ConfigSubsystem 的 JSON 配置（系列上线日期 <系列>_date、服务器开关等），蓝图经
    // GetEngineSubsystem(ConfigSubsystem).GetString / GetBool 读。配置不在反射属性里，按原生布局读（2026-11-26 反汇编 GetString，
    // MAINTENANCE.md“服务器配置”）：+0x70 就绪标志，+0x78 TSharedPtr<FJsonValue>（Type 6 = 对象）；FJsonValue: Type(EJson) @+8，
    // 载荷 @+0x10（字符串 FString / 数字 double / 布尔 / 数组 TArray<TSharedPtr> / 对象 TSharedPtr<FJsonObject>）；
    // FJsonObject.Values = TMap<FString, TSharedPtr<FJsonValue>> @+0（元素 40 字节：键 @0、值指针 @16）。没就绪 / 找不到时返回 null
    std::string sim_json_value(uint64_t jv, int depth) {
        if (!jv) return "null";
        const int32_t t = i32(jv + 8);
        auto fstr = [&](uint64_t a) {
            uint64_t d = u64(a); int32_t n = i32(a + 8);
            if (!d || n <= 0 || n > 4096) return std::string();
            std::vector<wchar_t> w((size_t)n);
            if (!read(d, w.data(), (size_t)n * 2)) return std::string();
            const int wl = (int)wcsnlen(w.data(), (size_t)n);
            std::string s((size_t)wl * 3 + 1, '\0');
            const int ul = WideCharToMultiByte(CP_UTF8, 0, w.data(), wl, s.data(), (int)s.size(), nullptr, nullptr);
            s.resize(ul > 0 ? (size_t)ul : 0);
            return s;
        };
        if (t == 2) return sim_js(fstr(jv + 0x10));
        if (t == 3) { double v; uint64_t b = u64(jv + 0x10); memcpy(&v, &b, 8); char s[40]; snprintf(s, sizeof s, "%.17g", std::isfinite(v) ? v : 0.0); return s; }
        if (t == 4) return u8(jv + 0x10) ? "true" : "false";
        if (t == 5 && depth < 4) {
            uint64_t d = u64(jv + 0x10); int32_t n = i32(jv + 0x18);
            if (!d || n <= 0) return "[]";
            if (n > 512) n = 512;
            std::string r = "[";
            for (int32_t k = 0; k < n; ++k) r += (k ? "," : "") + sim_json_value(u64(d + (uint64_t)k * 16), depth + 1);
            return r + "]";
        }
        if (t == 6 && depth < 4) {
            const uint64_t jo = u64(jv + 0x10);
            if (!jo) return "null";
            uint64_t data = u64(jo); int32_t mx = i32(jo + 12), max_bits = i32(jo + 44);
            if (!data || mx <= 0) return "{}";
            if (mx > 4096) mx = 4096;
            if (max_bits < 0 || max_bits > 65536) max_bits = 0;
            std::vector<uint32_t> bits(std::max<size_t>(4, (size_t)(std::max(max_bits, mx) + 31) / 32 + 1), 0);
            if (max_bits <= 128) read(jo + 16, bits.data(), 16);
            else { uint64_t sec = u64(jo + 32); if (sec) read(sec, bits.data(), ((size_t)(max_bits + 31) / 32) * 4); }
            std::string r = "{";
            bool first = true;
            for (int32_t k = 0; k < mx; ++k) {
                if (!((bits[(size_t)k / 32] >> (k % 32)) & 1)) continue;
                const uint64_t e = data + (uint64_t)k * 40;
                r += (first ? "" : ",") + sim_js(fstr(e)) + ":" + sim_json_value(u64(e + 16), depth + 1);
                first = false;
            }
            return r + "}";
        }
        return "null";
    }
    std::string sim_config_json() {
        const uint64_t cls = find_class("ConfigSubsystem");
        if (!cls) return "null";
        uint64_t obj = 0;
        for_each_object([&](int32_t, uint64_t ptr) {
            if (obj) return;
            UObjectHead u;
            if (!uobject(ptr, u) || !u.cls || !is_instance_of(ptr, cls, "ConfigSubsystem")) return;
            std::string on; try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
            if (on.rfind("Default__", 0) == 0) return;
            obj = ptr;
        });
        try {
            if (!obj || !u8(obj + 0x70)) return "null";
            const uint64_t jv = u64(obj + 0x78);
            if (!jv || i32(jv + 8) != 6) return "null";
            return sim_json_value(jv, 0);
        } catch (...) { return "null"; }
    }
    // ---- static card order
    // 静态卡库顺序（B-084，离线模拟器用）：BP_GameState_Battle_C.AllStaticCardsSortedByName 里卡名（BaseCardObject.Name）的顺序。
    // 名字叫“按名字排序”，但 BP_Logic_C.LoadAllStaticCards 只排了 Get 出来的拷贝，存着的数组是 StaticCards 的插入顺序
    // （= 原生 GetKardMap 的遍历顺序，运行时才有）；开发 / 随机候选池（GetAllActiveStaticCards）按它遍历。
    // 全局卡库数据、不含对局信息。每个 GameState 读到一次非空就缓存（so_key_）；没读到约每秒重试
    void read_static_order() {
        if (gs_ != so_key_) { so_.reset(); so_hash_.clear(); so_key_ = 0; }
        if (!gs_ || so_ || so_off_ == -2 || frame_ - so_try_ < 4) return;
        so_try_ = frame_;
        try {
            if (so_off_ < 0 && layout_.gs_cls) {
                so_off_ = find_property(layout_.gs_cls, "AllStaticCardsSortedByName").offset;
                if (so_off_ < 0) { so_off_ = -2; return; }      // 这个版本没有该属性：不再找
            }
            if (so_off_ < 0 || layout_.c_name < 0) return;
            const uint64_t data = u64(gs_ + (uint64_t)so_off_);
            const int32_t n = i32(gs_ + (uint64_t)so_off_ + 8);
            if (!data || n <= 0 || n > 20000) return;
            std::string r = "[";
            for (int32_t k = 0; k < n; ++k) {
                const uint64_t c = u64(data + 8ull * (uint64_t)k);
                if (!c) return;
                r += (k ? "," : "") + sim_js(fname(u32(c + (uint64_t)layout_.c_name), u32(c + (uint64_t)layout_.c_name + 4)));
            }
            r += "]";
            uint64_t h = 1469598103934665603ull;
            for (unsigned char ch : r) { h ^= ch; h *= 1099511628211ull; }
            char b[24]; snprintf(b, sizeof b, "%016llx", (unsigned long long)h);
            so_ = std::make_shared<const std::string>(std::move(r)); so_hash_ = b; so_key_ = gs_;
        } catch (...) {}
    }
    // 会话里服务器下发的卡池数据（B-054，docs/SIMULATOR.md 1.7）：BP_KardsSession_C 的 cards_reserve_changes（轮换计划）、
    // cards_blacklist（禁用卡）、server_time_on_logon。登录后才有，不是对局信息。找不到会话时返回 null
    std::string sim_session_json() {
        const uint64_t cls = find_class("BP_KardsSession_C");
        if (!cls) return "null";
        uint64_t obj = 0, ocls = 0;
        for_each_object([&](int32_t, uint64_t ptr) {
            if (obj) return;
            UObjectHead u;
            if (!uobject(ptr, u) || !u.cls || !is_instance_of(ptr, cls, "BP_KardsSession_C")) return;
            std::string on; try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
            if (on.rfind("Default__", 0) == 0 || (u.flags & 0x80000)) return;
            obj = ptr; ocls = u.cls;
        });
        if (!obj) return "null";
        static const std::set<uint64_t> none;
        std::string r = "{";
        bool first = true;
        for (const char* nm : {"cards_reserve_changes", "cards_blacklist", "server_time_on_logon"}) {
            const PropInfo p = find_property(ocls, nm);
            if (p.offset < 0) continue;
            r += (first ? "" : ",") + sim_js(nm) + ":" + sim_val_json(obj + (uint64_t)p.offset, p.field, 0, none);
            first = false;
        }
        return r + "}";
    }

    // 模拟器导出（B-054 M1，--dump-sim-data）：卡牌类 + 核心规则类（BP_CardFunctions_C / BP_Logic_C / BP_GameState_Battle_C …）
    // 以及字节码里引用到的全部蓝图类（传递闭包）。每个类：父类、自身属性布局（名字 / 类型 / 偏移 / 大小 / 标志 / 内层类型）、
    // 类默认对象的原始字节、每个函数的标志与参数 / 局部变量布局和字节码。被调用的原生函数只导出签名；
    // StructProperty 引用到的结构体导出字段布局。UFunction: FunctionFlags @+0xB0、NumParms u8 @+0xB4、
    // ParmsSize u16 @+0xB6、ReturnValueOffset u16 @+0xB8；FProperty: ArrayDim @+0x30、PropertyFlags u64 @+0x38。
    // 只读类、函数、结构体与类默认对象，不读任何对局实例。
    void dump_sim_data(std::ostream& o, const std::vector<std::string>& seeds) {
        if (!layout_.resolved) resolve_layout();
        std::set<uint64_t> all;
        std::map<uint64_t, uint64_t> cdo_of;                 // 类 → 类默认对象
        std::vector<uint64_t> queue;
        std::set<uint64_t> bp_set, native_fn, structs;
        auto is_bp = [&](uint64_t c) {
            try { const std::string& cn = class_name_cached(c); return cn == "BlueprintGeneratedClass"; } catch (...) { return false; }
        };
        std::vector<std::pair<uint64_t, uint64_t>> defaults;  // (对象, 类)
        for_each_object([&](int32_t, uint64_t ptr) {
            all.insert(ptr);
            UObjectHead u;
            if (!uobject(ptr, u) || !u.cls) return;
            std::string nm;
            try { nm = fname(u.name_idx, u.name_num); } catch (...) { return; }
            if (nm.rfind("Default__", 0) == 0) defaults.push_back({ptr, u.cls});
            if (class_name_cached(u.cls) != "BlueprintGeneratedClass") return;
            bool seed = nm.rfind("card_", 0) == 0;
            for (const auto& s : seeds) if (nm == s) seed = true;
            if (seed && bp_set.insert(ptr).second) queue.push_back(ptr);
        });
        for (auto& [ob, c] : defaults) if (!cdo_of.count(c)) cdo_of[c] = ob;
        auto js = [](const std::string& s) { return sim_js(s); };
        static const char* HX = "0123456789abcdef";
        auto hexs = [&](const std::vector<uint8_t>& b) { std::string h; h.reserve(b.size() * 2); for (uint8_t x : b) { h += HX[x >> 4]; h += HX[x & 15]; } return h; };
        auto obj_full = [&](uint64_t q) { return sim_obj_full(q); };
        auto field_type = [&](uint64_t f) { return sim_field_type(f); };
        // 属性 → JSON；内层（ArrayProperty 的元素、Map 的键值等）递归，深度有限
        std::function<std::string(uint64_t, int)> prop_json = [&](uint64_t f, int depth) -> std::string {
            std::string t = field_type(f), nm;
            try { nm = fname(u32(f + 0x20), u32(f + 0x24)); } catch (...) {}
            std::string r = "{\"name\":" + js(nm) + ",\"type\":" + js(t);
            try {
                r += ",\"offset\":" + std::to_string(i32(f + 0x44)) + ",\"size\":" + std::to_string(i32(f + 0x34))
                   + ",\"dim\":" + std::to_string(i32(f + 0x30));
                char b[32]; snprintf(b, sizeof b, "%llx", (unsigned long long)u64(f + 0x38));
                r += ",\"flags\":\"" + std::string(b) + "\"";
            } catch (...) {}
            if (t == "BoolProperty") try { r += ",\"bool\":[" + std::to_string(u8(f + 0x71)) + "," + std::to_string(u8(f + 0x73)) + "]"; } catch (...) {}
            for (int k = 0; k < 2 && depth < 3; ++k) {
                uint64_t q = safe_u64(f + 0x70 + 8 * k);
                if (q < 0x10000 || (q >> 48)) continue;
                std::string key = k ? "x78" : "x70";
                if (all.count(q)) {
                    try {
                        r += ",\"" + key + "\":" + js(class_of(q) + " " + obj_full(q));
                        if (t == "StructProperty" && k == 0) structs.insert(q);
                    } catch (...) {}
                } else {
                    std::string it = field_type(q);
                    if (it.size() >= 8 && it.compare(it.size() - 8, 8, "Property") == 0) r += ",\"" + key + "\":" + prop_json(q, depth + 1);
                }
            }
            return r + "}";
        };
        auto props_json = [&](uint64_t st) {
            std::string r = "[";
            int guard = 0;
            for (uint64_t f = safe_u64(st + 0x50); f && guard < 4096; f = safe_u64(f + 0x18), ++guard) r += (guard ? "," : "") + prop_json(f, 0);
            return r + "]";
        };
        auto fn_head = [&](uint64_t fn) {
            std::string r;
            try {
                char b[64];
                snprintf(b, sizeof b, "\"flags\":\"%x\",\"nparms\":%u,\"parms_size\":%u,\"ret\":%u", u32(fn + 0xB0), (unsigned)u8(fn + 0xB4),
                         (unsigned)(u32(fn + 0xB4) >> 16), (unsigned)(u32(fn + 0xB8) & 0xFFFF));
                r = b;
            } catch (...) { r = "\"flags\":\"\""; }
            return r + ",\"props\":" + props_json(fn);
        };
        // 类默认对象的属性值 → JSON（离线虚拟机初始化对象用；原始字节里的 FName / 字符串 / 数组离线解析不了）
        auto val_json = [&](uint64_t a, uint64_t f, int depth) { return sim_val_json(a, f, depth, all); };
        // 整条继承链上的属性值，只写与父类类默认对象不同的（父类没有类默认对象时全写）；原生父类记进 native_supers
        std::map<uint64_t, std::map<std::string, std::string>> dcache;
        std::set<uint64_t> native_supers;
        std::function<const std::map<std::string, std::string>&(uint64_t)> chain_vals = [&](uint64_t cls) -> const std::map<std::string, std::string>& {
            auto it = dcache.find(cls);
            if (it != dcache.end()) return it->second;
            auto& m = dcache[cls];
            auto c = cdo_of.find(cls);
            if (c == cdo_of.end()) return m;
            for_each_property(cls, [&](const std::string& nm, const PropInfo& p) {
                if (p.offset >= 0 && !m.count(nm)) m[nm] = val_json(c->second + (uint64_t)p.offset, p.field, 0);
                return false;
            });
            return m;
        };
        auto defaults_json = [&](uint64_t cls, uint64_t) {
            uint64_t sp = safe_u64(cls + 0x40);
            for (uint64_t s = sp; s; s = safe_u64(s + 0x40)) if (!is_bp(s)) { native_supers.insert(s); break; }
            const auto& mine = chain_vals(cls);
            static const std::map<std::string, std::string> none;
            const auto& base = sp ? chain_vals(sp) : none;
            std::string r = "{";
            bool f1 = true;
            for (const auto& [k, v] : mine) {
                auto b = base.find(k);
                if (b != base.end() && b->second == v) continue;
                r += (f1 ? "" : ",") + js(k) + ":" + v; f1 = false;
            }
            return r + "}";
        };
        std::map<uint64_t, std::string> sym;
        o << "{\"classes\":{";
        bool first = true;
        for (size_t qi = 0; qi < queue.size(); ++qi) {
            uint64_t cls = queue[qi];
            std::string cn;
            try { cn = object_name(cls); } catch (...) { continue; }
            o << (first ? "" : ",") << "\n" << js(cn) << ":{";
            first = false;
            uint64_t sp = safe_u64(cls + 0x40);
            std::string sup;
            if (sp) try { sup = object_name(sp); } catch (...) {}
            if (sp && is_bp(sp) && bp_set.insert(sp).second) queue.push_back(sp);
            int32_t psize = -1;
            try { psize = i32(cls + 0x58); } catch (...) {}
            o << "\"super\":" << js(sup) << ",\"size\":" << psize << ",\"props\":" << props_json(cls);
            auto c = cdo_of.find(cls);
            if (c != cdo_of.end() && psize > 0 && psize <= 1 << 20) {
                std::vector<uint8_t> b((size_t)psize);
                if (read(c->second, b.data(), b.size())) o << ",\"cdo\":\"" << hexs(b) << "\"";
                o << ",\"defaults\":" << defaults_json(cls, c->second);
            }
            o << ",\"funcs\":{";
            int guard = 0; bool ff = true;
            for (uint64_t fn = safe_u64(cls + 0x48); fn && guard < 1024; fn = safe_u64(fn + 0x28), ++guard) {
                std::string fnm;
                try { UObjectHead u; if (!uobject(fn, u)) break; fnm = fname(u.name_idx, u.name_num); } catch (...) { break; }
                o << (ff ? "" : ",") << js(fnm) << ":{" << fn_head(fn);
                ff = false;
                uint64_t data = 0; int32_t n = 0;
                try { data = u64(fn + 0x60); n = i32(fn + 0x68); } catch (...) {}
                std::vector<uint8_t> b;
                if (data && n > 0 && n <= 1 << 20) { b.resize((size_t)n); if (!read(data, b.data(), b.size())) b.clear(); }
                o << ",\"hex\":\"" << hexs(b) << "\",\"names\":{";
                bool nf = true;
                for (int k = 0; k + 13 <= (int)b.size(); ++k) {
                    if (b[k] != 0x21 && b[k] != 0x1B && b[k] != 0x45) continue;
                    uint32_t ci, num; memcpy(&ci, b.data() + k + 1, 4); memcpy(&num, b.data() + k + 9, 4);
                    if (num > (1u << 20)) continue;   // 卡名的数字后缀也是 FName 编号（card_event_convoy_175 = card_event_convoy + 176），不能卡得太小
                    try {
                        std::string nm = fname(ci, num);
                        if (nm.empty() || nm.size() >= 128) continue;
                        o << (nf ? "" : ",") << "\"" << (k + 1) << "\":" << js(nm);
                        nf = false;
                    } catch (...) {}
                }
                o << "}}";
                for (int k = 0; k + 8 <= (int)b.size(); ++k) {
                    uint64_t q; memcpy(&q, b.data() + k, 8);
                    if (q < 0x10000 || (q >> 48) || sym.count(q)) continue;
                    if (all.count(q)) {
                        try {
                            UObjectHead u; if (!uobject(q, u)) continue;
                            std::string cc = class_of(q);
                            sym[q] = cc + " " + obj_full(q);
                            if (cc == "Function" && u.outer) {
                                if (is_bp(u.outer)) { if (bp_set.insert(u.outer).second) queue.push_back(u.outer); }
                                else native_fn.insert(q);
                            } else if (cc == "BlueprintGeneratedClass" && bp_set.insert(q).second) queue.push_back(q);
                            else if (cc == "ScriptStruct" || cc == "UserDefinedStruct") structs.insert(q);
                            else if (u.cls && class_of(u.cls) == "BlueprintGeneratedClass" && object_name(q).rfind("Default__", 0) == 0) {
                                // 引用的是蓝图函数库等的类默认对象（obj(Default__X_C).F(...)）：把它的类也导出
                                if (bp_set.insert(u.cls).second) queue.push_back(u.cls);
                            }
                        } catch (...) {}
                    } else {
                        try {
                            std::string t = field_type(q);
                            if (t.size() < 8 || t.compare(t.size() - 8, 8, "Property") != 0) continue;
                            sym[q] = "[" + t + "] " + fname(u32(q + 0x20), u32(q + 0x24));
                        } catch (...) {}
                    }
                }
            }
            o << "}}";
        }
        o << "\n},\"native_classes\":{";
        first = true;
        {
            std::set<uint64_t> todo = native_supers, done2;
            while (!todo.empty()) {
                uint64_t nc = *todo.begin(); todo.erase(todo.begin());
                if (!done2.insert(nc).second) continue;
                std::string nm; try { nm = object_name(nc); } catch (...) { continue; }
                uint64_t sp = safe_u64(nc + 0x40);
                std::string sup; if (sp) try { sup = object_name(sp); todo.insert(sp); } catch (...) {}
                int32_t psize = -1; try { psize = i32(nc + 0x58); } catch (...) {}
                o << (first ? "" : ",") << "\n" << js(nm) << ":{\"super\":" << js(sup) << ",\"size\":" << psize << ",\"props\":" << props_json(nc);
                // 原生类自己的函数（签名 + UFunction 地址）：蓝图按名字调用的事件（BlueprintNativeEvent 的默认实现要反汇编）
                o << ",\"funcs\":{";
                {
                    int g2 = 0; bool ff2 = true;
                    for (uint64_t fn = safe_u64(nc + 0x48); fn && g2 < 2048; fn = safe_u64(fn + 0x28), ++g2) {
                        std::string fnm;
                        try { UObjectHead u; if (!uobject(fn, u)) break; if (class_of(fn) != "Function") continue; fnm = fname(u.name_idx, u.name_num); } catch (...) { break; }
                        char ad[32]; snprintf(ad, sizeof ad, "%llx", (unsigned long long)fn);
                        o << (ff2 ? "" : ",") << js(fnm) << ":{" << fn_head(fn) << ",\"addr\":\"" << ad << "\"}";
                        ff2 = false;
                    }
                }
                o << "}";
                if (cdo_of.count(nc)) {
                    const auto& mv = chain_vals(nc);
                    o << ",\"defaults\":{";
                    bool f1 = true;
                    for (const auto& [k, v] : mv) { o << (f1 ? "" : ",") << js(k) << ":" << v; f1 = false; }
                    o << "}";
                }
                o << "}";
                first = false;
            }
        }
        o << "\n},\"natives\":{";
        first = true;
        for (uint64_t fn : native_fn) {
            try { o << (first ? "" : ",") << "\n" << js(obj_full(fn)) << ":{" << fn_head(fn) << "}"; first = false; } catch (...) {}
        }
        o << "\n},\"structs\":{";
        first = true;
        std::set<uint64_t> done;
        while (true) {                                    // 结构体字段里还会引用别的结构体
            std::vector<uint64_t> todo;
            for (uint64_t s : structs) if (!done.count(s)) todo.push_back(s);
            if (todo.empty()) break;
            for (uint64_t s : todo) {
                done.insert(s);
                try {
                    std::string pj = props_json(s);
                    o << (first ? "" : ",") << "\n" << js(obj_full(s)) << ":{\"size\":" << i32(s + 0x58) << ",\"props\":" << pj << "}";
                    first = false;
                } catch (...) {}
            }
        }
        // 全部枚举（UEnum / UserDefinedEnum）：Names TArray<TPair<FName, int64>> @+0x40（同 diag_enums）。
        // 用户定义枚举的项名是 NewEnumerator0 …，显示名另存，这里只导出项名与值
        o << "\n},\"enums\":{";
        first = true;
        for (uint64_t e : all) {
            UObjectHead u;
            if (!uobject(e, u) || !u.cls) continue;
            std::string cn;
            try { cn = class_name_cached(u.cls); } catch (...) { continue; }
            if (cn != "Enum" && cn != "UserDefinedEnum") continue;
            try {
                std::string nm = fname(u.name_idx, u.name_num);
                uint64_t data = u64(e + 0x40); int32_t n = i32(e + 0x48);
                if (!data || n <= 0 || n > 512) continue;
                std::string r = "[";
                for (int32_t k = 0; k < n; ++k) {
                    std::string item = fname(u32(data + (uint64_t)k * 16), u32(data + (uint64_t)k * 16 + 4));
                    size_t c2 = item.find("::");
                    if (c2 != std::string::npos) item = item.substr(c2 + 2);
                    r += (k ? "," : "") + std::string("[") + js(item) + "," + std::to_string((long long)u64(data + (uint64_t)k * 16 + 8)) + "]";
                }
                o << (first ? "" : ",") << "\n" << js(nm) << ":" << r << "]";
                first = false;
            } catch (...) {}
        }
        o << "\n},\"session\":" << sim_session_json() << ",\"server_config\":" << sim_config_json();
        o << ",\"sym\":{";
        first = true;
        char hx[24];
        for (auto& [q, nm] : sym) { snprintf(hx, sizeof hx, "%llx", (unsigned long long)q); o << (first ? "" : ",") << "\n\"" << hx << "\":" << js(nm); first = false; }
        o << "\n}}\n";
    }

    // 模拟器研究记录（B-054，--diag-sim-trace）：BP_CardFunctions_C.cardsRandomStream {InitialSeed, Seed}。
    // 对局里有多个实例（菜单里也有一个），取 InitialSeed == match_id 的那个；没有对上的取 InitialSeed 非零的。
    // 种子是隐藏信息（能推出抽牌顺序），只给本地研究记录用，不进任何记牌器输出（SIMULATOR.md 第 0 节）
    bool read_card_rng(long long match_id, int32_t& init, int32_t& seed) {
        if (!rng_cls_) {
            rng_cls_ = find_class("BP_CardFunctions_C");
            if (!rng_cls_) return false;
            rng_off_ = find_property(rng_cls_, "cardsRandomStream").offset;
        }
        if (rng_off_ < 0) return false;
        auto rd = [&](uint64_t o, int32_t& a, int32_t& b) {
            try { a = i32(o + rng_off_); b = i32(o + rng_off_ + 4); return true; } catch (...) { return false; }
        };
        if (rng_obj_ && is_instance_of(rng_obj_, rng_cls_, "BP_CardFunctions_C") && rd(rng_obj_, init, seed)
            && (long long)(uint32_t)init == (match_id & 0xFFFFFFFFLL))
            return true;
        const ULONGLONG now = GetTickCount64();
        if (now - rng_scan_ms_ < 2000) return rng_obj_ && rd(rng_obj_, init, seed);
        rng_scan_ms_ = now;
        uint64_t best = 0, any = 0;
        for_each_object([&](int32_t, uint64_t ptr) {
            UObjectHead u;
            if (best || !uobject(ptr, u) || u.cls != rng_cls_) return;
            int32_t a = 0, b = 0;
            if (!rd(ptr, a, b) || a == 0) return;
            if ((long long)(uint32_t)a == (match_id & 0xFFFFFFFFLL)) best = ptr; else if (!any) any = ptr;
        });
        rng_obj_ = best ? best : any;
        return rng_obj_ && rd(rng_obj_, init, seed);
    }

    // 诊断：在所有类（含蓝图 / 控件蓝图类）自身声明的属性里按名字子串搜索，输出 “类.属性 offset type”
    std::vector<std::string> diag_find_prop(const std::string& filter) {
        std::string f = filter;
        for (auto& ch : f) ch = (char)tolower((unsigned char)ch);
        std::vector<std::string> out;
        for_each_object([&](int32_t, uint64_t ptr) {
            UObjectHead u;
            if (!uobject(ptr, u) || !u.cls) return;
            const std::string& cn = class_name_cached(u.cls);
            if (cn != "Class" && cn != "BlueprintGeneratedClass" && cn != "WidgetBlueprintGeneratedClass"
                && cn != "AnimBlueprintGeneratedClass" && cn != "ScriptStruct" && cn != "UserDefinedStruct") return;
            std::string cls_name;
            try { cls_name = fname(u.name_idx, u.name_num); } catch (...) { return; }
            int guard = 0;
            for (uint64_t fp = safe_u64(ptr + 0x50); fp && guard < 4096; fp = safe_u64(fp + 0x18), ++guard) {
                try {
                    std::string nm = fname(u32(fp + 0x20), u32(fp + 0x24));
                    std::string lower = nm;
                    for (auto& ch : lower) ch = (char)tolower((unsigned char)ch);
                    if (lower.find(f) == std::string::npos) continue;
                    uint64_t fc = safe_u64(fp + 0x08);
                    std::string type = fc ? fname(u32(fc), u32(fc + 4)) : "?";
                    out.push_back(cn.substr(0, 6) + " " + cls_name + "." + nm + " offset=" + std::to_string(i32(fp + 0x44)) + " " + type);
                } catch (...) { continue; }
            }
        });
        std::sort(out.begin(), out.end());
        return out;
    }

    // 诊断：列出名字含 filter 的类（Class / BlueprintGeneratedClass），以及每个类当前的实例数（排除 CDO）
    std::vector<std::string> diag_classes(const std::string& filter) {
        std::string f = filter;
        for (auto& ch : f) ch = (char)tolower((unsigned char)ch);
        std::map<uint64_t, std::pair<std::string, int>> cls;
        for_each_object([&](int32_t, uint64_t ptr) {
            UObjectHead u;
            if (!uobject(ptr, u) || !u.cls) return;
            const std::string& cn = class_name_cached(u.cls);
            if (cn != "Class" && cn != "BlueprintGeneratedClass") return;
            std::string nm;
            try { nm = fname(u.name_idx, u.name_num); } catch (...) { return; }
            std::string lower = nm;
            for (auto& ch : lower) ch = (char)tolower((unsigned char)ch);
            if (lower.find(f) != std::string::npos) cls[ptr] = {cn + " " + nm, 0};
        });
        for_each_object([&](int32_t, uint64_t ptr) {
            UObjectHead u;
            if (!uobject(ptr, u)) return;
            auto it = cls.find(u.cls);
            if (it == cls.end()) return;
            try { if (fname(u.name_idx, u.name_num).rfind("Default__", 0) == 0) return; } catch (...) { return; }
            ++it->second.second;
        });
        std::vector<std::string> out;
        for (auto& [p, v] : cls) out.push_back(v.first + " instances=" + std::to_string(v.second));
        std::sort(out.begin(), out.end());
        return out;
    }

    // 诊断：按 (outer 类链, side, location, id==0, seen) 汇总 BaseCardObject 数量，
    // 只输出计数不输出卡名。用于区分对局实例与收藏/卡组编辑器等非对局对象。
    std::map<std::string, int> diag_card_groups() {
        std::map<std::string, int> out;
        for (const Card& c : cards_) {
            UObjectHead u;
            std::string chain;
            uint64_t o = 0;
            if (uobject(c.ptr, u)) o = u.outer;
            for (int depth = 0; depth < 3 && o; ++depth) {
                UObjectHead ou;
                if (!uobject(o, ou)) break;
                chain += (depth ? "<" : "") + class_name_cached(ou.cls);
                o = ou.outer;
            }
            std::string key = "outer=" + (chain.empty() ? std::string("-") : chain)
                + " side=" + std::to_string(c.side) + " loc=" + std::to_string(c.location)
                + (c.card_id ? " id>0" : " id=0") + (c.seen ? " seen" : "") + (c.revealed ? " revealed" : "");
            out[key]++;
        }
        return out;
    }

private:
    HANDLE handle_ = nullptr;
    uint32_t pid_ = 0;
    uint64_t base_ = 0;
    const ClientProfile* profile_ = nullptr;
    uint32_t gobjects_rva_ = 0, name_pool_rva_ = 0;
    std::string client_id_, digest_;
    bool auto_located_ = false;
    std::unordered_map<uint32_t, std::string> fname_cache_;
    std::vector<Card> cards_;
    int local_side_ = -1, turn_ = -1, deck_left_ = -1, deck_right_ = -1;
    bool finished_ = false;

    // ---- 底层读取 --------------------------------------------------------
    bool read(uint64_t addr, void* buf, size_t size) const {
        SIZE_T got = 0;
        return ReadProcessMemory(handle_, (LPCVOID)addr, buf, size, &got) && got == size;
    }
    uint8_t  u8 (uint64_t a) { uint8_t  v; if (!read(a, &v, 1)) throw ReaderError(MSG_READ_FAILED); return v; }
    int32_t  i32(uint64_t a) { int32_t v; if (!read(a, &v, 4)) throw ReaderError(MSG_READ_FAILED); return v; }
    uint32_t u32(uint64_t a) { uint32_t v; if (!read(a, &v, 4)) throw ReaderError(MSG_READ_FAILED); return v; }
    uint64_t u64(uint64_t a) { uint64_t v; if (!read(a, &v, 8)) throw ReaderError(MSG_READ_FAILED); return v; }

    // ---- 进程/模块枚举（Toolhelp32，与原版一致）--------------------------
    static std::vector<uint32_t> find_game_pids() {
        std::vector<uint32_t> out;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) throw ReaderError("Process enumeration failed");
        PROCESSENTRY32W pe{}; pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                if (_wcsicmp(pe.szExeFile, GAME_MODULE) == 0) out.push_back(pe.th32ProcessID);
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
        return out;
    }

    bool find_main_module() {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid_);
        if (snap == INVALID_HANDLE_VALUE) throw ReaderError(MSG_MODULE_ENUM);
        MODULEENTRY32W me{}; me.dwSize = sizeof(me);
        bool found = false;
        if (Module32FirstW(snap, &me)) {
            do {
                if (_wcsicmp(me.szModule, GAME_MODULE) == 0) {
                    base_ = (uint64_t)me.modBaseAddr;
                    module_path_ = me.szExePath;   // 门禁哈希对象：磁盘上的 EXE 文件
                    found = true; break;
                }
            } while (Module32NextW(snap, &me));
        }
        CloseHandle(snap);
        return found;
    }
    std::wstring module_path_;

    // ---- 远程 PE 校验（原版 0x14002a0be 起）-------------------------------
    void validate_remote_pe() {
        uint8_t mz[2];
        if (!read(base_, mz, 2) || mz[0] != 'M' || mz[1] != 'Z') throw ReaderError(MSG_PE_HEADER);
        uint32_t e_lfanew = u32(base_ + 0x3C);
        uint8_t pe[4];
        if (!read(base_ + e_lfanew, pe, 4) || pe[0] != 'P' || pe[1] != 'E') throw ReaderError(MSG_NT_HEADER);
        timestamp_ = u32(base_ + e_lfanew + 8);
        size_of_image_ = u32(base_ + e_lfanew + 0x50);
    }
    uint32_t timestamp_ = 0, size_of_image_ = 0;

    // ---- SHA-256 门禁：哈希游戏 EXE 文件（与 CLIENT_COMPATIBILITY.md 的文件哈希一致，
    //    映射映像因节对齐与文件不同，不是原版门禁对象），另做远程映像身份比对。
    const ClientProfile* gate_remote_hash() {
        BCRYPT_ALG_HANDLE alg = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        NTSTATUS st = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
        if (st != 0) throw ReaderError("CNG SHA-256 unavailable");
        std::string digest;
        try {
            if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) != 0)
                throw ReaderError("CNG hash init failed");
            HANDLE f = CreateFileW(module_path_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f == INVALID_HANDLE_VALUE) throw ReaderError("Game exe file open failed");
            std::vector<uint8_t> chunk(4u << 20);
            for (;;) {
                DWORD n = 0;
                if (!ReadFile(f, chunk.data(), (DWORD)chunk.size(), &n, nullptr) )
                    { CloseHandle(f); throw ReaderError(MSG_READ_FAILED); }
                if (n == 0) break;
                BCryptHashData(hash, chunk.data(), n, 0);
            }
            CloseHandle(f);
            unsigned char out[32];
            BCryptFinishHash(hash, out, sizeof(out), 0);
            static const char* hex = "0123456789abcdef";
            for (unsigned char b : out) { digest += hex[b >> 4]; digest += hex[b & 15]; }
            BCryptDestroyHash(hash); hash = nullptr;
            BCryptCloseAlgorithmProvider(alg, 0); alg = nullptr;
        } catch (...) {
            if (hash) BCryptDestroyHash(hash);
            if (alg) BCryptCloseAlgorithmProvider(alg, 0);
            throw;
        }
        digest_ = digest;
        for (const ClientProfile& p : kProfiles) {
            if (digest == p.sha256) {
                if (p.timestamp != timestamp_ || p.image_size != size_of_image_)
                    throw ReaderError(MSG_IDENTITY);
                return &p;
            }
        }
        return nullptr;   // 未知构建：交给 locate_by_signature()
    }

    // ---- 未知构建：特征码定位 GObjects / FNamePool --------------------------
    // 扫描远程镜像的可执行节 → 投票 → 逐个候选做活进程校验。结果按 EXE 哈希缓存
    // （进程内），重连同一构建不再重扫。
    void locate_by_signature() {
        struct Found { uint32_t gobj, pool; };
        static std::map<std::string, Found> cache;
        const std::string key = digest_ + ":" + std::to_string(timestamp_);
        auto fail = [&] { return ReaderError(MSG_UNSUPPORTED + digest_ + MSG_SCAN_FAILED); };

        auto try_pair = [&](uint32_t gobj, uint32_t pool) {
            gobjects_rva_ = gobj; name_pool_rva_ = pool; fname_cache_.clear();
            try { return fname(0) == "None" && object_array_ok(); }
            catch (const ReaderError&) { return false; }
        };

        bool ok = false;
        auto it = cache.find(key);
        if (it != cache.end()) ok = try_pair(it->second.gobj, it->second.pool);
        if (!ok) {
            Votes gobj, pool;
            std::vector<uint8_t> hdr(0x1000);
            if (!read(base_, hdr.data(), hdr.size())) throw fail();
            const size_t CHUNK = 8u << 20, OVERLAP = 64;
            std::vector<uint8_t> buf(CHUNK + OVERLAP);
            for (const PeSection& s : pe_sections(hdr.data(), hdr.size())) {
                if (!(s.flags & SCN_EXECUTE)) continue;
                for (uint32_t off = 0; off < s.vsize; off += (uint32_t)CHUNK) {
                    size_t n = std::min<size_t>(CHUNK + OVERLAP, s.vsize - off);
                    if (!read(base_ + s.rva + off, buf.data(), n)) continue;   // 不可读页：跳过该块
                    scan_votes(buf.data(), n, s.rva + off, size_of_image_, kSigGObjects, gobj);
                    scan_votes(buf.data(), n, s.rva + off, size_of_image_, kSigNamePool, pool);
                }
            }
            // OVERLAP 区在相邻两块里各扫一次，可能重复计票；只影响票数，不影响排序结论。
            for (auto& [g, gv] : top_votes(gobj)) {
                for (auto& [p, pv] : top_votes(pool)) {
                    if (try_pair(g, p)) { ok = true; break; }
                }
                if (ok) break;
            }
            if (!ok) throw fail();
            cache[key] = {gobjects_rva_, name_pool_rva_};
        }
        auto_located_ = true;
        std::wstring lower = module_path_;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
        client_id_ = (lower.find(L"steamapps") != std::wstring::npos) ? "steam" : "official";
        client_id_ += "（新版本·自动定位）";
    }

    // ---- FName 解码（复刻 0x14004f710）------------------------------------
public:
    std::string fname(uint32_t index, uint32_t number = 0) {
        auto it = fname_cache_.find(index);
        std::string base_str;
        if (it != fname_cache_.end()) base_str = it->second;
        else {
            uint64_t pool = base_ + name_pool_rva_;
            uint32_t block_idx = index >> 16;
            uint32_t block_count = u32(pool + 8);
            if (block_idx >= 0x2000 || block_idx > block_count) throw ReaderError(MSG_BLOCK_RANGE);
            uint64_t block = u64(pool + 0x10 + (uint64_t)block_idx * 8);
            uint64_t entry = block + (uint64_t)(index & 0xFFFF) * 2;
            uint16_t header;
            if (!read(entry, &header, 2)) throw ReaderError(MSG_READ_FAILED);
            uint32_t len = header >> 6, wide = header & 1;
            if (len == 0) throw ReaderError(MSG_FNAME_LEN);
            std::vector<uint8_t> raw((size_t)(wide + 1) * len);
            if (!read(entry + 2, raw.data(), raw.size())) throw ReaderError(MSG_READ_FAILED);
            if (wide) {
                std::wstring w(len, L'\0');
                memcpy(w.data(), raw.data(), raw.size());
                int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)len, nullptr, 0, nullptr, nullptr);
                base_str.resize((size_t)n);
                WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)len, base_str.data(), n, nullptr, nullptr);
            } else {
                base_str.assign(raw.begin(), raw.end());
            }
            fname_cache_[index] = base_str;
        }
        if (number) { base_str += "_"; base_str += std::to_string(number - 1); }
        return base_str;
    }

private:
    // ---- TUObjectArray sanity（复刻 0x14007433e..b4）----------------------
    bool object_array_ok() {
        uint64_t g = base_ + gobjects_rva_;
        int32_t num = i32(g + 0x14);
        if (num < 0x3E9 || (uint32_t)num > 0x2DC2D7 + 0x3E9) return false;
        if (num > i32(g + 0x10)) return false;
        int32_t num_chunks = i32(g + 0x1C), max_chunks = i32(g + 0x18);
        if (num_chunks < 1 || num_chunks > max_chunks || max_chunks > 0x100) return false;
        if (num > (num_chunks << 16)) return false;
        return true;
    }

    // ---- UObject 头（0x28B：flags/internal/class/FName/outer）--------------
    struct UObjectHead {
        uint32_t flags, internal;
        uint64_t cls;
        uint32_t name_idx, name_num;
        uint64_t outer;
    };
    bool uobject(uint64_t ptr, UObjectHead& out) {
        uint8_t buf[0x28];
        if (!read(ptr, buf, sizeof(buf))) return false;
        memcpy(&out.flags,    buf + 0x08, 4);
        memcpy(&out.internal, buf + 0x0C, 4);
        memcpy(&out.cls,      buf + 0x10, 8);
        memcpy(&out.name_idx, buf + 0x18, 4);
        memcpy(&out.name_num, buf + 0x1C, 4);
        memcpy(&out.outer,    buf + 0x20, 8);
        return (out.flags & 0x18000) == 0;   // 原版 0x1400744f9：Unreachable 拒收
    }

    // ---- 遍历（FUObjectItem 24B，每块 0x10000 项，复刻 0x1400743f0）-------
    template <typename Fn>
    void for_each_object(Fn&& fn) {
        uint64_t g = base_ + gobjects_rva_;
        int32_t num = i32(g + 0x14), num_chunks = i32(g + 0x1C);
        uint64_t chunks = u64(g);
        for (int32_t chunk = 0; chunk < num_chunks; ++chunk) {
            uint64_t chunk_ptr = u64(chunks + (uint64_t)chunk * 8);
            int32_t base_index = chunk << 16;
            int32_t count = std::min(0x10000, num - base_index);
            if (count <= 0) break;
            std::vector<uint8_t> blob((size_t)count * 24);
            if (!read(chunk_ptr, blob.data(), blob.size())) continue;
            for (int32_t i = 0; i < count; ++i) {
                uint64_t ptr;
                memcpy(&ptr, &blob[(size_t)i * 24], 8);
                if (ptr) fn(base_index + i, ptr);
            }
        }
    }

    std::string object_name(uint64_t ptr) {
        UObjectHead u;
        if (!uobject(ptr, u)) return {};
        return fname(u.name_idx, u.name_num);
    }
    std::string class_of(uint64_t ptr) {
        UObjectHead u;
        if (!uobject(ptr, u) || !u.cls) return {};
        return class_name_cached(u.cls);
    }
    // 类对象常驻，按指针缓存类名：全量扫描从每对象 3 次读降为 1 次
    const std::string& class_name_cached(uint64_t cls) {
        auto it = cls_name_cache_.find(cls);
        if (it != cls_name_cache_.end()) return it->second;
        return cls_name_cache_[cls] = object_name(cls);
    }

    // ---- 布局：运行时反射，常量兜底 ----------------------------------------
    struct Layout {
        bool resolved = false;
        uint64_t card_cls = 0, gs_cls = 0, logic_cls = 0;
        int32_t c_name = CARD_NAME_FIELD, c_id = CARD_CARD_ID, c_side = CARD_SIDE,
                c_loc = CARD_LOCATION, c_locnum = CARD_LOCATION_NUM, c_seen = CARD_CARD_SEEN;
        uint8_t c_seen_mask = 0xFF;
        int32_t c_revealed = -1;        // isRevealed：无内置常量，仅反射（游戏二进制含该属性名）
        uint8_t c_revealed_mask = 0xFF;
        int32_t c_covert = -1;          // hasCovert：无内置常量，仅反射
        uint8_t c_covert_mask = 0xFF;
        // 生成者字段：名字未确认（exe 里有 spawnerID 参数名），按名字特征在 BaseCardObject 上反射查找；
        // IntProperty = 生成者 cardID，ObjectProperty = 生成者对象指针（再读其 CardID）。无内置常量。
        int32_t c_spawner = -1;
        int     c_spawner_kind = 0;     // 0 无 1 int 2 object
        std::string c_spawner_name;
        int32_t c_spawn_chosen = -1;    // spawnCardChosen（FString）：仅反射，读出后只取哈希
        // 战斗数值 / 对局状态：均无内置常量，仅反射（--diag-battle 实测确认语义）
        int32_t c_max_atk = -1, c_max_def = -1, c_atk_count = -1, c_target = -1;
        int32_t gs_local_turn = -1, gs_start_side = -1, gs_fac_main_l = -1, gs_fac_main_r = -1,
                gs_fac_ally_l = -1, gs_fac_ally_r = -1, gs_hq_dmg_l = -1, gs_hq_dmg_r = -1,
                gs_fatigue_l = -1, gs_fatigue_r = -1, gs_destroyed_l = -1, gs_destroyed_r = -1;
        uint8_t gs_local_turn_mask = 0xFF;
        int32_t lg_winner = -1, lg_pregame = -1;
        int32_t c_json = -1;                     // BaseCardObject.customJson（BlueprintJsonObject = TSharedPtr<FJsonObject>）
        int32_t c_cost = -1, c_cost_buff = -1, gs_op_spent = -1, gs_slots_lost_l = -1, gs_slots_lost_r = -1;
        // buffsFromCards（TMap<int32, CardBuffData>）：ChangeKreditCost 实时维护其中的 kredit_SetValue / kredit_permBuff / kredit_tempBuffGive
        int32_t c_buffs = -1, cb_voff = 8, cb_stride = 112, cb_map_off = 16, bm_voff = 16, bm_stride = 32;
        int32_t gs_map = -1, gs_deck_l = GS_DECK_LEFT, gs_deck_r = GS_DECK_RIGHT,
                gs_turn = GS_TURN_NUMBER, gs_finished = GS_MATCH_FINISHED;
        uint8_t gs_finished_mask = 0xFF;
        int32_t lg_gsref = -1, lg_side = LOGIC_LOCAL_SIDE;
        // 战斗日志（BP_History_C，见 MAINTENANCE.md“战斗日志”）：条目数组 + 条目序号 → 受影响的牌（含 InstigatorID）
        uint64_t hist_cls = 0;
        bool hist_tried = false;                 // 已尝试解析（类在进入对局后才加载）
        int32_t h_logic = -1, h_log = -1, h_map = -1;
        int32_t le_size = 0, le_idx = -1, le_inst = -1, le_type = -1, le_owned = -1;   // F_BattleLog_Instigator_Entry
        int32_t ac_size = 0, ac_card = -1, ac_inst = -1;                // F_BattleLog_AffectedCard
        // 动作流（BP_OnlineMatch_C.AllMatchActions：TArray<Action2>；action_data 与 sub_actions[].Values 的元素是同一种键值结构体）
        uint64_t om_cls = 0;
        bool om_tried = false;
        int32_t om_logic = -1, om_all = -1;
        int32_t ma_size = 0, ma_id = -1, ma_type = -1, ma_player = -1, ma_data = -1, ma_subs = -1;   // Action2
        int32_t kv_size = 0, kv_name = -1, kv_value = -1, kv_text = -1;                              // 键值
        int32_t sa_size = 0, sa_name = -1, sa_values = -1;                                           // SubAction
        std::vector<std::string> notes;
    };
    Layout layout_;

    // 生成者字段：先按已知候选名精确匹配，再按名字特征模糊匹配；只接受 IntProperty / ObjectProperty。
    // 所有特征命中的属性都写进 notes（--diag-layout 可见），便于实测时确认哪个才是真的。
    void resolve_spawner(Layout& L) {
        if (!L.card_cls) return;
        static const char* EXACT[] = {"spawnerID", "spawnerId", "SpawnerID", "spawnerCardID", "SpawnerCardID",
                                      "spawnedBy", "SpawnedBy", "creatorID", "creatorCardID", "CreatorCardID",
                                      "createdByCardID", "CreatedBy", "parentCardID", "ParentCard", "sourceCardID"};
        static const char* FUZZY[] = {"spawner", "spawnedby", "creator", "createdby", "parentcard", "sourcecard",
                                      "originalcard", "generatedby", "developedby"};
        struct Cand { std::string name; PropInfo p; int rank; };
        std::vector<Cand> cands;
        try {
            for_each_property(L.card_cls, [&](const std::string& nm, const PropInfo& p) {
                std::string low = nm;
                for (auto& ch : low) ch = (char)tolower((unsigned char)ch);
                if (low.find("copyspawner") != std::string::npos) return false;   // 卡牌效果参数，不是来源
                int rank = -1;
                for (size_t i = 0; i < sizeof(EXACT) / sizeof(EXACT[0]); ++i)
                    if (nm == EXACT[i]) { rank = (int)i; break; }
                if (rank < 0)
                    for (const char* f : FUZZY)
                        if (low.find(f) != std::string::npos) { rank = 100; break; }
                if (rank >= 0) cands.push_back({nm, p, rank});
                return false;
            });
        } catch (const ReaderError& e) {
            L.notes.push_back(std::string("BaseCardObject spawner search error: ") + e.what());
            return;
        }
        if (cands.empty()) { L.notes.push_back("BaseCardObject spawner field: none found (time-window attribution)"); return; }
        std::stable_sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.rank < b.rank; });
        for (const auto& c : cands) {
            bool ok = (c.p.type == "IntProperty" && c.p.size == 4) || c.p.type == "ObjectProperty";
            std::string note = "BaseCardObject spawner candidate " + c.name + " offset=" + std::to_string(c.p.offset)
                             + " size=" + std::to_string(c.p.size) + " type=" + c.p.type;
            if (ok && L.c_spawner < 0 && c.p.offset >= 0 && c.p.offset + 8 <= 0x400) {
                L.c_spawner = c.p.offset;
                L.c_spawner_kind = c.p.type == "IntProperty" ? 1 : 2;
                L.c_spawner_name = c.name;
                note += "  <- used";
            }
            L.notes.push_back(note);
        }
    }

    void resolve_layout() {
        Layout L;
        L.card_cls = find_class("BaseCardObject");
        L.gs_cls = find_class("BP_GameState_Battle_C");
        L.logic_cls = find_class("BP_Logic_C");
        auto take = [&](uint64_t cls, const char* cname, const char* prop, int32_t& slot,
                        const char* want_type, uint8_t* bool_mask = nullptr) {
            if (!cls) {
                L.notes.push_back(std::string(cname) + " class not found; " + prop + " uses constant " + std::to_string(slot));
                return;
            }
            PropInfo p;
            try { p = find_property(cls, prop); } catch (const ReaderError& e) {
                L.notes.push_back(std::string(cname) + "." + prop + " reflection error: " + e.what());
                return;
            }
            if (p.offset < 0) {
                L.notes.push_back(std::string(cname) + "." + prop + " not found; constant " + std::to_string(slot));
                return;
            }
            if (want_type && p.type != want_type) {
                L.notes.push_back(std::string("Unexpected property type/size for ") + cname + "." + prop + ": " + p.type);
                return;
            }
            int32_t off = p.offset;
            if (bool_mask && p.type == "BoolProperty") {
                // FBoolProperty: ByteOffset@0x71 FieldMask@0x73（读不到时用默认整字节）
                try {
                    uint8_t byte_off = u8(p.field + 0x71), field_mask = u8(p.field + 0x73);
                    if (field_mask) { off += byte_off; *bool_mask = field_mask; }
                } catch (...) {}
            }
            std::string note = std::string(cname) + "." + prop + " = " + std::to_string(off) + " (" + p.type + ")";
            if (slot >= 0 && slot != off) note += "  [constant was " + std::to_string(slot) + "]";
            L.notes.push_back(note);
            slot = off;
        };
        take(L.card_cls, "BaseCardObject", "Name", L.c_name, "NameProperty");   // FName 首字母大写
        take(L.card_cls, "BaseCardObject", "CardID", L.c_id, "IntProperty");
        take(L.card_cls, "BaseCardObject", "side", L.c_side, "EnumProperty");
        take(L.card_cls, "BaseCardObject", "Location", L.c_loc, "EnumProperty");
        take(L.card_cls, "BaseCardObject", "locationNumber", L.c_locnum, "IntProperty");
        take(L.card_cls, "BaseCardObject", "cardSeen", L.c_seen, "BoolProperty", &L.c_seen_mask);
        take(L.card_cls, "BaseCardObject", "isRevealed", L.c_revealed, "BoolProperty", &L.c_revealed_mask);
        take(L.card_cls, "BaseCardObject", "hasCovert", L.c_covert, "BoolProperty", &L.c_covert_mask);
        resolve_spawner(L);
        take(L.card_cls, "BaseCardObject", "spawnCardChosen", L.c_spawn_chosen, "StrProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "AllCardsInBattle", L.gs_map, "MapProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "DeckCardIDs_Left", L.gs_deck_l, "ArrayProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "DeckCardIDs_Right", L.gs_deck_r, "ArrayProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "CurrentTurnNumberInBattle", L.gs_turn, "IntProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "MatchFinished", L.gs_finished, "BoolProperty", &L.gs_finished_mask);
        take(L.logic_cls, "BP_Logic_C", "GameStateRef", L.lg_gsref, "ObjectProperty");
        take(L.logic_cls, "BP_Logic_C", "LocalPlayerSide", L.lg_side, "EnumProperty");
        take(L.card_cls, "BaseCardObject", "maxAttack", L.c_max_atk, "IntProperty");
        take(L.card_cls, "BaseCardObject", "maxDefense", L.c_max_def, "IntProperty");
        take(L.card_cls, "BaseCardObject", "attackCountThisTurn", L.c_atk_count, "IntProperty");
        take(L.card_cls, "BaseCardObject", "CurrentTarget", L.c_target, "ObjectProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "IsLocalClientTurn", L.gs_local_turn, "BoolProperty", &L.gs_local_turn_mask);
        take(L.gs_cls, "BP_GameState_Battle_C", "startingSide", L.gs_start_side, "EnumProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "LeftMainFaction", L.gs_fac_main_l, "EnumProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "RightMainFaction", L.gs_fac_main_r, "EnumProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "LeftAllyFaction", L.gs_fac_ally_l, "EnumProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "RightAllyFaction", L.gs_fac_ally_r, "EnumProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "HQ_DamagedThisTurn_Left", L.gs_hq_dmg_l, "IntProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "HQ_DamagedThisTurn_Right", L.gs_hq_dmg_r, "IntProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "FatigueDamageLeft", L.gs_fatigue_l, "IntProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "FatigueDamageRight", L.gs_fatigue_r, "IntProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "DestroyedCardsIDs_Left", L.gs_destroyed_l, "ArrayProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "DestroyedCardsIDs_Right", L.gs_destroyed_r, "ArrayProperty");
        take(L.logic_cls, "BP_Logic_C", "winnerSide", L.lg_winner, "EnumProperty");
        take(L.logic_cls, "BP_Logic_C", "PreGameState", L.lg_pregame, "ByteProperty");
        take(L.card_cls, "BaseCardObject", "kredits", L.c_cost, "IntProperty");
        take(L.card_cls, "BaseCardObject", "kreditsBuff", L.c_cost_buff, "IntProperty");
        take(L.card_cls, "BaseCardObject", "customJson", L.c_json, "StructProperty");
        resolve_buffs(L);
        take(L.gs_cls, "BP_GameState_Battle_C", "OperationKreditsSpentThisTurn", L.gs_op_spent, "IntProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "KreditSlotsLost_Left", L.gs_slots_lost_l, "IntProperty");
        take(L.gs_cls, "BP_GameState_Battle_C", "KreditSlotsLost_Right", L.gs_slots_lost_r, "IntProperty");
        L.resolved = true;
        layout_ = std::move(L);
        card_cls_ = layout_.card_cls;
    }

    // 类对象的 SuperStruct(@+0x40) 缓存：读失败或返回 0 不写缓存（永久根类 Object 除外），避免偶发读失败截断继承链；
    // 换局时与 cls_name_cache_ 一并清空，防止已回收类地址被复用
    uint64_t super_of(uint64_t cls) {
        auto it = super_cache_.find(cls);
        if (it != super_cache_.end()) return it->second;
        uint64_t next = 0;
        if (!read(cls + 0x40, &next, 8)) return 0;
        if (next || class_name_cached(cls) == "Object") super_cache_[cls] = next;
        return next;
    }
    bool is_subclass(uint64_t c, uint64_t cls, const char* cname) {
        for (int depth = 0; c && depth < 64; ++depth) {
            if (cls ? (c == cls) : (class_name_cached(c) == cname)) return true;
            c = super_of(c);
        }
        return false;
    }
    // instance-of 语义：对局卡牌是 BaseCardObject 的蓝图子类（card_xxx_C），
    // 须沿 SuperStruct(@+0x40) 继承链判定，而非类指针严格相等。
    bool is_instance_of(uint64_t ptr, uint64_t cls, const char* cname) {
        UObjectHead u;
        if (!ptr || !uobject(ptr, u) || !u.cls) return false;
        return is_subclass(u.cls, cls, cname);
    }
    bool logic_alive() { return logic_ && is_instance_of(logic_, layout_.logic_cls, "BP_Logic_C"); }

    uint64_t gs_of_logic(uint64_t logic) {
        if (!logic || layout_.lg_gsref < 0) return 0;
        uint64_t gs = 0;
        try { gs = u64(logic + layout_.lg_gsref); } catch (...) { return 0; }
        return is_instance_of(gs, layout_.gs_cls, "BP_GameState_Battle_C") ? gs : 0;
    }

    // GObjects 里找当前 BP_Logic_C：优先 GameStateRef 有效、索引最大（最新）的实例
    void find_logic() {
        last_logic_scan_ = frame_;
        // 收集所有 Logic 候选（内存中可能残留上一局的 Logic/GameState——
        // 实测同屏两个 GS：turn 26（残留）与 turn 30（当前）），按
        // “未结束优先，回合数最大”选当前局；否则取最新实例。
        struct Cand { uint64_t logic, gs; int64_t score; };
        std::vector<Cand> cands;
        uint64_t gs_fallback = 0, newest_any = 0;
        std::vector<uint64_t> hud_new, hist_new, om_new, draft_new, dcard_new, cam_new;
        bool have_classes = false;
        // 竞技场选牌界面的类只在进入选牌场景后加载，离开后可能被卸载：类对象不再是原名时重新找
        if (draft_cls_ && object_name(draft_cls_) != "BP_DraftDeckCreation_C") { draft_cls_ = 0; dl_.main = false; }
        if (dcard_cls_ && object_name(dcard_cls_) != "BP_DraftingCard_C") { dcard_cls_ = 0; dl_.card = false; }
        for_each_object([&](int32_t idx, uint64_t ptr) {
            UObjectHead u;
            if (!uobject(ptr, u) || !u.cls) return;
            const std::string& cn = class_name_cached(u.cls);
            if (cn == "Class" || cn == "BlueprintGeneratedClass") {
                have_classes = true;
                if (cn == "BlueprintGeneratedClass" && (!layout_.hist_cls || !layout_.om_cls || !draft_cls_ || !dcard_cls_)) {
                    std::string nm;
                    try { nm = fname(u.name_idx, u.name_num); } catch (...) { return; }
                    if (nm == "BP_History_C" && !layout_.hist_cls) layout_.hist_cls = ptr;
                    else if (nm == "BP_OnlineMatch_C" && !layout_.om_cls) layout_.om_cls = ptr;
                    else if (nm == "BP_DraftDeckCreation_C" && !draft_cls_) draft_cls_ = ptr;
                    else if (nm == "BP_DraftingCard_C" && !dcard_cls_) dcard_cls_ = ptr;
                }
                return;
            }
            if (cn.find("CameraManager") != std::string::npos) {     // 相机管理器（选牌提示按相机把卡牌投影到画面）
                std::string on;
                try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
                if (on.rfind("Default__", 0) != 0) { cam_new.push_back(ptr); if (u.cls != cam_cls_) { cam_cls_ = u.cls; cam_.tried = false; } }
                return;
            }
            if ((draft_cls_ && u.cls == draft_cls_) || (dcard_cls_ && u.cls == dcard_cls_)) {
                std::string on;
                try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
                if (on.rfind("Default__", 0) != 0) (u.cls == draft_cls_ ? draft_new : dcard_new).push_back(ptr);
                return;
            }
            if (layout_.hist_cls && u.cls == layout_.hist_cls) {
                std::string on;
                try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
                if (on.rfind("Default__", 0) != 0) hist_new.push_back(ptr);
                return;
            }
            if (layout_.om_cls && u.cls == layout_.om_cls) {
                std::string on;
                try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
                if (on.rfind("Default__", 0) != 0) om_new.push_back(ptr);
                return;
            }
            if (cn == "WidgetBlueprintGeneratedClass") {
                // 对局界面控件类：只在进入对局后才加载
                if (!hud_cls_) {
                    std::string nm;
                    try { nm = fname(u.name_idx, u.name_num); } catch (...) { return; }
                    if (nm == "BP_Widget_Battle_HUD_C") {
                        PropInfo a = find_property(ptr, "myLastKreditVisuals"), b = find_property(ptr, "enemyLastKreditVisuals");
                        if (a.offset >= 0 && b.offset >= 0) { hud_cls_ = ptr; hud_my_off_ = a.offset; hud_enemy_off_ = b.offset; }
                    }
                }
                return;
            }
            // HUD 实例（类名含 HUD 才做继承链判定，避免每个对象都走一遍）
            if (hud_cls_ && cn.find("HUD") != std::string::npos && is_subclass(u.cls, hud_cls_, "BP_Widget_Battle_HUD_C")) {
                std::string on;
                try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
                if (on.rfind("Default__", 0) != 0) hud_new.push_back(ptr);
                return;
            }
            bool is_logic = is_subclass(u.cls, layout_.logic_cls, "BP_Logic_C");
            bool is_gs = is_subclass(u.cls, layout_.gs_cls, "BP_GameState_Battle_C");
            if (!is_logic && !is_gs) return;
            std::string on;
            try { on = fname(u.name_idx, u.name_num); } catch (...) { return; }
            if (on.rfind("Default__", 0) == 0) return;      // 类默认对象
            if (is_gs) { gs_fallback = ptr; return; }
            newest_any = ptr;
            uint64_t gs = gs_of_logic(ptr);
            if (!gs) return;
            int64_t turn = -1, finished = 0;
            try {
                turn = i32(gs + layout_.gs_turn);
                finished = (u8(gs + layout_.gs_finished) & layout_.gs_finished_mask) ? 1 : 0;
            } catch (...) {}
            // 未结束的局优先（大幅加权），再比回合数，再比对象新旧
            int64_t score = (finished ? INT64_C(-1000000) : INT64_C(1000000)) + turn * 1000 + (idx & 0x3FF);
            cands.push_back({ptr, gs, score});
        });
        if (!have_classes) throw ReaderError(MSG_CORE_CLASSES);
        Cand pick{0, 0, INT64_MIN};
        for (const auto& c : cands)
            if (c.score > pick.score) pick = c;
        logic_ = pick.logic ? pick.logic : newest_any;
        gs_scan_fallback_ = (layout_.lg_gsref < 0) ? gs_fallback : 0;
        // 战斗日志：选 Logic 字段指向当前 Logic 的实例（旧局的实例可能还没回收）
        if (layout_.hist_cls && !layout_.hist_tried) resolve_history(layout_);
        uint64_t hist = 0;
        if (layout_.h_logic >= 0)
            for (uint64_t h : hist_new) if (safe_u64(h + layout_.h_logic) == logic_) hist = h;
        if (hist != hist_) { hist_ = hist; hist_cache_.clear(); card_first_.clear(); }
        // 动作流：同样选 Logic 指向当前 Logic 的 BP_OnlineMatch_C
        if (layout_.om_cls && !layout_.om_tried) resolve_actions(layout_);
        uint64_t om = 0;
        if (layout_.om_logic >= 0)
            for (uint64_t h : om_new) if (safe_u64(h + layout_.om_logic) == logic_) om = h;
        if (om != om_) { om_ = om; act_cache_.clear(); }
        // 内存里可能还留着上一局的 HUD 实例（GC 之前），全部保留，每帧选数值最近变化过的那个
        std::vector<HudCand> keep;
        for (uint64_t h : hud_new) {
            HudCand c; c.ptr = h;
            for (const auto& o : huds_) if (o.ptr == h) c = o;
            keep.push_back(c);
        }
        huds_ = std::move(keep);
        draft_objs_ = std::move(draft_new);
        dcard_objs_ = std::move(dcard_new);
        cam_objs_ = std::move(cam_new);
        if (cam_cls_ && !cam_.tried) resolve_camera(cam_cls_);
        resolve_draft();
    }

    // 战斗日志的反射布局。蓝图结构体的字段名带 _数字_GUID 后缀，按前缀匹配；结构体大小取 PropertiesSize（@+0x58）
    void resolve_history(Layout& L) {
        L.hist_tried = true;
        try {
            L.h_logic = find_property(L.hist_cls, "Logic").offset;
            L.h_log = find_property(L.hist_cls, "BattleLog_Instigator").offset;
            L.h_map = find_property(L.hist_cls, "InstigatorToAffectedCardsMap").offset;
            auto fields = [&](const char* sname, int32_t& size, std::vector<std::pair<const char*, int32_t*>> want) {
                uint64_t st = find_class(sname);
                if (!st) return false;
                size = i32(st + 0x58);
                for_each_property(st, [&](const std::string& nm, const PropInfo& p) {
                    for (auto& w : want)
                        if (nm.rfind(std::string(w.first) + "_", 0) == 0) *w.second = p.offset;
                    return false;
                });
                return true;
            };
            fields("F_BattleLog_Instigator_Entry", L.le_size,
                   {{"BattleLogInstigatorEntryIndex", &L.le_idx}, {"InstigatorID", &L.le_inst}, {"EntryType", &L.le_type},
                    {"OwnedByME", &L.le_owned}});
            fields("F_BattleLog_AffectedCard", L.ac_size, {{"cardID", &L.ac_card}, {"InstigatorID", &L.ac_inst}});
        } catch (const ReaderError&) {}
        const bool ok = L.h_logic >= 0 && L.h_log >= 0 && L.h_map >= 0 && L.le_size > 0 && L.le_idx >= 0 && L.le_type >= 0
                     && L.ac_size > 0 && L.ac_card >= 0 && L.ac_inst >= 0;
        L.notes.push_back(std::string("BP_History_C battle log: ") + (ok ? "ok" : "incomplete") +
                          " log=" + std::to_string(L.h_log) + " map=" + std::to_string(L.h_map) +
                          " entry=" + std::to_string(L.le_size) + " affected=" + std::to_string(L.ac_size));
        if (!ok) L.h_map = -1;
    }

    // 动作流的反射布局：Action2 / SubAction 是原生结构体，键值结构体从数组的内层属性取
    void resolve_actions(Layout& L) {
        L.om_tried = true;
        auto inner_struct = [&](uint64_t arr_field) -> uint64_t {
            auto in = probe_inner_fields(arr_field, 1);
            return in.empty() ? 0 : probe_struct_of(in[0]);
        };
        try {
            L.om_logic = find_property(L.om_cls, "Logic").offset;
            PropInfo all = find_property(L.om_cls, "AllMatchActions");
            L.om_all = all.offset;
            uint64_t act = all.field ? inner_struct(all.field) : 0;
            uint64_t kv = 0, sa = 0;
            if (act) {
                L.ma_size = i32(act + 0x58);
                for_each_property(act, [&](const std::string& nm, const PropInfo& p) {
                    if (nm == "action_id") L.ma_id = p.offset;
                    else if (nm == "action_type") L.ma_type = p.offset;
                    else if (nm == "player_id") L.ma_player = p.offset;
                    else if (nm == "action_data") { L.ma_data = p.offset; kv = inner_struct(p.field); }
                    else if (nm == "sub_actions") { L.ma_subs = p.offset; sa = inner_struct(p.field); }
                    return false;
                });
            }
            if (sa) {
                L.sa_size = i32(sa + 0x58);
                for_each_property(sa, [&](const std::string& nm, const PropInfo& p) {
                    if (nm == "Name") L.sa_name = p.offset;
                    else if (nm == "Values") { L.sa_values = p.offset; if (!kv) kv = inner_struct(p.field); }
                    return false;
                });
            }
            if (kv) {
                L.kv_size = i32(kv + 0x58);
                for_each_property(kv, [&](const std::string& nm, const PropInfo& p) {
                    if (nm == "Name") L.kv_name = p.offset;
                    else if (nm == "Value") L.kv_value = p.offset;
                    else if (nm == "Text") L.kv_text = p.offset;
                    return false;
                });
            }
        } catch (const ReaderError&) {}
        const bool ok = L.om_logic >= 0 && L.om_all >= 0 && L.ma_size > 0 && L.ma_type >= 0 && L.ma_player >= 0 && L.ma_data >= 0
                     && L.ma_subs >= 0 && L.kv_size > 0 && L.kv_name >= 0 && L.kv_value >= 0 && L.kv_text >= 0
                     && L.sa_size > 0 && L.sa_name >= 0 && L.sa_values >= 0;
        L.notes.push_back(std::string("BP_OnlineMatch_C actions: ") + (ok ? "ok" : "incomplete") +
                          " all=" + std::to_string(L.om_all) + " action=" + std::to_string(L.ma_size) +
                          " kv=" + std::to_string(L.kv_size) + " sub=" + std::to_string(L.sa_size));
        if (!ok) L.om_all = -1;
    }

    // 动作流：整个数组一次读入；新元素、或参数 / 子动作数组变了的元素（自己的操作先进数组，服务器结算后才补上子动作）重新解析
    struct ActCache { MatchAction a; uint64_t data_ptr = 0, subs_ptr = 0; int32_t data_n = -1, subs_n = -1; };
    std::vector<ActCache> act_cache_;
    void read_kvs(uint64_t ptr, int32_t n, std::vector<ActionKV>& out) {
        out.clear();
        const Layout& L = layout_;
        if (!ptr || n <= 0 || n > 64) return;
        std::vector<uint8_t> buf((size_t)n * L.kv_size);
        if (!read(ptr, buf.data(), buf.size())) return;
        for (int32_t k = 0; k < n; ++k) {
            const uint64_t e = ptr + (uint64_t)k * L.kv_size;
            ActionKV kv;
            kv.name = fstring_raw(e + L.kv_name);
            memcpy(&kv.value, &buf[(size_t)k * L.kv_size + L.kv_value], 4);
            kv.text = fstring_raw(e + L.kv_text);
            out.push_back(std::move(kv));
        }
    }
    void read_actions() {
        const Layout& L = layout_;
        if (!om_ || L.om_all < 0) return;
        try {
            uint64_t data = u64(om_ + L.om_all); int32_t n = i32(om_ + L.om_all + 8);
            if (!data || n <= 0 || n > 5000) return;
            if ((size_t)n < act_cache_.size()) act_cache_.clear();       // 数组变短：被重置
            std::vector<uint8_t> buf((size_t)n * L.ma_size);
            if (!read(data, buf.data(), buf.size())) return;
            act_cache_.resize((size_t)n);
            for (int32_t k = 0; k < n; ++k) {
                const uint8_t* e = buf.data() + (size_t)k * L.ma_size;
                uint64_t dp, sp; int32_t dn, sn;
                memcpy(&dp, e + L.ma_data, 8); memcpy(&dn, e + L.ma_data + 8, 4);
                memcpy(&sp, e + L.ma_subs, 8); memcpy(&sn, e + L.ma_subs + 8, 4);
                ActCache& c = act_cache_[(size_t)k];
                if (c.data_ptr == dp && c.data_n == dn && c.subs_ptr == sp && c.subs_n == sn) continue;
                MatchAction a;
                a.idx = k;
                if (L.ma_id >= 0) memcpy(&a.action_id, e + L.ma_id, 4);
                memcpy(&a.player, e + L.ma_player, 4);
                a.type = fstring_raw(data + (uint64_t)k * L.ma_size + L.ma_type);
                read_kvs(dp, dn, a.data);
                if (sp && sn > 0 && sn <= 512) {
                    std::vector<uint8_t> sb((size_t)sn * L.sa_size);
                    if (read(sp, sb.data(), sb.size()))
                        for (int32_t j = 0; j < sn; ++j) {
                            const uint64_t se = sp + (uint64_t)j * L.sa_size;
                            MatchSubAction sa;
                            sa.name = fstring_raw(se + L.sa_name);
                            uint64_t vp; int32_t vn;
                            memcpy(&vp, &sb[(size_t)j * L.sa_size + L.sa_values], 8);
                            memcpy(&vn, &sb[(size_t)j * L.sa_size + L.sa_values + 8], 4);
                            read_kvs(vp, vn, sa.values);
                            a.subs.push_back(std::move(sa));
                        }
                }
                c.a = std::move(a); c.data_ptr = dp; c.data_n = dn; c.subs_ptr = sp; c.subs_n = sn;
            }
        } catch (const ReaderError&) {}
    }

public:
    // 战斗日志条目：类型 + 受影响的牌 {cardID, InstigatorID}。按条目序号缓存；最近的几条每帧重读、全部每 20 帧重读
    // （选择 / 开发的结果可能晚几帧才写进条目）。turn = 第一次读到这条时的回合（接入时已有的为 -1）
    struct HistEntry { std::string type; std::vector<std::pair<int32_t, int32_t>> affected; int turn = -1;
                       int32_t inst = -1; int owner = -1;     // inst / owner：条目的发起者、OwnedByME（1 我方 0 对方）
                       std::map<int32_t, int64_t> listed; };  // 受影响的牌 → 第一次在本条里读到的帧（-1 = 接入时已有）
    const std::map<int32_t, HistEntry>& history_entries() const { return hist_cache_; }
private:
    void read_history() {
        const Layout& L = layout_;
        if (!hist_ || L.h_map < 0) return;
        const bool first = hist_cache_.empty();
        const bool full = first || frame_ % 20 == 0;
        // 条目类型（只读新条目）
        try {
            uint64_t data = u64(hist_ + L.h_log); int32_t n = i32(hist_ + L.h_log + 8);
            if (data && n > 0 && n <= 4000) {
                std::vector<uint8_t> buf((size_t)n * L.le_size);
                if (read(data, buf.data(), buf.size()))
                    for (int32_t k = 0; k < n; ++k) {
                        const uint8_t* e = buf.data() + (size_t)k * L.le_size;
                        int32_t idx; memcpy(&idx, e + L.le_idx, 4);
                        auto it = hist_cache_.find(idx);
                        if (it != hist_cache_.end() && !it->second.type.empty()) continue;
                        uint64_t sp; int32_t sn; memcpy(&sp, e + L.le_type, 8); memcpy(&sn, e + L.le_type + 8, 4);
                        std::string t;
                        if (sp && sn > 1 && sn <= 64) {
                            wchar_t w[64];
                            if (read(sp, w, (size_t)sn * 2)) for (int j = 0; j < sn - 1; ++j) t += w[j] < 128 ? (char)w[j] : '?';
                        }
                        const bool fresh = it == hist_cache_.end();
                        HistEntry& h = hist_cache_[idx];
                        h.type = t;
                        if (L.le_inst >= 0) memcpy(&h.inst, e + L.le_inst, 4);
                        if (L.le_owned >= 0) h.owner = e[L.le_owned] ? 1 : 0;
                        if (fresh) h.turn = first ? -1 : turn_;
                    }
            }
        } catch (const ReaderError&) {}
        // 受影响的牌：TMap<int32, struct{TArray<F_BattleLog_AffectedCard>}>，元素 32B：key@0 value@8 HashNextId / HashIndex
        try {
            uint8_t hdr[56];
            if (!read(hist_ + L.h_map, hdr, sizeof(hdr))) return;
            uint64_t data, secondary; int32_t num, max, max_bits;
            memcpy(&data, hdr, 8); memcpy(&num, hdr + 8, 4); memcpy(&max, hdr + 12, 4);
            memcpy(&secondary, hdr + 32, 8); memcpy(&max_bits, hdr + 44, 4);
            if (!data || num <= 0 || num > max || max > 8192 || max_bits < 0 || max_bits > 65536) return;
            std::vector<uint32_t> bits(std::max<size_t>(4, (size_t)(max_bits + 31) / 32 + 1), 0);
            if (max_bits <= 128) memcpy(bits.data(), hdr + 16, 16);
            else if (!secondary || !read(secondary, bits.data(), ((size_t)(max_bits + 31) / 32) * 4)) return;
            const int32_t lim = std::min(max, max_bits > 0 ? max_bits : max);
            std::vector<uint8_t> elems((size_t)lim * 32);
            if (!read(data, elems.data(), elems.size())) return;
            int32_t top = INT32_MIN;
            for (int32_t i = 0; i < lim; ++i)
                if ((bits[(size_t)i / 32] >> (i % 32)) & 1) { int32_t key; memcpy(&key, &elems[(size_t)i * 32], 4); top = std::max(top, key); }
            for (int32_t i = 0; i < lim; ++i) {
                if (!((bits[(size_t)i / 32] >> (i % 32)) & 1)) continue;
                const uint8_t* e = &elems[(size_t)i * 32];
                int32_t key, an; uint64_t ad;
                memcpy(&key, e, 4); memcpy(&ad, e + 8, 8); memcpy(&an, e + 16, 4);
                auto it = hist_cache_.find(key);
                const bool known = it != hist_cache_.end() && !it->second.affected.empty();
                if (known && !full && key < top - 6) continue;
                const bool fresh = it == hist_cache_.end();
                HistEntry& h = hist_cache_[key];
                if (fresh) h.turn = first ? -1 : turn_;
                if (!ad || an <= 0 || an > 256) continue;
                std::vector<uint8_t> ab((size_t)an * L.ac_size);
                if (!read(ad, ab.data(), ab.size())) continue;
                h.affected.clear();
                for (int32_t k = 0; k < an; ++k) {
                    int32_t cid, inst;
                    memcpy(&cid, &ab[(size_t)k * L.ac_size + L.ac_card], 4);
                    memcpy(&inst, &ab[(size_t)k * L.ac_size + L.ac_inst], 4);
                    h.affected.push_back({cid, inst});
                    h.listed.emplace(cid, first ? -1 : frame_);
                }
            }
        } catch (const ReaderError&) {}
    }

public:
    // 局内生成的牌（id ≥ 1000）→ 生成它的牌：最早一条把它列为受影响、发起者不是它自己的日志条目。
    // 伤害 / 攻击 / 移动 / 攻防增益之类的条目不是“生成”；条目第一次读到的回合须是这张牌的生成回合（或下一回合，
    // 回合交界那一帧），避免生成没有记进日志时，被之后的抽牌 / 效果条目误认作来源。只给 id，不含卡名
    // 规则一（时机，优先）：这张牌第一次出现在卡牌表的帧（first_seen）与它第一次被某条目列出的帧相差不超过 SPAWN_WINDOW，
    // 取最早的这样一条，不看类型——同一张牌的几个动作会并成一条，类型只是其中一个（实测解放把 3 张“抵抗”洗入敌方卡组，
    // 记在它的 gaindefense 条目里）。规则二（接入时已有、没有时机可比）：按类型排除只作用于已有牌的条目 + 回合限制。
    // side_of：卡牌 id → 归属方（ESideEnum）。规则二里 multipletargets（转换 / 一次生成多张 / 压制 / 回收共用）只在发起者与
    // 这张牌同属一方时算生成
    static constexpr int64_t SPAWN_WINDOW = 8;    // 帧（250ms）：约 2 秒
    static std::map<int32_t, int32_t> history_sources(const std::map<int32_t, HistEntry>& cache,
                                                      const std::map<int32_t, int>& side_of = {},
                                                      const std::map<int32_t, int64_t>& first_seen = {}) {
        // 会生成牌的类型：drawcard（加入手牌的衍生）、choosecard（开发）、customability（巨人计算机洗入）、
        // abilitybuff（HMS 光辉号加入剑鱼）、spawn。下面这些只作用于已存在的牌（类型对照见 MAINTENANCE.md“战斗日志”）
        static const char* NOT_CREATE[] = {"damage", "attack", "move", "gainattack", "gaindefense", "loseattack",
                                           "setdefense", "abilitydebuff", "destroy", "multipledestroy", "multipledamage",
                                           "operation", "removeunit", "target", "makeVeteran", "gotcha",
                                           "ChangeUnitOwnership", "playfromhand", "playfromhand-location",
                                           "playfromhand-force", "orderplay", "showcardback", "AddToBattleLog",
                                           "destruction", "Destruction"};
        auto side = [&](int32_t id) { auto it = side_of.find(id); return it != side_of.end() ? it->second : -1; };
        auto seen_at = [&](int32_t id) { auto it = first_seen.find(id); return it != first_seen.end() ? it->second : (int64_t)-1; };
        std::map<int32_t, int32_t> out;
        std::set<int32_t> timed;                       // 有时机可比的牌：只用规则一
        for (const auto& [idx, h] : cache)
            for (const auto& [cid, inst] : h.affected) {
                if (cid < 1000 || inst <= 0 || inst == cid) continue;
                const int64_t fs = seen_at(cid);
                auto ls = h.listed.find(cid);
                if (fs < 0 || ls == h.listed.end() || ls->second < 0) continue;
                timed.insert(cid);
                if (!out.count(cid) && std::llabs(ls->second - fs) <= SPAWN_WINDOW) out[cid] = inst;
            }
        for (const auto& [idx, h] : cache) {
            if (h.type.empty()) continue;
            bool skip = false;
            for (const char* t : NOT_CREATE) if (h.type == t) skip = true;
            if (skip) continue;
            const bool multi = h.type == "multipletargets";
            for (const auto& [cid, inst] : h.affected) {
                if (cid < 1000 || inst <= 0 || inst == cid || out.count(cid) || timed.count(cid)) continue;
                if (multi && (side(cid) <= 0 || side(cid) != side(inst))) continue;
                const int gen_turn = cid / 1000;
                if (h.turn >= 0 && h.turn != gen_turn && h.turn != gen_turn + 1) continue;
                out[cid] = inst;
            }
        }
        return out;
    }
private:

    // 读 TMap<int32, UObject*>（TSparseArray + TBitArray<inline 4>）→ 卡牌列表
    // 布局：Data{ptr,Num,Max}@0  AllocationFlags{inline[4]@16, secondary@32, NumBits@40, MaxBits@44}
    //       FirstFreeIndex@48 NumFreeIndices@52；元素 24B：key@0 value@8 HashNextId@16 HashIndex@20
    bool read_card_map(uint64_t gs, std::vector<Card>& out, std::string& why) {
        uint64_t m = gs + (uint64_t)layout_.gs_map;
        uint8_t hdr[56];
        if (!read(m, hdr, sizeof(hdr))) { why = "Read failed"; return false; }
        uint64_t data, secondary;
        int32_t num, max, num_bits, max_bits, num_free;
        memcpy(&data, hdr, 8); memcpy(&num, hdr + 8, 4); memcpy(&max, hdr + 12, 4);
        memcpy(&secondary, hdr + 32, 8); memcpy(&num_bits, hdr + 40, 4); memcpy(&max_bits, hdr + 44, 4);
        memcpy(&num_free, hdr + 52, 4);
        if (num == 0) return true;
        if (num < 0 || num > max || max > 4096 || !data || num_free < 0 || num_free > num) {
            why = "Invalid sparse map allocation metadata"; return false;
        }
        if (num_bits < num || max_bits < num_bits) { why = "Map population differs from allocation metadata"; return false; }
        std::vector<uint32_t> bits((size_t)(max_bits + 31) / 32 + 1, 0);
        if (max_bits <= 128) memcpy(bits.data(), hdr + 16, 16);
        else if (!secondary || !read(secondary, bits.data(), ((size_t)(max_bits + 31) / 32) * 4)) {
            why = "Sparse map exceeds inline allocation flags"; return false;
        }
        std::vector<uint8_t> elems((size_t)num * 24);
        if (!read(data, elems.data(), elems.size())) { why = "Read failed"; return false; }
        int live = 0, skipped = 0;
        for (int32_t i = 0; i < num; ++i) {
            if (!((bits[(size_t)i / 32] >> (i % 32)) & 1)) continue;   // 空闲槽
            ++live;
            int32_t key; uint64_t obj;
            memcpy(&key, &elems[(size_t)i * 24], 4);
            memcpy(&obj, &elems[(size_t)i * 24 + 8], 8);
            Card c;
            // 对局中卡对象随游戏突变（出牌/死亡/GC），单卡瞬时失效只跳过不奔整帧；
            // 原版同样语义：双读一致才采用，瞬时损坏触发重读。
            if (!read_card(obj, c)) { ++skipped; continue; }
            if (c.card_id != key) { ++skipped; continue; }             // 键值瞬时不一致
            if (c.side < 0 || c.side > 2 || c.location < 0 || c.location > 9) { ++skipped; continue; }
            out.push_back(std::move(c));
        }
        if (live != num - num_free) { why = "Map population differs from allocation metadata"; return false; }
        if (skipped && out.empty() && num > 0) {
            why = "Card object became invalid";   // 全部跳过才报错（瞬时风暴）
            return false;
        }
        return true;
    }

    void resolve_buffs(Layout& L) {
        if (!L.card_cls) return;
        try {
            PropInfo p = find_property(L.card_cls, "buffsFromCards");
            if (p.offset < 0 || p.type != "MapProperty") {
                L.notes.push_back("BaseCardObject.buffsFromCards not found");
                return;
            }
            auto map_geom = [&](uint64_t mf, int32_t& voff, int32_t& stride, uint64_t& kf, uint64_t& vf) {
                kf = safe_u64(mf + 0x70); vf = safe_u64(mf + 0x78);
                if (!kf || !vf) return false;
                std::string kt = sim_field_type(kf), vt = sim_field_type(vf);
                if (kt.size() < 8 || kt.compare(kt.size() - 8, 8, "Property") != 0 ||
                    vt.size() < 8 || vt.compare(vt.size() - 8, 8, "Property") != 0) return false;
                int32_t ks = i32(kf + 0x34), vs = i32(vf + 0x34);
                if (ks <= 0 || vs <= 0) return false;
                int32_t valign = vs >= 8 ? 8 : vs >= 4 ? 4 : 1;
                voff = (ks + valign - 1) / valign * valign;
                stride = (voff + vs + 7) / 8 * 8 + 8;
                return true;
            };
            uint64_t kf = 0, vf = 0;
            if (!map_geom(p.field, L.cb_voff, L.cb_stride, kf, vf) || sim_field_type(vf) != "StructProperty") return;
            uint64_t st = probe_struct_of(vf);
            if (!st) return;
            PropInfo bm;
            for_each_property(st, [&](const std::string& nm, const PropInfo& q) {
                if (short_name(nm) == "BuffMap") { bm = q; return true; }
                return false;
            });
            if (bm.offset < 0 || bm.type != "MapProperty") return;
            L.cb_map_off = bm.offset;
            uint64_t bkf = 0, bvf = 0;
            if (!map_geom(bm.field, L.bm_voff, L.bm_stride, bkf, bvf)) return;
            if (sim_field_type(bkf) != "StrProperty" || sim_field_type(bvf) != "IntProperty") return;
            if (L.cb_voff + L.cb_map_off + 56 > L.cb_stride || L.bm_voff + 4 > L.bm_stride) return;
            L.c_buffs = p.offset;
            L.notes.push_back("BaseCardObject.buffsFromCards = " + std::to_string(L.c_buffs) +
                              " stride=" + std::to_string(L.cb_stride) + " inner@" + std::to_string(L.cb_voff + L.cb_map_off));
        } catch (const ReaderError&) {}
    }

    int32_t read_eff_cost(const uint8_t* hdr, int32_t base_cost) {
        const Layout& L = layout_;
        uint64_t data, secondary;
        int32_t num, max, num_bits, max_bits, num_free;
        memcpy(&data, hdr, 8); memcpy(&num, hdr + 8, 4); memcpy(&max, hdr + 12, 4);
        memcpy(&secondary, hdr + 32, 8); memcpy(&num_bits, hdr + 40, 4); memcpy(&max_bits, hdr + 44, 4);
        memcpy(&num_free, hdr + 52, 4);
        const int32_t clamp99 = std::max(0, std::min(99, base_cost));
        if (num == 0 || num == num_free) return clamp99;
        if (!data || num < 0 || num > max || max > 64 || num_free < 0 || num_free > num ||
            num_bits < num || max_bits < num_bits || max_bits > 256)
            return -1;
        uint32_t bits[8] = {};
        if (max_bits <= 128) memcpy(bits, hdr + 16, 16);
        else if (!secondary || !read(secondary, bits, ((size_t)(max_bits + 31) / 32) * 4)) return -1;
        std::vector<uint8_t> elems((size_t)num * L.cb_stride);
        if (!read(data, elems.data(), elems.size())) return -1;
        bool has_set = false;
        int32_t set_val = 0, temp_sum = 0;
        std::vector<int32_t> perms;
        for (int32_t i = 0; i < num; ++i) {
            if (!((bits[(size_t)i / 32] >> (i % 32)) & 1)) continue;
            const uint8_t* mh = &elems[(size_t)i * L.cb_stride + L.cb_voff + L.cb_map_off];
            uint64_t bd, bsec;
            int32_t bnum, bmax, bnbits, bmbits, bfree;
            memcpy(&bd, mh, 8); memcpy(&bnum, mh + 8, 4); memcpy(&bmax, mh + 12, 4);
            memcpy(&bsec, mh + 32, 8); memcpy(&bnbits, mh + 40, 4); memcpy(&bmbits, mh + 44, 4);
            memcpy(&bfree, mh + 52, 4);
            if (bnum == 0 || bnum == bfree) continue;
            if (!bd || bnum < 0 || bnum > bmax || bmax > 64 || bfree < 0 || bfree > bnum ||
                bnbits < bnum || bmbits < bnbits || bmbits > 256)
                return -1;
            uint32_t bbits[8] = {};
            if (bmbits <= 128) memcpy(bbits, mh + 16, 16);
            else if (!bsec || !read(bsec, bbits, ((size_t)(bmbits + 31) / 32) * 4)) return -1;
            std::vector<uint8_t> bel((size_t)bnum * L.bm_stride);
            if (!read(bd, bel.data(), bel.size())) return -1;
            for (int32_t k = 0; k < bnum; ++k) {
                if (!((bbits[(size_t)k / 32] >> (k % 32)) & 1)) continue;
                const uint8_t* be = &bel[(size_t)k * L.bm_stride];
                uint64_t sp; int32_t sn, val;
                memcpy(&sp, be, 8); memcpy(&sn, be + 8, 4);
                memcpy(&val, be + L.bm_voff, 4);
                if (!sp || sn <= 1 || sn > 32) continue;
                wchar_t w[32];
                if (!read(sp, w, (size_t)sn * 2)) return -1;
                char key[32];
                int kl = 0;
                for (int j = 0; j < sn - 1 && w[j]; ++j) key[kl++] = w[j] < 128 ? (char)w[j] : '?';
                key[kl] = '\0';
                if (strcmp(key, "kredit_SetValue") == 0) { has_set = true; set_val = val; }
                else if (strcmp(key, "kredit_permBuff") == 0) perms.push_back(val);
                else if (strcmp(key, "kredit_tempBuffGive") == 0) temp_sum += val;
            }
        }
        int32_t cur = has_set ? std::max(0, std::min(99, set_val)) : clamp99;
        for (int32_t p : perms) cur = std::max(0, std::min(99, cur + p));
        return std::max(0, std::min(99, cur + temp_sum));
    }

    bool read_card(uint64_t ptr, Card& c) {
        if (!ptr) return false;
        const Layout& L = layout_;
        uint8_t buf[0x400];
        const bool json_in_buf = L.c_json >= 0 && L.c_json + 8 <= (int32_t)sizeof(buf);
        const bool buffs_in_buf = L.c_buffs >= 0 && L.c_buffs + 56 <= (int32_t)sizeof(buf);
        int32_t hi = std::max({(int32_t)0x28, L.c_name + 8, L.c_id + 4, L.c_side + 1, L.c_loc + 1, L.c_locnum + 4, L.c_seen + 1,
                               L.c_revealed + 1, L.c_covert + 1, L.c_spawner >= 0 ? L.c_spawner + 8 : 0,
                               L.c_spawn_chosen >= 0 ? L.c_spawn_chosen + 16 : 0,
                               L.c_max_atk + 4, L.c_max_def + 4, L.c_atk_count + 4, L.c_target >= 0 ? L.c_target + 8 : 0,
                               L.c_cost + 4, L.c_cost_buff + 4, json_in_buf ? L.c_json + 8 : 0,
                               buffs_in_buf ? L.c_buffs + 56 : 0});
        if (hi > (int32_t)sizeof(buf) || !read(ptr, buf, (size_t)hi)) return false;
        uint32_t uflags; uint64_t ucls;
        memcpy(&uflags, buf + 0x08, 4); memcpy(&ucls, buf + 0x10, 8);
        if ((uflags & 0x18000) != 0 || !ucls || !is_subclass(ucls, L.card_cls, "BaseCardObject")) return false;
        c.ptr = ptr;
        memcpy(&c.card_id, buf + L.c_id, 4);
        uint32_t nidx, nnum;
        memcpy(&nidx, buf + L.c_name, 4); memcpy(&nnum, buf + L.c_name + 4, 4);
        try { c.name = fname(nidx, nnum); } catch (...) { c.name.clear(); }
        c.side = buf[L.c_side];
        c.location = buf[L.c_loc];
        memcpy(&c.slot, buf + L.c_locnum, 4);
        c.seen = (buf[L.c_seen] & L.c_seen_mask) != 0;
        c.revealed = L.c_revealed >= 0 && (buf[L.c_revealed] & L.c_revealed_mask) != 0;
        c.covert = L.c_covert >= 0 ? (int8_t)((buf[L.c_covert] & L.c_covert_mask) != 0) : (int8_t)-1;
        c.spawner = -1;
        if (L.c_spawner_kind == 1) {
            int32_t v; memcpy(&v, buf + L.c_spawner, 4);
            if (v > 0 && v != c.card_id) c.spawner = v;            // 0 / 自身 = 无生成者
        } else if (L.c_spawner_kind == 2) {
            uint64_t p; memcpy(&p, buf + L.c_spawner, 8);
            int32_t v = 0;
            if (p && p != ptr && read(p + L.c_id, &v, 4) && v > 0 && v != c.card_id) c.spawner = v;
        }
        auto i32_at = [&](int32_t off) { int32_t v = -1; if (off >= 0) memcpy(&v, buf + off, 4); return v; };
        c.max_attack = i32_at(L.c_max_atk);
        c.max_defense = i32_at(L.c_max_def);
        c.attack_count = i32_at(L.c_atk_count);
        c.cost = i32_at(L.c_cost);
        c.cost_buff = i32_at(L.c_cost_buff);
        c.eff_cost = -1;
        // 只为我方或对方已揭示明牌计算手牌/牌库实际花费；未揭示的对方牌不读取 buffsFromCards
        if (buffs_in_buf && c.cost >= 0 && ((c.location >= 1 && c.location <= 4) || c.location == 9) &&
            (local_side_ == 1 || local_side_ == 2) && (c.side == local_side_ || c.revealed || c.seen))
            c.eff_cost = read_eff_cost(buf + L.c_buffs, c.cost);
        c.op_count = -1;
        if (L.c_json >= 0 && c.location >= 5 && c.location <= 7) {
            uint64_t jptr = 0;
            if (json_in_buf) memcpy(&jptr, buf + L.c_json, 8);
            else jptr = safe_u64(ptr + L.c_json);
            double v;
            if (jptr && json_number(jptr, "operationCount", v) && v >= 0 && v < 1000) c.op_count = (int32_t)v;
        }
        c.target = -1;
        if (L.c_target >= 0) {
            uint64_t tp; memcpy(&tp, buf + L.c_target, 8);
            int32_t v = 0;
            if (tp && tp != ptr && read(tp + L.c_id, &v, 4) && v > 0) c.target = v;
        }
        c.spawn_sig = 0;
        if (L.c_spawn_chosen >= 0) {
            // FString: TCHAR* Data @+0, int32 Num @+8（含结尾 0）。只算 FNV-1a 哈希，不保留文字
            uint64_t data; int32_t num;
            memcpy(&data, buf + L.c_spawn_chosen, 8); memcpy(&num, buf + L.c_spawn_chosen + 8, 4);
            if (data && num > 1 && num <= 256) {
                wchar_t tmp[256];
                if (read(data, tmp, (size_t)num * 2)) {
                    uint32_t h = 2166136261u;
                    for (int k = 0; k < num - 1 && tmp[k]; ++k) { h ^= (uint32_t)tmp[k]; h *= 16777619u; }
                    c.spawn_sig = h ? h : 1;
                }
            }
        }
        return true;
    }

    static bool same_cards(const std::vector<Card>& a, const std::vector<Card>& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (a[i].ptr != b[i].ptr || a[i].card_id != b[i].card_id || a[i].side != b[i].side ||
                a[i].location != b[i].location || a[i].slot != b[i].slot || a[i].seen != b[i].seen ||
                a[i].revealed != b[i].revealed || a[i].covert != b[i].covert || a[i].spawner != b[i].spawner || a[i].spawn_sig != b[i].spawn_sig ||
                a[i].max_attack != b[i].max_attack || a[i].max_defense != b[i].max_defense ||
                a[i].attack_count != b[i].attack_count || a[i].cost != b[i].cost || a[i].eff_cost != b[i].eff_cost)
                return false;
        return true;
    }

    void read_match() {
        std::vector<Card> previous = std::move(cards_);   // 失败时保留上帧，不闪空
        cards_.clear();
        gs_ = 0; turn_ = -1; finished_ = false; deck_left_ = deck_right_ = -1; local_side_ = 0;
        stable_ = true; read_error_.clear();
        if (logic_) {
            try { local_side_ = (int)u8(logic_ + layout_.lg_side); } catch (...) { local_side_ = 0; }
            gs_ = gs_of_logic(logic_);
        }
        if (!gs_ && gs_scan_fallback_ && is_instance_of(gs_scan_fallback_, layout_.gs_cls, "BP_GameState_Battle_C"))
            gs_ = gs_scan_fallback_;
        if (!gs_) return;     // 不在对局
        try {
            turn_ = i32(gs_ + layout_.gs_turn);
            finished_ = (u8(gs_ + layout_.gs_finished) & layout_.gs_finished_mask) != 0;
            if (layout_.gs_deck_l >= 0) deck_left_ = i32(gs_ + layout_.gs_deck_l + 8);
            if (layout_.gs_deck_r >= 0) deck_right_ = i32(gs_ + layout_.gs_deck_r + 8);
        } catch (const ReaderError&) {}
        // AllCardsInBattle 还没反射到（启动时对局类未加载；take_snapshot 会定期重新解析布局）：保留上一帧、不追加。
        // 以前这里遍历全部 BaseCardObject 并追加到上一帧上，每帧每张牌多一份，且会带进菜单残留实例
        if (layout_.gs_map < 0) {
            cards_ = std::move(previous);
            stable_ = false; read_error_ = "AllCardsInBattle unresolved";
            return;
        }
        std::vector<Card> a, b;
        for (int attempt = 0; attempt < 3; ++attempt) {
            a.clear(); b.clear();
            std::string why;
            if (!read_card_map(gs_, a, why) || !read_card_map(gs_, b, why)) { read_error_ = why; continue; }
            if (same_cards(a, b)) { cards_ = std::move(b); read_error_.clear(); return; }
            read_error_ = "Card changed during read";
        }
        stable_ = false;   // 三次都不稳定：优先最后一次读数，其次上一帧（永不闪空）
        if (!b.empty()) cards_ = std::move(b);
        else if (!a.empty()) cards_ = std::move(a);
        else cards_ = std::move(previous);
    }

    uint64_t gs_ = 0, logic_ = 0, card_cls_ = 0, gs_scan_fallback_ = 0;
    uint64_t mode_key_ = 0; std::string mode_raw_;   // 对局模式原值（按局缓存，read_mode_raw）
    int mode_try_ = 0;                               // 上次读对局模式的帧号
    uint64_t mc_ = 0, ds_ = 0, md_ = 0, ks_ = 0;     // 对局控制器 / 竞技场开始界面 / BP_MatchData_C / BP_KardsSession_C（find_match_ctrl）
    PropInfo md_unr_, ks_ko_, ko_status_, ko_tid_, ks_all_, ks_cur_, kt_id_, kt_name_; int32_t kt_size_ = 0;
    std::string mi_ko_, mi_ko_name_; int mi_unr_ = -1, mi_ko_tid_ = -1;
    uint64_t uds_ = 0, uds_cls_ = 0; int32_t uds_hdr_ = -1; int uds_scan_ = -1000;   // 出战选卡组界面的当前套牌（find_user_deck）
    PropInfo dh_id_, dh_name_, dh_main_, dh_ally_, dh_code_, dh_last_; int udk_scan_ = -1000;
    long long mi_deck_id_ = -1; std::string mi_deck_name_, mi_deck_main_, mi_deck_ally_;
    uint64_t so_key_ = 0; std::shared_ptr<const std::string> so_; std::string so_hash_;   // 静态卡库顺序（按 GameState 缓存）
    int32_t so_off_ = -1; int so_try_ = -1000;
    long long srv_mid_ = -1; std::shared_ptr<const std::string> srv_sess_, srv_cfg_;   // 服务器环境数据（按 match_id 缓存）
    int32_t ai_off_ = -1, pvp_off_ = -1; bool lobby_tried_ = false;   // 大厅类型两个字节的偏移（native_cmp_offset）
    PropInfo md_tid_; int mi_ai_ = -1, mi_pvp_ = -1, mi_tid_ = -1;
    bool mc_found_ = false; int mc_scan_ = -1000;
    PropInfo mc_draft_, mc_match_, mt_type_, mt_id_, md_w_, md_l_, ds_w_, ds_l_;
    PropInfo mc_end_; std::vector<std::pair<std::string, PropInfo>> end_fields_; RankEnd mi_rank_;   // EndDetails 的字段（短名 → 偏移）
    // 排行榜（read_leaderboards）：类 → 候选属性；元素结构体 → 行布局；找到的对象 + 属性
    std::unordered_map<uint64_t, std::vector<LbProp>> lb_cls_;
    std::unordered_map<uint64_t, LbRowLayout> lb_rows_;
    std::vector<std::pair<uint64_t, LbProp>> lb_found_;
    std::vector<LeaderBoard> lb_cache_;
    int lb_scan_ = -1000, lb_read_ = -1000; bool lb_scanned_ = false;
    std::string mi_type_; long long mi_id_ = -1; int mi_w_ = -1, mi_l_ = -1, mi_frame_ = -1000;   // read_match_info 的结果
    uint64_t hist_ = 0;                          // 当前局的 BP_History_C（战斗日志）
    uint64_t om_ = 0;                            // 当前局的 BP_OnlineMatch_C（动作流）
    std::map<int32_t, HistEntry> hist_cache_;    // 条目序号 → 类型 / 受影响的牌
    std::map<int32_t, int64_t> card_first_;      // 卡牌 id → 第一次出现在卡牌表的帧（-1 = 开始读日志时已存在）
    // 竞技场选牌界面（随 find_logic 的扫描一起找；不在对局时 find_logic 每帧都扫）
    uint64_t draft_cls_ = 0, dcard_cls_ = 0;   // BP_DraftDeckCreation_C / BP_DraftingCard_C
    uint64_t rng_cls_ = 0, rng_obj_ = 0; int32_t rng_off_ = -1; ULONGLONG rng_scan_ms_ = 0;   // read_card_rng
    std::vector<uint64_t> draft_objs_, dcard_objs_;
    struct DraftLayout {
        bool main = false, card = false;       // 两个类的字段已解析
        PropInfo cur, picked, total, can;      // CurrentCards / PickedCards / TotalCardCount / CanPick
        PropInfo c_name, c_index, c_picked;    // BP_DraftingCard_C.cardName / CardIndex / bHasBeenPicked
        PropInfo card_size, viewport;          // BP_DraftDeckCreation_C.CardSize（世界尺寸）/ viewportSize（像素）
        PropInfo c_goal, c_scale;              // BP_DraftingCard_C.GoalLocation / GoalScale：卡牌就位后的世界位置与缩放
    };
    DraftLayout dl_;
    std::unordered_map<uint64_t, int32_t> count_off_;   // 类 → CardCount 偏移（-1 = 没有）
    // 相机管理器（类名含 CameraManager 的实例，随 find_logic 的扫描找）与 POV 字段偏移
    struct CamLayout { bool tried = false; int32_t pov = -1, loc = -1, rot = -1, fov = -1, aspect = -1, loc_size = 0, rot_size = 0; };
    CamLayout cam_;
    Pov pov_;
    uint64_t cam_cls_ = 0;
    std::vector<uint64_t> cam_objs_;
    uint64_t hud_cls_ = 0;                     // 对局界面（费用显示），随 find_logic 的扫描一起找
    struct HudCand { uint64_t ptr = 0; int my = -2, enemy = -2; int changed = -1; bool alive = true; };
    std::vector<HudCand> huds_;
    struct DQ { int32_t size = -1, amount = -1, pos = -1, newv = -1, attacker = -1, type = -1, time = -1, shock = -1;
                uint8_t pos_mask = 0xFF, shock_mask = 0xFF; };
    uint64_t bc_cls_ = 0;                      // BP_BoardCard_C（场上卡牌显示对象）
    int32_t bc_id_off_ = -1, bc_q_off_ = -1;
    DQ dq_;
    std::vector<uint64_t> board_cards_;
    std::set<int32_t> bc_ids_;
    int last_bc_scan_ = -1000, last_bc_resolve_ = -1000;
    int32_t hud_my_off_ = -1, hud_enemy_off_ = -1;
    int frame_ = 0, last_logic_scan_ = -1000;
    int last_layout_try_ = -1000;              // 上次（因布局不完整）重新解析布局的帧
    bool stable_ = true;
    std::string read_error_;
    std::unordered_map<uint64_t, std::string> cls_name_cache_;
    std::unordered_map<uint64_t, uint64_t> super_cache_;
public:
    const std::string& last_read_error() const { return read_error_; }
    // 调试探针：直接读地址 / 把地址当 FName(index,number) 解码
    uint64_t debug_u64(uint64_t a) { return u64(a); }
    // 探针：打印 AllCardsInBattle 前若干条目的原始内容与对象身份
    void debug_probe_map() {
        uint64_t gs = gs_;
        std::cout << "gs=" << (void*)gs << " map_off=" << layout_.gs_map << std::endl;
        if (!gs || layout_.gs_map < 0) return;
        uint64_t m = gs + (uint64_t)layout_.gs_map;
        uint8_t hdr[56];
        if (!read(m, hdr, sizeof(hdr))) { std::cout << "map header unreadable" << std::endl; return; }
        uint64_t data; int32_t num, num_free; uint64_t secondary; int32_t num_bits, max_bits;
        memcpy(&data, hdr, 8); memcpy(&num, hdr + 8, 4);
        memcpy(&secondary, hdr + 32, 8); memcpy(&num_bits, hdr + 40, 4); memcpy(&max_bits, hdr + 44, 4);
        memcpy(&num_free, hdr + 52, 4);
        std::cout << "data=" << (void*)data << " num=" << num << " num_free=" << num_free
                  << " num_bits=" << num_bits << " max_bits=" << max_bits << std::endl;
        std::vector<uint32_t> bits((size_t)(max_bits + 31) / 32 + 1, 0);
        if (max_bits <= 128) memcpy(bits.data(), hdr + 16, 16);
        else if (!secondary || !read(secondary, bits.data(), ((size_t)(max_bits + 31) / 32) * 4)) {
            std::cout << "flags unreadable" << std::endl; return;
        }
        std::vector<uint8_t> elems((size_t)(num > 0 ? num : 1) * 24);
        if (num > 0 && !read(data, elems.data(), (size_t)num * 24)) { std::cout << "elements unreadable" << std::endl; return; }
        int shown = 0;
        for (int32_t i = 0; i < num && shown < 8; ++i) {
            if (!((bits[(size_t)i / 32] >> (i % 32)) & 1)) continue;
            ++shown;
            int32_t k0, k4; uint64_t v8, v0;
            memcpy(&k0, &elems[(size_t)i * 24], 4);
            memcpy(&k4, &elems[(size_t)i * 24 + 4], 4);
            memcpy(&v8, &elems[(size_t)i * 24 + 8], 8);
            memcpy(&v0, &elems[(size_t)i * 24], 8);
            std::cout << "slot" << i << " key=" << k0 << " key+4=" << k4
                      << " val@8=" << (void*)v8 << " qword@0=" << (void*)v0 << std::endl;
            // 尝试把 val@8 当 UObject 看
            UObjectHead u;
            if (v8 && uobject(v8, u)) {
                std::string cname = class_name_cached(u.cls);
                std::string oname;
                try { oname = fname(u.name_idx, u.name_num); } catch (...) {}
                std::cout << "    as-object: class=" << cname << " name=" << oname
                          << " flags=" << std::hex << u.flags << std::dec << std::endl;
            } else {
                std::cout << "    val@8 not a valid UObject head" << std::endl;
            }
        }
        if (!shown) std::cout << "(no live slots shown)" << std::endl;
    }
    int32_t  debug_i32(uint64_t a) { return i32(a); }
    std::string debug_fname_ptr(uint64_t a) {
        try { return fname(u32(a), u32(a + 4)); } catch (...) { return "?"; }
    }
};

} // namespace kards
