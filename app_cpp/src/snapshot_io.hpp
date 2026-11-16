// app_cpp/src/snapshot_io.hpp — UI / 轮询线程共享状态 g_app，live/snapshot.json 输出
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- states
struct HoverInfo { RECT rc; std::wstring tip; };

struct AppState {
    std::mutex mtx;
    // 连接与快照
    std::wstring status = WAITING;
    int status_kind = 0;               // 0 等待 1 连接 2 错误
    std::string status_detail;
    // 连续读数不稳定的帧数：两次读 AllCardsInBattle 结果不同（游戏正在结算动画 / 效果，边读边改）。
    // 单帧不稳定很常见、下一帧就恢复，持续 UNSTABLE_SHOW 帧（约 2 秒）以上才在界面提示
    int unstable_run = 0;
    TrackerView view;                  // 最后一帧（已过滤）
    MatchTracker tracker;              // 本局累计记录
    std::vector<HoverInfo> hovers;     // 卡牌悬停矩形
    // 渲染缓存
    std::map<std::string, Gdiplus::Image*> images;
    std::atomic<bool> stop{false};
    std::atomic<bool> reconnect{false};   // “重新连接”按钮
};
static AppState g_app;
static HWND g_hwnd = nullptr;
static HWND g_tip = nullptr;

// ---- snapshot io
static std::wstring g_live_dir;     // 快照输出目录：exe 同目录 live（bin/ 时 ../live）
static std::wstring g_assets_dir;   // 初始化于 main：exe 同目录 assets，

static long long unix_ms() {
    FILETIME ft; GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u; u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
    return (long long)((u.QuadPart - 116444736000000000ULL) / 10000ULL);
}

static void write_status_snapshot(const std::string& status, const std::string& message) {
    CreateDirectoryW(g_live_dir.c_str(), nullptr);
    std::ostringstream out;
    out << "{\"schema\":1,\"status\":\"" << status << "\",\"captured_unix_ms\":" << unix_ms()
        << ",\"message\":\"" << message << "\"}";
    std::ofstream f(narrow(g_live_dir) + "\\snapshot.json", std::ios::binary);
    f << out.str();
}

static void write_snapshot() {
    std::lock_guard<std::mutex> lk(g_app.mtx);
    CreateDirectoryW(g_live_dir.c_str(), nullptr);
    const TrackerView& v = g_app.view;
    const Snapshot& s = v.s;
    const MatchTracker& tr = g_app.tracker;
    std::ostringstream out;
    out << "{\"schema\":3,\"mode\":\"tracker\",\"status\":\"" << (s.error.empty() ? "ok" : "error")
        << "\",\"client\":\"" << s.client << "\",\"pid\":" << s.pid
        << ",\"captured_unix_ms\":" << unix_ms()
        << ",\"meta\":{\"local_side\":" << s.local_side << ",\"turn\":" << s.turn
        << ",\"finished\":" << (s.finished ? "true" : "false")
        << ",\"revealed_supported\":" << (s.revealed_supported ? "true" : "false")
        << ",\"spawner_field\":\"" << s.spawner_prop << "\""
        << ",\"spawn_chosen_supported\":" << (s.spawn_chosen_supported ? "true" : "false")
        << ",\"deck_top\":\"" << DECK_TOP_NAMES[v.deck_top] << "\""
        << ",\"origin_baseline\":\"" << (!tr.baseline_set ? "none" : tr.baseline_exact ? "exact" : "approx") << "\""
        << ",\"reserve_mode\":" << (tr.reserve_mode ? "true" : "false")
        << "},\"opponent\":{\"hand_count\":" << v.opp_hand_count
        << ",\"deck_count\":" << v.opp_deck_count << "},\"zones\":{";
    auto emit_zone = [&](const Zone& z) {
        out << "[";
        bool f = true;
        for (const auto& c : z) {
            if (!f) out << ",";
            f = false;
            out << "{\"id\":" << c.id << ",\"name\":\"" << c.name << "\"";
            if (c.slot >= 0) out << ",\"slot\":" << c.slot;
            out << "}";
        }
        out << "]";
    };
    // 场上（总部/前线）不再输出：记牌器只给手牌 / 牌库 / 弃牌区
    for (int k = 0; k < 2; ++k) {
        int side = (k == 0) ? v.mine : v.opp;
        if (k) out << ",";
        out << "\"" << (k == 0 ? "mine" : "opponent") << "\":{";
        bool first = true;
        for (int l : {LOC_HAND, LOC_DECK, LOC_GRAVE}) {
            if (s.zones[side][l].empty()) continue;
            if (!first) out << ",";
            first = false;
            out << "\"" << LOC_NAMES[l] << "\":";
            emit_zone(s.zones[side][l]);
        }
        out << "}";
    }
    out << "},\"tracker\":{\"my_deck_total\":" << tr.my_deck_total << ",\"my_deck\":[";
    for (size_t i = 0; i < tr.my_deck.size(); ++i) {
        const auto& e = tr.my_deck[i];
        out << (i ? "," : "") << "{\"name\":\"" << e.name << "\",\"count\":" << e.count
            << ",\"shuffled_in\":" << e.shuffled;
        if (e.cost >= 0) out << ",\"cost\":" << e.cost;
        if (e.gen) {
            static const char* SRC_BY[5] = {"time_window", "play_order", "spawner_field", "spawn_timing", "convert"};
            out << ",\"generated\":true,\"source\":\"" << e.src << "\",\"source_exact\":" << (e.exact ? "true" : "false")
                << ",\"source_by\":\"" << (e.how >= 0 && e.how < 5 ? SRC_BY[e.how] : "") << "\"";
        }
        if (e.atk >= 0) out << ",\"attack\":" << e.atk << ",\"defense\":" << e.def;
        out << "}";
    }
    static const char* SECTION_NAMES[3] = {"opponent_deck", "opponent_hand", "my_deck"};
    out << "],\"known\":[";
    for (size_t i = 0; i < tr.known.size(); ++i) {
        const auto& k = tr.known[i];
        out << (i ? "," : "") << "{\"where\":\"" << SECTION_NAMES[k.section] << "\",\"id\":" << k.id
            << ",\"name\":\"" << k.name << "\",\"pos_from_top\":" << k.pos
            << ",\"why\":\"" << WHY_NAMES[k.why] << "\"}";
    }
    out << "],\"opponent_played\":[";
    for (size_t i = 0; i < tr.opp_groups.size(); ++i) {
        const auto& gp = tr.opp_groups[i];
        out << (i ? "," : "") << "{\"name\":\"" << gp.name << "\",\"first_turn\":" << gp.first_turn
            << ",\"copies\":" << gp.copies << ",\"last_origin\":\"" << ORIGIN_NAMES[gp.last_origin] << "\""
            << ",\"from_deck\":" << gp.from_deck
            << ",\"generated\":" << gp.generated << ",\"origin_unknown\":" << gp.unknown
            << ",\"now\":{\"board\":" << gp.on_board << ",\"discard\":" << gp.in_grave
            << ",\"hand\":" << gp.in_hand << ",\"deck\":" << gp.in_deck << ",\"gone\":" << gp.gone
            << "},\"cards\":[";
        for (size_t j = 0; j < gp.recs.size(); ++j) {
            const PlayedCopy& p = tr.opp_copies[gp.recs[j]];
            out << (j ? "," : "") << "{\"id\":" << p.id << ",\"first_turn\":" << p.first_turn
                << ",\"origin\":\"" << ORIGIN_NAMES[p.origin] << "\",\"now\":\""
                << (p.loc_now < 0 ? "gone" : LOC_NAMES[p.loc_now]) << "\"}";
        }
        out << "]}";
    }
    out << "],\"opponent_generated\":[";
    for (size_t i = 0; i < tr.gen_hints.size(); ++i) {
        const auto& h = tr.gen_hints[i];
        static const char* HOW_NAMES[5] = {"time_window", "play_order", "spawner_field", "spawn_timing", "convert"};
        out << (i ? "," : "") << "{\"id\":" << h.id << ",\"source\":\"" << h.src << "\",\"source_exact\":"
            << (h.exact ? "true" : "false") << ",\"source_by\":\"" << HOW_NAMES[h.how] << "\",\"turn\":" << h.turn
            << ",\"where\":\"" << LOC_NAMES[h.where] << "\",\"name\":\"" << h.name
            << "\",\"weather\":\"" << WX_KEYS[h.wx] << "\"}";
    }
    out << "]}}";
    std::ofstream f(narrow(g_live_dir) + "\\snapshot.json", std::ios::binary);
    f << out.str();
}

