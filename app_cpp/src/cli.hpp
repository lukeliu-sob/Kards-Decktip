// app_cpp/src/cli.hpp — 命令行诊断 / 测试模式（不启动主窗口）
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- command line
// run_cli_console：不需要 GDI+ 与数据目录的分支（自检、--diag-*、--attach-test、--dump-* 等），在 wmain 最前面调用。
// run_cli_gdi：离屏渲染与界面测试（--bench-draw、--render-*、--arena-test、--overlay-test），在 GDI+ 启动、数据目录解析之后调用。
// 命中某个参数时返回该模式的退出码，都没命中返回 nullopt（继续启动窗口）。新增参数按 wcscmp(argv[i], L"--xxx") 加分支，并更新 README 参数表。
static std::optional<int> run_cli_console(int argc, wchar_t** argv) {
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--filter-selftest") == 0) return run_filter_selftest();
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
        if (wcscmp(argv[i], L"--diag-leaderboard") == 0) {
            // 诊断（B-076）：排行榜候选对象 / 属性、条目字段对应与前几行，对局结算 EndDetails 原值。在游戏里打开排行榜后运行。
            // 返回 0 = 读到至少一个排行榜，2 = 没读到，1 = 读取失败
            Reader r;
            try {
                r.attach();
                for (const auto& l : r.diag_leaderboards()) printf("%s\n", l.c_str());
                Snapshot s = r.take_snapshot();
                for (const auto& b : s.boards)
                    printf("board %s (%s) rows=%zu score=%s\n", b.kind.c_str(), b.source.c_str(), b.rows.size(),
                           b.score_field.empty() ? "-" : b.score_field.c_str());
                const RankEnd& e = s.rank_end;
                printf("rank_end: supported=%d rank %d->%d stars %d->%d club %d->%d elo %d->%d season_wins %d\n", e.supported, e.old_rank,
                       e.new_rank, e.old_stars, e.new_stars, e.old_club_rank, e.new_club_rank, e.old_club_elo, e.new_club_elo, e.season_wins);
                return s.boards.empty() ? 2 : 0;
            } catch (const ReaderError& e) {
                printf("ReaderError: %s\n", e.what());
                return 1;
            }
        }
        if (wcscmp(argv[i], L"--export-report") == 0 && i + 1 < argc) {
            // 对局记录 → 可读战报（B-038）：--export-report <对局记录.jsonl> [输出.txt]；不给输出路径时打印到控制台（UTF-8）
            std::string body;
            if (!read_file(argv[i + 1], body)) { printf("cannot read %s\n", narrow(argv[i + 1]).c_str()); return 1; }
            const HistMatch m = hist_parse(body);
            if (m.schema == 0) { printf("not a match record: %s\n", narrow(argv[i + 1]).c_str()); return 1; }
            if (i + 2 < argc) {
                const bool ok = hist_write_report(m, argv[i + 2]);
                printf("export-report: %s\n", ok ? "ok" : "failed");
                return ok ? 0 : 1;
            }
            SetConsoleOutputCP(CP_UTF8);
            const std::string t = narrow(hist_report(m));
            fwrite(t.data(), 1, t.size(), stdout);
            return 0;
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
                auto is_word = [](char c) { return isalnum((unsigned char)c) || c == '_'; };
                for (size_t pos = 0; pos < cv.filters.size();) {
                    while (pos < cv.filters.size() && !is_word(cv.filters[pos])) ++pos;
                    const size_t k0 = pos;
                    while (pos < cv.filters.size() && is_word(cv.filters[pos])) ++pos;
                    if (pos == k0 || pos >= cv.filters.size() || cv.filters[pos] != '=') continue;
                    std::string k = cv.filters.substr(k0, pos - k0);
                    ++pos;
                    if (pos >= cv.filters.size()) break;
                    std::string val;
                    if (cv.filters[pos] == '[') {
                        const size_t e = cv.filters.find(']', pos + 1);
                        if (e == std::string::npos) continue;
                        val = cv.filters.substr(pos, e - pos + 1);
                        pos = e + 1;
                    } else if (cv.filters[pos] == '"') {
                        const size_t e = cv.filters.find('"', pos + 1);
                        if (e == std::string::npos) continue;
                        val = cv.filters.substr(pos, e - pos + 1);
                        pos = e + 1;
                    } else if (is_word(cv.filters[pos])) {
                        const size_t v0 = pos;
                        while (pos < cv.filters.size() && is_word(cv.filters[pos])) ++pos;
                        val = cv.filters.substr(v0, pos - v0);
                    } else continue;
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
        if (wcscmp(argv[i], L"--dump-sim-data") == 0) {
            // 模拟器导出（B-054）：卡牌类 + 核心规则类及其引用到的蓝图类的属性布局、类默认对象、函数签名与字节码 → JSON
            std::wstring path = (i + 1 < argc) ? argv[i + 1] : L"sim_data.json";
            Reader r;
            try {
                r.attach();
                std::ofstream f(path, std::ios::binary);
                if (!f) { printf("cannot write %s\n", narrow(path).c_str()); return 1; }
                r.dump_sim_data(f, {"BP_CardFunctions_C", "BP_Logic_C", "BP_GameState_Battle_C", "BP_OnlineMatch_C", "UtilityFunctions_C"});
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
                {   // 对局模式的各个来源（MatchRecorder::mode_key 的依据）
                    const char* src = ""; bool ai = false;
                    const std::string mk = MatchRecorder::mode_key(s, false, &src, &ai);
                    printf("mode=%s source=%s vs_ai=%d pvp_type=%d ai_type=%d match_type=%s match_id=%lld menu=%d "
                           "tournament_id=%d unranked=%d knockout=%s/%d arena=%d/%d\n", mk.c_str(), src, (int)ai, s.pvp_type,
                           s.ai_type, s.match_type.c_str(), s.match_id, s.game_mode, s.tournament_id, s.unranked,
                           s.knockout_status.c_str(), s.knockout_tourney, s.arena_wins, s.arena_losses);
                    printf("knockout_name=%s kind=%s\n", s.knockout_name.c_str(), MatchRecorder::knockout_kind(s.knockout_name).c_str());
                    printf("my_deck id=%lld name=%s faction=%s+%s\n", s.my_deck_id, s.my_deck_name.c_str(), s.my_deck_main.c_str(),
                           s.my_deck_ally.c_str());
                    printf("decks=%zu\n", s.decks.size());   // 我方全部套牌（出战选卡组界面的卡组按钮，不在对局时读）
                    for (const auto& d : s.decks)
                        printf("  deck id=%lld name=%s faction=%s+%s last_played=%lld code=%s\n", d.id, d.name.c_str(), d.main.c_str(),
                               d.ally.c_str(), d.last_played, d.code.c_str());
                }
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
        if (wcscmp(argv[i], L"--diag-sim-trace") == 0) {
            // 模拟器研究记录（B-054）：对局中把随机流种子、动作流原值与完整局面（含对方手牌、双方牌库顺序）写进
            // live/simtrace/<match_id>.jsonl，供离线重放定位分歧。含隐藏信息，只用于本地研究：不显示、不进 snapshot.json / 对局记录
            const int mins = (i + 1 < argc && iswdigit(argv[i + 1][0])) ? _wtoi(argv[i + 1]) : 180;
            if (g_live_dir.empty()) init_data_dirs();
            const std::wstring dir = g_live_dir + L"\\simtrace";
            CreateDirectoryW(g_live_dir.c_str(), nullptr);
            CreateDirectoryW(dir.c_str(), nullptr);
            auto js = [](const std::string& s) {
                std::string r = "\"";
                for (char c : s) { if (c == '"' || c == '\\') r += '\\'; if ((unsigned char)c >= 0x20) r += c; }
                return r + "\"";
            };
            auto kvs = [&](const std::vector<ActionKV>& v) {
                std::string r = "[";
                for (size_t k = 0; k < v.size(); ++k)
                    r += std::string(k ? "," : "") + "[" + js(v[k].name) + "," + std::to_string(v[k].value) + "," + js(v[k].text) + "]";
                return r + "]";
            };
            auto zone_js = [&](const Zone& z) {
                std::string r = "[";
                for (size_t k = 0; k < z.size(); ++k) {
                    const ZoneCard& c = z[k];
                    r += std::string(k ? "," : "") + "{\"id\":" + std::to_string(c.id) + ",\"n\":" + js(c.name) + ",\"slot\":" + std::to_string(c.slot)
                       + ",\"atk\":" + std::to_string(c.max_attack) + ",\"def\":" + std::to_string(c.max_defense)
                       + ",\"ac\":" + std::to_string(c.attack_count) + ",\"cost\":" + std::to_string(c.cost) + ",\"cb\":" + std::to_string(c.cost_buff)
                       + ",\"seen\":" + (c.seen ? "1" : "0") + ",\"rev\":" + (c.revealed ? "1" : "0") + ",\"sp\":" + std::to_string(c.spawner) + "}";
                }
                return r + "]";
            };
            Reader r;
            bool attached = false;
            std::ofstream f;
            long long cur_match = -1;
            int32_t last_seed = 0; bool have_seed = false;
            bool so_done = false;   // 本局已写静态卡库顺序（B-084）
            std::map<int32_t, std::string> act_seen;
            std::string last_state;
            const ULONGLONG t0 = GetTickCount64();
            ULONGLONG last_snap = 0;
            Snapshot s;
            printf("sim trace -> %s (%d min)\n", narrow(dir).c_str(), mins);
            fflush(stdout);
            while (GetTickCount64() - t0 < (ULONGLONG)mins * 60000) {
                try {
                    if (!attached) { r.attach(); attached = true; printf("attached pid=%u\n", r.pid_of()); fflush(stdout); }
                    const ULONGLONG now = GetTickCount64();
                    const bool snap_due = now - last_snap >= POLL_MS;
                    if (snap_due) { s = r.take_snapshot(); last_snap = now; }
                    if (s.local_side < 0 || s.match_id <= 0) {
                        if (f.is_open()) { f.close(); printf("match %lld closed\n", cur_match); fflush(stdout); }
                        cur_match = -1; Sleep(500); continue;
                    }
                    if (s.match_id != cur_match) {
                        if (f.is_open()) f.close();
                        cur_match = s.match_id; have_seed = false; so_done = false; act_seen.clear(); last_state.clear();
                        const std::wstring path = dir + L"\\" + std::to_wstring(cur_match) + L".jsonl";
                        f.open(path, std::ios::binary | std::ios::app);
                        f << "{\"t\":" << (now - t0) << ",\"ev\":\"header\",\"match_id\":" << cur_match << ",\"local_side\":" << s.local_side
                          << ",\"game_build\":" << js(s.exe_digest.substr(0, 16)) << ",\"match_type\":" << js(s.match_type)
                          << ",\"unix_ms\":" << (long long)time(nullptr) * 1000 << ",\"session\":" << r.sim_session_json() << ",\"server_config\":" << r.sim_config_json() << "}\n";
                        printf("match %lld -> %s\n", cur_match, narrow(path).c_str()); fflush(stdout);
                    }
                    if (!so_done && s.static_order) {   // 静态卡库顺序（B-084）：开局后读到一次就写
                        f << "{\"t\":" << (now - t0) << ",\"ev\":\"static_order\",\"hash\":" << js(s.static_order_hash) << ",\"names\":" << *s.static_order << "}\n";
                        so_done = true;
                    }
                    int32_t init = 0, seed = 0;
                    if (r.read_card_rng(cur_match, init, seed) && (!have_seed || seed != last_seed)) {
                        f << "{\"t\":" << (now - t0) << ",\"ev\":\"rng\",\"init\":" << init << ",\"seed\":" << seed << "}\n";
                        last_seed = seed; have_seed = true;
                    }
                    if (snap_due) {
                        for (const MatchAction& a : s.actions) {
                            std::string line = "{\"idx\":" + std::to_string(a.idx) + ",\"aid\":" + std::to_string(a.action_id) + ",\"type\":" + js(a.type)
                                             + ",\"player\":" + std::to_string(a.player) + ",\"data\":" + kvs(a.data) + ",\"subs\":[";
                            for (size_t k = 0; k < a.subs.size(); ++k) line += std::string(k ? "," : "") + "[" + js(a.subs[k].name) + "," + kvs(a.subs[k].values) + "]";
                            line += "]}";
                            auto it = act_seen.find(a.idx);
                            if (it != act_seen.end() && it->second == line) continue;
                            act_seen[a.idx] = line;
                            f << "{\"t\":" << (now - t0) << ",\"ev\":\"action\",\"seed\":" << seed << ",\"a\":" << line << "}\n";
                        }
                        std::string st = "\"turn\":" + std::to_string(s.turn) + ",\"finished\":" + (s.finished ? "1" : "0")
                                       + ",\"deck_l\":" + zone_js(s.deck_ids_left) + ",\"deck_r\":" + zone_js(s.deck_ids_right) + ",\"zones\":[";
                        for (int sd = 0; sd < 2; ++sd) {
                            st += std::string(sd ? "," : "") + "[";
                            for (int z = 0; z < 8; ++z) st += std::string(z ? "," : "") + zone_js(s.zones[sd][z]);
                            st += "]";
                        }
                        st += "],\"dmg\":[";
                        for (size_t k = 0; k < s.damage.size(); ++k) {
                            const DamageEntry& d = s.damage[k];
                            st += std::string(k ? "," : "") + "[" + std::to_string(d.id) + "," + std::to_string(d.amount) + "," + (d.heal ? "1" : "0") + ","
                                + std::to_string(d.new_value) + "," + std::to_string(d.attacker) + "]";
                        }
                        st += "],\"fatigue\":[" + std::to_string(s.fatigue[0]) + "," + std::to_string(s.fatigue[1]) + "],\"winner\":" + std::to_string(s.winner_side);
                        if (st != last_state) {
                            f << "{\"t\":" << (now - t0) << ",\"ev\":\"state\",\"seed\":" << seed << "," << st << "}\n";
                            last_state = st;
                        }
                        f.flush();
                    }
                } catch (const ReaderError& e) {
                    const bool alive = attached && r.process_alive();
                    if (!alive) { attached = false; r.detach(); printf("detached: %s\n", e.what()); fflush(stdout); Sleep(3000); }
                }
                Sleep(50);
            }
            return 0;
        }
        if (wcscmp(argv[i], L"--diag-poll") == 0) {
            // 按记牌器的节奏（250ms）连续取快照 N 秒（默认 180）：打印每次读取出错 / 重连与耗时，每 10 秒一行状态（查周期性断开用）
            const int secs = (i + 1 < argc && iswdigit(argv[i + 1][0])) ? _wtoi(argv[i + 1]) : 180;
            Reader r;
            bool attached = false;
            int frames = 0, errors = 0, unstable = 0;
            const ULONGLONG t0 = GetTickCount64();
            ULONGLONG last_status = 0;
            while (GetTickCount64() - t0 < (ULONGLONG)secs * 1000) {
                const double t = (GetTickCount64() - t0) / 1000.0;
                try {
                    if (!attached) {
                        const ULONGLONG a0 = GetTickCount64();
                        r.attach(); attached = true;
                        printf("%7.2f attach %.2fs\n", t, (GetTickCount64() - a0) / 1000.0);
                    }
                    const ULONGLONG f0 = GetTickCount64();
                    TrackerView v = make_tracker_view(r.take_snapshot());
                    ++frames;
                    if (!v.s.stable) ++unstable;
                    const ULONGLONG ms = GetTickCount64() - f0;
                    if (ms > 1000) printf("%7.2f slow frame %llums\n", t, (unsigned long long)ms);
                    if (GetTickCount64() - last_status >= 10000) {
                        last_status = GetTickCount64();
                        printf("%7.2f frames=%d errors=%d unstable=%d in_match=%d turn=%d read_err=%s\n", t, frames, errors, unstable,
                               (int)v.in_match, v.s.turn, r.last_read_error().c_str());
                    }
                } catch (const ReaderError& e) {
                    ++errors;
                    const bool alive = attached && r.process_alive();
                    printf("%7.2f ReaderError: %s%s\n", t, e.what(), alive ? " (process alive, kept attached)" : "");
                    if (!alive) { attached = false; r.detach(); }
                }
                fflush(stdout);
                Sleep(POLL_MS);
            }
            printf("done frames=%d errors=%d unstable=%d\n", frames, errors, unstable);
            return 0;
        }
    }
    return std::nullopt;
}

static std::optional<int> run_cli_gdi(int argc, wchar_t** argv) {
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
            // history[:序号[@偏移]]：对局记录页（读 live\matches 里的真实记录），选中列表里第几局（从 0 起，默认最新一局）；
            // @偏移 = 详细记录面板向下滚动多少（逻辑像素）
            float hist_off = 0;
            if (i + 3 < argc && wcsncmp(argv[i + 3], L"history", 7) == 0) {
                g_page = PAGE_HISTORY;
                hist_scan(true);
                const size_t k = argv[i + 3][7] == L':' ? (size_t)_wtoi(argv[i + 3] + 8) : 0;
                if (k < g_hist.size()) g_hist_sel = g_hist[k].file;
                if (const wchar_t* at = wcschr(argv[i + 3], L'@')) hist_off = (float)_wtof(at + 1);
            }
            // draft[-demo][:序号[#轮]]：选牌记录页（读 live\drafts；-demo 用合成的一轮选牌，不读目录），选中第几轮记录、看第几轮（从 0 起）
            if (i + 3 < argc && wcsncmp(argv[i + 3], L"draft", 5) == 0) {
                g_page = PAGE_DRAFT;
                const wchar_t* q = argv[i + 3] + 5;
                if (!wcsncmp(q, L"-demo", 5)) {
                    q += 5;
                    g_draft_scan_on = false;
                    g_drafts = {demo_draft_run(30), demo_draft_run(41)};
                    g_drafts[1].file = L"20261117-210000.jsonl"; g_drafts[1].start = "2026-11-17T21:00:00";
                    g_draft_sel = g_drafts[0].file;
                } else draft_scan(true);
                if (*q == L':') {
                    const size_t k = (size_t)_wtoi(q + 1);
                    if (k < g_drafts.size()) g_draft_sel = g_drafts[k].file;
                    if (const wchar_t* h = wcschr(q, L'#')) g_draft_round = _wtoi(h + 1);
                }
            }
            // oppdeck[-demo][:序号]：对手卡组页（读 live\opp_decks.json；-demo 用合成的两套对手卡组并把第一套设为当前对手，不读写文件），选中第几套
            if (i + 3 < argc && wcsncmp(argv[i + 3], L"oppdeck", 7) == 0) {
                g_page = PAGE_OPPDECK;
                const wchar_t* q = argv[i + 3] + 7;
                oppdeck_load();
                if (!wcsncmp(q, L"-demo", 5)) {
                    q += 5;
                    g_oppdeck_persist = false;
                    { std::lock_guard<std::mutex> lk(g_opp.mtx); g_opp.decks.clear(); g_opp.actives.clear(); g_opp.next_id = 1; g_opp.loaded = true; }
                    std::wstring err;
                    const int a = oppdeck_add(narrow(L"德苏快攻"), oppdeck_demo_code("%%14|", 39, 0), err);
                    oppdeck_add_variant(a, narrow(L"带虎式"), oppdeck_demo_code("%%14|", 39, 3), err);
                    const int b = oppdeck_add(narrow(L"苏美控制"), oppdeck_demo_code("%%45|", 39, 6), err);
                    oppdeck_add_active(a);
                    oppdeck_add_active(b);
                    g_od_sel = a ? a : g_od_sel;
                }
                if (*q == L':') {
                    const auto all = oppdeck_all();
                    const size_t k = (size_t)_wtoi(q + 1);
                    if (k < all.size()) g_od_sel = all[k].id;
                }
            }
            // stats[-demo][:页签]：统计页（读 live\matches 与 live\leaderboards；-demo 用合成的排行榜），页签 = 排行榜下的第几个
            if (i + 3 < argc && wcsncmp(argv[i + 3], L"stats", 5) == 0) {
                g_page = PAGE_STATS;
                const wchar_t* q = argv[i + 3] + 5;
                hist_scan(true);
                if (!wcsncmp(q, L"-demo", 5)) {
                    q += 5;
                    g_boards_scan_on = false;
                    g_boards.clear();
                    BoardFile f; f.kind = "ladder";
                    for (int snap = 0; snap < 2; ++snap) {
                        BoardSnap s; s.ms = 1763420000000LL + snap * 3600000LL; s.iso = snap ? "2026-11-18T10:00:00" : "2026-11-18T09:00:00";
                        s.b.kind = "ladder"; s.b.score_field = "elo";
                        for (int k = 0; k < 40; ++k) {
                            LeaderRow r; r.rank = k + 1;
                            const int who = snap ? (k == 2 ? 5 : k == 5 ? 2 : k == 39 ? 77 : k) : k;
                            r.name = "Commander_" + std::to_string(who + 1); r.score = 2400 - k * 7; r.wins = 300 - k * 3;
                            s.b.rows.push_back(r);
                        }
                        f.snaps.push_back(s);
                    }
                    g_boards.push_back(f);
                } else board_scan(true);
                if (*q == L':') g_st_board = _wtoi(q + 1);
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
            if (hist_off > 0) { g_scroll[PNL_HIST_LOG].off = hist_off; draw(mem, rc); }   // 第一遍量出内容高度后才能滚动
            Gdiplus::Bitmap png(pw, ph, pw * 4, PixelFormat32bppRGB, (BYTE*)bits);
            bool ok = save_png(png, out);
            printf("render-png: %s (%dx%d)\n", ok ? "ok" : "failed", pw, ph);
            return ok ? 0 : 1;
        }

    // --render-overlay-png <out.png> [宽] [高] [default|custom|detail|detail-hand|mini|draft]：离屏渲染游戏内悬浮窗
    //   （draft：竞技场选牌界面，不在对局，只有选牌提示 A / B / C 与状态条）
    //   （oppdeck：对手卡组窗，B-089）（detail / detail-hand：模拟点击对方牌库最后一行 / 手牌条最后一个卡位，打开卡牌详情窗）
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
            if (state == L"oppdeck") {                                      // 对手卡组（B-089）：演示卡组设为当前对手，其中几张已在演示对局里出现
                g_oppdeck_persist = false;
                { std::lock_guard<std::mutex> lk(g_opp.mtx); g_opp.loaded = true; }
                std::wstring e;
                const int odid = oppdeck_add("", oppdeck_demo_code("%%14|", 36), e);   // 德国 + 苏联，与演示对手的国家一致
                std::lock_guard<std::mutex> lk(g_app.mtx);
                std::lock_guard<std::mutex> lk2(g_opp.mtx);
                if (!g_opp.decks[odid].variants.empty())
                    for (const auto& g : g_app.tracker.opp_groups)
                        if (!is_hq_card(g.name) && !g.name.empty()) g_opp.decks[odid].variants[0].cards[g.name] += 1;
                g_opp.actives.clear();
                g_opp.actives.insert(odid);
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
            check(g_ar_list.size() == ar_cards().size() && ar_cards().size() > 700, "list: whole draft pool shown");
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
                check(press(BTN_HI_PERIOD0 + HP_TODAY) && g_hist_period == HP_TODAY && g_hist_sel.empty()
                      && press(BTN_HI_PERIOD0 + HP_ALL) && g_hist_period == HP_ALL && g_hist_sel == g_hist[0].file,
                      "history: time filter chips (old records hidden under 'today', first match reselected after 'all time')");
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
            for (auto& p : g_ov) { p.fx = p.fy = p.fh = -1; p.scroll = 0; p.enabled = true; p.minimized = false; p.dock = 0; p.tucked = false; p.away = 0; }   // 忽略已保存的布局、开关与贴边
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
                    || (w == OVP_COVERT && !g_ov_data.covert.relevant) || (w == OVP_OPPDECK && !g_ov_data.od.active)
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
                const OvWin& cv = g_ov[OVP_COVERT];
                check(g_ov_data.covert.relevant && g_ov_data.covert.units.size() == 1 && cv.shown && cv.rc.right <= od.rc.left
                      && cv.rc.top >= cm.rc.bottom && go.rc.top >= cv.rc.bottom && cv.rc.bottom <= G.bottom,
                      "covert: own window in the opp column, under the counter hint, above the grave");
                // 对手卡组（B-089）：指定当前对手后出现在对方那一列（隐蔽窗下、坟场上），取消后隐藏
                {
                    g_oppdeck_persist = false;
                    { std::lock_guard<std::mutex> lk(g_opp.mtx); g_opp.loaded = true; }
                    std::wstring e;
                    const int odid = oppdeck_add("", oppdeck_demo_code("%%43|", 39), e);
                    oppdeck_set_active(odid);
                    overlay_tick(true); pump(6);
                    const OvWin& ow = g_ov[OVP_OPPDECK];
                    check(odid > 0 && g_ov_data.od.active && g_ov_data.od.total == 39 && ow.shown && ow.rc.right <= od.rc.left
                          && ow.rc.top >= cv.rc.bottom && go.rc.top >= ow.rc.bottom && ow.rc.bottom <= G.bottom,
                          "opp deck import: own window in the opp column, under covert, above the grave");
                    oppdeck_set_active(0);
                    overlay_tick(true); pump(6);
                    check(!g_ov_data.od.active && !IsWindowVisible(ow.hwnd), "opp deck import: hidden again once no opponent is set");
                }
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
            // 5d) 贴边自动隐藏：拖到左 / 右边缘松手 → 贴边；鼠标离开一会儿 → 收成边缘细条；鼠标移到细条 → 弹出；
            //     拖离边缘 → 不再贴边；双击复位 → 不贴边（用假鼠标位置，不动真实鼠标）
            {
                g_ov_detail.clear();
                overlay_tick(false);
                g_ov_cur_fake = true;
                const POINT center{(G.left + G.right) / 2, (G.top + G.bottom) / 2};
                auto at = [&](const RECT& r) { return POINT{(r.left + r.right) / 2, (r.top + r.bottom) / 2}; };
                auto drag_by = [&](int id, int dx) {
                    g_ov_cur = at(g_ov[id].rc);            // 先移上去（收起的细条会弹出），再拖标题
                    overlay_tick(false);
                    send(id, WM_LBUTTONDOWN, gx, gy);
                    send(id, WM_MOUSEMOVE, gx + dx, gy);
                    send(id, WM_LBUTTONUP, gx + dx, gy);
                    pump(2);
                };
                for (int id : {OVP_MY, OVP_OPP}) {
                    OvWin& p = g_ov[id];
                    const bool left = id == OVP_MY;
                    const int side = left ? -1 : 1;
                    const LONG h0 = H(p.rc), w0 = W(p.rc);
                    const char* nm = left ? "left" : "right";
                    char what[160];
                    drag_by(id, side * 5000);
                    snprintf(what, sizeof what, "dock %s: drag to the edge -> sticks to it, still open", nm);
                    check(p.dock == side && !p.tucked && (left ? p.rc.left == G.left : p.rc.right == G.right) && std::abs(W(p.rc) - w0) <= 1, what);
                    g_ov_cur = center;
                    overlay_tick(false);
                    check(!p.tucked, "dock: mouse just left -> not tucked yet");
                    Sleep(ov::TUCK_DELAY + 60);
                    overlay_tick(false);
                    pump(1);
                    snprintf(what, sizeof what, "dock %s: mouse away -> tucked to a thin strip at the edge", nm);
                    check(p.tucked && p.shown && std::abs(W(p.rc) - lround(ov::TUCK_W * k)) <= 1 && H(p.rc) == h0
                          && (left ? p.rc.left == G.left : p.rc.right == G.right) && p.clicks.empty(), what);
                    g_ov_cur = POINT{left ? G.left : G.right - 1, (p.rc.top + p.rc.bottom) / 2};
                    overlay_tick(false);
                    snprintf(what, sizeof what, "dock %s: mouse to the edge -> pops out", nm);
                    check(!p.tucked && std::abs(W(p.rc) - w0) <= 1 && (left ? p.rc.left == G.left : p.rc.right == G.right), what);
                }
                drag_by(OVP_MY, 300);
                g_ov_cur = center;
                Sleep(ov::TUCK_DELAY + 60);
                overlay_tick(false);
                check(my.dock == 0 && !my.tucked && my.rc.left > G.left + 200, "dock: drag away from the edge -> no longer docked");
                g_ov_cur = at(opp.rc);                     // 移上去弹出，再双击标题
                overlay_tick(false);
                send(OVP_OPP, WM_LBUTTONDBLCLK, gx, gy);
                pump(2);
                check(opp.dock == 0 && !opp.tucked && std::abs(G.right - opp.rc.right - margin) <= 1, "dock: double-click reset -> undocked, default place");
                send(OVP_MY, WM_LBUTTONDBLCLK, gx, gy);
                pump(2);
                g_ov_cur_fake = false;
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
    return std::nullopt;
}
