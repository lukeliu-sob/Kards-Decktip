// app_cpp/src/deck_book.hpp — 我方卡组本（B-078）
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- deck book
// 游戏出战选卡组界面列出的全部我方套牌（Snapshot.decks：ID / 名称 / 国家 / 游戏卡组代码 / 上次使用时间）合并缓存，存到 live\decks.json
// （读写在 poll.hpp：deck_book_load / deck_book_save，那里才有 JSON 解析与原子写）。开局时用我方开局卡组按卡牌内容在这里找，
// 认出这局用的是哪一套——锦标赛等在别的界面另选的卡组也认得出。只含玩家自己的套牌。轮询线程写、界面线程读，各自持 mtx

// 游戏卡组代码 → {2 字符 import_id: 张数}。格式同 deck_code（%%主国盟国|1 张;2 张;3 张;4 张），只取主卡组：
// 预备模式的卡组在 '~' 之后接预备牌，第二个 '|' 之后不是卡
static std::map<std::string, int> deck_code_cards(const std::string& code) {
    std::map<std::string, int> m;
    const size_t a = code.find('|');
    if (a == std::string::npos) return m;
    const size_t b = code.find('|', a + 1);
    std::string body = code.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
    if (const size_t t = body.find('~'); t != std::string::npos) body.resize(t);
    int grp = 0;
    for (size_t i = 0; i < body.size();) {
        if (body[i] == ';') { ++grp; ++i; continue; }
        if (i + 1 >= body.size() || grp > 3) break;
        m[body.substr(i, 2)] += grp + 1;
        i += 2;
    }
    return m;
}
// 卡名 → import_id 计数（没有代码的牌不计）
static void deck_add_card(std::map<std::string, int>& m, const std::string& card, int n) {
    if (const char* c = import_id_of(card)) m[c] += n;
}
// 两份卡组的相似度：共同张数 / 较大的总张数
static double deck_similarity(const std::map<std::string, int>& a, const std::map<std::string, int>& b) {
    int ta = 0, tb = 0, common = 0;
    for (const auto& [k, n] : a) { ta += n; auto it = b.find(k); if (it != b.end()) common += std::min(n, it->second); }
    for (const auto& [k, n] : b) tb += n;
    const int t = std::max(ta, tb);
    return t ? (double)common / t : 0;
}
struct DeckBook {
    std::mutex mtx;
    std::map<long long, UserDeck> decks;
    bool loaded = false, dirty = false;
    std::atomic<uint64_t> ver{0};
    // 读到的套牌并进来（同编号的以新读到的为准；读不到上次使用时间时保留旧值）；有变化时 dirty
    void merge(const std::vector<UserDeck>& in) {
        std::lock_guard<std::mutex> lk(mtx);
        bool changed = false;
        for (const auto& d : in) {
            if (d.id <= 0) continue;
            UserDeck& o = decks[d.id];
            const long long lp = std::max(o.last_played, d.last_played);
            if (o.id != d.id || o.name != d.name || o.main != d.main || o.ally != d.ally || o.code != d.code || o.last_played != lp) {
                o = d; o.last_played = lp; dirty = true; changed = true;
            }
        }
        if (changed) ver.fetch_add(1, std::memory_order_relaxed);
    }
    // 按卡牌内容找这套卡组：国家相同、相似度 ≥ 0.8 里最像的；一样像时优先 prefer（出战界面选中的那套），再取最近用过的
    bool match(const std::map<std::string, int>& cards, const std::string& main, const std::string& ally, long long prefer, UserDeck& out) {
        std::lock_guard<std::mutex> lk(mtx);
        if (cards.empty() || main.empty()) return false;
        const UserDeck* best = nullptr;
        double bs = 0;
        for (const auto& [id, d] : decks) {
            if (d.main != main || d.ally != ally || d.code.empty()) continue;
            const double sc = deck_similarity(cards, deck_code_cards(d.code));
            if (sc < 0.8) continue;
            const bool better = !best || sc > bs + 1e-9
                || (sc > bs - 1e-9 && ((d.id == prefer) > (best->id == prefer)
                                       || ((d.id == prefer) == (best->id == prefer) && d.last_played > best->last_played)));
            if (better) { best = &d; bs = sc; }
        }
        if (best) out = *best;
        return best != nullptr;
    }
    bool empty() { std::lock_guard<std::mutex> lk(mtx); return decks.empty(); }
};
static DeckBook g_decks;
