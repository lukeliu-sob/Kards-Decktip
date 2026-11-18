// app_cpp/src/board_log.hpp — LeaderLog：排行榜记录（B-076）
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- leaderboard log
// 排行榜记录（B-076）：读取层读到的排行榜（TrackerView.s.boards，游戏里打开过的天梯 / 锦标赛排行榜，公开信息）内容变化时
// 追加一行到 live\leaderboards\<kind>.jsonl（ladder 天梯 / knockout 淘汰赛 / tourney 锦标赛），统计页据此显示当前排行与名次变化。
// 同一内容不重复写：行里带内容哈希，启动后第一次写之前先读文件最后一行的哈希比较。格式见 docs/DATA_FORMATS.md“排行榜记录”。
// 只在轮询线程（持 g_app.mtx）里使用
static std::string fnv_hex(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    char b[20]; snprintf(b, sizeof b, "%016llx", (unsigned long long)h); return b;
}
static std::string board_hash(const LeaderBoard& b) {
    std::string s = b.kind + "|" + b.score_field + "|" + std::to_string(b.season);
    for (const auto& r : b.rows) s += "|" + std::to_string(r.rank) + ":" + r.name + ":" + std::to_string(r.score) + ":" + std::to_string(r.wins);
    return fnv_hex(s);
}
static std::string board_line(const LeaderBoard& b, long long now_ms, const std::string& iso) {
    std::string o = "{\"type\":\"board\",\"unix_ms\":" + std::to_string(now_ms) + ",\"time\":\"" + iso + "\",\"kind\":"
                  + MatchRecorder::qs(b.kind) + ",\"source\":" + MatchRecorder::qs(b.source) + ",\"score_field\":"
                  + MatchRecorder::qs(b.score_field) + ",\"season\":" + std::to_string(b.season) + ",\"hash\":\"" + board_hash(b) + "\",\"rows\":[";
    for (size_t k = 0; k < b.rows.size(); ++k) {
        const auto& r = b.rows[k];
        o += (k ? ",[" : "[") + std::to_string(r.rank) + "," + MatchRecorder::qs(r.name) + "," + std::to_string(r.score) + ","
           + std::to_string(r.wins) + "]";
    }
    return o + "]}";
}
// 一行排行榜记录 → LeaderBoard（统计页 / 自检用）；不是 board 行返回 false
static bool board_parse_line(const std::string& ln, LeaderBoard& b, long long& ms, std::string& iso) {
    JVal o; std::string err;
    if (!json_parse(ln, o, err) || o.t != JVal::OBJ) return false;
    const JVal* t = o.get("type");
    if (!t || t->t != JVal::STR || t->s != "board") return false;
    auto str = [&](const char* k) { const JVal* v = o.get(k); return v && v->t == JVal::STR ? v->s : std::string(); };
    b = LeaderBoard(); b.kind = str("kind"); b.source = str("source"); b.score_field = str("score_field"); iso = str("time");
    const JVal* m = o.get("unix_ms"); ms = m && m->t == JVal::NUM ? (long long)m->n : 0;
    const JVal* se = o.get("season"); b.season = se && se->t == JVal::NUM ? (int)se->n : -1;
    if (const JVal* rows = o.get("rows"))
        for (const JVal& r : rows->items) {
            if (r.t != JVal::ARR || r.items.size() < 2 || r.items[1].t != JVal::STR) continue;
            LeaderRow x;
            x.rank = r.items[0].t == JVal::NUM ? (int)r.items[0].n : -1;
            x.name = r.items[1].s;
            x.score = r.items.size() > 2 && r.items[2].t == JVal::NUM ? (long long)r.items[2].n : -1;
            x.wins = r.items.size() > 3 && r.items[3].t == JVal::NUM ? (int)r.items[3].n : -1;
            b.rows.push_back(std::move(x));
        }
    return !b.kind.empty();
}
struct LeaderLog {
    std::wstring dir;                          // live\leaderboards；空 = 只写 capture（自检用）
    std::vector<std::string>* capture = nullptr;
    bool enabled = true;
    std::map<std::string, std::string> last_hash;   // kind → 最近写过（或文件里最后一行）的内容哈希
    std::wstring path_of(const std::string& kind) const { return dir + L"\\" + widen(kind) + L".jsonl"; }
    std::string file_last_hash(const std::string& kind) const {
        if (dir.empty()) return "";
        std::ifstream f(path_of(kind), std::ios::binary);
        if (!f) return "";
        std::string ln, last;
        while (std::getline(f, ln)) if (ln.size() > 2) last = ln;
        const size_t p = last.find("\"hash\":\"");
        return p == std::string::npos ? "" : last.substr(p + 8, 16);
    }
    void update(const TrackerView& v) {
        if (!enabled || !v.s.error.empty()) return;
        for (const LeaderBoard& b : v.s.boards) {
            if (b.rows.empty() || b.kind.empty()) continue;
            const std::string h = board_hash(b);
            if (!last_hash.count(b.kind)) last_hash[b.kind] = file_last_hash(b.kind);
            if (last_hash[b.kind] == h) continue;
            last_hash[b.kind] = h;
            char stamp[32], iso[32]; local_stamp(stamp, iso);
            const std::string ln = board_line(b, unix_ms(), iso);
            if (capture) capture->push_back(ln);
            if (!dir.empty()) {
                CreateDirectoryW(dir.c_str(), nullptr);
                std::ofstream f(path_of(b.kind), std::ios::binary | std::ios::app);
                if (f) f << ln << '\n';
            }
        }
    }
};
static LeaderLog g_lb_log;   // 只在轮询线程（持 g_app.mtx）里使用
