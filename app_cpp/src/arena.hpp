// app_cpp/src/arena.hpp — 竞技场评分：数据、选牌提示、评分文件、评分方案
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- arena ratings
// 竞技场评分（B-030）：给竞技场卡池（kDraftPool）的卡打分，按“这是选到的第几张”分区间：
//   ratings: [{"range": [A, B], "rating": C}] = 选第 A~B 张（含两端）这张卡时评分为 C。
// 本地存 live/arena_ratings.json；导入 / 导出同一格式（完整定义见 docs/ARENA_RATINGS.md）：assets/arena_pool.json 的格式
// （meta + cards[{id, name, rarity, nations}]）每张卡多一个 ratings 字段。导入时按 id 认卡，没有 id 时按中文卡名（卡池内唯一）；
// 区间键也接受 "rage"；只有 rating 没有 range = 不区分张数（[1, 上限]）。
// 张数上限按稀有度（arena_max_copies）：精英 1、特殊 2、限定 3、标准 4；所有入口（界面输入、导入、读本地文件）都截到上限内。
// 仅 UI 线程读写（自检除外）。
struct ArenaRange { int lo = 1, hi = 1; double rating = 0; };
using ArenaRatings = std::map<std::string, std::vector<ArenaRange>>;   // 卡牌内部名 → 区间（按 lo 排序）
static ArenaRatings g_arena;
static const int ARENA_MAX_RANGES = 8;                                 // 每张卡最多几个区间（界面按钮编号用）
static const char* const kNationKeys[11] = {"", "germany", "britain", "japan", "soviet", "usa", "france", "italy",
                                            "poland", "finland", "anzac"};   // EFactionEnum 1..10 = DraftCard.nations 的位
static const wchar_t* const kNationZh[11] = {L"全部", L"德国", L"英国", L"日本", L"苏联", L"美国", L"法国", L"意大利",
                                             L"波兰", L"芬兰", L"澳新"};
static const char* const kRarityKeys[5] = {"", "Standard", "Limited", "Special", "Elite"};   // DraftCard.rarity 1..4
static const wchar_t* const kRarityZh[5] = {L"全部", L"标准", L"限定", L"特殊", L"精英"};
static const int kRarityMaxCopies[5] = {4, 4, 3, 2, 1};                // 一副竞技场卡组里同名卡的张数上限（按稀有度）
// 国家评分（选牌提示在选总部那一轮用）：存在同一张评分表里，键为 "nation:<国家>"（kNationKeys），只有一个区间 [1, 1]；
// 文件里是单独的 nations 段（docs/ARENA_RATINGS.md）
static bool arena_is_nation(const std::string& id) { return id.rfind("nation:", 0) == 0; }
static std::string arena_nation_id(int n) { return std::string("nation:") + kNationKeys[n]; }
static int arena_nation_of_id(const std::string& id) {
    if (!arena_is_nation(id)) return 0;
    for (int n = 1; n <= 10; ++n) if (id.compare(7, std::string::npos, kNationKeys[n]) == 0) return n;
    return 0;
}
// 这张卡最多能选几张：按竞技场卡池里的稀有度；不在卡池（稀有度未知）时按标准卡的 4 张；国家评分 1
static int arena_max_copies(const std::string& id) {
    if (arena_is_nation(id)) return 1;
    const DraftCard* d = draft_of(id);
    return d && d->rarity >= 1 && d->rarity <= 4 ? kRarityMaxCopies[d->rarity] : kRarityMaxCopies[1];
}
// 只有一个区间且覆盖全部张数 = “不区分张数”的评分（快速评分写出的就是这种）
static bool arena_is_flat(const std::vector<ArenaRange>& v, int maxc) {
    return v.size() == 1 && v[0].lo == 1 && v[0].hi >= maxc;
}

static void arena_sort(std::vector<ArenaRange>& v) {
    std::stable_sort(v.begin(), v.end(), [](const ArenaRange& a, const ArenaRange& b) { return a.lo < b.lo; });
}
// 区间有重叠时返回提示（区间本身总是 1 <= lo <= hi <= arena_max_copies）；没问题返回空
static std::wstring arena_overlap(const std::vector<ArenaRange>& v) {
    std::vector<ArenaRange> s = v;
    arena_sort(s);
    for (size_t k = 1; k < s.size(); ++k)
        if (s[k].lo <= s[k - 1].hi)
            return L"区间重叠：第 " + std::to_wstring(s[k].lo) + L" 张同时落在两个区间里（按靠前的区间计分）";
    return L"";
}
// 第 n 张（从 1 起）这张卡的评分；没有覆盖 n 的区间返回 false。选卡提示用
static bool arena_rating_of(const ArenaRatings& m, const std::string& id, int n, double& out) {
    auto it = m.find(id);
    if (it == m.end()) return false;
    for (const auto& r : it->second) if (n >= r.lo && n <= r.hi) { out = r.rating; return true; }
    return false;
}
static std::string arena_num(double d) {
    char b[32];
    snprintf(b, sizeof(b), "%.6g", d);
    return b;
}

// ---- 竞技场选牌提示（B-033）：本轮每个候选按“再选它是第几张”（已选张数 + 1）取各启用评分方案的评分（一个方案一列）。
// 读取层给的是选牌界面上本来就看得到的候选与已选的牌（Snapshot.draft），不涉及对局
struct DraftScore {
    bool rated = false;        // 第 nth 张在这个方案里有评分
    bool best = false;         // 这个方案里本轮最高分（至少两个候选有评分且分数不全相同时才标）
    double rating = 0;
};
struct DraftPick {
    std::string card;          // 内部卡名；空 = 读不出
    int nth = 1, max = 4;      // 再选它是第几张 / 张数上限（稀有度）
    int copies = 1;            // 这次选它得到几张（“×2”的候选）
    // 评分取哪一张：选完后手里是第几张（nth + copies - 1，超过上限按上限）。评分是张数的分段函数，不累加
    int kth() const { return std::min(nth + std::max(1, copies) - 1, max); }
    int nation = 0;            // 总部（选国家那一轮）：EFactionEnum，评分取该国家的国家评分
    float cx = -1, cy = -1, w = 0, h = 0;   // 卡牌在画面上的矩形（视口比例，见 DraftOption）；cx < 0 = 未知
    bool full = false;         // 已选满上限（游戏里一般不会再给出）
    bool top = false;          // 每个标出了最高分的方案里它都是最高分（整行强调）
    std::vector<DraftScore> sc;    // 每个启用的评分方案一项（顺序同 DraftHint.cols）
};
struct DraftHint {
    bool active = false;       // 在选牌界面且读到了候选
    std::vector<DraftPick> opts;   // 按界面位置 A / B / C …
    std::vector<std::wstring> cols;   // 启用的评分方案（列名）
    int picked = 0;            // 已选张数
    bool picked_known = false; // 读到了已选的牌（否则 nth 都按第 1 张算）
};
// 总部卡（选国家那一轮的候选）的国家（kHqNations）；不是总部 / 不认得返回 0
static int draft_hq_nation(const std::string& id) {
    if (!is_hq_card(id)) return 0;
    const int n = hq_nation_of(id);
    return n >= 1 && n <= 10 ? n : 0;
}
// sets：每个启用方案的评分（nullptr = 读不到，整列未评分）
static DraftHint draft_hint(const DraftState& ds, const std::vector<const ArenaRatings*>& sets) {
    DraftHint h;
    if (!ds.found || ds.options.empty()) return h;
    h.active = true;
    h.picked = ds.picked_total;
    h.picked_known = ds.picked_supported;
    for (const auto& o : ds.options) {
        DraftPick p;
        p.card = o.name;
        p.sc.resize(sets.size());
        if (!o.name.empty()) {
            auto it = ds.picked.find(o.name);
            p.nth = (it == ds.picked.end() ? 0 : it->second) + 1;
            p.max = arena_max_copies(o.name);
            p.full = p.nth > p.max;
            p.copies = std::max(1, o.copies);
            p.nation = draft_hq_nation(o.name);
            const std::string base = strip_variant(o.name);
            for (size_t c = 0; c < sets.size() && !p.full; ++c) {
                if (!sets[c]) continue;
                DraftScore& x = p.sc[c];
                if (p.nation) { x.rated = arena_rating_of(*sets[c], arena_nation_id(p.nation), 1, x.rating); continue; }
                const int k = p.kth();                // 评分是张数的分段函数：选完后手里是第 k 张，就取第 k 张的分
                x.rated = arena_rating_of(*sets[c], o.name, k, x.rating);
                if (!x.rated && base != o.name) x.rated = arena_rating_of(*sets[c], base, k, x.rating);
            }
        }
        p.cx = o.cx; p.cy = o.cy; p.w = o.w; p.h = o.h;
        h.opts.push_back(p);
    }
    bool any_best = false;
    for (size_t c = 0; c < sets.size(); ++c) {
        int rated = 0;
        double hi = 0, lo = 0;
        for (const auto& p : h.opts) {
            if (!p.sc[c].rated) continue;
            hi = rated ? std::max(hi, p.sc[c].rating) : p.sc[c].rating;
            lo = rated ? std::min(lo, p.sc[c].rating) : p.sc[c].rating;
            ++rated;
        }
        if (rated < 2 || hi <= lo) continue;
        any_best = true;
        for (auto& p : h.opts) p.sc[c].best = p.sc[c].rated && p.sc[c].rating >= hi;
    }
    for (auto& p : h.opts) {
        p.top = any_best;
        for (size_t c = 0; c < sets.size(); ++c) {
            bool col_has_best = false;
            for (const auto& q : h.opts) col_has_best = col_has_best || q.sc[c].best;
            if (col_has_best && !p.sc[c].best) p.top = false;
        }
    }
    return h;
}
// 演示 / 测试用的一轮选牌（--render-overlay-png ... draft、--overlay-test）：已选过一张 Pak 36，第三个候选没有评分
static DraftState demo_draft(ArenaRatings& m) {
    m["card_unit_tiger_i_e"] = {{1, 1, 8.5}};
    m["card_unit_pak_36"] = {{1, 1, 7}, {2, 4, 4.5}};
    DraftState d;
    d.supported = d.found = d.picked_supported = true;
    d.can_pick = 1;
    d.total = 40;
    d.options = {{"card_unit_tiger_i_e", 0}, {"card_unit_pak_36", 1}, {"card_event_aans", 2}};
    // 画面位置取自一次实测（3120×1939 的选牌界面）：三张候选横排在画面左侧，右边是卡组栏
    const float xs[3] = {0.1955f, 0.3882f, 0.5809f};
    for (int k = 0; k < 3; ++k) { d.options[(size_t)k].cx = xs[k]; d.options[(size_t)k].cy = 0.4825f; d.options[(size_t)k].w = 0.1435f; d.options[(size_t)k].h = 0.3265f; }
    d.options[2].copies = 2;
    d.picked = {{"card_unit_pak_36", 1}};
    d.picked_total = 1;
    return d;
}

// ---- 最小 JSON 解析（只用于评分文件）：对象 / 数组 / 字符串（含 \u 转义，转 UTF-8）/ 数字 / true false null
struct JVal {
    enum Type { NUL, BOOL, NUM, STR, ARR, OBJ } t = NUL;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<JVal> items;          // ARR 的元素；OBJ 的值（与 keys 对应）
    std::vector<std::string> keys;    // OBJ 的键
    const JVal* get(const char* k) const {
        if (t != OBJ) return nullptr;
        for (size_t i = 0; i < keys.size(); ++i) if (keys[i] == k) return &items[i];
        return nullptr;
    }
};
struct JParser {
    const char* p;
    const char* e;
    std::string err;
    int depth = 0;
    void ws() { while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p; }
    bool fail(const char* what) { if (err.empty()) err = what; return false; }
    static void put_utf8(std::string& o, uint32_t c) {
        if (c < 0x80) o += (char)c;
        else if (c < 0x800) { o += (char)(0xC0 | (c >> 6)); o += (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { o += (char)(0xE0 | (c >> 12)); o += (char)(0x80 | ((c >> 6) & 0x3F)); o += (char)(0x80 | (c & 0x3F)); }
        else { o += (char)(0xF0 | (c >> 18)); o += (char)(0x80 | ((c >> 12) & 0x3F)); o += (char)(0x80 | ((c >> 6) & 0x3F));
               o += (char)(0x80 | (c & 0x3F)); }
    }
    bool hex4(uint32_t& c) {
        if (e - p < 4) return false;
        c = 0;
        for (int k = 0; k < 4; ++k, ++p) {
            char h = *p;
            c <<= 4;
            if (h >= '0' && h <= '9') c |= (uint32_t)(h - '0');
            else if (h >= 'a' && h <= 'f') c |= (uint32_t)(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') c |= (uint32_t)(h - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool str(std::string& o) {
        ++p;   // 开头的引号
        while (p < e && *p != '"') {
            if ((unsigned char)*p < 0x20) return fail("字符串里有控制字符");
            if (*p != '\\') { o += *p++; continue; }
            if (++p >= e) break;
            char c = *p++;
            switch (c) {
            case '"': o += '"'; break;
            case '\\': o += '\\'; break;
            case '/': o += '/'; break;
            case 'b': o += '\b'; break;
            case 'f': o += '\f'; break;
            case 'n': o += '\n'; break;
            case 'r': o += '\r'; break;
            case 't': o += '\t'; break;
            case 'u': {
                uint32_t u;
                if (!hex4(u)) return fail("\\u 转义不完整");
                if (u >= 0xD800 && u < 0xDC00 && e - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    const char* save = p;
                    p += 2;
                    uint32_t lo;
                    if (hex4(lo) && lo >= 0xDC00 && lo < 0xE000) u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                    else p = save;
                }
                put_utf8(o, u);
                break;
            }
            default: return fail("未知的转义字符");
            }
        }
        if (p >= e) return fail("字符串没有结束");
        ++p;
        return true;
    }
    bool val(JVal& v) {
        ws();
        if (p >= e) return fail("内容不完整");
        if (++depth > 64) return fail("嵌套太深");
        bool ok = true;
        if (*p == '{') {
            v.t = JVal::OBJ;
            ++p; ws();
            if (p < e && *p == '}') ++p;
            else for (;;) {
                ws();
                if (p >= e || *p != '"') { ok = fail("对象的键应为字符串"); break; }
                std::string k;
                if (!(ok = str(k))) break;
                ws();
                if (p >= e || *p != ':') { ok = fail("缺少冒号"); break; }
                ++p;
                v.keys.push_back(k);
                v.items.emplace_back();
                if (!(ok = val(v.items.back()))) break;
                ws();
                if (p < e && *p == ',') { ++p; continue; }
                if (p < e && *p == '}') { ++p; break; }
                ok = fail("对象缺少逗号或右花括号");
                break;
            }
        } else if (*p == '[') {
            v.t = JVal::ARR;
            ++p; ws();
            if (p < e && *p == ']') ++p;
            else for (;;) {
                v.items.emplace_back();
                if (!(ok = val(v.items.back()))) break;
                ws();
                if (p < e && *p == ',') { ++p; continue; }
                if (p < e && *p == ']') { ++p; break; }
                ok = fail("数组缺少逗号或右方括号");
                break;
            }
        } else if (*p == '"') {
            v.t = JVal::STR;
            ok = str(v.s);
        } else if (e - p >= 4 && !strncmp(p, "true", 4)) { v.t = JVal::BOOL; v.b = true; p += 4; }
        else if (e - p >= 5 && !strncmp(p, "false", 5)) { v.t = JVal::BOOL; p += 5; }
        else if (e - p >= 4 && !strncmp(p, "null", 4)) { p += 4; }
        else if (*p == '-' || (*p >= '0' && *p <= '9')) {
            const char* q = p;
            while (q < e && (strchr("+-.eE", *q) || (*q >= '0' && *q <= '9'))) ++q;
            std::string num(p, q);
            char* end = nullptr;
            v.t = JVal::NUM;
            v.n = strtod(num.c_str(), &end);
            if (!end || *end) ok = fail("数字格式不对");
            p = q;
        } else ok = fail("无法识别的内容");
        --depth;
        return ok;
    }
};
// 解析整个文本；失败时 err 给出原因和大致位置
static bool json_parse(const std::string& text, JVal& out, std::string& err) {
    const char* b = text.data();
    const char* e = b + text.size();
    if (e - b >= 3 && (unsigned char)b[0] == 0xEF && (unsigned char)b[1] == 0xBB && (unsigned char)b[2] == 0xBF) b += 3;
    JParser ps{b, e};
    bool ok = ps.val(out);
    if (ok) { ps.ws(); if (ps.p != e) ok = ps.fail("末尾有多余内容"); }
    if (!ok) {
        int line = 1;
        for (const char* q = b; q < ps.p && q < e; ++q) line += *q == '\n';
        err = ps.err + "（第 " + std::to_string(line) + " 行附近）";
    }
    return ok;
}
static void json_escape(std::string& o, const std::string& s) {
    o += '"';
    for (unsigned char c : s) {
        if (c == '"') o += "\\\"";
        else if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else if (c == '\t') o += "\\t";
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    o += '"';
}

// ---- 评分文件 ↔ ArenaRatings
struct ArenaImportStats {
    int cards = 0;        // 读到评分的卡
    int ranges = 0;       // 读到的区间
    int unknown = 0;      // 对不上卡池的条目（id 不在卡池、卡名找不到或有歧义）
    int bad = 0;          // 格式不对、被跳过的区间
    int over = 0;         // 起始张数超过该卡稀有度上限、被跳过的区间
    int clamped = 0;      // 结束张数超过上限、截到上限的区间
    int outside = 0;      // id 不在当前卡池、但照样保留评分的卡
    int nations = 0;      // 读到评分的国家（nations 段）
};
// 中文卡名 → 卡池内部名（卡池内同名的不收，导入时算对不上）
static const std::map<std::string, std::string>& arena_name_index() {
    static std::map<std::string, std::string> m;
    static bool built = false;
    if (!built) {
        built = true;
        std::set<std::string> dup;
        for (size_t k = 0; k < kDraftPoolCount; ++k) {
            const char* id = kDraftPool[k].id;
            if (!id[0]) continue;
            std::string zh = zh_of(id);
            if (zh.empty()) continue;
            if (!m.emplace(zh, id).second) dup.insert(zh);
        }
        for (const auto& d : dup) m.erase(d);
    }
    return m;
}
// 一个区间：{"range": [A, B], "rating": C}；range 也可写成单个数字（= [A, A]），键也接受 "rage"；
// 没有 range 只有 rating = 不区分张数（[1, maxc]）。张数按 maxc（该卡稀有度的上限）检查：
// 返回 0 = 收下（B 超出上限时截到上限，clamped 置 true）、1 = 格式不对、2 = A 超出上限
static int arena_parse_range(const JVal& r, int maxc, ArenaRange& out, bool& clamped) {
    const JVal* rg = r.get("range");
    if (!rg) rg = r.get("rage");
    const JVal* rt = r.get("rating");
    if (r.t != JVal::OBJ || !rt || rt->t != JVal::NUM || !std::isfinite(rt->n)) return 1;
    double a, b;
    if (!rg) { a = 1; b = maxc; }
    else if (rg->t == JVal::NUM) a = b = rg->n;
    else if (rg->t == JVal::ARR && rg->items.size() == 2 && rg->items[0].t == JVal::NUM && rg->items[1].t == JVal::NUM) {
        a = rg->items[0].n; b = rg->items[1].n;
    } else return 1;
    if (a != std::floor(a) || b != std::floor(b) || a < 1 || b < a || b > 1000) return 1;
    if (a > maxc) return 2;
    clamped = b > maxc;
    out.lo = (int)a; out.hi = (int)std::min(b, (double)maxc); out.rating = rt->n;
    return 0;
}
// 解析评分文件。只收有 ratings 字段的卡（空数组 = 这张卡没有评分）；同一张卡出现多次时以后面的为准
static bool arena_parse(const std::string& text, ArenaRatings& out, ArenaImportStats& st, std::string& err) {
    JVal root;
    if (!json_parse(text, root, err)) return false;
    const JVal* cards = root.t == JVal::ARR ? &root : root.get("cards");
    if (!cards || cards->t != JVal::ARR) { err = "找不到 cards 数组（应为竞技场卡池 json 的格式）"; return false; }
    const auto& names = arena_name_index();
    for (const JVal& c : cards->items) {
        if (c.t != JVal::OBJ) { ++st.unknown; continue; }
        const JVal* rs = c.get("ratings");
        if (!rs) continue;
        std::string id;
        if (const JVal* jid = c.get("id"); jid && jid->t == JVal::STR) id = jid->s;
        if (id.empty()) {
            const JVal* jn = c.get("name");
            auto it = jn && jn->t == JVal::STR ? names.find(jn->s) : names.end();
            if (it == names.end()) { ++st.unknown; continue; }
            id = it->second;
        }
        if (rs->t != JVal::ARR) { ++st.bad; continue; }
        const int maxc = arena_max_copies(id);
        std::vector<ArenaRange> v;
        for (const JVal& r : rs->items) {
            ArenaRange a;
            bool cl = false;
            const int res = arena_parse_range(r, maxc, a, cl);
            if (res == 2) { ++st.over; continue; }
            if (res != 0 || (int)v.size() >= ARENA_MAX_RANGES) { ++st.bad; continue; }
            st.clamped += cl ? 1 : 0;
            v.push_back(a);
        }
        arena_sort(v);
        if (!draft_of(id)) ++st.outside;
        ++st.cards;
        st.ranges += (int)v.size();
        out[id] = v;
    }
    // 国家评分：nations: [{"nation": "soviet", "rating": 8}]（name 只是说明；rating 缺省 / null = 没有评分）
    if (const JVal* ns = root.t == JVal::OBJ ? root.get("nations") : nullptr; ns && ns->t == JVal::ARR)
        for (const JVal& e : ns->items) {
            const JVal* jn = e.t == JVal::OBJ ? e.get("nation") : nullptr;
            int n = 0;
            if (jn && jn->t == JVal::STR) for (int k = 1; k <= 10; ++k) if (jn->s == kNationKeys[k]) n = k;
            if (!n) { ++st.unknown; continue; }
            const JVal* jr = e.get("rating");
            if (!jr || jr->t == JVal::NUL) continue;
            if (jr->t != JVal::NUM || !std::isfinite(jr->n)) { ++st.bad; continue; }
            out[arena_nation_id(n)] = {ArenaRange{1, 1, jr->n}};
            ++st.nations;
        }
    return true;
}
// 写出：卡池里每张卡一行（没评分的 ratings 为 []），按内部名排序；不在当前卡池但有评分的卡排在后面，照样保留
static std::string arena_json(const ArenaRatings& m) {
    int rated = 0;
    for (const auto& kv : m) rated += kv.second.empty() || arena_is_nation(kv.first) ? 0 : 1;
    std::string o = "{\n \"meta\": {\"total\": " + std::to_string(kDraftPoolCount) + ", \"rated\": " + std::to_string(rated)
                  + ", \"source\": ";
    json_escape(o, std::string("KardsTip ") + narrow(APP_VERSION_W) + " 竞技场评分");
    o += ", \"format\": ";
    json_escape(o, "ratings[].range = [A, B]：选到第 A~B 张（含两端）时这张卡的评分为 rating；"
                   "张数上限 精英 1 / 特殊 2 / 限定 3 / 标准 4；range 为 [1, 上限] = 不区分张数。见 docs/ARENA_RATINGS.md");
    o += "},\n \"cards\": [";
    bool first = true;
    auto card = [&](const std::string& id, const DraftCard* dc) {
        o += first ? "\n  {" : ",\n  {";
        first = false;
        o += "\"id\": "; json_escape(o, id);
        o += ", \"name\": "; json_escape(o, zh_of(id));
        if (dc) {
            o += ", \"rarity\": "; json_escape(o, dc->rarity >= 1 && dc->rarity <= 4 ? kRarityKeys[dc->rarity] : "");
            o += ", \"nations\": [";
            bool f2 = true;
            for (int n = 1; n <= 10; ++n)
                if (dc->nations & (1 << n)) { if (!f2) o += ", "; f2 = false; json_escape(o, kNationKeys[n]); }
            o += "]";
        }
        o += ", \"ratings\": [";
        auto it = m.find(id);
        if (it != m.end())
            for (size_t k = 0; k < it->second.size(); ++k) {
                const ArenaRange& r = it->second[k];
                o += (k ? ", " : "") + std::string("{\"range\": [") + std::to_string(r.lo) + ", " + std::to_string(r.hi)
                   + "], \"rating\": " + arena_num(r.rating) + "}";
            }
        o += "]}";
    };
    for (size_t k = 0; k < kDraftPoolCount; ++k) if (kDraftPool[k].id[0]) card(kDraftPool[k].id, &kDraftPool[k]);
    for (const auto& kv : m) if (!kv.second.empty() && !draft_of(kv.first) && !arena_is_nation(kv.first)) card(kv.first, nullptr);
    o += "\n ],\n \"nations\": [";
    for (int n = 1; n <= 10; ++n) {
        o += n > 1 ? ",\n  {" : "\n  {";
        o += "\"nation\": "; json_escape(o, kNationKeys[n]);
        o += ", \"name\": "; json_escape(o, narrow(kNationZh[n]));
        auto it = m.find(arena_nation_id(n));
        o += ", \"rating\": " + (it != m.end() && !it->second.empty() ? arena_num(it->second[0].rating) : std::string("null")) + "}";
    }
    o += "\n ]\n}\n";
    return o;
}
static bool read_file(const std::wstring& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}
// 先写 .tmp 再替换，写到一半退出不会弄坏原文件
static bool write_file_atomic(const std::wstring& path, const std::string& data) {
    std::wstring tmp = path + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(data.data(), (std::streamsize)data.size());
        if (!f) return false;
    }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}
// ---- 评分方案（B-032）：可以有多套评分，切换使用。
//   用户方案：live/arena/<方案名>.json（用户数据，不在发布包里，更新程序不会覆盖；开发端 live/ 已 gitignore）
//   内置方案：assets/arena_ratings/<方案名>.json（随发布包附带，只读；要改先复制成用户方案）
//   当前方案与快速评分开关记在 live/arena.ini（[arena] set / set_builtin / quick）。
//   每个方案的备份 / 读坏副本是同目录的 <方案名>.json.bak / .json.broken（扩展名不是 .json，不会被当成方案）。
//   旧版的单文件 live/arena_ratings.json 在 live/arena/ 里还没有方案时自动迁成“默认”方案。
struct ArenaSet { std::wstring name; bool builtin = false; };
static std::vector<ArenaSet> g_arena_sets;   // 用户方案（按名字）在前，内置方案在后
static std::wstring g_arena_set = L"默认";    // 当前方案
static bool g_arena_set_builtin = false;
static std::wstring g_arena_builtin_dir;     // assets/arena_ratings（wmain 里按 exe 位置解析）
static bool g_arena_loaded = false;   // 当前方案文件读坏时为 false：不自动保存，免得覆盖掉（已另存一份 .broken）
static bool g_arena_persist = true;   // false = 不读写任何评分文件（演示渲染）
static bool g_arena_recycle = true;   // 删除方案时移到回收站（--arena-test 设 false：直接删临时目录里的文件）
static bool g_arena_quick = false;    // 快速评分：不区分张数，一张卡一个评分（存 live/arena.ini 的 quick）
static std::wstring g_arena_msg;      // 竞技场页底部的状态提示
static bool g_arena_msg_err = false;
static void arena_set_msg(const std::wstring& m, bool err) { g_arena_msg = m; g_arena_msg_err = err; }
static std::wstring arena_user_dir() { return g_live_dir + L"\\arena"; }
static std::wstring arena_ini() { return g_live_dir + L"\\arena.ini"; }
static std::wstring arena_set_path(const std::wstring& name, bool builtin) {
    return (builtin ? g_arena_builtin_dir : arena_user_dir()) + L"\\" + name + L".json";
}
static std::wstring arena_file() { return arena_set_path(g_arena_set, g_arena_set_builtin); }
static bool arena_readonly() { return g_arena_set_builtin; }
static bool file_exists(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
// 选牌提示启用的评分方案（按启用顺序成列，最多 DRAFT_SETS_MAX 个）：current = 跟随竞技场页的当前方案；
// 其余按方案名（用户 / 内置）。存 live/arena.ini 的 draft_sets（“@” = 当前方案，“u:名” / “b:名”，用“|”分隔；没有这一行 = 只用当前方案）
struct DraftSetRef {
    std::wstring name;
    bool builtin = false, current = false;
    bool operator==(const DraftSetRef& o) const { return current == o.current && (current || (name == o.name && builtin == o.builtin)); }
};
static std::vector<DraftSetRef> g_draft_sets = {DraftSetRef{L"", false, true}};
static const int DRAFT_SETS_MAX = 4;
static std::string draft_sets_text() {
    std::string t;
    for (const auto& r : g_draft_sets) {
        if (!t.empty()) t += "|";
        t += r.current ? std::string("@") : (r.builtin ? "b:" : "u:") + narrow(r.name);
    }
    return t;
}
static void draft_sets_parse(const std::wstring& v) {
    g_draft_sets.clear();
    size_t a = 0;
    while (a <= v.size()) {
        size_t b = v.find(L'|', a);
        if (b == std::wstring::npos) b = v.size();
        const std::wstring e = v.substr(a, b - a);
        DraftSetRef r;
        if (e == L"@") r.current = true;
        else if (e.size() > 2 && (e.compare(0, 2, L"u:") == 0 || e.compare(0, 2, L"b:") == 0)) { r.builtin = e[0] == L'b'; r.name = e.substr(2); }
        else { a = b + 1; continue; }
        if ((int)g_draft_sets.size() < DRAFT_SETS_MAX && std::find(g_draft_sets.begin(), g_draft_sets.end(), r) == g_draft_sets.end())
            g_draft_sets.push_back(r);
        a = b + 1;
    }
}
// live/arena.ini 自己按 UTF-8 读写：WritePrivateProfileString 新建的 ini 是 ANSI 编码，方案名在非中文系统
// （或含 GBK 以外的字符时）会变成“?”，下次启动就找不到当前方案
static void arena_ini_save() {
    if (!g_arena_persist || g_live_dir.empty()) return;
    CreateDirectoryW(g_live_dir.c_str(), nullptr);
    write_file_atomic(arena_ini(), "[arena]\r\nquick=" + std::string(g_arena_quick ? "1" : "0") + "\r\nset=" + narrow(g_arena_set)
                                   + "\r\nset_builtin=" + (g_arena_set_builtin ? "1" : "0") + "\r\ndraft_sets=" + draft_sets_text() + "\r\n");
}
// 读 live/arena.ini 的 [arena] 段：键 → 值（UTF-8，可带 BOM）；没有文件时为空
static std::map<std::string, std::wstring> arena_ini_read() {
    std::map<std::string, std::wstring> kv;
    std::string text;
    if (!read_file(arena_ini(), text)) return kv;
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) text.erase(0, 3);
    std::istringstream in(text);
    std::string line;
    bool sec = false;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty() && line[0] == '[') { sec = line == "[arena]"; continue; }
        const size_t eq = line.find('=');
        if (sec && eq != std::string::npos) kv[line.substr(0, eq)] = widen(line.substr(eq + 1));
    }
    return kv;
}
static void arena_quick_save() { arena_ini_save(); }
// 方案名：去掉首尾空白；不能为空、不超过 32 个字符、不能含文件名非法字符、不能以“.”结尾、不能是设备名
static std::wstring arena_name_error(std::wstring& name) {
    while (!name.empty() && iswspace(name.back())) name.pop_back();
    while (!name.empty() && iswspace(name.front())) name.erase(name.begin());
    if (name.empty()) return L"方案名不能为空";
    if (name.size() > 32) return L"方案名最多 32 个字";
    for (wchar_t c : name) if (c < 32 || wcschr(L"\\/:*?\"<>|", c)) return L"方案名不能含 \\ / : * ? \" < > |";
    if (name.back() == L'.') return L"方案名不能以“.”结尾";
    std::wstring up = name;
    for (auto& c : up) c = (wchar_t)towupper(c);
    static const wchar_t* kDev[] = {L"CON", L"PRN", L"AUX", L"NUL", L"COM1", L"COM2", L"COM3", L"COM4", L"LPT1", L"LPT2", L"LPT3"};
    for (const wchar_t* d : kDev) if (up == d) return L"方案名不能是 " + up;
    return L"";
}
static bool arena_set_exists(const std::wstring& name, bool builtin) {
    for (const auto& s : g_arena_sets) if (s.builtin == builtin && _wcsicmp(s.name.c_str(), name.c_str()) == 0) return true;
    return false;
}
// 没被占用的用户方案名：base、base 2、base 3…
static std::wstring arena_free_name(const std::wstring& base) {
    if (!arena_set_exists(base, false)) return base;
    for (int k = 2;; ++k) {
        std::wstring n = base + L" " + std::to_wstring(k);
        if (!arena_set_exists(n, false)) return n;
    }
}
static std::vector<std::wstring> arena_list_dir(const std::wstring& dir) {
    std::vector<std::wstring> names;
    if (dir.empty()) return names;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*.json").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return names;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring n = fd.cFileName;
        if (n.size() <= 5 || _wcsicmp(n.c_str() + n.size() - 5, L".json") != 0) continue;   // *.json 也会匹配 *.json.bak 的短名
        names.push_back(n.substr(0, n.size() - 5));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(names.begin(), names.end());
    return names;
}
// 重新列出两个目录里的方案（当前方案即使还没写过文件也列出）
static void arena_scan_sets() {
    g_arena_sets.clear();
    if (g_arena_persist && !g_live_dir.empty())
        for (auto& n : arena_list_dir(arena_user_dir())) g_arena_sets.push_back({n, false});
    if (!g_arena_set_builtin && !arena_set_exists(g_arena_set, false)) {
        auto at = std::upper_bound(g_arena_sets.begin(), g_arena_sets.end(), g_arena_set,
                                   [](const std::wstring& n, const ArenaSet& x) { return n < x.name; });
        g_arena_sets.insert(at, {g_arena_set, false});
    }
    if (g_arena_persist) for (auto& n : arena_list_dir(g_arena_builtin_dir)) g_arena_sets.push_back({n, true});
    if (g_arena_set_builtin && !arena_set_exists(g_arena_set, true)) g_arena_sets.push_back({g_arena_set, true});
}
static bool arena_save() {
    if (!g_arena_persist || arena_readonly()) return true;            // 内置方案只读：不写 assets
    if (g_live_dir.empty()) return false;
    if (!g_arena_loaded) {
        arena_set_msg(L"方案“" + g_arena_set + L"”的文件损坏，改动未保存", true);
        return false;
    }
    CreateDirectoryW(g_live_dir.c_str(), nullptr);
    CreateDirectoryW(arena_user_dir().c_str(), nullptr);
    if (!write_file_atomic(arena_file(), arena_json(g_arena))) { arena_set_msg(L"保存失败：无法写入 " + arena_file(), true); return false; }
    return true;
}
// 打开一个方案：读进 g_arena，记为当前方案。文件不存在 = 空方案；读坏时另存 .broken 并停止自动保存
static void arena_open_set(const std::wstring& name, bool builtin) {
    g_arena.clear();
    g_arena_set = name;
    g_arena_set_builtin = builtin;
    g_arena_loaded = true;
    arena_ini_save();
    std::string text;
    if (!g_arena_persist || !read_file(arena_file(), text)) return;
    ArenaRatings m;
    ArenaImportStats st;
    std::string err;
    if (!arena_parse(text, m, st, err)) {
        if (!builtin) {
            CopyFileW(arena_file().c_str(), (arena_file() + L".broken").c_str(), FALSE);
            g_arena_loaded = false;
        }
        arena_set_msg(L"方案“" + name + L"”读取失败：" + widen(err)
                      + (builtin ? L"" : L"。可以导入（替换）一份评分来恢复"), true);
        return;
    }
    for (auto& kv : m) if (!kv.second.empty()) g_arena[kv.first] = std::move(kv.second);
}
// 启动：读开关与当前方案；旧版单文件迁成“默认”方案；记下的方案不存在时用第一个用户方案（都没有就是空的“默认”）
static void arena_load() {
    g_arena.clear();
    g_arena_loaded = true;
    if (g_live_dir.empty() || !g_arena_persist) { arena_scan_sets(); return; }
    const auto ini = arena_ini_read();
    auto ini_get = [&](const char* k) { auto it = ini.find(k); return it == ini.end() ? std::wstring() : it->second; };
    g_arena_quick = ini_get("quick") == L"1";
    if (ini.count("draft_sets")) draft_sets_parse(ini_get("draft_sets"));   // 要在 arena_open_set（会写 ini）之前
    const std::wstring legacy = g_live_dir + L"\\arena_ratings.json";
    std::wstring note;
    if (arena_list_dir(arena_user_dir()).empty() && file_exists(legacy)) {
        CreateDirectoryW(arena_user_dir().c_str(), nullptr);
        if (MoveFileExW(legacy.c_str(), arena_set_path(L"默认", false).c_str(), MOVEFILE_COPY_ALLOWED))
            note = L"以前的评分已转为方案“默认”";
    }
    std::wstring want = ini_get("set");
    const bool want_builtin = ini_get("set_builtin") == L"1";
    std::wstring name = L"默认";
    bool builtin = false;
    const auto users = arena_list_dir(arena_user_dir());
    if (!want.empty() && arena_name_error(want).empty() && file_exists(arena_set_path(want, want_builtin))) { name = want; builtin = want_builtin; }
    else if (!users.empty()) name = users[0];
    arena_open_set(name, builtin);
    arena_scan_sets();
    if (!note.empty() && g_arena_msg.empty()) arena_set_msg(note, false);
}
// 切换到已有的方案（先保存不需要：每次修改都已即时保存）
static void arena_switch(const std::wstring& name, bool builtin) {
    if (name == g_arena_set && builtin == g_arena_set_builtin) return;
    arena_set_msg(L"", false);
    arena_open_set(name, builtin);
    arena_scan_sets();
    if (g_arena_msg.empty())
        arena_set_msg(L"已切换到" + std::wstring(builtin ? L"内置方案“" : L"方案“") + name + L"”"
                      + (builtin ? L"（只读，复制后可编辑）" : L""), false);
}
// 新建用户方案：from = 初始评分（空 = 空方案）。返回是否成功（失败时已设提示）
static bool arena_create_set(std::wstring name, const ArenaRatings& from) {
    const std::wstring e = arena_name_error(name);
    if (!e.empty()) { arena_set_msg(e, true); return false; }
    if (arena_set_exists(name, false)) { arena_set_msg(L"已经有叫“" + name + L"”的方案了", true); return false; }
    if (g_arena_persist) {
        CreateDirectoryW(g_live_dir.c_str(), nullptr);
        CreateDirectoryW(arena_user_dir().c_str(), nullptr);
        if (!write_file_atomic(arena_set_path(name, false), arena_json(from))) {
            arena_set_msg(L"新建失败：无法写入 " + arena_set_path(name, false), true);
            return false;
        }
    }
    g_arena = from;
    g_arena_set = name;
    g_arena_set_builtin = false;
    g_arena_loaded = true;
    arena_ini_save();
    arena_scan_sets();
    return true;
}
static bool arena_rename_set(std::wstring name) {
    if (arena_readonly()) { arena_set_msg(L"内置方案不能改名", true); return false; }
    const std::wstring e = arena_name_error(name);
    if (!e.empty()) { arena_set_msg(e, true); return false; }
    if (name == g_arena_set) return true;
    if (arena_set_exists(name, false) && _wcsicmp(name.c_str(), g_arena_set.c_str()) != 0) {
        arena_set_msg(L"已经有叫“" + name + L"”的方案了", true);
        return false;
    }
    const std::wstring from = arena_file(), to = arena_set_path(name, false);
    if (g_arena_persist && file_exists(from) && !MoveFileExW(from.c_str(), to.c_str(), 0)) {
        arena_set_msg(L"改名失败：无法把 " + from + L" 改为 " + to, true);
        return false;
    }
    const std::wstring old = g_arena_set;
    g_arena_set = name;
    for (auto& r : g_draft_sets) if (!r.current && !r.builtin && r.name == old) r.name = name;   // 选牌提示启用的方案跟着改名
    arena_ini_save();
    arena_scan_sets();
    arena_set_msg(L"方案“" + old + L"”已改名为“" + name + L"”", false);
    return true;
}
// 删除当前用户方案（移到回收站）；之后切到第一个剩下的用户方案，没有就新建空的“默认”
static bool arena_delete_set() {
    if (arena_readonly()) { arena_set_msg(L"内置方案不能删除", true); return false; }
    const std::wstring old = g_arena_set, path = arena_file();
    if (g_arena_persist && file_exists(path) && !g_arena_recycle) DeleteFileW(path.c_str());
    else if (g_arena_persist && file_exists(path)) {
        std::wstring dbl = path + L'\0';                            // SHFileOperation 要求双 0 结尾
        SHFILEOPSTRUCTW op{};
        op.wFunc = FO_DELETE;
        op.pFrom = dbl.c_str();
        op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
        if (SHFileOperationW(&op) != 0 || op.fAnyOperationsAborted) { arena_set_msg(L"删除失败：" + path, true); return false; }
    }
    g_arena_sets.erase(std::remove_if(g_arena_sets.begin(), g_arena_sets.end(),
                                      [&](const ArenaSet& s) { return !s.builtin && s.name == old; }), g_arena_sets.end());
    g_draft_sets.erase(std::remove_if(g_draft_sets.begin(), g_draft_sets.end(),
                                      [&](const DraftSetRef& r) { return !r.current && !r.builtin && r.name == old; }), g_draft_sets.end());
    std::wstring next;
    for (const auto& s : g_arena_sets) if (!s.builtin) { next = s.name; break; }
    if (next.empty()) arena_create_set(L"默认", {});
    else arena_open_set(next, false);
    arena_scan_sets();
    arena_set_msg(L"已删除方案“" + old + L"”（在回收站里可以找回），当前方案：" + g_arena_set, false);
    return true;
}
// 选牌提示用的各方案评分：当前方案用内存里的 g_arena（编辑即时生效），其他方案读文件（按修改时间缓存）。仅 UI 线程
static const ArenaRatings* draft_set_ratings(const DraftSetRef& r) {
    if (r.current || (r.name == g_arena_set && r.builtin == g_arena_set_builtin)) return &g_arena;
    if (!g_arena_persist) return nullptr;
    struct Cached { FILETIME mt{}; ArenaRatings m; };
    static std::map<std::wstring, Cached> cache;
    const std::wstring path = arena_set_path(r.name, r.builtin);
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return nullptr;
    auto it = cache.find(path);
    if (it == cache.end() || CompareFileTime(&it->second.mt, &fa.ftLastWriteTime) != 0) {
        Cached c;
        c.mt = fa.ftLastWriteTime;
        std::string text, err;
        ArenaImportStats st;
        if (read_file(path, text)) arena_parse(text, c.m, st, err);   // 读坏的方案按空评分
        it = cache.insert_or_assign(path, std::move(c)).first;
    }
    return &it->second.m;
}
static std::wstring draft_set_label(const DraftSetRef& r) { return r.current ? g_arena_set : r.name; }
static DraftHint draft_hint_enabled(const DraftState& ds) {
    std::vector<const ArenaRatings*> sets;
    for (const auto& r : g_draft_sets) sets.push_back(draft_set_ratings(r));
    DraftHint h = draft_hint(ds, sets);
    for (const auto& r : g_draft_sets) h.cols.push_back(draft_set_label(r));
    return h;
}
static void arena_import_msg(const ArenaImportStats& st, int n, const std::wstring& head, const std::wstring& tail) {
    std::wstring msg = head + std::to_wstring(n) + L" 张卡、" + std::to_wstring(st.ranges) + L" 个区间";
    if (st.outside) msg += L"；" + std::to_wstring(st.outside) + L" 张不在当前卡池（已保留）";
    if (st.unknown) msg += L"；" + std::to_wstring(st.unknown) + L" 条对不上卡牌（已跳过）";
    if (st.bad) msg += L"；" + std::to_wstring(st.bad) + L" 个区间格式不对（已跳过）";
    if (st.over) msg += L"；" + std::to_wstring(st.over) + L" 个区间超出稀有度张数上限（已跳过）";
    if (st.clamped) msg += L"；" + std::to_wstring(st.clamped) + L" 个区间截到稀有度张数上限";
    arena_set_msg(msg + tail, st.unknown || st.bad || st.over || st.clamped);
}
static bool arena_read_import(const std::wstring& path, ArenaRatings& m, ArenaImportStats& st) {
    std::string text, err;
    if (!read_file(path, text)) { arena_set_msg(L"导入失败：无法读取 " + path, true); return false; }
    if (!arena_parse(text, m, st, err)) { arena_set_msg(L"导入失败：" + widen(err), true); return false; }
    return true;
}
// 导入到当前方案：replace = 先清空当前方案；否则只覆盖文件里有评分的卡（文件里 ratings 为 [] 的卡不动）。
// 导入前把当前方案文件备份为 <方案名>.json.bak。内置方案只读，不能导入
static void arena_import(const std::wstring& path, bool replace) {
    if (arena_readonly()) { arena_set_msg(L"内置方案只读：先“复制”成自己的方案，或用“导入为新方案”", true); return; }
    ArenaRatings m;
    ArenaImportStats st;
    if (!arena_read_import(path, m, st)) return;
    if (g_arena_persist && file_exists(arena_file())) CopyFileW(arena_file().c_str(), (arena_file() + L".bak").c_str(), FALSE);
    if (replace) g_arena.clear();
    int n = 0;
    for (auto& kv : m) {
        if (kv.second.empty()) continue;
        g_arena[kv.first] = std::move(kv.second);
        ++n;
    }
    g_arena_loaded = true;   // 导入后以导入结果为准（文件读坏时也能用导入恢复）
    if (arena_save())
        arena_import_msg(st, n, replace ? L"已替换为导入的评分：" : L"已导入（合并）：",
                         L"。原评分已自动备份");
}
// 导入为新方案：方案名取文件名（重名时加序号），导入后切换过去
static void arena_import_new(const std::wstring& path) {
    ArenaRatings m;
    ArenaImportStats st;
    if (!arena_read_import(path, m, st)) return;
    std::wstring base = path.substr(path.find_last_of(L"\\/") + 1);
    if (base.size() > 5 && _wcsicmp(base.c_str() + base.size() - 5, L".json") == 0) base.resize(base.size() - 5);
    if (!arena_name_error(base).empty()) base = L"导入的方案";
    ArenaRatings keep;
    int n = 0;
    for (auto& kv : m) if (!kv.second.empty()) { keep[kv.first] = std::move(kv.second); ++n; }
    const std::wstring name = arena_free_name(base);
    if (arena_create_set(name, keep)) arena_import_msg(st, n, L"已导入为新方案“" + name + L"”：", L"");
}
static void arena_export(const std::wstring& path) {
    if (write_file_atomic(path, arena_json(g_arena))) {
        int rated = 0;
        for (const auto& kv : g_arena) rated += kv.second.empty() ? 0 : 1;
        arena_set_msg(L"已导出方案“" + g_arena_set + L"”（" + std::to_wstring(rated) + L" 张卡的评分）：" + path, false);
    } else arena_set_msg(L"导出失败：无法写入 " + path, true);
}

