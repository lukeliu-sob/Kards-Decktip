// app_cpp/src/ui_base.hpp — GDI+ 绘图原语、UI 风格、面板滚动与卡牌详情层
// 只由 main.cpp 按顺序 #include（仍是单翻译单元），不单独编译；只能使用排在前面的文件里的定义。
#pragma once

// ---- rendering
static std::wstring exe_dir() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring dir(buf);
    size_t slash = dir.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : dir.substr(0, slash);
}

                                    // 或 ../assets（bin/ 构建目录运行）

static Gdiplus::Image* load_card_art(const std::string& id) {
    static std::deque<std::string> order;
    static const size_t MAX_IMAGES = 512;
    auto it = g_app.images.find(id);
    if (it != g_app.images.end()) return it->second;
    std::wstring path = g_assets_dir + L"\\" + widen(id) + L".png";
    Gdiplus::Image* img = nullptr;
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
        img = new Gdiplus::Image(path.c_str());
    g_app.images[id] = img;    // 可为 null（无图）
    if (img) {
        order.push_back(id);
        while (order.size() > MAX_IMAGES) {
            auto old = g_app.images.find(order.front());
            order.pop_front();
            if (old != g_app.images.end()) { delete old->second; g_app.images.erase(old); }
        }
    }
    return img;
}

// ---- UI 风格
// 布局沿用原版截图 verification/ui/*.png（无边框圆角窗口、左侧栏 + 标题区 + 圆角卡片 + 圆角列表行），
// 配色为暗色主题：深紫灰底 + 玫瑰粉强调色。坐标均为 96 DPI 逻辑像素，绘制时按窗口 DPI 统一缩放。
namespace ui {
using Gdiplus::Color;
static const Color
    // 底色 / 容器（由深到浅：背景 < 侧栏 / 面板 < 抬升表面 < 列表行悬停）
    BG_TOP(0xFF1B1519), BG_BOT(0xFF141014), GLOW(0x30C24C80), GLOW2(0x266C4CA0),
    SIDEBAR(0xFF231B21), SIDEBAR2(0xFF1E171C), SIDEBAR_EDGE(0xFF34272F),
    CARD(0xFF221B20), CARD_EDGE(0xFF34282F), SURFACE(0xFF2D2329),
    ROW(0xFF2A2127), ROW_HOT(0xFF3A2632), HAIR(0xFF392C34),
    // 文字（由强到弱）
    TITLE(0xFFF7E6EE), HEAD(0xFFF1DDE7), NAME(0xFFE5D2DB), BODY(0xFFBDA3B0), NAV(0xFFB89DAB),
    SUB(0xFFA4899A), NUM(0xFFB08FA1), SMALL(0xFF86717C), LIGHT_TXT(0xFFD9BCCA), NAV_ACT(0xFFF5C4DA),
    // 强调色 / 标签 / 图标砖
    ACCENT(0xFFDE6A98), ACCENT2(0xFFF094B8), ACCENT_SOFT(0xFF3F2534), ACCENT_TXT(0xFFF59BC0),
    MUTED_BG(0xFF30272D), MUTED_TXT(0xFFB29AA6), TILE(0xFF33262E), TILE2(0xFF3D2D37), TILE_ICON(0xFF8C6A7C),
    // 其他
    WHITE(0xFFFFFFFF), OK(0xFF62C08F), WAIT(0xFFE6AF5C), ERR(0xFFE0636E), SCROLL(0x667A6070),
    SHADOW(0xFF000000), DIM(0xA00A0709), ART_EDGE(0x26FFFFFF), HAIR_HI(0xFF4A3842);
static const wchar_t* FONT = L"Microsoft YaHei UI";
}

enum ButtonId { BTN_NONE = 0, BTN_MIN, BTN_CLOSE, BTN_RECONNECT, BTN_TOPMOST, BTN_DETAIL_CLOSE, BTN_DETAIL_BACK,
                BTN_OVERLAY, BTN_CM_EXCLUDE /* 反制提示的次级开关：按本回合操作排除 */, BTN_OPP_INTEL /* 对方牌库窗的次级开关：牌库情报 */, BTN_STAGE0 = 100 /* 详情层多段开发的分段按钮：BTN_STAGE0 + 段号 */, BTN_STAGE_END = 108,
                BTN_PAGE0 = 120 /* 侧栏页面：BTN_PAGE0 + AppPage */,
                BTN_OVW0 = 130 /* 悬浮窗页：开关 BTN_OVW0 + 窗号 */, BTN_OVMIN0 = 160 /* 最小化 / 还原 */,
                BTN_OVRESET0 = 190 /* 复位位置 */, BTN_OVCAT0 = 220 /* 悬浮窗页左侧分类：BTN_OVCAT0 + 分类号 */,
                BTN_DRAFT_SET0 = 240 /* 选牌提示启用的评分方案：0 = 当前方案，k = g_arena_sets[k - 1]（至 299） */,
                // 竞技场页：筛选（国家 / 稀有度 / 是否已评分）、搜索框、评分区间输入框（+ 行号 × 3 + 列）/ 删除（+ 行号）、
                // 卡池列表行（BTN_AR_ROW0 + 筛选结果里的序号，放在最后，不设上限）
                BTN_AR_NAT0 = 300, BTN_AR_RAR0 = 320, BTN_AR_RATED0 = 330, BTN_AR_SEARCH = 340, BTN_AR_SEARCH_CLR,
                BTN_AR_ADD, BTN_AR_CLEAR, BTN_AR_IMPORT, BTN_AR_IMPORT_REPLACE, BTN_AR_EXPORT, BTN_AR_OPEN_DIR,
                BTN_AR_PREV, BTN_AR_NEXT, BTN_AR_QUICK /* 快速评分开关 */, BTN_AR_QUICK_FIELD /* 快速评分输入框 */,
                // 评分方案：更多（弹出菜单）/ 新建 / 复制 / 改名 / 删除 / 导入为新方案 / 方案名输入的确定、取消、输入框；
                // 方案胶囊 BTN_AR_SET0 + g_arena_sets 序号
                BTN_AR_SET_MORE, BTN_AR_SET_NEW, BTN_AR_SET_COPY, BTN_AR_SET_RENAME, BTN_AR_SET_DEL, BTN_AR_IMPORT_NEW,
                BTN_AR_NAME_OK, BTN_AR_NAME_CANCEL, BTN_AR_NAME_FIELD, BTN_AR_FIELD0 = 400, BTN_AR_DEL0 = 440,
                BTN_HI_REFRESH = 1900 /* 对局记录页：刷新 / 打开文件夹 / 复制卡组代码 */, BTN_HI_OPEN_DIR, BTN_HI_COPY_MY, BTN_HI_COPY_OPP,
                BTN_HI_REPORT_SAVE /* 导出战报 */, BTN_HI_REPORT_COPY /* 复制战报 */,
                BTN_HI_PERIOD0 = 1906 /* 对局记录页时间筛选：+ HistPeriod（至 1909） */,
                BTN_HI_MODE0 = 1910 /* 对局记录页模式筛选：0 = 全部，k = kHistModes[k - 1]，HIST_MODE_N + 1 = 锦标赛全部赛事（至 1999） */,
                BTN_AR_SET0 = 2000, BTN_AR_ROW0 = 10000, BTN_HI_ROW0 = 20000 /* 对局记录页列表行：+ g_hist 序号 */,
                // 选牌记录页（B-077）：刷新 / 导入 / 打开文件夹 / 逐轮翻页 / 导出 / 复制卡组代码；列表行 BTN_DR_ROW0 + g_drafts 序号，
                // 轮次行 BTN_DR_RD0 + picks 下标
                BTN_DR_REFRESH = 3000, BTN_DR_IMPORT, BTN_DR_OPEN_DIR, BTN_DR_FIRST, BTN_DR_PREV, BTN_DR_NEXT, BTN_DR_LAST,
                BTN_DR_EXPORT, BTN_DR_COPY,
                // 统计页（B-069）：模式行 BTN_ST_MODE0（0 = 全部，k = g_st_modes[k - 1]）/ 对阵分组 / 排行榜页签 BTN_ST_BOARD0 + 序号
                BTN_ST_MODE0 = 3100, BTN_ST_VS_MAIN = 3200, BTN_ST_VS_PAIR, BTN_ST_OPEN_DIR,
                BTN_ST_PERIOD0 = 3204 /* 统计页时间筛选：+ HistPeriod（至 3207） */, BTN_ST_BOARD0 = 3210,
                // 对手卡组页（B-089 / B-090）：名称 / 卡组代码输入框、添加、添加并加入备选、添加为变种、加入 / 移出备选、复制代码、删除、
                // 保留备选开关、清空备选、删除当前变种；变种标签 BTN_OD_VAR0 + 下标；列表行 BTN_OD_ROW0 + id，行内备选切换 BTN_OD_TOGGLE0 + id
                BTN_OD_NAME = 3300, BTN_OD_CODE, BTN_OD_ADD, BTN_OD_USE_ADD /* 添加并加入备选 */, BTN_OD_ADD_VAR /* 添加为当前卡组变种 */,
                BTN_OD_USE, BTN_OD_COPY, BTN_OD_DEL, BTN_OD_KEEP /* 对局后保留备选 */, BTN_OD_CLEAR /* 清空备选 */, BTN_OD_VAR_DEL /* 删除变种 */,
                BTN_OD_VAR0 = 3320,
                BTN_OD_ROW0 = 50000, BTN_OD_TOGGLE0 = 160000,
                BTN_DR_ROW0 = 30000, BTN_DR_RD0 = 40000 };
// 侧栏“工作台”的页面：实时记牌（四个面板）/ 悬浮窗（各悬浮窗的开关、最小化、复位）/ 竞技场（卡池评分）/ 选牌记录（竞技场逐轮回看）/
// 对局记录（历史对局）/ 对手卡组（赛前导入对手的卡组代码，B-089）/ 统计（胜率、对阵、排行榜）
enum AppPage { PAGE_LIVE = 0, PAGE_OVERLAY, PAGE_ARENA, PAGE_DRAFT, PAGE_HISTORY, PAGE_OPPDECK, PAGE_STATS, PAGE_COUNT };
static int g_page = PAGE_LIVE;
// 悬浮窗设置页（定义在悬浮窗代码之后）：总开关一栏 + 各窗一栏
static void draw_overlay_page(Gdiplus::Graphics& gfx, Gdiplus::RectF rMaster, Gdiplus::RectF rWins);
// 竞技场页（定义在悬浮窗设置页之后）：卡池列表 / 评分编辑 / 评分文件
static void draw_arena_page(Gdiplus::Graphics& gfx, Gdiplus::RectF rList, Gdiplus::RectF rEdit, Gdiplus::RectF rData);
// 对局记录页（定义在 wndproc 之前）：对局列表 / 双方卡组 / 详细记录
static void draw_history_page(Gdiplus::Graphics& gfx, Gdiplus::RectF rList, Gdiplus::RectF rDeck, Gdiplus::RectF rLog);
// 选牌记录页（B-077，定义在对局记录页之后）：记录列表 / 逐轮回看 / 卡组与每轮选择
static void draw_draft_page(Gdiplus::Graphics& gfx, Gdiplus::RectF rList, Gdiplus::RectF rRound, Gdiplus::RectF rDeck);
// 对手卡组页（B-089，定义在对局记录页之后）：卡组列表 / 导入 / 选中卡组的牌
static void draw_oppdeck_page(Gdiplus::Graphics& gfx, Gdiplus::RectF rList, Gdiplus::RectF rAdd, Gdiplus::RectF rDeck);
// 统计页（B-069，定义在选牌记录页之后）：各模式 / 套牌 / 对阵 / 排行榜
static void draw_stats_page(Gdiplus::Graphics& gfx, Gdiplus::RectF rMode, Gdiplus::RectF rDeck, Gdiplus::RectF rVs, Gdiplus::RectF rBoard);
struct UiButton { Gdiplus::RectF rc; int id; };
static std::vector<UiButton> g_buttons;        // 逻辑坐标；仅 UI 线程读写
static Gdiplus::PointF g_mouse(-1, -1);        // 逻辑坐标
static float g_scale = 1.0f;                   // DPI / 96
static bool g_topmost = false;
// 项目版本（发布包 Kards-Decktip-V2.x.zip）；侧栏底部显示。发布新版本时改 CMakeLists.txt 的 project VERSION 和 README 顶部
static const wchar_t* APP_VERSION = APP_VERSION_W;
static bool g_overlay_on = true;              // 游戏内叠加层开关（主窗口按钮 / Ctrl+Shift+K）

static void round_rect_path(Gdiplus::GraphicsPath& p, Gdiplus::RectF r, float rad) {
    float d = std::min(rad * 2, std::min(r.Width, r.Height));
    p.Reset();
    if (d <= 0) { p.AddRectangle(r); return; }
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
}
static void fill_round(Gdiplus::Graphics& g, Gdiplus::RectF r, float rad, Gdiplus::Color c) {
    Gdiplus::GraphicsPath p; round_rect_path(p, r, rad);
    Gdiplus::SolidBrush b(c); g.FillPath(&b, &p);
}
static void stroke_round(Gdiplus::Graphics& g, Gdiplus::RectF r, float rad, Gdiplus::Color c, float w = 1) {
    Gdiplus::GraphicsPath p; round_rect_path(p, r, rad);
    Gdiplus::Pen pen(c, w); g.DrawPath(&pen, &p);
}
// 渐变圆角填充（默认上→下；horizontal 为左→右）。画刷矩形外扩 1px，避免 GDI+ 渐变边缘回绕出杂色线
static void fill_round_grad(Gdiplus::Graphics& g, Gdiplus::RectF r, float rad, Gdiplus::Color a, Gdiplus::Color b,
                            bool horizontal = false) {
    if (r.Width <= 0 || r.Height <= 0) return;
    Gdiplus::GraphicsPath p; round_rect_path(p, r, rad);
    Gdiplus::RectF br(r.X - 1, r.Y - 1, r.Width + 2, r.Height + 2);
    Gdiplus::LinearGradientBrush lb(br, a, b, horizontal ? Gdiplus::LinearGradientModeHorizontal
                                                         : Gdiplus::LinearGradientModeVertical);
    g.FillPath(&lb, &p);
}
static Gdiplus::Color with_alpha(Gdiplus::Color c, BYTE a) { return Gdiplus::Color(a, c.GetR(), c.GetG(), c.GetB()); }
// 多层柔和投影（暗色主题下为黑色，alpha 按 3 倍放大），spread 为扩散半径，dy 为下移，alpha 为中心处累计不透明度的近似值
static void soft_shadow(Gdiplus::Graphics& g, Gdiplus::RectF r, float rad, float spread, float dy, BYTE alpha) {
    const int N = spread > 16 ? 7 : 4;               // 大扩散需要更多层，否则能看出分层台阶
    for (int i = 0; i < N; ++i) {
        float e = spread * (float)(N - i) / N;
        Gdiplus::RectF s(r.X - e * 0.6f, r.Y - e * 0.4f + dy, r.Width + e * 1.2f, r.Height + e * 1.2f);
        fill_round(g, s, rad + e * 0.6f, with_alpha(ui::SHADOW, (BYTE)std::max(1, std::min(255, alpha * 3) / N)));
    }
}
static void hline(Gdiplus::Graphics& g, float x0, float x1, float y, Gdiplus::Color c) {
    if (x1 <= x0) return;
    Gdiplus::Pen pen(c, 1.0f);
    g.DrawLine(&pen, x0, y, x1, y);
}
// 字体 / 排版格式缓存：GDI+ 每次新建 Font 很贵（每帧几百次文字）。仅 UI 线程使用
static Gdiplus::Font* font_of(float px, bool bold) {
    static std::map<int, Gdiplus::Font*> cache;
    int key = (int)(px * 10) * 2 + (bold ? 1 : 0);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    return cache[key] = new Gdiplus::Font(ui::FONT, px, bold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular,
                                          Gdiplus::UnitPixel);
}
static Gdiplus::StringFormat* format_of(int align, bool wrap) {
    static Gdiplus::StringFormat* cache[6] = {};
    Gdiplus::StringFormat*& sf = cache[align * 2 + (wrap ? 1 : 0)];
    if (!sf) {
        sf = new Gdiplus::StringFormat();
        sf->SetAlignment(align == 0 ? Gdiplus::StringAlignmentNear : align == 1 ? Gdiplus::StringAlignmentCenter
                                                                                : Gdiplus::StringAlignmentFar);
        sf->SetLineAlignment(wrap ? Gdiplus::StringAlignmentNear : Gdiplus::StringAlignmentCenter);
        if (!wrap) { sf->SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap); sf->SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter); }
    }
    return sf;
}
// 文本：单行，超出省略；align 0 左 1 中 2 右
static void text(Gdiplus::Graphics& g, const std::wstring& s, Gdiplus::RectF r, float px, Gdiplus::Color c,
                 bool bold = false, int align = 0, bool wrap = false) {
    if (s.empty()) return;
    Gdiplus::SolidBrush b(c);
    g.DrawString(s.c_str(), -1, font_of(px, bold), r, format_of(align, wrap), &b);
}
static float text_width(Gdiplus::Graphics& g, const std::wstring& s, float px, bool bold = false) {
    Gdiplus::RectF m;
    g.MeasureString(s.c_str(), -1, font_of(px, bold), Gdiplus::PointF(0, 0), &m);
    return m.Width;
}
// 胶囊标签，右对齐到 right；返回左边界
static float pill(Gdiplus::Graphics& g, const std::wstring& s, float right, float cy, Gdiplus::Color bg,
                  Gdiplus::Color fg, float px = 11) {
    float w = text_width(g, s, px, true) + 10;
    Gdiplus::RectF r(right - w, cy - 9.5f, w, 19);
    fill_round(g, r, 9.5f, bg);
    stroke_round(g, r, 9.5f, with_alpha(fg, 0x2A));
    text(g, s, Gdiplus::RectF(r.X, r.Y + 0.5f, r.Width, r.Height), px, fg, true, 1);
    return r.X;
}
// 标签两档：strong = 强调色淡底 + 强调色字；否则中性淡底 + 灰紫字
static float tag(Gdiplus::Graphics& g, const std::wstring& s, float right, float cy, bool strong, float px = 10.5f) {
    return pill(g, s, right, cy, strong ? ui::ACCENT_SOFT : ui::MUTED_BG, strong ? ui::ACCENT_TXT : ui::MUTED_TXT, px);
}
// 数量徽章“×n”：n>1 时强调色淡底，n==1 时只显示淡色文字。右对齐到 right
static void count_chip(Gdiplus::Graphics& g, int n, float right, float cy) {
    std::wstring s = L"×" + std::to_wstring(n);
    float w = std::max(30.f, text_width(g, s, 13, true) + 12);
    Gdiplus::RectF r(right - w, cy - 11, w, 22);
    if (n > 1) {
        fill_round(g, r, 11, ui::ACCENT_SOFT);
        text(g, s, r, 13, ui::ACCENT_TXT, true, 1);
    } else {
        text(g, s, r, 13, ui::SMALL, true, 1);
    }
}
// 原版的“文档”图标（圆角矩形 + 两条横线）
static void doc_icon(Gdiplus::Graphics& g, float cx, float cy, float h, Gdiplus::Color c, float w = 1.6f) {
    float wd = h * 0.74f;
    stroke_round(g, Gdiplus::RectF(cx - wd / 2, cy - h / 2, wd, h), h * 0.22f, c, w);
    Gdiplus::Pen pen(c, w);
    pen.SetStartCap(Gdiplus::LineCapRound); pen.SetEndCap(Gdiplus::LineCapRound);
    g.DrawLine(&pen, cx - wd * 0.22f, cy - h * 0.08f, cx + wd * 0.22f, cy - h * 0.08f);
    g.DrawLine(&pen, cx - wd * 0.22f, cy + h * 0.16f, cx + wd * 0.22f, cy + h * 0.16f);
}
// 卡图圆角缩略图；无图时画原版图标砖
// 卡图缩略图缓存：按设备像素尺寸预先缩放、裁好圆角、描好边（32bppPARGB），绘制时 1:1 贴图，
// 不再每帧做双三次缩放 + 路径裁剪。仅 UI 线程使用；DPI 变化时按新尺寸另建条目
static Gdiplus::Bitmap* tile_bitmap(const std::string& name, int w, int h, float rad_px) {
    static std::map<std::string, Gdiplus::Bitmap*> cache;
    static std::deque<std::string> order;
    static const size_t MAX_TILES = 512;
    std::string key = name + "#" + std::to_string(w) + "x" + std::to_string(h) + "r" + std::to_string((int)rad_px);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    Gdiplus::Image* img = load_card_art(name);
    Gdiplus::Bitmap* bmp = nullptr;
    if (img && w > 0 && h > 0) {
        bmp = new Gdiplus::Bitmap(w, h, PixelFormat32bppPARGB);
        Gdiplus::Graphics bg(bmp);
        bg.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        bg.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        bg.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        Gdiplus::RectF r(0, 0, (float)w, (float)h);
        Gdiplus::GraphicsPath p; round_rect_path(p, r, rad_px);
        Gdiplus::TextureBrush tb(img, Gdiplus::WrapModeClamp);   // 用纹理画刷填圆角路径：边缘抗锯齿
        // 等比“铺满”：按较大的缩放比填满目标，居中裁掉多余部分（非正方形目标不变形）
        float sc = std::max((float)w / img->GetWidth(), (float)h / img->GetHeight());
        Gdiplus::Matrix fit(sc, 0, 0, sc, (w - img->GetWidth() * sc) / 2, (h - img->GetHeight() * sc) / 2);
        tb.SetTransform(&fit);
        bg.FillPath(&tb, &p);
        Gdiplus::Pen pen(ui::ART_EDGE, 1.0f);
        Gdiplus::GraphicsPath p2; round_rect_path(p2, Gdiplus::RectF(0.5f, 0.5f, w - 1.0f, h - 1.0f), rad_px);
        bg.DrawPath(&pen, &p2);
    }
    cache[key] = bmp;
    if (bmp) {
        order.push_back(key);
        while (order.size() > MAX_TILES) {
            auto old = cache.find(order.front());
            order.pop_front();
            if (old != cache.end()) { delete old->second; cache.erase(old); }
        }
    }
    return bmp;
}
// scale：当前 Graphics 的“逻辑→设备”缩放（须为纯缩放、无平移）；<=0 用主窗口的 g_scale
static void card_tile(Gdiplus::Graphics& g, const std::string& name, Gdiplus::RectF r, float rad, float scale = 0) {
    const float sc = scale > 0 ? scale : g_scale;
    Gdiplus::Bitmap* bmp = nullptr;
    int dx = (int)lround(r.X * sc), dy = (int)lround(r.Y * sc);
    int dw = (int)lround(r.Width * sc), dh = (int)lround(r.Height * sc);
    if (!name.empty()) bmp = tile_bitmap(name, dw, dh, rad * sc);
    if (bmp) {
        // 设备像素 1:1 贴图（暂时去掉缩放变换；裁剪区保持不变）
        Gdiplus::Matrix m; g.GetTransform(&m);
        g.ResetTransform();
        g.DrawImage(bmp, Gdiplus::Rect(dx, dy, dw, dh), 0, 0, dw, dh, Gdiplus::UnitPixel);
        g.SetTransform(&m);
    } else {
        fill_round_grad(g, r, rad, ui::TILE2, ui::TILE);
        doc_icon(g, r.X + r.Width / 2, r.Y + r.Height / 2, r.Height * 0.42f, ui::TILE_ICON, r.Height > 60 ? 2.2f : 1.4f);
    }
}
static bool hovered(const Gdiplus::RectF& r) { return r.Contains(g_mouse); }
static RECT to_rect(const Gdiplus::RectF& r) {
    return {(LONG)r.X, (LONG)r.Y, (LONG)(r.X + r.Width), (LONG)(r.Y + r.Height)};
}

static const wchar_t* origin_label(int o) {
    return o == ORIGIN_DECK ? L"套牌内" : o == ORIGIN_DECK_GUESS ? L"套牌内?"
         : o == ORIGIN_GENERATED ? L"局内衍生" : L"来源未知";
}

static std::wstring card_label(const std::string& name, int32_t id) {
    std::string zh = zh_of(name);
    if (zh.empty()) zh = name.empty() ? ("#" + std::to_string(id)) : name;
    return widen(zh);
}
// 衍生来源的说明：“由 X 转换” / “来自 X”（精确）/ “推测来自 X”；src 空时为空
static std::wstring src_text(const std::string& src, int how, bool exact) {
    if (src.empty()) return L"";
    if (how == HOW_CONVERT) return L"由 " + card_label(src, 0) + L" 转换";
    return (exact ? L"来自 " : L"推测来自 ") + card_label(src, 0);
}
// 我方牌库行的来源：开局套牌为空；衍生牌给来源，来源未知时注明
static std::wstring deck_src_note(const DeckEntry& e) {
    if (!e.gen) return L"";
    return e.src.empty() ? L"衍生 · 来源未知" : src_text(e.src, e.how, e.exact);
}
// 改了我方某张牌的花费、但不知道是哪张（雷暴等随机效果 / 日志没对上被选中的牌）
static std::wstring cost_note_text(const MatchTracker::CostNote& n) {
    return (n.turn >= 0 ? L"T" + std::to_wstring(turn_round(n.turn)) + L" " : L"") + card_label(n.src, 0) + L"：" + n.what + L"，" + n.tail;
}
// 我方牌库行：费用被效果改过时注明（“花费 0（卡面 4）”）；没改过 / 读不到时为空
static std::wstring deck_cost_note(const DeckEntry& e) {
    const CardDetail* d = detail_of(e.name);
    if (e.cost < 0 || !d || d->cost < 0 || d->cost == e.cost) return L"";
    return L"花费 " + std::to_wstring(e.cost) + L"（卡面 " + std::to_wstring(d->cost) + L"）";
}
// 某系天气的可能选项：“暴雨 2 / 骤雨 4 / 季风雨 6”（with_cost = false 时只列卡名）
static std::wstring weather_options_label(int wx, bool with_cost = true) {
    std::wstring s;
    for (const auto& c : weather_options(wx)) {
        s += (s.empty() ? L"" : L" / ") + card_label(c, 0);
        if (with_cost) if (const CardDetail* d = detail_of(c)) if (d->cost >= 0) s += L" " + std::to_wstring(d->cost);
    }
    return s;
}
static std::wstring card_tip(const std::string& name, int32_t id, const std::wstring& extra) {
    std::ostringstream t;
    t << zh_of(name) << "\n" << name;
    if (id) t << "\nid=" << id;
    std::wstring w = widen(t.str());
    if (!extra.empty()) w += L"\n" + extra;
    if (!name.empty()) w += L"\n（点击查看详情）";
    return w;
}

// 面板标题 + 右侧计数（外观见 panel_chrome）；返回内容区
static Gdiplus::RectF panel(Gdiplus::Graphics& g, Gdiplus::RectF r, const std::wstring& title, const std::wstring& count) {
    text(g, title, Gdiplus::RectF(r.X + 30, r.Y + 13, r.Width - 48, 28), 16, ui::HEAD, true);
    if (!count.empty()) {
        float cw = text_width(g, count, 11, true) + 14;
        Gdiplus::RectF cr(r.X + r.Width - 18 - cw, r.Y + 17, cw, 20);
        fill_round(g, cr, 10, ui::MUTED_BG);
        text(g, count, cr, 11, ui::MUTED_TXT, true, 1);
    }
    return Gdiplus::RectF(r.X + 12, r.Y + 60, r.Width - 24, r.Height - 72);
}
// 面板外观（投影 / 白底 / 描边 / 标题竖条 / 分隔线）：静态，烘焙进背景缓存位图
static void panel_chrome(Gdiplus::Graphics& g, Gdiplus::RectF r) {
    soft_shadow(g, r, 18, 14, 4, 0x16);
    fill_round(g, r, 18, ui::CARD);
    stroke_round(g, r, 18, ui::CARD_EDGE);
    fill_round_grad(g, Gdiplus::RectF(r.X + 18, r.Y + 19, 4, 17), 2, ui::ACCENT2, ui::ACCENT);
    hline(g, r.X + 18, r.X + r.Width - 18, r.Y + 50.5f, ui::HAIR);
}
// 原版列表行：编号列 + 图标砖 + 名称/副行；返回行矩形
static Gdiplus::RectF list_row(Gdiplus::Graphics& g, Gdiplus::RectF r, const std::wstring& badge, Gdiplus::Color badge_c,
                               const std::string& art, const std::wstring& name, const std::wstring& sub,
                               float right_pad, int hl = -1) {
    bool hot = hl < 0 ? hovered(r) : hl != 0;
    fill_round(g, r, 10, hot ? ui::ROW_HOT : ui::ROW);
    stroke_round(g, r, 10, hot ? with_alpha(ui::ACCENT, 0x40) : ui::HAIR);
    if (hot) fill_round_grad(g, Gdiplus::RectF(r.X + 1.5f, r.Y + 9, 3, r.Height - 18), 1.5f, ui::ACCENT2, ui::ACCENT);
    float bx = badge.empty() ? r.X + 10 : r.X + 40;    // 无编号列时图标砖左移，不留空白
    if (!badge.empty()) text(g, badge, Gdiplus::RectF(r.X + 4, r.Y, 34, r.Height), 11.5f, badge_c, true, 1);
    float t = r.Height - 12;
    card_tile(g, art, Gdiplus::RectF(bx, r.Y + 6, t, t), 7);
    float nx = bx + t + 10, nw = r.Width - (nx - r.X) - right_pad;
    if (sub.empty()) {
        text(g, name, Gdiplus::RectF(nx, r.Y, nw, r.Height), 13, ui::NAME);
    } else {
        text(g, name, Gdiplus::RectF(nx, r.Y + 3, nw, r.Height / 2), 13, ui::NAME);
        text(g, sub, Gdiplus::RectF(nx, r.Y + r.Height / 2 - 1, nw, r.Height / 2 - 2), 10.5f, ui::SMALL);
    }
    return r;
}
static void add_button(Gdiplus::Graphics& g, Gdiplus::RectF r, const std::wstring& label, int id, bool primary) {
    bool h = hovered(r);
    if (primary) {
        soft_shadow(g, r, r.Height / 2, 8, 3, 0x30);
        fill_round_grad(g, r, r.Height / 2, h ? ui::ACCENT : ui::ACCENT2, h ? ui::ACCENT_TXT : ui::ACCENT, true);
    } else {
        fill_round(g, r, r.Height / 2, h ? ui::ACCENT_SOFT : ui::SURFACE);
        stroke_round(g, r, r.Height / 2, h ? with_alpha(ui::ACCENT, 0x55) : ui::CARD_EDGE);
    }
    text(g, label, r, 12.5f, primary ? ui::WHITE : (h ? ui::ACCENT_TXT : ui::LIGHT_TXT), true, 1);
    g_buttons.push_back({r, id});
}

// ---- 面板滚动
// 每个面板的内容区都可滚动：滚轮（悬停在面板上）或拖动右侧滚动条。逻辑坐标；仅 UI 线程读写。
enum PanelId { PNL_MY_DECK = 0, PNL_OPP_DECK, PNL_HINTS, PNL_PLAYED, PNL_DETAIL, PNL_ARENA, PNL_ARENA_EDIT, PNL_OVERLAY,
               PNL_HIST, PNL_HIST_DECK, PNL_HIST_LOG, PNL_DRAFT, PNL_DRAFT_DECK, PNL_DRAFT_ROUNDS,
               PNL_OD_LIST, PNL_OD_DECK,
               PNL_ST_MODE, PNL_ST_DECK, PNL_ST_VS, PNL_ST_BOARD, PNL_COUNT };
// 点击卡牌 → 详情层。g_clicks 每帧重建（逻辑坐标）；详情层打开时只登记详情层内的点击
struct ClickInfo { Gdiplus::RectF rc; std::string card; };
static std::vector<ClickInfo> g_clicks;
static std::vector<std::string> g_detail;       // 详情栈（卡牌 id），空 = 未打开
static int g_detail_stage = 0;                  // 多段开发：详情层正在看第几段（换卡 / 返回时归零）
static Gdiplus::RectF g_detail_box;
static const float SCROLLBAR_W = 10;
struct PanelScroll {
    Gdiplus::RectF frame, view, track, thumb;   // 面板外框 / 内容可视区 / 滚动条轨道 / 滑块
    float off = 0, content = 0;
    bool scrollable() const { return content > view.Height + 0.5f; }
    float max_off() const { return std::max(0.f, content - view.Height); }
    void clamp() { off = std::max(0.f, std::min(off, max_off())); }
};
static PanelScroll g_scroll[PNL_COUNT];
static int g_drag = -1;                          // 正在拖动滚动条的面板
static float g_drag_y0 = 0, g_drag_off0 = 0;

struct Scroller {
    Gdiplus::Graphics& gr;
    PanelScroll& ps;
    float y;                                     // 内容游标（屏幕逻辑坐标）
    Gdiplus::Region saved;
    Scroller(Gdiplus::Graphics& gfx, int id, Gdiplus::RectF frame, Gdiplus::RectF view)
        : gr(gfx), ps(g_scroll[id]) {
        ps.frame = frame; ps.view = view;
        ps.clamp();
        gr.GetClip(&saved);
        gr.SetClip(view, Gdiplus::CombineModeIntersect);
        y = view.Y - ps.off;
    }
    float x() const { return ps.view.X; }
    float w() const { return ps.view.Width - SCROLLBAR_W; }      // 右侧留给滚动条
    bool visible(const Gdiplus::RectF& r) const { return r.Y + r.Height > ps.view.Y && r.Y < ps.view.Y + ps.view.Height; }
    bool hot(const Gdiplus::RectF& r) const { return hovered(r) && ps.view.Contains(g_mouse); }
    void hover(const Gdiplus::RectF& r, const std::wstring& tip) {
        Gdiplus::RectF c;
        if (Gdiplus::RectF::Intersect(c, r, ps.view)) ::g_app.hovers.push_back({to_rect(c), tip});
    }
    void click(const Gdiplus::RectF& r, const std::string& card) {
        Gdiplus::RectF c;
        if (!card.empty() && Gdiplus::RectF::Intersect(c, r, ps.view)) g_clicks.push_back({c, card});
    }
    // 分组小标题
    void section(const std::wstring& title, const std::wstring& right = L"") {
        Gdiplus::RectF r(x() + 4, y, w() - 8, 22);
        if (visible(r)) {
            text(gr, title, r, 11, ui::SUB, true);
            float x0 = r.X + text_width(gr, title, 11, true) + 6, x1 = r.X + r.Width;
            if (!right.empty()) {
                text(gr, right, r, 10.5f, ui::SMALL, false, 2);
                x1 -= text_width(gr, right, 10.5f) + 6;
            }
            hline(gr, x0, x1, r.Y + r.Height / 2 + 0.5f, ui::HAIR);   // 标题与计数之间的细分隔线
        }
        y += 25;
    }
    void note(const std::wstring& s, float h = 26) {
        Gdiplus::RectF r(x() + 4, y, w() - 8, h);
        if (visible(r)) text(gr, s, r, 11.5f, ui::SMALL, false, 0, h > 26);
        y += h + 4;
    }
    void finish() {
        ps.content = y - (ps.view.Y - ps.off);
        ps.clamp();
        gr.SetClip(&saved, Gdiplus::CombineModeReplace);
        ps.track = Gdiplus::RectF(ps.view.X + ps.view.Width - 6, ps.view.Y, 6, ps.view.Height);
        if (!ps.scrollable()) { ps.thumb = Gdiplus::RectF(); return; }
        float th = std::max(28.f, ps.view.Height * ps.view.Height / ps.content);
        float ty = ps.view.Y + (ps.view.Height - th) * (ps.off / ps.max_off());
        ps.thumb = Gdiplus::RectF(ps.track.X, ty, 6, th);    // 命中区仍按 6px 宽
        bool hl = g_drag >= 0 ? (&g_scroll[g_drag] == &ps)
                              : Gdiplus::RectF(ps.track.X - 6, ps.track.Y, 18, ps.track.Height).Contains(g_mouse);
        if (hl) fill_round(gr, ps.track, 3, with_alpha(ui::ACCENT, 0x14));
        float tw = hl ? 6.f : 4.f;                           // 细滚动条，悬停时加宽
        fill_round(gr, Gdiplus::RectF(ps.track.X + 6 - tw, ty, tw, th), tw / 2, hl ? ui::ACCENT : ui::SCROLL);
    }
};

static const wchar_t* origin_short(int o) {
    return o == ORIGIN_DECK ? L"套牌" : o == ORIGIN_DECK_GUESS ? L"套牌?" : o == ORIGIN_GENERATED ? L"衍生" : L"未知";
}
static const wchar_t* WHY_LBL[4] = {L"明牌", L"曾公开", L"置顶", L"洗入"};
static const wchar_t* WHY_TIP[4] = {L"游戏里已公开（如情报揭示）", L"本局曾公开过，之后回到隐藏区",
                                    L"效果将这张确定的卡牌置于牌库顶", L"效果将这张卡洗入牌库（位置未知）"};

static float text_height(Gdiplus::Graphics& g, const std::wstring& s, float width, float px) {
    Gdiplus::Font f(ui::FONT, px, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat sf;
    Gdiplus::RectF m;
    g.MeasureString(s.c_str(), -1, &f, Gdiplus::RectF(0, 0, width, 10000), &sf, &m);
    return m.Height;
}
static std::wstring first_line(const char* s) {
    std::string t = s ? s : "";
    size_t n = t.find('\n');
    return widen(n == std::string::npos ? t : t.substr(0, n));
}
static std::wstring stats_line(const CardDetail* d) {
    if (!d) return L"";
    std::wstring s;
    if (d->cost >= 0) s += L"花费 " + std::to_wstring(d->cost);
    if (d->op >= 0) s += L" · 行动 " + std::to_wstring(d->op);
    if (d->atk >= 0 && d->def >= 0) s += L" · 攻 " + std::to_wstring(d->atk) + L" / 防 " + std::to_wstring(d->def);
    return s;
}

// 卡牌详情层：描述 + 数值；来源卡再列出衍生 / 开发的可能选项（可继续点开，“返回”回到上一张）
static void draw_detail(Gdiplus::Graphics& gfx, float W, float H) {
    if (g_detail.empty()) { g_detail_box = Gdiplus::RectF(); return; }
    g_app.hovers.clear(); g_clicks.clear(); g_buttons.clear();   // 背后的面板不可交互
    { Gdiplus::SolidBrush dim(ui::DIM); gfx.FillRectangle(&dim, 0.f, 0.f, W, H); }
    float bw = std::min(580.f, W - 80), bh = std::min(700.f, H - 60);
    Gdiplus::RectF box((W - bw) / 2, (H - bh) / 2, bw, bh);
    g_detail_box = box;
    soft_shadow(gfx, box, 22, 24, 8, 0x46);
    fill_round(gfx, box, 22, ui::CARD);
    {   // 顶部淡色渐变头图带（仅上半圆角）
        Gdiplus::GraphicsPath clip; round_rect_path(clip, box, 22);
        Gdiplus::Region saved; gfx.GetClip(&saved);
        gfx.SetClip(&clip, Gdiplus::CombineModeIntersect);
        Gdiplus::RectF band(box.X, box.Y, box.Width, 136);
        Gdiplus::LinearGradientBrush lb(Gdiplus::RectF(band.X, band.Y - 1, band.Width, band.Height + 2),
                                        ui::ACCENT_SOFT, ui::CARD, Gdiplus::LinearGradientModeVertical);
        gfx.FillRectangle(&lb, band);
        gfx.SetClip(&saved, Gdiplus::CombineModeReplace);
    }
    stroke_round(gfx, box, 22, ui::HAIR_HI);   // 比面板描边亮一档，和暗化后的背景分开

    const std::string id = g_detail.back();
    const CardDetail* d = detail_of(id);
    const CardGen* gn = gen_any(id);
    Gdiplus::RectF art(box.X + 26, box.Y + 26, 88, 88);
    soft_shadow(gfx, art, 14, 10, 4, 0x28);
    card_tile(gfx, id, art, 14);
    float tx = box.X + 132, tw = box.Width - 132 - 120;
    text(gfx, card_label(id, 0), Gdiplus::RectF(tx, box.Y + 26, tw + 60, 32), 21, ui::TITLE, true);
    std::wstring meta;
    if (d) for (const char* p : {d->type, d->nation, d->rarity})
        if (p && p[0]) meta += (meta.empty() ? L"" : L" · ") + widen(p);
    text(gfx, meta.empty() ? widen(id) : meta, Gdiplus::RectF(tx, box.Y + 60, tw + 100, 20), 12, ui::SUB);
    {   // 数值：每项一个小胶囊
        float px = tx;
        auto stat_pill = [&](const std::wstring& k, int v) {
            std::wstring s = k + L" " + std::to_wstring(v);
            float w = text_width(gfx, s, 12, true) + 16;
            Gdiplus::RectF r(px, box.Y + 86, w, 24);
            fill_round(gfx, r, 12, ui::SURFACE);
            stroke_round(gfx, r, 12, with_alpha(ui::ACCENT, 0x40));
            text(gfx, s, r, 12, ui::ACCENT_TXT, true, 1);
            px += w + 6;
        };
        if (d && d->cost >= 0) stat_pill(L"花费", d->cost);
        if (d && d->op >= 0) stat_pill(L"行动", d->op);
        if (d && d->atk >= 0 && d->def >= 0) { stat_pill(L"攻", d->atk); stat_pill(L"防", d->def); }
    }
    // 关闭 / 返回
    Gdiplus::RectF bc(box.X + box.Width - 48, box.Y + 18, 30, 30);
    fill_round(gfx, bc, 15, hovered(bc) ? ui::ACCENT_SOFT : ui::SURFACE);
    stroke_round(gfx, bc, 15, hovered(bc) ? with_alpha(ui::ACCENT, 0x55) : ui::CARD_EDGE);
    {
        Gdiplus::Pen pen(hovered(bc) ? ui::ACCENT_TXT : ui::LIGHT_TXT, 1.5f);
        pen.SetStartCap(Gdiplus::LineCapRound); pen.SetEndCap(Gdiplus::LineCapRound);
        float mx = bc.X + 15, my = bc.Y + 15;
        gfx.DrawLine(&pen, mx - 5, my - 5, mx + 5, my + 5); gfx.DrawLine(&pen, mx - 5, my + 5, mx + 5, my - 5);
    }
    g_buttons.push_back({bc, BTN_DETAIL_CLOSE});
    if (g_detail.size() > 1)
        add_button(gfx, Gdiplus::RectF(box.X + box.Width - 132, box.Y + 18, 76, 30), L"‹ 返回", BTN_DETAIL_BACK, false);

    Scroller sc(gfx, PNL_DETAIL, box, Gdiplus::RectF(box.X + 22, box.Y + 136, box.Width - 40, box.Height - 154));
    auto para = [&](const std::wstring& s, float px, Gdiplus::Color c) {
        float h = text_height(gfx, s, sc.w() - 8, px) + 4;
        Gdiplus::RectF r(sc.x() + 4, sc.y, sc.w() - 8, h);
        if (sc.visible(r)) text(gfx, s, r, px, c, false, 0, true);
        sc.y += h + 8;
    };
    sc.section(L"卡牌描述");
    para(d && d->text[0] ? widen(d->text) : L"暂无描述数据", 13.5f, ui::NAME);
    if (gn) {
        // 多段开发：按段查看（分段按钮），每段只列该段的候选
        const auto stages = gen_stages(gn);
        const int si = stages.size() > 1 ? std::max(0, std::min(g_detail_stage, (int)stages.size() - 1)) : -1;
        const auto cands = si >= 0 ? stages[si].cands : gen_cands(gn);
        const size_t extra = si >= 0 ? stages[si].reserve_extra : gen_reserve_extra(gn);
        sc.y += 4;
        sc.section(gn->kind == GEN_FORECAST ? L"预报 · 可能的天气" : gn->kind == GEN_FIXED ? L"衍生 · 卡面指定"
                   : L"开发 / 随机 · 可能选项", cands.empty() ? L"" : (std::to_wstring(cands.size()) + L" 种"));
        if (si < 0) para(widen(gn->label) + (gn->deck ? L"（进入卡组）" : L"（加入手牌）"), 12, ui::BODY);
        else {
            para(L"分 " + std::to_wstring(stages.size()) + L" 段开发，每段的候选不同，选择要查看的一段：", 12, ui::BODY);
            float bx = sc.x() + 4;
            for (size_t i = 0; i < stages.size() && BTN_STAGE0 + (int)i < BTN_STAGE_END; ++i) {
                std::wstring t = L"第 " + std::to_wstring(i + 1) + L" 段";
                if (!stages[i].cands.empty()) t += L" · " + std::to_wstring(stages[i].cands.size()) + L" 种";
                float w = text_width(gfx, t, 12.5f, true) + 28;
                Gdiplus::RectF r(bx, sc.y, w, 30);
                if (sc.visible(r)) add_button(gfx, r, t, BTN_STAGE0 + (int)i, (int)i == si);
                bx += w + 8;
            }
            sc.y += 38;
            para(widen(stages[si].label) + (gn->deck ? L"（进入卡组）" : L"（加入手牌）"), 12, ui::NAME);
            if (stages[si].cands.empty()) para(L"候选取决于对局中的卡组，无法列出", 11, ui::SUB);
        }
        if (extra)
            para(L"预备模式：另含 " + std::to_wstring(extra) + L" 张预备卡牌", 11, ui::SUB);
        const float RH = 44;
        const size_t first_reserve = cands.size() - std::min(cands.size(), extra);   // rcands 追加在末尾
        for (size_t ci = 0; ci < cands.size(); ++ci) {
            const std::string& c = cands[ci];
            Gdiplus::RectF r(sc.x(), sc.y, sc.w(), RH);
            sc.y += RH + 5;
            if (!sc.visible(r)) continue;
            const CardDetail* cd = detail_of(c);
            std::wstring badge = cd && cd->cost >= 0 ? (L"K" + std::to_wstring(cd->cost)) : L"";
            std::wstring sub = (ci >= first_reserve ? L"预备 · " : L"") + (cd ? first_line(cd->text) : L"");
            list_row(gfx, r, badge, ui::NUM, c, card_label(c, 0), sub, 8, sc.hot(r) ? 1 : 0);
            std::wstring tip = cd ? widen(cd->text) : L"";
            if (cd && !stats_line(cd).empty()) tip = stats_line(cd) + L"\n" + tip;
            sc.hover(r, card_tip(c, 0, tip));
            sc.click(r, c);
        }
    }
    sc.finish();
}

static void open_detail(const std::string& card, bool push) {
    if (!push) g_detail.clear();
    if (!g_detail.empty() && g_detail.back() == card) return;
    g_detail.push_back(card);
    g_detail_stage = 0;
    g_scroll[PNL_DETAIL].off = 0;
}

// 牌库里的身材（流星等）：“身材 4/4”；不适用时为空
static std::wstring stats_text(int atk, int def) {
    return atk >= 0 && def > 0 ? L"身材 " + std::to_wstring(atk) + L"/" + std::to_wstring(def) : L"";
}
static std::wstring join_sub(const std::wstring& a, const std::wstring& b) { return a.empty() ? b : b.empty() ? a : a + L" · " + b; }
// 明牌的卡面数值与卡面（详情数据）不同时注明（B-095）：“花费 2（卡面 4）”“攻 5 / 防 3（卡面 4 / 2）”，用 · 连接；
// 相同、或数值未知（-1）时对应部分为空
static std::wstring face_note(const std::string& name, int cost, int atk, int def) {
    const CardDetail* d = detail_of(name);
    if (!d) return L"";
    std::wstring s;
    if (cost >= 0 && d->cost >= 0 && cost != d->cost)
        s += L"花费 " + std::to_wstring(cost) + L"（卡面 " + std::to_wstring(d->cost) + L"）";
    if (atk >= 0 && def > 0 && d->atk >= 0 && d->def >= 0 && (atk != d->atk || def != d->def))
        s = join_sub(s, L"攻 " + std::to_wstring(atk) + L" / 防 " + std::to_wstring(def)
                         + L"（卡面 " + std::to_wstring(d->atk) + L" / " + std::to_wstring(d->def) + L"）");
    return s;
}
// 牌库 / 衍生提示的花费与身材说明：身材变化时用 face_note 对比卡面，未变化但仍带出（如 1/1 流星）时用 stats_text，不重复拼接
static std::wstring deck_vals_text(const std::string& name, int cost, int atk, int def) {
    const std::wstring fn_st = face_note(name, -1, atk, def);
    return join_sub(face_note(name, cost, -1, -1), !fn_st.empty() ? fn_st : stats_text(atk, def));
}
// 可能改了这张明牌的费用、但不确定的来源：“可能被 X、Y 改费”；没有时为空
static std::wstring maybe_cost_text(const std::vector<std::string>& srcs) {
    if (srcs.empty()) return L"";
    std::wstring by;
    for (const auto& b : srcs) by += (by.empty() ? L"" : L"、") + card_label(b, 0);
    return L"可能被 " + by + L" 改费";
}

