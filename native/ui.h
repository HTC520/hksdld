#pragma once
#define NOMINMAX
#include <windows.h>
#include <gdiplus.h>
#include <string>
#include <vector>
#include <map>
#include <functional>
#include "json.h"
using namespace Gdiplus;

// Light-theme, pure GDI+ main window. No Chromium/WebView2/Electron dependency.
class NativeUi {
public:
    struct Rect { int x, y, w, h; bool hit(int px, int py) const {
        return px >= x && py >= y && px < x + w && py < y + h;
    }};

    bool init(HWND wnd, const std::wstring& root, const J* augments, const J* champions,
              const J* spellNames, J* settings);
    void shutdown();

    void paint(HDC dc, const RECT& client);
    void mouseMove(int x, int y);
    void mouseDown(int x, int y);
    void mouseWheel(int x, int y, int delta);
    void keyDown(int vk, wchar_t ch);
    void setStatus(const std::string& phase, bool lcuOk, int cards, bool visionActive);
    void setMatches(const J& matches);
    void reloadData();
    void setSettingsChanged(std::function<void()> cb) { onSettingsChanged_ = std::move(cb); }
    void setImportHandler(std::function<std::wstring()> cb) { onImportRequested_ = std::move(cb); }

    static constexpr int NAV_W = 168;
    static constexpr int HEADER_H = 64;

private:
    enum Tab { TAB_AUGMENTS = 0, TAB_CHAMPIONS, TAB_MATCHES, TAB_SETTINGS, TAB_COUNT };
    struct Row { std::wstring name, sub, tier, extra, right, iconId; int rank = 0; double wr = 0; };

    HWND wnd_ = nullptr;
    std::wstring root_, search_;
    const J *augments_ = nullptr, *champions_ = nullptr, *spellNames_ = nullptr;
    J* settings_ = nullptr;
    J matches_;
    Tab tab_ = TAB_AUGMENTS;
    std::wstring tierFilter_ = L"全部";
    int scroll_ = 0, maxScroll_ = 0, hover_ = -1, c_y_offset_ = HEADER_H;
    int phaseCard_ = 0;
    bool lcuOk_ = false, visionActive_ = false;
    bool matchesLoaded_ = false;
    std::wstring importMsg_;
    bool importMsgOk_ = true;
    bool importHover_ = false;
    std::wstring dataVersion_, dataDate_;
    std::string phase_;
    std::vector<Rect> hitRects_;
    std::vector<Row> rows_;
    std::map<std::wstring, Image*> iconCache_;
    std::function<void()> onSettingsChanged_;
    std::function<std::wstring()> onImportRequested_;

    void rebuildRows();
    void loadDataInfo();
    void clearIconCache();
    Image* getIcon(const std::wstring& path);
    void drawIconOrTile(Graphics* g, int x, int y, int size, const std::wstring& iconPath,
                        const std::wstring& fallbackTier, REAL radius = 7.0f, bool darkBg = false);
    Rect importButtonRect() const;
    void drawHeader(Graphics* g, const Rect& c);
    void drawNav(Graphics* g, const Rect& c);
    void drawContent(Graphics* g, const Rect& c);
    void drawAugments(Graphics* g, const Rect& c);
    void drawChampions(Graphics* g, const Rect& c);
    void drawMatches(Graphics* g, const Rect& c);
    void drawSettings(Graphics* g, const Rect& c);
    void text(Graphics* g, const std::wstring& s, REAL x, REAL y, REAL w, REAL h,
              const Color& col, REAL size, bool bold = false,
              StringAlignment align = StringAlignmentNear);
    void rounded(Graphics* g, const RectF& r, REAL rad, const Color& fill, const Color& stroke, REAL sw = 1.0f);
    static std::wstring toWideUtf8(const std::string& s);
    static std::wstring pct(double v);
    static Color tierColor(const std::string& t);
};
