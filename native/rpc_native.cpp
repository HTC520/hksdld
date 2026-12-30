#include "webui.h"
#include "http.h"
#include "lcu.h"
#include "json.h"
#include <algorithm>
#include <cstdio>
#include <set>

static WebUiHost* g_ui = nullptr;
static std::wstring g_root;
static J g_catalog, g_state, g_settings, g_ratings, g_champStats;
static bool g_catalogLoaded = false, g_ratingsLoaded = false;
static LcuCred g_cred;
static DWORD g_credAt = 0;

static void ensureCatalog() {
    if (g_catalogLoaded) return;
    g_catalog = J::parse(readAllText(g_root + L"\\data\\catalog.json"));
    g_catalogLoaded = true;
}
static void ensureRatings() {
    if (g_ratingsLoaded) return;
    g_ratings = J::parse(readAllText(g_root + L"\\data\\augment-ratings.json"));
    g_ratingsLoaded = true;
}
static void pushState(const std::string& slice, const J& data) {
    if (!g_ui) return;
    J msg;
    msg["v"] = 2;
    msg["type"] = "state";
    msg["slice"] = slice;
    msg["data"] = data;
    g_ui->postMessage(msg);
}
static void pushCatalog() {
    if (!g_ui) return;
    ensureCatalog();
    J msg;
    msg["v"] = 2;
    msg["type"] = "catalog";
    msg["catalog"] = g_catalog;
    g_ui->postMessage(msg);
}
static void saveSettings() {
    writeAllText(g_root + L"\\data\\native-settings.json", g_settings.dump());
    writeAllText(g_root + L"\\data\\replica-settings.json", g_settings.dump());
}

static J rateCards(const J& args) {
    ensureRatings();
    const J& global = g_ratings.at("global");
    std::string champId = args.dstr("championId");
    const J* byChamp = champId.empty() ? nullptr : g_ratings.at("byChampion").get(champId);
    J items; items.t = J::Arr;
    const J& ids = args.at("augmentIds");
    if (ids.isArr()) {
        for (size_t i = 0; i < ids.a.size(); ++i) {
            std::string id = ids.a[i].str();
            const J* g = global.get(id);
            if (!g) continue;
            J item = *g;
            item["id"] = id;
            double wr = g->dnum("augmentWinRate", 0);
            std::string tier = g->dstr("augmentTier");
            if (byChamp) {
                for (size_t j = 0; j < byChamp->a.size(); ++j) {
                    if (byChamp->a[j].dstr("id") == id) {
                        const J& cr = byChamp->a[j];
                        wr = cr.dnum("score", wr);
                        tier = cr.dstr("tier", tier);
                        item["champion"] = cr;
                        break;
                    }
                }
            }
            item["effectiveWinRate"] = wr;
            item["tier"] = tier;
            items.a.push_back(item);
        }
    }
    std::sort(items.a.begin(), items.a.end(), [](const J& a, const J& b) {
        return a.dnum("effectiveWinRate") > b.dnum("effectiveWinRate");
    });
    J out;
    out["items"] = items;
    out["championId"] = champId;
    out["sample"] = args.dstr("sample", "all");
    out["pickedIds"] = args.at("pickedIds");
    if (!items.a.empty() && items.a[0].dnum("effectiveWinRate") > 0.5) out["recommendedId"] = items.a[0].dstr("id");
    return out;
}

static const std::set<std::string> CLOUD_METHODS = {
    "history.ai", "highlights.recent", "highlights.manual", "highlights.status", "highlights.open",
    "combat.board", "combat.membership", "leaderboard.me", "leaderboard.top",
    "account.login", "account.register", "account.sendCode", "account.reset", "account.changePassword",
    "account.logout", "account.nickname", "account.avatar", "account.privacy",
    "miniprogram.bindCode", "miniprogram.unbind", "annual.start", "annual.data", "annual.upload",
    "annual.openWindow", "annual.closeWindow", "account.clearCloud", "account.sync", "account.resolve",
    "account.uploadConfig", "account.downloadConfig", "account.deleteConfig", "account.history",
    "account.restore", "account.devices", "account.logoutDevice", "account.exportConfig",
    "sponsor.code", "workbuddy.login", "workbuddy.logout", "workbuddy.points",
    "support.selfCheck", "support.act", "support.aiPrepare", "support.aiDiagnose", "support.ask",
    "support.ignore", "support.screenshots", "support.prepare", "support.submit", "support.list",
    "support.detail", "support.prepareReply", "support.reply", "software.download", "equipment.export",
};

static J handleRpc(const J& msg) {
    std::string method = msg.dstr("method");
    const J& args = msg.at("args");
    J err;
    err["error"] = "离线本地版未启用该功能";

    if (method == "app.ready") {
        pushCatalog();
        for (const auto& kv : g_state.o) pushState(kv.first, kv.second);
        J r;
        r["ready"] = true;
        r["version"] = g_catalog.at("version").str("1.0.0");
        return r;
    }
    if (method == "option.set") {
        std::string key = args.dstr("key");
        if (!key.empty()) {
            g_settings[key] = args.at("value");
            saveSettings();
            g_state["options"] = g_settings;
            pushState("options", g_settings);
        }
        return J(true);
    }
    if (method == "window.minimize" || method == "window.close" || method == "app.exit") {
        if (g_ui) PostMessageW(FindWindowW(nullptr, L"海克斯大乱斗助手"), WM_CLOSE, 0, 0);
        return J(true);
    }
    if (method == "window.maximize") {
        HWND w = FindWindowW(nullptr, L"海克斯大乱斗助手");
        if (w) ShowWindow(w, IsZoomed(w) ? SW_RESTORE : SW_MAXIMIZE);
        return J(true);
    }
    if (method == "window.drag" || method == "window.resizeStart") return J(true);
    if (method == "champion.detail") {
        ensureCatalog();
        std::string id = args.dstr("id");
        const J* st = g_champStats.get(id);
        J r;
        if (st) r = *st;
        for (size_t i = 0; i < g_catalog.at("champions").a.size(); ++i) {
            const J& c = g_catalog.at("champions").a[i];
            if (c.dstr("id") == id || std::to_string(c.inum("id")) == id) {
                for (const auto& kv : c.o) r[kv.first] = kv.second;
                break;
            }
        }
        return r;
    }
    if (method == "champion.skins") {
        int id = args.at("id").inum(0);
        J arr; arr.t = J::Arr;
        J skin; skin["id"] = id * 1000; skin["name"] = "默认皮肤"; skin["isBase"] = true;
        arr.a.push_back(skin);
        return arr;
    }
    if (method == "champion.splash") {
        J r; r["url"] = "";
        return r;
    }
    if (method == "data.check") {
        J r;
        r["version"] = g_catalog.at("version").str("1.0.0");
        r["date"] = g_catalog.at("dataDate").str("");
        r["ok"] = true; r["updating"] = false;
        return r;
    }
    if (method == "data.redownload" || method == "data.import") {
        J r; r["ok"] = true; r["message"] = "本地数据包已就绪"; return r;
    }
    if (method == "software.check") {
        J r; r["state"] = "latest"; r["current"] = "1.0.0"; r["latest"] = "1.0.0"; r["message"] = "";
        return r;
    }
    if (method == "software.restart") {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        STARTUPINFOW si{}; si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        CreateProcessW(exe, nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);
        return J(true);
    }
    if (method == "env.detect") {
        J r; r["windowMode"] = "unknown"; r["game"] = ""; return r;
    }
    if (method == "env.borderless") {
        J r; r["ok"] = false; r["message"] = "请手动切换游戏为无边框模式"; return r;
    }
    if (method == "client.presence") {
        J r; r["ok"] = true; r["presence"] = args.dstr("presence", "unchanged"); return r;
    }
    if (method == "live.watch") {
        J r; r["ok"] = true; r["watching"] = args.at("enabled").truthy(); return r;
    }
    if (method == "rating.query") return rateCards(args);
    if (method == "rating.self" || method == "history.summary" || method == "history.page" ||
        method == "history.match" || method == "history.metrics" || method == "history.timeline" ||
        method == "history.draft") {
        J r; r["items"] = J(); r["rows"] = J(); r["total"] = 0;
        return r;
    }
    if (method == "app.exportLog") {
        J r; r["message"] = "日志已保存至 data/native.log"; return r;
    }
    if (method == "app.uploadNoticeAck" || method == "guide.step" || method == "announcement.dismiss" ||
        method == "support.firstRunDone" || method == "augment.select" || method == "teammateBlock.remove" ||
        method == "equipment.resetPosition" || method == "share.prompt" || method == "open.link" ||
        method == "clipboard.copy") return J(true);
    if (method == "support.status") {
        J r; r["available"] = false; r["workbuddy"] = J(); r["workbuddy"]["signedIn"] = false; return r;
    }
    if (method == "officialAccounts.list" || method == "publishedBadges.players") {
        J a; a.t = J::Arr; return a;
    }
    if (method == "support.list") {
        J r; r["items"] = J(); r["items"].t = J::Arr; return r;
    }
    if (CLOUD_METHODS.count(method)) return err;
    return err;
}

void initNativeRpc(WebUiHost* ui, const std::wstring& root) {
    g_ui = ui;
    g_root = root;
    g_state = J::parse(readAllText(root + L"\\data\\initial-state.json"));
    g_settings = J::parse(readAllText(root + L"\\data\\native-settings.json"));
    if (g_settings.isNull()) g_settings = g_state.at("options");
    g_champStats = J::parse(readAllText(root + L"\\data\\champion-stats.json"));
    ui->setCallHandler(handleRpc);
}
