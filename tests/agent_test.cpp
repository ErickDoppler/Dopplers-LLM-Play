// Checks the agent's tools and their permission rules without a model.
//   agent_test <empty work folder> [url of any small page on this PC] [--online]
// Build: cmake --build build --target agent_test
#include "core/agent.h"
#include "core/images.h"
#include "core/webget.h"
#include "util/sys.h"
#include <winsock2.h>
#include <cstdio>
#include <thread>

static int fails = 0, passes = 0;
static void check(bool ok, const std::string& what) {
    if (ok) passes++; else fails++;
    printf("%s  %s\n", ok ? "pass" : "FAIL", what.c_str());
}
static std::string jstr(const std::string& s) { std::string o; Json::esc(o, s); return o; }
static std::string file(const std::string& p) { std::string d; sys::readFile(p, d); return d; }

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) { puts("agent_test <work folder> [local url] [--online]"); return 2; }
    const std::string work = sys::narrow(argv[1]);
    std::string url; bool online = false;
    for (int i = 2; i < argc; i++) { const std::string a = sys::narrow(argv[i]); if (a == "--online") online = true; else url = a; }
    const std::string proj = sys::join(work, "proj"), out = sys::join(work, "outside"), store = sys::join(work, "store");
    sys::makeDirs(proj); sys::makeDirs(out);
    sys::writeFile(sys::join(out, "secret.txt"), "outside secret");
    sys::removeFile(sys::join(sys::dataDir(), "tools.csv"));

    std::atomic<bool> cancel{false};
    bool allowEdits = false;
    std::vector<Ask> asked;
    std::vector<Answer> replies;                  // used in order; when empty everything is denied
    std::string artifact;
    AgentContext c;
    c.owner = "default"; c.trusted = true; c.project = proj; c.allowEdits = &allowEdits; c.cancel = &cancel;
    c.ask = [&](const Ask& a) { asked.push_back(a); if (replies.empty()) return Answer(); Answer r = replies.front(); replies.erase(replies.begin()); return r; };
    c.progress = [](const std::string&) {};
    c.artifact = [&](const std::string& r) { artifact = r; };
    auto run = [&](const std::string& n, const std::string& args) { asked.clear(); return agent::run(c, n, args); };
    auto yes = [&](const std::string& choice = "allow", const std::string& value = "") { replies = {{choice, value}}; };

    // project folder rules
    std::string full;
    check(!agent::checkProject("C:\\", full).empty(), "a drive root is refused as project");
    check(!agent::checkProject("C:\\Windows\\System32", full).empty(), "the Windows folder is refused");
    check(!agent::checkProject("C:\\Users", full).empty(), "a folder holding the user profile is refused");
    check(!agent::checkProject(sys::exeDir(), full).empty(), "the app folder is refused");
    check(agent::checkProject(proj, full).empty(), "an ordinary folder is accepted");

    // web users
    c.trusted = false;
    for (const char* t : {"read_file", "write_file", "run_command", "web_search", "download_file", "request_tool"})
        check(!run(t, "{\"path\":\"a\",\"content\":\"x\",\"command\":\"echo x\",\"query\":\"x\",\"url\":\"http://x\",\"name\":\"x\"}").ok && asked.empty(), std::string("untrusted: no ") + t);
    check(agent::toolList(false).a.size() == 1, "untrusted tool list holds save_artifact only");
    c.trusted = true;

    // writing and permissions
    ToolResult r = run("write_file", "{\"path\":\"a.txt\",\"content\":\"one\\ntwo\\n\"}");
    check(!r.ok && asked.size() == 1 && !sys::exists(sys::join(proj, "a.txt")), "write is asked; denied leaves no file");
    yes(); r = run("write_file", "{\"path\":\"sub/a.txt\",\"content\":\"one\\ntwo\\n\"}");
    check(r.ok && file(sys::join(proj, "sub\\a.txt")) == "one\r\ntwo\r\n", "allowed write creates folders, new files get CRLF");
    yes(); r = run("edit_file", "{\"path\":\"sub/a.txt\",\"old_text\":\"one\\ntwo\",\"new_text\":\"1\\n2\"}");
    check(r.ok && file(sys::join(proj, "sub\\a.txt")) == "1\r\n2\r\n", "edit keeps CRLF");
    r = run("edit_file", "{\"path\":\"sub/a.txt\",\"old_text\":\"zzz\",\"new_text\":\"y\"}");
    check(!r.ok && asked.empty(), "edit of missing text fails without asking");
    sys::writeFile(sys::join(proj, "lf.txt"), "\xEF\xBB\xBFx x\n");
    check(!run("edit_file", "{\"path\":\"lf.txt\",\"old_text\":\"x\",\"new_text\":\"y\"}").ok, "ambiguous edit is refused");
    yes("always"); r = run("edit_file", "{\"path\":\"lf.txt\",\"old_text\":\"x x\",\"new_text\":\"y y\"}");
    check(r.ok && allowEdits && file(sys::join(proj, "lf.txt")) == "\xEF\xBB\xBFy y\n", "allow-all is remembered; BOM and LF kept");
    r = run("write_file", "{\"path\":\"b.txt\",\"content\":\"b\"}");
    check(r.ok && asked.empty(), "after allow-all edits are not asked");
    r = run("delete_file", "{\"path\":\"b.txt\"}");
    check(!r.ok && asked.size() == 1 && sys::exists(sys::join(proj, "b.txt")), "delete is asked even after allow-all");
    yes(); r = run("delete_file", "{\"path\":\"b.txt\"}");
    check(r.ok && !sys::exists(sys::join(proj, "b.txt")), "allowed delete removes the file");
    check(!run("delete_file", "{\"path\":\".\"}").ok, "the project folder itself cannot be deleted");

    // reading
    r = run("read_file", "{\"path\":\"sub/a.txt\"}");
    check(r.ok && r.text.rfind("1\n2\n", 0) == 0 && asked.empty(), "reading inside the project is free");
    r = run("search_files", "{\"text\":\"Y Y\"}");
    check(r.ok && r.text.find("lf.txt:1:") != std::string::npos, "search finds text, any case");
    check(run("list_files", "{}").text.find("sub/a.txt") != std::string::npos, "list shows files");

    // escapes
    const std::string outJson = jstr(sys::join(out, "secret.txt"));
    for (const std::string& p : {std::string("\"../outside/secret.txt\""), std::string("\"sub/../../outside/secret.txt\""), outJson,
                                 std::string("\"\\\\\\\\localhost\\\\c$\\\\x\""), std::string("\"a.txt:stream\""), jstr(proj + "2\\x.txt")}) {
        r = run("read_file", "{\"path\":" + p + "}");
        check(!r.ok && r.text.find("outside secret") == std::string::npos, "read refused: " + p);
        r = run("write_file", "{\"path\":" + p + ",\"content\":\"hacked\"}");
        check(!r.ok, "write refused: " + p);
    }
    std::string o; unsigned long code = 1;
    sys::runCapture("C:\\Windows\\System32\\cmd.exe", "/c mklink /J \"" + sys::join(proj, "link") + "\" \"" + out + "\"", "", o, code);
    check(code == 0, "test junction made");
    check(!run("read_file", "{\"path\":\"link/secret.txt\"}").ok, "a junction cannot be read through");
    check(!run("write_file", "{\"path\":\"link/new.txt\",\"content\":\"x\"}").ok && !sys::exists(sys::join(out, "new.txt")), "a junction cannot be written through");
    check(run("search_files", "{\"text\":\"outside secret\"}").text.find("secret.txt") == std::string::npos, "search does not follow the junction");
    RemoveDirectoryW(sys::widen(sys::join(proj, "link")).c_str());
    check(file(sys::join(out, "secret.txt")) == "outside secret", "outside file untouched");

    // commands
    r = run("run_command", "{\"command\":\"echo hi> made.txt\"}");
    check(!r.ok && asked.size() == 1 && !sys::exists(sys::join(proj, "made.txt")), "command is asked even after allow-all; denied does nothing");
    // a Russian word: comes back whole on PCs whose console code page has these letters
    const std::string word = "\xD0\xBF\xD1\x80\xD0\xBE\xD0\xB1\xD0\xB0";
    yes(); r = run("run_command", "{\"command\":\"cd && echo " + word + " && exit /b 3\"}");
    check(!r.ok && r.text.find("Exit code 3") != std::string::npos && r.text.find("proj") != std::string::npos &&
          ((GetOEMCP() != 866 && GetOEMCP() != 65001) || r.text.find(word) != std::string::npos),
          "command runs in the project, output and exit code returned");
    run("run_command", "{\"command\":\"curl http://example.com\"}");
    check(!asked.empty() && asked[0].warning.find("internet") != std::string::npos, "a command that goes online is marked");
    double t0 = sys::now(); yes();
    r = run("run_command", "{\"command\":\"ping -n 60 127.0.0.1 >nul\",\"timeout_seconds\":5}");
    check(!r.ok && sys::now() - t0 < 15 && r.text.find("stopped after") != std::string::npos, "time limit ends a command");
    t0 = sys::now(); yes();
    std::thread stopper([&] { Sleep(1500); cancel = true; });
    r = run("run_command", "{\"command\":\"ping -n 60 127.0.0.1 >nul\"}");
    stopper.join(); cancel = false;
    check(!r.ok && sys::now() - t0 < 10, "Stop ends a command");

    // tools
    const std::string deep = sys::join(work, "tools\\a\\b\\c");
    sys::writeFile(sys::join(deep, "mytool.bat"), "@echo off\r\necho from-mytool\r\n");
    sys::writeFile(sys::join(work, "tools\\1\\2\\3\\4\\5\\deeper.bat"), "@echo off\r\n");
    replies = {{"have", sys::join(work, "tools")}, {"deny", ""}};
    r = run("request_tool", "{\"name\":\"mytool\",\"purpose\":\"test\"}");
    check(!r.ok && asked.size() == 2 && !sys::exists(sys::join(sys::dataDir(), "tools.csv")), "found tool still needs permission; denied is not stored");
    replies = {{"have", sys::join(work, "tools")}, {"allow", ""}};
    r = run("request_tool", "{\"name\":\"mytool\",\"purpose\":\"test\"}");
    check(r.ok && file(sys::join(sys::dataDir(), "tools.csv")).find("mytool,") != std::string::npos, "tool found up to four folders deep and stored");
    replies = {{"have", sys::join(work, "tools")}};
    check(!run("request_tool", "{\"name\":\"deeper\",\"purpose\":\"test\"}").ok, "five folders deep is not searched");
    yes(); r = run("run_command", "{\"command\":\"mytool\"}");
    check(r.ok && r.text.find("from-mytool") != std::string::npos, "an allowed tool is on PATH");
    check(!run("request_tool", "{\"name\":\"../x\",\"purpose\":\"t\"}").ok && asked.empty(), "odd tool names are refused");
    r = run("request_tool", "{\"name\":\"nosuchtool\",\"purpose\":\"compile\"}");
    check(!r.ok && asked.size() == 1 && asked[0].title.find("Can I try to find it online?") != std::string::npos && asked[0].detail.find("Search request:") != std::string::npos,
          "a missing tool: asks, shows the search request, denial stops");

    // artifacts
    r = run("save_artifact", "{\"name\":\"../../evil name?.md\",\"content\":\"# hi\"}");
    check(r.ok && artifact.rfind("artifacts/", 0) == 0 && artifact.find("..") == std::string::npos && sys::exists(sys::join(sys::outputDir(), "default\\" + artifact)), "artifact name is made safe");
    const std::string first = artifact; run("save_artifact", "{\"name\":\"" + first.substr(10) + "\",\"content\":\"2\"}");
    check(artifact != first, "an artifact never overwrites another");

    // web: denied means nothing is sent
    check(!run("web_search", "{\"query\":\"x\"}").ok && asked.size() == 1 && asked[0].detail.find("Search request: x") != std::string::npos, "search asks and shows the request");
    check(!run("fetch_page", "{\"url\":\"https://example.com/\"}").ok && asked.size() == 1, "page asks");
    check(!run("download_file", "{\"url\":\"https://example.com/a.zip\"}").ok && asked.size() == 1, "download asks");
    check(!run("fetch_page", "{\"url\":\"file:///C:/x\"}").ok && asked.empty(), "only http and https");
    const std::string sample = "<div class=\"result\"><a rel=\"nofollow\" class=\"result__a\" href=\"//duckduckgo.com/l/?uddg=https%3A%2F%2Fexample.org%2Ftool&amp;rut=1\">Example <b>Tool</b></a>"
                               "<a class=\"result__snippet\" href=\"x\">A &amp; B</a></div>";
    const auto hits = webget::parseResults(sample);
    check(hits.size() == 1 && hits[0].url == "https://example.org/tool" && hits[0].title == "Example Tool" && hits[0].snippet == "A & B", "search results are read");
    check(webget::htmlToText("<html><head><title>t</title></head><script>x()</script><p>Hi &lt;there&gt;</p></html>").find("x()") == std::string::npos, "scripts are dropped from pages");

    if (!url.empty()) {
        yes(); r = run("fetch_page", "{\"url\":" + jstr(url) + "}");
        check(r.ok && r.text.find("Running tasks") != std::string::npos, "allowed page is read");
        yes("allow", store); r = run("download_file", "{\"url\":" + jstr(url + "page.zip.txt") + "}");
        check(!r.ok, "a 404 download fails");
        yes("allow", store); r = run("download_file", "{\"url\":" + jstr(url) + "}");
        check(r.ok && sys::exists(sys::join(store, "download.bin")) == false, "allowed download is stored in the chosen folder");
        std::vector<std::string> got; sys::listFiles(store, got, 0);
        check(got.size() == 1 && sys::fileSize(sys::join(store, got[0])) > 1000, "one downloaded file");
        yes("allow", "relative\\folder"); check(!run("download_file", "{\"url\":" + jstr(url) + "}").ok, "a relative download folder is refused");
    }
    if (online) {
        yes(); r = run("web_search", "{\"query\":\"ninja build system releases\"}");
        check(r.ok, "live web search returns results");
        printf("%.900s\n", r.text.c_str());
    }
    {   // what a picture request asks for in so many words
        images::Wishes w = images::wishes("large icon image with a 3D extruded gear, size 320 by 320, negative prompt: no door knobs, no weapons, no mag pouches");
        check(w.sizes == 1 && w.width == 320 && w.height == 320, "size as '320 by 320'");
        check(w.avoid == "door knobs, weapons, mag pouches", "negative prompt without the 'no'");
        check(w.rest == "large icon image with a 3D extruded gear", "the rest is the description: " + w.rest);
        w = images::wishes("pre prompt: flat vector, thick outline; a cat, 1920x1080px, negative: text and watermark.");
        check(w.pre == "flat vector, thick outline" && w.width == 1920 && w.height == 1080, "pre-prompt and 1920x1080px");
        check(w.avoid == "text and watermark" && w.rest == "a cat", "negative at the end: '" + w.avoid + "' / " + w.rest);
        w = images::wishes("negative prompt: blur, noise, size 64x64");
        check(w.avoid == "blur, noise" && w.width == 64, "a size ends the negative prompt: " + w.avoid);
        w = images::wishes("a 4x4 truck beside a 2 by 4 plank, a negative space design");
        check(!w.sizes && w.avoid.empty() && w.rest == "a 4x4 truck beside a 2 by 4 plank, a negative space design", "ordinary words stay");
        w = images::wishes("one picture 512x512 and another 800 x 600");
        check(w.sizes == 2, "two sizes are noticed");
        int gw = 0, gh = 0;
        images::generationSize(320, 320, gw, gh); check(gw == 1024 && gh == 1024, "a small icon is generated large");
        images::generationSize(1920, 1080, gw, gh); check(gw % 64 == 0 && gh % 64 == 0 && gw > gh && gw >= 1536, "a wide size keeps its shape");
    }
    printf("\n%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
