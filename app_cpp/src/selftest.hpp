// app_cpp/src/selftest.hpp — --filter-selftest：信息隔离与记牌逻辑的自检（ctest filter_selftest）
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- filter selftest
// 合成快照逐帧推进，用 check(bool, "描述") 累计失败数；用例按 “// ---- 主题 ----” 分段，新用例放进主题相近的段。
// 有失败时返回 1。
static int run_filter_selftest() {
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

    // ---- 隐蔽（B-061）：对方场上隐蔽中的单位背面朝上——卡名 / 身材不进视图与对局记录，隐蔽窗只给位置与回合数；揭示后可见 ----
    {
        MatchTracker ct;
        DeckWatch cw;
        MatchRecorder cr; std::vector<std::string> lines; cr.capture = &lines;
        Snapshot c1; c1.local_side = 0; c1.match_key = 0xC0; c1.turn = 2; c1.starting_side = 1;   // 我方先手：对方走偶数回合
        c1.covert_supported = true;
        for (int i = 0; i < 12; ++i) c1.deck_ids_right.push_back({400 + i, "", i, false});
        c1.zones[1][LOC_HQ] = {{99, "card_location_berlin", 0, true}, {420, "card_unit_panzer_ii_a", 1, true}};
        c1.zones[1][LOC_HAND] = {{421, "card_unit_92nd_naval_brigade", 0, false}};
        auto stepc = [&](Snapshot& f) {
            cw.observe(f);
            TrackerView cv = make_tracker_view(f, TOP_FRONT, &cw);
            ct.update(cv); cr.update(cv, ct);
            return cv;
        };
        stepc(c1);
        Snapshot c2 = c1;                             // 对方第 2 回合部署隐蔽单位（支援阵线第 2 个）
        c2.zones[1][LOC_HAND].clear();
        ZoneCard cv421{421, "card_unit_92nd_naval_brigade", 2, true};
        cv421.covert = 1; cv421.max_attack = 5; cv421.max_defense = 4;
        c2.zones[1][LOC_HQ].push_back(cv421);
        TrackerView v2 = stepc(c2);
        bool masked = false, leak = false;
        for (const auto& c : v2.s.zones[1][LOC_HQ])
            if (c.id == 421) masked = c.name.empty() && c.max_attack < 0 && c.max_defense < 0 && c.covert == 1;
        leak |= v2.visible_names.count(421) > 0;
        for (const auto& p : ct.opp_copies) leak |= p.id == 421 && !p.name.empty();
        check(masked && !leak, "covert: opp unrevealed covert unit -> name / stats masked, not in visible names");
        for (int i = 0; i < 3; ++i) stepc(c2);
        Snapshot c3 = c2; c3.turn = 4;                // 对方第 2 回合已结束：我方第 3 回合、对方第 4 回合中
        for (int i = 0; i < 3; ++i) stepc(c3);
        TrackerView v3 = make_tracker_view(c3, TOP_FRONT, &cw);
        CovertInfo ci = covert_info(v3, ct);
        check(ci.relevant && ci.units.size() == 1 && ci.units[0].id == 421 && ci.units[0].loc == LOC_HQ
              && ci.units[0].pos == 2 && ci.units[0].of == 2 && ci.units[0].since == 2 && ci.units[0].turns == 1 && !ci.units[0].at_least,
              "covert: window lists position in the line and ended opp turns since deploy");
        for (const auto& l : lines) leak |= l.find("92nd_naval") != std::string::npos;
        check(!leak, "covert: record never names the covert unit while hidden");
        Snapshot c4 = c3; c4.turn = 5;                // 揭示：卡名、身材可见，隐蔽窗不再列
        c4.zones[1][LOC_HQ].back().revealed = true;
        for (int i = 0; i < 6; ++i) stepc(c4);
        TrackerView v4 = make_tracker_view(c4, TOP_FRONT, &cw);
        bool named = false;
        for (const auto& c : v4.s.zones[1][LOC_HQ]) named |= c.id == 421 && c.name == "card_unit_92nd_naval_brigade" && c.max_attack == 5;
        bool rev_line = false;
        for (const auto& l : lines) rev_line |= l.find("\"type\":\"reveal\"") != std::string::npos && l.find("92nd_naval") != std::string::npos
                                                && l.find("\"where\":\"hq\"") != std::string::npos;
        check(named && !covert_info(v4, ct).relevant && ct.covert.empty(), "covert: revealed unit shows its name, leaves the window");
        check(rev_line, "covert: record writes a reveal event when the covert unit is revealed");
        Snapshot c5 = c1; c5.match_key = 0xC1; c5.covert_supported = false;   // 读不到 hasCovert：不过滤、窗口不出现
        ZoneCard nc{430, "card_unit_92nd_naval_brigade", 2, true};
        c5.zones[1][LOC_HQ].push_back(nc);
        TrackerView v5 = make_tracker_view(c5, TOP_FRONT);
        bool shown5 = false;
        for (const auto& c : v5.s.zones[1][LOC_HQ]) shown5 |= c.id == 430 && !c.name.empty();
        check(shown5 && !covert_info(v5, ct).relevant, "covert: without hasCovert nothing is masked");
        ZoneCard mine{440, "card_unit_92nd_naval_brigade", 1, true}; mine.covert = 1;
        Snapshot c6 = c1; c6.zones[0][LOC_HQ] = {mine};
        TrackerView v6 = make_tracker_view(c6, TOP_FRONT);
        check(!v6.s.zones[0][LOC_HQ].empty() && v6.s.zones[0][LOC_HQ][0].name == "card_unit_92nd_naval_brigade",
              "covert: my own covert unit keeps its name");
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
        // 动作流里有选项时：第 1 段画面上的 3 个选项都计入（不只是选中的那张），第 2 段的选项不计
        {
            auto kv = [](const char* n, const char* t, int32_t val = -1) { return ActionKV{n, val, t}; };
            auto pending = [&](int32_t pid, const char* cards) {
                return MatchSubAction{"ZActionSelectCardToDrawPending", {kv("cardBeingPlayed", "", pid), kv("spawnCards", cards)}};
            };
            q.actions_supported = true;
            q.actions.clear();
            q.actions.push_back(MatchAction{0, -1, "XStartOfGame", 7, {kv("playerID", "", 7)}, {}});
            for (int t = 1; t <= 8; ++t)
                q.actions.push_back(MatchAction{t, -1, "XActionStartOfTurn", 7, {kv("side", t % 2 ? "left" : "right")}, {}});
            q.turn = 8;
            step();
            q.zones[0][LOC_GRAVE].push_back({22, "card_event_the_rock_of_gibraltar", 2, true});
            q.actions.push_back(MatchAction{9, -1, "XActionPlayCardFromHand", 7, {kv("0", "", 22)},
                                            {pending(22, "card_unit_opt_a;card_unit_opt_b;card_unit_opt_c")}});
            step();
            q.zones[0][LOC_HAND].push_back({8001, "card_unit_opt_b", 2, true});
            q.actions.push_back(MatchAction{10, -1, "XActionCardToDrawSelected", 7, {kv("0", "", 22), kv("1", "", 1)},
                                            {pending(22, "card_unit_own_x;card_unit_own_y;card_unit_own_z")}});
            step();
            q.zones[0][LOC_HAND].push_back({8002, "card_unit_own_y", 3, true});
            q.actions.push_back(MatchAction{11, -1, "XActionCardToDrawSelected", 7, {kv("0", "", 22), kv("1", "", 1)}, {}});
            step(); step();
            const auto* oa = row("card_unit_opt_a");
            check(oa && oa->n == 1 && oa->turn == 8 && oa->src == "card_event_the_rock_of_gibraltar"
                  && row("card_unit_opt_b") && row("card_unit_opt_c"),
                  "intel: rock of gibraltar -> all 3 first-stage options seen count, not only the chosen one");
            check(!row("card_unit_own_x") && !row("card_unit_own_y") && !row("card_unit_own_z"),
                  "intel: rock of gibraltar -> second-stage options (own deck) are not intel");
            check(row("card_unit_ju_87_stuka") != nullptr, "intel: earlier gibraltar without options keeps the chosen copy");
        }
        // 夜袭：对方卡组 1 张指令的复制加入手牌（另上场的“第 10 突击队”不算）；ORP 闪电号：同样 1 张指令
        q.turn = 10;
        step();
        q.zones[0][LOC_GRAVE].push_back({23, "card_event_night_raid", 3, true});
        step();
        q.zones[0][LOC_HAND].push_back({10001, "card_event_raid", 4, true});
        q.zones[0][LOC_HQ].push_back({10002, "card_unit_commandos", 0, true});
        step(); step();
        q.turn = 12;
        step();
        q.zones[0][LOC_GRAVE].push_back({24, "card_event_orp_blyskawica", 4, true});
        step();
        q.zones[0][LOC_HAND].push_back({12001, "card_event_fog_of_war", 5, true});
        step(); step();
        const auto* nr = row("card_event_raid");
        const auto* orp = row("card_event_fog_of_war");
        check(nr && nr->src == "card_event_night_raid" && nr->turn == 10 && !row("card_unit_commandos"),
              "intel: night raid -> the order copy is from opp deck, the commando it deploys is not");
        check(orp && orp->src == "card_event_orp_blyskawica" && orp->turn == 12 && orp->n == 1,
              "intel: ORP Blyskawica -> the copied order was in opp deck");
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
        // 对方夜袭：加入其手牌的是我方卡组里随机一张指令的复制，不是卡面指名、直接上场的“第 10 突击队”
        q.zones[1][LOC_GRAVE].push_back({506, "card_event_night_raid", 3, true});
        q.zones[1][LOC_HAND].push_back({507, "card_event_hidden_copy", 2, false});
        upd();
        bool nr_src = false, nr_named = false;
        for (const auto& h : mt.gen_hints)
            if (h.id == 507) { nr_src = h.src == "card_event_night_raid"; nr_named = !h.name.empty(); }
        check(nr_src && !nr_named, "generated: opp night raid's hand copy attributed, not named as the commando it deploys");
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
        {   // 天气牌每档 3 种（2 费暴雨：deluge / deluge2 / deluge3），预报的选项里会出现第 3 种
            bool all3 = true;
            for (const char* w : {"card_event_rain2_deluge3", "card_event_storm2_thunderstorm3", "card_event_sunny2_heatwave3",
                                  "card_event_rain4_monsoon_rain3", "card_event_storm4_cyclone3", "card_event_sunny4_scorching_sun3"})
                if (zh_of(w).empty() || !detail_of(w) || !detail_of(w)->text[0]) all3 = false;
            const CardGen* fg = gen_of("card_event_us_weather_bureau");
            const bool in_pool = fg && (std::string("|") + fg->cands + "|").find("|card_event_rain2_deluge3|") != std::string::npos;
            check(all3 && zh_of("card_event_rain2_deluge3") == "暴雨" && in_pool,
                  "card data: third weather variant of each tier has name / text and is in the forecast pool");
        }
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
    // ---- 对局模式：主菜单没建时用对局关卡参数；开局没读到、之后读到时补一条 mode 事件 ----
    {
        check(game_mode_from_raw("KardsGameInstance2.MatchType=\"\";WBP_NUI_Playbar_C.SelectedGameMode=;"
                                 "BP_LevelParameters_C.GameModeParameters={CurrentGameMode=2, ChosenDeck=<text>, inLobby=false}") == 2
              && game_mode_from_raw("WBP_NUI_Playbar_C.SelectedGameMode=6;BP_LevelParameters_C.GameModeParameters={CurrentGameMode=2}") == 6
              && game_mode_from_raw("WBP_NUI_Playbar_C.SelectedGameMode=") == -1,
              "mode: playbar first, level parameters when the main menu does not exist yet");
        MatchTracker st; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
        Snapshot q; q.local_side = 0; q.match_key = 0x58; q.turn = 1; q.game_mode = -1;
        q.deck_ids_left = deck_of(100, 5); q.deck_ids_right = deck_of(200, 5);
        q.zones[0][LOC_HQ] = {{90, "card_location_berlin", 0, true}};
        auto step = [&] { TrackerView rv = make_tracker_view(q, TOP_FRONT); st.update(rv); rec.update(rv, st); };
        step(); step();
        q.game_mode = 2; q.mode_raw = "BP_LevelParameters_C.GameModeParameters={CurrentGameMode=2}";
        step(); step();
        int n_mode = 0;
        for (const auto& l : lines) n_mode += l.find("\"type\":\"mode\"") != std::string::npos;
        std::string all; for (const auto& l : lines) all += l + "\n";
        check(lines[0].find("\"selected\":null") != std::string::npos && n_mode == 1
              && all.find("\"type\":\"mode\"") != std::string::npos && all.find("\"selected\":2,\"name\":\"standard\"") != std::string::npos,
              "mode: unknown at match start -> one mode event once it is read");
        check(hist_parse(all).mode == "standard", "history: mode event fills the mode missing from the header");
        check(hist_mode_zh("") == L"未归类", "history: unknown mode shown as unclassified");
        {   // 模式来源优先级（B-072）：大厅类型 > match_type > 主菜单
            Snapshot m; m.game_mode = 2; m.match_type = "battle";
            const char* src = ""; bool ai = true;
            const bool menu_ok = MatchRecorder::mode_key(m, false, &src, &ai) == "standard" && std::string(src) == "match_type" && !ai;
            m.pvp_type = 2;                                          // 竞技场大厅，菜单 / match_type 都过时
            const bool pvp_ok = MatchRecorder::mode_key(m, false, &src, &ai) == "arena" && std::string(src) == "lobby";
            m.pvp_type = 0; m.ai_type = 3;                           // 对战匹配转人机
            const bool ai_ok = MatchRecorder::mode_key(m, true, &src, &ai) == "classic" && ai;
            m.ai_type = 0; m.pvp_type = 4;
            const bool tour_ok = MatchRecorder::mode_key(m, false) == "tournament";
            m.pvp_type = 3;
            const bool code_ok = MatchRecorder::mode_key(m, false) == "battle_code";
            m.pvp_type = -1; m.ai_type = -1; m.match_type.clear(); m.game_mode = 8;
            const bool fall_ok = MatchRecorder::mode_key(m, false, &src) == "tournament" && std::string(src) == "menu";
            check(menu_ok && pvp_ok && ai_ok && tour_ok && code_ok && fall_ok,
                  "mode: lobby type first, then server match_type, then the main menu; matchmaking-to-AI marked vs_ai");
            HistMatch hm; hm.mode = "standard"; hm.vs_ai = true;
            check(hist_mode_label(hm) == L"标准（人机）", "history: vs-AI standard match labeled");
        }
    }
    // ---- 竞技场战绩（B-070）：header 带开局战绩；结算后战绩更新（footer 之后、离开对局也算）补一行 arena_result ----
    {
        MatchTracker st; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
        Snapshot q; q.local_side = 0; q.match_key = 0x59; q.turn = 1; q.game_mode = 3;
        q.match_type = "draft"; q.match_id = 1344341355; q.arena_wins = 1; q.arena_losses = 0;
        q.deck_ids_left = deck_of(100, 5); q.deck_ids_right = deck_of(200, 5);
        q.zones[0][LOC_HQ] = {{90, "card_location_berlin", 0, true}};
        auto step = [&] { TrackerView rv = make_tracker_view(q, TOP_FRONT); st.update(rv); rec.update(rv, st); };
        step(); step();
        q.finished = true; step(); step();
        const size_t n_footer = lines.size();
        q.local_side = -1; q.match_key = 0; step();                  // 离开对局，战绩还没更新
        const size_t n_wait = lines.size();
        q.arena_wins = 2; step(); step();
        std::string all; for (const auto& l : lines) all += l + "\n";
        int n_res = 0; for (const auto& l : lines) n_res += l.find("\"type\":\"arena_result\"") != std::string::npos;
        check(lines[0].find("\"match_type\":\"draft\",\"match_id\":1344341355,\"arena\":{\"wins\":1,\"losses\":0}") != std::string::npos,
              "arena: header has match type / id and the run record before the match");
        check(n_footer > 0 && lines[n_footer - 1].find("\"type\":\"footer\"") != std::string::npos && n_wait == n_footer
              && n_res == 1 && lines.back().find("\"type\":\"arena_result\"") != std::string::npos
              && lines.back().find("\"wins\":2,\"losses\":0") != std::string::npos,
              "arena: run record updated after the footer -> one arena_result line");
        const HistMatch hm = hist_parse(all);
        check(hm.mode == "arena" && hist_mode_label(hm) == L"竞技场 第 2 局（2 胜 0 负）", "history: arena label with game number and record");
    }
    // ---- 淘汰赛（钢铁赛，B-072）：match_type knockout_8 → 锦标赛；header 带开局进度，结算后进度变化补 knockout_result ----
    {
        MatchTracker st; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
        Snapshot q; q.local_side = 1; q.match_key = 0x5a; q.turn = 1; q.game_mode = 8; q.pvp_type = 0; q.ai_type = 0;
        q.match_type = "knockout_8"; q.match_id = 1344393495; q.knockout_status = "round_two"; q.knockout_tourney = 255068;
        q.knockout_name = "Iron Tournament - November 2026";
        q.deck_ids_left = deck_of(100, 5); q.deck_ids_right = deck_of(200, 5);
        q.zones[1][LOC_HQ] = {{90, "card_location_berlin", 0, true}};
        auto step = [&] { TrackerView rv = make_tracker_view(q, TOP_FRONT); st.update(rv); rec.update(rv, st); };
        step(); step();
        q.finished = true; step(); step();
        q.local_side = -1; q.match_key = 0; q.knockout_status = "in_lobby"; step();   // 中间值不写
        q.knockout_status = "loss_2"; step(); step();
        std::string all; for (const auto& l : lines) all += l + "\n";
        int n_ko = 0; for (const auto& l : lines) n_ko += l.find("\"type\":\"knockout_result\"") != std::string::npos;
        check(lines[0].find("\"name\":\"tournament\",\"source\":\"match_type\"") != std::string::npos
              && lines[0].find("\"knockout\":{\"status\":\"round_two\",\"tourney_id\":255068,"
                               "\"name\":\"Iron Tournament - November 2026\",\"kind\":\"iron\"}") != std::string::npos
              && n_ko == 1 && lines.back().find("\"status\":\"loss_2\"") != std::string::npos,
              "knockout: header has the round; elimination after the footer -> one knockout_result line");
        const HistMatch hm = hist_parse(all);
        check(hm.mode == "tour_iron" && hist_mode_label(hm) == L"锦标赛 · 钢铁赛 第 2 轮（出局）", "history: knockout label with event, round and outcome");
        check(MatchRecorder::knockout_kind("Blitz Tournament - November 2026") == "blitz"
              && MatchRecorder::knockout_kind("Boot Camp Tournament - November 2026") == "boot_camp"
              && MatchRecorder::knockout_kind("Classic Tournament - November 2026") == "classic"
              && MatchRecorder::knockout_kind("Brawl Tournament - December 2026") == "brawl"
              && MatchRecorder::knockout_kind("Some New Cup") == "",
              "knockout: event kind from the server's tournament name (unknown -> plain tournament)");
        q.knockout_name = "Some New Cup";
        HistMatch hm2 = hist_parse("{\"type\":\"header\",\"schema\":3,\"mode\":{\"name\":\"tournament\"},\"knockout\":{\"status\":\"round_one\",\"name\":\"Some New Cup\"}}\n");
        check(hm2.mode == "tournament" && hist_mode_label(hm2) == L"锦标赛 第 1 轮", "history: unknown knockout event stays under tournament");
        // 对局记录页筛选（B-078）：“锦标赛”含各项赛事与认不出赛事的；选一项赛事只看这一项
        const int saved = g_hist_mode;
        HistMatch std_m; std_m.mode = "standard";
        g_hist_mode = HIST_MODE_TOUR;
        const bool all_tour = hist_shown(hm) && hist_shown(hm2) && !hist_shown(std_m);
        g_hist_mode = 2;                                   // kHistModes[2] = tour_iron
        check(all_tour && hist_shown(hm) && !hist_shown(hm2), "history: tournament filter covers every event; one event filter only that event");
        g_hist_mode = saved;
    }
    // ---- 我方套牌名（B-078）：出战选卡组界面的当前套牌，国家与本局我方一致才写进 header（my_deck）；竞技场不写 ----
    {
        auto run = [&](int main_f, int ally_f, const char* match_type) {
            MatchTracker st; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
            Snapshot q; q.local_side = 0; q.match_key = 0x5b; q.turn = 1; q.match_type = match_type;
            q.main_faction[0] = q.main_faction[1] = main_f; q.ally_faction[0] = q.ally_faction[1] = ally_f;
            q.my_deck_id = 253783113; q.my_deck_name = "Propaganda 宣传"; q.my_deck_main = "germany"; q.my_deck_ally = "france";
            q.deck_ids_left = deck_of(100, 5); q.deck_ids_right = deck_of(200, 5);
            auto step = [&] { TrackerView rv = make_tracker_view(q, TOP_FRONT); st.update(rv); rec.update(rv, st); };
            step(); step();
            return lines.empty() ? std::string() : lines[0];
        };
        const std::string ok = run(1, 6, "battle"), other = run(1, 5, "battle"), arena = run(1, 6, "draft");
        check(ok.find("\"my_deck\":{\"id\":253783113,\"name\":\"Propaganda 宣传\"}") != std::string::npos
              && other.find("my_deck") == std::string::npos && arena.find("my_deck") == std::string::npos,
              "deck name: written when the selected deck's nations match mine; not for other nations or arena");
        const HistMatch hm = hist_parse(ok + "\n");
        check(hm.deck_name == "Propaganda 宣传" && hm.deck_id == 253783113, "history: deck name and id read from the header");
        // 卡组本：游戏卡组代码只取主卡组（'~' 后是预备牌，第二个 '|' 后不是卡）；开局卡组按内容认出（锦标赛另选的卡组），
        // 认不出时才用出战界面选中的；旧记录按内容补名字
        const auto pc = deck_code_cards("%%16|34353n4MeYjglKoOu0wC;2Z2l3X3dgJ;3feWljq8wj;i3~343neYi3lKoOq8;2Z2l3X3d3feWgJ;;|oj0G");
        int pn = 0; for (const auto& [k, n] : pc) pn += n;
        check(pn == 39 && pc.at("34") == 1 && pc.at("2Z") == 2 && pc.at("3f") == 3 && pc.at("i3") == 4, "deck book: game deck code -> main deck cards");
        std::vector<HistCard> kc = {{"card_unit_13e_dragons", 1}, {"card_unit_554th_rifles", 2}, {"card_event_7075_aluminium", 4}};
        UserDeck tdk; tdk.id = 9; tdk.name = "钢铁赛卡组"; tdk.main = "germany"; tdk.ally = "france";
        tdk.code = deck_code("germany", "france", kc, nullptr) + "|xx";
        g_decks.merge({tdk});
        Zone kz; int kid = 1;
        for (const auto& c : kc) for (int k = 0; k < c.count; ++k, ++kid) kz.push_back({kid, c.name, kid, false});
        MatchTracker st; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
        Snapshot q; q.local_side = 0; q.match_key = 0x5c; q.turn = 1; q.match_type = "knockout_8";
        q.main_faction[0] = q.main_faction[1] = 1; q.ally_faction[0] = q.ally_faction[1] = 6;
        q.my_deck_id = 253783113; q.my_deck_name = "Propaganda"; q.my_deck_main = "germany"; q.my_deck_ally = "france";
        q.deck_ids_left = kz; q.deck_ids_right = kz;
        auto step = [&] { TrackerView rv = make_tracker_view(q, TOP_FRONT); st.update(rv); rec.update(rv, st); };
        step(); step();
        check(!lines.empty() && lines[0].find("\"my_deck\":{\"id\":9,\"name\":\"钢铁赛卡组\"}") != std::string::npos,
              "deck book: deck recognized by its cards (not the deck left selected on the play screen)");
        HistMatch old; old.mode = "standard"; old.me_main = "germany"; old.me_ally = "france"; old.my_deck = kc;
        HistMatch old2 = old; old2.me_ally = "usa";
        long long oid = -1;
        check(hist_deck_name(old, &oid) == "钢铁赛卡组" && oid == 9 && hist_deck_name(old2).empty(), "deck book: old records named by their cards (same nations only)");
        { std::lock_guard<std::mutex> lk(g_decks.mtx); g_decks.decks.clear(); g_decks.dirty = false; }
    }
    // ---- 对局记录页：总部剩余血量只写精确值（伤害条目配对），对不上不写 ----
    {
        const std::string rec =
            "{\"type\":\"header\",\"schema\":3,\"start\":\"2026-11-17T16:06:31\",\"local_side\":\"left\",\"joined_turn\":1}\n"
            "{\"type\":\"hq_damage\",\"t\":723.7,\"turn\":31,\"side\":\"opp\",\"amount\":4,\"hq_left_est\":18}\n"
            "{\"type\":\"hp\",\"t\":724.0,\"turn\":31,\"side\":\"opp\",\"id\":1,\"card\":\"card_location_stalingrad\",\"hq\":true,\"kind\":\"gain\",\"amount\":4,\"hp\":24}\n"
            "{\"type\":\"hp\",\"t\":724.6,\"turn\":31,\"side\":\"opp\",\"id\":1,\"card\":\"card_location_stalingrad\",\"hq\":true,\"kind\":\"damage\",\"amount\":4,\"hp\":24}\n"
            "{\"type\":\"hq_damage\",\"t\":906.1,\"turn\":35,\"side\":\"opp\",\"amount\":3,\"hq_left_est\":9}\n";
        const HistMatch hm = hist_parse(rec);
        int n_exact = 0, n_bare = 0, n_est = 0;
        for (const auto& e : hm.events) {
            if (e.line == L"总部受到 4 点伤害（剩余 24）") ++n_exact;
            if (e.line == L"总部受到 3 点伤害") ++n_bare;
            if (e.line.find(L"约") != std::wstring::npos) ++n_est;
        }
        check(n_exact == 1 && n_bare == 1 && n_est == 0, "history: HQ left only from a matching damage entry (exact), never estimated");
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
        q.server_session = std::make_shared<const std::string>("{\"cards_blacklist\":[\"card_x\"]}");
        q.server_config = std::make_shared<const std::string>("null");
        q.static_order = std::make_shared<const std::string>("[\"card_b\",\"card_a\"]"); q.static_order_hash = "00112233aabbccdd";
        auto step = [&] { TrackerView rv = make_tracker_view(q, TOP_FRONT); st.update(rv); rec.update(rv, st); };
        auto count_state = [&] { int k = 0; for (const auto& l : lines) k += l.find("\"type\":\"state\"") != std::string::npos; return k; };
        step();
        check(lines[0].find("\"game_build\":\"0123456789abcdef\",\"card_data\":\"" + std::string(kCardDataHash) + "\"") != std::string::npos
              && lines[0].find("\"mode\":{\"selected\":2,\"name\":\"classic\",\"source\":\"menu\",\"vs_ai\":false,\"pvp_type\":null,\"ai_type\":null,\"unranked\":null,\"reserve\":true,\"raw\":\"KardsGameInstance2.MatchType=x\"}") != std::string::npos
              && lines[0].find("\"schema\":3") != std::string::npos, "recorder: header has game build / card data / mode");
        check(lines[0].find(",\"session\":{\"cards_blacklist\":[\"card_x\"]},\"server_config\":null,") != std::string::npos,
              "recorder: header has the server session / config (B-082)");
        check(lines[0].find(",\"static_order\":\"00112233aabbccdd\"") != std::string::npos,
              "recorder: header has the static card order hash (B-084)");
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
              && sl.find("\"cost\":2,\"slot\":0}") != std::string::npos   // 我方手牌带位置号（离线模拟器校正手牌顺序）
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
        {   // B-080：对方超时 / 掉线的回合，服务器发来的回合开始 / 结束 player 是我方 id：按 side 参数认行动方
            Snapshot q2 = q;
            q2.actions.push_back(act(6, 6, "XActionEndOfTurn", 7, {kv("side", "right"), kv("reason", "timeout")}));
            q2.actions.push_back(act(7, 7, "XActionStartOfTurn", 7, {kv("side", "left")}));
            q2.actions.push_back(act(8, 8, "XActionEndOfTurn", 7, {kv("side", "left"), kv("reason", "endTurnButton")}));
            q2.actions.push_back(act(9, 9, "XActionStartOfTurn", 7, {kv("side", "right")}));
            TrackerView w2 = make_tracker_view(q2, TOP_FRONT);
            check(w2.actions.size() == 10 && w2.actions[6].side == 1 && w2.actions[7].side == 0 && w2.actions[8].side == 0
                  && w2.actions[9].side == 1 && w2.actions[3].side == 1 && w2.actions[5].side == 1,
                  "actions: turn start / end side from its side argument, not the player id (opponent timeout)");
        }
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
    // ---- 对局记录页：模式筛选（B-058）/ 开发与预报的选项（B-059）/ 洗入与加入（B-060）/ 出牌先于效果（B-062）/ 隐蔽单位 ----
    {
        auto L = [](const char* s) { return std::string(s) + "\n"; };
        const std::string rec =
            L("{\"type\":\"header\",\"schema\":3,\"start\":\"2026-11-16T12:57:55\",\"local_side\":\"left\",\"joined_turn\":1,\"first\":\"opp\","
              "\"mode\":{\"selected\":2,\"reserve\":true,\"raw\":\"WBP_NUI_Playbar_C.SelectedGameMode=2\"},"
              "\"me\":{\"hand\":[{\"id\":21,\"card\":\"card_event_baker_street_irregulars\"},{\"id\":62,\"card\":\"card_event_colossus\"}],"
              "\"hq\":[],\"frontline\":[],\"discard\":[],\"deck\":[]},\"opp\":{\"hand_count\":4,\"deck_count\":35,\"hq\":[],\"frontline\":[],\"discard\":[]}}")
            // 我方贝克街分队：打出 → 第一段选项（子动作）→ 选第 2 个 → 第二段选项 → 选第 1 个
            + L("{\"type\":\"action\",\"t\":1,\"turn\":10,\"idx\":30,\"act\":\"play\",\"side\":\"me\",\"id\":21,\"card\":\"card_event_baker_street_irregulars\","
                "\"subs\":[{\"name\":\"SelectCardToDrawPending\",\"cardBeingPlayed\":21,\"spawnCards\":\"card_unit_no1_commando;card_unit_commandos;card_unit_5th_parachute_brigade\"}]}")
            + L("{\"type\":\"action\",\"t\":2,\"turn\":10,\"idx\":31,\"act\":\"choose\",\"side\":\"me\",\"id\":21,\"card\":\"card_event_baker_street_irregulars\",\"choice\":1,"
                "\"subs\":[{\"name\":\"CreateNonVisualCard\",\"cardID\":10001,\"location\":\"Hand_Left\",\"side\":\"left\",\"card_type\":\"card_unit_commandos\"},"
                "{\"name\":\"CardToDrawSelected\",\"cardID\":10001,\"instigatorID\":21},"
                "{\"name\":\"SelectCardToDrawPending\",\"cardBeingPlayed\":21,\"spawnCards\":\"card_event_bpf;card_event_sea_patrol;card_event_observer_corps\"}]}")
            + L("{\"type\":\"move\",\"t\":2,\"turn\":10,\"side\":\"me\",\"action\":\"created\",\"id\":10001,\"card\":\"card_unit_commandos\",\"from\":null,\"to\":\"hand\"}")
            + L("{\"type\":\"action\",\"t\":3,\"turn\":10,\"idx\":32,\"act\":\"choose\",\"side\":\"me\",\"id\":21,\"card\":\"card_event_baker_street_irregulars\",\"choice\":0,"
                "\"subs\":[{\"name\":\"CreateNonVisualCard\",\"cardID\":10002,\"location\":\"Hand_Left\",\"side\":\"left\",\"card_type\":\"card_event_bpf\"},"
                "{\"name\":\"CardToDrawSelected\",\"cardID\":10002,\"instigatorID\":21}]}")
            // 我方巨人计算机：先写出没有子动作的出牌，效果（created）随后，子动作补上后 revised
            + L("{\"type\":\"action\",\"t\":4,\"turn\":10,\"idx\":33,\"act\":\"play\",\"side\":\"me\",\"id\":62,\"card\":\"card_event_colossus\"}")
            + L("{\"type\":\"move\",\"t\":4,\"turn\":10,\"side\":\"me\",\"action\":\"created\",\"id\":10003,\"card\":\"card_event_duress\",\"from\":null,\"to\":\"deck\"}")
            + L("{\"type\":\"action\",\"t\":5,\"turn\":10,\"idx\":33,\"act\":\"play\",\"side\":\"me\",\"id\":62,\"card\":\"card_event_colossus\",\"revised\":true,"
                "\"subs\":[{\"name\":\"CreateNonVisualCard\",\"cardID\":10003,\"location\":\"Deck_Left\",\"side\":\"left\",\"card_type\":\"card_event_duress\"},"
                "{\"name\":\"CreateNonVisualCard\",\"cardID\":10004,\"location\":\"Deck_Left\",\"side\":\"left\",\"card_type\":\"card_event_by_the_sword\"},"
                "{\"name\":\"CreateNonVisualCard\",\"cardID\":10005,\"location\":\"Deck_Left\",\"side\":\"left\",\"card_type\":\"card_event_duress\"}]}")
            // 对方：第 44 特混舰队预报（选项看不到）；它的天气牌入手不另列；警察辅助信使队两张衍生入库（合并）；隐蔽单位进场、之后揭示
            + L("{\"type\":\"action\",\"t\":6,\"turn\":11,\"idx\":40,\"act\":\"choose\",\"side\":\"opp\",\"id\":34,\"card\":\"card_event_task_force_44\"}")
            + L("{\"type\":\"opp_generated\",\"t\":6,\"turn\":11,\"update\":false,\"id\":11001,\"gen_turn\":11,\"where\":\"hand\",\"source\":\"card_event_task_force_44\",\"source_exact\":true,\"card\":null}")
            + L("{\"type\":\"opp_generated\",\"t\":7,\"turn\":11,\"update\":false,\"id\":11002,\"gen_turn\":11,\"where\":\"deck\",\"source\":\"card_event_pams\",\"source_exact\":true,\"card\":null}")
            + L("{\"type\":\"opp_generated\",\"t\":7,\"turn\":11,\"update\":false,\"id\":11003,\"gen_turn\":11,\"where\":\"deck\",\"source\":\"card_event_pams\",\"source_exact\":true,\"card\":null}")
            + L("{\"type\":\"move\",\"t\":8,\"turn\":11,\"side\":\"opp\",\"action\":\"play\",\"id\":170,\"card\":null,\"from\":\"hand\",\"to\":\"hq\",\"covert\":true}")
            + L("{\"type\":\"action\",\"t\":8,\"turn\":11,\"idx\":41,\"act\":\"play\",\"side\":\"opp\",\"id\":170}")
            + L("{\"type\":\"reveal\",\"t\":9,\"turn\":13,\"side\":\"opp\",\"id\":170,\"card\":\"card_unit_92nd_naval_brigade\",\"where\":\"hq\",\"covert\":true}")
            + L("{\"type\":\"footer\",\"t\":100,\"reason\":\"finished\",\"last_turn\":13,\"result\":\"win\",\"end\":\"other\"}");
        HistMatch hm = hist_parse(rec);
        check(hm.mode == "classic", "history: old header without mode.name -> mode from selected + reserve");
        const HistEvent *dev1 = nullptr, *dev2 = nullptr, *opp_fc = nullptr, *fx_my = nullptr, *fx_opp = nullptr, *cov = nullptr, *rev = nullptr;
        int play_colossus = -1, fx_my_at = -1, got_commandos = 0, opp_weather_rows = 0;
        for (size_t i = 0; i < hm.events.size(); ++i) {
            const HistEvent& e = hm.events[i];
            if (e.kind == HE_CHOICE && e.side == 0) (dev1 ? dev2 : dev1) = &e;
            if (e.kind == HE_CHOICE && e.side == 1) opp_fc = &e;
            if (e.kind == HE_PLAY && e.card == "card_event_colossus") play_colossus = (int)i;
            if (e.kind == HE_EFFECT && e.side == 0) { fx_my = &e; fx_my_at = (int)i; }
            if (e.kind == HE_EFFECT && e.side == 1 && e.fx_src == "card_event_pams") fx_opp = &e;
            if (e.kind == HE_EFFECT && e.fx_src == "card_event_task_force_44") ++opp_weather_rows;
            if (e.line.find(L"获得") != std::wstring::npos && e.card == "card_unit_commandos") ++got_commandos;
            if (e.kind == HE_PLAY && e.side == 1 && e.line == L"打出 隐蔽单位") cov = &e;
            if (e.side == 1 && e.line.rfind(L"隐蔽单位被揭示", 0) == 0) rev = &e;
        }
        check(dev1 && dev1->cards.size() == 3 && dev1->hl == 1 && dev1->cards[1] == "card_unit_commandos"
              && dev1->head.find(L"开发") != std::wstring::npos
              && dev2 && dev2->cards.size() == 3 && dev2->hl == 0 && dev2->cards[0] == "card_event_bpf",
              "history: my develop lists the options and marks the pick (two-stage develop: second options from the first pick's subs)");
        check(got_commandos == 0, "history: the developed card is not listed again as gained");
        check(opp_fc && opp_fc->cards.empty() && opp_fc->line.find(L"预报") != std::wstring::npos
              && opp_fc->line.find(L"看不到") != std::wstring::npos && opp_weather_rows == 0,
              "history: opponent's forecast -> no options / pick, its weather card not listed separately");
        check(fx_my && fx_my->line == L"巨人计算机 将 胁迫 ×2、以剑之名 洗入 友方牌库" && play_colossus >= 0 && play_colossus < fx_my_at,
              "history: my shuffle-in written as one line after the play (revised subs used, created moves not repeated)");
        check(fx_opp && fx_opp->line == L"警察辅助信使队 将 未知卡牌 ×2 洗入 友方牌库",
              "history: opponent's generated cards into its own deck merged, names stay unknown");
        check(cov && rev && rev->line.find(L"海军步兵第 92 旅") != std::wstring::npos && cov < rev,
              "history: covert unit played as 'covert unit', name only from the reveal on");
        g_hist_mode = 1;                                   // kHistModes[1] = classic
        HistMatch other; other.mode = "standard";
        check(hist_shown(hm) && !hist_shown(other), "history: mode filter shows only the chosen mode");
        g_hist_mode = -1;
        check(hist_shown(other), "history: 'all' shows every mode");
        // 时间筛选（B-097）：起始日期（本周从周一算，可跨月 / 跨年）；与模式筛选叠加
        {
            auto day = [](int y, int mo, int d) { SYSTEMTIME t{}; t.wYear = (WORD)y; t.wMonth = (WORD)mo; t.wDay = (WORD)d; t.wHour = 15; return t; };
            check(hist_period_from(HP_TODAY, day(2026, 12, 13)) == "2026-12-13" && hist_period_from(HP_MONTH, day(2026, 12, 13)) == "2026-12-01"
                  && hist_period_from(HP_WEEK, day(2026, 12, 13)) == "2026-12-07" && hist_period_from(HP_WEEK, day(2026, 12, 14)) == "2026-12-14"
                  && hist_period_from(HP_WEEK, day(2026, 12, 2)) == "2026-11-30" && hist_period_from(HP_WEEK, day(2027, 1, 1)) == "2026-12-28"
                  && hist_period_from(HP_ALL, day(2026, 12, 13)).empty(),
                  "history: period start dates (week from Monday, across month / year)");
            check(hist_in_period("2026-12-07T00:00:01", "2026-12-07") && !hist_in_period("2026-12-06T23:59:59", "2026-12-07")
                  && !hist_in_period("", "2026-12-07") && hist_in_period("", ""), "history: match start compared by local date");
            SYSTEMTIME now; GetLocalTime(&now);
            char tb[32]; snprintf(tb, sizeof tb, "%04d-%02d-%02dT00:00:00", (int)now.wYear, (int)now.wMonth, (int)now.wDay);
            HistMatch today_std; today_std.mode = "standard"; today_std.start = tb;
            HistMatch old_std; old_std.mode = "standard"; old_std.start = "2000-01-01T10:00:00";
            HistMatch today_cls = today_std; today_cls.mode = "classic";
            g_hist_period = HP_TODAY;
            check(hist_shown(today_std) && !hist_shown(old_std), "history: 'today' filter hides older matches");
            g_hist_mode = 0;                               // kHistModes[0] = standard
            check(hist_shown(today_std) && !hist_shown(old_std) && !hist_shown(today_cls), "history: time and mode filters stack");
            g_hist_period = HP_ALL;
            check(hist_shown(old_std) && !hist_shown(today_cls), "history: 'all time' with a mode filter");
            g_hist_mode = -1;
        }
    }
    // ---- 对局记录页：对方抽到已知的牌只写“抽取 A”，不写是谁放进牌库的 ----
    {
        auto L = [](const char* s) { return std::string(s) + "\n"; };
        const std::string rec =
            L("{\"type\":\"header\",\"schema\":3,\"start\":\"2026-11-17T10:05:55\",\"local_side\":\"right\",\"joined_turn\":1,\"first\":\"me\","
              "\"me\":{\"hand\":[{\"id\":62,\"card\":\"card_event_fog_of_war\"}],\"hq\":[],\"frontline\":[],\"discard\":[],\"deck\":[]},"
              "\"opp\":{\"hand_count\":4,\"deck_count\":35,\"hq\":[],\"frontline\":[],\"discard\":[]}}")
            // 我方战争迷雾：移除对方单位，2 张复制放到对方牌库顶
            + L("{\"type\":\"action\",\"t\":1,\"turn\":25,\"idx\":117,\"act\":\"play\",\"side\":\"me\",\"id\":62,\"card\":\"card_event_fog_of_war\","
                "\"subs\":[{\"name\":\"CreateNonVisualCard\",\"cardID\":25002,\"location\":\"Deck_Left\",\"card_type\":\"card_unit_18_infantry_regiment\"},"
                "{\"name\":\"CreateNonVisualCard\",\"cardID\":25003,\"location\":\"Deck_Left\",\"card_type\":\"card_unit_18_infantry_regiment\"}]}")
            // 对方抽到其中一张（记录器按衍生牌加入手牌记下；常在回合交界那一帧，回合号还是我方的 25）
            + L("{\"type\":\"opp_generated\",\"t\":2,\"turn\":25,\"update\":false,\"id\":25003,\"gen_turn\":25,\"where\":\"hand\","
                "\"source\":\"card_event_fog_of_war\",\"source_exact\":true,\"card\":\"card_unit_18_infantry_regiment\"}")
            + L("{\"type\":\"action\",\"t\":3,\"turn\":26,\"idx\":122,\"act\":\"play\",\"side\":\"opp\",\"id\":25003,\"card\":\"card_unit_18_infantry_regiment\"}")
            // 被我方送回对方牌库，之后对方又抽到
            + L("{\"type\":\"move\",\"t\":4,\"turn\":27,\"side\":\"opp\",\"action\":\"to_deck\",\"id\":25003,\"card\":\"card_unit_18_infantry_regiment\",\"from\":\"frontline\",\"to\":\"deck\"}")
            + L("{\"type\":\"move\",\"t\":5,\"turn\":28,\"side\":\"opp\",\"action\":\"draw\",\"id\":25003,\"card\":\"card_unit_18_infantry_regiment\",\"from\":\"deck\",\"to\":\"hand\"}")
            // 对方抽到未知的牌：不写
            + L("{\"type\":\"move\",\"t\":6,\"turn\":28,\"side\":\"opp\",\"action\":\"draw\",\"id\":30,\"card\":null,\"from\":\"deck\",\"to\":\"hand\"}");
        HistMatch hm = hist_parse(rec);
        int draws = 0, unknown_draws = 0, via_src = 0, first_draw = -1, opp_play = -1, first_draw_turn = -1;
        for (size_t i = 0; i < hm.events.size(); ++i) {
            const auto& e = hm.events[i];
            if (e.side == 1 && e.line == L"抽取 第 18 步兵团" && first_draw < 0) { first_draw = (int)i; first_draw_turn = e.turn; }
            if (e.side == 1 && e.kind == HE_PLAY && opp_play < 0) opp_play = (int)i;
            if (e.side == 1 && e.line == L"抽取 第 18 步兵团") ++draws;
            if (e.side == 1 && e.kind == HE_DRAW && e.card.empty()) ++unknown_draws;
            if (e.line.find(L"加入 敌方手牌") != std::wstring::npos) ++via_src;
        }
        check(draws == 2 && via_src == 0 && unknown_draws == 0,
              "history: opponent draws a known card -> 'draw A' without the card that put it there; unknown draws not listed");
        check(first_draw_turn == 26 && first_draw >= 0 && first_draw < opp_play,
              "history: opponent's draw logged at the turn edge goes to the opponent's turn, before its play");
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
        // ---- 对方明牌的卡面数值（B-095）：明牌带出当前花费与卡面攻防；费用按改费记录修正；未明牌的不带 ----
        for (auto& c : q.zones[1][LOC_HAND]) if (c.id == 202) { c.revealed = true; c.cost = 3; c.max_attack = 8; c.max_defense = 6; }
        {
            TrackerView fv = make_tracker_view(q, TOP_FRONT);
            const KnownCard* kc = nullptr;
            for (const auto& x : fv.opp_hand_revealed) if (x.id == 202) kc = &x;
            check(kc && kc->cost == 3 && kc->atk == 8 && kc->def == 6 && fv.opp_hand_revealed.size() == 1,
                  "opp face: revealed hand card carries cost / atk / def, hidden ones stay out");
            ht.update(fv);
            std::vector<HandSlot> hs = opp_hand_slots(fv, ht);
            const HandSlot* h22 = nullptr; int hid = 0;
            for (const auto& h : hs) { if (h.id == 202) h22 = &h; else hid |= h.cost >= 0 || h.atk >= 0; }
            const CardDetail* pd = detail_of("card_unit_panther_a_zimm");
            // 我方主动声呐（对手手牌 +3）确定作用到 202：实例上的花费读不到改动，按记录从卡面推出 3 + 3；雷暴是随机 1 张，只进“可能”
            check(h22 && h22->cost == pd->cost + 3 && h22->atk == 8 && h22->def == 6 && !hid && !h22->maybe_cost.empty(),
                  "opp face: known hand row = printed cost + recorded changes, instance stats; random change only 'maybe'; hidden rows none");
            HandGroup g22;                              // 明牌组（衍生组排在后面）
            for (const auto& g : group_hand(hs)) if (g.kind == HG_NAMED) g22 = g;
            check(g22.name == "card_unit_panther_a_zimm" && g22.cost == pd->cost + 3 && g22.atk == 8 && g22.def == 6,
                  "opp face: hand group carries the face values");
            check(!face_note("card_unit_panther_a_zimm", -1, 8, 6).empty() && face_note("card_unit_panther_a_zimm", pd->cost, pd->atk, pd->def).empty(),
                  "opp face: note only when values differ from the printed card");
        }
        for (auto& c : q.zones[1][LOC_HAND]) if (c.id == 202) c.revealed = false;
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
        check(kDraftPoolCount > 700 && !sa.empty() && !by_r[2].empty() && !by_r[3].empty() && !el.empty() && !std2.empty(),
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
    // ---- 竞技场选牌记录（B-077）：每选一张写一行（上一帧的候选 + 选了第几张），选满写最终构筑；读数短暂不全不另起一轮 ----
    {
        const auto lines = demo_draft_lines(6);
        std::string all; for (const auto& l : lines) all += l + "\n";
        const DraftRun r = draft_parse(all);
        bool opts_ok = r.picks.size() == 6;
        for (const auto& p : r.picks) opts_ok = opts_ok && p.options.size() == 3 && p.choice >= 0 && p.options[(size_t)p.choice].name == p.card;
        check(lines.size() == 7 && lines[0].find("\"type\":\"draft_header\"") != std::string::npos && opts_ok
              && is_hq_name(r.picks[0].card) && r.hq == r.picks[0].card && !r.finished,
              "draft record: header + one pick line per round with that round's options and the chosen index");
        const auto skipped = demo_draft_lines(4, 2);
        std::string a2; for (const auto& l : skipped) a2 += l + "\n";
        const DraftRun r2 = draft_parse(a2);
        check(r2.picks.size() == 4 && r2.picks[2].options.empty() && r2.picks[2].choice == -1 && !r2.picks[2].card.empty(),
              "draft record: a round whose options were not seen still records the pick");
        const DraftRun full = demo_draft_run(60);
        int n = 0; for (const auto& c : draft_deck_upto(full, (int)full.picks.size() - 1)) n += c.count;
        check(full.finished && full.count() >= DRAFT_DECK_CARDS && n == full.count() && !full.hq.empty(),
              "draft record: a deck line once 39 non-HQ cards are picked; the final build excludes the HQ");
        std::string mk, ak; draft_nations(full, mk, ak);
        check(mk == "soviet" || mk == "usa" || mk == "germany", "draft record: main nation from the HQ");
        // 防抖：一帧读到空的已选不另起一轮；连续几帧不包含已记下的牌才换一轮（新文件 = 新 header）
        std::vector<std::string> l3; DraftRecorder rec; rec.capture = &l3;
        TrackerView dv; dv.s.draft.supported = dv.s.draft.found = dv.s.draft.picked_supported = true; dv.s.draft.total = 40;
        dv.s.draft.picked = {{"card_location_stalingrad", 1}};
        rec.update(dv);
        dv.s.draft.picked.clear(); rec.update(dv);
        dv.s.draft.picked = {{"card_location_stalingrad", 1}, {"card_unit_kv_ii", 1}}; rec.update(dv);
        int headers = 0; for (const auto& l : l3) headers += l.find("draft_header") != std::string::npos;
        check(headers == 1 && l3.size() == 3 && l3[1].find("\"type\":\"prior\"") != std::string::npos
              && l3[2].find("\"card\":\"card_unit_kv_ii\"") != std::string::npos && l3[2].find("\"choice\":-1") != std::string::npos,
              "draft record: a one-frame empty read does not start a new run; picks made before recording go to a prior line");
        dv.s.draft.picked.clear();
        for (int k = 0; k < DraftRecorder::NEW_RUN_FRAMES; ++k) rec.update(dv);
        headers = 0; for (const auto& l : l3) headers += l.find("draft_header") != std::string::npos;
        check(headers == 2, "draft record: picks gone for several frames -> a new run");
        // B-088：游戏的总数含总部（40），记录里的张数不含总部（39）；旧记录（header 写 40）读回也按 39
        {
            std::vector<std::string> l4; DraftRecorder r4; r4.capture = &l4;
            TrackerView v4; v4.s.draft.supported = v4.s.draft.found = v4.s.draft.picked_supported = true; v4.s.draft.total = 40;
            v4.s.draft.picked = {{"card_location_stalingrad", 1}}; r4.update(v4);
            std::string h4; for (const auto& l : l4) h4 += l + "\n";
            const DraftRun p4 = draft_parse(h4);
            check(p4.total == 39, "draft record: deck size excludes the HQ (game total 40 -> 39)");
            std::string old = "{\"type\":\"draft_header\",\"schema\":1,\"start\":\"2026-12-02T11:23:36\",\"total\":40,\"app\":\"V2.23\"}\n";
            check(draft_parse(old).total == 39, "draft record: older files with the HQ counted in the header total read back as 39");
        }
        TrackerView inm = dv; inm.in_match = true; const size_t before = l3.size();
        inm.s.draft.picked = {{"card_location_berlin", 1}}; rec.update(inm);
        check(l3.size() == before, "draft record: nothing recorded while in a match");
    }
    // ---- 对手卡组（B-089）：卡组代码解析、还没用过的牌、对局结束后清除当前对手（不读写磁盘）----
    {
        const bool persist = g_oppdeck_persist; g_oppdeck_persist = false;
        std::string mk, ak; std::map<std::string, int> cards; int unk = 0; std::wstring err;
        check(!oppdeck_parse("", mk, ak, cards, unk, err) && !err.empty() && !oppdeck_parse("abc", mk, ak, cards, unk, err)
              && !oppdeck_parse("%%43|", mk, ak, cards, unk, err), "opp deck: rejects an empty / malformed code");
        const std::string cr = std::string(1, (char)13) + (char)10;
        const std::string code0 = oppdeck_demo_code("%%43|", 39);
        check(oppdeck_parse("  " + code0 + cr, mk, ak, cards, unk, err) && mk == kNationKeys[4] && ak == kNationKeys[3],
              "opp deck: nations from the code header, surrounding whitespace and line breaks ignored");
        const std::string code = oppdeck_demo_code("%%45|", 39);
        check(oppdeck_parse(code, mk, ak, cards, unk, err) && unk == 0, "opp deck: demo code parses with every card recognised");
        int total = 0; for (const auto& [c, n] : cards) total += n;
        check(total == 39, "opp deck: demo code has 39 cards");
        { std::lock_guard<std::mutex> lk(g_opp.mtx); g_opp.decks.clear(); g_opp.actives.clear(); g_opp.keep_after_match = false; g_opp.next_id = 1; g_opp.live = false; g_opp.away = 0; g_opp.loaded = true; }
        const int id = oppdeck_add("  决赛 · 对手 X  ", code, err);
        check(id == 1 && oppdeck_add("", code, err) == 1 && oppdeck_active_id() == 0, "opp deck: adding the same code twice keeps one entry; not active unless set");
        TrackerView ov; ov.in_match = true; ov.mine = 0; ov.opp = 1; ov.opp_hand_count = 3;
        check(!opp_import_info(ov, g_app.tracker).active, "opp deck: nothing to show without a current opponent");
        oppdeck_set_active(id);
        const OppImportInfo full = opp_import_info(ov, g_app.tracker);
        check(full.active && full.total == 39 && full.seen == 0 && full.left == 39
              && full.rows.size() == cards.size(), "opp deck: nothing used yet -> all 39 left, one row per card");
        const std::string seen_card = cards.begin()->first;
        {
            std::lock_guard<std::mutex> lk(g_app.mtx);
            MatchTracker& mt = const_cast<MatchTracker&>(g_app.tracker);
            const uint64_t key = mt.key; mt.reset(key);
            mt.opp_groups.push_back(PlayedGroup{}); mt.opp_groups.back().name = seen_card; mt.opp_groups.back().from_deck = 1;
            const OppImportInfo part = opp_import_info(ov, mt);
            const OppImportRow* row = nullptr; for (const auto& r : part.rows) if (r.name == seen_card) row = &r;
            check(part.seen == 1 && part.left == 38 && (cards.begin()->second == 1 ? !row : row && row->left == cards.begin()->second - 1),
                  "opp deck: a copy the opponent has shown is subtracted from that card");
            // 局内生成的同名牌不算用掉开局套牌
            mt.opp_groups.push_back(PlayedGroup{}); mt.opp_groups.back().name = seen_card; mt.opp_groups.back().generated = 1;
            check(opp_import_info(ov, mt).seen == 1, "opp deck: a generated copy does not count as a deck card used");
            mt.reset(key);
        }
        // 弃牌在游戏里可见：对方从手牌弃掉、从牌库直接弃掉的开局套牌都算用过（经 make_tracker_view + MatchTracker 走一遍）
        {
            auto ids = [](int from, int n) { Zone z; for (int k = 0; k < n; ++k) z.push_back({from + k, "", k, false}); return z; };
            const std::string other_card = std::next(cards.begin())->first;
            MatchTracker dt;
            Snapshot q; q.local_side = 1; q.match_key = 0xB; q.turn = 1;
            q.deck_ids_left = ids(100, 12);                                        // 对方开局套牌 id 100..111
            dt.update(make_tracker_view(q, TOP_FRONT));
            q.turn = 2; q.deck_ids_left = ids(101, 11);
            q.zones[0][LOC_HAND] = {{100, "", 0, false}};                          // 100 抽到手里（看不到卡名）
            dt.update(make_tracker_view(q, TOP_FRONT));
            q.turn = 3; q.deck_ids_left = ids(102, 10); q.zones[0][LOC_HAND].clear();
            q.zones[0][LOC_GRAVE] = {{100, seen_card, 0, true}, {101, other_card, 1, true}};   // 100 从手牌弃掉，101 从牌库弃掉
            const TrackerView qv = make_tracker_view(q, TOP_FRONT);
            dt.update(qv);
            const OppImportInfo di = opp_import_info(qv, dt);
            check(di.active && di.seen == 2 && di.left == 37, "opp deck: cards discarded from hand or deck count as used");
        }
        TrackerView nomatch = ov; nomatch.in_match = false;
        check(!opp_import_info(nomatch, g_app.tracker).active, "opp deck: not in a match -> hidden");
        // 清除当前对手：对局中偶发一帧读不到对局不清；读到对局结束清；结果画面里新指定的保留到下一局；
        // 没读到结束就离开的，连续 OPPDECK_AWAY_FRAMES 帧不在对局才清
        TrackerView fin = ov; fin.s.finished = true;
        oppdeck_poll(ov); oppdeck_poll(nomatch); oppdeck_poll(ov);
        check(oppdeck_active_id() == id, "opp deck: a single frame out of the match keeps the current opponent");
        oppdeck_poll(fin);
        check(oppdeck_active_id() == 0, "opp deck: the current opponent is cleared when the match ends");
        oppdeck_set_active(id); oppdeck_poll(fin);
        for (int k = 0; k < OPPDECK_AWAY_FRAMES + 2; ++k) oppdeck_poll(nomatch);
        check(oppdeck_active_id() == id, "opp deck: set on the result screen -> kept for the next match");
        oppdeck_poll(ov);
        for (int k = 0; k < OPPDECK_AWAY_FRAMES - 1; ++k) oppdeck_poll(nomatch);
        const bool kept = oppdeck_active_id() == id;
        oppdeck_poll(nomatch);
        check(kept && oppdeck_active_id() == 0, "opp deck: left the match without an end -> cleared after a while out of it");
        check(oppdeck_all().size() == 1, "opp deck: stored decks are kept after the match");
        oppdeck_remove(id);
        oppdeck_remove(99);
        check(oppdeck_all().empty(), "opp deck: removing an entry");
        // ---- B-090：多套备选、变种筛选与信息隔离 ----
        {
            // 找一张苏联卡和一张日本卡用于验证盟国公开判定（绝不读 Snapshot.ally_faction）
            std::string soviet_card, japan_card;
            for (size_t k = 0; k < kCardDetailsCount && (soviet_card.empty() || japan_card.empty()); ++k) {
                const CardDetail& cd = kCardDetails[k];
                if (is_hq_card(cd.id)) continue;
                if (soviet_card.empty() && strcmp(cd.nation, "苏联") == 0) soviet_card = cd.id;
                if (japan_card.empty() && strcmp(cd.nation, "日本") == 0) japan_card = cd.id;
            }
            check(!soviet_card.empty() && !japan_card.empty(), "opp deck B-090: sample nation cards exist");
            { std::lock_guard<std::mutex> lk(g_opp.mtx); g_opp.decks.clear(); g_opp.actives.clear(); g_opp.keep_after_match = false; g_opp.next_id = 1; g_opp.live = false; g_opp.away = 0; g_opp.loaded = true; }
            const std::string c_gs1 = oppdeck_demo_code("%%14|", 39, 0);
            const std::string c_gs2 = oppdeck_demo_code("%%14|", 39, 5);
            const std::string c_bu  = oppdeck_demo_code("%%25|", 39, 10);
            const int d_gs = oppdeck_add("德苏快攻", c_gs1, err);
            const int d_bu = oppdeck_add("英美控制", c_bu, err);
            check(d_gs > 0 && d_bu > 0, "opp deck B-090: add two candidate decks");
            // 国家不符不能添加为变种；相同牌表不重复添加
            check(oppdeck_add_variant(d_gs, "错误国家", c_bu, err) == -1 && !err.empty(),
                  "opp deck B-090: rejects variant with mismatched nations");
            check(oppdeck_add_variant(d_gs, "重复", c_gs1, err) == 0,
                  "opp deck B-090: adding duplicate variant returns existing index");
            const int v2 = oppdeck_add_variant(d_gs, "带虎式", c_gs2, err);
            check(v2 == 1, "opp deck B-090: adds second variant to deck");
            // 找一张德国牌并确保它（按去掉变体后缀）只在变种 2 里出现
            std::string only_v2;
            {
                std::lock_guard<std::mutex> lk(g_opp.mtx);
                auto& m1 = g_opp.decks[d_gs].variants[0].cards;
                auto& m2 = g_opp.decks[d_gs].variants[1].cards;
                std::set<std::string> m1_stems;
                for (const auto& [nm, cnt] : m1) m1_stems.insert(strip_variant(nm));
                for (size_t k = 0; k < kCardDetailsCount && only_v2.empty(); ++k) {
                    const CardDetail& cd = kCardDetails[k];
                    if (is_hq_card(cd.id) || strcmp(cd.nation, "德国") != 0) continue;
                    if (!m1_stems.count(strip_variant(cd.id))) only_v2 = cd.id;
                }
                if (!only_v2.empty()) m2[only_v2] += 1;
            }
            check(!only_v2.empty(), "opp deck B-090: variants differ by at least one card");

            // 多套备选（德苏 + 英美）：对方主国德国，隐藏字段 ally_faction 故意设为苏联，但未出苏联牌 -> 不得激活
            oppdeck_add_active(d_gs);
            oppdeck_add_active(d_bu);
            check(oppdeck_active_ids().size() == 2, "opp deck B-090: multiple actives stored");
            auto ids = [](int from, int n) { Zone z; for (int k = 0; k < n; ++k) z.push_back({from + k, "", k, false}); return z; };
            MatchTracker mt;
            Snapshot s1; s1.local_side = 1; s1.match_key = 0x90; s1.turn = 1;
            s1.main_faction[0] = 1; s1.ally_faction[0] = 4;                 // 对方主国德国；ally_faction=苏联是隐藏信息
            s1.deck_ids_left = ids(100, 12);
            TrackerView tv = make_tracker_view(s1, TOP_FRONT);
            mt.update(tv);
            const OppImportInfo wait_ally = opp_import_info(tv, mt);
            check(!wait_ally.active && wait_ally.matched_count == 0,
                  "opp deck B-090: does not use hidden Snapshot.ally_faction before an ally card is revealed");

            // 对方打出日本牌（盟国 = 日本）-> 仍不匹配德苏 / 英美
            s1.turn = 2; s1.deck_ids_left = ids(101, 11); s1.zones[0][LOC_GRAVE] = {{100, japan_card, 0, true}};
            tv = make_tracker_view(s1, TOP_FRONT);
            mt.update(tv);
            check(!opp_import_info(tv, mt).active, "opp deck B-090: mismatched public ally stays inactive");

            // 新局：对方主国德国，打出苏联牌（先确保这张苏联牌也在变种里，以便验证变种排除）
            {
                std::lock_guard<std::mutex> lk(g_opp.mtx);
                g_opp.decks[d_gs].variants[0].cards[soviet_card] += 1;
                g_opp.decks[d_gs].variants[1].cards[soviet_card] += 1;
            }
            MatchTracker mt2;
            Snapshot s2; s2.local_side = 1; s2.match_key = 0x91; s2.turn = 1;
            s2.main_faction[0] = 1;
            s2.deck_ids_left = ids(100, 12);
            TrackerView tv2 = make_tracker_view(s2, TOP_FRONT);
            mt2.update(tv2);
            s2.turn = 2; s2.deck_ids_left = ids(101, 11);
            s2.zones[0][LOC_GRAVE] = {{100, soviet_card, 0, true}};
            tv2 = make_tracker_view(s2, TOP_FRONT);
            mt2.update(tv2);
            // 此时主国+盟国都匹配德苏，但德苏有 2 个变种都兼容 -> 尚不唯一，不激活
            const OppImportInfo two_vars = opp_import_info(tv2, mt2);
            check(!two_vars.active && two_vars.matched_count == 2,
                  "opp deck B-090: two compatible variants stay inactive until narrowed to one");

            // 对方打出只有变种 2 才有的牌 -> 排除变种 1，锁定变种 2
            s2.turn = 3; s2.deck_ids_left = ids(102, 10);
            s2.zones[0][LOC_GRAVE].push_back({101, only_v2, 1, true});
            tv2 = make_tracker_view(s2, TOP_FRONT);
            mt2.update(tv2);
            const OppImportInfo locked = opp_import_info(tv2, mt2);
            check(locked.active && locked.matched_count == 1 && locked.deck_id == d_gs && locked.variant_idx == 1
                  && locked.deck_name.find(L"带虎式") != std::wstring::npos,
                  "opp deck B-090: public card eliminates other variant and locks unique match");

            // 删除变种后至少保留 1 个；开启对局后保留备选后，对局结束不清空备选
            check(oppdeck_remove_variant(d_gs, 1) && !oppdeck_remove_variant(d_gs, 0),
                  "opp deck B-090: removes extra variant but keeps the last one");
            oppdeck_set_keep(true);
            TrackerView fin2 = tv2; fin2.s.finished = true;
            oppdeck_poll(tv2); oppdeck_poll(fin2);
            check(oppdeck_active_ids().size() == 2, "opp deck B-090: keep_after_match preserves actives after match end");
            oppdeck_set_keep(false);
            oppdeck_poll(tv2); oppdeck_poll(fin2);
            check(oppdeck_active_ids().empty(), "opp deck B-090: disabling keep clears actives after match end");
            // 单套单变种：已公开的主国与卡组不符时不提示（保留备选跨局使用时不会对所有对手弹出）
            {
                oppdeck_remove(d_gs); oppdeck_remove(d_bu);
                const int d1 = oppdeck_add("单套", oppdeck_demo_code("%%14|", 39, 0), err);
                oppdeck_set_active(d1);
                MatchTracker m3;
                Snapshot s3; s3.local_side = 1; s3.match_key = 0x92; s3.turn = 1;
                s3.main_faction[0] = 2;                                         // 对方主国英国，卡组是德国
                s3.deck_ids_left = ids(100, 12);
                TrackerView sv3 = make_tracker_view(s3, TOP_FRONT);
                m3.update(sv3);
                const bool off = !opp_import_info(sv3, m3).active;
                s3.main_faction[0] = 1;                                         // 对方主国德国
                sv3 = make_tracker_view(s3, TOP_FRONT);
                m3.update(sv3);
                check(off && opp_import_info(sv3, m3).active,
                      "opp deck B-090: single deck stays hidden when the public main nation mismatches");
                oppdeck_remove(d1);
            }
        }
        g_oppdeck_persist = persist;
    }
    // ---- 排行榜（B-076）：视图保留（公开信息）；内容变化才写一行；记录行可读回 ----
    {
        Snapshot bs; bs.local_side = -1;
        LeaderBoard b; b.kind = "ladder"; b.source = "X.Leaders"; b.score_field = "elo";
        for (int k = 0; k < 3; ++k) { LeaderRow r; r.rank = k + 1; r.name = "P\"" + std::to_string(k); r.score = 2000 - k; r.wins = 10 + k; b.rows.push_back(r); }
        bs.boards = {b};
        TrackerView bv = make_tracker_view(bs);
        Snapshot bs2 = bs; bs2.local_side = 0; bs2.match_key = 7;
        TrackerView bv2 = make_tracker_view(bs2);
        check(bv.s.boards.size() == 1 && bv2.s.boards.size() == 1, "leaderboard: boards pass the view filter (in and out of matches)");
        std::vector<std::string> ll; LeaderLog lg; lg.capture = &ll;
        lg.update(bv); lg.update(bv);
        bv.s.boards[0].rows[0].score = 2010; lg.update(bv);
        LeaderBoard back; long long ms = 0; std::string iso;
        check(ll.size() == 2 && board_parse_line(ll[1], back, ms, iso) && back.kind == "ladder" && back.rows.size() == 3
              && back.rows[0].name == "P\"0" && back.rows[0].score == 2010 && back.rows[2].wins == 12 && ms > 0,
              "leaderboard: one line per content change, round-trips through the parser");
        LeaderBoard prev = back; std::swap(prev.rows[0].rank, prev.rows[1].rank);
        check(board_trend(prev, back.rows[0]) == 1 && board_trend(prev, back.rows[2]) == 0, "leaderboard: rank change against the previous record");
        LeaderRow nr; nr.name = "new"; nr.rank = 1;
        check(board_trend(prev, nr) == INT_MIN, "leaderboard: a new name is marked as new");
    }
    // ---- 结算段位（B-076）：footer 之后 EndDetails 变成新值时补一行 rank_result；记录页 / 战报读出 ----
    {
        MatchTracker st; MatchRecorder rec; std::vector<std::string> lines; rec.capture = &lines;
        Snapshot q; q.local_side = 0; q.match_key = 0x61; q.turn = 1; q.game_mode = 2; q.pvp_type = 1;
        q.deck_ids_left = deck_of(100, 5); q.deck_ids_right = deck_of(200, 5);
        q.zones[0][LOC_HQ] = {{90, "card_location_berlin", 0, true}};
        q.rank_end.supported = true; q.rank_end.old_rank = 10; q.rank_end.new_rank = 10; q.rank_end.old_stars = 1; q.rank_end.new_stars = 2;
        auto step = [&] { TrackerView rv = make_tracker_view(q, TOP_FRONT); st.update(rv); rec.update(rv, st); };
        step(); step();
        q.finished = true; q.winner_side = 1; step(); step();
        q.local_side = -1; q.match_key = 0; step();
        const size_t n_wait = lines.size();
        q.rank_end.old_stars = 2; q.rank_end.new_stars = 3; q.rank_end.new_club_rank = 0; step(); step();
        int n_rank = 0; for (const auto& l : lines) n_rank += l.find("\"type\":\"rank_result\"") != std::string::npos;
        check(n_rank == 1 && lines.size() == n_wait + 1 && lines.back().find("\"old_stars\":2,\"new_stars\":3") != std::string::npos,
              "rank: EndDetails changed after the footer -> one rank_result line");
        std::string all; for (const auto& l : lines) all += l + "\n";
        const HistMatch hm = hist_parse(all);
        const std::wstring rep = hist_report(hm);
        check(hm.has_rank && hm.stars0 == 2 && hm.stars1 == 3 && hist_rank_text(hm).find(L"星 2 → 3") != std::wstring::npos
              && rep.find(L"结算：") != std::wstring::npos,
              "rank: history and report show the star change");
    }
    // ---- 战报（B-038）：概要 / 双方卡组 / 按回合的记录，信息与记录页相同 ----
    {
        const std::string body =
            "{\"type\":\"header\",\"schema\":3,\"start\":\"2026-11-15T13:36:46\",\"first\":\"me\",\"local_side\":\"left\","
            "\"me_faction\":{\"main\":\"soviet\",\"ally\":\"usa\"},\"opp_faction\":{\"main\":\"germany\",\"ally\":\"japan\"},"
            "\"me\":{\"hand\":[{\"id\":5,\"card\":\"card_unit_kv_ii\"}],\"hq\":[{\"id\":1,\"card\":\"card_location_stalingrad\"}]},"
            "\"opp\":{\"hq\":[{\"id\":2,\"card\":\"card_location_berlin\"}]}}\n"
            "{\"type\":\"turn\",\"t\":1,\"turn\":1,\"active\":\"me\"}\n"
            "{\"type\":\"move\",\"t\":2,\"turn\":1,\"side\":\"me\",\"id\":5,\"card\":\"card_unit_kv_ii\",\"action\":\"play\"}\n"
            "{\"type\":\"move\",\"t\":3,\"turn\":2,\"side\":\"opp\",\"id\":40,\"action\":\"play\"}\n"
            "{\"type\":\"footer\",\"t\":60,\"result\":\"win\",\"end\":\"hq_destroyed\",\"last_turn\":2}\n";
        const HistMatch rm = hist_parse(body);
        const std::wstring rep = hist_report(rm);
        check(rep.find(L"KARDS 对局战报") == 0 && rep.find(L"结果：胜利") != std::wstring::npos && rep.find(L"我方卡组：苏联 + 美国") != std::wstring::npos
              && rep.find(L"【第 1 回合】") != std::wstring::npos && rep.find(L"[我方] 打出 " + card_label("card_unit_kv_ii", 0)) != std::wstring::npos
              && rep.find(L"[对方] 打出 未知卡牌") != std::wstring::npos && rep.find(L"\r\n") != std::wstring::npos,
              "report: summary, decks and per-turn lines; unknown opponent cards stay unknown");
    }
    // ---- 统计页（B-069）：各模式 / 套牌 / 对阵的汇总；胜率只算分出胜负的局 ----
    {
        std::vector<HistMatch> hs(4);
        hs[0].mode = "standard"; hs[0].result = "win"; hs[0].me_main = "soviet"; hs[0].me_ally = "usa"; hs[0].opp_main = "germany"; hs[0].opp_ally = "japan";
        hs[1] = hs[0]; hs[1].result = "loss";
        hs[2] = hs[0]; hs[2].result = ""; hs[2].opp_main = "britain";
        hs[3] = hs[0]; hs[3].mode = "arena"; hs[3].result = "win";
        for (auto& h : hs) h.my_deck = {{"card_unit_kv_ii", 2}};
        const int saved_mode = g_st_mode; g_st_mode = -1;
        const auto modes = stats_by_mode(hs);
        check(modes.size() == 3 && modes[0].games == 4 && modes[0].wins == 2 && modes[0].losses == 1 && modes[1].key == "standard"
              && modes[1].games == 3 && std::abs(modes[1].rate() - 0.5) < 1e-9 && modes[2].key == "arena",
              "stats: per-mode rows (all first, kHistModes order), win rate over decided games");
        const auto vs = stats_matchups(hs, false);
        check(vs.size() == 2 && vs[0].games == 3 && vs[0].label.find(L"苏联") != std::wstring::npos, "stats: matchups by main nation");
        check(stats_matchups(hs, true)[0].label.find(L"苏联 + 美国") != std::wstring::npos, "stats: matchups by nation pair");
        g_st_modes = {"standard", "arena"}; g_st_mode = 1;
        const auto decks = stats_by_deck(hs);
        check(decks.size() == 1 && decks[0].games == 1 && decks[0].wins == 1, "stats: deck rows follow the selected mode");
        // 套牌（B-078）：标题是套牌名（最近一局的），小字是主国 + 盟国；同一编号改过卡组也算一套；没记下名字用张数多的牌代替
        std::vector<HistMatch> ds(3, hs[0]);
        ds[0].deck_id = 7; ds[0].deck_name = "新名字"; ds[0].my_deck = {{"card_unit_kv_ii", 2}};
        ds[1].deck_id = 7; ds[1].deck_name = "旧名字"; ds[1].my_deck = {{"card_unit_kv_ii", 1}};
        ds[2].deck_id = -1;
        g_st_mode = -1;
        const auto dr = stats_by_deck(ds);
        check(dr.size() == 2 && dr[0].label == L"新名字" && dr[0].games == 2 && dr[0].sub == L"苏联 + 美国"
              && !dr[1].label.empty() && dr[1].sub == L"苏联 + 美国",
              "stats: deck rows titled by deck name (latest), nations below; grouped by deck id");
        // 各模式（B-078）：各项锦标赛赛事归在“锦标赛”下作为子项；选“锦标赛”统计全部赛事
        std::vector<HistMatch> ts(4, hs[0]);
        ts[1].mode = "tour_iron"; ts[2].mode = "tour_blitz"; ts[3].mode = "tournament";
        const auto tm = stats_by_mode(ts);
        check(tm.size() == 6 && tm[1].key == "standard" && tm[2].key == "tour" && tm[2].games == 3 && !tm[2].child
              && tm[3].key == "tour_iron" && tm[3].child && tm[4].key == "tour_blitz" && tm[5].key == "tournament" && tm[5].label == L"其他赛事",
              "stats: tournament events listed as children of tournament");
        std::vector<HistMatch> tu(2, hs[0]); tu[1].mode = "tournament";
        const auto tum = stats_by_mode(tu);
        check(tum.size() == 3 && tum[2].key == "tour" && !tum[2].child, "stats: only unknown events -> tournament row without children");
        g_st_modes = {"standard", "tour"}; g_st_mode = 1;
        check(stats_matchups(ts, false).size() == 1 && stats_matchups(ts, false)[0].games == 3, "stats: tournament filter covers every event");
        // 时间筛选（B-097）：只计时间段内的局；模式行仍按全部记录列出（时间段内没有的记 0 局）；与模式筛选叠加
        {
            SYSTEMTIME now; GetLocalTime(&now);
            char tb[32]; snprintf(tb, sizeof tb, "%04d-%02d-%02dT00:00:00", (int)now.wYear, (int)now.wMonth, (int)now.wDay);
            std::vector<HistMatch> ps = hs;                // 0、3 今天（标准 / 竞技场），1、2 很久以前
            ps[0].start = tb; ps[3].start = tb; ps[1].start = "2000-01-01T10:00:00"; ps[2].start = "2000-01-02T10:00:00";
            const int saved_period = g_st_period;
            g_st_period = HP_TODAY; g_st_mode = -1;
            const auto pm = stats_by_mode(ps);
            check(pm.size() == 3 && pm[0].games == 2 && pm[1].key == "standard" && pm[1].games == 1 && pm[2].key == "arena" && pm[2].games == 1,
                  "stats: per-mode rows count only matches in the period");
            g_st_period = HP_WEEK;
            ps[3].start = "2000-01-03T10:00:00";
            const auto pm2 = stats_by_mode(ps);
            check(pm2.size() == 3 && pm2[2].key == "arena" && pm2[2].games == 0, "stats: modes without matches in the period stay listed with 0 games");
            g_st_modes = {"standard", "arena"}; g_st_mode = 0;
            check(stats_by_deck(ps).size() == 1 && stats_by_deck(ps)[0].games == 1 && stats_matchups(ps, false).size() == 1
                  && stats_matchups(ps, false)[0].games == 1, "stats: deck / matchup rows follow both time and mode filters");
            g_st_period = saved_period;
        }
        g_st_mode = saved_mode;
    }
    // ---- 悬浮窗设置页：每个悬浮窗恰好属于一个分类 ----
    {
        int seen[OVP_COUNT] = {};
        for (const auto& c : kOvCats) for (int id : c.ids) if (id >= 0 && id < OVP_COUNT) ++seen[id];
        bool once = OV_CAT_COUNT == 4;
        for (int id = 0; id < OVP_COUNT; ++id) once = once && seen[id] == 1;
        check(once, "overlay page: 4 categories, every window listed exactly once");
    }
    // ---- 变体去后缀（strip_variant，B-093） ----
    {
        check(strip_variant("card_event_overcast_bal") == "card_event_overcast"
              && strip_variant("card_event_overcast_bal12") == "card_event_overcast"
              && strip_variant("card_event_foo_cam") == "card_event_foo"
              && strip_variant("card_event_foo_cam3") == "card_event_foo"
              && strip_variant("card_event_foo_tut") == "card_event_foo"
              && strip_variant("card_event_foo_test") == "card_event_foo"
              && strip_variant("card_event_foo_test9") == "card_event_foo"
              && strip_variant("card_event_foo_skirm") == "card_event_foo"
              && strip_variant("card_event_foo_inv") == "card_event_foo"
              && strip_variant("card_event_foo_new") == "card_event_foo"
              && strip_variant("card_event_foo_new2") == "card_event_foo"
              && strip_variant("card_event_foo_eg") == "card_event_foo"
              && strip_variant("card_event_foo_brawl") == "card_event_foo"
              && strip_variant("card_event_foo_brawl_x_bal") == "card_event_foo"
              && strip_variant("card_event_bal_brawl_1") == "card_event_bal"
              && strip_variant("card_event_foo_bal2x") == "card_event_foo_bal2x"
              && strip_variant("card_event_foo_tut1") == "card_event_foo_tut1"
              && strip_variant("card_unit_panzer_iii_f") == "card_unit_panzer_iii_f",
              "strip_variant: hand-written suffix parser matches VARIANT_RT");
    }
    // ---- 快照输出（B-091）：中文路径、JSON 转义、内容未变不重复写盘 ----
    {
        wchar_t tmpd[MAX_PATH];
        GetTempPathW(MAX_PATH, tmpd);
        const std::wstring dir = std::wstring(tmpd) + L"kardstip_snap_测试_" + std::to_wstring(GetCurrentProcessId());
        const std::wstring prev_dir = g_live_dir;
        g_live_dir = dir;
        write_status_snapshot("waiting_or_error", "含\"引号\"与\\反斜杠\n换行");
        std::string body;
        JVal root; std::string err;
        bool ok_read = read_file(dir + L"\\snapshot.json", body);
        bool ok_parse = ok_read && json_parse(body, root, err);
        const JVal* jm = ok_parse ? root.get("message") : nullptr;
        check(ok_read && ok_parse && jm && jm->t == JVal::STR && jm->s == "含\"引号\"与\\反斜杠\n换行",
              "snapshot io: Chinese path atomic write and JSON escaping (status)");
        // 内容未变时不重写文件（写回后内容应与第一次字节一致，包括 captured_unix_ms）
        Sleep(15);
        write_status_snapshot("waiting_or_error", "含\"引号\"与\\反斜杠\n换行");
        std::string body2;
        check(read_file(dir + L"\\snapshot.json", body2) && body2 == body,
              "snapshot io: unchanged status skips disk write");
        // write_snapshot：含特殊字符客户端名也能合法转义，且内容不变时不重写
        {
            std::lock_guard<std::mutex> lk(g_app.mtx);
            g_app.view = TrackerView();
            g_app.view.s.client = "steam \"test\"\\1";
            g_app.tracker = MatchTracker();
        }
        write_snapshot();
        std::string sbody, sbody2;
        JVal sroot;
        bool sok = read_file(dir + L"\\snapshot.json", sbody) && json_parse(sbody, sroot, err);
        const JVal* jc = sok ? sroot.get("client") : nullptr;
        Sleep(15);
        write_snapshot();
        check(sok && jc && jc->t == JVal::STR && jc->s == "steam \"test\"\\1"
              && read_file(dir + L"\\snapshot.json", sbody2) && sbody2 == sbody,
              "snapshot io: write_snapshot escapes strings and deduplicates unchanged frames");
        DeleteFileW((dir + L"\\snapshot.json").c_str());
        RemoveDirectoryW(dir.c_str());
        g_live_dir = prev_dir;
        { std::lock_guard<std::mutex> lk(g_app.mtx); g_app.view = TrackerView(); g_app.tracker = MatchTracker(); }
    }
    // ---- 悬浮窗内容签名（B-093）：按窗精准检测变化 ----
    {
        OvData d;
        d.in_match = true; d.atk[0] = 5; d.atk[1] = 3; d.my_total = 20; d.opp_total = 18;
        const uint64_t a0 = ov_win_sig(OVP_ATK_MY, d), a1 = ov_win_sig(OVP_ATK_OPP, d), m0 = ov_win_sig(OVP_MY, d);
        check(ov_win_sig(OVP_ATK_MY, d) == a0 && ov_win_sig(OVP_MY, d) == m0,
              "overlay sig: deterministic for identical data");
        d.atk[0] = 8;
        check(ov_win_sig(OVP_ATK_MY, d) != a0 && ov_win_sig(OVP_ATK_OPP, d) == a1 && ov_win_sig(OVP_MY, d) == m0,
              "overlay sig: changing my atk invalidates only OVP_ATK_MY");
        // 统计页缓存键不依赖 vector 地址（复制一份到新容器时键值不变）
        std::vector<HistMatch> ha(1), hb;
        ha[0].file = L"20261203-100000.jsonl"; ha[0].size = 123; ha[0].result = "win";
        hb = ha;
        check(ha.data() != hb.data() && stats_cache_key(ha) == stats_cache_key(hb),
              "stats cache key: independent of vector buffer address");
    }
    // ---- 明牌与牌库数值可靠性审查修复（B-095） ----
    {
        // 1) eff_cost（buffsFromCards 精确花费）隔离：只对明牌和我方生效，未揭示对方牌与隐蔽单位绝不泄露；精确花费不再挂 maybe_cost
        Snapshot q; q.local_side = 0; q.match_key = 0xA1; q.turn = 4; q.local_turn = 1;
        q.deck_ids_left = deck_of(1, 5); q.deck_ids_right = deck_of(100, 5);
        q.deck_ids_right[0].eff_cost = 0;                                   // 未揭示对方牌库牌：不得带出
        ZoneCard rev_h{201, "card_unit_panther_a_zimm", 0, true};           // cardSeen = true 明牌
        rev_h.cost = 5; rev_h.eff_cost = 2; rev_h.max_attack = 4; rev_h.max_defense = 5;
        ZoneCard hid_h{202, "card_unit_panzer_iii_f", 1, false};            // 未揭示手牌
        hid_h.cost = 3; hid_h.eff_cost = 0; hid_h.max_attack = 9; hid_h.max_defense = 9;
        ZoneCard cov_b{203, "card_unit_174th_independent", 0, true};        // 对方未揭示隐蔽单位
        cov_b.covert = 1; cov_b.revealed = false; cov_b.attack_count = 0; cov_b.eff_cost = 1; cov_b.max_attack = 5; cov_b.max_defense = 5;
        q.zones[1][LOC_HAND] = {rev_h, hid_h};
        q.zones[1][LOC_HQ] = {{99, "card_location_berlin", 0, true}, cov_b};
        q.zones[0][LOC_HQ] = {{98, "card_location_london", 0, true}};
        MatchTracker mt;
        mt.update(make_tracker_view(q, TOP_FRONT));
        q.zones[0][LOC_GRAVE] = {{30, "card_event_storm2_thunderstorm2", 0, true}};   // 我方雷暴：随机 +1
        TrackerView tv = make_tracker_view(q, TOP_FRONT);
        mt.update(tv);
        bool cov_clean = true;
        for (const auto& c : tv.s.zones[1][LOC_HQ]) if (c.id == 203) cov_clean = c.name.empty() && c.eff_cost < 0 && c.max_attack < 0;
        const auto hs = opp_hand_slots(tv, mt);
        check(cov_clean && tv.opp_hand_revealed.size() == 1 && tv.opp_hand_revealed[0].cost == 2 && tv.opp_hand_revealed[0].cost_exact
              && hs.size() == 2 && hs[0].cost == 2 && hs[0].cost_exact && hs[0].maybe_cost.empty()
              && hs[1].name.empty() && hs[1].cost < 0 && hs[1].atk < 0,
              "B-095 eff_cost: revealed hand uses exact cost with empty maybe_cost; hidden hand/deck/covert stripped");

        // 2) 打捞单位（kredits=3, 1/1）回退计算 + 衍生来源改费（7075 铝 -> 零战 0 费）+ ORP 鹰号仅命中当前明牌
        ZoneCard salv{4001, "card_unit_panther_a_zimm", 0, true};           // 打捞生成的 5 费单位基础压为 3 费、1/1（eff_cost 未反射回退）
        salv.cost = 3; salv.max_attack = 1; salv.max_defense = 1;
        q.zones[1][LOC_HAND] = {salv, hid_h};
        q.zones[0][LOC_GRAVE].push_back({31, "card_event_active_sonar", 1, true});     // 对手手牌 +3
        q.zones[0][LOC_GRAVE].push_back({32, "card_event_orp_orzel", 2, true});        // 仅 1 张明牌 -> 确定命中 4001 (+2)
        tv = make_tracker_view(q, TOP_FRONT);
        mt.update(tv);
        const auto hs2 = opp_hand_slots(tv, mt);
        check(hs2.size() == 2 && hs2[0].id == 4001 && hs2[0].cost == 3 + 3 + 2 && hs2[0].atk == 1 && hs2[0].def == 1,
              "B-095 salvage & Orp Orzel: salvaged >3-cost unit starts at 3, single revealed card gets deterministic +2");

        // 7075 铝：衍生进对方手牌的 A6M2 零战即使未明牌，花费也已知为 0
        q.turn = 5;
        q.zones[1][LOC_GRAVE].push_back({130, "card_event_7075_aluminium", 0, true});
        ZoneCard zero{5001, "card_unit_zero", 2, false};
        zero.spawner = 130;
        q.zones[1][LOC_HAND].push_back(zero);
        tv = make_tracker_view(q, TOP_FRONT);
        mt.update(tv);
        const auto hs3 = opp_hand_slots(tv, mt);
        const HandSlot* hz = nullptr;
        for (const auto& h : hs3) if (h.id == 5001) hz = &h;
        check(hz && hz->name == "card_unit_zero" && hz->cost == 0,
              "B-095 opp_src_cost: 7075 Aluminium derived Zero in opp hand resolves to cost 0");

        // 3) 戈登高地人团（CT_CHOSEN 移回牌库顶并置 0 费）+ seen_hand_prev 记忆已揭示手牌
        DeckWatch dw;
        MatchTracker gt;
        Snapshot g; g.local_side = 0; g.match_key = 0xA2; g.turn = 3; g.local_turn = 0;
        g.main_faction[0] = 1; g.main_faction[1] = 2; g.battle_log_supported = true;
        g.deck_ids_left = deck_of(1, 8); g.deck_ids_right = deck_of(100, 8);
        g.zones[0][LOC_HQ] = {{98, "card_location_berlin", 0, true}};
        g.zones[1][LOC_HQ] = {{99, "card_location_london", 0, true}};
        g.zones[1][LOC_HAND] = {{205, "card_event_hms_spectre", 0, true}, {206, "card_event_interception", 1, false}};
        auto gstep = [&] { dw.observe(g); TrackerView w = make_tracker_view(g, TOP_FRONT, &dw); gt.update(w); return w; };
        gstep(); gstep();
        // 对方打出戈登高地人团：把已明牌的 205（HMS 幽灵号，原 2 费）放回牌库顶并设为 0 费
        g.turn = 4;
        g.zones[1][LOC_HQ].push_back({140, "card_unit_gordon_highlanders", 1, true});
        g.zones[1][LOC_HAND].erase(g.zones[1][LOC_HAND].begin());
        g.deck_ids_right.insert(g.deck_ids_right.begin(), ZoneCard{205, "card_event_hms_spectre", 0, true});
        g.battle_log.push_back({1, "choosecard", 140, 0, 4, {205}});
        TrackerView gv = gstep();
        bool top_zero = false;
        for (const auto& k : gt.known)
            if (k.section == KNOWN_OPP_DECK && k.id == 205 && k.pos == 1 && k.name == "card_event_hms_spectre" && k.cost == 0)
                top_zero = true;
        check(top_zero, "B-095 Gordon Highlanders: previously seen hand card placed on deck top keeps name and 0 cost");
        // 下回合对方抽回 205（手牌中未再揭示），轮到我方且对方剩 0 费时仍能提示 0 费 HMS 幽灵号
        g.turn = 5; g.local_turn = 1; g.ui_kredits_enemy = 0;
        g.deck_ids_right.erase(g.deck_ids_right.begin());
        g.zones[1][LOC_HAND].push_back({205, "card_event_hms_spectre", 1, false});
        gv = gstep();
        const CounterInfo gci = counter_info(gv, gt);
        bool cm_zero = false;
        for (const auto& op : gci.opts) if (op.name == "card_event_hms_spectre" && op.cost == 0) cm_zero = true;
        check(cm_zero, "B-095 Gordon Highlanders: 0-cost countermeasure drawn back from deck warns at 0 enemy kredits");

        // 3b) 戈登高地人团：战斗日志先于牌的移动读到（被选的牌这一帧还在手牌里），下一帧才回到卡组顶，0 费仍保留
        {
            DeckWatch dw2;
            MatchTracker gt2;
            Snapshot g2; g2.local_side = 0; g2.match_key = 0xA5; g2.turn = 3; g2.local_turn = 0;
            g2.main_faction[0] = 1; g2.main_faction[1] = 2; g2.battle_log_supported = true;
            g2.deck_ids_left = deck_of(1, 8); g2.deck_ids_right = deck_of(100, 8);
            g2.zones[0][LOC_HQ] = {{98, "card_location_berlin", 0, true}};
            g2.zones[1][LOC_HQ] = {{99, "card_location_london", 0, true}};
            g2.zones[1][LOC_HAND] = {{205, "card_event_hms_spectre", 0, true}, {206, "card_event_interception", 1, false}};
            auto g2step = [&] { dw2.observe(g2); TrackerView w = make_tracker_view(g2, TOP_FRONT, &dw2); gt2.update(w); return w; };
            g2step(); g2step();
            g2.turn = 4;
            g2.zones[1][LOC_HQ].push_back({140, "card_unit_gordon_highlanders", 1, true});
            g2.battle_log.push_back({1, "choosecard", 140, 0, 4, {205}});
            g2step();                                                       // 205 仍在手牌
            g2.zones[1][LOC_HAND].erase(g2.zones[1][LOC_HAND].begin());
            g2.deck_ids_right.insert(g2.deck_ids_right.begin(), ZoneCard{205, "card_event_hms_spectre", 0, true});
            g2step();
            bool late_zero = false;
            for (const auto& k : gt2.known)
                if (k.section == KNOWN_OPP_DECK && k.id == 205 && k.pos == 1 && k.cost == 0) late_zero = true;
            check(late_zero, "B-095 Gordon Highlanders: log read before the card moves still keeps 0 cost on deck top");
        }

        // 4) 反制排除上限（want_max）与场上加费光环（A6M3 零战三二型）：随机加费或光环在场时不误排除
        MatchTracker ct;
        Snapshot cq; cq.local_side = 0; cq.match_key = 0xA3; cq.turn = 5; cq.local_turn = 1;
        cq.main_faction[0] = 1; cq.main_faction[1] = 2; cq.ui_kredits_enemy = 2;
        cq.deck_ids_left = deck_of(1, 6); cq.deck_ids_right = deck_of(100, 6);
        cq.zones[0][LOC_HQ] = {{98, "card_location_berlin", 0, true}, {50, "card_unit_a6m3_zeke", 1, true}}; // 敌方反制 +2
        cq.zones[1][LOC_HQ] = {{99, "card_location_london", 0, true}};
        cq.zones[0][LOC_HAND] = {{10, "card_event_blitzkrieg", 0, true}};
        cq.zones[1][LOC_HAND] = {{300, "card_unit_panzer_iii_f", 0, false}};
        auto cstep = [&] { TrackerView w = make_tracker_view(cq, TOP_FRONT); ct.update(w); return w; };
        cstep();
        // 我方雷暴随机给对手 1 张手牌 +1，对方雷暴随机给友方牌 -1 -> HMS 幽灵号（2费）下限=1，上限=2+1+2(零战)=5
        cq.zones[0][LOC_GRAVE] = {{30, "card_event_storm2_thunderstorm2", 0, true}};
        cq.zones[1][LOC_GRAVE] = {{130, "card_event_storm2_thunderstorm2", 0, true}};
        cstep();
        // 我方使用指令时对方剩 2 费未触发反制，等待结算帧
        cq.zones[0][LOC_HAND].clear();
        cq.zones[0][LOC_GRAVE].push_back({10, "card_event_blitzkrieg", 1, true});
        for (int i = 0; i < MatchTracker::CM_SETTLE + 2; ++i) cstep();
        const CounterInfo cinfo = counter_info(make_tracker_view(cq, TOP_FRONT), ct);
        const CounterOpt* sp = nullptr;
        bool sp_excl = false;
        for (const auto& op : cinfo.opts) if (op.name == "card_event_hms_spectre") sp = &op;
        for (const auto& op : cinfo.excluded) if (op.name == "card_event_hms_spectre") sp_excl = true;
        check(sp && sp->cost == 1 && sp->max_cost == 5 && !sp_excl,
              "B-095 counter want_max & Zeke aura: min cost=1 warns, max cost=5 prevents false exclusion at 2 kredits");

        // 5) 洗入流星被暗抽后身材不消失（不泄露抽牌时机）+ deck_vals_text 无重复 + group_hand 合并 maybe_cost + 我方牌库顶部分增益隔离
        DeckWatch mdw;
        MatchTracker mtr;
        Snapshot mq; mq.local_side = 0; mq.match_key = 0xA4; mq.turn = 2;
        ZoneCard my_brit{11, "card_unit_5th_brigade", 0, false};             // 我方英国单位（若有详情则测试统一增益）
        const CardDetail* bd = detail_of("card_unit_gloster_gladiator");
        my_brit = ZoneCard{11, "card_unit_gloster_gladiator", 0, false};
        if (bd) { my_brit.max_attack = bd->atk; my_brit.max_defense = bd->def + 2; } // 国民服役 +2 防御
        mq.deck_ids_left = {my_brit, {12, "card_event_blitzkrieg", 1, false}, {13, "card_event_blitzkrieg", 2, false}};
        mq.deck_ids_right = deck_of(100, 6);
        mdw.observe(mq);
        mq.turn = 4;
        ZoneCard m62{4002, "card_unit_meteor", 0, false}; m62.max_attack = 6; m62.max_defense = 2;
        mq.deck_ids_right.insert(mq.deck_ids_right.begin() + 2, m62);        // 洗入中段
        mdw.observe(mq);
        // 下一回合对方暗抽走 4002 进入手牌：洗入列表仍保留 4002，且 6/2 身材不得消失
        mq.turn = 5;
        mq.deck_ids_right.erase(mq.deck_ids_right.begin() + 2);
        mq.zones[1][LOC_HAND].push_back({4002, "card_unit_meteor", 0, false});
        mdw.observe(mq);
        TrackerView mtv = make_tracker_view(mq, TOP_FRONT, &mdw);
        mtr.update(mtv);
        bool shuf_kept = false, my_buffed = !bd;
        for (const auto& k : mtr.known)
            if (k.section == KNOWN_OPP_DECK && k.id == 4002 && k.atk == 6 && k.def == 2) shuf_kept = true;
        for (const auto& e : mtr.my_deck)
            if (bd && e.name == "card_unit_gloster_gladiator" && e.atk == bd->atk && e.def == bd->def + 2) my_buffed = true;
        // 若我方出现 P-38H 闪电（牌库顶部分增益），未知位置的牌库单位不再暴露身材
        mq.zones[0][LOC_GRAVE].push_back({25, "card_unit_p_38_lightning_home", 0, true});
        mdw.observe(mq);
        TrackerView mtv2 = make_tracker_view(mq, TOP_FRONT, &mdw);
        const std::wstring dv62 = deck_vals_text("card_unit_meteor", -1, 6, 2);
        const std::wstring dv11 = deck_vals_text("card_unit_meteor", -1, 1, 1);
        HandSlot s_a, s_b;
        s_a.id = 1; s_a.name = "card_unit_zero"; s_a.cost = 2; s_a.atk = 2; s_a.def = 1; s_a.maybe_cost = {"card_a"};
        s_b = s_a; s_b.id = 2; s_b.maybe_cost = {"card_a", "card_b"};
        const auto mgs = group_hand({s_a, s_b});
        check(shuf_kept && my_buffed && !mtv2.deck_stats.count(11)
              && dv62.find(L"攻 6 / 防 2") != std::wstring::npos && dv62.find(L"身材") == std::wstring::npos && dv11 == L"身材 1/1"
              && mgs.size() == 1 && mgs[0].maybe_cost.size() == 2,
              "B-095 deck stats & UI helpers: shuffled meteor keeps stats on secret draw, top-buff hides order, no duplicate stats text");
    }
    return fails ? 1 : 0;
}
