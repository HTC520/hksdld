#include "overlay.h"
#include "http.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

#pragma comment(lib, "gdiplus.lib")

static const wchar_t* TEAM_CLASS = L"ARAMLabTeamOverlay";
static const wchar_t* CARD_CLASS = L"ARAMLabCardOverlay";

static LRESULT CALLBACK OverlayWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    if (m == WM_ERASEBKGND) return 1;
    return DefWindowProc(h, m, w, l);
}

static void registerOverlayClass(HINSTANCE hinst, const wchar_t* cls) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = OverlayWndProc;
    wc.hInstance = hinst;
    wc.lpszClassName = cls;
    RegisterClassExW(&wc);
}

bool Overlay::Layer::create(const wchar_t* name, const wchar_t* cls) {
    registerOverlayClass(GetModuleHandleW(nullptr), cls);
    hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        cls, name, WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!hwnd) return false;
    memDC = CreateCompatibleDC(nullptr);
    if (!memDC) return false;
    return true;
}

bool Overlay::Layer::resize(int nw, int nh) {
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    if (nw == w && nh == h && dib) return true;
    if (dib) { if (oldBmp) SelectObject(memDC, oldBmp); DeleteObject(dib); dib = nullptr; oldBmp = nullptr; }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = nw;
    bi.bmiHeader.biHeight = -nh; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    dib = CreateDIBSection(memDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) return false;
    oldBmp = SelectObject(memDC, dib);
    w = nw; h = nh;
    dirty = true;
    return true;
}

void Overlay::Layer::commit(int x, int y) {
    if (!hwnd || !memDC || !dib) return;
    POINT pt{ x, y };
    SIZE sz{ w, h };
    POINT src{ 0, 0 };
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;
    UpdateLayeredWindow(hwnd, nullptr, &pt, &sz, memDC, &src, 0, &bf, ULW_ALPHA);
    if (!visible) {
        visible = true;
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    }
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    dirty = false;
}

void Overlay::Layer::destroy() {
    if (hwnd) { DestroyWindow(hwnd); hwnd = nullptr; }
    if (memDC) { DeleteDC(memDC); memDC = nullptr; }
    if (dib) { if (oldBmp) SelectObject(memDC, oldBmp); DeleteObject(dib); dib = nullptr; oldBmp = nullptr; }
    bits = nullptr;
    visible = false;
    w = h = 0;
}

Overlay::Overlay() = default;
Overlay::~Overlay() { shutdown(); }

bool Overlay::init() {
    GdiplusStartupInput gsi{};
    if (GdiplusStartup(&gdiplusToken_, &gsi, nullptr) != Ok) return false;
    gdiplusOk_ = true;
    return team_.create(L"ARAMLab 选人数据面板", TEAM_CLASS) &&
           cards_.create(L"ARAMLab 卡片角标", CARD_CLASS);
}

void Overlay::shutdown() {
    team_.destroy();
    cards_.destroy();
    if (gdiplusOk_) { GdiplusShutdown(gdiplusToken_); gdiplusOk_ = false; }
}

void Overlay::ensureTopmost() {
    if (team_.hwnd && team_.visible)
        SetWindowPos(team_.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (cards_.hwnd && cards_.visible)
        SetWindowPos(cards_.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void Overlay::roundRect(Graphics* g, const RectF& r, REAL radius, const Color& fill, const Color& stroke, REAL strokeW) {
    GraphicsPath path;
    path.AddArc(r.X, r.Y, radius * 2, radius * 2, 180, 90);
    path.AddArc(r.X + r.Width - radius * 2, r.Y, radius * 2, radius * 2, 270, 90);
    path.AddArc(r.X + r.Width - radius * 2, r.Y + r.Height - radius * 2, radius * 2, radius * 2, 0, 90);
    path.AddArc(r.X, r.Y + r.Height - radius * 2, radius * 2, radius * 2, 90, 90);
    path.CloseFigure();
    if (fill.GetA() > 0) { SolidBrush br(fill); g->FillPath(&br, &path); }
    if (stroke.GetA() > 0 && strokeW > 0) { Pen pen(stroke, strokeW); g->DrawPath(&pen, &path); }
}

void Overlay::drawText(Graphics* g, const std::wstring& text, REAL x, REAL y, REAL w, REAL h,
                       const Color& color, REAL size, bool bold, StringAlignment align) {
    if (text.empty()) return;
    FontFamily fam(L"Microsoft YaHei UI");
    Font font(&fam, size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
    SolidBrush br(color);
    StringFormat sf;
    sf.SetAlignment(align);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetFormatFlags(StringFormatFlagsNoWrap | StringFormatFlagsNoClip);
    RectF rc(x, y, w, h);
    g->DrawString(text.c_str(), (INT)text.size(), &font, rc, &sf, &br);
}

std::wstring Overlay::tierColor(const std::string& tier) {
    if (tier == "S") return L"#c9a35d";
    if (tier == "A") return L"#7fd6a0";
    if (tier == "B") return L"#74b8e8";
    if (tier == "C") return L"#cc9766";
    if (tier == "D") return L"#d97b7b";
    return L"#a89b84";
}

static Color fromHex(const std::wstring& h, BYTE alpha = 255) {
    unsigned v = 0;
    if (h.size() >= 7 && h[0] == L'#') swscanf_s(h.c_str() + 1, L"%x", &v);
    return Color(alpha, (BYTE)((v >> 16) & 0xff), (BYTE)((v >> 8) & 0xff), (BYTE)(v & 0xff));
}

static std::wstring pct(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f%%", v * 100.0);
    return toWide(buf);
}

void Overlay::hideChampSelect() {
    if (team_.visible && team_.hwnd) {
        ShowWindow(team_.hwnd, SW_HIDE);
        team_.visible = false;
    }
}

void Overlay::hideCards() {
    if (cards_.visible && cards_.hwnd) {
        ShowWindow(cards_.hwnd, SW_HIDE);
        cards_.visible = false;
    }
}

void Overlay::setCards(const std::vector<CardBadge>& cards, bool show) {
    if (!show || cards.empty() || !gdiplusOk_) { hideCards(); return; }
    int minX = INT_MAX, minY = INT_MAX, maxX = INT_MIN, maxY = INT_MIN;
    for (const auto& c : cards) {
        minX = std::min(minX, c.x); minY = std::min(minY, c.y);
        maxX = std::max(maxX, c.x + c.w); maxY = std::max(maxY, c.y + c.h);
    }
    const int pad = 12;
    int ox = minX - pad, oy = minY - pad;
    int w = maxX - minX + pad * 2, h = maxY - minY + pad * 2;
    if (!cards_.resize(w, h)) return;
    Graphics g(cards_.memDC);
    g.Clear(Color(0, 0, 0, 0));
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.TranslateTransform(-(REAL)ox, -(REAL)oy);
    drawCards(&g, cards);
    cards_.commit(ox, oy);
}

void Overlay::drawCards(Graphics* g, const std::vector<CardBadge>& cards) {
    // Faithful reproduction of CardOverlayRenderer::render:
    // dark brown badge with gold border anchored below each recognized augment card.
    for (const auto& c : cards) {
        int bw = 74, bh = 44;
        float bx = (float)c.x + c.w - bw - 6;
        float by = (float)c.y + c.h - bh - 6;
        roundRect(g, RectF(bx, by, bw, bh), 6, Color(240, 59, 44, 24), Color(235, 201, 163, 93), 1.4f);
        if (c.recommended) {
            g->FillEllipse(&SolidBrush(Color(255, 240, 200, 100)), bx + bw - 12.0f, by + 5.0f, 7.0f, 7.0f);
        }
        std::wstring tier = toWide(c.tier.empty() ? "?" : c.tier);
        drawText(g, tier, bx + 4, by + 2, 20, 18, fromHex(tierColor(c.tier)), 12, true, StringAlignmentCenter);
        drawText(g, c.winRate > 0 ? pct(c.winRate) : L"--", bx + 24, by + 3, bw - 30, 17,
                 Color(255, 242, 225), 12, true, StringAlignmentFar);
        drawText(g, c.pickRate > 0 ? pct(c.pickRate) : L"--", bx + 5, by + 22, bw - 10, 16,
                 Color(205, 190, 165), 10, false, StringAlignmentNear);
    }
}

void Overlay::setChampSelect(const J& session, const J& champStats, const J& spellNames, bool show,
                             bool teamSide, bool premade, bool recent, bool spellHint) {
    if (!show || session.isNull() || !gdiplusOk_) { hideChampSelect(); return; }
    drawTeam(session, champStats, spellNames, teamSide, premade, recent, spellHint);
}

void Overlay::drawTeam(const J& session, const J& champStats, const J& spellNames,
                       bool teamSide, bool premade, bool recent, bool spellHint) {
    // Reproduced from the original native Ui::render_team_overlay.
    // Verified against the UTF-16 string table of ARAMLabMain.exe and the code
    // references in 0x140169000..0x14016c400 (in draw order):
    //   "模式平衡 ▾", " 队 (", "人)", "近", "场 ", " KDA ",
    //   "蓝方"/"红方", "技能推荐 ▾", "胜率 ", "选取率 ",
    //   "暂无统计数据" and the "换英雄" row button (FUN_1401638c0).
    const int W = 368;
    const int rowH = 52;

    int localCell = session.inum("localPlayerCellId", -1);
    const J& myTeam = session.at("myTeam");
    const J& theirTeam = session.at("theirTeam");
    const J& bench = session.at("benchChampions");
    const J& roster = session.at("roster");
    const J& actions = session.at("actions");
    const J& candJson = session.at("candidates"); // LCU pickable/subset ids

    int teamNum = myTeam.a.size() ? myTeam.a[0].inum("team", 100) : session.inum("myTeamId", 100);
    bool selfRed = (teamNum == 200);

    std::map<int, int> cellChamp;
    for (size_t i = 0; i < roster.a.size(); ++i)
        cellChamp[roster.a[i].inum("cellId", -1)] = roster.a[i].inum("championId", 0);

    std::vector<int> candidates;
    auto addCandidate = [&](int ch) {
        if (ch > 0 && std::find(candidates.begin(), candidates.end(), ch) == candidates.end())
            candidates.push_back(ch);
    };
    // Original order: offered champions first, so their ratings are visible
    // during BAN_PICK before any champion is locked in.
    for (size_t i = 0; i < candJson.a.size(); ++i)
        addCandidate(candJson.a[i].inum("championId", candJson.a[i].inum("id", 0)));
    for (size_t i = 0; i < bench.a.size(); ++i)
        addCandidate(bench.a[i].inum("championId", 0));
    for (size_t i = 0; i < actions.a.size(); ++i) {
        const J& grp = actions.a[i];
        if (!grp.isArr()) continue;
        for (size_t j = 0; j < grp.a.size(); ++j) {
            const J& a = grp.a[j];
            if (a.dstr("type") != "pick") continue;
            int ch = a.inum("championId", 0);
            if (!ch) continue;
            if (a.truthy("completed")) cellChamp[a.inum("actorCellId", -1)] = ch;
            else if (localCell >= 0 && a.inum("actorCellId", -1) == localCell)
                addCandidate(ch);
        }
    }

    struct Row { int champ; bool self; bool cand; int side; };
    std::vector<Row> candRows, allyRows, enemyRows;
    int selfChamp = (localCell >= 0) ? cellChamp[localCell] : 0;
    for (int ch : candidates) {
        if (ch == selfChamp) continue;
        candRows.push_back({ ch, false, true, 0 });
    }
    if (myTeam.a.size()) {
        for (size_t i = 0; i < myTeam.a.size(); ++i) {
            int ch = myTeam.a[i].inum("championId", 0);
            if (ch <= 0) continue;
            int cell = myTeam.a[i].inum("cellId", -1);
            allyRows.push_back({ ch, cell == localCell || ch == selfChamp, false, 0 });
        }
    } else {
        for (size_t i = 0; i < roster.a.size(); ++i) {
            const J& p = roster.a[i];
            int cell = p.inum("cellId", -1);
            int side = (p.inum("teamId", 100) == 200 || cell >= 5) ? 1 : 0;
            if (selfRed) side = 1 - side;
            if (p.inum("championId", 0) <= 0) continue;
            Row r{ p.inum("championId", 0), cell == localCell, false, side };
            (side == 0 ? allyRows : enemyRows).push_back(r);
        }
    }
    for (size_t i = 0; i < theirTeam.a.size(); ++i) {
        int ch = theirTeam.a[i].inum("championId", 0);
        if (ch > 0) enemyRows.push_back({ ch, false, false, 1 });
    }

    if (candRows.empty() && allyRows.empty() && enemyRows.empty()) {
        hideChampSelect();
        return;
    }

    int H = 62 + (candRows.empty() ? 0 : 22 + (int)candRows.size() * rowH)
              + (allyRows.empty() ? 0 : 26 + (int)allyRows.size() * rowH)
              + (enemyRows.empty() ? 0 : 26 + (int)enemyRows.size() * rowH)
              + 28;
    if (!team_.resize(W, H)) return;

    Graphics g(team_.memDC);
    g.Clear(Color(0, 0, 0, 0));
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);

    // Original panel palette: dark brown #2e2118 + gold accent #c9a35d.
    roundRect(&g, RectF(2, 2, W - 4, H - 4), 10, Color(252, 42, 32, 23), Color(225, 201, 163, 93), 1.4f);
    roundRect(&g, RectF(2, 2, W - 4, 38), 10, Color(255, 59, 44, 24), Color(0, 0, 0, 0), 0);
    g.FillRectangle(&SolidBrush(Color(255, 59, 44, 24)), 2, 24, W - 4, 16);
    drawText(&g, L"英雄数据面板", 12, 6, 180, 26, Color(255, 241, 220), 14, true);
    if (teamSide) {
        std::wstring sideTxt = selfRed ? L"红方" : L"蓝方";
        roundRect(&g, RectF(W - 74, 8, 62, 22), 5,
                  Color(200, selfRed ? 120 : 45, selfRed ? 55 : 95, selfRed ? 55 : 160),
                  Color(0, 0, 0, 0), 0);
        drawText(&g, sideTxt, W - 74, 8, 62, 22, Color(255, 245, 235), 11, true, StringAlignmentCenter);
    }
    drawText(&g, L"模式平衡 ▾", 14, 40, 160, 18, Color(255, 201, 163, 93), 11, true);

    float y = 60;
    auto drawRow = [&](const Row& r) {
        const J* st = r.champ > 0 ? champStats.get(std::to_string(r.champ)) : nullptr;
        std::wstring name = st ? toWide(st->dstr("name"))
                               : (r.champ > 0 ? toWide("#" + std::to_string(r.champ)) : L"暂无统计");
        double wr = st ? st->dnum("winRate", 0) : 0;
        double pr = st ? st->dnum("pickRate", 0) : 0;
        std::string tier = st ? st->dstr("tier") : "";
        int samples = st ? st->inum("sampleCount") : 0;
        std::wstring kda = st ? toWide(st->dstr("kda")) : L"";

        if (r.self || r.cand)
            roundRect(&g, RectF(8, y, W - 16, rowH - 4), 6,
                      Color(r.cand ? 95 : 65, 90, 68, 38), Color(180, 201, 163, 93), 1.0f);
        else
            roundRect(&g, RectF(8, y, W - 16, rowH - 4), 6,
                      Color(r.side == 0 ? 26 : 34, r.side == 0 ? 34 : 28, r.side == 0 ? 42 : 30, 0),
                      Color(0, 0, 0, 0), 0);

        Color sideCol = r.side == 0 ? Color(255, 96, 165, 235) : Color(255, 225, 110, 100);
        g.FillEllipse(&SolidBrush(sideCol), 15.0f, y + 20.0f, 7.0f, 7.0f);

        if (!tier.empty()) {
            roundRect(&g, RectF(28, y + 12, 24, 22), 4, Color(235, 48, 36, 22),
                      fromHex(tierColor(tier), 235), 1.0f);
            drawText(&g, toWide(tier), 28, y + 12, 24, 22, fromHex(tierColor(tier)), 11, true, StringAlignmentCenter);
        }
        drawText(&g, name, 60, y + 5, 120, 20, Color(255, 238, 224), 13, r.self || r.cand);

        // Original subline order (code refs 0x14016aef1/0x14016af45/0x14016b073):
        // "近" + sampleCount + "场 " + " KDA " + kda
        std::wstring sub;
        if (samples > 0) sub = (recent ? L"近 " : L"") + toWide(std::to_string(samples)) + L" 场 ";
        else sub = L"暂无统计 ";
        if (!kda.empty()) sub += L" KDA " + kda;
        drawText(&g, sub, 60, y + 27, 176, 16, Color(190, 178, 156), 9, false);

        int colRight = r.cand ? 286 : 348;
        drawText(&g, wr > 0 ? pct(wr) : L"--", 222, y + 6, colRight - 222, 18,
                 wr >= 0.515 ? Color(255, 130, 220, 165)
                             : (wr > 0 && wr < 0.48 ? Color(255, 225, 125, 125) : Color(255, 235, 220, 195)),
                 12, true, StringAlignmentFar);
        drawText(&g, pr > 0 ? pct(pr) : L"--", 222, y + 26, colRight - 222, 15,
                 Color(180, 195, 180), 10, false, StringAlignmentFar);
        if (r.cand) {
            roundRect(&g, RectF(W - 70, y + 12, 54, 22), 5,
                      Color(220, 66, 51, 32), Color(200, 201, 163, 93), 1.0f);
            drawText(&g, L"换英雄", W - 70, y + 12, 54, 22,
                     Color(255, 241, 220), 10, true, StringAlignmentCenter);
        }
        y += rowH;
    };

    for (const auto& r : candRows) drawRow(r);
    y += 4;
    auto drawGroup = [&](const wchar_t* who, const std::vector<Row>& v) {
        if (v.empty()) return;
        std::wstring hdr = std::wstring(who) + L" 队 (" + std::to_wstring(v.size()) + L"人)";
        drawText(&g, hdr, 14, y, 180, 20, Color(255, 201, 163, 93), 11, true);
        y += 24;
        for (const auto& r : v) drawRow(r);
        y += 4;
    };
    drawGroup(L"己方", allyRows);
    drawGroup(L"敌方", enemyRows);
    if (spellHint)
        drawText(&g, L"技能推荐 ▾", 14, y + 4, 160, 20, Color(255, 201, 163, 93), 11, true);

    // Attach beside the real League client window (original HexBrawlClientOverlay position).
    HWND lcuWnd = FindWindowW(nullptr, L"League of Legends");
    if (!lcuWnd) lcuWnd = FindWindowW(nullptr, L"League of Legends (TM) Client");
    if (!lcuWnd) lcuWnd = FindWindowW(L"RiotWindowClass", nullptr);
    RECT cr{ 60, 60, 800, 700 };
    bool found = false;
    if (lcuWnd && GetWindowRect(lcuWnd, &cr)) {
        if (IsIconic(lcuWnd)) { hideChampSelect(); return; }
        found = true;
    }
    int monW = GetSystemMetrics(SM_CXSCREEN);
    int cw = cr.right - cr.left;
    int x;
    if (found && cw >= 1100) x = cr.right - W - 14;
    else {
        x = cr.right + 12;
        if (x + W > monW - 8) x = cr.left - W - 12;
    }
    if (x < 8) x = 8;
    if (x + W > monW - 8) x = monW - W - 8;
    int yy = cr.top + 24;
    if (yy + H > GetSystemMetrics(SM_CYSCREEN) - 8) yy = GetSystemMetrics(SM_CYSCREEN) - H - 8;
    if (yy < 8) yy = 8;
    team_.commit(x, yy);
}

#include "champ_icons.h"

// Recognize the offered "可用" champion icons at the top of the champ-select
// screen by matching against the original assets/champion/*.webp thumbnails.
// Pure GDI + integer math, no ONNX / no child process, < 1 ms per call.
std::vector<int> Overlay::scanBenchChampions() {
    std::vector<int> out;
    HWND lcuWnd = FindWindowW(nullptr, L"League of Legends");
    if (!lcuWnd) lcuWnd = FindWindowW(nullptr, L"League of Legends (TM) Client");
    if (!lcuWnd) lcuWnd = FindWindowW(L"RiotWindowClass", nullptr);
    RECT cr{};
    if (!lcuWnd || !GetWindowRect(lcuWnd, &cr) || IsIconic(lcuWnd)) return out;
    int cw = cr.right - cr.left;
    double scale = cw / 1600.0;
    if (scale < 0.55 || scale > 2.2) return out;

    const int N = CHAMP_ICON_N;
    int size = (int)(62 * scale + 0.5);
    int step = (int)(74 * scale + 0.5);
    int inset = std::max(1, (int)(2 * scale + 0.5));
    int inner = size - inset * 2;
    int x0 = cr.left + (int)(439 * scale + 0.5);
    int y0 = cr.top + (int)(13 * scale + 0.5);
    int bw = step * 2 + size, bh = size;
    int monW = GetSystemMetrics(SM_CXSCREEN), monH = GetSystemMetrics(SM_CYSCREEN);
    if (x0 < 0 || y0 < 0 || x0 + bw > monW || y0 + bh > monH) return out;

    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = bw;
    bi.bmiHeader.biHeight = -bh;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) { DeleteDC(mem); ReleaseDC(nullptr, screen); return out; }
    HGDIOBJ old = SelectObject(mem, dib);
    BitBlt(mem, 0, 0, bw, bh, screen, x0, y0, SRCCOPY);
    const uint8_t* px = (const uint8_t*)bits;
    const int stride = bw * 4;

    for (int slot = 0; slot < 3; ++slot) {
        uint8_t sample[N * N * 3];
        for (int yy = 0; yy < N; ++yy) {
            int sy = inset + (int)((yy + 0.5) * inner / N);
            for (int xx = 0; xx < N; ++xx) {
                int sx = slot * step + inset + (int)((xx + 0.5) * inner / N);
                int off = sy * stride + sx * 4;
                int k = (yy * N + xx) * 3;
                sample[k] = px[off + 2];
                sample[k + 1] = px[off + 1];
                sample[k + 2] = px[off];
            }
        }
        double best = 1e9, second = 1e9;
        int bestId = 0;
        for (int i = 0; i < CHAMP_ICON_COUNT; ++i) {
            const ChampIcon& ci = CHAMP_ICONS[i];
            double d = 0;
            for (int k = 0; k < N * N * 3; ++k)
                d += std::abs((int)sample[k] - (int)ci.rgb[k]);
            d /= (N * N * 3);
            if (d < best) { second = best; best = d; bestId = ci.id; }
            else if (d < second) second = d;
        }
        if (best < 52.0 && second - best > 8.0 && bestId > 0)
            out.push_back(bestId);
    }
    SelectObject(mem, old);
    DeleteObject(dib);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return out;
}
