// Small platform layer. Kept apart from main.cpp because <windows.h> and
// raylib.h define clashing names and cannot share a translation unit.
#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

// Monotonic clock shared by the audio thread, the input thread and the game loop.
inline double NowSeconds()
{
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// Native "open file" dialog. Returns false if the user cancelled.
bool PlatformOpenAudioDialog(void* ownerWindow, std::string& outUtf8Path);

// Native "choose a folder" dialog. Returns false if the user cancelled.
bool PlatformPickFolder(void* ownerWindow, std::string& outUtf8Path);

// The audio files (MP3, OGG, WAV, QOA, FLAC) in a folder and the folders inside
// it, two levels deep, sorted by path; at most `limit` of them. UTF-8 paths.
std::vector<std::string> PlatformListAudio(const std::string& utf8Folder, size_t limit);

// The command line as UTF-8. On Windows `argv` uses the old code page, so a
// song path with accents in it would not open; this reads the real one.
std::vector<std::string> PlatformArgs(int argc, char** argv);

// True if the path is a folder.
bool PlatformIsFolder(const std::string& utf8Path);

// Reads a whole file given a UTF-8 path (raylib's own loader cannot open
// non-ASCII paths on Windows).
bool PlatformReadFile(const std::string& utf8Path, std::vector<uint8_t>& out);

// Lane key events stamped the moment the OS delivers them, independent of the
// frame rate. Lanes map to the physical D F J K keys and the arrow keys.
struct LaneKeyEvent {
    int    lane;   // 0..3
    bool   down;
    double time;   // NowSeconds() when the key changed
};

// True while the window is minimized. Asked of the OS directly, because a
// window that starts out minimized never reports the change.
bool PlatformWindowMinimized(void* window);

// Sleeps without burning CPU. Accurate to well under a millisecond on Windows 10 and later.
void PlatformSleep(double seconds);

// For the end-to-end test (--robot): bring the window to the front, and press
// real keys through the operating system, exactly as a keyboard would. Keys
// are only sent while the game window is in front, so they can never land in
// another program. Both return false if the window is not in front.
bool PlatformFocusWindow(void* window);
bool PlatformSendLaneKey(void* window, int lane, bool down);
bool PlatformSendKey(void* window, int virtualKey, bool down);

// The scan codes (set 1, as the keyboard sends them) of the four lane keys.
// The arrow keys always work as well. Defaults to D F J K.
void PlatformSetLaneKeys(const int scanCodes[4]);

bool PlatformStartKeyInput(void* gameWindow);
void PlatformStopKeyInput();
int  PlatformPollKeys(LaneKeyEvent* out, int maxEvents);
