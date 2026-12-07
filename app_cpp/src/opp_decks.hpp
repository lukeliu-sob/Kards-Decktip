// app_cpp/src/opp_decks.hpp — 对手卡组（B-089 / B-090）
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
//
// 存下对手的卡组代码（界面线程写），每套卡组可含多个变种，可勾选一套或多套作为备选；
// 对局里悬浮窗 OVP_OPPDECK 按公开信息（对手主国、已出盟国牌及已公开的开局套牌）筛选，
// 只剩唯一候选时提示该卡组 / 变种本局还没用过的牌。不涉及读取层的隐藏信息。
// 默认对局结束后自动清除备选（开启“对局后保留备选”后保留，便于天梯多局使用）；存下来的卡组始终保留。
#pragma once

// ---- opp deck book
struct OppVariant {
    std::string label;                     // 变种名（可空，界面显示“变种 1”等）
    std::string code;                      // 游戏卡组代码
    std::map<std::string, int> cards;      // 内部卡名 → 张数（只含主卡组）
    int unknown = 0;                       // 代码里认不出的牌数（import_ids 里没有）
};
struct OppDeck {
    int id = 0;
    std::string name;                      // 名称（没填时用“主国 + 盟国 · N 张”）
    std::string main, ally;                // 主国 / 盟国（kNationKeys；盟国可空；同套卡组各变种一致）
    std::vector<OppVariant> variants;      // 至少 1 个变种（[0] 为主变种）
    long long added = 0;                   // 添加时刻（unix ms）
};
struct OppDeckBook {
    std::mutex mtx;
    std::map<int, OppDeck> decks;          // id 升序 = 添加顺序
    int next_id = 1;
    std::set<int> actives;                 // 备选对手卡组 id 集合（空 = 未选，1 套 = 单选，多套 = 多选备选）
    bool keep_after_match = false;         // true：对局结束后保留备选（天梯用）；false：对局结束后自动清除
    uint64_t ver = 0;                      // 任意变更递增（供 UI 线程感知轮询线程的清除）
    bool live = false;                     // 轮询线程：本局进行中（见过在对局、未结束的帧），对局结束 / 离开后复位
    int away = 0;                          // 轮询线程：live 时连续不在对局的帧数（OPPDECK_AWAY_FRAMES）
    bool loaded = false, dirty = false;
};
// 对局进行中连续这么多帧（250ms 一帧）读不到对局才当作已离开（没读到结束就退出的对局）；
// 偶发一两帧读不到 / 重连加载不算对局结束
static const int OPPDECK_AWAY_FRAMES = 120;
static std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return std::string();
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}
static int oppdeck_variant_total(const OppVariant& v) {
    int n = 0;
    for (const auto& [c, k] : v.cards) n += k;
    return n;
}
static bool g_oppdeck_persist = true;       // false：演示 / 自检，不读写 opp_decks.json
static OppDeckBook g_opp;                   // 界面线程写卡组；轮询线程只改 actives / live / away。各自持 mtx

// 游戏卡组代码 → 国家与牌。格式同 deck_code（%%主国盟国|1 张;2 张;3 张;4 张），只取主卡组。
// 返回 false = 不是卡组代码；err 写原因（界面文字）
static bool oppdeck_parse(const std::string& code, std::string& main_key, std::string& ally_key,
                          std::map<std::string, int>& cards, int& unknown, std::wstring& err) {
    main_key.clear(); ally_key.clear(); cards.clear(); unknown = 0; err.clear();
    std::string c = trim(code);
    if (c.empty()) { err = L"卡组代码是空的"; return false; }
    if (c.size() < 7 || c[0] != '%' || c[1] != '%' || c.find('|') == std::string::npos) { err = L"这不是卡组代码（应以 %% 开头）"; return false; }
    auto nation = [](char ch) -> std::string {
        if (ch >= '1' && ch <= '9') return kNationKeys[ch - '0'];
        return ch == 'a' ? kNationKeys[10] : std::string();
    };
    main_key = nation(c[2]); ally_key = nation(c[3]);
    if (main_key.empty()) { err = L"认不出主国"; return false; }
    const auto ids = deck_code_cards(c);
    if (ids.empty()) { err = L"代码里没有牌"; return false; }
    for (const auto& [id, n] : ids) {
        const ImportId* found = nullptr;
        for (size_t k = 0; k < kImportIdsCount && !found; ++k) if (id == kImportIds[k].code) found = &kImportIds[k];
        if (!found) { ++unknown; continue; }
        cards[found->id] += n;
    }
    if (cards.empty()) { err = L"代码里的牌都认不出"; return false; }
    return true;
}

// 演示 / 自检用的一副卡组代码（B-089 / B-090）：从卡组代码标识表里从 skip 起顺次取 n 张非总部卡，
// 每 5 张有一张是 2 张（总数按 n 张牌计）
static std::string oppdeck_demo_code(const std::string& head, int n, int skip = 0) {
    std::string g[5];
    int left = n, rank = 0, skipped = 0;
    for (size_t k = 0; k < kImportIdsCount && left > 0; ++k) {
        const ImportId& m = kImportIds[k];
        if (strncmp(m.id, "card_location_", 14) == 0) continue;
        if (skipped < skip) { ++skipped; continue; }
        const int copies = (rank % 5 == 4 && left >= 2) ? 2 : 1;
        g[copies] += m.code;
        left -= copies; ++rank;
    }
    return head + g[1] + ";" + g[2] + ";" + g[3] + ";" + g[4];
}

// ---- persistence
static std::wstring oppdeck_path() { return g_live_dir + L"\\opp_decks.json"; }
// 启动后由轮询线程（oppdeck_poll）第一次调用；界面线程进页面 / 添加时也会调用，只读一次。演示 / 自检不读文件
// 兼容 schema 1（单 active、单 code）与 schema 2（多 actives、keep、variants）
static void oppdeck_load() {
    {
        std::lock_guard<std::mutex> lk(g_opp.mtx);
        if (g_opp.loaded) return;
        g_opp.loaded = true;
        if (!g_oppdeck_persist) return;
    }
    std::string body, err;
    JVal root;
    if (!read_file(oppdeck_path(), body) || !json_parse(body, root, err)) return;
    auto str = [](const JVal& o, const char* k) { const JVal* x = o.get(k); return x && x->t == JVal::STR ? x->s : std::string(); };
    auto num = [](const JVal& o, const char* k, double d) { const JVal* x = o.get(k); return x && x->t == JVal::NUM ? x->n : d; };
    auto boo = [](const JVal& o, const char* k, bool d) { const JVal* x = o.get(k); return x && x->t == JVal::BOOL ? x->b : d; };
    const JVal* arr = root.get("decks");
    std::vector<OppDeck> in;
    if (arr && arr->t == JVal::ARR)
        for (const auto& e : arr->items) {
            OppDeck d;
            d.id = (int)num(e, "id", 0);
            if (d.id <= 0) continue;
            d.name = str(e, "name");
            d.added = _atoi64(str(e, "added").c_str());
            const JVal* vars = e.get("variants");
            if (vars && vars->t == JVal::ARR && !vars->items.empty()) {
                for (const auto& ve : vars->items) {
                    OppVariant v;
                    v.label = trim(str(ve, "label"));
                    v.code = trim(str(ve, "code"));
                    std::string mk, ak; std::wstring perr;
                    if (!oppdeck_parse(v.code, mk, ak, v.cards, v.unknown, perr)) continue;
                    if (d.variants.empty()) { d.main = mk; d.ally = ak; }
                    else if (mk != d.main || ak != d.ally) continue;
                    d.variants.push_back(std::move(v));
                }
            } else {
                OppVariant v;
                v.code = trim(str(e, "code"));
                std::wstring perr;
                if (oppdeck_parse(v.code, d.main, d.ally, v.cards, v.unknown, perr))
                    d.variants.push_back(std::move(v));
            }
            if (d.variants.empty()) continue;
            in.push_back(std::move(d));
        }
    std::set<int> act_in;
    if (const JVal* a = root.get("actives"); a && a->t == JVal::ARR) {
        for (const auto& x : a->items) if (x.t == JVal::NUM && (int)x.n > 0) act_in.insert((int)x.n);
    } else {
        const int active = (int)num(root, "active", 0);
        if (active > 0) act_in.insert(active);
    }
    const bool keep = boo(root, "keep", false);
    std::lock_guard<std::mutex> lk(g_opp.mtx);
    for (auto& d : in) {
        g_opp.decks[d.id] = std::move(d);
        g_opp.next_id = std::max(g_opp.next_id, d.id + 1);
    }
    g_opp.actives.clear();
    for (int id : act_in) if (g_opp.decks.count(id)) g_opp.actives.insert(id);
    g_opp.keep_after_match = keep;
    g_opp.dirty = false;
    ++g_opp.ver;
}
// 界面线程和轮询线程都会调用：拼内容和写文件都在锁内，免得旧内容晚于新内容落盘
static void oppdeck_save() {
    std::ostringstream o;
    std::lock_guard<std::mutex> lk(g_opp.mtx);
    {
        if (!g_opp.dirty || !g_opp.loaded || !g_oppdeck_persist) return;
        g_opp.dirty = false;
        o << "{\"schema\":2,\"keep\":" << (g_opp.keep_after_match ? "true" : "false") << ",\"actives\":[";
        bool fa = true;
        for (int id : g_opp.actives) { o << (fa ? "" : ",") << id; fa = false; }
        o << "],\"decks\":[";
        bool first = true;
        for (const auto& [id, d] : g_opp.decks) {
            o << (first ? "\n" : ",\n") << "{\"id\":" << d.id << ",\"name\":\"" << MatchRecorder::esc(d.name)
              << "\",\"added\":\"" << d.added << "\",\"variants\":[";
            for (size_t k = 0; k < d.variants.size(); ++k) {
                const OppVariant& v = d.variants[k];
                o << (k ? "," : "") << "{\"label\":\"" << MatchRecorder::esc(v.label)
                  << "\",\"code\":\"" << MatchRecorder::esc(v.code) << "\"}";
            }
            o << "]}";
            first = false;
        }
        o << "\n]}\n";
    }
    CreateDirectoryW(g_live_dir.c_str(), nullptr);
    write_file_atomic(oppdeck_path(), o.str());
}

// ---- 编辑（界面线程；默认名称 oppdeck_default_name 在 page_oppdeck.hpp）
// 添加卡组：同一份代码（牌表与国家完全一致）已经存过时不重复添加，直接返回那一套的 id。失败返回 0，err 写原因
static int oppdeck_add(std::string name, const std::string& code, std::wstring& err) {
    oppdeck_load();
    OppDeck d;
    OppVariant v;
    if (!oppdeck_parse(code, d.main, d.ally, v.cards, v.unknown, err)) return 0;
    name = trim(name);
    v.code = trim(code);
    std::lock_guard<std::mutex> lk(g_opp.mtx);
    for (const auto& [id, x] : g_opp.decks)
        if (x.main == d.main && x.ally == d.ally)
            for (const auto& xv : x.variants)
                if (xv.code == v.code || xv.cards == v.cards) return id;
    d.id = g_opp.next_id++;
    d.name = name;
    d.variants.push_back(std::move(v));
    d.added = unix_ms();
    g_opp.decks[d.id] = std::move(d);
    g_opp.dirty = true;
    ++g_opp.ver;
    return g_opp.next_id - 1;
}
// 给已有卡组添加一个变种：主国与盟国必须与该卡组一致；已有同牌表变种时直接返回该变种下标。失败返回 -1，err 写原因
static int oppdeck_add_variant(int deck_id, std::string label, const std::string& code, std::wstring& err) {
    oppdeck_load();
    std::string mk, ak;
    OppVariant v;
    if (!oppdeck_parse(code, mk, ak, v.cards, v.unknown, err)) return -1;
    v.label = trim(label);
    v.code = trim(code);
    std::lock_guard<std::mutex> lk(g_opp.mtx);
    auto it = g_opp.decks.find(deck_id);
    if (it == g_opp.decks.end()) { err = L"请先从左侧选一套卡组"; return -1; }
    OppDeck& d = it->second;
    if (mk != d.main || ak != d.ally) { err = L"变种的主国和盟国需要与当前卡组一致"; return -1; }
    for (size_t k = 0; k < d.variants.size(); ++k)
        if (d.variants[k].code == v.code || d.variants[k].cards == v.cards) return (int)k;
    d.variants.push_back(std::move(v));
    g_opp.dirty = true;
    ++g_opp.ver;
    return (int)d.variants.size() - 1;
}
// 删除指定变种（至少保留 1 个变种）
static bool oppdeck_remove_variant(int deck_id, int var_idx) {
    bool ok = false;
    {
        std::lock_guard<std::mutex> lk(g_opp.mtx);
        auto it = g_opp.decks.find(deck_id);
        if (it != g_opp.decks.end() && it->second.variants.size() > 1
            && var_idx >= 0 && var_idx < (int)it->second.variants.size()) {
            it->second.variants.erase(it->second.variants.begin() + var_idx);
            g_opp.dirty = true;
            ++g_opp.ver;
            ok = true;
        }
    }
    if (ok) oppdeck_save();
    return ok;
}
static void oppdeck_remove(int id) {
    {
        std::lock_guard<std::mutex> lk(g_opp.mtx);
        if (!g_opp.decks.erase(id)) return;
        g_opp.actives.erase(id);
        g_opp.dirty = true;
        ++g_opp.ver;
    }
    oppdeck_save();
}
// 设为唯一备选（id == 0 清空；兼容单选调用）
static void oppdeck_set_active(int id) {
    {
        std::lock_guard<std::mutex> lk(g_opp.mtx);
        if (id && !g_opp.decks.count(id)) return;
        g_opp.actives.clear();
        if (id) g_opp.actives.insert(id);
        g_opp.dirty = true;
        ++g_opp.ver;
    }
    oppdeck_save();
}
static void oppdeck_add_active(int id) {
    {
        std::lock_guard<std::mutex> lk(g_opp.mtx);
        if (!id || !g_opp.decks.count(id)) return;
        if (!g_opp.actives.insert(id).second) return;
        g_opp.dirty = true;
        ++g_opp.ver;
    }
    oppdeck_save();
}
static void oppdeck_toggle_active(int id) {
    {
        std::lock_guard<std::mutex> lk(g_opp.mtx);
        if (!id || !g_opp.decks.count(id)) return;
        if (!g_opp.actives.erase(id)) g_opp.actives.insert(id);
        g_opp.dirty = true;
        ++g_opp.ver;
    }
    oppdeck_save();
}
static void oppdeck_clear_actives() {
    {
        std::lock_guard<std::mutex> lk(g_opp.mtx);
        if (g_opp.actives.empty()) return;
        g_opp.actives.clear();
        g_opp.dirty = true;
        ++g_opp.ver;
    }
    oppdeck_save();
}
static void oppdeck_set_keep(bool keep) {
    {
        std::lock_guard<std::mutex> lk(g_opp.mtx);
        if (g_opp.keep_after_match == keep) return;
        g_opp.keep_after_match = keep;
        g_opp.dirty = true;
        ++g_opp.ver;
    }
    oppdeck_save();
}
static bool oppdeck_keep() { std::lock_guard<std::mutex> lk(g_opp.mtx); return g_opp.keep_after_match; }
static std::vector<OppDeck> oppdeck_all() {          // id 升序（拷贝，界面线程用）
    oppdeck_load();
    std::lock_guard<std::mutex> lk(g_opp.mtx);
    std::vector<OppDeck> out;
    for (const auto& [id, d] : g_opp.decks) out.push_back(d);
    return out;
}
static std::set<int> oppdeck_active_ids() { std::lock_guard<std::mutex> lk(g_opp.mtx); return g_opp.actives; }
static int oppdeck_active_id() { std::lock_guard<std::mutex> lk(g_opp.mtx); return g_opp.actives.size() == 1 ? *g_opp.actives.begin() : 0; }
static uint64_t oppdeck_ver() { std::lock_guard<std::mutex> lk(g_opp.mtx); return g_opp.ver; }
// 轮询线程（持 g_app.mtx）：第一次调用时读卡组文件；本局读到结束（Snapshot.finished）时清除备选（未开启“对局后保留备选”时）。
// 没读到结束就离开对局的，连续 OPPDECK_AWAY_FRAMES 帧不在对局才清除——偶发一帧读不到对局不会误清。
// 结果画面里新指定的备选保留到下一局（只在“进行中 → 结束”时清一次）
static void oppdeck_poll(const TrackerView& v) {
    oppdeck_load();
    bool save = false;
    {
        std::lock_guard<std::mutex> lk(g_opp.mtx);
        bool clear = false;
        if (v.in_match && !v.s.finished) { g_opp.live = true; g_opp.away = 0; }
        else if (g_opp.live && v.in_match) { clear = true; g_opp.live = false; }                 // 对局结束
        else if (g_opp.live && ++g_opp.away >= OPPDECK_AWAY_FRAMES) { clear = true; g_opp.live = false; g_opp.away = 0; }
        if (clear && !g_opp.keep_after_match && !g_opp.actives.empty()) {
            g_opp.actives.clear();
            g_opp.dirty = true;
            ++g_opp.ver;
            save = true;
        }
    }
    if (save) oppdeck_save();
}
