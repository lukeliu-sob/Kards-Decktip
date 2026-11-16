// ============================================================================
// main.cpp — KARDS 记牌器（C++ / Win32 / GDI+）
//
// 读取层之外的全部：卡牌数据查询、信息隔离（make_tracker_view）、跨帧记牌（MatchTracker）、
// 对局记录（MatchRecorder）、250ms 轮询线程、主窗口（实时记牌 / 悬浮窗设置 / 竞技场 / 对局记录四页）、
// 游戏内悬浮窗、自检与诊断命令行。只显示游戏界面可见、或本局公开过而记得住的信息。
// 读取层见 reader.hpp；代码地图见 docs/ARCHITECTURE.md。卡图在 assets/cards/（按 exe 位置查找）。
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

// 其余代码按分节放在 src/ 下，按下面的顺序 include（仍是单翻译单元：后面的文件可以用前面的定义，反之不行）。
// 文件与分节的对照见 docs/ARCHITECTURE.md 第 1 / 4 节。
#include "src/util.hpp"
#include "src/tracker_view.hpp"
#include "src/match_tracker.hpp"
#include "src/snapshot_io.hpp"
#include "src/recorder.hpp"
#include "src/demo.hpp"
#include "src/arena.hpp"
#include "src/poll.hpp"
#include "src/ui_base.hpp"
#include "src/main_view.hpp"
#include "src/counters.hpp"
#include "src/overlay.hpp"
#include "src/page_overlay.hpp"
#include "src/page_arena.hpp"
#include "src/page_history.hpp"
#include "src/wndproc.hpp"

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
