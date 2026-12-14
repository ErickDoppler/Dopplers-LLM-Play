// Voice Trainer: a tray window over trainer\runner.py, which does the training in its own process.
// The window only writes project.ini, starts the runner, creates the PAUSE file and shows status.ini,
// so closing it (or starting it again later) never touches the progress.
#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <map>
#include <string>
#include <vector>

namespace {

const wchar_t* kClass = L"DopplersVoiceTrainer";
const wchar_t* kRunnerMutex = L"Local\\DopplersVoiceTrainerRunner";
const wchar_t* kWindowMutex = L"Local\\DopplersVoiceTrainerWindow";
constexpr UINT kTray = WM_APP + 1, kShow = WM_APP + 2;

enum {
    idProject = 101, idProjectPick, idPractice, idRecordings, idRecordingsPick, idEmotional, idEmotionalPick,
    idBase, idEmotion, idHead, idGenerator, idSchedule, idFrom, idTo, idStart, idPause, idFolder, idExit, idBar, idSummary, idStages, idLog,
    idMenuOpen = 200
};

HWND g_window;
HFONT g_font, g_mono;
NOTIFYICONDATAW g_tray{};
HANDLE g_runner;                 // the runner started by this window, when it did start one
UINT g_taskbarCreated;
int g_dpi = 96;
std::wstring g_home, g_root, g_relaxed, g_language, g_lastState;
bool g_running, g_hiddenTold;

int px(int value) { return MulDiv(value, g_dpi, 96); }

std::wstring wide(const std::string& s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string narrow(const std::wstring& w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

bool exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::string readFile(const std::wstring& path, long long last = 0)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER size{};
    GetFileSizeEx(file, &size);
    if (last && size.QuadPart > last) {
        LARGE_INTEGER from{};
        from.QuadPart = size.QuadPart - last;
        SetFilePointerEx(file, from, nullptr, FILE_BEGIN);
        size.QuadPart = last;
    }
    std::string data((size_t)size.QuadPart, '\0');
    DWORD read = 0;
    ReadFile(file, data.data(), (DWORD)data.size(), &read, nullptr);
    CloseHandle(file);
    data.resize(read);
    return data;
}

bool writeFile(const std::wstring& path, const std::string& data)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = WriteFile(file, data.data(), (DWORD)data.size(), &written, nullptr) && written == data.size();
    CloseHandle(file);
    return ok;
}

std::map<std::string, std::string> readIni(const std::wstring& path)
{
    std::map<std::string, std::string> values;
    std::string text = readFile(path);
    if (text.rfind("\xEF\xBB\xBF", 0) == 0) text.erase(0, 3);
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t equals = line.find('=');
        if (equals != std::string::npos && line[0] != '#') values[line.substr(0, equals)] = line.substr(equals + 1);
        start = end + 1;
    }
    return values;
}

std::wstring text(int id)
{
    HWND control = GetDlgItem(g_window, id);
    std::wstring value(GetWindowTextLengthW(control) + 1, L'\0');
    value.resize(GetWindowTextW(control, value.data(), (int)value.size()));
    return value;
}

void setText(int id, const std::wstring& value)
{
    if (text(id) != value) SetDlgItemTextW(g_window, id, value.c_str());
}

void makeFolders(const std::wstring& path)
{
    for (size_t at = path.find(L'\\', 3); at != std::wstring::npos; at = path.find(L'\\', at + 1))
        CreateDirectoryW(path.substr(0, at).c_str(), nullptr);
    CreateDirectoryW(path.c_str(), nullptr);
}

std::wstring project()
{
    std::wstring p = text(idProject);
    while (!p.empty() && (p.back() == L'\\' || p.back() == L' ')) p.pop_back();
    return p;
}

bool runnerAlive()
{
    if (g_runner && WaitForSingleObject(g_runner, 0) == WAIT_TIMEOUT) return true;
    HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, kRunnerMutex);
    if (mutex) CloseHandle(mutex);
    return mutex != nullptr;
}

void loadProject()
{
    auto ini = readIni(project() + L"\\project.ini");
    auto get = [&](const char* key, const wchar_t* otherwise) {
        auto found = ini.find(key);
        return found == ini.end() ? std::wstring(otherwise) : wide(found->second);
    };
    setText(idRecordings, get("recordings", L""));
    setText(idEmotional, get("emotional", L""));
    setText(idBase, get("base_steps", L"104000"));
    setText(idEmotion, get("emotion_steps", L"104000"));
    setText(idHead, get("head_steps", L"20000"));
    setText(idGenerator, get("generator_steps", L"20000"));
    g_relaxed = get("relaxed_alignment", L"0");
    g_language = get("language", L"en");
    CheckDlgButton(g_window, idSchedule, get("schedule", L"0") == L"1" ? BST_CHECKED : BST_UNCHECKED);
    setText(idFrom, get("run_from", L"00:00"));
    setText(idTo, get("run_to", L"06:00"));
    g_lastState.clear();
}

// "6", "6:5" or "06:05" as HH:MM; empty when it is no time of day.
std::wstring clockTime(const std::wstring& typed)
{
    int hour = -1, minute = 0;
    wchar_t rest = 0;
    int read = swscanf(typed.c_str(), L"%d:%d%c", &hour, &minute, &rest);
    if (read < 1 || read > 2 || hour < 0 || hour > 24 || minute < 0 || minute > 59) return L"";
    wchar_t text[8];
    swprintf(text, 8, L"%02d:%02d", hour % 24, minute);
    return text;
}

bool saveProject()
{
    std::wstring folder = project();
    if (folder.size() < 4 || folder[1] != L':') return false;
    makeFolders(folder);
    std::string ini = "recordings=" + narrow(text(idRecordings)) + "\nemotional=" + narrow(text(idEmotional)) +
                      "\nbase_steps=" + narrow(text(idBase)) + "\nemotion_steps=" + narrow(text(idEmotion)) +
                      "\nhead_steps=" + narrow(text(idHead)) + "\ngenerator_steps=" + narrow(text(idGenerator)) +
                      "\nrelaxed_alignment=" + narrow(g_relaxed) + "\nlanguage=" + narrow(g_language) +
                      "\nschedule=" + (IsDlgButtonChecked(g_window, idSchedule) == BST_CHECKED ? "1" : "0") +
                      "\nrun_from=" + narrow(clockTime(text(idFrom))) + "\nrun_to=" + narrow(clockTime(text(idTo))) + "\n";
    writeFile(g_home + L"\\last.ini", "project=" + narrow(folder) + "\n");
    return writeFile(folder + L"\\project.ini", ini);
}

std::wstring python()
{
    auto tools = readIni(g_home + L"\\tools.ini");
    std::wstring path = tools.count("python") ? wide(tools["python"]) : L"dist\\trial-train\\venv\\Scripts\\python.exe";
    for (auto& c : path)
        if (c == L'/') c = L'\\';
    return path.size() > 1 && path[1] == L':' ? path : g_root + L"\\" + path;
}

void start()
{
    if (runnerAlive()) return;
    if (IsDlgButtonChecked(g_window, idSchedule) == BST_CHECKED &&
        (clockTime(text(idFrom)).empty() || clockTime(text(idTo)).empty())) {
        MessageBoxW(g_window, L"Write the run hours as times, for example 00:00 and 06:00.", L"Voice Trainer",
                    MB_ICONINFORMATION);
        return;
    }
    if (!saveProject()) {
        MessageBoxW(g_window, L"Choose a project folder (a full path) first.", L"Voice Trainer", MB_ICONINFORMATION);
        return;
    }
    std::wstring exe = python();
    if (!exists(exe)) {
        MessageBoxW(g_window, (L"The training environment is missing:\n" + exe).c_str(), L"Voice Trainer", MB_ICONERROR);
        return;
    }
    DeleteFileW((project() + L"\\PAUSE").c_str());
    DeleteFileW((project() + L"\\status.ini").c_str());
    // A Python set up for something else in these two would break this one.
    SetEnvironmentVariableW(L"PYTHONHOME", nullptr);
    SetEnvironmentVariableW(L"PYTHONPATH", nullptr);
    std::wstring command = L"\"" + exe + L"\" -X utf8 \"" + g_home + L"\\runner.py\" \"" + project() + L"\"";
    STARTUPINFOW info{sizeof info};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        g_home.c_str(), &info, &process)) {
        MessageBoxW(g_window, L"The training could not be started.", L"Voice Trainer", MB_ICONERROR);
        return;
    }
    CloseHandle(process.hThread);
    if (g_runner) CloseHandle(g_runner);
    g_runner = process.hProcess;
    writeFile(g_home + L"\\active.txt", narrow(project()));
    g_lastState.clear();
}

void pauseTraining() { writeFile(project() + L"\\PAUSE", "pause\n"); }

void balloon(const std::wstring& message, DWORD icon)
{
    NOTIFYICONDATAW note = g_tray;
    note.uFlags = NIF_INFO;
    note.dwInfoFlags = icon;
    lstrcpynW(note.szInfoTitle, L"Voice Trainer", 64);
    lstrcpynW(note.szInfo, message.c_str(), 256);
    Shell_NotifyIconW(NIM_MODIFY, &note);
}

std::wstring duration(int seconds)
{
    if (seconds < 90) return std::to_wstring(seconds) + L" s";
    if (seconds < 5400) return std::to_wstring((seconds + 30) / 60) + L" min";
    return std::to_wstring(seconds / 3600) + L" h " + std::to_wstring(seconds % 3600 / 60) + L" min";
}

void cell(HWND list, int row, int column, const std::wstring& value)
{
    wchar_t now[200] = L"";
    ListView_GetItemText(list, row, column, now, 200);
    if (value != now) ListView_SetItemText(list, row, column, const_cast<wchar_t*>(value.c_str()));
}

void refresh()
{
    bool alive = runnerAlive();
    auto status = readIni(project() + L"\\status.ini");
    std::wstring state = status.count("state") ? wide(status["state"]) : L"";
    std::wstring message = status.count("message") ? wide(status["message"]) : L"";
    if ((state == L"running" || state == L"waiting") && !alive) {
        state = L"stopped";
        message = L"Training stopped unexpectedly. Press Start to continue from the last save.";
    }
    int permille = status.count("percent") ? atoi(status["percent"].c_str()) : 0;
    SendDlgItemMessageW(g_window, idBar, PBM_SETPOS, permille, 0);
    std::wstring percent = std::to_wstring(permille / 10) + L"." + std::to_wstring(permille % 10) + L" %";

    std::wstring summary;
    if (alive && state != L"running") summary = L"Starting...";
    else if (state == L"running")
        summary = percent + L"   " + wide(status["stage"]) + L"   about " + duration(atoi(status["left"].c_str())) +
                  L" left" + (message.empty() ? L"" : L"   " + message);
    else if (state == L"waiting")
        summary = percent + L"   " + message + L"   about " + duration(atoi(status["left"].c_str())) + L" of work left";
    else if (!state.empty()) summary = percent + L"   " + message;
    else summary = L"Not started. Choose the folders and press Start.";
    setText(idSummary, summary);

    HWND list = GetDlgItem(g_window, idStages);
    int count = status.count("count") ? atoi(status["count"].c_str()) : 0;
    while (ListView_GetItemCount(list) > count) ListView_DeleteItem(list, count);
    for (int i = 0; i < count; ++i) {
        std::string line = status["stage" + std::to_string(i)];
        std::vector<std::string> part;
        for (size_t from = 0;; ) {
            size_t bar = line.find('|', from);
            part.push_back(line.substr(from, bar - from));
            if (bar == std::string::npos) break;
            from = bar + 1;
        }
        if (part.size() < 4) continue;
        if (i >= ListView_GetItemCount(list)) {
            LVITEMW item{LVIF_TEXT, i};
            item.pszText = const_cast<wchar_t*>(L"");
            ListView_InsertItem(list, &item);
        }
        std::wstring word = wide(part[3]);
        if (word == L"running" && !alive) word = L"stopped";
        cell(list, i, 0, wide(part[0]));
        cell(list, i, 1, wide(part[1]) + L" of " + wide(part[2]));
        cell(list, i, 2, word);
    }

    std::string log = readFile(project() + L"\\log.txt", 6000);
    std::wstring shown;
    for (wchar_t c : wide(log)) {
        if (c == L'\n') shown += L'\r';
        if (c != L'\r') shown += c;
    }
    HWND box = GetDlgItem(g_window, idLog);
    if (text(idLog) != shown) {
        SetWindowTextW(box, shown.c_str());
        SendMessageW(box, EM_LINESCROLL, 0, 100000);
    }

    g_running = alive;
    EnableWindow(GetDlgItem(g_window, idStart), !alive);
    EnableWindow(GetDlgItem(g_window, idPause), alive);
    for (int id : {idProject, idProjectPick, idPractice, idRecordings, idRecordingsPick, idEmotional, idEmotionalPick,
                   idBase, idEmotion, idHead, idGenerator})
        EnableWindow(GetDlgItem(g_window, id), !alive);
    setText(idStart, state.empty() ? L"Start" : L"Continue");

    std::wstring tip = L"Voice Trainer";
    if (state == L"running") tip += L" - " + percent + L", " + duration(atoi(status["left"].c_str())) + L" left";
    else if (!state.empty()) tip += L" - " + state + L" at " + percent;
    if (tip != g_tray.szTip) {
        lstrcpynW(g_tray.szTip, tip.c_str(), 128);
        g_tray.uFlags = NIF_TIP;
        Shell_NotifyIconW(NIM_MODIFY, &g_tray);
    }
    if (g_lastState == L"running" && state != L"running" && state != L"waiting")
        balloon(message.empty() ? state : message, state == L"error" || state == L"stopped" ? NIIF_ERROR : NIIF_INFO);
    g_lastState = state;
}

void addTray()
{
    g_tray.cbSize = sizeof g_tray;
    g_tray.hWnd = g_window;
    g_tray.uID = 1;
    g_tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_tray.uCallbackMessage = kTray;
    g_tray.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    lstrcpynW(g_tray.szTip, L"Voice Trainer", 128);
    Shell_NotifyIconW(NIM_ADD, &g_tray);
}

void show()
{
    ShowWindow(g_window, SW_SHOW);
    ShowWindow(g_window, SW_RESTORE);
    SetForegroundWindow(g_window);
}

void hide()
{
    ShowWindow(g_window, SW_HIDE);
    if (!g_hiddenTold) balloon(L"Still here in the tray. Right-click the icon to exit.", NIIF_INFO);
    g_hiddenTold = true;
}

void quit()
{
    if (runnerAlive()) {
        int answer = MessageBoxW(g_window,
                                 L"Training is running.\n\nYes: leave it running in the background and close this window.\n"
                                 L"No: save, stop the training and close.\nCancel: stay open.",
                                 L"Voice Trainer", MB_YESNOCANCEL | MB_ICONQUESTION);
        if (answer == IDCANCEL) return;
        if (answer == IDNO) {
            pauseTraining();
            SetCursor(LoadCursorW(nullptr, IDC_WAIT));
            for (int i = 0; i < 600 && runnerAlive(); ++i) Sleep(200);
            if (runnerAlive()) {
                MessageBoxW(g_window, L"It is still saving. It will stop by itself when done.", L"Voice Trainer", MB_OK);
            }
        }
    }
    DestroyWindow(g_window);
}

void trayMenu()
{
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, idMenuOpen, L"Open");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, g_running ? MF_GRAYED : MF_STRING, idStart, L"Start / continue");
    AppendMenuW(menu, g_running ? MF_STRING : MF_GRAYED, idPause, L"Pause (saves first)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, idExit, L"Exit");
    SetMenuDefaultItem(menu, idMenuOpen, FALSE);
    POINT at;
    GetCursorPos(&at);
    SetForegroundWindow(g_window);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, at.x, at.y, 0, g_window, nullptr);
    DestroyMenu(menu);
}

std::wstring pickFolder(const std::wstring& from)
{
    std::wstring chosen;
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog,
                                (void**)&dialog)))
        return chosen;
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    IShellItem* start = nullptr;
    if (!from.empty() && SUCCEEDED(SHCreateItemFromParsingName(from.c_str(), nullptr, IID_IShellItem, (void**)&start))) {
        dialog->SetFolder(start);
        start->Release();
    }
    IShellItem* item = nullptr;
    if (SUCCEEDED(dialog->Show(g_window)) && SUCCEEDED(dialog->GetResult(&item))) {
        PWSTR path = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
            chosen = path;
            CoTaskMemFree(path);
        }
        item->Release();
    }
    dialog->Release();
    return chosen;
}

// A short run on the timing sample: a few minutes, to see that training, pausing and resuming work.
void practice()
{
    setText(idProject, g_root + L"\\training\\practice-english");
    if (exists(project() + L"\\project.ini")) {
        loadProject();
        return;
    }
    setText(idRecordings, g_root + L"\\dist\\trial-train\\data-english");
    setText(idEmotional, L"");
    setText(idBase, L"400");
    setText(idEmotion, L"0");
    setText(idHead, L"600");
    setText(idGenerator, L"400");
    g_relaxed = L"0";
    g_language = L"en";
    g_lastState.clear();
    saveProject();
}

HWND make(const wchar_t* kind, const wchar_t* label, DWORD style, int x, int y, int w, int h, int id, DWORD extra = 0)
{
    HWND control = CreateWindowExW(extra, kind, label, WS_CHILD | WS_VISIBLE | style, px(x), px(y), px(w), px(h),
                                   g_window, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(control, WM_SETFONT, (WPARAM)g_font, TRUE);
    return control;
}

void build()
{
    const DWORD edit = WS_TABSTOP | ES_AUTOHSCROLL, button = WS_TABSTOP, number = edit | ES_NUMBER;
    make(L"STATIC", L"Project folder", 0, 12, 16, 130, 20, 0);
    make(L"EDIT", L"", edit, 146, 12, 340, 24, idProject, WS_EX_CLIENTEDGE);
    make(L"BUTTON", L"...", button, 492, 12, 34, 24, idProjectPick);
    make(L"BUTTON", L"Practice run", button, 532, 12, 100, 24, idPractice);
    make(L"STATIC", L"Recordings", 0, 12, 48, 130, 20, 0);
    make(L"EDIT", L"", edit, 146, 44, 340, 24, idRecordings, WS_EX_CLIENTEDGE);
    make(L"BUTTON", L"...", button, 492, 44, 34, 24, idRecordingsPick);
    make(L"STATIC", L"Emotional set", 0, 12, 80, 130, 20, 0);
    make(L"EDIT", L"", edit, 146, 76, 340, 24, idEmotional, WS_EX_CLIENTEDGE);
    make(L"BUTTON", L"...", button, 492, 76, 34, 24, idEmotionalPick);
    make(L"STATIC", L"(optional)", 0, 532, 80, 100, 20, 0);
    make(L"STATIC", L"Steps:  base", 0, 12, 114, 90, 20, 0);
    make(L"EDIT", L"", number, 104, 110, 70, 24, idBase, WS_EX_CLIENTEDGE);
    make(L"STATIC", L"emotions", 0, 186, 114, 62, 20, 0);
    make(L"EDIT", L"", number, 250, 110, 70, 24, idEmotion, WS_EX_CLIENTEDGE);
    make(L"STATIC", L"audio 1", 0, 334, 114, 52, 20, 0);
    make(L"EDIT", L"", number, 388, 110, 70, 24, idHead, WS_EX_CLIENTEDGE);
    make(L"STATIC", L"audio 2", 0, 472, 114, 52, 20, 0);
    make(L"EDIT", L"", number, 526, 110, 70, 24, idGenerator, WS_EX_CLIENTEDGE);
    make(L"BUTTON", L"Run only from", button | BS_AUTOCHECKBOX, 12, 144, 126, 22, idSchedule);
    make(L"EDIT", L"", edit | ES_CENTER, 146, 142, 64, 24, idFrom, WS_EX_CLIENTEDGE);
    make(L"STATIC", L"to", 0, 220, 146, 20, 20, 0);
    make(L"EDIT", L"", edit | ES_CENTER, 244, 142, 64, 24, idTo, WS_EX_CLIENTEDGE);
    make(L"STATIC", L"(saves and waits outside these hours)", 0, 320, 146, 312, 20, 0);
    make(L"BUTTON", L"Start", button | BS_DEFPUSHBUTTON, 12, 176, 120, 30, idStart);
    make(L"BUTTON", L"Pause", button, 140, 176, 100, 30, idPause);
    make(L"BUTTON", L"Open folder", button, 248, 176, 110, 30, idFolder);
    make(L"BUTTON", L"Exit", button, 532, 176, 100, 30, idExit);
    make(PROGRESS_CLASSW, L"", PBS_SMOOTH, 12, 218, 620, 22, idBar);
    SendDlgItemMessageW(g_window, idBar, PBM_SETRANGE32, 0, 1000);
    make(L"STATIC", L"", SS_ENDELLIPSIS, 12, 246, 620, 20, idSummary);
    HWND list = make(WC_LISTVIEWW, L"", LVS_REPORT | LVS_NOSORTHEADER | LVS_SINGLESEL, 12, 272, 620, 176, idStages,
                     WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    const wchar_t* titles[] = {L"Stage", L"Done", L"State"};
    const int widths[] = {240, 240, 116};
    for (int i = 0; i < 3; ++i) {
        LVCOLUMNW column{LVCF_TEXT | LVCF_WIDTH, 0, px(widths[i])};
        column.pszText = const_cast<wchar_t*>(titles[i]);
        ListView_InsertColumn(list, i, &column);
    }
    HWND log = make(L"EDIT", L"", ES_MULTILINE | ES_READONLY | WS_VSCROLL | WS_HSCROLL | ES_AUTOHSCROLL, 12, 456, 620,
                    160, idLog, WS_EX_CLIENTEDGE);
    SendMessageW(log, WM_SETFONT, (WPARAM)g_mono, TRUE);
}

LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == g_taskbarCreated && g_taskbarCreated) {
        addTray();
        return 0;
    }
    switch (message) {
    case WM_TIMER:
        refresh();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wparam)) {
        case idStart: start(); refresh(); break;
        case idPause: pauseTraining(); break;
        case idSchedule:
            if (exists(project() + L"\\project.ini")) saveProject();
            break;
        case idFrom:
        case idTo:
            if (HIWORD(wparam) == EN_KILLFOCUS && exists(project() + L"\\project.ini")) saveProject();
            break;
        case idPractice: practice(); refresh(); break;
        case idFolder:
            if (exists(project())) ShellExecuteW(window, L"open", project().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case idExit: quit(); break;
        case idMenuOpen: show(); break;
        case idProject:
            if (HIWORD(wparam) == EN_KILLFOCUS && exists(project() + L"\\project.ini")) {
                loadProject();
                refresh();
            }
            break;
        case idProjectPick:
        case idRecordingsPick:
        case idEmotionalPick: {
            int field = LOWORD(wparam) - 1;
            std::wstring chosen = pickFolder(text(field));
            if (chosen.empty()) break;
            setText(field, chosen);
            if (field == idProject) {
                loadProject();
                refresh();
            }
            break;
        }
        }
        return 0;
    case kTray:
        if (LOWORD(lparam) == WM_LBUTTONUP || LOWORD(lparam) == WM_LBUTTONDBLCLK) show();
        if (LOWORD(lparam) == WM_RBUTTONUP) trayMenu();
        return 0;
    case kShow:
        show();
        return 0;
    case WM_SIZE:
        if (wparam == SIZE_MINIMIZED) hide();
        return 0;
    case WM_CLOSE:
        hide();
        return 0;
    case WM_DESTROY:
        Shell_NotifyIconW(NIM_DELETE, &g_tray);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int)
{
    CreateMutexW(nullptr, FALSE, kWindowMutex);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND other = FindWindowW(kClass, nullptr)) {
            AllowSetForegroundWindow(ASFW_ANY);
            PostMessageW(other, kShow, 0, 0);
        }
        return 0;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_PROGRESS_CLASS | ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);

    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_home = path;
    g_home.resize(g_home.find_last_of(L'\\'));
    g_root = g_home.substr(0, g_home.find_last_of(L'\\'));

    HDC screen = GetDC(nullptr);
    g_dpi = GetDeviceCaps(screen, LOGPIXELSX);
    ReleaseDC(nullptr, screen);
    g_font = CreateFontW(-px(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    g_mono = CreateFontW(-px(12), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Consolas");

    WNDCLASSW kind{};
    kind.lpfnWndProc = procedure;
    kind.hInstance = instance;
    kind.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    kind.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    kind.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    kind.lpszClassName = kClass;
    RegisterClassW(&kind);
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT area{0, 0, px(644), px(628)};
    AdjustWindowRect(&area, style, FALSE);
    g_window = CreateWindowW(kClass, L"Dopplers Voice Trainer", style, CW_USEDEFAULT, CW_USEDEFAULT,
                             area.right - area.left, area.bottom - area.top, nullptr, nullptr, instance, nullptr);
    build();
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    addTray();

    // A training that is still running is shown first; otherwise the project used last.
    std::wstring folder;
    if (runnerAlive()) folder = wide(readFile(g_home + L"\\active.txt"));
    if (folder.empty()) folder = wide(readIni(g_home + L"\\last.ini")["project"]);
    if (folder.empty()) folder = g_root + L"\\training\\my-voice";
    setText(idProject, folder);
    loadProject();
    refresh();
    SetTimer(g_window, 1, 1000, nullptr);
    if (std::wstring(commandLine) == L"--tray") g_hiddenTold = true;
    else ShowWindow(g_window, SW_SHOW);

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(g_window, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    CoUninitialize();
    return 0;
}
