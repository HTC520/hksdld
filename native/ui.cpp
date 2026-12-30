#include "ui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>

#pragma comment(lib, "gdiplus.lib")

static ULONG_PTR g_uiGdiplus = 0;

std::wstring NativeUi::toWideUtf8(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}
std::wstring NativeUi::pct(double v) {
    wchar_t b[32];
    std::swprintf(b, 32, L"%.1f%%", v * 100.0);
    return b;
}
Color NativeUi::tierColor(const std::string& t) {
    if (t == "S") return Color(255, 160, 106, 24);
    if (t == "A") return Color(255, 26, 132, 84);
    if (t == "B") return Color(255, 34, 108, 178);
    if (t == "C") return Color(255, 176, 106, 40);
    if (t == "D") return Color(255, 186, 72, 72);
    return Color(255, 100, 108, 120);
}

bool NativeUi::init(HWND wnd, const std::wstring& root, const J* augments, const J* champions,
                    const J* spellNames, J* settings) {
    if (!g_uiGdiplus) {
        GdiplusStartupInput in{};
        if (GdiplusStartup(&g_uiGdiplus, &in, nullptr) != Ok) return false;
    }
    wnd_ = wnd; root_ = root;
    augments_ = augments; champions_ = champions;
    spellNames_ = spellNames; settings_ = settings;
    loadDataInfo();
    rebuildRows();
    return true;
}
void NativeUi::shutdown() {
    clearIconCache();
    if (g_uiGdiplus) { GdiplusShutdown(g_uiGdiplus); g_uiGdiplus = 0; }
    wnd_ = nullptr;
}
void NativeUi::loadDataInfo() {
    dataVersion_.clear(); dataDate_.clear();
    J snap = J::parse(readAllText(root_ + L"\\data\\snapshot.json"));
    if (snap.isObj()) {
        dataVersion_ = toWideUtf8(snap.dstr("gameVersion"));
        dataDate_ = toWideUtf8(snap.dstr("dataDate"));
    }
}
void NativeUi::clearIconCache() {
    for (auto& kv : iconCache_) delete kv.second;
    iconCache_.clear();
}
// Read the PNG into memory and decode from a stream so GDI+ never keeps a file
// handle open; imported icon files can then be overwritten while the app runs.
Image* NativeUi::getIcon(const std::wstring& path) {
    auto it = iconCache_.find(path);
    if (it != iconCache_.end()) return it->second;
    Image* img = nullptr;
    std::string bytes = readAllText(path);
    if (!bytes.empty()) {
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
        if (mem) {
            void* p = GlobalLock(mem);
            if (p) memcpy(p, bytes.data(), bytes.size());
            GlobalUnlock(mem);
            IStream* stream = nullptr;
            if (SUCCEEDED(CreateStreamOnHGlobal(mem, TRUE, &stream)) && stream) {
                img = Image::FromStream(stream);
                if (img && img->GetLastStatus() != Ok) { delete img; img = nullptr; }
                stream->Release();
            } else {
                GlobalFree(mem);
            }
        }
    }
    iconCache_[path] = img;
    return img;
}
void NativeUi::drawIconOrTile(Graphics* g, int x, int y, int size, const std::wstring& iconPath,
                              const std::wstring& fallbackTier, REAL radius, bool darkBg) {
    if (!iconPath.empty()) {
        Image* img = getIcon(iconPath);
        if (img) {
            GraphicsPath clip;
            REAL r = radius * 2;
            clip.AddArc((REAL)x, (REAL)y, r, r, 180, 90);
            clip.AddArc((REAL)x + size - r, (REAL)y, r, r, 270, 90);
            clip.AddArc((REAL)x + size - r, (REAL)y + size - r, r, r, 0, 90);
            clip.AddArc((REAL)x, (REAL)y + size - r, r, r, 90, 90);
            clip.CloseFigure();
            // Augment icons are light line-art on transparent backgrounds, so
            // they need a dark tile underneath to stay legible on the light list.
            if (darkBg) {
                SolidBrush back(Color(255, 30, 27, 24));
                g->FillPath(&back, &clip);
            }
            g->SetClip(&clip);
            g->DrawImage(img, x, y, size, size);
            g->ResetClip();
            Pen edge(darkBg ? Color(255, 201, 163, 93) : Color(255, 225, 228, 234), 1.0f);
            g->DrawPath(&edge, &clip);
            return;
        }
    }
    std::string ts = fallbackTier.empty() ? "B" : std::string(1, (char)fallbackTier[0]);
    Color gold = tierColor(ts);
    rounded(g, RectF((REAL)x, (REAL)y, (REAL)size, (REAL)size), radius,
            Color(255, 48, 40, 30), gold, 1.2f);
    text(g, fallbackTier, (REAL)x, (REAL)y, (REAL)size, (REAL)size, gold,
         size >= 36 ? 18 : 14, true, StringAlignmentCenter);
}
void NativeUi::reloadData() {
    clearIconCache();
    loadDataInfo();
    rebuildRows();
    if (wnd_) InvalidateRect(wnd_, nullptr, FALSE);
}
NativeUi::Rect NativeUi::importButtonRect() const {
    return Rect{ NAV_W + 20, c_y_offset_ + 88 + 6 * 58 + 122, 200, 38 };
}

void NativeUi::rounded(Graphics* g, const RectF& r, REAL rad, const Color& fill, const Color& stroke, REAL sw) {
    GraphicsPath p;
    p.AddArc(r.X, r.Y, rad * 2, rad * 2, 180, 90);
    p.AddArc(r.X + r.Width - rad * 2, r.Y, rad * 2, rad * 2, 270, 90);
    p.AddArc(r.X + r.Width - rad * 2, r.Y + r.Height - rad * 2, rad * 2, rad * 2, 0, 90);
    p.AddArc(r.X, r.Y + r.Height - rad * 2, rad * 2, rad * 2, 90, 90);
    p.CloseFigure();
    if (fill.GetA() > 0) { SolidBrush b(fill); g->FillPath(&b, &p); }
    if (stroke.GetA() > 0 && sw > 0) { Pen pen(stroke, sw); g->DrawPath(&pen, &p); }
}
void NativeUi::text(Graphics* g, const std::wstring& s, REAL x, REAL y, REAL w, REAL h,
                    const Color& col, REAL size, bool bold, StringAlignment align) {
    if (s.empty()) return;
    FontFamily fam(L"Microsoft YaHei UI");
    Font font(&fam, size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
    SolidBrush br(col);
    StringFormat sf;
    sf.SetAlignment(align);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    g->DrawString(s.c_str(), (INT)s.size(), &font, RectF(x, y, w, h), &sf, &br);
}

void NativeUi::rebuildRows() {
    rows_.clear();
    std::wstring q = search_;
    std::transform(q.begin(), q.end(), q.begin(), ::towlower);
    auto match = [&](const std::wstring& s) {
        if (q.empty()) return true;
        std::wstring t = s;
        std::transform(t.begin(), t.end(), t.begin(), ::towlower);
        return t.find(q) != std::wstring::npos;
    };
    if (tab_ == TAB_AUGMENTS && augments_) {
        for (const auto& kv : augments_->o) {
            const J& a = kv.second;
            std::wstring name = toWideUtf8(a.dstr("name"));
            std::string tier = a.dstr("tier");
            std::wstring wt = toWideUtf8(tier);
            if (!tierFilter_.empty() && tierFilter_ != L"全部" && wt != tierFilter_) continue;
            if (!match(name) && !match(toWideUtf8(a.dstr("slug")))) continue;
            Row r;
            r.name = name;
            r.iconId = toWideUtf8(kv.first);
            std::string rarity = a.dstr("rarity");
            if (rarity == "prismatic") r.sub = L"棱彩";
            else if (rarity == "golden") r.sub = L"金色";
            else if (rarity == "silver") r.sub = L"银色";
            else r.sub = toWideUtf8(rarity);
            r.sub += L"  ·  " + toWideUtf8(a.dstr("slug"));
            r.tier = wt;
            r.wr = a.dnum("winRate");
            r.right = pct(r.wr);
            r.extra = pct(a.dnum("pickRate")) + L"  |  " +
                      std::to_wstring((int)(a.dnum("sampleCount") / 10000.0)) + L"万  |  #" +
                      std::to_wstring(a.inum("rank"));
            r.rank = a.inum("rank");
            rows_.push_back(r);
        }
        std::sort(rows_.begin(), rows_.end(), [](const Row& a, const Row& b) { return a.rank < b.rank; });
    } else if (tab_ == TAB_CHAMPIONS && champions_) {
        for (const auto& kv : champions_->o) {
            const J& c = kv.second;
            std::wstring name = toWideUtf8(c.dstr("name"));
            std::wstring title = toWideUtf8(c.dstr("title"));
            if (!match(name) && !match(title) && !match(toWideUtf8(c.dstr("slug")))) continue;
            std::string tier = c.dstr("tier");
            if (!tierFilter_.empty() && tierFilter_ != L"全部" && toWideUtf8(tier) != tierFilter_) continue;
            Row r;
            r.name = name;
            r.iconId = toWideUtf8(kv.first);
            r.sub = title;
            r.tier = toWideUtf8(tier);
            r.wr = c.dnum("winRate");
            r.right = pct(r.wr);
            wchar_t b[64];
            std::swprintf(b, 64, L"%.1f%%  |  KDA %.2f  |  %d万  |  #%d",
                          c.dnum("pickRate") * 100.0, c.dnum("kda"),
                          (int)(c.dnum("sampleCount") / 10000.0), c.inum("rank"));
            r.extra = b;
            r.rank = c.inum("rank");
            rows_.push_back(r);
        }
        std::sort(rows_.begin(), rows_.end(), [](const Row& a, const Row& b) { return a.rank < b.rank; });
    }
    scroll_ = 0;
}

void NativeUi::setStatus(const std::string& phase, bool lcuOk, int cards, bool visionActive) {
    phase_ = phase; lcuOk_ = lcuOk; phaseCard_ = cards; visionActive_ = visionActive;
    if (wnd_) InvalidateRect(wnd_, nullptr, FALSE);
}
void NativeUi::setMatches(const J& matches) {
    matches_ = matches;
    matchesLoaded_ = true;
    if (tab_ == TAB_MATCHES && wnd_) InvalidateRect(wnd_, nullptr, FALSE);
}

void NativeUi::paint(HDC dc, const RECT& client) {
    int W = client.right - client.left, H = client.bottom - client.top;
    if (W < 100 || H < 100) return;
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    g.Clear(Color(255, 255, 255, 255));
    hitRects_.clear();
    Rect full{ 0, 0, W, H };
    drawHeader(&g, full);
    drawNav(&g, full);
    Rect content{ NAV_W, HEADER_H, W - NAV_W, H - HEADER_H };
    c_y_offset_ = HEADER_H;
    drawContent(&g, content);
}

void NativeUi::drawHeader(Graphics* g, const Rect& c) {
    SolidBrush white(Color(255, 255, 255, 255));
    g->FillRectangle(&white, 0.0f, 0.0f, (REAL)c.w, (REAL)HEADER_H);
    Pen line(Color(255, 228, 231, 236), 1.0f);
    g->DrawLine(&line, 0.0f, (REAL)HEADER_H - 1, (REAL)c.w, (REAL)HEADER_H - 1);
    text(g, L"海克斯大乱斗助手", 22, 10, 300, 28, Color(255, 31, 38, 48), 18, true);
    std::wstring phase = phase_.empty() ? L"等待客户端" : toWideUtf8(phase_);
    std::wstring st = (lcuOk_ ? L"● 已连接  ·  " : L"○ 未连接  ·  ") + phase +
                      (visionActive_ ? L"  ·  识别中" : L"") +
                      (phaseCard_ > 0 ? L"  ·  卡片 " + std::to_wstring(phaseCard_) : L"");
    text(g, st, 22, 38, c.w - 44, 20, lcuOk_ ? Color(255, 36, 132, 84) : Color(255, 140, 146, 156), 11);
}

void NativeUi::drawNav(Graphics* g, const Rect& c) {
    SolidBrush bg(Color(255, 247, 248, 250));
    g->FillRectangle(&bg, 0.0f, (REAL)HEADER_H, (REAL)NAV_W, (REAL)(c.h - HEADER_H));
    Pen line(Color(255, 228, 231, 236), 1.0f);
    g->DrawLine(&line, (REAL)NAV_W - 1, (REAL)HEADER_H, (REAL)NAV_W - 1, (REAL)c.h);
    static const wchar_t* labels[TAB_COUNT] = { L"海克斯评级", L"英雄评级", L"战绩查询", L"设置" };
    for (int i = 0; i < TAB_COUNT; ++i) {
        Rect r{ 10, HEADER_H + 16 + i * 50, NAV_W - 20, 42 };
        bool active = (tab_ == i);
        bool hov = (hover_ == 100 + i);
        if (active) rounded(g, RectF((REAL)r.x, (REAL)r.y, (REAL)r.w, (REAL)r.h), 8,
                            Color(255, 235, 241, 250), Color(255, 210, 224, 245), 1.0f);
        else if (hov) rounded(g, RectF((REAL)r.x, (REAL)r.y, (REAL)r.w, (REAL)r.h), 8,
                              Color(255, 240, 242, 245), Color(0, 0, 0, 0), 0);
        text(g, labels[i], r.x + 14, r.y, r.w - 20, (REAL)r.h,
             active ? Color(255, 28, 96, 176) : Color(255, 72, 80, 92), 14, active);
        hitRects_.push_back(r);
    }
    text(g, L"原生浮窗 · 低占用", 14, c.h - 46, NAV_W - 28, 22, Color(255, 150, 156, 166), 11);
}

void NativeUi::drawContent(Graphics* g, const Rect& c) {
    switch (tab_) {
        case TAB_AUGMENTS: drawAugments(g, c); break;
        case TAB_CHAMPIONS: drawChampions(g, c); break;
        case TAB_MATCHES: drawMatches(g, c); break;
        case TAB_SETTINGS: drawSettings(g, c); break;
    }
}

void NativeUi::drawAugments(Graphics* g, const Rect& c) {
    int x = c.x + 20;
    Rect search{ x, c.y + 16, 260, 34 };
    rounded(g, RectF((REAL)search.x, (REAL)search.y, (REAL)search.w, (REAL)search.h), 7,
            Color(255, 250, 251, 252), Color(255, 210, 215, 222), 1.0f);
    text(g, search_.empty() ? L"搜索海克斯名称 / 英文名..." : search_,
         search.x + 10, search.y, search.w - 20, (REAL)search.h,
         search_.empty() ? Color(255, 155, 160, 170) : Color(255, 40, 46, 56), 12);
    hitRects_.push_back(search);

    static const wchar_t* tiers[] = { L"全部", L"S", L"A", L"B", L"C", L"D" };
    int tx = x + 276;
    for (int i = 0; i < 6; ++i) {
        Rect r{ tx + i * 52, c.y + 16, 46, 34 };
        bool on = (tierFilter_ == tiers[i]);
        Color fill = on ? Color(255, 32, 92, 168) : Color(255, 246, 247, 249);
        Color fg = on ? Color(255, 255, 255, 255) : Color(255, 90, 98, 110);
        rounded(g, RectF((REAL)r.x, (REAL)r.y, (REAL)r.w, (REAL)r.h), 7, fill, Color(0, 0, 0, 0), 0);
        text(g, tiers[i], r.x, r.y, (REAL)r.w, (REAL)r.h, fg, 12, on, StringAlignmentCenter);
        hitRects_.push_back(r);
    }
    text(g, L"共 " + std::to_wstring(rows_.size()) + L" 项 · 按综合排名排序", x + 590, c.y + 16,
         c.w - 610, (REAL)34, Color(255, 140, 146, 156), 11, false, StringAlignmentFar);

    int hy = c.y + 64;
    Pen sep(Color(255, 232, 235, 240), 1.0f);
    g->DrawLine(&sep, (REAL)x, (REAL)(hy + 28), (REAL)(c.x + c.w - 20), (REAL)(hy + 28));
    text(g, L"海克斯", x + 52, (REAL)hy, 220, 28, Color(255, 130, 138, 150), 11);
    text(g, L"评级", x + 310, (REAL)hy, 56, 28, Color(255, 130, 138, 150), 11, false, StringAlignmentCenter);
    text(g, L"胜率", x + 380, (REAL)hy, 70, 28, Color(255, 130, 138, 150), 11, false, StringAlignmentCenter);
    text(g, L"选取率 | 场次 | 排名", x + 460, (REAL)hy, 260, 28, Color(255, 130, 138, 150), 11);

    int listY = hy + 34, rh = 52;
    int avail = c.h - (listY - c.y) - 10;
    int visible = std::max(1, avail / rh);
    maxScroll_ = std::max(0, (int)rows_.size() - visible);
    scroll_ = std::min(scroll_, maxScroll_);
    for (int i = scroll_; i < std::min((int)rows_.size(), scroll_ + visible); ++i) {
        const Row& r = rows_[i];
        int y = listY + (i - scroll_) * rh;
        if (hover_ == i) {
            rounded(g, RectF((REAL)x - 4, (REAL)y, (REAL)(c.w - 32), (REAL)(rh - 2)), 6,
                    Color(255, 248, 250, 253), Color(0, 0, 0, 0), 0);
        }
        // Row icon (falls back to a tier letter tile when the icon file is missing)
        std::string ts = r.tier.empty() ? "B" : std::string(1, (char)r.tier[0]);
        Color gold = tierColor(ts);
        std::wstring iconPath = root_ + L"\\data\\icons\\augment\\" + r.iconId + L".png";
        drawIconOrTile(g, x, y + 5, 40, iconPath, r.tier, 7.0f, true);
        text(g, r.name, x + 52, (REAL)(y + 3), 240, 24, Color(255, 36, 42, 52), 13, true);
        text(g, r.sub, x + 52, (REAL)(y + 26), 250, 20, Color(255, 145, 150, 160), 10);
        rounded(g, RectF((REAL)(x + 310), (REAL)(y + 11), 40, 28), 6,
                gold, Color(0, 0, 0, 0), 0);
        text(g, r.tier, (REAL)(x + 310), (REAL)(y + 11), 40, 28,
             Color(255, 255, 255, 255), 12, true, StringAlignmentCenter);
        text(g, r.right, (REAL)(x + 380), (REAL)(y + 8), 70, 34,
             r.wr >= 0.52 ? Color(255, 26, 132, 84) : Color(255, 52, 58, 68), 13, true, StringAlignmentCenter);
        text(g, r.extra, x + 460, (REAL)(y + 8), 300, 34, Color(255, 108, 116, 128), 11);
        g->DrawLine(&sep, (REAL)x, (REAL)(y + rh - 1), (REAL)(c.x + c.w - 20), (REAL)(y + rh - 1));
    }
}

void NativeUi::drawChampions(Graphics* g, const Rect& c) {
    int x = c.x + 20;
    Rect search{ x, c.y + 16, 260, 34 };
    rounded(g, RectF((REAL)search.x, (REAL)search.y, (REAL)search.w, (REAL)search.h), 7,
            Color(255, 250, 251, 252), Color(255, 210, 215, 222), 1.0f);
    text(g, search_.empty() ? L"搜索英雄名称..." : search_, search.x + 10, search.y,
         search.w - 20, (REAL)search.h, search_.empty() ? Color(255, 155, 160, 170) : Color(255, 40, 46, 56), 12);
    hitRects_.push_back(search);
    static const wchar_t* tiers[] = { L"全部", L"S", L"A", L"B", L"C", L"D" };
    for (int i = 0; i < 6; ++i) {
        Rect r{ x + 276 + i * 52, c.y + 16, 46, 34 };
        bool on = (tierFilter_ == tiers[i]);
        rounded(g, RectF((REAL)r.x, (REAL)r.y, (REAL)r.w, (REAL)r.h), 7,
                on ? Color(255, 32, 92, 168) : Color(255, 246, 247, 249), Color(0, 0, 0, 0), 0);
        text(g, tiers[i], r.x, r.y, (REAL)r.w, (REAL)r.h,
             on ? Color(255, 255, 255, 255) : Color(255, 90, 98, 110), 12, on, StringAlignmentCenter);
        hitRects_.push_back(r);
    }
    text(g, L"共 " + std::to_wstring(rows_.size()) + L" 位英雄 · 选人时自动贴边显示评级", x + 590,
         c.y + 16, c.w - 610, (REAL)34, Color(255, 140, 146, 156), 11, false, StringAlignmentFar);
    int hy = c.y + 64;
    Pen sep(Color(255, 232, 235, 240), 1.0f);
    g->DrawLine(&sep, (REAL)x, (REAL)(hy + 28), (REAL)(c.x + c.w - 20), (REAL)(hy + 28));
    text(g, L"英雄", x + 52, (REAL)hy, 220, 28, Color(255, 130, 138, 150), 11);
    text(g, L"评级", x + 310, (REAL)hy, 56, 28, Color(255, 130, 138, 150), 11, false, StringAlignmentCenter);
    text(g, L"胜率", x + 380, (REAL)hy, 70, 28, Color(255, 130, 138, 150), 11, false, StringAlignmentCenter);
    text(g, L"选取率 | KDA | 场次 | 排名", x + 460, (REAL)hy, 320, 28, Color(255, 130, 138, 150), 11);
    int listY = hy + 34, rh = 52;
    int avail = c.h - (listY - c.y) - 10;
    int visible = std::max(1, avail / rh);
    maxScroll_ = std::max(0, (int)rows_.size() - visible);
    scroll_ = std::min(scroll_, maxScroll_);
    for (int i = scroll_; i < std::min((int)rows_.size(), scroll_ + visible); ++i) {
        const Row& r = rows_[i];
        int y = listY + (i - scroll_) * rh;
        if (hover_ == i) rounded(g, RectF((REAL)x - 4, (REAL)y, (REAL)(c.w - 32), (REAL)(rh - 2)), 6,
                                 Color(255, 248, 250, 253), Color(0, 0, 0, 0), 0);
        Color gold = tierColor(r.tier.empty() ? "B" : std::string(1, (char)r.tier[0]));
        std::wstring iconPath = root_ + L"\\data\\icons\\champion\\" + r.iconId + L".png";
        drawIconOrTile(g, x, y + 5, 40, iconPath, r.tier);
        text(g, r.name, x + 52, (REAL)(y + 3), 240, 24, Color(255, 36, 42, 52), 13, true);
        text(g, r.sub, x + 52, (REAL)(y + 26), 250, 20, Color(255, 145, 150, 160), 10);
        rounded(g, RectF((REAL)(x + 310), (REAL)(y + 11), 40, 28), 6,
                gold, Color(0, 0, 0, 0), 0);
        text(g, r.tier, (REAL)(x + 310), (REAL)(y + 11), 40, 28,
             Color(255, 255, 255, 255), 12, true, StringAlignmentCenter);
        text(g, r.right, (REAL)(x + 380), (REAL)(y + 8), 70, 34,
             r.wr >= 0.52 ? Color(255, 26, 132, 84) : Color(255, 52, 58, 68), 13, true, StringAlignmentCenter);
        text(g, r.extra, x + 460, (REAL)(y + 8), 340, 34, Color(255, 108, 116, 128), 11);
        g->DrawLine(&sep, (REAL)x, (REAL)(y + rh - 1), (REAL)(c.x + c.w - 20), (REAL)(y + rh - 1));
    }
}

void NativeUi::drawMatches(Graphics* g, const Rect& c) {
    int x = c.x + 20;
    text(g, L"战绩查询", x, c.y + 16, 240, 30, Color(255, 31, 38, 48), 16, true);
    text(g, L"通过本地客户端接口只读获取，不上传任何数据", x, c.y + 46, 600, 22,
         Color(255, 140, 146, 156), 11);

    // LCU returns {"games":{"games":[...]}} for current-summoner matches; accept
    // a plain array too so both shapes display.
    const J* list = nullptr;
    const J* games = matches_.get("games");
    if (games) {
        if (games->isArr()) list = games;
        else if (const J* inner = games->get("games"); inner && inner->isArr()) list = inner;
    }
    if (!list) {
        const J* alt = matches_.get("matches");
        if (alt && alt->isArr()) list = alt;
    }
    if (!list || list->a.empty()) {
        rounded(g, RectF((REAL)x, (REAL)(c.y + 90), (REAL)(c.w - 40), 160), 10,
                Color(255, 248, 250, 252), Color(255, 230, 233, 238), 1.0f);
        const wchar_t* msg = !lcuOk_ ? L"连接游戏客户端后自动读取最近对局"
                           : (matchesLoaded_ ? L"最近没有对局记录" : L"正在读取最近对局…");
        text(g, msg, (REAL)x, (REAL)(c.y + 90), (REAL)(c.w - 40), 100,
             Color(255, 120, 128, 140), 14, false, StringAlignmentCenter);
        text(g, L"（当前：" + (lcuOk_ ? (phase_.empty() ? L"已连接" : toWideUtf8(phase_)) : L"未检测到客户端") + L"）",
             (REAL)x, (REAL)(c.y + 175), (REAL)(c.w - 40), 40,
             Color(255, 160, 166, 176), 11, false, StringAlignmentCenter);
        return;
    }

    int y0 = c.y + 84, rh = 50;
    int avail = c.h - (y0 - c.y) - 10;
    int visible = std::max(1, avail / rh);
    maxScroll_ = std::max(0, (int)list->a.size() - visible);
    scroll_ = std::min(scroll_, maxScroll_);
    Pen sep(Color(255, 232, 235, 240), 1.0f);
    for (int i = scroll_; i < std::min((int)list->a.size(), scroll_ + visible); ++i) {
        const J& gm = list->a[i];
        int y = y0 + (i - scroll_) * rh;
        bool win = false;
        int champId = 0, kills = 0, deaths = 0, assists = 0;
        const J* parts = gm.get("participants");
        if (parts && parts->isArr()) {
            // current-summoner responses carry only the local participant; fall back
            // to the first entry that has a championId.
            for (const auto& p : parts->a) {
                int cid = p.inum("championId");
                if (cid > 0) {
                    champId = cid;
                    kills = p.at("stats").inum("kills");
                    deaths = p.at("stats").inum("deaths");
                    assists = p.at("stats").inum("assists");
                    win = p.at("stats").truthy("win");
                    break;
                }
            }
        }
        std::wstring champ = L"英雄 #" + std::to_wstring(champId);
        if (champions_ && champId > 0) {
            const J* cinfo = champions_->get(std::to_string(champId));
            if (cinfo) {
                std::wstring cn = toWideUtf8(cinfo->dstr("title"));
                std::wstring ct = toWideUtf8(cinfo->dstr("name"));
                champ = cn.empty() ? ct : (ct.empty() ? cn : cn + L" · " + ct);
            }
        }
        rounded(g, RectF((REAL)x, (REAL)(y + 11), 52, 28), 6,
                win ? Color(255, 232, 248, 238) : Color(255, 252, 236, 236), Color(0, 0, 0, 0), 0);
        text(g, win ? L"胜利" : L"失败", (REAL)x, (REAL)(y + 11), 52, 28,
             win ? Color(255, 26, 132, 84) : Color(255, 190, 64, 64), 12, true, StringAlignmentCenter);
        std::wstring iconPath = champId > 0
            ? root_ + L"\\data\\icons\\champion\\" + std::to_wstring(champId) + L".png"
            : L"";
        drawIconOrTile(g, x + 62, y + 9, 32, iconPath, L"", 6.0f);
        text(g, champ, x + 102, (REAL)(y + 4), 230, 36, Color(255, 40, 46, 56), 13, true);
        wchar_t kd[64];
        std::swprintf(kd, 64, L"KDA  %d / %d / %d", kills, deaths, assists);
        text(g, kd, x + 345, (REAL)(y + 4), 200, 36, Color(255, 90, 98, 110), 12);
        text(g, toWideUtf8(gm.dstr("gameMode")), x + 555, (REAL)(y + 4), 150, 36,
             Color(255, 130, 138, 150), 11);
        long long ms = (long long)gm.dnum("gameCreation", 0);
        if (ms > 0) {
            time_t tt = (time_t)(ms / 1000);
            struct tm tmv{};
            localtime_s(&tmv, &tt);
            wchar_t db[32];
            if (wcsftime(db, 32, L"%m-%d %H:%M", &tmv) > 0)
                text(g, db, x + 720, (REAL)(y + 4), 140, 36,
                     Color(255, 160, 166, 176), 11);
        }
        g->DrawLine(&sep, (REAL)x, (REAL)(y + rh - 1), (REAL)(c.x + c.w - 20), (REAL)(y + rh - 1));
    }
}

void NativeUi::drawSettings(Graphics* g, const Rect& c) {
    int x = c.x + 20;
    text(g, L"浮窗与识别设置", x, c.y + 16, 280, 30, Color(255, 31, 38, 48), 16, true);
    text(g, L"修改后立即生效，自动保存到本地", x, c.y + 46, 500, 22, Color(255, 140, 146, 156), 11);
    struct Item { const char* key; const wchar_t* title; const wchar_t* desc; };
    static const Item items[] = {
        { "dataPanel", L"选人数据面板", L"候选英雄胜率、选取率、评级，贴在客户端旁边" },
        { "teamSide", L"显示队伍信息", L"在选人界面显示当前英雄和双方队伍" },
        { "cardOverlay", L"海克斯卡片角标", L"对局中自动识别三选一卡片并标注推荐（ONNX + OCR）" },
        { "spellHint", L"召唤师技能提示", L"选人时显示高胜率召唤师技能" },
        { "premade", L"组队标记", L"在面板中标记预组队玩家" },
        { "recent", L"最近英雄", L"显示最近使用的英雄" },
    };
    int y = c.y + 88;
    for (const auto& it : items) {
        bool on = settings_ ? (settings_->at(it.key).truthy() || settings_->at(it.key).isNull()) : true;
        Rect box{ x, y + 10, 22, 22 };
        rounded(g, RectF((REAL)box.x, (REAL)box.y, 22, 22), 5,
                on ? Color(255, 32, 92, 168) : Color(255, 255, 255, 255),
                on ? Color(255, 32, 92, 168) : Color(255, 200, 206, 214), 1.2f);
        if (on) {
            Pen chk(Color(255, 255, 255, 255), 2.2f);
            g->DrawLine(&chk, (REAL)(box.x + 5), (REAL)(box.y + 11), (REAL)(box.x + 9), (REAL)(box.y + 16));
            g->DrawLine(&chk, (REAL)(box.x + 9), (REAL)(box.y + 16), (REAL)(box.x + 17), (REAL)(box.y + 6));
        }
        text(g, it.title, x + 34, (REAL)y, 300, 24, Color(255, 38, 44, 54), 13, true);
        text(g, it.desc, x + 34, (REAL)(y + 24), c.w - 80, 22, Color(255, 140, 146, 156), 11);
        hitRects_.push_back(Rect{ x, y, c.w - 40, 52 });
        y += 58;
    }
    Pen sep(Color(255, 232, 235, 240), 1.0f);
    g->DrawLine(&sep, (REAL)x, (REAL)(y + 4), (REAL)(c.x + c.w - 20), (REAL)(y + 4));
    text(g, L"资源占用：大厅 0 次推理 · 选人仅轮询 LCU · 对局中且游戏前台才启动 ONNX",
         x, y + 16, c.w - 40, 24, Color(255, 100, 108, 120), 11);

    // Data version & import
    int sy = y + 54;
    g->DrawLine(&sep, (REAL)x, (REAL)sy, (REAL)(c.x + c.w - 20), (REAL)sy);
    text(g, L"资料版本与更新", x, sy + 10, 280, 26, Color(255, 31, 38, 48), 14, true);
    std::wstring info = L"当前资料：";
    if (!dataVersion_.empty()) info += L"v" + dataVersion_ + L" · ";
    if (!dataDate_.empty()) info += dataDate_ + L" · ";
    info += L"海克斯 " + std::to_wstring(augments_ ? augments_->o.size() : 0) + L" 条 / 英雄 " +
            std::to_wstring(champions_ ? champions_->o.size() : 0) + L" 位";
    text(g, info, x, sy + 38, c.w - 40, 22, Color(255, 120, 128, 140), 11);

    Rect btn = importButtonRect();
    bool hover = (hover_ == 200);
    rounded(g, RectF((REAL)btn.x, (REAL)btn.y, (REAL)btn.w, (REAL)btn.h), 8,
            hover ? Color(255, 48, 112, 190) : Color(255, 32, 92, 168), Color(0, 0, 0, 0), 0);
    text(g, L"导入新版资料…", (REAL)btn.x, (REAL)btn.y, (REAL)btn.w, (REAL)btn.h,
         Color(255, 255, 255, 255), 12, true, StringAlignmentCenter);
    text(g, L"支持官方离线数据包 (.zip) 或资料 JSON，导入后覆盖旧版并立即生效",
         btn.x + btn.w + 16, btn.y, c.w - btn.w - 56, (REAL)btn.h,
         Color(255, 130, 138, 150), 11);
    if (!importMsg_.empty()) {
        text(g, importMsg_, x, btn.y + btn.h + 10, c.w - 40, 24,
             importMsgOk_ ? Color(255, 26, 132, 84) : Color(255, 190, 64, 64), 11, importMsgOk_);
    }
}

void NativeUi::mouseMove(int x, int y) {
    int nh = -1;
    for (int i = 0; i < TAB_COUNT; ++i)
        if (Rect{ 10, HEADER_H + 16 + i * 50, NAV_W - 20, 42 }.hit(x, y)) nh = 100 + i;
    if (nh < 0) {
        int cc = c_y_offset_;
        int ly = y - cc - 64 - 98;
        if (ly >= 0 && (tab_ == TAB_AUGMENTS || tab_ == TAB_CHAMPIONS))
            nh = scroll_ + ly / 52;
    }
    if (nh < 0 && tab_ == TAB_SETTINGS && importButtonRect().hit(x, y)) nh = 200;
    if (nh != hover_) { hover_ = nh; InvalidateRect(wnd_, nullptr, FALSE); }
}
void NativeUi::mouseDown(int x, int y) {
    for (int i = 0; i < TAB_COUNT; ++i) {
        Rect r{ 10, HEADER_H + 16 + i * 50, NAV_W - 20, 42 };
        if (r.hit(x, y)) {
            tab_ = (Tab)i; search_.clear(); tierFilter_ = L"全部"; scroll_ = 0;
            rebuildRows(); InvalidateRect(wnd_, nullptr, FALSE);
            return;
        }
    }
    if (tab_ == TAB_AUGMENTS || tab_ == TAB_CHAMPIONS) {
        int bx = NAV_W + 20;
        if (Rect{ bx, c_y_offset_ + 16, 260, 34 }.hit(x, y)) {
            SetFocus(wnd_); return;
        }
        static const wchar_t* tiers[] = { L"全部", L"S", L"A", L"B", L"C", L"D" };
        for (int i = 0; i < 6; ++i) {
            if (Rect{ bx + 276 + i * 52, c_y_offset_ + 16, 46, 34 }.hit(x, y)) {
                tierFilter_ = tiers[i]; rebuildRows(); InvalidateRect(wnd_, nullptr, FALSE); return;
            }
        }
    }
    if (tab_ == TAB_SETTINGS && settings_) {
        static const char* keys[] = { "dataPanel", "teamSide", "cardOverlay", "spellHint", "premade", "recent" };
        int bx = NAV_W + 20, y0 = c_y_offset_ + 88;
        for (int i = 0; i < 6; ++i) {
            if (Rect{ bx, y0 + i * 58, 600, 52 }.hit(x, y)) {
                const J& cur = settings_->at(keys[i]);
                (*settings_)[keys[i]] = !cur.truthy();
                if (onSettingsChanged_) onSettingsChanged_();
                InvalidateRect(wnd_, nullptr, FALSE);
                return;
            }
        }
        if (importButtonRect().hit(x, y) && onImportRequested_) {
            std::wstring msg = onImportRequested_();
            if (!msg.empty()) {
                importMsg_ = msg;
                importMsgOk_ = (msg.rfind(L"已导入", 0) == 0);
                if (importMsgOk_) {
                    clearIconCache();
                    loadDataInfo();
                    rebuildRows();
                }
                InvalidateRect(wnd_, nullptr, FALSE);
            }
            return;
        }
    }
}
void NativeUi::mouseWheel(int, int, int delta) {
    int step = delta > 0 ? -3 : 3;
    int prev = scroll_;
    scroll_ = std::max(0, std::min(maxScroll_, scroll_ + step));
    if (prev != scroll_) InvalidateRect(wnd_, nullptr, FALSE);
}
void NativeUi::keyDown(int vk, wchar_t ch) {
    if (vk == VK_BACK && !search_.empty()) { search_.pop_back(); rebuildRows(); InvalidateRect(wnd_, nullptr, FALSE); }
    else if (ch >= 32 && ch < 127 && search_.size() < 48) { search_.push_back(ch); rebuildRows(); InvalidateRect(wnd_, nullptr, FALSE); }
}
