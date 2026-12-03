// app_cpp/src/demo.hpp — --demo 合成对局数据
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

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
    // 隐蔽：对方在支援阵线部署一个隐蔽单位（背面朝上：卡名在隔离层抹掉，隐蔽窗只给位置与回合数）
    f.covert_supported = true;
    {
        ZoneCard c{910, "card_unit_92nd_naval_brigade", 3, true};
        c.covert = 1;
        f.zones[1][LOC_HQ].push_back(c);
    }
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
    g_app.rev.fetch_add(1, std::memory_order_relaxed);
}

