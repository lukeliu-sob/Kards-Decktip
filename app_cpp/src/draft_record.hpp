// app_cpp/src/draft_record.hpp — DraftRecorder：竞技场选牌记录（B-077）
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- draft recorder
// 竞技场选牌记录（B-077）：轮询线程每帧看【已过滤】的 TrackerView.s.draft（选牌界面的候选与已选，玩家画面上本来就有），
// 每选一张写一行（这一轮的候选、选了第几张、得到几张），选满后写最终构筑。live\drafts\<开始时间>.jsonl，一轮竞技场一个文件。
// 一轮的识别：已选的牌只增不减；读到的已选牌不包含已记下的（换了一轮）时另起一个文件。记牌器中途打开 / 重启时，
// 已选的牌包含最近一个没选完的记录文件里的全部牌 → 接着写那个文件；否则新文件先记一行 prior（接入前已选的牌，没有候选）。
// 格式见 docs/DATA_FORMATS.md“竞技场选牌记录”。只在轮询线程（持 g_app.mtx）里使用
static void local_stamp(char (&stamp)[32], char (&iso)[32]) {
    SYSTEMTIME st; GetLocalTime(&st);
    snprintf(stamp, sizeof stamp, "%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    snprintf(iso, sizeof iso, "%04d-%02d-%02dT%02d:%02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}
static bool is_hq_name(const std::string& n) { return n.rfind("card_location_", 0) == 0; }
// 卡组张数（不含总部）：游戏的 TotalCardCount 把第一轮选的总部也算在内（40 = 总部 + 39 张），未读到时按 39
static constexpr int DRAFT_DECK_CARDS = 39;
static int draft_deck_total(int game_total) { return game_total > 0 ? game_total - 1 : DRAFT_DECK_CARDS; }

// 一轮选牌记录（jsonl 全文）→ 结构（选牌记录页、自检、接续都用）
struct DraftPickRec {
    int round = 0;
    std::vector<DraftOption> options;    // 这一轮的候选（name / copies；没记下时为空）
    int choice = -1;                     // 选了第几张（options 下标）；-1 = 没记下候选
    std::string card;                    // 选到的牌
    int copies = 1;
};
struct DraftRun {
    std::wstring file;                   // 文件名（不含目录）
    uint64_t size = 0;
    FILETIME mtime{};
    int schema = 0;
    std::string start;                   // 本地时间 ISO
    int total = DRAFT_DECK_CARDS;       // 卡组张数（不含总部）
    std::map<std::string, int> prior;    // 开始记录前已选的牌
    std::vector<DraftPickRec> picks;
    std::map<std::string, int> deck;     // 已选的牌（prior + picks；有 deck 行时以它为准）
    std::string hq;
    bool finished = false;               // 写了 deck 行（选满）
    int count() const { int n = 0; for (const auto& [c, k] : deck) if (!is_hq_name(c)) n += k; return n; }
};
static DraftRun draft_parse(const std::string& content) {
    DraftRun r;
    size_t p = 0;
    std::map<std::string, int> acc;
    while (p < content.size()) {
        size_t e = content.find('\n', p);
        if (e == std::string::npos) e = content.size();
        std::string ln = content.substr(p, e - p);
        p = e + 1;
        while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ')) ln.pop_back();
        if (ln.empty()) continue;
        JVal o; std::string err;
        if (!json_parse(ln, o, err) || o.t != JVal::OBJ) continue;
        auto str = [&](const JVal& x, const char* k) { const JVal* v = x.get(k); return v && v->t == JVal::STR ? v->s : std::string(); };
        auto num = [&](const JVal& x, const char* k, double d) { const JVal* v = x.get(k); return v && v->t == JVal::NUM ? v->n : d; };
        auto cards = [&](const JVal& x, std::map<std::string, int>& m) {
            if (const JVal* lst = x.get("cards"))
                for (const JVal& c : lst->items) if (!str(c, "card").empty()) m[str(c, "card")] += std::max(1, (int)num(c, "count", 1));
        };
        const std::string t = str(o, "type");
        if (t == "draft_header") {
            r.schema = (int)num(o, "schema", 1); r.start = str(o, "start");
            r.total = std::max(1, (int)num(o, "total", DRAFT_DECK_CARDS));
            if (r.total > DRAFT_DECK_CARDS) r.total = draft_deck_total(r.total);   // V2.23 起的旧记录把含总部的 40 写了进来
        } else if (t == "prior") {
            cards(o, r.prior);
            for (const auto& [c, k] : r.prior) acc[c] += k;
        } else if (t == "pick") {
            DraftPickRec pk;
            pk.round = (int)num(o, "round", (double)r.picks.size() + 1);
            pk.card = str(o, "card"); pk.copies = std::max(1, (int)num(o, "copies", 1));
            pk.choice = (int)num(o, "choice", -1);
            if (const JVal* lst = o.get("options"))
                for (const JVal& c : lst->items) {
                    DraftOption op; op.name = str(c, "card"); op.copies = std::max(1, (int)num(c, "copies", 1));
                    op.index = (int)pk.options.size();
                    pk.options.push_back(op);
                }
            if (pk.choice >= (int)pk.options.size()) pk.choice = -1;
            if (pk.card.empty()) continue;
            acc[pk.card] += pk.copies;
            r.picks.push_back(std::move(pk));
        } else if (t == "deck") {
            std::map<std::string, int> d; cards(o, d);
            if (!str(o, "hq").empty()) d[str(o, "hq")] = 1;
            if (!d.empty()) { acc = d; r.finished = true; }
        }
    }
    r.deck = acc;
    for (const auto& [c, k] : r.deck) if (is_hq_name(c)) r.hq = c;
    return r;
}

struct DraftRecorder {
    std::wstring dir;                          // 输出目录（live\drafts）；空 = 只写 capture（自检用）
    std::vector<std::string>* capture = nullptr;
    bool enabled = true;
    bool active = false, finished = false;
    std::wstring path_;
    std::map<std::string, int> picks_;         // 本轮已记下的已选牌（含开始记录前的）
    int rounds_ = 0, total_ = 40;
    int mismatch_ = 0;                         // 已选的牌连续几帧不包含已记下的（防抖：读数偶尔不全时不另起一轮）
    static constexpr int NEW_RUN_FRAMES = 4;
    long long start_ms_ = 0;
    std::vector<DraftOption> last_opts_;       // 最近一帧读全了卡名的候选（选中后候选马上换成下一轮，所以用上一帧的）
    void emit(const std::string& ln) {
        if (capture) capture->push_back(ln);
        if (!path_.empty()) { std::ofstream f(path_, std::ios::binary | std::ios::app); if (f) f << ln << '\n'; }
    }
    std::string t_now() const { char b[32]; snprintf(b, sizeof b, "%.2f", (unix_ms() - start_ms_) / 1000.0); return b; }
    static std::string cards_json(const std::map<std::string, int>& m) {
        std::string o = "[";
        for (const auto& [c, k] : m) {
            if (o.size() > 1) o += ",";
            o += "{\"card\":" + MatchRecorder::qs(c) + ",\"count\":" + std::to_string(k) + "}";
        }
        return o + "]";
    }
    static bool contains(const std::map<std::string, int>& big, const std::map<std::string, int>& part) {
        for (const auto& [c, k] : part) { auto it = big.find(c); if (it == big.end() || it->second < k) return false; }
        return true;
    }
    int deck_count() const { int n = 0; for (const auto& [c, k] : picks_) if (!is_hq_name(c)) n += k; return n; }
    // 记牌器重启：最近一个没选完、已选的牌都在 P 里的记录文件接着写
    bool try_resume(const std::map<std::string, int>& P) {
        if (dir.empty()) return false;
        WIN32_FIND_DATAW fd;
        std::wstring best;
        HANDLE h = FindFirstFileW((dir + L"\\*.jsonl").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return false;
        do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && std::wstring(fd.cFileName) > best) best = fd.cFileName; }
        while (FindNextFileW(h, &fd));
        FindClose(h);
        if (best.empty()) return false;
        std::ifstream f(dir + L"\\" + best, std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        const DraftRun r = draft_parse(body);
        if (r.schema == 0 || r.finished || r.deck.empty() || !contains(P, r.deck)) return false;
        path_ = dir + L"\\" + best; picks_ = r.deck; rounds_ = (int)r.picks.size(); total_ = r.total;
        start_ms_ = unix_ms();
        emit("{\"type\":\"resume\",\"t\":0}");
        return true;
    }
    void begin(const DraftState& d) {
        active = true; finished = false; picks_.clear(); rounds_ = 0; path_.clear(); last_opts_.clear();
        total_ = draft_deck_total(d.total);
        if (try_resume(d.picked)) return;
        start_ms_ = unix_ms();
        char stamp[32], iso[32]; local_stamp(stamp, iso);
        if (!dir.empty()) {
            CreateDirectoryW(dir.c_str(), nullptr);
            std::wstring path = dir + L"\\" + widen(stamp) + L".jsonl";
            for (int k = 2; GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES && k < 100; ++k)
                path = dir + L"\\" + widen(stamp) + L"-" + std::to_wstring(k) + L".jsonl";
            path_ = path;
        }
        emit(std::string("{\"type\":\"draft_header\",\"schema\":1,\"start\":\"") + iso + "\",\"start_unix_ms\":" + std::to_string(start_ms_)
             + ",\"total\":" + std::to_string(total_) + ",\"app\":" + MatchRecorder::qs(narrow(APP_VERSION_W)) + "}");
        if (!d.picked.empty()) { picks_ = d.picked; emit("{\"type\":\"prior\",\"t\":0,\"cards\":" + cards_json(picks_) + "}"); }
    }
    void update(const TrackerView& v) {
        if (!enabled) return;
        const DraftState& d = v.s.draft;
        if (!v.s.error.empty() || v.in_match || !d.found || !d.picked_supported) { last_opts_.clear(); return; }
        if (active && !contains(d.picked, picks_)) {
            if (++mismatch_ < NEW_RUN_FRAMES) return;
            active = false;
        }
        mismatch_ = 0;
        if (!active) begin(d);
        if (d.total > 0) total_ = draft_deck_total(d.total);
        // 新选到的牌（按张数差）：每张写一行；候选取上一帧的（选中那一帧候选可能已换成下一轮），找不到再看本帧
        for (const auto& [c, k] : d.picked) {
            const int had = picks_.count(c) ? picks_[c] : 0;
            if (k <= had) continue;
            const int got = k - had;
            const std::vector<DraftOption>* opts = nullptr;
            const std::vector<DraftOption>* cands[2] = {&last_opts_, &d.options};
            for (const auto* cand : cands) {
                for (const auto& o : *cand) if (o.name == c) { opts = cand; break; }
                if (opts) break;
            }
            std::string ol = "[";
            int choice = -1;
            if (opts)
                for (size_t i = 0; i < opts->size(); ++i) {
                    const auto& o = (*opts)[i];
                    if (ol.size() > 1) ol += ",";
                    ol += "{\"card\":" + MatchRecorder::qs(o.name) + ",\"copies\":" + std::to_string(o.copies) + "}";
                    if (o.name == c && choice < 0) choice = (int)i;
                }
            ol += "]";
            ++rounds_;
            emit("{\"type\":\"pick\",\"t\":" + t_now() + ",\"round\":" + std::to_string(rounds_) + ",\"options\":" + ol
                 + ",\"choice\":" + std::to_string(choice) + ",\"card\":" + MatchRecorder::qs(c) + ",\"copies\":" + std::to_string(got) + "}");
            picks_[c] = k;
            last_opts_.clear();
        }
        bool full = !d.options.empty();
        for (const auto& o : d.options) full &= !o.name.empty();
        if (full) last_opts_ = d.options;
        if (!finished && deck_count() >= total_) {
            finished = true;
            std::map<std::string, int> cards; std::string hq;
            for (const auto& [c, k] : picks_) { if (is_hq_name(c)) hq = c; else cards[c] = k; }
            emit("{\"type\":\"deck\",\"t\":" + t_now() + ",\"hq\":" + MatchRecorder::qs(hq) + ",\"count\":" + std::to_string(deck_count())
                 + ",\"cards\":" + cards_json(cards) + "}");
        }
    }
};
static DraftRecorder g_draft_rec;   // 只在轮询线程（持 g_app.mtx）里使用
