// app_cpp/src/opp_decks.hpp — 对手卡组（B-089）
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
//
// 赛前把对手的卡组代码存进来（界面线程写），指定一套为“当前对手”；对局里悬浮窗 OVP_OPPDECK 列出这套卡组里
// 本局还没用过的牌。内容全部来自玩家自己提供的卡组代码 + 已过滤的 TrackerView / MatchTracker，
// 不涉及读取层的隐藏信息。对局结束后“当前对手”自动清除，存下来的卡组保留。
#pragma once

// ---- opp deck book
struct OppDeck {
    int id = 0;
    std::string name;                      // 名称（没填时用“主国 + 盟国 · N 张”）
    std::string main, ally;                // 主国 / 盟国（kNationKeys；盟国可空）
    std::string code;                      // 游戏卡组代码
    std::map<std::string, int> cards;      // 内部卡名 → 张数（只含主卡组）
    int unknown = 0;                       // 代码里认不出的牌数（import_ids 里没有）
    long long added = 0;                   // 添加时刻（unix ms）
};
struct OppDeckBook {
    std::mutex mtx;
    std::map<int, OppDeck> decks;          // id 升序 = 添加顺序
    int next_id = 1;
    int active = 0;                        // 当前对手（对局结束后轮询线程清掉）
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
static bool g_oppdeck_persist = true;       // false：演示 / 自检，不读写 opp_decks.json
static OppDeckBook g_opp;                  // 界面线程写卡组；轮询线程只改 active / in_match。各自持 mtx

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

// 演示 / 自检用的一副卡组代码（B-089 的界面预览）：从卡组代码标识表里顺次取 n 张非总部卡，每 5 张有一张是 2 张（总数按 n 张牌计）
static std::string oppdeck_demo_code(const std::string& head, int n) {
    std::string g[5];
    int left = n, rank = 0;
    for (size_t k = 0; k < kImportIdsCount && left > 0; ++k) {
        const ImportId& m = kImportIds[k];
        if (strncmp(m.id, "card_location_", 14) == 0) continue;
        const int copies = (rank % 5 == 4 && left >= 2) ? 2 : 1;
        g[copies] += m.code;
        left -= copies; ++rank;
    }
    return head + g[1] + ";" + g[2] + ";" + g[3] + ";" + g[4];
}

// ---- persistence
static std::wstring oppdeck_path() { return g_live_dir + L"\\opp_decks.json"; }
// 启动后由轮询线程（oppdeck_poll）第一次调用；界面线程进页面 / 添加时也会调用，只读一次。演示 / 自检不读文件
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
    const JVal* arr = root.get("decks");
    std::vector<OppDeck> in;
    if (arr && arr->t == JVal::ARR)
        for (const auto& e : arr->items) {
            OppDeck d;
            d.id = (int)num(e, "id", 0);
            d.name = str(e, "name"); d.code = str(e, "code");
            d.added = _atoi64(str(e, "added").c_str());
            std::wstring perr;
            if (d.id <= 0 || !oppdeck_parse(d.code, d.main, d.ally, d.cards, d.unknown, perr)) continue;
            in.push_back(std::move(d));
        }
    const int active = (int)num(root, "active", 0);
    std::lock_guard<std::mutex> lk(g_opp.mtx);
    for (auto& d : in) {
        g_opp.decks[d.id] = std::move(d);
        g_opp.next_id = std::max(g_opp.next_id, d.id + 1);
    }
    if (g_opp.decks.count(active)) g_opp.active = active;
    g_opp.dirty = false;
}
// 界面线程和轮询线程都会调用：拼内容和写文件都在锁内，免得旧内容晚于新内容落盘
static void oppdeck_save() {
    std::ostringstream o;
    std::lock_guard<std::mutex> lk(g_opp.mtx);
    {
        if (!g_opp.dirty || !g_opp.loaded || !g_oppdeck_persist) return;
        g_opp.dirty = false;
        o << "{\"schema\":1,\"active\":" << g_opp.active << ",\"decks\":[";
        bool first = true;
        for (const auto& [id, d] : g_opp.decks) {
            o << (first ? "\n" : ",\n") << "{\"id\":" << d.id << ",\"name\":\"" << MatchRecorder::esc(d.name) << "\",\"code\":\""
              << MatchRecorder::esc(d.code) << "\",\"added\":\"" << d.added << "\"}";
            first = false;
        }
        o << "\n]}\n";
    }
    CreateDirectoryW(g_live_dir.c_str(), nullptr);
    write_file_atomic(oppdeck_path(), o.str());
}

// ---- 编辑（界面线程；默认名称 oppdeck_default_name 在 page_oppdeck.hpp）
// 添加卡组：同一份代码已经存过时不重复添加，直接返回那一套的 id。失败返回 0，err 写原因
static int oppdeck_add(std::string name, const std::string& code, std::wstring& err) {
    oppdeck_load();
    OppDeck d;
    if (!oppdeck_parse(code, d.main, d.ally, d.cards, d.unknown, err)) return 0;
    const auto b0 = name.find_first_not_of(" \t\r\n");
    if (b0 != std::string::npos) name = name.substr(b0, name.find_last_not_of(" \t\r\n") - b0 + 1); else name.clear();
    std::lock_guard<std::mutex> lk(g_opp.mtx);
    for (const auto& [id, x] : g_opp.decks) if (x.code == d.code) return id;
    // 同一份代码只差空白 / 预备段时也视为同一套：比较牌表
    for (const auto& [id, x] : g_opp.decks) if (x.cards == d.cards && x.main == d.main && x.ally == d.ally) return id;
    d.id = g_opp.next_id++;
    d.name = name;
    d.code = trim(code);
    d.added = unix_ms();
    g_opp.decks[d.id] = d;
    g_opp.dirty = true;
    return d.id;
}
static void oppdeck_remove(int id) {
    {
        std::lock_guard<std::mutex> lk(g_opp.mtx);
        if (!g_opp.decks.erase(id)) return;
        if (g_opp.active == id) g_opp.active = 0;
        g_opp.dirty = true;
    }
    oppdeck_save();
}
static void oppdeck_set_active(int id) {
    {
        std::lock_guard<std::mutex> lk(g_opp.mtx);
        if (id && !g_opp.decks.count(id)) return;
        g_opp.active = id;
        g_opp.dirty = true;
    }
    oppdeck_save();
}
static std::vector<OppDeck> oppdeck_all() {          // id 升序（拷贝，界面线程用）
    oppdeck_load();
    std::lock_guard<std::mutex> lk(g_opp.mtx);
    std::vector<OppDeck> out;
    for (const auto& [id, d] : g_opp.decks) out.push_back(d);
    return out;
}
static int oppdeck_active_id() { std::lock_guard<std::mutex> lk(g_opp.mtx); return g_opp.active; }
// 轮询线程（持 g_app.mtx）：第一次调用时读卡组文件；本局读到结束（Snapshot.finished）时清除“当前对手”。
// 没读到结束就离开对局的，连续 OPPDECK_AWAY_FRAMES 帧不在对局才清除——偶发一帧读不到对局不会误清。
// 结果画面里新指定的当前对手保留到下一局（只在“进行中 → 结束”时清一次）
static void oppdeck_poll(const TrackerView& v) {
    oppdeck_load();
    bool save = false;
    {
        std::lock_guard<std::mutex> lk(g_opp.mtx);
        bool clear = false;
        if (v.in_match && !v.s.finished) { g_opp.live = true; g_opp.away = 0; }
        else if (g_opp.live && v.in_match) { clear = true; g_opp.live = false; }                 // 对局结束
        else if (g_opp.live && ++g_opp.away >= OPPDECK_AWAY_FRAMES) { clear = true; g_opp.live = false; g_opp.away = 0; }
        if (clear && g_opp.active) { g_opp.active = 0; g_opp.dirty = true; save = true; }
    }
    if (save) oppdeck_save();
}
