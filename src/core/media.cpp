#include "core/media.h"
#include "core/gpumon.h"
#include "core/images.h"
#include "core/settings.h"
#include "util/sys.h"
#include <algorithm>
#include <cmath>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

namespace media {
namespace {

std::mutex g_mutex;
Features g_features;
std::string g_key;
std::thread g_probe;

std::string setting(const char* k) { return Settings::get().str(k); }
bool isFile(const std::string& p) { return !p.empty() && sys::exists(p) && !sys::isDir(p); }
std::string folderOf(const std::string& p) { return p.substr(0, p.find_last_of("\\/")); }
// d3c.exe may be given directly, or the window program or folder next to it
std::string d3c() {
    std::string p = setting("curtain_path");
    if (p.empty()) return "";
    if (sys::isDir(p)) p = sys::join(p, "d3c.exe");
    else if (sys::lower(sys::fileName(p)) != "d3c.exe") p = sys::join(folderOf(p), "d3c.exe");
    return isFile(p) ? p : "";
}
std::string shapeModel() { const std::string e = d3c(); return e.empty() ? "" : sys::join(folderOf(e), "models\\hunyuan3d\\hunyuan3d-dit-v2_fp16.safetensors"); }

// what Bakery says it has: "<id> <tab> <size> installed|missing"
void probe(const std::string& exe) {
    std::string out; unsigned long code = 1;
    const bool ran = sys::runCapture(exe, "models list", folderOf(exe), out, code, 120000);
    auto has = [&](const char* id) {
        const size_t k = out.find(id);
        if (k == std::string::npos) return false;
        const std::string line = out.substr(k, out.find('\n', k) - k);
        return line.find("installed") != std::string::npos;
    };
    std::lock_guard<std::mutex> g(g_mutex);
    Features& f = g_features;
    f.checking = false;
    f.picture = has("image-krea2") && has("image-qwen3vl") && has("image-qwen-vae");
    f.audio = has("audio-sa3-medium") && has("audio-t5gemma");
    f.speech = has("tts-qwen3-custom");
    f.video = has("video-ltx-checkpoint") && has("video-gemma") && has("video-upscaler") && has("video-lora");
    if (!ran || code != 0) f.bakeryNote = "Bakery did not answer: is this the right program?";
    else {
        auto word = [](bool b) { return b ? "ready" : "models missing"; };
        f.bakeryNote = std::string("pictures: ") + word(f.picture) + ", music and sounds: " + word(f.audio) + ", speech: " + word(f.speech) + ", video: " + word(f.video) +
                       ". Missing models are chosen or downloaded in Bakery itself.";
    }
}

std::string quote(const std::string& s) { return images::quoteArg(s); }
std::string oneLine(std::string s) { for (auto& c : s) if ((unsigned char)c < 32) c = ' '; return sys::trim(s); }

ToolResult failed(const std::string& title, const std::string& why) { ToolResult r; r.ok = false; r.title = title; r.text = "Error: " + why; r.shown = why; return r; }

// a new file name in the owner's artifacts folder; rel is what the chat stores
std::string newArtifact(const AgentContext& c, const std::string& stem, const std::string& ext, std::string& rel) {
    const std::string owner = c.owner[0] == '~' ? "anonymous\\" + c.owner.substr(1) : c.owner;
    const std::string dir = sys::join(sys::join(sys::outputDir(), owner), "artifacts");
    sys::makeDirs(dir);
    const std::string name = stem + "-" + sys::timestamp() + "-" + sys::randomHex(2) + "." + ext;
    rel = "artifacts/" + name;
    return sys::join(dir, name);
}

ToolResult done(AgentContext& c, const std::string& title, const std::string& rel, const std::string& details, const images::ToolRun& r) {
    c.artifact(rel);
    ToolResult x;
    x.title = title;
    x.text = "The file was made and the user has it now (you cannot see or hear it). Say in one short sentence that it is ready.";
    x.shown = details + "\n" + std::to_string((int)r.seconds) + " seconds" + (c.trusted ? "\nLog: " + r.logFile : "");
    return x;
}
std::string publicError(const AgentContext& c, const images::ToolRun& r) { return c.trusted ? r.error : std::string("the file could not be made"); }

bool newest(const AgentContext& c, std::initializer_list<const char*> extensions, const std::string& wanted, std::string& path) {
    for (size_t i = c.files.size(); i-- > 0;) {
        const std::string name = sys::lower(sys::fileName(c.files[i]));
        if (!wanted.empty() && name.find(sys::lower(sys::fileName(wanted))) == std::string::npos) continue;
        for (const char* e : extensions) {
            const std::string suffix = std::string(".") + e;
            if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0 && sys::exists(c.files[i])) { path = c.files[i]; return true; }
        }
    }
    return false;
}

// ------------------------------------------------------------ Bakery
ToolResult audio(AgentContext& c, const Json& a) {
    const std::string prompt = oneLine(a.str("prompt")), kind = a.str("kind", "music");
    if (prompt.empty()) return failed("Sound", "describe the sound");
    // Bakery's rules: songs 90-320 s, one-shots 4-30 s, sound effects 1-10 s unless the user names a length
    std::string mode = "Music"; int low = 90, high = 320;
    if (kind == "sfx") { mode = "SFX"; low = 1; high = 10; }
    else if (kind == "instrument") { mode = "Instrument"; low = 8; high = 30; }
    else if (kind == "one_shot") { mode = "One-shot"; low = 4; high = 30; }
    static std::mt19937 rng{std::random_device{}()};
    const bool given = askedForLength(c.userText) && a.num("seconds", 0) > 0;
    const double asked = given ? a.num("seconds", 0) : std::uniform_int_distribution<int>(low, high)(rng);
    const int seconds = (int)std::max(1.0, std::min(380.0, std::round(asked)));
    std::string rel;
    const std::string file = newArtifact(c, kind == "sfx" ? "sound" : kind == "music" ? "music" : "audio", "mp3", rel);
    const bool enhance = setting("image_enhance") != "off";
    const std::string base = "audio --prompt " + quote(prompt) + " --mode " + quote(mode) + " --length " + std::to_string(seconds) + " --format mp3 --out " + quote(file);
    images::ToolRun r = images::runTool(setting("bakery_path"), base + " --enhance " + (enhance ? "true" : "false"), "audio", "Bakery", file, *c.cancel, c.progress);
    // without a language model in Bakery the prompt cannot be expanded there: make it from the plain words
    if (!r.ok && enhance && !*c.cancel) r = images::runTool(setting("bakery_path"), base + " --enhance false", "audio", "Bakery", file, *c.cancel, c.progress);
    if (!r.ok) return failed(mode, publicError(c, r));
    std::string note = "Prompt: " + prompt + "\n" + mode + ", " + std::to_string(seconds) + " s of sound";
    if (given && (int)std::round(asked) != seconds) note += " (the longest possible is 380 s)";
    return done(c, mode + " made with Bakery", rel, note, r);
}

ToolResult speak(AgentContext& c, const Json& a) {
    const std::string text = sys::trim(a.str("text"));
    if (text.empty() || text.size() > 4000) return failed("Speech", "give the text to speak, at most 4000 characters");
    std::string speaker = a.str("speaker");
    if (speaker.empty() || speaker.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_") != std::string::npos) speaker = setting("speaker");
    std::string rel;
    const std::string file = newArtifact(c, "speech", "wav", rel);
    std::string args = "tts --text " + quote(oneLine(text)) + " --speaker " + quote(speaker) + " --format wav --out " + quote(file);
    if (!a.str("style").empty()) args += " --instruct " + quote(oneLine(a.str("style")));
    const images::ToolRun r = images::runTool(setting("bakery_path"), args, "speech", "Bakery", file, *c.cancel, c.progress);
    if (!r.ok) return failed("Speech", publicError(c, r));
    return done(c, "Speech made with Bakery", rel, "Voice: " + speaker + "\nText: " + text, r);
}

ToolResult video(AgentContext& c, const Json& a) {
    std::string prompt = oneLine(a.str("prompt"));
    if (prompt.empty()) return failed("Video", "describe the video");
    if (gpumon::mainAdapterMemory() < 11ull * 1000 * 1000 * 1000)
        return failed("Video", "Bakery's video model needs a graphics card with 12 GB of its own memory; this PC does not have one");
    auto sentence = [&](const char* lead, const std::string& value) {
        const std::string t = oneLine(value);
        if (!t.empty()) prompt += std::string(prompt.back() == '.' ? " " : ". ") + lead + t + (t.back() == '.' ? "" : ".");
    };
    sentence("Camera: ", a.str("camera")); sentence("Tone and lighting: ", a.str("tone")); sentence("Sound: ", a.str("sound"));
    if (!a.str("speech").empty()) sentence("", "A person in the video says: \"" + a.str("speech") + "\"");
    // Bakery's rules: a quick 320x192, 5 s clip; the user's own numbers count only when they really named them
    int w = 320, h = 192; double seconds = 5;
    if (askedForSize(c.userText) && a.num("width", 0) >= 64 && a.num("height", 0) >= 64) { w = a.integer("width", 320); h = a.integer("height", 192); }
    if (askedForLength(c.userText) && a.num("seconds", 0) > 0) seconds = a.num("seconds", 5);
    w = std::max(128, std::min(1920, (w + 32) / 64 * 64)); h = std::max(128, std::min(1920, (h + 32) / 64 * 64));
    const int secs = std::max(1, std::min(60, (int)std::round(seconds)));
    std::string rel;
    const std::string file = newArtifact(c, "video", "mp4", rel);
    std::string args = "video --prompt " + quote(prompt) + " --width " + std::to_string(w) + " --height " + std::to_string(h) + " --seconds " + std::to_string(secs) +
                       " --audio " + (a.boolean("sound_off", false) ? "false" : "true") + " --out " + quote(file);
    if (a.boolean("use_last_picture", false)) {
        std::string picture;
        if (!newest(c, {"png", "jpg", "jpeg", "bmp", "webp"}, "", picture)) return failed("Video", "there is no picture in this chat to start from");
        args += " --init_image " + quote(picture);
    }
    const bool enhance = setting("image_enhance") != "off";
    images::ToolRun r = images::runTool(setting("bakery_path"), args + " --enhance " + (enhance ? "true" : "false"), "video", "Bakery", file, *c.cancel, c.progress);
    if (!r.ok && enhance && !*c.cancel && r.error.find("GGUF") != std::string::npos)
        r = images::runTool(setting("bakery_path"), args + " --enhance false", "video", "Bakery", file, *c.cancel, c.progress);
    if (!r.ok) return failed("Video", publicError(c, r));
    return done(c, "Video made with Bakery", rel, "Prompt: " + prompt + "\n" + std::to_string(w) + " x " + std::to_string(h) + ", " + std::to_string(secs) + " s of video", r);
}

// ------------------------------------------------------------ 3D Curtain
const std::initializer_list<const char*> kMeshes = {"glb", "gltf", "stl", "obj", "ply", "off", "3mf", "step", "stp"};
std::string meshFormat(const std::string& f, const std::string& def) {
    for (const char* k : kMeshes) if (sys::lower(f) == k && sys::lower(f) != "gltf" && sys::lower(f) != "stp") return k;
    return def;
}

ToolResult mesh(AgentContext& c, const Json& a) {
    std::string picture;
    if (!newest(c, {"png", "jpg", "jpeg", "bmp", "webp"}, a.str("picture"), picture))
        return failed("3D model", "there is no picture in this chat: make one or ask the user to attach one");
    const std::string exe = d3c();
    const bool card = sys::exists(sys::join(folderOf(exe), "cudart64_13.dll")) && sys::exists(sys::join(folderOf(exe), "ggml-cuda.dll")) &&
                      gpumon::adapters().find("NVIDIA") != std::string::npos;
    if (!card) {
        Ask q;
        q.title = "Make the 3D model on the processor?";
        q.detail = "Without an NVIDIA card (and the Curtain's CUDA libraries) this takes about half an hour.";
        q.buttons = {{"allow", "Make it"}, {"deny", "Cancel"}};
        q.open = true;
        if (c.ask(q).choice != "allow") return failed("3D model", "the user did not want to wait");
    }
    const std::string format = meshFormat(a.str("format"), "glb");
    const int resolution = std::max(64, std::min(512, a.integer("resolution", 256)));
    std::string rel;
    const std::string file = newArtifact(c, "model3d", format, rel);
    const bool direct = format == "glb" || format == "obj";
    const std::string made = direct ? file : file + ".glb";
    images::ToolRun r = images::runTool(exe, "image2mesh " + quote(picture) + " --out " + quote(made) + " --resolution " + std::to_string(resolution) + " --json",
                                        "mesh", "3D Curtain", made, *c.cancel, c.progress);
    if (r.ok && !direct) {
        const double shaping = r.seconds;
        r = images::runTool(exe, "convert " + quote(made) + " " + quote(file) + " --json", "convert", "3D Curtain", file, *c.cancel, c.progress);
        r.seconds += shaping;
        sys::removeFile(made);
    }
    if (!r.ok) return failed("3D model", publicError(c, r));
    return done(c, "3D model made with the 3D Curtain", rel, "From: " + sys::fileName(picture) + "\nShape only, no colours. Format " + format + ", resolution " + std::to_string(resolution), r);
}

ToolResult model3d(AgentContext& c, const Json& a) {
    const std::string action = a.str("action");
    std::string input;
    if (!newest(c, kMeshes, a.str("file"), input)) return failed("3D file", "there is no 3D file in this chat: make one or ask the user to attach one");
    const std::string exe = d3c();
    const std::string ext = sys::lower(input.substr(input.find_last_of('.') + 1));
    if (action == "info") {
        std::string out; unsigned long code = 1;
        if (!sys::runCapture(exe, "info " + quote(input) + " --json", folderOf(exe), out, code, 300000) || code != 0) return failed("3D information", "the file cannot be read");
        ToolResult x;
        x.title = "3D information: " + sys::fileName(input);
        bool ok = false;
        Json info = Json::parse(sys::trim(out), &ok);
        info.erase("file");                          // no folders of this PC in a chat
        x.shown = ok ? info.dump(1) : std::string("no information");
        x.text = x.shown;
        return x;
    }
    std::string rel, args, title, file;
    if (action == "convert") {
        const std::string format = meshFormat(a.str("format"), "");
        if (format.empty()) return failed("Convert", "formats: stl, obj, ply, glb, 3mf, off, step");
        file = newArtifact(c, "converted", format, rel);
        args = "convert " + quote(input) + " " + quote(file);
        title = "Converted to " + format;
    } else if (action == "reduce") {
        const int quality = std::max(1, std::min(99, a.integer("quality_percent", 50)));
        file = newArtifact(c, "reduced", ext == "obj" ? "obj" : "glb", rel);
        args = "reduce " + quote(input) + " --quality " + std::to_string(quality) + " --out " + quote(file);
        title = "Reduced to " + std::to_string(quality) + " % of the detail";
    } else if (action == "wrap") {
        const std::string mode = a.str("mode") == "hull" ? "hull" : "smooth";
        const int distance = std::max(0, std::min(300, a.integer("distance_percent", 5)));
        file = newArtifact(c, "wrap", ext == "obj" ? "obj" : "glb", rel);
        args = "curtain " + quote(input) + " --mode " + mode + " --distance " + std::to_string(distance) + " --out " + quote(file);
        title = "Wrap made (" + mode + ", " + std::to_string(distance) + " %)";
    } else return failed("3D file", "actions: info, convert, reduce, wrap");
    const images::ToolRun r = images::runTool(exe, args + " --json", "model3d", "3D Curtain", file, *c.cancel, c.progress, false);
    if (!r.ok) return failed(title, publicError(c, r));
    return done(c, title, rel, "From: " + sys::fileName(input), r);
}

Json tool(const char* name, const char* description, std::initializer_list<std::pair<const char*, const char*>> params, int required) {
    Json props = Json::object(), req = Json::array();
    int i = 0;
    for (auto& p : params) {
        Json o = Json::object();
        std::string d = p.second, type = "string";
        if (d.rfind("int:", 0) == 0) { type = "integer"; d = d.substr(4); }
        if (d.rfind("bool:", 0) == 0) { type = "boolean"; d = d.substr(5); }
        o["type"] = type; o["description"] = d; props[p.first] = o;
        if (i++ < required) req.push(p.first);
    }
    Json par = Json::object(); par["type"] = "object"; par["properties"] = props; par["required"] = req;
    Json fn = Json::object(); fn["name"] = name; fn["description"] = description; fn["parameters"] = par;
    Json t = Json::object(); t["type"] = "function"; t["function"] = fn;
    return t;
}
}  // namespace

bool askedForLength(const std::string& text) {
    const std::string l = sys::lower(text);
    for (const char* w : {"second", "minute", "секунд", "хвилин", "минут", "longer", "shorter", "long"}) if (l.find(w) != std::string::npos) return true;
    for (size_t i = 0; i < l.size(); i++) {                      // "30s", "2 min", "45 sec"
        if (!isdigit((unsigned char)l[i])) continue;
        size_t j = i; while (j < l.size() && (isdigit((unsigned char)l[j]) || l[j] == '.' || l[j] == ',')) j++;
        while (j < l.size() && (l[j] == ' ' || l[j] == '-')) j++;
        const std::string rest = l.substr(j) + " ";
        for (const char* u : {"sec", "min", "s ", "s,", "s.", "m ", "m,", "m.", "сек", "хв", "с ", "с,", "с."}) if (rest.compare(0, strlen(u), u) == 0) return true;
        i = j;
    }
    return false;
}
bool askedForSize(const std::string& text) {
    const std::string l = sys::lower(text);
    for (size_t i = 0; i < l.size(); i++) {
        if (!isdigit((unsigned char)l[i]) || (i > 0 && isdigit((unsigned char)l[i - 1]))) continue;
        size_t j = i; while (j < l.size() && isdigit((unsigned char)l[j])) j++;
        const size_t digits = j - i;
        if (digits >= 3 && j < l.size() && l[j] == 'p' && (j + 1 >= l.size() || !isalpha((unsigned char)l[j + 1]))) return true;      // 720p
        while (j < l.size() && l[j] == ' ') j++;
        const bool times = j < l.size() && (unsigned char)l[j] == 0xC3;                                                              // the multiplication sign
        if (digits >= 3 && j < l.size() && (l[j] == 'x' || times)) {
            size_t k = j + (times ? 2 : 1); while (k < l.size() && l[k] == ' ') k++;
            if (k < l.size() && isdigit((unsigned char)l[k])) return true;
        }
    }
    return false;
}

Features features() {
    const std::string bakery = setting("bakery_path"), curtain = d3c(), shape = shapeModel();
    std::lock_guard<std::mutex> g(g_mutex);
    const std::string key = bakery + "|" + std::to_string(isFile(bakery) ? sys::fileSize(bakery) : 0) + "|" +
                            (isFile(bakery) ? std::to_string(sys::fileSize(sys::join(folderOf(bakery), "settings.json"))) : std::string());
    if (key != g_key && !g_features.checking) {
        g_key = key;
        g_features.picture = g_features.audio = g_features.speech = g_features.video = false;
        g_features.bakeryNote = bakery.empty() ? "Bakery is not set up." : "There is no such program.";
        if (isFile(bakery)) {
            g_features.checking = true; g_features.bakeryNote = "Asking Bakery which models it has...";
            if (g_probe.joinable()) g_probe.join();
            g_probe = std::thread([bakery] { probe(bakery); });
        }
    }
    g_features.model3d = !curtain.empty();
    g_features.mesh = !curtain.empty() && sys::exists(shape);
    g_features.curtainNote = setting("curtain_path").empty() ? "The 3D Curtain is not set up." : curtain.empty() ? "d3c.exe was not found there."
                             : g_features.mesh ? "3D from pictures and work on 3D files: ready."
                             : "Work on 3D files: ready. 3D from pictures needs the shape model: download it in the Curtain's window.";
    return g_features;
}
void refresh() { std::lock_guard<std::mutex> g(g_mutex); g_key = "?"; }
void shutdown() { std::thread t; { std::lock_guard<std::mutex> g(g_mutex); t = std::move(g_probe); } if (t.joinable()) t.join(); }

bool owns(const std::string& n) { return n == "generate_audio" || n == "speak" || n == "generate_video" || n == "make_3d_model" || n == "work_on_3d_file"; }

void addTools(Json& t, bool trusted, bool anonymous) {
    (void)trusted;
    if (anonymous) return;
    const Features f = features();
    if (f.audio) t.push(tool("generate_audio", "Make music, a sound effect, an instrument phrase or a single hit as an audio file.",
        {{"prompt", "English description of the sound"}, {"kind", "music, sfx, instrument or one_shot"}, {"seconds", "int:Only when the user names a length, up to 380"}}, 2));
    if (f.speech) t.push(tool("speak", "Save a text as a spoken audio file, only when the user asks for a file. Nothing is played: the app itself "
        "reads your answers aloud, so to talk, to be heard or to check the sound just answer in text.",
        {{"text", "Exactly the words to speak"}, {"speaker", "Voice name, only when the user names one"}, {"style", "How to say it, optional"}}, 1));
    if (f.video) t.push(tool("generate_video", "Make a short video with sound, from words or starting from the newest picture of the chat. It takes minutes.",
        {{"prompt", "English: what happens, who, where"}, {"camera", "Shot and camera movement"}, {"tone", "Light, colours, mood"}, {"speech", "Exact words somebody says in the video"},
         {"sound", "Music or noises"}, {"sound_off", "bool:true only for a silent video"}, {"seconds", "int:Only when the user names a length"},
         {"width", "int:Only when the user names a size"}, {"height", "int:Only when the user names a size"}, {"use_last_picture", "bool:Start from the newest picture of the chat"}}, 1));
    if (f.mesh) t.push(tool("make_3d_model", "Make a 3D model (shape only) from a picture of the chat.",
        {{"picture", "File name of the picture, empty = the newest"}, {"format", "glb, stl, obj, ply, 3mf, off or step; default glb"}, {"resolution", "int:Detail 64 to 512, default 256"}}, 0));
    if (f.model3d) t.push(tool("work_on_3d_file", "Work on a 3D file of the chat: information, conversion, fewer details, or a wrap surface around it.",
        {{"action", "info, convert, reduce or wrap"}, {"file", "File name, empty = the newest 3D file"}, {"format", "For convert: stl, obj, ply, glb, 3mf, off, step"},
         {"quality_percent", "int:For reduce: share of the vertices to keep"}, {"mode", "For wrap: smooth or hull"}, {"distance_percent", "int:For wrap: distance from the object"}}, 1));
}

ToolResult run(AgentContext& c, const std::string& name, const Json& a) {
    if (c.owner.empty() || c.owner[0] == '~') return failed(name, "anonymous visitors cannot use this: log in");
    const Features f = features();
    if (name == "generate_audio") return f.audio ? audio(c, a) : failed("Sound", "Bakery's audio models are not set up");
    if (name == "speak") return f.speech ? speak(c, a) : failed("Speech", "Bakery's speech model is not set up");
    if (name == "generate_video") return f.video ? video(c, a) : failed("Video", "Bakery's video models are not set up");
    if (name == "make_3d_model") return f.mesh ? mesh(c, a) : failed("3D model", "the 3D Curtain or its shape model is not set up");
    if (name == "work_on_3d_file") return f.model3d ? model3d(c, a) : failed("3D file", "the 3D Curtain is not set up");
    return failed(name, "there is no tool with this name");
}

}  // namespace media
