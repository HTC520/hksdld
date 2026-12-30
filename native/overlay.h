#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <gdiplus.h>
#include <string>
#include <vector>
#include "json.h"
using namespace Gdiplus;

struct ChampRow {
    int championId = 0;
    std::string name;
    std::string title;
    double winRate = 0;
    double pickRate = 0;
    int sampleCount = 0;
    int rank = 0;
    std::string tier;
    bool isSelf = false;
    bool isAlly = false;
    bool isCandidate = false;
    bool isPicked = false;
    int team = 0; // 0=ally, 1=enemy
    int cellId = -1;
    std::string spells; // "闪现 点燃"
};

struct CardBadge {
    int x = 0, y = 0, w = 0, h = 0; // screen rect of detected card
    std::string id;
    std::string name;
    std::string tier;
    double winRate = 0;
    double pickRate = 0;
    bool recommended = false;
    int sampleCount = 0;
};

class Overlay {
public:
    Overlay();
    ~Overlay();
    bool init();
    void shutdown();

    // Champ-select data bar next to the League client (native layered window).
    void setChampSelect(const J& session, const J& champStats, const J& spellNames, bool show,
                        bool teamSide, bool premade, bool recent, bool spellHint);
    void hideChampSelect();

    // Augment card badges (native layered window over the game).
    void setCards(const std::vector<CardBadge>& cards, bool show);
    void hideCards();

    // Keep topmost without stealing focus (matches OverlayPresenter::update).
    void ensureTopmost();

    // Recognize the "可用" champion cards from the live game screen using the
    // original champion icon assets; works before LCU benchChampions is populated.
    static std::vector<int> scanBenchChampions();

    static std::wstring tierColor(const std::string& tier);

private:
    struct Layer {
        HWND hwnd = nullptr;
        HDC memDC = nullptr;
        HBITMAP dib = nullptr;
        HGDIOBJ oldBmp = nullptr;
        void* bits = nullptr;
        int w = 0, h = 0;
        bool visible = false;
        bool dirty = true;
        bool create(const wchar_t* name, const wchar_t* cls);
        bool resize(int nw, int nh);
        void commit(int x, int y);
        void destroy();
    };
    Layer team_;
    Layer cards_;
    bool gdiplusOk_ = false;
    ULONG_PTR gdiplusToken_ = 0;

    void drawTeam(const J& session, const J& champStats, const J& spellNames,
                  bool teamSide, bool premade, bool recent, bool spellHint);
    void drawCards(Graphics* g, const std::vector<CardBadge>& cards);
    static void roundRect(Graphics* g, const RectF& r, REAL radius, const Color& fill, const Color& stroke, REAL strokeW = 1.0f);
    static void drawText(Graphics* g, const std::wstring& text, REAL x, REAL y, REAL w, REAL h,
                         const Color& color, REAL size, bool bold = false, StringAlignment align = StringAlignmentNear);
};
