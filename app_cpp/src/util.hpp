// app_cpp/src/util.hpp — 卡牌数据查询（.inc 表）、卡牌 id 规则、字符串编码
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- utilities
// 卡牌详情 / 衍生来源表（card_details.inc，按 id 排序生成）
static const CardKey* find_by_key(const std::string& key) {
    int lo = 0, hi = (int)kCardKeysCount - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(kCardKeys[mid].key, key.c_str());
        if (c == 0) return &kCardKeys[mid];
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return nullptr;
}
template <class T>
static const T* find_by_id(const T* arr, size_t n, const std::string& id) {
    int lo = 0, hi = (int)n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(arr[mid].id, id.c_str());
        if (c == 0) return &arr[mid];
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return nullptr;
}
// 去掉变体后缀（_bal 平衡版、_cam 战役版等）；与 gen_data_inc.py 的 VARIANT_RT 同一规则
static std::string strip_variant(const std::string& id) {
    if (const size_t bp = id.find("_brawl"); bp != std::string::npos) return id.substr(0, bp);
    const size_t p = id.rfind('_');
    if (p == std::string::npos) return id;
    const char* s = id.c_str() + p + 1;
    const size_t n = id.size() - p - 1;
    auto digits = [&](size_t off) {
        if (n < off) return false;
        for (size_t i = off; i < n; ++i) if (!isdigit((unsigned char)s[i])) return false;
        return true;
    };
    const bool hit = (n >= 3 && memcmp(s, "bal", 3) == 0 && digits(3))
                  || (n >= 3 && memcmp(s, "cam", 3) == 0 && digits(3))
                  || (n >= 4 && memcmp(s, "test", 4) == 0 && digits(4))
                  || (n >= 3 && memcmp(s, "new", 3) == 0 && digits(3))
                  || (n == 3 && memcmp(s, "tut", 3) == 0)
                  || (n == 5 && memcmp(s, "skirm", 5) == 0)
                  || (n == 3 && memcmp(s, "inv", 3) == 0)
                  || (n == 2 && memcmp(s, "eg", 2) == 0);
    return hit ? id.substr(0, p) : id;
}
// 拼写容错查找：游戏报出数据里没有的内部名（新卡 / 网站 id 与内部名拼写不同）时，
// 去掉 card_<类型>_ 前缀与变体后缀，依次按“字母数字归一”“辅音骨架”在 kCardKeys 里找唯一匹配
// （与 gen_data_inc.py 同一规则）。结果缓存（轮询线程与 UI 线程都会查，加锁）
static const CardDetail* detail_fuzzy(const std::string& id) {
    static std::mutex mtx;
    static std::map<std::string, const CardDetail*> cache;
    std::lock_guard<std::mutex> lk(mtx);
    auto it = cache.find(id);
    if (it != cache.end()) return it->second;
    const CardDetail* out = nullptr;
    size_t p = id.rfind("card_", 0) == 0 ? id.find('_', 5) : std::string::npos;
    if (p != std::string::npos) {
        std::string base = strip_variant(id.substr(p + 1));
        std::string n, s;
        for (char ch : base) if (isalnum((unsigned char)ch)) n += (char)tolower((unsigned char)ch);
        for (char ch : n) if (!strchr("aeiou", ch)) s += ch;
        for (const std::string& key : {"n" + n, "s" + s}) {
            if (key.size() <= 3) continue;
            if (const CardKey* k = find_by_key(key)) { out = &kCardDetails[k->idx]; break; }
        }
    }
    return cache[id] = out;
}
static const CardDetail* detail_of(const std::string& id) {
    if (id.empty()) return nullptr;
    if (const CardDetail* d = find_by_id(kCardDetails, kCardDetailsCount, id)) return d;
    return detail_fuzzy(id);
}
// 生成规则查找：数据里只登记了本体时，变体（如 card_event_overcast_bal）沿用本体的规则。结果缓存（加锁）。
// gen_of 只返回生成进出牌方自己手牌 / 卡组的规则；生成进对手那边的（enemy，如解放把“抵抗”洗入敌方卡组）用 gen_enemy_of，
// 不分方向用 gen_any（卡名是否确定、详情页说明）
static const CardGen* gen_any(const std::string& id) {
    if (id.empty()) return nullptr;
    if (const CardGen* g = find_by_id(kCardGens, kCardGensCount, id)) return g;
    static std::mutex mtx;
    static std::map<std::string, const CardGen*> cache;
    std::lock_guard<std::mutex> lk(mtx);
    auto it = cache.find(id);
    if (it != cache.end()) return it->second;
    std::string base = strip_variant(id);
    return cache[id] = base != id ? find_by_id(kCardGens, kCardGensCount, base) : nullptr;
}
// 竞技场卡池（data/draft_pool.json → kDraftPool，tools/build_draft_pool.py 生成）：不在卡池返回 nullptr。
// rarity 1 标准 2 限定 3 特殊 4 精英；nations = EFactionEnum 位掩码
static const DraftCard* draft_of(const std::string& id) {
    return id.empty() ? nullptr : find_by_id(kDraftPool, kDraftPoolCount, id);
}
// 总部卡的国家（data/hq_nations.json → kHqNations）：EFactionEnum，没有返回 0
static int hq_nation_of(const std::string& id) {
    if (id.empty()) return 0;
    const HqNation* h = find_by_id(kHqNations, kHqNationsCount, id);
    if (!h) {
        std::string base = strip_variant(id);
        if (base != id) h = find_by_id(kHqNations, kHqNationsCount, base);
    }
    return h ? h->nation : 0;
}
// 卡组代码标识（data/import_ids.json → kImportIds，tools/extract_import_ids.py 生成）：2 字符；没有返回 nullptr
static const char* import_id_of(const std::string& id) {
    if (id.empty()) return nullptr;
    const ImportId* m = find_by_id(kImportIds, kImportIdsCount, id);
    if (!m) {
        std::string base = strip_variant(id);
        if (base != id) m = find_by_id(kImportIds, kImportIdsCount, base);
    }
    return m ? m->code : nullptr;
}
static const CardGen* gen_of(const std::string& id) { const CardGen* g = gen_any(id); return g && !g->enemy ? g : nullptr; }
static const CardGen* gen_enemy_of(const std::string& id) { const CardGen* g = gen_any(id); return g && g->enemy ? g : nullptr; }
enum GenKind { GEN_FIXED = 0, GEN_FORECAST = 1, GEN_POOL = 2, GEN_NOTE = 3 };
// 天气（预报）：打出预报牌 → 先选系别（雨 / 风暴 / 晴，选择动画对双方公开）→ 再从该系 2/4/6 费三种里选一张
// （对方选了哪张不公开）→ 选择方下个回合开始时入手。天气牌内部名 card_event_<rain|storm|sunny><阶>_…，
// 系别由名字前缀给出；信息隔离层只放出系别（opp_weather），不放卡名
enum WeatherCat { WX_NONE = 0, WX_RAIN = 1, WX_STORM = 2, WX_SUNNY = 3 };
static const wchar_t* WX_NAMES[4] = {L"", L"雨", L"风暴", L"晴"};
static const char* WX_KEYS[4] = {"", "rain", "storm", "sunny"};
static int weather_cat(const std::string& id) {
    static const char* PFX = "card_event_";
    if (id.compare(0, strlen(PFX), PFX) != 0) return WX_NONE;
    for (int k = WX_RAIN; k <= WX_SUNNY; ++k) {
        size_t n = strlen(PFX) + strlen(WX_KEYS[k]);
        if (id.size() > n && id.compare(strlen(PFX), strlen(WX_KEYS[k]), WX_KEYS[k]) == 0 && isdigit((unsigned char)id[n]))
            return k;
    }
    return WX_NONE;
}
// 某系可能入手的天气牌（按 2 / 4 / 6 费；同名的几种形态只列本体）
static std::vector<std::string> weather_options(int wx) {
    switch (wx) {
    case WX_RAIN:  return {"card_event_rain2_deluge", "card_event_rain3_torrential_rain", "card_event_rain4_monsoon_rain"};
    case WX_STORM: return {"card_event_storm2_thunderstorm", "card_event_storm3_tropical_storm", "card_event_storm4_cyclone"};
    case WX_SUNNY: return {"card_event_sunny2_heatwave", "card_event_sunny3_jungle_fever", "card_event_sunny4_scorching_sun"};
    default: return {};
    }
}
// 卡牌实例 id 规则（实测）：开局套牌 / 总部为小号（< 1000）；局内生成的牌 = 生成回合 × 1000 + 本回合第几张生成
// （双方共用计数，如第 4 回合生成 4001、4002…）。变形 / 复制出的新实例同样走这个规则
static bool id_generated(int32_t id) { return id >= 1000; }
// 游戏的回合计数每方行动一次加 1；界面上双方都行动过才算一个完整回合：游戏回合 1、2 → 第 1 回合（0 = 开局前）
static int turn_round(int turn) { return turn <= 0 ? 0 : (turn + 1) / 2; }
static int id_gen_turn(int32_t id) { return id >= 1000 ? id / 1000 : -1; }
static int id_gen_seq(int32_t id) { return id >= 1000 ? id % 1000 : -1; }
// reserved 的卡（游戏类默认对象 isReserved，来自 tools/extract_generators.py）
static bool is_reserved_card(const std::string& id) {
    int lo = 0, hi = (int)kReservedCardsCount - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(kReservedCards[mid], id.c_str());
        if (c == 0) return true;
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return false;
}
// 预备模式：本局我方卡组里有 reserved 的开局牌（标准模式的卡组不能带 reserved 牌）。由 MatchTracker 每帧设置。
// 预备模式下服务器开发 / 随机会给 reserved 的牌，候选并入 rcands
static std::atomic<bool> g_reserve_mode{false};
static void split_ids(const char* s, std::vector<std::string>& out) {
    std::string str = s ? s : "";
    size_t a = 0;
    while (a < str.size()) {
        size_t b = str.find('|', a);
        if (b == std::string::npos) b = str.size();
        if (b > a) out.push_back(str.substr(a, b - a));
        a = b + 1;
    }
}
static std::vector<std::string> gen_cands(const CardGen* gn) {
    std::vector<std::string> out;
    if (!gn) return out;
    split_ids(gn->cands, out);
    if (g_reserve_mode.load()) split_ids(gn->rcands, out);
    return out;
}
// 当前模式下比规则池多出来的候选数（界面标注用）
static size_t gen_reserve_extra(const CardGen* gn) {
    if (!gn || !g_reserve_mode.load()) return 0;
    std::vector<std::string> r;
    split_ids(gn->rcands, r);
    return r.size();
}
// 多段开发（贝克街分队、直布罗陀巨岩、英国太平洋舰队…）：每段单独的说明与候选（当前模式下）。
// 不是多段开发时为空；界面分段查看，归因仍用 gen_cands 的合并候选
struct GenStage { std::string label; std::vector<std::string> cands; size_t reserve_extra = 0; };
static std::vector<GenStage> gen_stages(const CardGen* gn) {
    std::vector<GenStage> out;
    if (!gn) return out;
    for (size_t i = 0; i < kCardGenStagesCount; ++i) {
        const CardGenStage& s = kCardGenStages[i];
        if (strcmp(s.id, gn->id) != 0) continue;
        GenStage g;
        g.label = s.label;
        split_ids(s.cands, g.cands);
        if (g_reserve_mode.load()) {
            size_t n = g.cands.size();
            split_ids(s.rcands, g.cands);
            g.reserve_extra = g.cands.size() - n;
        }
        out.push_back(std::move(g));
    }
    return out;
}
// 玩家能确定是哪张牌：卡面指定、且只有 1 种可能
static std::string gen_certain(const CardGen* gn) {
    if (!gn || gn->kind != GEN_FIXED) return "";
    auto c = gen_cands(gn);
    return c.size() == 1 ? c[0] : "";
}
// 转换（ConvertCard，data/converters.json）：被转换的牌换成新实例（新 id），新牌的来源是执行转换的卡，
// 不是被转换的原卡。变体沿用本体
enum ConvZone { CONV_HAND = 0, CONV_DECK = 1, CONV_BOARD = 2 };
static const CardConv* conv_of(const std::string& id) {
    if (id.empty()) return nullptr;
    if (const CardConv* c = find_by_id(kCardConvs, kCardConvsCount, id)) return c;
    std::string base = strip_variant(id);
    return base != id ? find_by_id(kCardConvs, kCardConvsCount, base) : nullptr;
}
static std::vector<std::string> conv_into(const CardConv* cv) {
    std::vector<std::string> out;
    if (cv) split_ids(cv->into, out);
    return out;
}
// 转换结果玩家能确定：卡面指定且只有 1 种
static std::string conv_certain(const CardConv* cv) {
    auto c = conv_into(cv);
    return c.size() == 1 ? c[0] : "";
}

static std::string zh_of(const std::string& id) {
    if (const CardDetail* d = detail_of(id)) if (d->title[0]) return d->title;   // 悬停表卡名更准
    // 二分（kCardTitles 按 id 排序生成）
    int lo = 0, hi = (int)kCardTitlesCount - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(kCardTitles[mid].id, id.c_str());
        if (c == 0) {
            // 旧卡名表里有提取错位的垃圾值（两位导入码如“2L”、别的卡牌 id）：当作没有卡名
            std::string zh = kCardTitles[mid].zh;
            bool junk = zh.size() <= 2 || zh.rfind("card_", 0) == 0 || zh.find('_') != std::string::npos;
            return junk ? "" : zh;
        }
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return "";
}

static std::wstring widen(const std::string& utf8) {
    if (utf8.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), (int)utf8.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), (int)utf8.size(), w.data(), n);
    return w;
}
static std::string narrow(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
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
static std::string json_quoted(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 2);
    json_escape(o, s);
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

