#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include "json.h"

class VisionWorker {
public:
    VisionWorker() = default;
    ~VisionWorker() { stop(); }
    bool ensureStarted(const std::wstring& root);
    // Returns parsed reply JSON, or empty J on timeout/failure.
    J request(const J& req, int timeoutMs = 12000);
    // Non-blocking variant so the 40ms main loop never stalls during ONNX work.
    bool post(const J& req);
    bool poll(J& out);
    void stop();
    bool alive() const { return hProc != nullptr; }
    DWORD lastUsed = 0;

private:
    HANDLE hProc = nullptr;
    HANDLE hIn = nullptr;   // pipe we write to (child stdin)
    HANDLE hOut = nullptr;  // pipe we read from (child stdout)
    std::wstring root_;
    std::string rx_;
};

// Capture the League of Legends game window to a PNG file using the existing capture.py.
// originX/originY receive the screen origin of the captured rect so card bbox
// coordinates (relative to the capture) can be converted to screen coordinates.
bool captureGameWindow(const std::wstring& root, const std::wstring& outPath,
                       HWND* gameHwndOut = nullptr, int* originX = nullptr, int* originY = nullptr);

// Optional diagnostic sink (wired to native.log by main.cpp).
void setVisionLog(void (*fn)(const std::string&));

// Resolve the game render window using the same rules as captureGameWindow.
HWND findGameWindowHandle();

// Cheap in-memory grayscale fingerprint of the augment card area.
// Pure GDI (StretchBlt), no subprocess and no disk IO, so it can run at ~400ms.
bool captureCardFingerprint(HWND game, std::vector<unsigned char>& out);

// Per-slot title-strip probe, following Veyra Assist's session state machine:
// three fixed ROIs (calibrated against the original native UI at 1920x1080)
// each reduced to a 32x8 grayscale fingerprint plus a dark-pixel ratio.
// The dark ratio decides whether the card is actually displayed, so panel
// visibility never depends on the (slow) ONNX result.
struct TitleProbe {
    static const int SW = 32, SH = 8, SLOT = 3;
    bool valid = false;
    int dark[SLOT] = { 0, 0, 0 };                 // 0..100
    unsigned char sig[SLOT][SW * SH] = {};         // grayscale fingerprint
};
bool captureTitleProbe(HWND game, TitleProbe& out);
