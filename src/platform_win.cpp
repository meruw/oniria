#ifdef _WIN32

#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>

#include "platform.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <thread>

namespace {

std::vector<wchar_t> Widen(const std::string& s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::vector<wchar_t> w((size_t)(n > 0 ? n : 1), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

std::string Narrow(const wchar_t* w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return std::string();
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    s.resize((size_t)n - 1);
    return s;
}

} // namespace

bool PlatformOpenAudioDialog(void* ownerWindow, std::string& outUtf8Path)
{
    wchar_t file[2048] = L"";
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = (HWND)ownerWindow;
    ofn.lpstrFilter = L"Audio (MP3, OGG, WAV, QOA, FLAC)\0*.mp3;*.ogg;*.wav;*.qoa;*.flac\0All files\0*.*\0";
    ofn.lpstrFile   = file;
    ofn.nMaxFile    = (DWORD)(sizeof(file) / sizeof(file[0]));
    ofn.lpstrTitle  = L"Choose a song";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&ofn)) return false;
    outUtf8Path = Narrow(file);
    return !outUtf8Path.empty();
}

bool PlatformPickFolder(void* ownerWindow, std::string& outUtf8Path)
{
    // The newer folder dialog needs COM on this thread.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    BROWSEINFOW bi = {};
    bi.hwndOwner = (HWND)ownerWindow;
    bi.lpszTitle = L"Choose a folder of music";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_NONEWFOLDERBUTTON;
    PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&bi);
    bool ok = false;
    if (item) {
        wchar_t path[MAX_PATH] = L"";
        if (SHGetPathFromIDListW(item, path)) {
            outUtf8Path = Narrow(path);
            ok = !outUtf8Path.empty();
        }
        CoTaskMemFree(item);
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return ok;
}

static bool IsAudioName(const wchar_t* name)
{
    const wchar_t* dot = wcsrchr(name, L'.');
    if (!dot) return false;
    static const wchar_t* kExt[] = { L".mp3", L".ogg", L".wav", L".qoa", L".flac" };
    for (const wchar_t* e : kExt) if (_wcsicmp(dot, e) == 0) return true;
    return false;
}

static void ListAudio(const std::wstring& folder, int depth, size_t limit, std::vector<std::string>& out)
{
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((folder + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<std::wstring> inner;
    do {
        if (fd.cFileName[0] == L'.' || (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) continue;
        const std::wstring path = folder + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (depth < 2) inner.push_back(path); }
        else if (IsAudioName(fd.cFileName) && out.size() < limit) out.push_back(Narrow(path.c_str()));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    for (const std::wstring& f : inner) if (out.size() < limit) ListAudio(f, depth + 1, limit, out);
}

std::vector<std::string> PlatformListAudio(const std::string& utf8Folder, size_t limit)
{
    std::vector<std::string> out;
    std::wstring folder = Widen(utf8Folder).data();
    while (!folder.empty() && (folder.back() == L'\\' || folder.back() == L'/')) folder.pop_back();
    ListAudio(folder, 0, limit, out);
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::string> PlatformArgs(int argc, char** argv)
{
    std::vector<std::string> out;
    int count = 0;
    if (LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
        for (int i = 0; i < count; i++) out.push_back(Narrow(wide[i]));
        LocalFree(wide);
    }
    if ((int)out.size() != argc) {   // should not happen; fall back to what we were given
        out.clear();
        for (int i = 0; i < argc; i++) out.push_back(argv[i]);
    }
    return out;
}

bool PlatformIsFolder(const std::string& utf8Path)
{
    const DWORD a = GetFileAttributesW(Widen(utf8Path).data());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool PlatformReadFile(const std::string& utf8Path, std::vector<uint8_t>& out)
{
    FILE* f = _wfopen(Widen(utf8Path).data(), L"rb");
    if (!f) return false;
    _fseeki64(f, 0, SEEK_END);
    const long long size = _ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    bool ok = size > 0 && size < (1LL << 30);
    if (ok) {
        out.resize((size_t)size);
        ok = fread(out.data(), 1, (size_t)size, f) == (size_t)size;
    }
    fclose(f);
    return ok;
}

bool PlatformWindowMinimized(void* window) { return window && IsIconic((HWND)window) != 0; }

bool PlatformFocusWindow(void* window)
{
    HWND hwnd = (HWND)window;
    if (GetForegroundWindow() == hwnd) return true;
    // Windows only lets the foreground thread hand over the foreground, so borrow its input queue for a moment.
    const DWORD front = GetWindowThreadProcessId(GetForegroundWindow(), nullptr), self = GetCurrentThreadId();
    if (front && front != self) AttachThreadInput(front, self, TRUE);
    ShowWindow(hwnd, SW_RESTORE);
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    if (front && front != self) AttachThreadInput(front, self, FALSE);
    return GetForegroundWindow() == hwnd;
}

static bool SendScan(void* window, WORD scan, bool extended, bool down)
{
    if (GetForegroundWindow() != (HWND)window) return false;   // never type into someone else's window
    INPUT in = {};
    in.type = INPUT_KEYBOARD;
    in.ki.wScan = scan;
    in.ki.dwFlags = KEYEVENTF_SCANCODE | (extended ? KEYEVENTF_EXTENDEDKEY : 0) | (down ? 0 : KEYEVENTF_KEYUP);
    return SendInput(1, &in, sizeof(in)) == 1;
}

static std::atomic<int> gLaneScan[4] = { { 0x20 }, { 0x21 }, { 0x24 }, { 0x25 } };   // D F J K unless changed

void PlatformSetLaneKeys(const int scanCodes[4])
{
    for (int i = 0; i < 4; i++) gLaneScan[i].store(scanCodes[i]);
}

bool PlatformSendLaneKey(void* window, int lane, bool down)
{
    return lane >= 0 && lane < 4 && SendScan(window, (WORD)gLaneScan[lane].load(), false, down);
}

bool PlatformSendKey(void* window, int virtualKey, bool down)
{
    const bool extended = (virtualKey >= 0x21 && virtualKey <= 0x28) || virtualKey == 0x2D || virtualKey == 0x2E;   // arrows and their neighbours
    return SendScan(window, (WORD)MapVirtualKeyW((UINT)virtualKey, MAPVK_VK_TO_VSC), extended, down);
}

void PlatformSleep(double seconds)
{
    if (seconds <= 0.0) return;
    // A high-resolution waitable timer sleeps precisely, so no busy-waiting is needed to hit a frame time.
    // One timer per thread: two threads sharing a timer re-arm it under each other, and one of them never wakes.
    thread_local HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (timer) {
        LARGE_INTEGER due;
        due.QuadPart = -(LONGLONG)(seconds * 1e7);   // relative, in 100 ns units
        if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
            WaitForSingleObject(timer, (DWORD)(seconds * 1000.0) + 100);   // bounded, so a lost timer can never hang a thread
            return;
        }
    }
    Sleep((DWORD)(seconds * 1000.0));
}

// ---------------------------------------------------------------------------
// Raw keyboard input on its own thread
// ---------------------------------------------------------------------------
// The game loop only sees keys once per frame, which at 60 Hz blurs every hit
// by up to 16 ms. A message-only window registered for Raw Input receives key
// changes as they happen, so each one gets an accurate timestamp.

namespace {

const unsigned kQueueSize = 64;   // power of two
LaneKeyEvent          gQueue[kQueueSize];
std::atomic<unsigned> gWrite{ 0 }, gRead{ 0 };
std::atomic<bool>     gRunning{ false };
std::thread           gThread;
DWORD                 gThreadId = 0;
HWND                  gGameWindow = nullptr;
bool                  gHeld[4] = {};

int LaneFromScanCode(USHORT makeCode, bool extended)
{
    if (!extended) {
        for (int i = 0; i < 4; i++) if (makeCode == gLaneScan[i].load(std::memory_order_relaxed)) return i;
    } else {
        switch (makeCode) {
            case 0x4B: return 0;   // Left
            case 0x50: return 1;   // Down
            case 0x48: return 2;   // Up
            case 0x4D: return 3;   // Right
        }
    }
    return -1;
}

LRESULT CALLBACK RawProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_INPUT) {
        const double now = NowSeconds();
        RAWINPUT raw;
        UINT size = sizeof(raw);
        if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1 &&
            raw.header.dwType == RIM_TYPEKEYBOARD) {
            const RAWKEYBOARD& kb = raw.data.keyboard;
            const int lane = LaneFromScanCode(kb.MakeCode, (kb.Flags & RI_KEY_E0) != 0);
            if (lane >= 0) {
                const bool down = (kb.Flags & RI_KEY_BREAK) == 0;
                const bool focused = GetForegroundWindow() == gGameWindow;
                // Auto-repeat sends "down" again while held; only edges matter.
                if (down != gHeld[lane] && (focused || !down)) {
                    gHeld[lane] = down;
                    const unsigned w = gWrite.load(std::memory_order_relaxed);
                    if (w - gRead.load(std::memory_order_acquire) < kQueueSize) {
                        gQueue[w & (kQueueSize - 1)] = { lane, down, now };
                        gWrite.store(w + 1, std::memory_order_release);
                    }
                }
            }
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void RawThread(std::atomic<int>* ready)
{
    gThreadId = GetCurrentThreadId();
    WNDCLASSW wc = {};
    wc.lpfnWndProc   = RawProc;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"OniriaRawInput";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);

    RAWINPUTDEVICE rid = {};
    rid.usUsagePage = 0x01;   // generic desktop
    rid.usUsage     = 0x06;   // keyboard
    rid.dwFlags     = RIDEV_INPUTSINK;
    rid.hwndTarget  = hwnd;
    const bool ok = hwnd && RegisterRawInputDevices(&rid, 1, sizeof(rid));
    ready->store(ok ? 1 : -1);
    if (!ok) return;

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
    DestroyWindow(hwnd);
}

} // namespace

bool PlatformStartKeyInput(void* gameWindow)
{
    if (gRunning.load()) return true;
    gGameWindow = (HWND)gameWindow;
    std::atomic<int> ready{ 0 };
    gThread = std::thread(RawThread, &ready);
    while (ready.load() == 0) Sleep(1);
    if (ready.load() < 0) { gThread.join(); return false; }
    gRunning.store(true);
    return true;
}

void PlatformStopKeyInput()
{
    if (!gRunning.exchange(false)) return;
    PostThreadMessageW(gThreadId, WM_QUIT, 0, 0);
    gThread.join();
}

int PlatformPollKeys(LaneKeyEvent* out, int maxEvents)
{
    int n = 0;
    unsigned r = gRead.load(std::memory_order_relaxed);
    const unsigned w = gWrite.load(std::memory_order_acquire);
    while (r != w && n < maxEvents) out[n++] = gQueue[r++ & (kQueueSize - 1)];
    gRead.store(r, std::memory_order_release);
    return n;
}

#else   // Other platforms: no native dialog. Linux has no raw input yet and falls back to per-frame polling;
        // the browser build reads the page's timestamped key events.

#include "platform.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <thread>

bool PlatformOpenAudioDialog(void*, std::string&) { return false; }
bool PlatformPickFolder(void*, std::string&) { return false; }

std::vector<std::string> PlatformArgs(int argc, char** argv)
{
    return std::vector<std::string>(argv, argv + argc);   // already UTF-8 elsewhere
}

bool PlatformIsFolder(const std::string& utf8Path)
{
    struct stat st;
    return stat(utf8Path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

static void ListAudio(const std::string& folder, int depth, size_t limit, std::vector<std::string>& out)
{
    DIR* d = opendir(folder.c_str());
    if (!d) return;
    std::vector<std::string> inner;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        const std::string path = folder + "/" + e->d_name;
        if (PlatformIsFolder(path)) { if (depth < 2) inner.push_back(path); continue; }
        const char* dot = strrchr(e->d_name, '.');
        static const char* kExt[] = { ".mp3", ".ogg", ".wav", ".qoa", ".flac" };
        bool audio = false;
        for (const char* x : kExt) audio = audio || (dot && strcasecmp(dot, x) == 0);
        if (audio && out.size() < limit) out.push_back(path);
    }
    closedir(d);
    for (const std::string& f : inner) if (out.size() < limit) ListAudio(f, depth + 1, limit, out);
}

std::vector<std::string> PlatformListAudio(const std::string& utf8Folder, size_t limit)
{
    std::vector<std::string> out;
    ListAudio(utf8Folder, 0, limit, out);
    std::sort(out.begin(), out.end());
    return out;
}

bool PlatformReadFile(const std::string& utf8Path, std::vector<uint8_t>& out)
{
    FILE* f = fopen(utf8Path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    bool ok = size > 0;
    if (ok) {
        out.resize((size_t)size);
        ok = fread(out.data(), 1, (size_t)size, f) == (size_t)size;
    }
    fclose(f);
    return ok;
}

bool PlatformWindowMinimized(void*) { return false; }
bool PlatformFocusWindow(void*) { return false; }
bool PlatformSendLaneKey(void*, int, bool) { return false; }
bool PlatformSendKey(void*, int, bool) { return false; }

#ifdef __EMSCRIPTEN__

// In the browser the game runs on the page's own thread, one frame per
// animation frame, so there is nothing to sleep for.
void PlatformSleep(double) {}

// Lane keys are read from the page's key events, which carry the time the
// browser received them on the same clock as NowSeconds() (performance.now()),
// so presses are judged by when they happened, not by when the next frame ran.
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>

static int  gWebLaneScan[4] = { 0x20, 0x21, 0x24, 0x25 };   // D F J K
static bool gWebHeld[4] = {};
static bool gWebListening = false;
static const unsigned kWebQueueSize = 256;
static LaneKeyEvent gWebQueue[kWebQueueSize];
static unsigned gWebRead = 0, gWebWrite = 0;

// The set-1 scan code of a key, from the DOM's physical key code, so the
// layout-independent lane keys match the desktop game's.
static int ScanFromCode(const char* code)
{
    static const struct { const char* code; int scan; } kCodes[] = {
        { "KeyA", 0x1E }, { "KeyB", 0x30 }, { "KeyC", 0x2E }, { "KeyD", 0x20 }, { "KeyE", 0x12 }, { "KeyF", 0x21 }, { "KeyG", 0x22 },
        { "KeyH", 0x23 }, { "KeyI", 0x17 }, { "KeyJ", 0x24 }, { "KeyK", 0x25 }, { "KeyL", 0x26 }, { "KeyM", 0x32 }, { "KeyN", 0x31 },
        { "KeyO", 0x18 }, { "KeyP", 0x19 }, { "KeyQ", 0x10 }, { "KeyR", 0x13 }, { "KeyS", 0x1F }, { "KeyT", 0x14 }, { "KeyU", 0x16 },
        { "KeyV", 0x2F }, { "KeyW", 0x11 }, { "KeyX", 0x2D }, { "KeyY", 0x15 }, { "KeyZ", 0x2C },
        { "Digit1", 0x02 }, { "Digit2", 0x03 }, { "Digit3", 0x04 }, { "Digit4", 0x05 }, { "Digit5", 0x06 }, { "Digit6", 0x07 },
        { "Digit7", 0x08 }, { "Digit8", 0x09 }, { "Digit9", 0x0A }, { "Digit0", 0x0B }, { "Minus", 0x0C }, { "Equal", 0x0D },
        { "BracketLeft", 0x1A }, { "BracketRight", 0x1B }, { "Semicolon", 0x27 }, { "Quote", 0x28 }, { "Backquote", 0x29 },
        { "Backslash", 0x2B }, { "Comma", 0x33 }, { "Period", 0x34 }, { "Slash", 0x35 }, { "Space", 0x39 },
    };
    for (const auto& c : kCodes) if (!strcmp(code, c.code)) return c.scan;
    return -1;
}

static int LaneFromCode(const char* code)
{
    if (!strcmp(code, "ArrowLeft")) return 0;
    if (!strcmp(code, "ArrowDown")) return 1;
    if (!strcmp(code, "ArrowUp")) return 2;
    if (!strcmp(code, "ArrowRight")) return 3;
    const int scan = ScanFromCode(code);
    for (int lane = 0; lane < 4; lane++) if (scan >= 0 && scan == gWebLaneScan[lane]) return lane;
    return -1;
}

static void PushLane(int lane, bool down, double time)
{
    if (lane < 0 || lane > 3 || down == gWebHeld[lane]) return;   // key repeat, or a release already seen
    gWebHeld[lane] = down;
    if (gWebWrite - gWebRead >= kWebQueueSize) return;
    gWebQueue[gWebWrite++ & (kWebQueueSize - 1)] = { lane, down, time };
}

static EM_BOOL OnKey(int type, const EmscriptenKeyboardEvent* e, void*)
{
    if (!gWebListening) return EM_FALSE;
    // event.timeStamp is in milliseconds on the performance.now() timeline.
    PushLane(LaneFromCode(e->code), type == EMSCRIPTEN_EVENT_KEYDOWN, e->timestamp / 1000.0);
    return EM_FALSE;   // raylib still sees the key, for the menus
}

void PlatformSetLaneKeys(const int scanCodes[4])
{
    for (int lane = 0; lane < 4; lane++) gWebLaneScan[lane] = scanCodes[lane];
}

bool PlatformStartKeyInput(void*)
{
    emscripten_set_keydown_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, nullptr, EM_FALSE, OnKey);
    emscripten_set_keyup_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, nullptr, EM_FALSE, OnKey);
    gWebListening = true;
    return true;
}

void PlatformStopKeyInput() { gWebListening = false; }

int PlatformPollKeys(LaneKeyEvent* out, int maxEvents)
{
    int n = 0;
    while (gWebRead != gWebWrite && n < maxEvents) out[n++] = gWebQueue[gWebRead++ & (kWebQueueSize - 1)];
    return n;
}

// The page's on-screen lane buttons (for touch screens) press lanes directly.
extern "C" EMSCRIPTEN_KEEPALIVE void WebLane(int lane, int down)
{
    PushLane(lane, down != 0, NowSeconds());
}

#else

void PlatformSleep(double seconds)
{
    if (seconds > 0.0) std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
}

void PlatformSetLaneKeys(const int*) {}
bool PlatformStartKeyInput(void*) { return false; }
void PlatformStopKeyInput() {}
int  PlatformPollKeys(LaneKeyEvent*, int) { return 0; }

#endif   // __EMSCRIPTEN__

#endif
