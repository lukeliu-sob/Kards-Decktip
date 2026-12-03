// app_cpp/src/poll.hpp — 后台轮询线程 poll_loop
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- deck book io
// 卡组本（g_decks，B-078）存在 live\decks.json：{"schema":1,"decks":[{id, name, main, ally, code, last_played}]}；
// last_played（Ticks）超出 double 精度，写成字符串。读一次（轮询线程开始时，或统计 / 对局记录页先用到时）
static std::wstring deck_book_path() { return g_live_dir + L"\\decks.json"; }
static void deck_book_load() {
    {
        std::lock_guard<std::mutex> lk(g_decks.mtx);
        if (g_decks.loaded) return;
        g_decks.loaded = true;
    }
    std::string body, err;
    JVal root;
    if (!read_file(deck_book_path(), body) || !json_parse(body, root, err)) return;
    const JVal* arr = root.get("decks");
    if (!arr || arr->t != JVal::ARR) return;
    auto str = [](const JVal& o, const char* k) { const JVal* x = o.get(k); return x && x->t == JVal::STR ? x->s : std::string(); };
    std::vector<UserDeck> in;
    for (const auto& e : arr->items) {
        UserDeck d;
        const JVal* id = e.get("id");
        if (!id || id->t != JVal::NUM) continue;
        d.id = (long long)id->n; d.name = str(e, "name"); d.main = str(e, "main"); d.ally = str(e, "ally"); d.code = str(e, "code");
        d.last_played = _atoi64(str(e, "last_played").c_str());
        in.push_back(std::move(d));
    }
    g_decks.merge(in);
    std::lock_guard<std::mutex> lk(g_decks.mtx);
    g_decks.dirty = false;
}
static void deck_book_save() {
    std::ostringstream o;
    {
        std::lock_guard<std::mutex> lk(g_decks.mtx);
        if (!g_decks.dirty) return;
        g_decks.dirty = false;
        o << "{\"schema\":1,\"decks\":[";
        bool first = true;
        for (const auto& [id, d] : g_decks.decks) {
            o << (first ? "\n" : ",\n") << "{\"id\":" << d.id << ",\"name\":\"" << MatchRecorder::esc(d.name) << "\",\"main\":\""
              << MatchRecorder::esc(d.main) << "\",\"ally\":\"" << MatchRecorder::esc(d.ally) << "\",\"code\":\"" << MatchRecorder::esc(d.code)
              << "\",\"last_played\":\"" << d.last_played << "\"}";
            first = false;
        }
        o << "\n]}\n";
    }
    CreateDirectoryW(g_live_dir.c_str(), nullptr);
    write_file_atomic(deck_book_path(), o.str());
}

// ---- poll thread
static void poll_loop() {
    deck_book_load();
    Reader reader;
    DeckWatch orient;                 // 牌库顶方向（引擎常量，跨局保留）+ 置顶记录
    bool attached = false;
    int read_fails = 0;               // 已连接后连续读取出错的帧数（READ_FAIL_GRACE）
    while (!g_app.stop.load()) {
        Snapshot s;
        if (g_app.reconnect.exchange(false)) { reader.detach(); attached = false; read_fails = 0; }
        try {
            if (!attached) { reader.attach(); attached = true; }
            s = reader.take_snapshot();
            read_fails = 0;
            orient.observe(s);            // 只用原始快照判定方向 / 置顶，不向下游泄露牌序
            TrackerView v = make_tracker_view(s, orient.top, &orient);
            bool save_decks = false;
            {
                std::lock_guard<std::mutex> lk(g_app.mtx);
                g_app.view = std::move(v);
                g_app.tracker.update(g_app.view);
                if (!g_app.view.s.decks.empty()) { deck_book_load(); g_decks.merge(g_app.view.s.decks); save_decks = true; }
                g_rec.update(g_app.view, g_app.tracker);
                g_draft_rec.update(g_app.view);
                oppdeck_poll(g_app.view);
                g_lb_log.update(g_app.view);
                g_app.status = std::wstring(L"已连接 · ") + widen(s.client) + L" 客户端";
                g_app.status_kind = 1;
                std::ostringstream d;
                if (!g_app.view.in_match) d << "不在对局中";
                else d << "回合 " << s.turn << " · 对方手牌 " << g_app.view.opp_hand_count
                       << " 张 · 对方牌库 " << g_app.view.opp_deck_count << " 张";
                g_app.unstable_run = s.stable ? 0 : g_app.unstable_run + 1;
                if (g_app.unstable_run >= UNSTABLE_SHOW) d << " · 读数持续不稳定：" << reader.last_read_error();
                g_app.status_detail = d.str();
                g_app.rev.fetch_add(1, std::memory_order_relaxed);
            }
            if (save_decks) deck_book_save();
            write_snapshot();
        } catch (const ReaderError& e) {
            std::string msg = e.what();
            // 已连接、游戏进程还在：多半是这一帧读到了正在回收的对象（实测对局中约每分钟一次）。保留连接、上一帧画面与
            // 读取层的缓存，下一帧重读；以前这里直接断开重连，界面清空 2～3 秒、读取层缓存重建，对局记录跟着出错
            if (attached && reader.process_alive() && ++read_fails < READ_FAIL_GRACE) {
                for (int i = 0; i < POLL_MS / 50 && !g_app.stop.load(); ++i) Sleep(50);
                continue;
            }
            if (attached) reader.detach();
            attached = false; read_fails = 0;
            bool write_waiting = false;
            {
                std::lock_guard<std::mutex> lk(g_app.mtx);
                g_rec.on_disconnect(&g_app.tracker, msg);
                g_app.unstable_run = 0;
                g_app.view = TrackerView();
                g_app.view.s.error = msg;
                bool changed = true;
                if (msg == MSG_NOT_RUNNING) {
                    changed = g_app.status_kind != 0 || g_app.status != WAITING || !g_app.status_detail.empty();
                    g_app.status = WAITING; g_app.status_kind = 0; g_app.status_detail.clear();
                    write_waiting = true;
                } else if (msg == MSG_MULTIPLE) {
                    g_app.status = widen(MSG_MULTIPLE); g_app.status_kind = 2;
                } else if (msg.rfind(MSG_UNSUPPORTED, 0) == 0) {
                    g_app.status = L"未知客户端构建 — 已停止连接"; g_app.status_kind = 2;
                    g_app.status_detail = msg.substr(strlen(MSG_UNSUPPORTED));
                } else {
                    g_app.status = std::wstring(L"读取错误：") + widen(msg); g_app.status_kind = 2;
                    g_app.status_detail.clear();
                }
                if (changed) g_app.rev.fetch_add(1, std::memory_order_relaxed);
            }
            if (write_waiting) write_status_snapshot("waiting_or_error", "\u7b49\u5f85\u6e38\u620f\u4e2d\u7684 KARDS \u5ba2\u6237\u7aef");
        } catch (const std::exception& e) {
            attached = false;
            std::lock_guard<std::mutex> lk(g_app.mtx);
            g_app.status = std::wstring(L"引擎错误：") + widen(e.what()); g_app.status_kind = 2;
            g_app.rev.fetch_add(1, std::memory_order_relaxed);
        }
        for (int i = 0; i < POLL_MS / 50 && !g_app.stop.load(); ++i) Sleep(50);
    }
    { std::lock_guard<std::mutex> lk(g_app.mtx); g_rec.finish("app_exit", &g_app.tracker); }
    reader.detach();
}

