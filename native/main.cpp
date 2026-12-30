#include <windows.h>
#include <commdlg.h>
#include <string>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <cmath>
#include <algorithm>
#include "json.h"
#include "http.h"
#include "lcu.h"
#include "overlay.h"
#include "vision.h"
#include "ui.h"

static NativeUi* g_ui = nullptr;
static HWND g_mainWnd = nullptr;

static LRESULT CALLBACK MainWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        if (g_ui && g_mainWnd == h) {
            RECT rc;
            GetClientRect(h, &rc);
            // Double buffer to avoid flicker on low-end machines
            HDC mem = CreateCompatibleDC(dc);
            if (mem) {
                HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
                if (bmp) {
                    HGDIOBJ old = SelectObject(mem, bmp);
                    g_ui->paint(mem, rc);
                    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
                    SelectObject(mem, old);
                    DeleteObject(bmp);
                }
                DeleteDC(mem);
            }
        }
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_ERASEBKGND) return 1;
    if (m == WM_SIZE) { InvalidateRect(h, nullptr, FALSE); return 0; }
    if (m == WM_MOUSEMOVE && g_ui) {
        g_ui->mouseMove((int)(short)LOWORD(l), (int)(short)HIWORD(l)); return 0;
    }
    if (m == WM_LBUTTONDOWN && g_ui) {
        g_ui->mouseDown((int)(short)LOWORD(l), (int)(short)HIWORD(l)); return 0;
    }
    if (m == WM_MOUSEWHEEL && g_ui) {
        g_ui->mouseWheel(0, 0, (int)GET_WHEEL_DELTA_WPARAM(w)); return 0;
    }
    if (m == WM_CHAR && g_ui) { g_ui->keyDown(0, (wchar_t)w); return 0; }
    if (m == WM_KEYDOWN && g_ui && w == VK_BACK) { g_ui->keyDown(VK_BACK, 0); return 0; }
    if (m == WM_CLOSE || m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}

// Original DataStore +0x1f28 (FUN_14012b100): the subset list holds the champions
// actually offered in ARAM BAN_PICK, so it is the primary source and is valid
// before lock-in. pickable-champion-ids is the 173-id validation set used by
// ClientAutomation::tick for auto-swap, NOT a display list.
static J buildCandidates(const J& parsed, const std::string& subsetBody) {
    J cand; cand.t = J::Arr;
    auto addCand = [&](int cid) {
        if (cid <= 0 || cand.a.size() >= 6) return;
        for (const J& e : cand.a)
            if (e.inum("championId") == cid) return;
        J en; en.t = J::Obj;   // must be Obj or inum(key) returns 0
        en.o["championId"] = J(cid);
        cand.a.push_back(en);
    };
    J sub = J::parse(subsetBody);
    const J* subIds = sub.isObj() ? sub.get("championIds") : nullptr;
    const J& subArr = subIds ? *subIds : sub;
    for (const J& e : subArr.a)
        addCand(e.isNum() ? e.inum() : e.inum("championId"));
    for (const J& e : parsed.at("benchChampions").a) addCand(e.inum("championId"));
    for (const J& grp : parsed.at("actions").a)
        for (const J& a : grp.a)
            if (!a.truthy("completed")) addCand(a.inum("championId"));
    return cand;
}

// Convert the ONNX/OCR card list into native overlay badges. bbox is relative
// to the captured window rect, so add the capture origin for screen placement.
static std::vector<CardBadge> makeBadges(const J& cards, const J& augments, int ox, int oy,
                                         std::string* idsOut) {
    std::vector<CardBadge> badges;
    int best = -1;
    double bestWR = -1;
    for (size_t i = 0; i < cards.a.size(); ++i) {
        const J& c = cards.a[i];
        CardBadge b;
        std::string aid = c.dstr("augmentId");
        if (idsOut) *idsOut += aid + ",";
        const J* a = augments.get(aid);
        // Unmatched detections are scene false positives (kill banners etc.):
        // never show an empty "?" badge over normal gameplay.
        if (!a || a->dstr("tier").empty()) continue;
        b.id = aid; b.name = a->dstr("name");
        b.winRate = a->dnum("winRate"); b.pickRate = a->dnum("pickRate");
        b.tier = a->dstr("tier"); b.sampleCount = a->inum("sampleCount");
        if (c.at("bbox").isArr() && c.at("bbox").a.size() >= 4) {
            b.x = c.at("bbox").a[0].inum() + ox;
            b.y = c.at("bbox").a[1].inum() + oy;
            b.w = c.at("bbox").a[2].inum() + ox - b.x;
            b.h = c.at("bbox").a[3].inum() + oy - b.y;
        }
        badges.push_back(b);
        if (b.winRate > bestWR) { bestWR = b.winRate; best = (int)badges.size() - 1; }
    }
    if (best >= 0) badges[best].recommended = true;
    return badges;
}

static std::wstring g_root;
static FILE* g_log = nullptr;

static void logLine(const std::string& msg) {
    if (!g_log) return;
    time_t t = time(nullptr);
    struct tm tm{};
    localtime_s(&tm, &t);
    char ts[32];
    strftime(ts, sizeof(ts), "%H:%M:%S", &tm);
    fprintf(g_log, "[%s] %s\n", ts, msg.c_str());
    fflush(g_log);
}
static std::wstring rootDir() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring p(buf);
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? p : p.substr(0, pos);
}

static std::wstring resolvePythonForImport() {
    // Prefer the bundled runtime first: it ships Pillow, which the importer
    // uses to convert new WebP icons to PNG. Fall back to PATH python.
    wchar_t profile[MAX_PATH];
    DWORD pn = GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH);
    if (pn && pn < MAX_PATH) {
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((std::wstring(profile) +
            L"\\.workbuddy\\binaries\\python\\versions\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != L'.') {
                    std::wstring p = std::wstring(profile) +
                        L"\\.workbuddy\\binaries\\python\\versions\\" + fd.cFileName + L"\\python.exe";
                    if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        FindClose(h);
                        return p;
                    }
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    wchar_t buf[MAX_PATH];
    DWORD n = SearchPathW(nullptr, L"python.exe", nullptr, MAX_PATH, buf, nullptr);
    if (n && n < MAX_PATH) return std::wstring(buf);
    return L"python.exe";
}

static std::wstring pickDataFile(HWND owner) {
    wchar_t buf[MAX_PATH] = {0};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"资料文件 (*.zip;*.json)\0*.zip;*.json\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"选择新版资料包或资料 JSON";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&ofn)) return L"";
    return std::wstring(buf);
}

// Runs scripts/import-pack.py and returns true on success; msg holds the
// user-facing status message created by the script.
static bool runImportScript(const std::wstring& root, const std::wstring& file, std::wstring& msg) {
    std::wstring script = root + L"\\scripts\\import-pack.py";
    std::wstring resultPath = root + L"\\data\\_import-result.json";
    DeleteFileW(resultPath.c_str());
    std::wstring py = resolvePythonForImport();
    std::wstring cmd = L"\"" + py + L"\" \"" + script + L"\" --root \"" + root +
                       L"\" --file \"" + file + L"\"";
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                             nullptr, root.c_str(), &si, &pi);
    if (!ok) { msg = L"导入失败：无法启动 Python 脚本"; return false; }
    DWORD wait = WaitForSingleObject(pi.hProcess, 180000);
    DWORD code = 1;
    if (wait == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    else TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    J res = J::parse(readAllText(resultPath));
    std::string m = res.dstr("message");
    if (!m.empty()) msg = toWide(m);
    if (res.at("ok").truthy() && code == 0) return true;
    if (msg.empty()) msg = L"导入失败（脚本退出码 " + std::to_wstring(code) + L"）";
    return false;
}
static void rawLog(const std::wstring& path, const char* msg) {
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD n = 0;
        WriteFile(h, msg, (DWORD)strlen(msg), &n, nullptr);
        WriteFile(h, "\n", 1, &n, nullptr);
        CloseHandle(h);
    }
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    g_root = rootDir();
    rawLog(g_root + L"\\data\\native.log", "=== start ===");
    bool demo = false;
    std::wstring demoPath, visionTest;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            std::wstring a = argv[i];
            if (a == L"--demo") demo = true;
            else if (a.rfind(L"--session=", 0) == 0) { demo = true; demoPath = a.substr(10); }
            else if (a.rfind(L"--vision-test=", 0) == 0) visionTest = a.substr(14);
        }
        LocalFree(argv);
    }
    g_log = _wfopen((g_root + L"\\data\\native.log").c_str(), L"a");
    logLine("=== native engine start ===");
    setVisionLog(logLine);

    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\ARAMLabLite_Native_Overlay");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        logLine("already running, exit");
        if (g_log) fclose(g_log);
        return 0;
    }

    J champStats = J::parse(readAllText(g_root + L"\\data\\champion-stats.json"));
    J spellNames = J::parse(readAllText(g_root + L"\\data\\spell-names.json"));
    J augments = J::parse(readAllText(g_root + L"\\data\\augments-brief.json"));
    J settings = J::parse(readAllText(g_root + L"\\data\\native-settings.json"));
    J matches;
    logLine("champion-stats=" + std::to_string(champStats.o.size()) +
            " spells=" + std::to_string(spellNames.o.size()) +
            " augments=" + std::to_string(augments.o.size()));

    Overlay overlay;
    if (!overlay.init()) {
        logLine("overlay init failed");
        if (g_log) fclose(g_log);
        return 1;
    }
    NativeUi ui;
    auto saveSettings = [&]() {
        writeAllText(g_root + L"\\data\\native-settings.json", settings.dump());
        writeAllText(g_root + L"\\data\\replica-settings.json", settings.dump());
        logLine("settings saved");
    };

    auto showPanel = [&](const J& session) {
        overlay.setChampSelect(session, champStats, spellNames,
            settings.at("dataPanel").truthy() || settings.at("dataPanel").isNull(),
            settings.at("teamSide").truthy() || settings.at("teamSide").isNull(),
            settings.at("premade").truthy() || settings.at("premade").isNull(),
            settings.at("recent").truthy() || settings.at("recent").isNull(),
            settings.at("spellHint").truthy() || settings.at("spellHint").isNull());
    };

    if (!visionTest.empty()) {
        // Offline end-to-end check of the ONNX/OCR -> badge path (no LCU needed).
        VisionWorker vt;
        if (vt.ensureStarted(g_root)) {
            J req;
            req["cmd"] = "analyze";
            req["imagePath"] = toUtf8(visionTest);
            req["confThresh"] = 0.25;
            req["id"] = 1;
            DWORD t0 = GetTickCount();
            J rep = vt.request(req, 20000);
            std::string ids;
            std::vector<CardBadge> badges = rep.at("ok").truthy()
                ? makeBadges(rep.at("cards"), augments, 0, 0, &ids)
                : std::vector<CardBadge>();
            overlay.setCards(badges, !badges.empty());
            logLine("vision-test ok=" + std::to_string(rep.at("ok").truthy()) +
                    " badges=" + std::to_string(badges.size()) + " ids=[" + ids +
                    "] elapsed=" + std::to_string(GetTickCount() - t0) +
                    " error=" + rep.at("error").str());
        }
        DWORD start = GetTickCount();
        while (GetTickCount() - start < 60000) {
            MSG msg;
            if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            overlay.ensureTopmost();
            Sleep(50);
        }
        vt.stop();
        overlay.shutdown();
        if (g_log) fclose(g_log);
        return 0;
    }

    if (demo) {
        J demoSession = J::parse(readAllText(demoPath.empty() ? g_root + L"\\data\\demo-session.json" : demoPath));
        if (!demoSession.get("candidates")) {
            // Same path as live LCU: build from the subset/bench/action data.
            demoSession.o["candidates"] = buildCandidates(demoSession,
                readAllText(g_root + L"\\data\\subset-champion-list.json"));
            std::string ids;
            for (const J& e : demoSession.at("candidates").a)
                ids += std::to_string(e.inum("championId")) + ",";
            logLine("demo candidates=[" + ids + "]");
        }
        showPanel(demoSession);
        logLine("demo session displayed");
        DWORD start = GetTickCount();
        while (GetTickCount() - start < 60000) {
            MSG msg;
            if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            overlay.ensureTopmost();
            Sleep(50);
        }
        overlay.shutdown();
        if (g_log) fclose(g_log);
        return 0;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"ARAMLabLiteMain";
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    RegisterClassExW(&wc);
    g_mainWnd = CreateWindowExW(0, wc.lpszClassName, L"海克斯大乱斗助手",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1100, 740,
        nullptr, nullptr, wc.hInstance, nullptr);
    if (!g_mainWnd) {
        logLine("main window creation failed");
        overlay.shutdown();
        if (g_log) fclose(g_log);
        return 1;
    }
    ui.init(g_mainWnd, g_root, &augments, &champStats, &spellNames, &settings);
    ui.setSettingsChanged(saveSettings);
    ui.setImportHandler([&]() -> std::wstring {
        std::wstring file = pickDataFile(g_mainWnd);
        if (file.empty()) return L"";
        logLine("import requested: " + toUtf8(file));
        std::wstring msg;
        bool ok = runImportScript(g_root, file, msg);
        if (ok) {
            J newAug = J::parse(readAllText(g_root + L"\\data\\augments-brief.json"));
            J newChamp = J::parse(readAllText(g_root + L"\\data\\champion-stats.json"));
            J newSpells = J::parse(readAllText(g_root + L"\\data\\spell-names.json"));
            if (newAug.isObj()) augments = newAug;
            if (newChamp.isObj()) champStats = newChamp;
            if (newSpells.isObj()) spellNames = newSpells;
            logLine("import ok augments=" + std::to_string(augments.o.size()) +
                    " champions=" + std::to_string(champStats.o.size()));
        } else {
            logLine("import failed: " + toUtf8(msg));
        }
        return msg;
    });
    g_ui = &ui;
    ShowWindow(g_mainWnd, SW_SHOW);
    SetTimer(g_mainWnd, 1, 40, nullptr);

    LcuCred cred;
    VisionWorker vision;
    DWORD lastDisc = 0, lastPoll = 0, lastTop = 0, lastVision = 0, lastStatus = 0, lastMatches = 0;
    std::string lastPhase, lastSession, lastPickable, lastSubset;
    std::vector<int> lastBenchIds;
    DWORD lastPick = 0;
    int emptyPolls = 0, cardCount = 0;
    bool savedFirstSession = false, probedLcu = false;
    bool visionPending = false;
    DWORD visionSent = 0;
    int visionOX = 0, visionOY = 0;
    DWORD lastFpCheck = 0;
    // Session state machine (ported from Veyra Assist's mayhem-assistant):
    // title-strip probes decide panel/slot visibility, capture revisions drop
    // in-flight ONNX results, and every change invalidates only its own slot.
    TitleProbe lastProbe;
    bool probeReady = false;
    int slotOn[TitleProbe::SLOT] = { 0, 0, 0 };
    int slotFrames[TitleProbe::SLOT] = { 0, 0, 0 };
    int slotMiss[TitleProbe::SLOT] = { 0, 0, 0 };
    DWORD lastSlotChange[TitleProbe::SLOT] = { 0, 0, 0 };
    std::vector<CardBadge> slotBadges = std::vector<CardBadge>(TitleProbe::SLOT);
    DWORD quickUntil = 0;             // burst-confirm window after any change
    DWORD lastObservationAt = 0;      // last successful probe (1500ms expiry)
    DWORD sessionRevision = 1;        // bumped on panel/slot change
    DWORD captureSeq = 0, pendingSeq = 0, pendingRevision = 0;
    bool panelVisible = false;
    bool forceVision = false;
    HWND cachedGame = nullptr;

    // Publish the three confirmed slots as one layered-window update.
    auto publishBadges = [&]() {
        std::vector<CardBadge> v;
        int best = -1;
        double bw = -1;
        for (auto& b : slotBadges) b.recommended = false;
        for (int i = 0; i < TitleProbe::SLOT; ++i) {
            if (slotBadges[i].id.empty()) continue;
            v.push_back(slotBadges[i]);
            if (slotBadges[i].winRate > bw) { bw = slotBadges[i].winRate; best = (int)v.size() - 1; }
        }
        if (best >= 0) v[best].recommended = true;
        cardCount = (int)v.size();
        overlay.setCards(v, !v.empty());
    };
    // Veyra's session.invalidate(): drop every binding and hide the overlay.
    auto invalidateSession = [&](const char* why) {
        for (int i = 0; i < TitleProbe::SLOT; ++i) slotBadges[i] = CardBadge();
        overlay.hideCards();
        cardCount = 0;
        ++sessionRevision;
        logLine(std::string("session invalidate: ") + why);
    };

    for (;;) {
        MSG msg;
        BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) break;
        if (msg.message != WM_TIMER) { DispatchMessageW(&msg); continue; }
        DWORD now = GetTickCount();

        if (now - lastDisc > (cred.valid() ? 5000 : 2000)) {
            LcuCred next = discoverLcu();
            if (next.valid()) {
                if (!cred.valid() || next.port != cred.port || next.token != cred.token)
                    logLine("LCU discovered port=" + std::to_string(next.port));
                cred = next;
            } else if (cred.valid() && ++emptyPolls > 6) {
                cred = LcuCred();
                overlay.hideChampSelect();
                overlay.hideCards();
                lastPhase.clear(); lastSession.clear();
            }
            lastDisc = now;
        }

        int interval = (lastPhase == "ChampSelect") ? 200 : 1200;
        if (cred.valid() && now - lastPoll >= interval) {
            lastPoll = now;
            HttpReply phase = lcuGet(cred.token, cred.port, "/lol-gameflow/v1/gameflow-phase", 800);
            if (phase.ok()) {
                std::string ph = J::parse(phase.body).str();
                if (ph != lastPhase) { logLine("phase=" + ph); lastPhase = ph; }
            }
            if (!probedLcu) {
                probedLcu = true;
                HttpReply pk = lcuGet(cred.token, cred.port,
                    "/lol-champ-select/v1/pickable-champion-ids", 800);
                logLine("LCU probe pickable status=" + std::to_string(pk.status) +
                        " body=" + pk.body.substr(0, 240));
            }
            if (lastPhase == "ChampSelect") {
                // Original ClientAutomation/ClientState logic (FUN_14012b100):
                // candidates come from the LCU endpoints, populated during BAN_PICK
                // long before benchChampions appears in /session.
                bool pickChanged = false, subsetChanged = false;
                if (now - lastPick >= 500) {
                    lastPick = now;
                    // Original FUN_14012b100 requests both endpoints in one tick.
                    HttpReply pick = lcuGet(cred.token, cred.port,
                        "/lol-champ-select/v1/pickable-champion-ids", 800);
                    std::string body = pick.ok() ? pick.body : "";
                    pickChanged = (body != lastPickable);
                    if (pickChanged) {
                        lastPickable = body;
                        if (pick.ok())
                            writeAllText(g_root + L"\\data\\pickable-champion-ids.json", pick.body);
                    }
                    HttpReply subset = lcuGet(cred.token, cred.port,
                        "/lol-lobby-team-builder/champ-select/v1/subset-champion-list", 800);
                    std::string sbody = subset.ok() ? subset.body : "";
                    subsetChanged = (sbody != lastSubset);
                    lastSubset = sbody;
                    if (subsetChanged && subset.ok())
                        writeAllText(g_root + L"\\data\\subset-champion-list.json", subset.body);
                }
                HttpReply sess = lcuGet(cred.token, cred.port, "/lol-champ-select/v1/session", 800);
                if (sess.ok()) {
                    bool sessionChanged = (sess.body != lastSession);
                    if (sessionChanged) {
                        lastSession = sess.body;
                        writeAllText(g_root + L"\\data\\last-champ-select.json", sess.body);
                        if (!savedFirstSession) {
                            savedFirstSession = true;
                            writeAllText(g_root + L"\\data\\first-champ-select.json", sess.body);
                        }
                    }
                    if (sessionChanged || pickChanged || subsetChanged) {
                        J parsed = J::parse(sess.body);
                        J cand = buildCandidates(parsed, lastSubset);
                        parsed.o["candidates"] = cand;
                        std::string candIds;
                        for (const J& e : cand.a) {
                            char sb[24]; std::snprintf(sb, sizeof(sb), "%d,", e.inum("championId"));
                            candIds += sb;
                        }
                        std::string actIds;
                        const J& actions = parsed.at("actions");
                        for (size_t gi = 0; gi < actions.a.size(); ++gi) {
                            const J& grp = actions.a[gi];
                            for (size_t ai = 0; ai < grp.a.size(); ++ai) {
                                const J& a = grp.a[ai];
                                char b[64];
                                std::snprintf(b, sizeof(b), "[%s c=%d cell=%d done=%d]",
                                    a.dstr("type").c_str(), a.inum("championId"),
                                    a.inum("actorCellId"), a.truthy("completed") ? 1 : 0);
                                actIds += b;
                            }
                        }
                        logLine("champ-select panel updated bytes=" + std::to_string(sess.body.size()) +
                                " phase=" + parsed.at("timer").dstr("phase") +
                                " myTeam=" + std::to_string(parsed.at("myTeam").a.size()) +
                                " theirTeam=" + std::to_string(parsed.at("theirTeam").a.size()) +
                                " bench=" + std::to_string(parsed.at("benchChampions").a.size()) +
                                " actions=" + std::to_string(parsed.at("actions").a.size()) +
                                " localCell=" + std::to_string(parsed.inum("localPlayerCellId")) +
                                " subset=" + lastSubset +
                                " pickableN=" + std::to_string(J::parse(lastPickable).a.size()) +
                                " cand=[" + candIds + "] " + actIds);
                        showPanel(parsed);
                    }
                } else {
                    overlay.hideChampSelect();
                    lastSession.clear();
                }
            } else {
                if (!lastSession.empty()) { overlay.hideChampSelect(); lastSession.clear(); }
                lastBenchIds.clear();
                lastPickable.clear();
                lastSubset.clear();
                savedFirstSession = false;
            }
        }

        // Match history (read-only LCU)
        if (cred.valid() && now - lastMatches > 15000) {
            lastMatches = now;
            HttpReply mh = lcuGet(cred.token, cred.port,
                "/lol-match-history/v1/products/lol/current-summoner/matches?begIndex=0&endIndex=20", 1200);
            if (mh.ok()) {
                J parsed = J::parse(mh.body);
                if (parsed.get("games") || parsed.get("matches")) {
                    matches = parsed;
                    ui.setMatches(matches);
                    const J* gl = parsed.get("games");
                    if (gl && gl->isObj()) gl = gl->get("games");
                    size_t n = (gl && gl->isArr()) ? gl->a.size() : 0;
                    logLine("match history updated games=" + std::to_string(n));
                }
            }
        }

        // Augment card recognition: only in match AND a visible game window exists.
        // The original OverlayPresenter gates on game phase/window presence, not on
        // exact foreground HWND equality (fullscreen D3D often uses a child window).
        bool cardOn = settings.at("cardOverlay").truthy() || settings.at("cardOverlay").isNull();
        // Title-strip probes decide panel/slot visibility with cheap GDI geometry
        // (Veyra Assist session model), never with a slow ONNX result.
        if (lastPhase == "InProgress" && cardOn && now - lastFpCheck >= 250) {
            lastFpCheck = now;
            HWND gw = cachedGame;
            if (!gw || !IsWindow(gw) || !IsWindowVisible(gw) || IsIconic(gw))
                gw = findGameWindowHandle();
            cachedGame = gw;
            TitleProbe p;
            if (captureTitleProbe(gw, p)) {
                lastObservationAt = now;
                bool changed = false;
                for (int i = 0; i < TitleProbe::SLOT; ++i) {
                    bool v = p.dark[i] >= 60;
                    if (v) { slotMiss[i] = 0; if (slotFrames[i] < 2) ++slotFrames[i]; }
                    else { slotFrames[i] = 0; if (slotMiss[i] < 2) ++slotMiss[i]; }
                    // observe(): two consecutive frames before a scene is accepted.
                    if (slotFrames[i] >= 2 && !slotOn[i]) {
                        slotOn[i] = 1; slotBadges[i] = CardBadge(); changed = true;
                        logLine("slot " + std::to_string(i) + " opened dark=" +
                                std::to_string(p.dark[i]));
                    } else if (slotMiss[i] >= 2 && slotOn[i]) {
                        slotOn[i] = 0; slotBadges[i] = CardBadge(); changed = true;
                        logLine("slot " + std::to_string(i) + " closed dark=" +
                                std::to_string(p.dark[i]));
                    }
                    // updateTitles(): only a changed title strip invalidates its slot.
                    if (slotOn[i] && probeReady) {
                        long sum = 0;
                        const int N = TitleProbe::SW * TitleProbe::SH;
                        for (int k = 0; k < N; ++k)
                            sum += std::abs((int)p.sig[i][k] - (int)lastProbe.sig[i][k]);
                        int diff = (int)(sum / N);
                        if (diff >= 18 && now - lastSlotChange[i] > 700) {
                            lastSlotChange[i] = now;
                            if (!slotBadges[i].id.empty()) changed = true;
                            slotBadges[i] = CardBadge();
                            logLine("slot " + std::to_string(i) + " title changed diff=" +
                                    std::to_string(diff));
                        }
                    }
                }
                if (!probeReady)
                    logLine("title probe ready dark=[" + std::to_string(p.dark[0]) + "," +
                            std::to_string(p.dark[1]) + "," + std::to_string(p.dark[2]) + "]");
                lastProbe = p;
                probeReady = true;
                int onCount = slotOn[0] + slotOn[1] + slotOn[2];
                bool visible = onCount >= 2;
                if (visible != panelVisible) {
                    panelVisible = visible;
                    changed = true;
                    if (!visible) {
                        // Panel closed: invalidate immediately, no stale ratings.
                        for (int i = 0; i < TitleProbe::SLOT; ++i) slotBadges[i] = CardBadge();
                        overlay.hideCards();
                        cardCount = 0;
                        logLine("card panel closed -> invalidate");
                    } else {
                        logLine("card panel opened -> analyze");
                    }
                }
                if (changed) {
                    ++sessionRevision;
                    forceVision = true;
                    quickUntil = now + 5000;
                    publishBadges();
                }
            }
        }
        // expire(1500ms): no fresh probe means the published view is stale.
        if (lastObservationAt && now - lastObservationAt > 1500 &&
            (panelVisible || cardCount > 0)) {
            invalidateSession("observation expired");
            panelVisible = false;
            for (int i = 0; i < TitleProbe::SLOT; ++i) {
                slotOn[i] = 0; slotFrames[i] = 0; slotMiss[i] = 0;
            }
            probeReady = false;
            lastObservationAt = 0;
            quickUntil = 0;
        }
        // During a change burst, re-capture quickly so a transition frame can
        // never leave the overlay one step behind. Idle polling stays cheap.
        DWORD visionInterval = now < quickUntil ? 900 : (panelVisible ? 3500 : 6000);
        if (!visionPending && (now - lastVision >= visionInterval || forceVision)) {
            lastVision = now;      // throttle even when capture fails
            if (lastPhase == "InProgress" && cardOn) {
                HWND game = nullptr;
                int originX = 0, originY = 0;
                std::wstring cap = g_root + L"\\data\\.native-capture.png";
                if (captureGameWindow(g_root, cap, &game, &originX, &originY)) {
                    if (vision.ensureStarted(g_root)) {
                        J req;
                        req["cmd"] = "analyze";
                        req["imagePath"] = toUtf8(cap);
                        req["confThresh"] = 0.25;
                        req["id"] = 1;
                        if (vision.post(req)) {
                            visionPending = true;
                            visionSent = now;
                            visionOX = originX;
                            visionOY = originY;
                            pendingSeq = ++captureSeq;
                            pendingRevision = sessionRevision;
                            forceVision = false;
                        }
                    }
                }
            }
            forceVision = false;   // consume: a failed attempt must not spin at 40ms
            if (lastPhase != "InProgress" || !cardOn) {
                overlay.hideCards();
                for (int i = 0; i < TitleProbe::SLOT; ++i) {
                    slotBadges[i] = CardBadge();
                    slotOn[i] = slotFrames[i] = slotMiss[i] = 0;
                }
                cardCount = 0;
                cachedGame = nullptr;
                panelVisible = false;
                probeReady = false;
                quickUntil = 0;
                lastObservationAt = 0;
                ++sessionRevision;
                if (vision.alive() && now - vision.lastUsed > 30000) vision.stop();
            }
        }
        if (visionPending) {
            J rep;
            if (vision.poll(rep)) {
                visionPending = false;
                if (pendingRevision != sessionRevision) {
                    // _current()/captureSequence: a result from a previous panel
                    // or card set must never overwrite the new session state.
                    logLine("vision result discarded seq=" + std::to_string(pendingSeq) +
                            " rev=" + std::to_string(pendingRevision) + "->" +
                            std::to_string(sessionRevision));
                } else if (!rep.at("ok").truthy()) {
                    logLine("vision reply error=" + rep.at("error").str() +
                            " elapsed=" + std::to_string(now - visionSent));
                } else if (rep.at("cards").isArr()) {
                    const J& cards = rep.at("cards");
                    std::string ids;
                    std::vector<CardBadge> badges = makeBadges(cards, augments, visionOX, visionOY, &ids);
                    // Map detections to the three fixed slots by their centre x.
                    // Only unconfirmed slots are filled; confirmed ones keep their
                    // rating as long as their title strip has not changed.
                    float sx = (float)GetSystemMetrics(SM_CXSCREEN) / 1920.0f;
                    if (sx <= 0) sx = 1.0f;
                    int filled = 0;
                    for (const auto& b : badges) {
                        float cx = (float)b.x + (float)b.w / 2.0f;
                        int idx = (int)std::floor((cx - 620.0f * sx) / (342.0f * sx) + 0.5f);
                        if (idx < 0 || idx >= TitleProbe::SLOT) continue;
                        if (std::fabs(cx - (620.0f + 342.0f * idx) * sx) > 180.0f * sx) continue;
                        if (slotOn[idx] && slotBadges[idx].id.empty()) {
                            slotBadges[idx] = b;
                            ++filled;
                        }
                    }
                    publishBadges();
                    logLine("card badges=" + std::to_string(cardCount) + " ids=[" + ids + "]" +
                            " filled=" + std::to_string(filled) + " seq=" +
                            std::to_string(pendingSeq) +
                            " elapsed=" + std::to_string(now - visionSent));
                    bool complete = true;
                    for (int i = 0; i < TitleProbe::SLOT; ++i)
                        if (slotOn[i] && slotBadges[i].id.empty()) complete = false;
                    if (panelVisible && !complete) quickUntil = now + 3000;
                    else if (now < quickUntil) quickUntil = 0;
                }
            } else if (!vision.alive() || now - visionSent > 20000) {
                logLine("vision reply timed out or worker lost");
                visionPending = false;
                if (vision.alive()) vision.stop();
            }
        }
        if (now - lastTop > 2000) {
            overlay.ensureTopmost();
            lastTop = now;
        }
        if (now - lastStatus > 1000) {
            ui.setStatus(lastPhase, cred.valid(), cardCount, vision.alive());
            lastStatus = now;
        }
    }
    g_ui = nullptr;
    ui.shutdown();
    overlay.shutdown();
    if (g_log) fclose(g_log);
    return 0;
}
