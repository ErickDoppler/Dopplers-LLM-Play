#include "core/schedule.h"
#include "core/chats.h"
#include "core/settings.h"
#include "core/webact.h"
#include "ui/browser.h"
#include "util/sys.h"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <ctime>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace schedule {
namespace {
struct Item {
    std::string id, owner, name, when, hash, chat, result, text;
    std::vector<std::string> sites;
    long long last = 0;                            // when it last ran (or was made)
    bool force = false;                            // "Run now"
};
std::mutex g_m;
std::vector<Item> g_items;
bool g_loaded = false;
std::thread g_thread;
std::atomic<bool> g_quit{false};
struct Test { std::string owner, name, chat; webact::Plan plan; };
std::vector<Test> g_tests;
std::string g_running;                             // id of the one that runs now
unsigned long g_notices = 0;
std::string g_notice;

std::string file() { return sys::join(sys::dataDir(), "schedules.json"); }
void load() {                                      // g_m is held
    if (g_loaded) return;
    g_loaded = true;
    std::string data;
    if (!sys::readFile(file(), data)) return;
    bool ok = false;
    const Json j = Json::parse(data, &ok);
    if (!ok) { sys::log("schedules.json cannot be read"); return; }
    for (auto& s : j.get("schedules").a) {
        Item i;
        i.id = s.str("id"); i.owner = s.str("owner"); i.name = s.str("name"); i.when = s.str("when"); i.hash = s.str("hash");
        i.chat = s.str("chat"); i.result = s.str("result"); i.text = s.str("text"); i.last = (long long)s.num("last", 0);
        for (auto& h : s.get("sites").a) i.sites.push_back(h.asStr());
        if (!i.id.empty()) g_items.push_back(i);
    }
}
void save() {                                      // g_m is held
    Json a = Json::array();
    for (auto& i : g_items) {
        Json s = Json::object(), sites = Json::array();
        for (auto& h : i.sites) sites.push(h);
        s["id"] = i.id; s["owner"] = i.owner; s["name"] = i.name; s["when"] = i.when; s["hash"] = i.hash; s["chat"] = i.chat;
        s["result"] = i.result; s["text"] = i.text; s["last"] = i.last; s["sites"] = sites;
        a.push(s);
    }
    Json j = Json::object(); j["schedules"] = a;
    if (!sys::writeFile(file(), j.dump(1))) sys::log("cannot save schedules.json");
}

// minutes between runs, or the minute of the day of a daily one; false: not understood
bool parse(const std::string& when, bool& daily, int& minutes) {
    const std::string w = sys::lower(sys::trim(when));
    int a = 0, b = 0; char unit = 0, rest = 0;
    if (sscanf(w.c_str(), "daily %d:%d%c", &a, &b, &rest) == 2 && a >= 0 && a < 24 && b >= 0 && b < 60) { daily = true; minutes = a * 60 + b; return true; }
    if (sscanf(w.c_str(), "every %d%c%c", &a, &unit, &rest) == 2 && (unit == 'm' || unit == 'h') && a > 0 && a <= 10000) {
        daily = false; minutes = unit == 'h' ? a * 60 : a; return minutes >= 5;
    }
    return false;
}
bool due(const Item& i, long long now) {
    bool daily = false; int minutes = 0;
    if (!parse(i.when, daily, minutes)) return false;
    if (!daily) return now - i.last >= minutes * 60ll;
    const time_t t = (time_t)now;
    tm local = *localtime(&t);
    local.tm_hour = minutes / 60; local.tm_min = minutes % 60; local.tm_sec = 0;
    const long long at = (long long)mktime(&local);
    return now >= at && i.last < at;
}

std::vector<std::string> linesOf(const std::string& text) {
    std::vector<std::string> out;
    std::string line;
    for (size_t i = 0; i <= text.size(); i++) {
        if (i < text.size() && text[i] != '\n') { line += text[i]; continue; }
        line = sys::trim(line);
        if (!line.empty()) out.push_back(line);
        line.clear();
    }
    return out;
}
// the lines of a that b does not have, at most 15
std::string onlyIn(const std::string& a, const std::string& b) {
    std::map<std::string, int> have;
    for (auto& l : linesOf(b)) have[l]++;
    std::string o;
    int shown = 0, more = 0;
    for (auto& l : linesOf(a)) {
        if (have[l] > 0) { have[l]--; continue; }
        if (shown < 15) { o += "    " + l.substr(0, 200) + "\n"; shown++; } else more++;
    }
    if (more) o += "    ... and " + std::to_string(more) + " more lines\n";
    return o;
}

void runOne(Item item) {
    const webact::Outcome out = webact::unattended(item.owner, item.name, item.hash, item.sites, &g_quit, true);
    if (g_quit) return;
    std::string answer, result, report;
    if (!out.ok) {
        result = "failed";
        answer = "**The run could not finish.** " + out.why + "\n";
    } else if (item.text.empty()) {
        result = "first run";
        answer = "**First run.** This is what later runs are compared with.\n";
    } else {
        const std::string added = onlyIn(out.page, item.text), gone = onlyIn(item.text, out.page);
        if (added.empty() && gone.empty()) { result = "no change"; answer = "**No change** since the run before.\n"; }
        else {
            result = "changed";
            answer = "**Something changed.**\n";
            if (!added.empty()) answer += "\nNew on the page:\n\n" + added;
            if (!gone.empty()) answer += "\nNo longer there:\n\n" + gone;
        }
    }
    if (result == "failed" || result == "changed") report = webact::writeReport(item.owner, item.name, out);
    answer += "\nSteps: " + std::to_string(out.steps.size()) + ", " + std::to_string((int)out.seconds) + " s" +
              (out.url.empty() ? std::string() : ", last page " + out.url) + ".\n";
    std::string chat = item.chat;
    Chats::get().report(item.owner, chat, "Scheduled: " + item.name, "Scheduled run of \"" + item.name + "\" (" + item.when + ")", answer, report);

    std::lock_guard<std::mutex> g(g_m);
    for (auto& i : g_items)
        if (i.id == item.id) {
            i.chat = chat; i.result = result;
            if (out.ok) i.text = out.page.substr(0, 40000);
            save();
        }
    if (result == "failed" || result == "changed") {
        g_notices++;
        g_notice = item.name + (result == "failed" ? ": the run could not finish." : ": something changed.");
    }
}

void runTest(Test t) {
    const webact::Outcome out = webact::unattended(t.owner, t.name, t.plan.hash, t.plan.sites, &g_quit, true);
    if (g_quit) return;
    const std::string report = webact::writeReport(t.owner, t.name, out);
    int done = 0;
    for (auto& r : out.steps) done += r.state == 1;
    std::string answer = out.ok ? "**PASSED**" : "**FAILED**";
    answer += ": " + std::to_string(done) + " of " + std::to_string(out.steps.size()) + " steps, " + std::to_string((int)out.seconds) + " s.\n";
    if (!out.why.empty()) answer += "\n" + out.why + "\n";
    if (report.empty()) answer += "\nThe report file could not be written.\n";
    Chats::get().report(t.owner, t.chat, "Test: " + t.name, "Test report of \"" + t.name + "\"", answer, report);
    std::lock_guard<std::mutex> g(g_m);
    g_notices++;
    g_notice = t.name + (out.ok ? ": the test passed." : ": the test failed.");
}

void loop() {
    while (!g_quit) {
        for (int i = 0; i < 20 && !g_quit; i++) Sleep(100);
        if (g_quit || Settings::get().str("browser") == "off" || !browser::available() || browser::recording() || Chats::get().anyBusy()) continue;
        Test wanted;
        {
            std::lock_guard<std::mutex> g(g_m);
            if (!g_tests.empty()) { wanted = g_tests.front(); g_tests.erase(g_tests.begin()); }
        }
        if (!wanted.name.empty()) { runTest(wanted); continue; }
        if (!enabled()) continue;
        Item next;
        {
            std::lock_guard<std::mutex> g(g_m);
            load();
            const long long now = (long long)sys::epoch();
            for (auto& i : g_items)
                if (i.force || due(i, now)) {
                    i.force = false; i.last = now;
                    g_running = i.id;
                    next = i;
                    save();
                    break;
                }
        }
        if (next.id.empty()) continue;
        runOne(next);
        std::lock_guard<std::mutex> g(g_m);
        g_running.clear();
    }
}
}  // namespace

void start() {
    if (g_thread.joinable()) return;
    g_quit = false;
    g_thread = std::thread(loop);
}
void stop() {
    g_quit = true;
    if (g_thread.joinable()) g_thread.join();
}
bool enabled() { return Settings::get().str("browser_schedules") == "on"; }
bool validWhen(const std::string& when) { bool d; int m; return parse(when, d, m); }

Json list(const std::string& owner) {
    std::lock_guard<std::mutex> g(g_m);
    load();
    Json a = Json::array();
    for (auto& i : g_items) {
        if (i.owner != owner) continue;
        Json s = Json::object();
        s["id"] = i.id; s["name"] = i.name; s["when"] = i.when; s["chat"] = i.chat; s["result"] = i.result;
        s["last"] = i.result.empty() ? 0ll : i.last; s["running"] = g_running == i.id || i.force;
        a.push(s);
    }
    return a;
}

bool add(const std::string& owner, const std::string& name, const std::string& when, std::string& err) {
    if (!enabled()) { err = "scheduled scenarios are switched off (Settings > Allowed tools)"; return false; }
    if (!validWhen(when)) { err = "say when as \"daily 08:00\", \"every 30m\" or \"every 2h\" (5 minutes at least)"; return false; }
    const webact::Plan p = webact::plan(owner, name);
    if (!p.ok) { err = p.why; return false; }
    std::lock_guard<std::mutex> g(g_m);
    load();
    if (g_items.size() >= 50) { err = "there are 50 schedules already"; return false; }
    Item i;
    i.id = sys::randomHex(4); i.owner = owner; i.name = p.name; i.when = sys::lower(sys::trim(when)); i.hash = p.hash; i.sites = p.sites;
    i.last = (long long)sys::epoch();
    g_items.push_back(i);
    save();
    return true;
}

bool remove(const std::string& owner, const std::string& id) {
    std::lock_guard<std::mutex> g(g_m);
    load();
    for (size_t i = 0; i < g_items.size(); i++)
        if (g_items[i].owner == owner && g_items[i].id == id) { g_items.erase(g_items.begin() + i); save(); return true; }
    return false;
}

bool runNow(const std::string& owner, const std::string& id, std::string& err) {
    if (!enabled()) { err = "scheduled scenarios are switched off (Settings > Allowed tools)"; return false; }
    std::lock_guard<std::mutex> g(g_m);
    load();
    for (auto& i : g_items) if (i.owner == owner && i.id == id) { i.force = true; return true; }
    err = "there is no such schedule";
    return false;
}

bool test(const std::string& owner, const std::string& name, const std::string& chat, std::string& err) {
    Test t;
    t.plan = webact::plan(owner, name);
    if (!t.plan.ok) { err = t.plan.why; return false; }
    t.owner = owner; t.name = t.plan.name; t.chat = chat;
    std::lock_guard<std::mutex> g(g_m);
    if (g_tests.size() >= 10) { err = "ten tests are waiting already"; return false; }
    g_tests.push_back(t);
    return true;
}

void latest(unsigned long& count, std::string& text) {
    std::lock_guard<std::mutex> g(g_m);
    count = g_notices; text = g_notice;
}
}  // namespace schedule
