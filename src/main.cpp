// ONIRIA - a cozy low-poly rhythm game. A cat strolls along a path that your
// song builds; every beat puts something on the path to play with.
#define _CRT_SECURE_NO_WARNINGS

#include "raylib.h"
#include "raymath.h"
#include "rlgl.h"

#include "analysis.h"
#include "flac.h"
#include "platform.h"
#include "sfx.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

// ---------------------------------------------------------------------------
// Constants
// ---------------------------------------------------------------------------

static const float kPi = 3.14159265f;

// Hit windows in seconds, either side of the note.
static const double kPerfect = 0.045, kGreat = 0.090, kGood = 0.140;
static const int    kPoints[3] = { 300, 200, 100 };
static const float  kAccWeight[3] = { 1.0f, 0.7f, 0.4f };

static const double kLeadIn      = 2.0;     // quiet stroll before the song starts
static const double kBaseLatency = 0.030;   // typical shared-mode output latency; tuned further by the offset setting
static const float  kScrollBase  = 5.0f;    // world units the cat walks per second at speed 1.0
static const float  kReach       = 0.95f;   // how far ahead of the cat's centre its nose is
static const float  kCatSize     = 1.15f;

// The four things the cat can do. Each one answers one kind of object on the path.
enum Action { ACT_HOP, ACT_BAT, ACT_SWAT, ACT_RING, ACT_COUNT, ACT_STUMBLE = ACT_COUNT };
static const char* kActionName[ACT_COUNT] = { "hop", "bat", "swat", "ring" };
static const int   kKeyB[ACT_COUNT] = { KEY_LEFT, KEY_DOWN, KEY_UP, KEY_RIGHT };   // the arrow keys always work too

// Keys the four actions can be given, each with the scan code the raw input
// thread sees for it (keys are physical positions, named as on a US keyboard,
// which is how raylib names them too). P, Esc and Enter stay free for pausing and menus.
struct KeyInfo { int key, scan; const char* name; };
static const KeyInfo kBindable[] = {
    { KEY_A, 0x1E, "A" }, { KEY_B, 0x30, "B" }, { KEY_C, 0x2E, "C" }, { KEY_D, 0x20, "D" }, { KEY_E, 0x12, "E" }, { KEY_F, 0x21, "F" }, { KEY_G, 0x22, "G" },
    { KEY_H, 0x23, "H" }, { KEY_I, 0x17, "I" }, { KEY_J, 0x24, "J" }, { KEY_K, 0x25, "K" }, { KEY_L, 0x26, "L" }, { KEY_M, 0x32, "M" }, { KEY_N, 0x31, "N" },
    { KEY_O, 0x18, "O" }, { KEY_Q, 0x10, "Q" }, { KEY_R, 0x13, "R" }, { KEY_S, 0x1F, "S" }, { KEY_T, 0x14, "T" }, { KEY_U, 0x16, "U" }, { KEY_V, 0x2F, "V" },
    { KEY_W, 0x11, "W" }, { KEY_X, 0x2D, "X" }, { KEY_Y, 0x15, "Y" }, { KEY_Z, 0x2C, "Z" },
    { KEY_ONE, 0x02, "1" }, { KEY_TWO, 0x03, "2" }, { KEY_THREE, 0x04, "3" }, { KEY_FOUR, 0x05, "4" }, { KEY_FIVE, 0x06, "5" }, { KEY_SIX, 0x07, "6" },
    { KEY_SEVEN, 0x08, "7" }, { KEY_EIGHT, 0x09, "8" }, { KEY_NINE, 0x0A, "9" }, { KEY_ZERO, 0x0B, "0" },
    { KEY_SPACE, 0x39, "Space" }, { KEY_SEMICOLON, 0x27, ";" }, { KEY_APOSTROPHE, 0x28, "'" }, { KEY_COMMA, 0x33, "," }, { KEY_PERIOD, 0x34, "." },
    { KEY_SLASH, 0x35, "/" }, { KEY_LEFT_BRACKET, 0x1A, "[" }, { KEY_RIGHT_BRACKET, 0x1B, "]" }, { KEY_MINUS, 0x0C, "-" }, { KEY_EQUAL, 0x0D, "=" },
};
static const KeyInfo* FindKey(int key)
{
    for (const KeyInfo& k : kBindable) if (k.key == key) return &k;
    return nullptr;
}
// Ready-made layouts: both hands, the left hand alone, the right hand alone.
static const int kLayouts[3][4] = { { KEY_D, KEY_F, KEY_J, KEY_K }, { KEY_A, KEY_S, KEY_D, KEY_F }, { KEY_J, KEY_K, KEY_L, KEY_SEMICOLON } };
static const float kActionTime[ACT_COUNT + 1] = { 0.42f, 0.30f, 0.36f, 0.40f, 0.35f };

// Easier difficulties use fewer actions. Chart lanes map onto them so that a
// chord always pairs something on the ground with something in the air.
static const int kLaneAction[DIFF_COUNT][4] = {
    { ACT_HOP, ACT_BAT, ACT_HOP, ACT_BAT },
    { ACT_HOP, ACT_BAT, ACT_SWAT, ACT_SWAT },
    { ACT_HOP, ACT_BAT, ACT_SWAT, ACT_RING },
};
static const int   kActionCount[DIFF_COUNT] = { 2, 3, 4 };
static const char* kDiffName[DIFF_COUNT] = { "Cozy", "Playful", "Zoomies" };

enum State { ST_MENU, ST_LOADING, ST_READY, ST_PLAYING, ST_PAUSED, ST_COUNTDOWN, ST_RESULTS, ST_WARDROBE, ST_SETTINGS, ST_CALIBRATE, ST_HOME, ST_ALBUM, ST_SONGS, ST_INTRO };
enum Judgement { J_PERFECT, J_GREAT, J_GOOD, J_MISS };

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------

struct Settings {
    int   diff     = DIFF_NORMAL;
    float speed    = 1.0f;    // walking speed multiplier
    int   offsetMs = 0;       // positive = objects arrive later
    bool  watch    = false;   // the cat plays by itself
    bool  hints    = true;    // show the key above each object
    int   sfx      = 7;       // sound effects volume, 0..10
    int   hitSet   = 0;       // what hits sound like. 0: drums, 1: the soft mallets
    int   scenery  = 0;       // 0 = a journey through every place, 1.. = stay in one
    int   cat      = 0;       // which cat is walking
    int   hat      = 0;       // what it wears: 0 is nothing in each slot
    int   neck     = 1;       // starts with the bell collar
    int   back     = 0;
    int   music    = 10;      // music volume, 0..10
    int   fps      = 1;       // 0: 60, 1: up to 120, 2: as fast as the display
    int   motion   = 2;       // camera and screen effects. 0: still, 1: gentle, 2: full
    int   keys[4]  = { KEY_D, KEY_F, KEY_J, KEY_K };   // hop, bat, swat, ring
    bool  chords   = true;    // things that come two at once (on Zoomies)
    bool  contrast = false;   // high contrast: the world steps back and every thing on the path gets a clear badge
    int   lang     = 0;       // 0 English, 1 Spanish
    bool  paws     = false;   // the mode songs are played in: a walk, or Two Paws
    int   pawsPlayed = 0;     // songs finished in Two Paws; it explains itself during the first few
};
static Settings gCfg;
static const char* L(const char* en);   // the text in the chosen language; see the user interface section

static const char* ActionKey(int action) { const KeyInfo* k = FindKey(gCfg.keys[action]); return k ? k->name : "?"; }

static void ApplyKeys()
{
    int scans[4];
    for (int i = 0; i < 4; i++) { const KeyInfo* k = FindKey(gCfg.keys[i]); scans[i] = k ? k->scan : 0; }
    PlatformSetLaneKeys(scans);
}

static std::string ConfigPath() { return std::string(GetApplicationDirectory()) + "oniria.cfg"; }

static void LoadSettings()
{
    FILE* f = fopen(ConfigPath().c_str(), "r");
    if (!f) return;
    char key[32];
    float v;
    while (fscanf(f, "%31[^=]=%f\n", key, &v) == 2) {
        if (!strcmp(key, "diff")) gCfg.diff = std::clamp((int)v, 0, DIFF_COUNT - 1);
        else if (!strcmp(key, "speed")) gCfg.speed = std::clamp(v, 0.6f, 2.0f);
        else if (!strcmp(key, "offset")) gCfg.offsetMs = std::clamp((int)v, -300, 300);
        else if (!strcmp(key, "watch")) gCfg.watch = v != 0.0f;
        else if (!strcmp(key, "hints")) gCfg.hints = v != 0.0f;
        else if (!strcmp(key, "sfx")) gCfg.sfx = std::clamp((int)v, 0, 10);
        else if (!strcmp(key, "hitset")) gCfg.hitSet = std::clamp((int)v, 0, 1);
        else if (!strcmp(key, "scenery")) gCfg.scenery = std::clamp((int)v, 0, 5);
        else if (!strcmp(key, "cat")) gCfg.cat = std::max(0, (int)v);
        else if (!strcmp(key, "hat")) gCfg.hat = std::max(0, (int)v);
        else if (!strcmp(key, "neck")) gCfg.neck = std::max(0, (int)v);
        else if (!strcmp(key, "back")) gCfg.back = std::max(0, (int)v);
        else if (!strcmp(key, "music")) gCfg.music = std::clamp((int)v, 0, 10);
        else if (!strcmp(key, "fps")) gCfg.fps = std::clamp((int)v, 0, 2);
        else if (!strcmp(key, "motion")) gCfg.motion = std::clamp((int)v, 0, 2);
        else if (!strncmp(key, "key", 3) && key[3] >= '0' && key[3] <= '3' && !key[4] && FindKey((int)v)) gCfg.keys[key[3] - '0'] = (int)v;
        else if (!strcmp(key, "chords")) gCfg.chords = v != 0.0f;
        else if (!strcmp(key, "contrast")) gCfg.contrast = v != 0.0f;
        else if (!strcmp(key, "lang")) gCfg.lang = std::clamp((int)v, 0, 1);
        else if (!strcmp(key, "paws")) gCfg.paws = v != 0.0f;
        else if (!strcmp(key, "pawsplayed")) gCfg.pawsPlayed = std::max(0, (int)v);
    }
    fclose(f);
    // Four different keys, or the defaults.
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < i; j++)
            if (gCfg.keys[i] == gCfg.keys[j]) memcpy(gCfg.keys, kLayouts[0], sizeof(gCfg.keys));
}

static bool gKeepSettings = false;   // the end-to-end test forces a few settings; it must not write them over the player's

static void SaveSettings()
{
    if (gKeepSettings) return;
    FILE* f = fopen(ConfigPath().c_str(), "w");
    if (!f) return;
    fprintf(f, "diff=%d\nspeed=%.2f\noffset=%d\nwatch=%d\nhints=%d\nsfx=%d\nscenery=%d\ncat=%d\n",
            gCfg.diff, gCfg.speed, gCfg.offsetMs, 0, gCfg.hints ? 1 : 0, gCfg.sfx, gCfg.scenery, gCfg.cat);   // watching is chosen per walk, never kept
    fprintf(f, "hat=%d\nneck=%d\nback=%d\nmusic=%d\nfps=%d\nmotion=%d\n", gCfg.hat, gCfg.neck, gCfg.back, gCfg.music, gCfg.fps, gCfg.motion);
    fprintf(f, "key0=%d\nkey1=%d\nkey2=%d\nkey3=%d\nchords=%d\ncontrast=%d\nlang=%d\n", gCfg.keys[0], gCfg.keys[1], gCfg.keys[2], gCfg.keys[3], gCfg.chords ? 1 : 0,
            gCfg.contrast ? 1 : 0, gCfg.lang);
    fprintf(f, "paws=%d\npawsplayed=%d\nhitset=%d\n", gCfg.paws ? 1 : 0, gCfg.pawsPlayed, gCfg.hitSet);
    fclose(f);
}

// ---------------------------------------------------------------------------
// Song library
// ---------------------------------------------------------------------------
// Every song that has been opened is remembered, most recent first, with the
// best result on each difficulty. Stored as tab-separated lines next to the
// executable.

struct SongEntry {
    std::string path, name;
    float duration = 0.0f;
    float best[DIFF_COUNT] = { -1.0f, -1.0f, -1.0f };   // best accuracy, -1 if never finished
    int   score[DIFF_COUNT] = {};
    float pawsBest[DIFF_COUNT] = { -1.0f, -1.0f, -1.0f };   // the same in Two Paws
    int   pawsScore[DIFF_COUNT] = {};
    float Best(int d) const { return gCfg.paws ? pawsBest[d] : best[d]; }      // in the mode that is chosen
    int   Score(int d) const { return gCfg.paws ? pawsScore[d] : score[d]; }
};
static std::vector<SongEntry> gLibrary;
static const char* const kDemoKey = "<demo>";   // stands in for a path on the built-in track
static const char* const kTutorialKey = "<tutorial>";   // and for the guided walk, which plays over the same track
static const char* const kWalkKey = "<walk>";           // and for a long walk: several songs played as one
static const size_t kLibraryMax = 400;
static std::string gFolder;                             // a folder of music the shelf keeps up with, if one was chosen
static std::string gError;                              // shown on the menu when something went wrong
static std::string gNotice;                             // a friendly line on the menu (the error line's quieter sibling)
static std::vector<std::string> gQueue;                 // songs picked for a long walk, in order
static const int    kWalkMaxSongs = 6;
static const double kWalkMaxSeconds = 600.0, kWalkGap = 1.5;   // a long walk is at most ten minutes, with a breath between songs
static std::vector<double> gSegStart;                   // where each song of a long walk starts
static std::vector<std::string> gSegName;

static std::string LibraryPath() { return std::string(GetApplicationDirectory()) + "oniria.songs"; }

static SongEntry* FindSong(const std::string& path)
{
    for (SongEntry& e : gLibrary) if (e.path == path) return &e;
    return nullptr;
}

static void LoadLibrary()
{
    gLibrary.clear();
    if (FILE* f = fopen(LibraryPath().c_str(), "rb")) {
        char line[4096];
        while (fgets(line, sizeof(line), f)) {
            std::vector<std::string> cols(1);
            for (const char* c = line; *c && *c != '\n' && *c != '\r'; c++) {
                if (*c == '\t') cols.emplace_back(); else cols.back() += *c;
            }
            if (cols.size() < 3 || cols[0].empty()) continue;
            SongEntry e;
            e.path = cols[0];
            e.name = cols[1];
            e.duration = (float)atof(cols[2].c_str());
            for (int d = 0; d < DIFF_COUNT; d++) {
                if (cols.size() > (size_t)(3 + d)) e.best[d] = (float)atof(cols[3 + d].c_str());
                if (cols.size() > (size_t)(6 + d)) e.score[d] = atoi(cols[6 + d].c_str());
                if (cols.size() > (size_t)(9 + d)) e.pawsBest[d] = (float)atof(cols[9 + d].c_str());
                if (cols.size() > (size_t)(12 + d)) e.pawsScore[d] = atoi(cols[12 + d].c_str());
            }
            gLibrary.push_back(e);
        }
        fclose(f);
    }
    if (!FindSong(kDemoKey)) {
        SongEntry demo;
        demo.path = kDemoKey;
        demo.name = "Demo track";
        demo.duration = 49.0f;
        gLibrary.push_back(demo);
    }
    if (!FindSong(kTutorialKey)) {   // new players find it at the top
        SongEntry guide;
        guide.path = kTutorialKey;
        guide.name = "How to play";
        guide.duration = 49.0f;
        gLibrary.insert(gLibrary.begin(), guide);
    }
}

static void SaveLibrary()
{
    FILE* f = fopen(LibraryPath().c_str(), "wb");
    if (!f) return;
    for (const SongEntry& e : gLibrary)
        fprintf(f, "%s\t%s\t%.1f\t%.4f\t%.4f\t%.4f\t%d\t%d\t%d\t%.4f\t%.4f\t%.4f\t%d\t%d\t%d\n", e.path.c_str(), e.name.c_str(), e.duration,
                e.best[0], e.best[1], e.best[2], e.score[0], e.score[1], e.score[2],
                e.pawsBest[0], e.pawsBest[1], e.pawsBest[2], e.pawsScore[0], e.pawsScore[1], e.pawsScore[2]);
    fclose(f);
}

// Moves a song to the top of the library, adding it if it is new.
static void RememberSong(const std::string& path, const std::string& name, float duration)
{
    SongEntry entry;
    if (SongEntry* old = FindSong(path)) {
        entry = *old;
        gLibrary.erase(gLibrary.begin() + (old - gLibrary.data()));
    }
    entry.path = path;
    if (entry.name.empty()) entry.name = name;   // a song renamed on the shelf keeps its name
    entry.duration = duration;
    gLibrary.insert(gLibrary.begin(), entry);
    if (gLibrary.size() > kLibraryMax) gLibrary.resize(kLibraryMax);
    SaveLibrary();
}

static std::string FolderPath() { return std::string(GetApplicationDirectory()) + "oniria.folder"; }

// Adds the folder's songs that are not on the shelf yet, at the end. Their
// length is learned the first time they are played. Returns how many were new.
static int ScanFolder(const std::string& folder)
{
    if (folder.empty()) return 0;
    int added = 0;
    for (const std::string& path : PlatformListAudio(folder, kLibraryMax)) {
        if (FindSong(path) || gLibrary.size() >= kLibraryMax) continue;
        SongEntry e;
        e.path = path;
        e.name = GetFileNameWithoutExt(path.c_str());
        gLibrary.push_back(e);
        added++;
    }
    if (added) SaveLibrary();
    return added;
}

static void LoadFolder()
{
    gFolder.clear();
    if (FILE* f = fopen(FolderPath().c_str(), "rb")) {
        char line[4096] = "";
        if (fgets(line, sizeof(line), f)) {
            gFolder = line;
            while (!gFolder.empty() && (gFolder.back() == '\n' || gFolder.back() == '\r')) gFolder.pop_back();
        }
        fclose(f);
    }
    ScanFolder(gFolder);
}

static void UseFolder(const std::string& folder)
{
    gFolder = folder;
    if (FILE* f = fopen(FolderPath().c_str(), "wb")) { fprintf(f, "%s\n", folder.c_str()); fclose(f); }
    const int added = ScanFolder(folder);
    gError.clear();
    gNotice = added ? TextFormat(L("%d new songs from %s"), added, GetFileName(folder.c_str())) : TextFormat(L("no new songs in %s"), GetFileName(folder.c_str()));
}

// Puts songs on the shelf (new ones at the top) without playing them; their
// length is learned when they are first loaded. The song list then opens on the
// first of them, and the lobby starts playing it.
static int  gMenuSelPending = -1;      // set here, picked up by the song list
static void AddSongs(const std::vector<std::string>& paths)
{
    static const char* kAudio[] = { ".mp3", ".ogg", ".wav", ".flac", ".qoa" };
    std::string first;
    int added = 0;
    for (auto it = paths.rbegin(); it != paths.rend(); ++it) {   // in reverse, so they end up in the order given
        const std::string& path = *it;
        if (PlatformIsFolder(path.c_str())) continue;
        std::string ext = GetFileExtension(path.c_str()) ? GetFileExtension(path.c_str()) : "";
        for (char& ch : ext) ch = (char)tolower((unsigned char)ch);
        if (std::none_of(std::begin(kAudio), std::end(kAudio), [&](const char* a) { return ext == a; })) continue;
        if (!FindSong(path)) {
            SongEntry e;
            e.path = path;
            e.name = GetFileNameWithoutExt(path.c_str());
            gLibrary.insert(gLibrary.begin(), e);
            added++;
        }
        first = path;
    }
    if (gLibrary.size() > kLibraryMax) gLibrary.resize(kLibraryMax);
    if (added) SaveLibrary();
    gError.clear();
    if (first.empty()) { gError = "Could not decode that file. Try MP3, OGG, WAV or FLAC."; return; }
    gNotice = added == 1 ? TextFormat(L("Added %s to your songs"), GetFileNameWithoutExt(first.c_str())) :
              added > 1 ? TextFormat(L("Added %d songs to your songs"), added) : "";
    for (int i = 0; i < (int)gLibrary.size(); i++) if (gLibrary[i].path == first) gMenuSelPending = i;
}

// ---------------------------------------------------------------------------
// Audio playback
// ---------------------------------------------------------------------------
// The whole song sits decoded in memory and is fed to the device from the
// audio thread. Each callback stamps (position, time) so the game can tell
// exactly where playback is between callbacks.

// Decoded stereo 16-bit audio. Owns its buffer, which comes straight from the
// decoder, so a song is never held in memory twice.
struct Pcm {
    int16_t* data = nullptr;
    size_t   frames = 0;
    void Free() { if (data) MemFree(data); data = nullptr; frames = 0; }
};

struct Player {
    Pcm      pcm;               // stereo interleaved
    std::atomic<int> sampleRate{ 48000 };
    int64_t  frames = 0;
    std::mutex mutex;           // guards pcm/frames/pos against song swaps and seeks
    std::atomic<int64_t>  pos{ 0 };
    std::atomic<bool>     playing{ false };
    std::atomic<float>    gain{ 1.0f };      // music volume
    std::atomic<uint32_t> seq{ 0 };
    std::atomic<int64_t>  stampPos{ 0 };
    std::atomic<double>   stampTime{ 0.0 };
    std::atomic<double>   rate{ 1.0 };       // playback speed: 1, or slower for practice
    double   frac = 0.0;        // between samples when slowed down; only touched under `mutex`
    AudioStream stream = {};
    bool hasStream = false;
};
static Player gPlayer;

static void StampLocked(int64_t pos)
{
    gPlayer.seq.fetch_add(1);
    gPlayer.stampPos.store(pos);
    gPlayer.stampTime.store(NowSeconds());
    gPlayer.seq.fetch_add(1);
}

// Sound effects are mixed into the same callback as the song, so they get
// the same low latency. The game thread queues commands; the voices belong to
// the audio thread.
struct SfxCommand { int sound; float rate, gain, pan, duck; };   // pan: -1 left, 0 middle, 1 right; duck: how far the song steps back for it
struct SfxVoice { const float* data = nullptr; int length = 0; double pos = 0.0, step = 1.0; float left = 0.0f, right = 0.0f; int wait = 0; };
static std::vector<float> gSfxData[SFX_COUNT];
static SfxCommand gSfxQueue[64];
static std::atomic<unsigned> gSfxWrite{ 0 }, gSfxRead{ 0 };
static SfxVoice gSfxVoices[16];
static float gDuck = 0.0f, gDuckTo = 0.0f;   // audio thread only: how far the song is turned down right now, and where that is heading

// Counters for the end-to-end test: is the audio thread really running, and is it sending the song?
static std::atomic<uint64_t> gAudioCallbacks{ 0 }, gAudioFrames{ 0 }, gAudioSongFrames{ 0 }, gAudioLoudFrames{ 0 }, gSfxStarted{ 0 }, gAudioLimited{ 0 };

// The metronome for the latency calibration. The audio thread starts each tick
// itself, at an exact sample, and notes when that sample went out, so the
// ticks do not inherit the jitter of the game's frames.
static const double kMetroPeriod = 0.6;
static std::atomic<bool>   gMetroOn{ false };
static std::atomic<int>    gMetroCount{ 0 };
static std::atomic<double> gMetroTime[64];
static int64_t gMetroFrame = 0;   // audio thread only

// `wait` delays the start by that many frames into the buffer being mixed.
static void StartVoice(int sound, float rate, float gain, int wait, float pan = 0.0f)
{
    SfxVoice* v = &gSfxVoices[0];
    for (SfxVoice& cand : gSfxVoices) {
        if (!cand.data) { v = &cand; break; }
        if (cand.pos > v->pos) v = &cand;   // all busy: reuse the one that is furthest along
    }
    v->data = gSfxData[sound].data();
    v->length = (int)gSfxData[sound].size();
    v->pos = 0.0;
    v->step = (double)rate * kSfxRate / gPlayer.sampleRate;
    v->left = gain * std::min(1.0f, 1.0f - pan);
    v->right = gain * std::min(1.0f, 1.0f + pan);
    v->wait = wait;
}

static void MixSfx(float* out, unsigned int frames)
{
    unsigned r = gSfxRead.load(std::memory_order_relaxed);
    const unsigned w = gSfxWrite.load(std::memory_order_acquire);
    for (; r != w; r++) {
        const SfxCommand c = gSfxQueue[r & 63];
        StartVoice(c.sound, c.rate, c.gain, 0, c.pan);
        gDuckTo = std::max(gDuckTo, c.duck);
        gSfxStarted.fetch_add(1, std::memory_order_relaxed);
    }
    gSfxRead.store(r, std::memory_order_release);

    if (gMetroOn.load(std::memory_order_relaxed) && !gSfxData[SFX_CLICK].empty()) {
        const int64_t period = (int64_t)(kMetroPeriod * gPlayer.sampleRate);
        const double now = NowSeconds();
        for (unsigned int i = 0; i < frames; i++) {
            if (gMetroFrame++ % period != 0) continue;
            StartVoice(SFX_CLICK, 1.6f, 0.5f, (int)i);
            const int n = gMetroCount.load(std::memory_order_relaxed);
            gMetroTime[n & 63].store(now + (double)i / gPlayer.sampleRate);
            gMetroCount.store(n + 1, std::memory_order_release);
        }
    } else {
        gMetroFrame = 0;
    }

    // The song steps back for a moment under a drum, over a millisecond so it
    // does not click, and is back within a tenth of a second: the hit is felt
    // without having to be louder than everything else. `out` holds only the
    // song at this point.
    if (gDuckTo > 0.001f || gDuck > 0.001f) {
        const float in = 1.0f - std::exp(-1.0f / (0.001f * gPlayer.sampleRate)), back = std::exp(-1.0f / (0.035f * gPlayer.sampleRate));
        for (unsigned int i = 0; i < frames; i++) {
            gDuck += (gDuckTo - gDuck) * in;
            gDuckTo *= back;
            out[2 * i] *= 1.0f - gDuck;
            out[2 * i + 1] *= 1.0f - gDuck;
        }
    } else gDuck = gDuckTo = 0.0f;

    for (SfxVoice& v : gSfxVoices) {
        if (!v.data) continue;
        for (unsigned int i = 0; i < frames; i++) {
            if (v.wait > 0) { v.wait--; continue; }
            const int k = (int)v.pos;
            if (k + 1 >= v.length) { v.data = nullptr; break; }
            const float frac = (float)(v.pos - k);
            const float sample = v.data[k] + (v.data[k + 1] - v.data[k]) * frac;
            out[2 * i] += sample * v.left;
            out[2 * i + 1] += sample * v.right;
            v.pos += v.step;
        }
    }
}

static void FeedAudio(void* buffer, unsigned int frames)
{
    float* out = (float*)buffer;
    gAudioCallbacks.fetch_add(1, std::memory_order_relaxed);
    gAudioFrames.fetch_add(frames, std::memory_order_relaxed);
    if (gPlayer.playing.load(std::memory_order_relaxed) && gPlayer.mutex.try_lock()) {
        const int64_t pos = gPlayer.pos.load(std::memory_order_relaxed);
        StampLocked(pos);
        const int16_t* data = gPlayer.pcm.data;
        const int64_t total = gPlayer.frames;
        const float k = 0.9f / 32768.0f * gPlayer.gain.load(std::memory_order_relaxed);   // a little headroom for the effects on top
        const double rate = gPlayer.rate.load(std::memory_order_relaxed);
        unsigned int inSong = 0, loud = 0;
        int64_t next = pos + frames;
        if (rate == 1.0) {
            for (unsigned int i = 0; i < frames; i++) {
                const int64_t f = pos + i;
                if (f >= 0 && f < total) {
                    out[2 * i]     = data[2 * f] * k;
                    out[2 * i + 1] = data[2 * f + 1] * k;
                    inSong++;
                    loud += data[2 * f] > 300 || data[2 * f] < -300;
                } else {
                    out[2 * i] = out[2 * i + 1] = 0.0f;
                }
            }
        } else {   // slowed down for practice: read between samples (the song plays lower, like a slowed tape)
            double at = (double)pos + gPlayer.frac;
            for (unsigned int i = 0; i < frames; i++, at += rate) {
                const int64_t f = (int64_t)std::floor(at);
                const float w = (float)(at - (double)f);
                if (f >= 0 && f + 1 < total) {
                    out[2 * i]     = (data[2 * f] + (data[2 * f + 2] - data[2 * f]) * w) * k;
                    out[2 * i + 1] = (data[2 * f + 1] + (data[2 * f + 3] - data[2 * f + 1]) * w) * k;
                    inSong++;
                    loud += data[2 * f] > 300 || data[2 * f] < -300;
                } else {
                    out[2 * i] = out[2 * i + 1] = 0.0f;
                }
            }
            next = (int64_t)std::floor(at);
            gPlayer.frac = at - (double)next;
        }
        gPlayer.pos.store(next, std::memory_order_relaxed);
        gPlayer.mutex.unlock();
        gAudioSongFrames.fetch_add(inSong, std::memory_order_relaxed);
        gAudioLoudFrames.fetch_add(loud, std::memory_order_relaxed);
    } else {
        memset(out, 0, (size_t)frames * 2 * sizeof(float));
    }
    MixSfx(out, frames);
    // A loud song plus a few effects can pass full scale. Round the top off instead of clipping it flat:
    // untouched below 0.8, then easing towards 1.0.
    unsigned int limited = 0;
    for (unsigned int i = 0; i < frames * 2; i++) {
        const float v = out[i], mag = std::fabs(v);
        if (mag > 0.8f) {
            out[i] = std::copysign(0.8f + 0.2f * std::tanh((mag - 0.8f) * 5.0f), v);
            limited++;
        }
    }
    if (limited) gAudioLimited.fetch_add(limited, std::memory_order_relaxed);
}

// Where the audio thread is in the song right now, in seconds.
static bool AudioPosition(double& seconds)
{
    for (int tries = 0; tries < 8; tries++) {
        const uint32_t a = gPlayer.seq.load();
        if (a & 1) continue;
        const int64_t pos = gPlayer.stampPos.load();
        const double  at  = gPlayer.stampTime.load();
        if (gPlayer.seq.load() != a) continue;
        seconds = (double)pos / gPlayer.sampleRate + std::min(0.1, NowSeconds() - at) * gPlayer.rate.load();
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Game state
// ---------------------------------------------------------------------------

static State gState = ST_MENU;
static State gFrameState = ST_MENU; // state when the current frame began
static bool  gSim = false;          // screenshot mode: no audio device, fixed time step
static double gSimTime = 0.0;

// The guided walk: the built-in track with a chart written by hand, one part
// for each action and then all four together, with a line of advice on screen.
static bool gTutorial = false, gWantTutorial = false, gJobTutorial = false;

// A key press belongs to the screen that was showing when the frame began, so
// the Esc that pauses the game is not also read as "resume" by the pause menu.
// ---- Gamepad ----
// The first connected pad works alongside the keyboard. While playing, the
// d-pad and the face buttons are the four actions (left hand: hop and bat,
// right hand: swat and ring) and Start pauses. In menus the d-pad moves, the
// bottom face button accepts, and the right one or Start goes back.
static const int kPadA[4] = { GAMEPAD_BUTTON_LEFT_FACE_LEFT, GAMEPAD_BUTTON_LEFT_FACE_RIGHT, GAMEPAD_BUTTON_RIGHT_FACE_LEFT, GAMEPAD_BUTTON_RIGHT_FACE_RIGHT };
static const int kPadB[4] = { GAMEPAD_BUTTON_LEFT_FACE_DOWN, GAMEPAD_BUTTON_LEFT_FACE_UP, GAMEPAD_BUTTON_RIGHT_FACE_UP, GAMEPAD_BUTTON_RIGHT_FACE_DOWN };
static bool gLaneInput = false;   // true while the pad's buttons mean actions rather than menu moves

static bool PadLanePressed(int lane)
{
    return !gSim && IsGamepadAvailable(0) && (IsGamepadButtonPressed(0, kPadA[lane]) || IsGamepadButtonPressed(0, kPadB[lane]));
}
static bool PadLaneDown(int lane)
{
    return !gSim && IsGamepadAvailable(0) && (IsGamepadButtonDown(0, kPadA[lane]) || IsGamepadButtonDown(0, kPadB[lane]));
}
// Two Paws: left on the d-pad and the left shoulder for one paw, right on it, any face button and the right shoulder for the other.
static bool PadPawPressed(int side)
{
    static const int kLeft[] = { GAMEPAD_BUTTON_LEFT_FACE_LEFT, GAMEPAD_BUTTON_LEFT_FACE_DOWN, GAMEPAD_BUTTON_LEFT_FACE_UP, GAMEPAD_BUTTON_LEFT_TRIGGER_1, GAMEPAD_BUTTON_LEFT_TRIGGER_2 };
    static const int kRight[] = { GAMEPAD_BUTTON_LEFT_FACE_RIGHT, GAMEPAD_BUTTON_RIGHT_FACE_LEFT, GAMEPAD_BUTTON_RIGHT_FACE_RIGHT, GAMEPAD_BUTTON_RIGHT_FACE_UP,
                                  GAMEPAD_BUTTON_RIGHT_FACE_DOWN, GAMEPAD_BUTTON_RIGHT_TRIGGER_1, GAMEPAD_BUTTON_RIGHT_TRIGGER_2 };
    if (gSim || !IsGamepadAvailable(0)) return false;
    if (side < 0) { for (int b : kLeft) if (IsGamepadButtonPressed(0, b)) return true; }
    else for (int b : kRight) if (IsGamepadButtonPressed(0, b)) return true;
    return false;
}
static bool PadMenu(int key)
{
    if (gSim || !IsGamepadAvailable(0)) return false;
    if (key == KEY_ESCAPE && IsGamepadButtonPressed(0, GAMEPAD_BUTTON_MIDDLE_RIGHT)) return true;
    if (gLaneInput) return false;
    switch (key) {
        case KEY_ENTER:  return IsGamepadButtonPressed(0, GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
        case KEY_ESCAPE: return IsGamepadButtonPressed(0, GAMEPAD_BUTTON_RIGHT_FACE_RIGHT);
        case KEY_UP:     return IsGamepadButtonPressed(0, GAMEPAD_BUTTON_LEFT_FACE_UP);
        case KEY_DOWN:   return IsGamepadButtonPressed(0, GAMEPAD_BUTTON_LEFT_FACE_DOWN);
        case KEY_LEFT:   return IsGamepadButtonPressed(0, GAMEPAD_BUTTON_LEFT_FACE_LEFT);
        case KEY_RIGHT:  return IsGamepadButtonPressed(0, GAMEPAD_BUTTON_LEFT_FACE_RIGHT);
        default:         return false;
    }
}

static bool Key(int key) { return gState == gFrameState && (IsKeyPressed(key) || PadMenu(key)); }

// Queues a sound effect. `semitones` shifts its pitch; `gain` is relative to the sound's own level.
static void PlaySfx(int sound, float semitones = 0.0f, float gain = 1.0f, float pan = 0.0f, float duck = 0.0f)
{
    // Menus, milestones and the like sit under the song. The drums (the last
    // four) are meant to be felt: see PlayHit.
    static const float kLevel[SFX_COUNT] = { 0.7f, 0.6f, 0.55f, 0.5f, 0.18f, 0.3f, 0.35f, 0.35f, 0.5f, 0.22f, 0.15f, 0.13f, 3.9f, 3.6f, 2.9f, 3.5f };   // hop bat swat ring twinkle miss milestone click purr snap tap squeak don clap ka crash
    if (gSim || gCfg.sfx <= 0 || gSfxData[sound].empty()) return;
    const unsigned w = gSfxWrite.load(std::memory_order_relaxed);
    if (w - gSfxRead.load(std::memory_order_acquire) >= 64) return;
    gSfxQueue[w & 63] = SfxCommand{ sound, powf(2.0f, semitones / 12.0f), gain * kLevel[sound] * 0.24f * (gCfg.sfx / 10.0f), pan, duck };
    gSfxWrite.store(w + 1, std::memory_order_release);
}

// How loud the song itself is: the level of its fuller moments, against that
// of a typical modern track. Set when a song is loaded.
static float gSongLoud = 1.0f;
static float SongLoudness(const int16_t* pcm, uint64_t frames, int sampleRate)
{
    const uint64_t block = (uint64_t)std::max(1, sampleRate * 2 / 5);
    std::vector<float> level;
    for (uint64_t at = 0; at + block <= frames; at += block) {
        double sum = 0.0;
        for (uint64_t i = at; i < at + block; i += 4) { const double v = (pcm[2 * i] + pcm[2 * i + 1]) / 65536.0; sum += v * v; }
        level.push_back((float)std::sqrt(sum * 4.0 / (double)block));
    }
    if (level.empty()) return 1.0f;
    std::nth_element(level.begin(), level.begin() + level.size() * 4 / 5, level.end());
    return level[level.size() * 4 / 5] / 0.22f;
}

// How loud hits are, against the volume the player has chosen for them. They
// follow the song's own loudness and the music's volume, each part of the way:
// they hold their own in a dense drop and do not drown a quiet song.
static float HitLevel() { return powf(std::max(0.1f, gCfg.music / 10.0f), 0.35f) * std::clamp(powf(gSongLoud, 0.7f), 0.55f, 1.3f); }

// The sound of a hit, for one of the four actions: `touch` is how good it was.
static void PlayHit(int action, float touch, float semitones, float pan = 0.0f, bool tune = false)
{
    if (tune) {   // a note of the melody: the rim, a little higher the further right its key is, so it never fights the voice
        static const float kStep[4] = { -4.0f, -1.0f, 2.0f, 5.0f };
        if (gCfg.hitSet == 0) { const float level = touch * HitLevel(); PlaySfx(SFX_KA, kStep[action], level, pan, 0.2f * std::min(1.0f, level) * std::min(1.0f, gCfg.sfx / 7.0f)); return; }
        action = 2;
    }
    if (gCfg.hitSet == 0) {
        const float level = touch * HitLevel();
        PlaySfx(SFX_DON + action, 0.0f, level, pan, 0.34f * std::min(1.0f, level) * std::min(1.0f, gCfg.sfx / 7.0f) * (action == 0 || action == 3 ? 1.0f : 0.7f));
        return;
    }
    // The soft set: an instrument for each action, always on the same note of
    // the song's key, over a crisp snap tuned a little differently for each.
    static const float kSnapPitch[4] = { -4.0f, 0.0f, 5.0f, 2.0f };
    const float level = 2.0f * HitLevel();
    PlaySfx(SFX_HOP + action, semitones, level * touch, pan);
    PlaySfx(SFX_SNAP, kSnapPitch[action], level * (0.2f + 0.8f * touch), pan);
}

// A key pressed with nothing in reach. The drums answer all the same, only
// softer, the way a real one would; the soft set gives a muted tap.
static void PlayEmptyHit(int action, float pan = 0.0f)
{
    static const float kTapPitch[4] = { -5.0f, 0.0f, 4.0f, 7.0f };
    if (gCfg.hitSet == 0) PlayHit(action == 3 ? 2 : action, 0.42f, 0.0f, pan);
    else PlaySfx(SFX_TAP, kTapPitch[action], 1.5f, pan);
}

static SongAnalysis gSong;
static std::string  gSongName;
static std::string  gSongPath;            // library key of the loaded song
static int   gMenuSel = 0;
static float gUiDt = 1.0f / 60.0f;          // length of the current frame, for menu animations
// The song shelf scrolls on a spring: gShelfPos (in songs) chases gMenuSel and
// overshoots a little, and the selected song's card pops when it changes.
static float gShelfPos = 0.0f, gShelfVel = 0.0f, gShelfPop = 0.0f;
static int   gShelfShown = -1;
static bool  gNewBest = false;
static std::vector<float> gPathHeights;   // one sample every 0.5 s of song

static const Chart* gChart = nullptr;
static std::vector<uint8_t> gNoteState;   // 0 pending, 1..3 hit (judgement + 1), 4 missed
static std::vector<uint8_t> gNoteAction;
static std::vector<float>   gNoteWhen;    // song time at which the note was judged
static std::vector<float>   gNoteError;   // note time minus press time (positive = early); NaN until hit
static int   gHead = 0;                   // first note that is still pending
static int   gTail = 0;                   // first note that may still be on screen
static int   gScore = 0, gCombo = 0, gMaxCombo = 0, gCount[4] = {};
static float gScroll = kScrollBase;       // world units per second for this run
static double gLatency = kBaseLatency;
static double gClockBase = 0.0;           // song time = NowSeconds() - gClockBase - gLatency
static double gPausedAt = 0.0;
static float  gCountdown = 0.0f;
static bool   gRawKeys = false;           // raw input thread has delivered at least one event
static bool   gHeld[ACT_COUNT] = {};

static int   gJudgeKind = -1;
static float gJudgeAge = 9.0f, gComboPop = 0.0f;

// The cat's current move.
static int   gCatAction = -1;
static float gCatActionAge = 9.0f;

// ---- Two Paws ----
// A mode with two buttons. The cat sits on a flying cushion, facing the player,
// and toys roll in from both sides: the left hand's keys are its paw on the left
// of the screen, the right hand's the one on the right. The twist is the toy
// mouse: hit it and it leaps over the cat, to be hit again by the other paw one
// beat later. In the chart the left paw is ACT_BAT and the right one ACT_SWAT, so
// they keep those actions' keys and colours. It is chosen on the song screen, pays
// like a walk and keeps its own records; the lesson is always a walk.
static bool  gPaws = false;                   // the song being played is played this way
static const float kPawsScroll   = 1.1f;      // the cushion drifts: world units per second
static const float kPawSpeed[DIFF_COUNT] = { 3.1f, 3.4f, 3.8f };   // how fast toys roll in, at speed 1.0: slower where there are fewer of them
static const float kPawReach     = 1.12f;     // how far to each side of the cat they are hit
static const float kRallyHeight  = 2.45f;     // how high the mouse flies over the cat in half a second
static const float kPawPan       = 0.35f;     // how far to its side each paw sounds
static const float kCushionLift  = 0.24f;
static const float kPawTime      = 0.30f;     // length of a swipe
static std::vector<int> gPawPrev, gPawNext;   // per note: the mouse's hit before and after this one, or -1
static std::vector<uint8_t> gPawSound;        // per note: the action its sound in the song would ask for on a walk, which picks its instrument
static bool  gRallyClean = false;             // nothing swiped at for nothing since the mouse was first hit
static int   gRallyShown = 0;                 // hits in the rally just finished, for the word on screen
static float gRallyAge = 9.0f, gPawOops = 9.0f;   // since then, and since a swipe with the wrong paw
static float gPawAge[2] = { 9.0f, 9.0f };     // since each paw last swiped: left, right
static float gPawLook = 0.0f;                 // where the cat looks: -1 left, 1 right
static float gPawReady[2] = { 0.0f, 0.0f };   // a paw lifts a little when its toy is about to arrive
static float gPawUp = 0.0f;                   // the cat's head follows the mouse over it
static float gPawArrive = 0.0f;               // how far above its place the cushion still is, as it comes down at the start
static bool  PawsShown();                     // the cat is on its cushion: while playing, and on the results after

static bool  gPawNear = true;   // which front paw swipes next: they take turns
static bool  gHopToo = false;   // two at once with a hop: the cat jumps while doing the other thing
static void CatDo(int action)
{
    if (gPaws && action == ACT_BAT) gPawAge[0] = 0.0f;
    if (gPaws && action == ACT_SWAT) gPawAge[1] = 0.0f;
    if (action == ACT_BAT || action == ACT_SWAT) gPawNear = !gPawNear;
    gHopToo = action != ACT_HOP && action != ACT_STUMBLE && gCatAction == ACT_HOP && gCatActionAge < 0.03f;
    gCatAction = action;
    gCatActionAge = 0.0f;
}

// The swipe of a paw leaves a short bright arc behind it for a moment.
struct Swoosh { Vector3 inner[10], outer[10]; int count = 0; float alpha = 0.0f; };
static Swoosh gSwoosh;
static double gSongNow = 0.0;   // song time of the frame being drawn

// End-to-end test (--robot): a thread presses real keys, the game logs what it measured.
// The hit sounds are written in C; songs in another key move them to it, so
// the notes a streak plays fit the music.
static int   gKeyShift = 0;
static const char* kKeyName[2][12] = {
    { "C major", "C# major", "D major", "E flat major", "E major", "F major", "F# major", "G major", "A flat major", "A major", "B flat major", "B major" },
    { "C minor", "C# minor", "D minor", "E flat minor", "E minor", "F minor", "F# minor", "G minor", "G# minor", "A minor", "B flat minor", "B minor" },
};
static float HitPitch(float semitones) { return semitones + (float)gKeyShift; }

// Timing feedback: the last few hits, early or late.
struct HitMark { float error, at; };   // note time minus press time (positive = early), and when it happened
static HitMark gHitMarks[16];
static int     gNextHitMark = 0;
static float   gLastError = 0.0f;

// Catnip time: a gauge fills with good hits; full, it gives eight bars of
// double points and an even livelier world.
static float  gCatnip = 0.0f;           // 0..1
static double gCatnipUntil = -kLeadIn;  // song time it lasts until
static float  gCatnipStart = -9.0f;     // when it began (animation time), for the banner
static int    gCatnipCount = 0;
static bool   CatnipOn(double t) { return t < gCatnipUntil; }

static FILE* gLog = nullptr;
static std::atomic<int> gRobotBackTo{ -1 };   // set when the lesson rewinds: the note the robot should go back to
static std::vector<float> gRobotPlan;   // per note: how late the robot means to be, in seconds; NaN = miss it on purpose
static std::vector<float> gRobotDid;    // per note: how late it really was when it handed the key to the system
static double gHitErrorSum = 0.0, gHitErrorMax = 0.0;   // difference between meant and measured timing
static int    gHitErrorCount = 0;

// Happiness. Every hit adds to the streak and a miss empties it; `gJoy` eases
// towards a 0..1 value derived from it and drives everything festive: the
// cat's mood, flowers, lights, how much the world dances.
static float gStreak = 0.0f;
static float gJoy = 0.0f;
static float gJoyKick = 0.0f;        // jumps to 1 on every perfect hit, then decays
static float gEndJoy = 0.0f;         // mood on the results screen
static int   gMilestone = 0;
static float gMilestoneAge = 9.0f;
static float gHeartTimer = 0.0f, gStarTimer = 0.0f, gBloomMark = 0.0f;
static float gPreview = 0.0f;         // 0..1: how far the camera has moved in for the wardrobe
static float gSongsView = 0.0f;       // 0..1: how far the camera has turned to the cat sitting beside the song list

// Loading runs on a worker thread so the world keeps moving.
struct LoadJob {
    std::thread thread;
    std::atomic<int> stage{ 0 };   // 0 idle, 1 decoding, 2 analyzing, 3 finished
    bool ok = false;
    std::string error, name, path, note;
    Pcm pcm;
    int sampleRate = 0;
    float loud = 1.0f;   // see SongLoudness
    SongAnalysis song;
    std::vector<std::string> walk;          // songs of a long walk; empty for a single song
    std::vector<double> segStart;           // results for a long walk
    std::vector<std::string> segName;
};
static LoadJob gJob;

// The lobby (the menus) plays one of your songs: a random one when the game
// starts, then whichever is chosen in the song list. It is loaded "quietly"
// through the same job, without leaving the screen, and once it is in, picking
// that song starts the walk at once.
static bool        gJobQuiet = false;     // the load running now is lobby music
static std::string gLobbyWant;            // library key of the song the lobby should play
static std::string gLobbyFailed;          // a song that could not be loaded, so it is not tried again
static float       gLobbyWantAt = -9.0f;  // when gLobbyWant last changed (scene time)
static float       gLobbyGain = 0.0f;     // fades the lobby music in and out
static bool        gLobbyPlaying = false; // lobby music is running
static bool        gLobbyLive = false;    // ...and this frame the scene follows it
static double      gLobbyFrom = 0.0;      // where the lobby music starts and loops back to
static float       gNowPlayingAt = -99.0f; // when the lobby started a song (scene time), for the "now playing" card
static std::string gNowPlayingName;
// A walk picked while the lobby was still loading its music waits for that load to finish.
static struct { bool on = false, walk = false, demo = false, tutorial = false; std::string path, name; } gPending;

// Smoothed music levels and scene state.
struct Scene {
    float bass = 0, mid = 0, high = 0, beat = 0;
    int   envIndex = -1;
    float day = 0.1f;        // 0 afternoon .. 1 night
    float idleX = 0;         // where the cat is when no song is running
    float worldX = 0;        // where the cat is this frame
    float camY = 0.5f;
    float time = 0;          // seconds of animation time
    float wag = 0;           // tail phase; runs faster when the cat is happy
    float glow[ACT_COUNT] = {};
};
static Scene gScene;

enum SparkKind { SPARK_SHARD, SPARK_STAR, SPARK_HEART, SPARK_PUFF };
struct Spark { Vector3 pos, vel, col; float life, span, size, gravity; int kind; };
const int kSparkCount = 192;
static Spark gSparks[kSparkCount];
static int   gNextSpark = 0;

// Rings of light: flat ones spread on the path, upright ones burst towards the
// camera. A negative age is a delay before the ring appears.
struct Ring { Vector3 pos; float age, life, size; Vector3 col; bool upright; };
const int kRingCount = 24;
static Ring gRings[kRingCount];
static int  gNextRing = 0;

// A hit seen from the screen's point of view: a burst of streaks, drawn in 2D.
struct Impact { Vector3 pos; float age = 9.0f; int action = 0, judge = 0; };
const int kImpactCount = 8;
static Impact gImpacts[kImpactCount];
static int    gNextImpact = 0;
static Vector3 gEdgeColour = { 1, 1, 1 };   // the screen's edges glow in the colour of the last hit
static float   gEdgePower = 0.0f;

// The camera sits on springs. Every hit kicks it in a way that suits the
// action, and it settles again within about a quarter of a second.
struct CameraRig {
    float x = 0, y = 0, roll = 0, zoom = 0;         // offsets from the resting camera (units, units, radians, degrees)
    float vx = 0, vy = 0, vroll = 0, vzoom = 0;
    int   flip = 1;                                  // alternates so rolls go left, right, left
};
static CameraRig gRig;
static float gRigMax[4] = { 0, 0, 0, 0 };   // the furthest the camera was pushed (x, y, roll, zoom); reported by the end-to-end test

// How much the camera and the screen are allowed to move: a setting, for people who prefer it calmer.
static float MotionScale() { return gCfg.motion >= 2 ? 1.0f : gCfg.motion == 1 ? 0.45f : 0.0f; }

static void KickCamera(float x, float y, float roll, float zoom)
{
    const float m = MotionScale();
    gRig.vx += x * m; gRig.vy += y * m; gRig.vroll += roll * m; gRig.vzoom += zoom * m;
}

// Flowers that bloom because of how you are playing.
struct Bloom { float x, z, born; int tint; float size; };
const int kBloomCount = 160;
static Bloom gBlooms[kBloomCount];
static int   gNextBloom = 0;
static uint32_t gFxSeed = 0x1234567u;

static float Rand01()
{
    gFxSeed = gFxSeed * 1664525u + 1013904223u;
    return (float)(gFxSeed >> 8) * (1.0f / 16777216.0f);
}

static uint32_t Hash(int a, int b)
{
    uint32_t h = (uint32_t)a * 0x9E3779B1u ^ ((uint32_t)b + 0x7F4A7C15u) * 0x85EBCA77u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}
static float Hash01(int a, int b) { return (float)(Hash(a, b) >> 8) * (1.0f / 16777216.0f); }

// ---------------------------------------------------------------------------
// Low-poly renderer
// ---------------------------------------------------------------------------
// Shapes are plain triangle lists with one colour per face. Lighting and fog
// are computed per triangle on the CPU and baked into the vertex colour, so
// everything draws through raylib's default shader in a handful of batches.
// The frame is rendered into a small canvas and scaled up by a whole number
// of pixels.

struct Tri { Vector3 a, b, c, col; };
typedef std::vector<Tri> Shape;

static Vector3 Rgb(int r, int g, int b) { return Vector3{ r / 255.0f, g / 255.0f, b / 255.0f }; }
static Vector3 Mix(Vector3 a, Vector3 b, float t) { return Vector3Lerp(a, b, t); }

static Color ToColor(Vector3 v, float alpha = 1.0f)
{
    return Color{ (unsigned char)(std::clamp(v.x, 0.0f, 1.0f) * 255.0f), (unsigned char)(std::clamp(v.y, 0.0f, 1.0f) * 255.0f),
                  (unsigned char)(std::clamp(v.z, 0.0f, 1.0f) * 255.0f), (unsigned char)(std::clamp(alpha, 0.0f, 1.0f) * 255.0f) };
}

// Makes every triangle added since `from` face away from `center`.
static void Orient(Shape& s, size_t from, Vector3 center)
{
    for (size_t i = from; i < s.size(); i++) {
        Tri& t = s[i];
        const Vector3 n = Vector3CrossProduct(Vector3Subtract(t.b, t.a), Vector3Subtract(t.c, t.a));
        const Vector3 mid = Vector3Scale(Vector3Add(Vector3Add(t.a, t.b), t.c), 1.0f / 3.0f);
        if (Vector3DotProduct(n, Vector3Subtract(mid, center)) < 0.0f) std::swap(t.b, t.c);
    }
}

static void AddBox(Shape& s, Vector3 c, Vector3 h, Vector3 col)
{
    const size_t from = s.size();
    Vector3 v[8];
    for (int i = 0; i < 8; i++)
        v[i] = Vector3{ c.x + ((i & 1) ? h.x : -h.x), c.y + ((i & 2) ? h.y : -h.y), c.z + ((i & 4) ? h.z : -h.z) };
    static const int f[6][4] = { { 0, 1, 3, 2 }, { 4, 6, 7, 5 }, { 0, 4, 5, 1 }, { 2, 3, 7, 6 }, { 0, 2, 6, 4 }, { 1, 5, 7, 3 } };
    for (int i = 0; i < 6; i++) {
        s.push_back({ v[f[i][0]], v[f[i][1]], v[f[i][2]], col });
        s.push_back({ v[f[i][0]], v[f[i][2]], v[f[i][3]], col });
    }
    Orient(s, from, c);
}

// A pyramid or cone standing on `base`.
static void AddCone(Shape& s, Vector3 base, float radius, float height, int sides, Vector3 col, float turn = 0.0f)
{
    const size_t from = s.size();
    const Vector3 apex = { base.x, base.y + height, base.z };
    for (int i = 0; i < sides; i++) {
        const float a0 = turn + 2 * kPi * i / sides, a1 = turn + 2 * kPi * (i + 1) / sides;
        const Vector3 p0 = { base.x + cosf(a0) * radius, base.y, base.z + sinf(a0) * radius };
        const Vector3 p1 = { base.x + cosf(a1) * radius, base.y, base.z + sinf(a1) * radius };
        s.push_back({ p0, p1, apex, col });
        s.push_back({ base, p1, p0, col });
    }
    Orient(s, from, Vector3{ base.x, base.y + height * 0.3f, base.z });
}

// A cylinder standing on `base`; `capCol` colours the two ends.
static void AddCylinder(Shape& s, Vector3 base, float radius, float height, int sides, Vector3 col, Vector3 capCol)
{
    const size_t from = s.size();
    const Vector3 top = { base.x, base.y + height, base.z };
    for (int i = 0; i < sides; i++) {
        const float a0 = 2 * kPi * i / sides, a1 = 2 * kPi * (i + 1) / sides;
        const Vector3 d0 = { cosf(a0) * radius, 0, sinf(a0) * radius }, d1 = { cosf(a1) * radius, 0, sinf(a1) * radius };
        const Vector3 b0 = Vector3Add(base, d0), b1 = Vector3Add(base, d1), t0 = Vector3Add(top, d0), t1 = Vector3Add(top, d1);
        s.push_back({ b0, b1, t1, col });
        s.push_back({ b0, t1, t0, col });
        s.push_back({ base, b1, b0, capCol });
        s.push_back({ top, t0, t1, capCol });
    }
    Orient(s, from, Vector3{ base.x, base.y + height * 0.5f, base.z });
}

// A faceted ball (icosahedron) stretched to `radii`.
static void AddBlob(Shape& s, Vector3 c, Vector3 radii, Vector3 col)
{
    static const float t = 1.618034f;
    static const float v[12][3] = { { -1, t, 0 }, { 1, t, 0 }, { -1, -t, 0 }, { 1, -t, 0 }, { 0, -1, t }, { 0, 1, t },
                                    { 0, -1, -t }, { 0, 1, -t }, { t, 0, -1 }, { t, 0, 1 }, { -t, 0, -1 }, { -t, 0, 1 } };
    static const int f[20][3] = { { 0, 11, 5 }, { 0, 5, 1 }, { 0, 1, 7 }, { 0, 7, 10 }, { 0, 10, 11 }, { 1, 5, 9 }, { 5, 11, 4 },
                                  { 11, 10, 2 }, { 10, 7, 6 }, { 7, 1, 8 }, { 3, 9, 4 }, { 3, 4, 2 }, { 3, 2, 6 }, { 3, 6, 8 },
                                  { 3, 8, 9 }, { 4, 9, 5 }, { 2, 4, 11 }, { 6, 2, 10 }, { 8, 6, 7 }, { 9, 8, 1 } };
    const size_t from = s.size();
    const float inv = 1.0f / sqrtf(1.0f + t * t);
    Vector3 p[12];
    for (int i = 0; i < 12; i++)
        p[i] = Vector3{ c.x + v[i][0] * inv * radii.x, c.y + v[i][1] * inv * radii.y, c.z + v[i][2] * inv * radii.z };
    for (int i = 0; i < 20; i++) s.push_back({ p[f[i][0]], p[f[i][1]], p[f[i][2]], col });
    Orient(s, from, c);
}

// A square beam from `a` to `b`.
static void AddBeam(Shape& s, Vector3 a, Vector3 b, float half, Vector3 col)
{
    const size_t from = s.size();
    const Vector3 d = Vector3Normalize(Vector3Subtract(b, a));
    const Vector3 ref = fabsf(d.x) < 0.9f ? Vector3{ 1, 0, 0 } : Vector3{ 0, 0, 1 };
    const Vector3 u = Vector3Scale(Vector3Normalize(Vector3CrossProduct(d, ref)), half);
    const Vector3 v = Vector3Scale(Vector3Normalize(Vector3CrossProduct(d, u)), half);
    Vector3 c[8];
    for (int i = 0; i < 8; i++) {
        const Vector3 end = (i & 4) ? b : a;
        c[i] = Vector3Add(end, Vector3Add(Vector3Scale(u, (i & 1) ? 1.0f : -1.0f), Vector3Scale(v, (i & 2) ? 1.0f : -1.0f)));
    }
    static const int f[6][4] = { { 0, 1, 3, 2 }, { 4, 6, 7, 5 }, { 0, 4, 5, 1 }, { 2, 3, 7, 6 }, { 0, 2, 6, 4 }, { 1, 5, 7, 3 } };
    for (int i = 0; i < 6; i++) {
        s.push_back({ c[f[i][0]], c[f[i][1]], c[f[i][2]], col });
        s.push_back({ c[f[i][0]], c[f[i][2]], c[f[i][3]], col });
    }
    Orient(s, from, Vector3Scale(Vector3Add(a, b), 0.5f));
}

// One cross-section of a lofted shape: an ellipse around `c`.
struct LoftRing { Vector3 c; float ru, rv; };

// Skins a row of rings into a closed surface. `u` and `v` are the axes each
// ring is drawn in. `colour(span, side, lift)` picks the colour of each quad;
// lift runs from -1 on the -v side to 1 on the +v side.
template <class Colour>
static void AddLoft(Shape& s, const LoftRing* rings, int count, int sides, Vector3 u, Vector3 v, Colour colour)
{
    auto point = [&](const LoftRing& r, float a) {
        return Vector3Add(r.c, Vector3Add(Vector3Scale(u, r.ru * cosf(a)), Vector3Scale(v, r.rv * sinf(a))));
    };
    auto face = [&](Vector3 a, Vector3 b, Vector3 c, Vector3 inside, Vector3 col) {   // wound to face away from `inside`
        const Vector3 n = Vector3CrossProduct(Vector3Subtract(b, a), Vector3Subtract(c, a));
        const Vector3 mid = Vector3Scale(Vector3Add(Vector3Add(a, b), c), 1.0f / 3.0f);
        if (Vector3DotProduct(n, Vector3Subtract(mid, inside)) < 0.0f) std::swap(b, c);
        s.push_back({ a, b, c, col });
    };
    for (int i = 0; i + 1 < count; i++) {
        const Vector3 axis = Vector3Lerp(rings[i].c, rings[i + 1].c, 0.5f);
        for (int k = 0; k < sides; k++) {
            const float a0 = 2 * kPi * k / sides, a1 = 2 * kPi * (k + 1) / sides;
            const Vector3 col = colour(i, k, sinf((a0 + a1) * 0.5f));
            const Vector3 p00 = point(rings[i], a0), p01 = point(rings[i], a1), p10 = point(rings[i + 1], a0), p11 = point(rings[i + 1], a1);
            face(p00, p10, p11, axis, col);
            face(p00, p11, p01, axis, col);
        }
    }
    for (int end = 0; end < 2; end++) {   // caps
        const LoftRing& r = rings[end ? count - 1 : 0];
        const Vector3 inside = rings[end ? count - 2 : 1].c;
        for (int k = 0; k < sides; k++) {
            const float a0 = 2 * kPi * k / sides, a1 = 2 * kPi * (k + 1) / sides;
            face(r.c, point(r, a0), point(r, a1), inside, colour(end ? count - 2 : 0, k, sinf((a0 + a1) * 0.5f)));
        }
    }
}

static void AddShape(Shape& dst, const Shape& src, Matrix m)
{
    for (const Tri& t : src)
        dst.push_back({ Vector3Transform(t.a, m), Vector3Transform(t.b, m), Vector3Transform(t.c, m), t.col });
}

// Colours of the world at one time of day. Everything is 0..1.
struct Palette {
    Vector3 skyTop, skyBottom, sun, ambient, grass, path;
    float stars, lamps;
};

struct Lighting {
    Vector3 camera, lightDir, sun, ambient, fog;
    float fogStart = 16.0f, fogEnd = 40.0f, saturation = 1.0f;
};
static Lighting gLight;
static Palette  gPalette;
static Vector3  gShadeGrass = { 1, 1, 1 }, gShadePath = { 1, 1, 1 };   // how the time of day darkens the ground

// Emits one lit, fogged triangle. `glow` 1 ignores lighting (lamps, sparks).
static void EmitTri(Vector3 a, Vector3 b, Vector3 c, Vector3 col, float glow = 0.0f, float alpha = 1.0f)
{
    const Vector3 n = Vector3Normalize(Vector3CrossProduct(Vector3Subtract(b, a), Vector3Subtract(c, a)));
    const float ndl = std::max(0.0f, Vector3DotProduct(n, gLight.lightDir));
    const float sky = 0.72f + 0.28f * n.y + 0.16f * std::max(0.0f, -n.y);   // sky from above, a little bounce from the ground
    float r = col.x * (gLight.ambient.x * sky + gLight.sun.x * ndl * 0.72f);
    float g = col.y * (gLight.ambient.y * sky + gLight.sun.y * ndl * 0.72f);
    float bl = col.z * (gLight.ambient.z * sky + gLight.sun.z * ndl * 0.72f);
    r += (col.x - r) * glow; g += (col.y - g) * glow; bl += (col.z - bl) * glow;
    const float lum = 0.3f * r + 0.59f * g + 0.11f * bl;
    r = lum + (r - lum) * gLight.saturation; g = lum + (g - lum) * gLight.saturation; bl = lum + (bl - lum) * gLight.saturation;

    const float dx = (a.x + b.x + c.x) / 3.0f - gLight.camera.x, dy = (a.y + b.y + c.y) / 3.0f - gLight.camera.y,
                dz = (a.z + b.z + c.z) / 3.0f - gLight.camera.z;
    float fog = (sqrtf(dx * dx + dy * dy + dz * dz) - gLight.fogStart) / (gLight.fogEnd - gLight.fogStart);
    fog = std::clamp(fog, 0.0f, 1.0f) * (1.0f - 0.6f * glow);
    r += (gLight.fog.x - r) * fog; g += (gLight.fog.y - g) * fog; bl += (gLight.fog.z - bl) * fog;

    const Color out = ToColor(Vector3{ r, g, bl }, alpha);
    rlColor4ub(out.r, out.g, out.b, out.a);
    rlVertex3f(a.x, a.y, a.z);
    rlVertex3f(b.x, b.y, b.z);
    rlVertex3f(c.x, c.y, c.z);
}

static void DrawShape(const Shape& s, const Matrix& m, Vector3 tint = Vector3{ 1, 1, 1 }, float glow = 0.0f, float alpha = 1.0f)
{
    for (const Tri& t : s)
        EmitTri(Vector3Transform(t.a, m), Vector3Transform(t.b, m), Vector3Transform(t.c, m),
                Vector3Multiply(t.col, tint), glow, alpha);
}

// Scale, then rotate about Z, then move: enough for nearly everything here.
static Matrix Place(Vector3 pos, float scale = 1.0f, float rotZ = 0.0f, float scaleY = 1.0f)
{
    Matrix m = MatrixScale(scale, scale * scaleY, scale);
    if (rotZ != 0.0f) m = MatrixMultiply(m, MatrixRotateZ(rotZ));
    return MatrixMultiply(m, MatrixTranslate(pos.x, pos.y, pos.z));
}

// Canvas: the low-resolution frame everything is drawn into.
static RenderTexture2D gCanvas = {};
static int gVW = 640, gVH = 360, gPixel = 2;

static void UpdateCanvas()
{
    const int w = std::max(1, GetScreenWidth()), h = std::max(1, GetScreenHeight());
    gPixel = std::max(1, std::min(h / 340, w / 480));   // the canvas is at least 480 x 340, so every panel fits
    const int vw = (w + gPixel - 1) / gPixel, vh = (h + gPixel - 1) / gPixel;
    if (gCanvas.id != 0 && vw == gVW && vh == gVH) return;
    if (gCanvas.id != 0) UnloadRenderTexture(gCanvas);
    gCanvas = LoadRenderTexture(vw, vh);
    SetTextureFilter(gCanvas.texture, TEXTURE_FILTER_POINT);
    gVW = vw;
    gVH = vh;
}

// ---------------------------------------------------------------------------
// Shapes
// ---------------------------------------------------------------------------

static Shape sCatCheeks, sCatSmile;   // apart from the head: seen from the front the cheeks look like raised fists; and eyes smiled shut
static Shape sCatBody, sCatHead, sCatEyes, sCatThigh[2], sCatShin[2], sCatTail[5];   // [0] front leg, [1] hind leg; rebuilt by BuildCat
static Shape sCatHat, sCatNeck, sCatBack, sCatWing;                                   // what it is wearing
static Shape sYarnRight, sMouse, sCushion;   // Two Paws: the right paw's yarn, the toy mouse, what the cat sits on
static Shape sLog, sYarn, sWing, sButterflyBody, sBellStalk, sBell;
static Shape sTrunk, sCrown, sPine, sBush, sRock, sFlower, sMushroom, sHouse, sWindows, sLampPost, sLamp;
static Shape sSpark, sShadow, sHalo, sStar, sHeart, sRing, sRingUp, sCatBlush;
static Shape sRoof, sSnowCap, sSnowman, sPumpkin, sStump, sLeafPile, sHay, sStoneLantern, sLanternGlow, sBamboo, sGate;
static Shape sPalmTrunk, sPalmLeaves, sUmbrella, sShell, sCastle, sBoat;
static Shape sPoplar, sTuft, sWindmill, sBlades, sFence, sScarecrow, sBarn, sCrop, sReed, sDuck, sLily, sBridge;
static Shape sLanternPole, sPaperLantern, sStall, sKoi, sIgloo, sLighthouse, sLighthouseLamp, sPier, sCrate, sBarrel, sSeaStack, sCrab;

static const Vector3 kActionColor[ACT_COUNT] = { { 0.93f, 0.62f, 0.33f }, { 0.95f, 0.45f, 0.56f }, { 0.45f, 0.78f, 0.95f }, { 0.98f, 0.84f, 0.36f } };

static void BuildShapes()
{
    const Vector3 cream = Rgb(255, 244, 226), ink = Rgb(52, 40, 52);

    // Things on the path.
    {
        Shape log;
        AddCylinder(log, { 0, -0.85f, 0 }, 0.21f, 1.7f, 6, Rgb(150, 100, 70), Rgb(226, 190, 140));
        AddShape(sLog, log, MatrixMultiply(MatrixRotateX(kPi / 2), MatrixTranslate(0, 0.21f, 0)));
        AddBlob(sLog, { 0.02f, 0.42f, 0.35f }, { 0.1f, 0.06f, 0.1f }, Rgb(130, 190, 110));
    }
    AddBlob(sYarn, { 0, 0, 0 }, { 0.25f, 0.25f, 0.25f }, Rgb(242, 115, 143));
    AddBox(sYarn, { 0, 0.02f, 0 }, { 0.262f, 0.03f, 0.1f }, Rgb(255, 170, 185));
    AddBox(sYarn, { -0.3f, -0.22f, 0.1f }, { 0.16f, 0.015f, 0.02f }, Rgb(255, 170, 185));

    AddBlob(sYarnRight, { 0, 0, 0 }, { 0.25f, 0.25f, 0.25f }, Rgb(96, 184, 232));
    AddBox(sYarnRight, { 0, 0.02f, 0 }, { 0.262f, 0.03f, 0.1f }, Rgb(190, 230, 250));
    AddBox(sYarnRight, { -0.3f, -0.22f, 0.1f }, { 0.16f, 0.015f, 0.02f }, Rgb(190, 230, 250));
    {   // The toy mouse looks along +x. Mint with big pink ears, so it is never taken for yarn.
        const Vector3 felt = Rgb(150, 226, 176), pink = Rgb(255, 176, 196);
        AddBlob(sMouse, { -0.04f, 0, 0 }, { 0.32f, 0.22f, 0.22f }, felt);
        AddBlob(sMouse, { 0.24f, -0.03f, 0 }, { 0.16f, 0.13f, 0.14f }, felt);
        AddBlob(sMouse, { 0.40f, -0.02f, 0 }, { 0.045f, 0.045f, 0.045f }, pink);
        for (int side = -1; side <= 1; side += 2) {
            AddBlob(sMouse, { 0.12f, 0.23f, side * 0.15f }, { 0.05f, 0.14f, 0.12f }, pink);
            AddBlob(sMouse, { 0.29f, 0.06f, side * 0.11f }, { 0.035f, 0.045f, 0.035f }, ink);
        }
        AddBeam(sMouse, { -0.34f, -0.04f, 0 }, { -0.52f, 0.04f, 0 }, 0.022f, pink);
        AddBeam(sMouse, { -0.52f, 0.04f, 0 }, { -0.64f, 0.18f, 0 }, 0.018f, pink);
    }
    AddBlob(sCushion, { 0, 0, 0 }, { 0.82f, 0.15f, 0.62f }, Rgb(178, 146, 226));
    AddBlob(sCushion, { 0, -0.02f, 0 }, { 0.90f, 0.05f, 0.70f }, Rgb(255, 226, 150));
    for (int i = 0; i < 4; i++) AddBlob(sCushion, { (i & 1) ? 0.78f : -0.78f, -0.03f, (i & 2) ? 0.42f : -0.42f }, { 0.07f, 0.07f, 0.07f }, Rgb(255, 206, 110));

    sWing.push_back({ { 0, 0, 0 }, { 0.34f, 0.28f, 0 }, { 0.30f, -0.02f, 0 }, Rgb(172, 227, 247) });   // right wing, facing the camera; tinted when drawn
    sWing.push_back({ { 0, 0, 0 }, { 0.30f, -0.02f, 0 }, { 0.20f, -0.22f, 0 }, Rgb(255, 255, 255) });
    AddBox(sButterflyBody, { 0, 0.02f, 0 }, { 0.025f, 0.13f, 0.025f }, ink);

    {   // The stalk grows beside the path and bends over it.
        const Vector3 stem = Rgb(104, 158, 96), leaf = Rgb(132, 190, 110);
        const Vector3 pts[5] = { { 0, 0, -1.05f }, { 0.03f, 1.25f, -1.02f }, { 0, 2.1f, -0.8f }, { 0, 2.46f, -0.4f }, { 0, 2.42f, 0.0f } };
        for (int i = 0; i < 4; i++) AddBeam(sBellStalk, pts[i], pts[i + 1], 0.04f - 0.007f * i, stem);
        AddBlob(sBellStalk, { 0.2f, 0.55f, -1.02f }, { 0.24f, 0.05f, 0.11f }, leaf);
        AddBlob(sBellStalk, { -0.18f, 0.9f, -1.02f }, { 0.2f, 0.045f, 0.1f }, leaf);
    }
    AddBox(sBell, { 0, -0.2f, 0 }, { 0.014f, 0.2f, 0.014f }, Rgb(104, 158, 96));         // hangs from its pivot
    AddCone(sBell, { 0, -0.78f, 0 }, 0.23f, 0.4f, 6, Rgb(250, 214, 92));
    AddBlob(sBell, { 0, -0.82f, 0 }, { 0.06f, 0.06f, 0.06f }, Rgb(190, 140, 60));
    AddBlob(sBell, { 0, -0.39f, 0 }, { 0.09f, 0.06f, 0.09f }, Rgb(104, 158, 96));

    // Scenery. Crowns and flowers are near white so each instance can be tinted.
    AddBox(sTrunk, { 0, 0.4f, 0 }, { 0.11f, 0.42f, 0.11f }, Rgb(126, 92, 76));
    AddBlob(sCrown, { 0, 1.3f, 0 }, { 0.78f, 0.7f, 0.78f }, Rgb(255, 255, 255));
    AddBlob(sCrown, { 0.35f, 1.0f, 0.2f }, { 0.45f, 0.4f, 0.45f }, Rgb(236, 236, 236));
    for (int i = 0; i < 3; i++) AddCone(sPine, { 0, 0.5f + i * 0.55f, 0 }, 0.75f - i * 0.18f, 0.9f, 6, Rgb(255 - i * 12, 255 - i * 12, 255 - i * 12), i * 0.5f);
    AddBlob(sBush, { 0, 0.22f, 0 }, { 0.45f, 0.32f, 0.4f }, Rgb(255, 255, 255));
    AddBlob(sRock, { 0, 0.12f, 0 }, { 0.3f, 0.2f, 0.25f }, Rgb(160, 156, 170));
    AddBox(sFlower, { 0, 0.12f, 0 }, { 0.012f, 0.12f, 0.012f }, Rgb(110, 160, 96));
    AddBlob(sFlower, { 0, 0.27f, 0 }, { 0.085f, 0.06f, 0.085f }, Rgb(255, 255, 255));
    AddBox(sMushroom, { 0, 0.09f, 0 }, { 0.04f, 0.09f, 0.04f }, cream);
    AddCone(sMushroom, { 0, 0.16f, 0 }, 0.15f, 0.14f, 6, Rgb(226, 96, 86));

    AddBox(sHouse, { 0, 0.6f, 0 }, { 0.95f, 0.6f, 0.75f }, Rgb(244, 226, 198));
    AddCone(sRoof, { 0, 1.2f, 0 }, 1.45f, 0.85f, 4, Rgb(255, 255, 255), kPi / 4);   // tinted per place: tiles, or snow
    AddBox(sHouse, { 0.5f, 1.65f, -0.2f }, { 0.12f, 0.3f, 0.12f }, Rgb(168, 130, 120));
    AddBox(sHouse, { -0.45f, 0.36f, 0.76f }, { 0.16f, 0.36f, 0.02f }, Rgb(140, 96, 76));
    AddBox(sWindows, { 0.3f, 0.7f, 0.76f }, { 0.2f, 0.17f, 0.02f }, Rgb(255, 222, 140));
    AddBox(sLampPost, { 0, 0.7f, 0 }, { 0.04f, 0.7f, 0.04f }, Rgb(88, 76, 96));
    AddBox(sLamp, { 0, 1.5f, 0 }, { 0.1f, 0.12f, 0.1f }, Rgb(255, 226, 150));

    sSpark.push_back({ { 0, 0.5f, 0 }, { -0.4f, -0.3f, 0 }, { 0.4f, -0.3f, 0 }, Rgb(255, 255, 255) });
    for (int i = 0; i < 8; i++) {
        const float a0 = 2 * kPi * i / 8, a1 = 2 * kPi * (i + 1) / 8;
        sShadow.push_back({ { 0, 0, 0 }, { cosf(a1), 0, sinf(a1) * 0.6f }, { cosf(a0), 0, sinf(a0) * 0.6f }, Rgb(255, 255, 255) });
        sHalo.push_back({ { 0, 0, 0 }, { cosf(a0), sinf(a0), 0 }, { cosf(a1), sinf(a1), 0 }, Rgb(255, 255, 255) });
    }

    // Celebration: a five-point star and a heart facing the camera, a flat ring for the ground.
    for (int i = 0; i < 10; i++) {
        const float a0 = kPi / 2 + i * kPi / 5, a1 = kPi / 2 + (i + 1) * kPi / 5;
        const float r0 = (i & 1) ? 0.45f : 1.0f, r1 = (i & 1) ? 1.0f : 0.45f;
        sStar.push_back({ { 0, 0, 0 }, { cosf(a0) * r0, sinf(a0) * r0, 0 }, { cosf(a1) * r1, sinf(a1) * r1, 0 }, Rgb(255, 255, 255) });
    }
    auto heartPoint = [](float t) {
        const float x = 16.0f * powf(sinf(t), 3.0f), y = 13.0f * cosf(t) - 5.0f * cosf(2 * t) - 2.0f * cosf(3 * t) - cosf(4 * t);
        return Vector3{ x / 17.0f, y / 17.0f, 0.0f };
    };
    for (int i = 0; i < 18; i++)
        sHeart.push_back({ { 0, 0, 0 }, heartPoint(2 * kPi * i / 18), heartPoint(2 * kPi * (i + 1) / 18), Rgb(255, 255, 255) });
    for (int i = 0; i < 14; i++) {
        const float a0 = 2 * kPi * i / 14, a1 = 2 * kPi * (i + 1) / 14;
        const Vector3 o0 = { cosf(a0), 0, sinf(a0) * 0.6f }, o1 = { cosf(a1), 0, sinf(a1) * 0.6f };
        const Vector3 i0 = Vector3Scale(o0, 0.8f), i1 = Vector3Scale(o1, 0.8f);
        sRing.push_back({ o0, o1, i1, Rgb(255, 255, 255) });
        sRing.push_back({ o0, i1, i0, Rgb(255, 255, 255) });
    }
    for (int i = 0; i < 14; i++) {
        const float a0 = 2 * kPi * i / 14, a1 = 2 * kPi * (i + 1) / 14;
        const Vector3 o0 = { cosf(a0), sinf(a0), 0 }, o1 = { cosf(a1), sinf(a1), 0 };
        sRingUp.push_back({ o0, o1, Vector3Scale(o1, 0.82f), Rgb(255, 255, 255) });
        sRingUp.push_back({ o0, Vector3Scale(o1, 0.82f), Vector3Scale(o0, 0.82f), Rgb(255, 255, 255) });
    }

    // --- Snowy village -----------------------------------------------------
    const Vector3 snow = Rgb(250, 252, 255), wood = Rgb(126, 92, 76);
    for (int i = 0; i < 3; i++)   // sits on the upper part of each pine tier
        AddCone(sSnowCap, { 0, 0.92f + i * 0.55f, 0 }, (0.75f - i * 0.18f) * 0.58f, 0.5f, 6, snow, i * 0.5f);
    AddBlob(sSnowman, { 0, 0.30f, 0 }, { 0.34f, 0.32f, 0.34f }, snow);
    AddBlob(sSnowman, { 0, 0.78f, 0 }, { 0.25f, 0.24f, 0.25f }, snow);
    AddBlob(sSnowman, { 0, 1.13f, 0 }, { 0.18f, 0.18f, 0.18f }, snow);
    AddBox(sSnowman, { 0.20f, 1.13f, 0.05f }, { 0.07f, 0.025f, 0.025f }, Rgb(244, 150, 70));
    AddBox(sSnowman, { 0.15f, 1.19f, 0.10f }, { 0.02f, 0.025f, 0.02f }, ink);
    AddBox(sSnowman, { 0.16f, 1.19f, -0.04f }, { 0.02f, 0.025f, 0.02f }, ink);
    AddBox(sSnowman, { 0, 1.30f, 0 }, { 0.17f, 0.015f, 0.17f }, ink);
    AddBox(sSnowman, { 0, 1.39f, 0 }, { 0.11f, 0.08f, 0.11f }, ink);
    AddBeam(sSnowman, { 0.15f, 0.82f, 0.18f }, { 0.40f, 1.00f, 0.42f }, 0.018f, wood);
    AddBeam(sSnowman, { 0.0f, 0.82f, -0.20f }, { -0.10f, 1.02f, -0.48f }, 0.018f, wood);

    // --- Autumn woods ------------------------------------------------------
    AddBlob(sPumpkin, { 0, 0.20f, 0 }, { 0.30f, 0.22f, 0.30f }, Rgb(238, 140, 60));
    AddBox(sPumpkin, { 0.02f, 0.44f, 0 }, { 0.03f, 0.05f, 0.03f }, Rgb(110, 150, 90));
    AddCylinder(sStump, { 0, 0, 0 }, 0.26f, 0.32f, 6, Rgb(140, 100, 78), Rgb(222, 190, 146));
    AddBlob(sLeafPile, { 0, 0.07f, 0 }, { 0.42f, 0.10f, 0.34f }, Rgb(255, 255, 255));
    AddCylinder(sHay, { 0, 0, 0 }, 0.5f, 0.7f, 8, Rgb(232, 200, 110), Rgb(214, 178, 96));

    // --- Blossom garden ----------------------------------------------------
    const Vector3 stone = Rgb(176, 172, 184), stoneDark = Rgb(140, 136, 152);
    AddBox(sStoneLantern, { 0, 0.09f, 0 }, { 0.20f, 0.09f, 0.20f }, stone);
    AddBox(sStoneLantern, { 0, 0.42f, 0 }, { 0.08f, 0.24f, 0.08f }, stone);
    AddBox(sStoneLantern, { 0, 0.70f, 0 }, { 0.22f, 0.05f, 0.22f }, stoneDark);
    AddCone(sStoneLantern, { 0, 1.00f, 0 }, 0.34f, 0.22f, 4, stoneDark, kPi / 4);
    AddBox(sLanternGlow, { 0, 0.88f, 0 }, { 0.13f, 0.12f, 0.13f }, Rgb(255, 226, 150));
    {
        const Vector3 cane = Rgb(120, 176, 96), leaf = Rgb(156, 204, 116);
        const Vector3 canes[3][2] = { { { -0.15f, 0, 0 }, { -0.22f, 2.6f, 0.05f } }, { { 0.05f, 0, 0.1f }, { 0.10f, 3.0f, 0.1f } }, { { 0.2f, 0, -0.05f }, { 0.34f, 2.3f, -0.05f } } };
        for (int i = 0; i < 3; i++) {
            AddBeam(sBamboo, canes[i][0], canes[i][1], 0.035f, cane);
            AddBlob(sBamboo, Vector3{ canes[i][1].x + 0.12f, canes[i][1].y - 0.1f, canes[i][1].z }, { 0.30f, 0.06f, 0.12f }, leaf);
            AddBlob(sBamboo, Vector3{ canes[i][1].x - 0.10f, canes[i][1].y - 0.5f, canes[i][1].z + 0.05f }, { 0.24f, 0.05f, 0.10f }, leaf);
        }
    }
    {
        const Vector3 red = Rgb(214, 86, 74);
        AddBox(sGate, { -0.9f, 1.0f, 0 }, { 0.09f, 1.0f, 0.09f }, red);
        AddBox(sGate, { 0.9f, 1.0f, 0 }, { 0.09f, 1.0f, 0.09f }, red);
        AddBox(sGate, { 0, 1.70f, 0 }, { 1.0f, 0.06f, 0.08f }, red);
        AddBox(sGate, { 0, 2.05f, 0 }, { 1.25f, 0.08f, 0.10f }, red);
        AddBox(sGate, { 0, 2.17f, 0 }, { 1.36f, 0.04f, 0.14f }, Rgb(90, 60, 70));
    }

    // --- Seaside -----------------------------------------------------------
    {
        const Vector3 bark = Rgb(170, 130, 96);
        const Vector3 spine[4] = { { 0, 0, 0 }, { 0.12f, 0.8f, 0 }, { 0.30f, 1.6f, 0 }, { 0.55f, 2.4f, 0 } };
        for (int i = 0; i < 3; i++) AddBeam(sPalmTrunk, spine[i], spine[i + 1], 0.10f - 0.015f * i, bark);
        AddBlob(sPalmTrunk, { 0.50f, 2.30f, 0.10f }, { 0.08f, 0.08f, 0.08f }, Rgb(120, 86, 70));
        const Vector3 top = spine[3];
        for (int i = 0; i < 7; i++) {   // drooping fronds
            const float a = 2 * kPi * i / 7;
            const Vector3 dir = { cosf(a), 0, sinf(a) }, side = { -sinf(a) * 0.14f, 0, cosf(a) * 0.14f };
            const Vector3 mid = { top.x + dir.x * 0.65f, top.y + 0.12f, top.z + dir.z * 0.65f };
            const Vector3 tip = { top.x + dir.x * 1.3f, top.y - 0.45f, top.z + dir.z * 1.3f };
            sPalmLeaves.push_back({ top, Vector3Add(mid, side), Vector3Subtract(mid, side), Rgb(255, 255, 255) });
            sPalmLeaves.push_back({ Vector3Add(mid, side), tip, Vector3Subtract(mid, side), Rgb(232, 232, 232) });
        }
    }
    {
        AddBeam(sUmbrella, { 0, 0, 0 }, { 0.15f, 1.5f, 0 }, 0.02f, Rgb(255, 250, 240));
        const size_t from = sUmbrella.size();
        const Vector3 top = { 0.15f, 1.62f, 0 };
        for (int i = 0; i < 8; i++) {
            const float a0 = 2 * kPi * i / 8, a1 = 2 * kPi * (i + 1) / 8;
            sUmbrella.push_back({ { 0.15f + cosf(a0) * 0.8f, 1.27f, sinf(a0) * 0.8f }, { 0.15f + cosf(a1) * 0.8f, 1.27f, sinf(a1) * 0.8f }, top,
                                  (i & 1) ? Rgb(255, 246, 230) : Rgb(238, 112, 112) });
        }
        Orient(sUmbrella, from, Vector3{ 0.15f, 1.3f, 0 });
    }
    for (int i = 0; i < 10; i++) {   // a starfish lying on the sand; tinted when drawn
        const float a0 = kPi / 2 + i * kPi / 5, a1 = kPi / 2 + (i + 1) * kPi / 5;
        const float r0 = ((i & 1) ? 0.45f : 1.0f) * 0.22f, r1 = ((i & 1) ? 1.0f : 0.45f) * 0.22f;
        sShell.push_back({ { 0, 0.05f, 0 }, { cosf(a0) * r0, 0.02f, sinf(a0) * r0 }, { cosf(a1) * r1, 0.02f, sinf(a1) * r1 }, Rgb(255, 255, 255) });
    }
    Orient(sShell, 0, Vector3{ 0, -1, 0 });
    {
        const Vector3 sand = Rgb(226, 200, 140), sandLight = Rgb(240, 218, 164);
        AddBox(sCastle, { 0, 0.13f, 0 }, { 0.34f, 0.13f, 0.28f }, sand);
        AddBox(sCastle, { 0, 0.33f, 0 }, { 0.16f, 0.10f, 0.14f }, sandLight);
        for (int i = 0; i < 4; i++) {
            const float x = (i & 1) ? 0.3f : -0.3f, z = (i & 2) ? 0.24f : -0.24f;
            AddCylinder(sCastle, { x, 0, z }, 0.10f, 0.42f, 6, sand, sandLight);
            AddCone(sCastle, { x, 0.42f, z }, 0.13f, 0.16f, 6, sandLight);
        }
    }
    AddBox(sBoat, { 0, 0.10f, 0 }, { 0.6f, 0.14f, 0.22f }, Rgb(168, 116, 96));
    AddBox(sBoat, { 0, 0.26f, 0 }, { 0.64f, 0.03f, 0.25f }, Rgb(250, 240, 226));
    AddBeam(sBoat, { 0, 0.2f, 0 }, { 0, 1.5f, 0 }, 0.025f, wood);
    sBoat.push_back({ { 0.05f, 0.42f, 0 }, { 0.05f, 1.45f, 0 }, { 0.78f, 0.46f, 0 }, Rgb(255, 252, 244) });
    sBoat.push_back({ { -0.05f, 0.50f, 0 }, { -0.50f, 0.52f, 0 }, { -0.05f, 1.20f, 0 }, Rgb(250, 190, 170) });

    // --- Things for the variations ----------------------------------------
    const Vector3 plank = Rgb(196, 160, 124), X = { 1, 0, 0 }, Z = { 0, 0, 1 };
    AddBlob(sPoplar, { 0, 1.75f, 0 }, { 0.42f, 1.15f, 0.42f }, Rgb(255, 255, 255));
    for (int i = 0; i < 3; i++) AddCone(sTuft, { (i - 1) * 0.09f, 0, (i & 1) * 0.06f }, 0.07f, 0.2f + 0.05f * i, 3, Rgb(255, 255, 255), i * 1.1f);

    {   // Windmill: a tapering tower; the blades are a separate shape so they can turn.
        const LoftRing tower[2] = { { { 0, 0, 0 }, 0.6f, 0.6f }, { { 0, 2.0f, 0 }, 0.38f, 0.38f } };
        AddLoft(sWindmill, tower, 2, 6, X, Z, [&](int, int, float) -> Vector3 { return Rgb(246, 236, 220); });
        AddCone(sWindmill, { 0, 2.0f, 0 }, 0.5f, 0.55f, 6, Rgb(170, 110, 96));
        AddBox(sWindmill, { 0, 0.3f, 0.56f }, { 0.14f, 0.3f, 0.03f }, wood);
        Shape blade;
        AddBox(blade, { 0.78f, 0, 0 }, { 0.68f, 0.1f, 0.02f }, Rgb(252, 246, 236));
        AddBox(blade, { 0.5f, 0, -0.01f }, { 0.5f, 0.02f, 0.02f }, wood);
        for (int i = 0; i < 4; i++) AddShape(sBlades, blade, MatrixRotateZ(i * kPi / 2));
        AddBlob(sBlades, { 0, 0, 0 }, { 0.1f, 0.1f, 0.06f }, wood);
    }
    for (int i = 0; i < 2; i++) AddBox(sFence, { 0.2f + i * 1.2f, 0.3f, 0 }, { 0.045f, 0.3f, 0.045f }, plank);
    AddBox(sFence, { 1.2f, 0.44f, 0 }, { 1.2f, 0.03f, 0.02f }, plank);
    AddBox(sFence, { 1.2f, 0.22f, 0 }, { 1.2f, 0.03f, 0.02f }, plank);

    AddBox(sScarecrow, { 0, 0.6f, 0 }, { 0.035f, 0.6f, 0.035f }, wood);
    AddBox(sScarecrow, { 0, 0.88f, 0 }, { 0.46f, 0.035f, 0.035f }, wood);
    AddBox(sScarecrow, { 0, 0.74f, 0 }, { 0.17f, 0.2f, 0.08f }, Rgb(206, 96, 84));
    AddBlob(sScarecrow, { 0, 1.2f, 0 }, { 0.15f, 0.15f, 0.15f }, Rgb(236, 206, 140));
    AddCone(sScarecrow, { 0, 1.28f, 0 }, 0.25f, 0.22f, 6, Rgb(150, 110, 84));

    AddBox(sBarn, { 0, 0.75f, 0 }, { 1.2f, 0.75f, 0.9f }, Rgb(196, 84, 74));
    AddCone(sBarn, { 0, 1.5f, 0 }, 1.75f, 0.8f, 4, Rgb(120, 80, 84), kPi / 4);
    AddBox(sBarn, { 0, 0.5f, 0.91f }, { 0.36f, 0.5f, 0.02f }, Rgb(250, 240, 226));
    AddBox(sBarn, { 0, 1.2f, 0.91f }, { 0.16f, 0.12f, 0.02f }, Rgb(250, 240, 226));

    for (int i = 0; i < 4; i++) AddCone(sCrop, { i * 0.52f - 0.78f, 0, 0 }, 0.17f, 0.32f, 3, Rgb(255, 255, 255), i * 0.8f);
    for (int i = 0; i < 3; i++) {
        const float x = (i - 1) * 0.1f, top = 0.7f + 0.12f * i;
        AddBeam(sReed, { x, 0, i * 0.04f }, { x + 0.04f, top, i * 0.04f }, 0.012f, Rgb(120, 170, 100));
        AddBox(sReed, { x + 0.04f, top, i * 0.04f }, { 0.028f, 0.09f, 0.028f }, Rgb(140, 100, 76));
    }
    AddBlob(sDuck, { 0, 0.09f, 0 }, { 0.16f, 0.1f, 0.11f }, Rgb(252, 250, 244));
    AddBlob(sDuck, { 0.13f, 0.22f, 0 }, { 0.07f, 0.07f, 0.07f }, Rgb(252, 250, 244));
    AddBox(sDuck, { 0.21f, 0.21f, 0 }, { 0.04f, 0.015f, 0.03f }, Rgb(244, 160, 70));
    AddBlob(sLily, { 0, 0.012f, 0 }, { 0.2f, 0.014f, 0.2f }, Rgb(96, 170, 110));
    AddBlob(sLily, { 0.03f, 0.05f, 0 }, { 0.06f, 0.045f, 0.06f }, Rgb(252, 180, 200));

    for (int i = -2; i <= 2; i++) {   // An arched bridge across the river; tinted when drawn.
        const float y = 0.42f - 0.07f * i * i, z = i * 0.84f;
        AddBox(sBridge, { 0, y, z }, { 0.42f, 0.05f, 0.44f }, Rgb(255, 255, 255));
        for (int side = -1; side <= 1; side += 2) {
            AddBox(sBridge, { side * 0.4f, y + 0.22f, z }, { 0.03f, 0.2f, 0.03f }, Rgb(232, 232, 232));
            AddBox(sBridge, { side * 0.4f, y + 0.42f, z }, { 0.025f, 0.025f, 0.44f }, Rgb(232, 232, 232));
        }
    }

    AddBeam(sLanternPole, { 0, 0, 0 }, { 0, 2.3f, 0 }, 0.03f, wood);
    AddBlob(sPaperLantern, { 0, 0, 0 }, { 0.14f, 0.17f, 0.14f }, Rgb(255, 255, 255));
    AddBox(sPaperLantern, { 0, 0.17f, 0 }, { 0.06f, 0.02f, 0.06f }, Rgb(90, 64, 70));
    AddBox(sPaperLantern, { 0, -0.17f, 0 }, { 0.06f, 0.02f, 0.06f }, Rgb(90, 64, 70));
    AddBox(sStall, { 0, 0.4f, 0 }, { 0.6f, 0.4f, 0.3f }, plank);
    for (int side = -1; side <= 1; side += 2) AddBox(sStall, { side * 0.55f, 1.1f, 0.25f }, { 0.03f, 0.4f, 0.03f }, wood);
    for (int i = -1; i <= 1; i++) AddBox(sStall, { i * 0.5f, 1.52f, 0.05f }, { 0.25f, 0.05f, 0.5f }, i ? Rgb(238, 112, 112) : Rgb(255, 246, 230));
    AddBlob(sKoi, { 0, 0, 0 }, { 0.16f, 0.035f, 0.07f }, Rgb(244, 150, 70));
    AddBlob(sKoi, { -0.15f, 0, 0 }, { 0.07f, 0.03f, 0.05f }, Rgb(252, 246, 236));
    AddBlob(sIgloo, { 0, 0, 0 }, { 0.9f, 0.72f, 0.9f }, snow);
    AddBox(sIgloo, { 0, 0.2f, 0.86f }, { 0.22f, 0.22f, 0.14f }, Rgb(96, 110, 150));

    {   // Lighthouse: red and white bands, a gallery, a lamp room and a cap.
        const LoftRing tower[4] = { { { 0, 0, 0 }, 0.5f, 0.5f }, { { 0, 1.2f, 0 }, 0.42f, 0.42f }, { { 0, 2.4f, 0 }, 0.34f, 0.34f }, { { 0, 3.4f, 0 }, 0.28f, 0.28f } };
        AddLoft(sLighthouse, tower, 4, 8, X, Z, [&](int span, int, float) -> Vector3 { return span == 1 ? Rgb(226, 96, 96) : Rgb(252, 248, 240); });
        AddBox(sLighthouse, { 0, 3.45f, 0 }, { 0.4f, 0.05f, 0.4f }, Rgb(90, 80, 100));
        AddCone(sLighthouse, { 0, 4.0f, 0 }, 0.34f, 0.35f, 8, Rgb(226, 96, 96));
        AddBox(sLighthouseLamp, { 0, 3.75f, 0 }, { 0.22f, 0.25f, 0.22f }, Rgb(255, 236, 170));
    }
    AddBox(sPier, { 0, 0.2f, -3.5f }, { 0.5f, 0.05f, 3.5f }, plank);
    for (int i = 0; i < 5; i++)
        for (int side = -1; side <= 1; side += 2)
            AddBox(sPier, { side * 0.45f, -0.3f, -0.3f - i * 1.65f }, { 0.06f, 0.55f, 0.06f }, wood);
    AddBox(sCrate, { 0, 0.2f, 0 }, { 0.2f, 0.2f, 0.2f }, plank);
    AddBox(sCrate, { 0, 0.2f, 0 }, { 0.21f, 0.03f, 0.21f }, wood);
    AddCylinder(sBarrel, { 0, 0, 0 }, 0.18f, 0.45f, 8, Rgb(150, 104, 84), Rgb(196, 160, 124));
    AddBlob(sSeaStack, { 0, 0.6f, 0 }, { 0.7f, 1.0f, 0.6f }, Rgb(150, 140, 146));
    AddBlob(sSeaStack, { 0.3f, 1.5f, 0.1f }, { 0.45f, 0.6f, 0.4f }, Rgb(164, 154, 158));
    AddBlob(sSeaStack, { -0.6f, 0.2f, 0.2f }, { 0.35f, 0.3f, 0.3f }, Rgb(140, 132, 140));
    AddBlob(sCrab, { 0, 0.06f, 0 }, { 0.12f, 0.06f, 0.09f }, Rgb(232, 96, 84));
    for (int side = -1; side <= 1; side += 2) AddBox(sCrab, { side * 0.14f, 0.1f, 0.04f }, { 0.04f, 0.04f, 0.03f }, Rgb(232, 96, 84));
}

// ---------------------------------------------------------------------------
// World
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Cats
// ---------------------------------------------------------------------------
// Seven cats share one skeleton. Each has a coat pattern, colours and a few
// proportions; the shapes are rebuilt when the player picks another.

enum CatPattern { PAT_SOLID, PAT_TABBY, PAT_TUXEDO, PAT_CALICO, PAT_POINT };

struct CatKind {
    const char* name;
    const char* note;
    int     pattern;
    Vector3 base, mark, mark2, light, eye, collar;
    float   chub, ear, fluff;   // body width, ear height, tail and cheek fur
};

static const CatKind kCats[] = {
    { "Mango",    "orange tabby", PAT_TABBY,  Rgb(240, 160, 84),  Rgb(206, 118, 56),  Rgb(206, 118, 56), Rgb(255, 244, 226), Rgb(110, 190, 120), Rgb(80, 186, 190),  1.00f, 1.00f, 1.0f },
    { "Domino",   "tuxedo",       PAT_TUXEDO, Rgb(60, 56, 72),    Rgb(46, 42, 58),    Rgb(46, 42, 58),   Rgb(252, 248, 240), Rgb(250, 214, 90),  Rgb(232, 96, 100),  1.00f, 1.05f, 1.0f },
    { "Mochi",    "calico",       PAT_CALICO, Rgb(252, 246, 236), Rgb(236, 150, 80),  Rgb(104, 84, 86),  Rgb(255, 250, 242), Rgb(240, 180, 80),  Rgb(244, 140, 170), 1.06f, 0.95f, 1.0f },
    { "Luna",     "siamese",      PAT_POINT,  Rgb(240, 226, 202), Rgb(104, 78, 76),   Rgb(104, 78, 76),  Rgb(250, 240, 222), Rgb(110, 184, 244), Rgb(176, 150, 230), 0.94f, 1.15f, 1.0f },
    { "Pebble",   "british blue", PAT_SOLID,  Rgb(142, 152, 174), Rgb(120, 130, 152), Rgb(120, 130, 152), Rgb(196, 204, 220), Rgb(244, 166, 76), Rgb(250, 212, 100), 1.18f, 0.80f, 1.0f },
    { "Cloud",    "fluffy white", PAT_SOLID,  Rgb(250, 250, 252), Rgb(226, 228, 238), Rgb(226, 228, 238), Rgb(255, 255, 255), Rgb(120, 190, 240), Rgb(120, 196, 236), 1.10f, 0.90f, 1.8f },
    { "Midnight", "black cat",    PAT_SOLID,  Rgb(52, 48, 66),    Rgb(40, 36, 52),    Rgb(40, 36, 52),   Rgb(84, 80, 100),   Rgb(196, 232, 96),  Rgb(170, 120, 230), 0.98f, 1.10f, 1.0f },
};
const int kCatCount = (int)(sizeof(kCats) / sizeof(kCats[0]));

// Builds every part of the cat, facing +x with its feet on y = 0, along with
// whatever it is wearing. Head, eyes, legs and tail segments are modelled
// around their own joints so they can be posed. Proportions are deliberately
// those of a kitten: a big head, big low-set eyes, a short body and stubby legs.
// What the model is wearing: normally what is equipped, but the wardrobe also uses it to try things on.
static int gWearHat = 0, gWearNeck = 1, gWearBack = 0;

static void BuildCat(int kind)
{
    const CatKind& c = kCats[std::clamp(kind, 0, kCatCount - 1)];
    sCatBody.clear(); sCatHead.clear(); sCatEyes.clear(); sCatBlush.clear();
    sCatCheeks.clear(); sCatSmile.clear();
    sCatHat.clear(); sCatNeck.clear(); sCatBack.clear(); sCatWing.clear();
    for (Shape& s : sCatThigh) s.clear();
    for (Shape& s : sCatShin) s.clear();
    for (Shape& s : sCatTail) s.clear();

    const Vector3 X = { 1, 0, 0 }, Y = { 0, 1, 0 }, Z = { 0, 0, 1 };
    const Vector3 pink = Rgb(250, 160, 170), ink = Rgb(44, 34, 46), white = { 1, 1, 1 }, gold = Rgb(250, 214, 92), cream = Rgb(255, 244, 226);
    const Vector3 belly = c.pattern == PAT_SOLID ? Mix(c.base, c.light, 0.45f) : c.light;
    const float w = c.chub;

    // Body: rump, haunches, waist, ribs, chest, neck. Short and round.
    const LoftRing body[7] = {
        { { -0.42f, 0.44f, 0 }, 0.07f * w, 0.08f },
        { { -0.33f, 0.44f, 0 }, 0.22f * w, 0.22f },
        { { -0.17f, 0.43f, 0 }, 0.26f * w, 0.26f },
        { {  0.00f, 0.43f, 0 }, 0.25f * w, 0.25f },
        { {  0.15f, 0.45f, 0 }, 0.25f * w, 0.25f },
        { {  0.27f, 0.49f, 0 }, 0.22f * w, 0.22f },
        { {  0.37f, 0.55f, 0 }, 0.15f, 0.15f },
    };
    AddLoft(sCatBody, body, 7, 8, Z, Y, [&](int span, int side, float lift) -> Vector3 {
        const bool top = lift > 0.3f, under = lift < -0.5f;
        switch (c.pattern) {
            case PAT_TABBY:  return under ? c.light : (top && (span & 1)) ? c.mark : c.base;
            case PAT_TUXEDO: return under || (span >= 4 && lift < 0.2f) ? c.light : c.base;
            case PAT_CALICO: {
                if (under) return c.light;
                const uint32_t patch = Hash(span * 7 + 3, side / 2) % 6;
                return patch < 2 ? c.mark : patch == 2 ? c.mark2 : c.base;
            }
            case PAT_POINT:  return under ? c.light : span == 0 ? Mix(c.base, c.mark, 0.5f) : c.base;
            default:         return under ? belly : c.base;
        }
    });

    // Head, around the neck joint: very round, wide cheeks, a tiny muzzle.
    const float hw = 1.0f + (c.chub - 1.0f) * 0.6f + (c.fluff - 1.0f) * 0.12f;
    const LoftRing head[7] = {
        { { -0.19f, 0.03f, 0 }, 0.17f, 0.16f },
        { { -0.07f, 0.04f, 0 }, 0.32f * hw, 0.29f },
        { {  0.08f, 0.04f, 0 }, 0.38f * hw, 0.33f },
        { {  0.21f, 0.02f, 0 }, 0.34f * hw, 0.29f },
        { {  0.30f, -0.01f, 0 }, 0.24f * hw, 0.21f },
        { {  0.345f, -0.05f, 0 }, 0.15f, 0.115f },
        { {  0.375f, -0.065f, 0 }, 0.09f, 0.07f },
    };
    AddLoft(sCatHead, head, 7, 10, Z, Y, [&](int span, int side, float lift) -> Vector3 {
        const bool muzzle = span >= 4, face = span == 3;
        switch (c.pattern) {
            case PAT_TABBY:
                if (muzzle) return lift < 0.6f ? c.light : c.base;
                if (face) return lift < -0.2f ? c.light : c.base;
                return (lift > 0.3f && span == 1) ? c.mark : c.base;
            case PAT_TUXEDO:
                if (muzzle) return c.light;
                return (face && lift < 0.0f) || (span == 2 && lift < -0.5f) ? c.light : c.base;
            case PAT_CALICO: {
                if (muzzle || (face && lift < 0.0f)) return c.light;
                const uint32_t patch = Hash(span * 5 + 11, side / 2) % 5;
                return patch < 2 ? c.mark : patch == 2 ? c.mark2 : c.base;
            }
            case PAT_POINT:  return span >= 3 ? c.mark : span == 2 ? Mix(c.base, c.mark, 0.4f) : c.base;
            default:         return muzzle && lift < 0.4f ? belly : c.base;
        }
    });
    AddBlob(sCatHead, { 0.39f, -0.055f, 0 }, { 0.028f, 0.022f, 0.04f }, c.pattern == PAT_POINT ? Rgb(84, 60, 64) : pink);   // nose
    AddBox(sCatHead, { 0.375f, -0.105f, 0 }, { 0.008f, 0.012f, 0.032f }, ink);                                           // a little mouth
    const Vector3 whisker = Mix(c.light, white, 0.6f);
    for (int side = -1; side <= 1; side += 2) {
        const float z = (float)side;
        // Ear: a three-sided pyramid with a pink panel on its front face.
        const Vector3 tip = { -0.02f, 0.33f + 0.2f * c.ear, z * 0.30f * hw };
        const Vector3 a = { 0.14f, 0.25f, z * 0.11f }, b = { 0.04f, 0.15f, z * 0.39f * hw }, d = { -0.14f, 0.21f, z * 0.25f };
        const Vector3 centre = Vector3Scale(Vector3Add(Vector3Add(a, b), Vector3Add(d, tip)), 0.25f);
        const Vector3 fur = c.pattern == PAT_POINT || c.pattern == PAT_TABBY ? c.mark : c.pattern == PAT_CALICO ? (side < 0 ? c.mark : c.mark2) : c.base;
        const size_t from = sCatHead.size();
        sCatHead.push_back({ a, b, tip, fur });
        sCatHead.push_back({ b, d, tip, fur });
        sCatHead.push_back({ d, a, tip, fur });
        const Vector3 front = Vector3Scale(Vector3Add(Vector3Add(a, b), tip), 1.0f / 3.0f);
        auto inset = [&](Vector3 q) { return Vector3Add(Vector3Lerp(q, front, 0.32f), Vector3{ 0.014f, 0.004f, 0 }); };
        sCatHead.push_back({ inset(a), inset(b), inset(tip), pink });
        Orient(sCatHead, from, centre);

        // Fluffy cheeks and two whiskers a side.
        AddBlob(sCatCheeks, { 0.10f, -0.17f, z * 0.33f * hw }, { 0.10f * c.fluff, 0.075f, 0.08f }, c.fluff > 1.3f ? c.light : c.pattern == PAT_POINT ? Mix(c.base, c.mark, 0.4f) : c.base);
        AddBeam(sCatHead, { 0.30f, -0.07f, z * 0.20f }, { 0.33f, -0.05f, z * 0.46f }, 0.0035f, whisker);
        AddBeam(sCatHead, { 0.30f, -0.10f, z * 0.20f }, { 0.32f, -0.13f, z * 0.44f }, 0.0035f, whisker);

        // Big eyes set low and wide: iris, pupil and two highlights. Modelled around eye height so they can close.
        AddBlob(sCatEyes, { 0.270f, 0.0f, z * 0.225f * hw }, { 0.070f, 0.115f, 0.085f }, c.eye);
        AddBlob(sCatEyes, { 0.308f, 0.0f, z * 0.230f * hw }, { 0.050f, 0.095f, 0.060f }, ink);
        AddBox(sCatEyes, { 0.356f, 0.05f, z * 0.230f * hw + 0.025f }, { 0.014f, 0.024f, 0.018f }, white);
        AddBox(sCatEyes, { 0.360f, -0.04f, z * 0.230f * hw - 0.02f }, { 0.008f, 0.012f, 0.010f }, white);
        AddBeam(sCatSmile, { 0.345f, -0.025f, z * 0.145f * hw }, { 0.345f, 0.045f, z * 0.225f * hw }, 0.017f, c.pattern == PAT_POINT || c.base.x + c.base.y + c.base.z < 1.0f ? cream : ink);
        AddBeam(sCatSmile, { 0.345f, 0.045f, z * 0.225f * hw }, { 0.315f, -0.025f, z * 0.305f * hw }, 0.017f, c.pattern == PAT_POINT || c.base.x + c.base.y + c.base.z < 1.0f ? cream : ink);
        AddBlob(sCatBlush, { 0.215f, -0.115f, z * 0.262f * hw }, { 0.05f, 0.042f, 0.05f }, Rgb(255, 150, 165));   // a rosy patch, set into the cheek
    }

    // Legs hang from their joints: a short thigh, then a shin ending in a big round paw.
    const Vector3 thighCol[2] = { c.base, c.pattern == PAT_CALICO ? c.mark2 : c.base };
    const Vector3 shinCol = c.pattern == PAT_TUXEDO || c.pattern == PAT_CALICO ? c.light : c.pattern == PAT_POINT ? c.mark : c.base;
    const Vector3 pawCol = c.pattern == PAT_POINT ? c.mark : c.pattern == PAT_SOLID ? belly : c.light;
    const LoftRing frontThigh[3] = { { { 0, 0.03f, 0 }, 0.085f, 0.078f }, { { 0, -0.06f, 0 }, 0.078f, 0.070f }, { { 0, -0.13f, 0 }, 0.066f, 0.062f } };
    const LoftRing hindThigh[3] = { { { 0, 0.05f, 0 }, 0.125f, 0.095f }, { { -0.01f, -0.06f, 0 }, 0.105f, 0.082f }, { { 0, -0.13f, 0 }, 0.070f, 0.064f } };
    const LoftRing shin[2] = { { { 0, 0.01f, 0 }, 0.064f, 0.060f }, { { 0, -0.07f, 0 }, 0.058f, 0.056f } };
    for (int leg = 0; leg < 2; leg++) {
        const Vector3 col = thighCol[leg];
        AddLoft(sCatThigh[leg], leg ? hindThigh : frontThigh, 3, 6, X, Z, [&](int span, int, float) -> Vector3 {
            return c.pattern == PAT_TABBY && span == 0 && leg == 1 ? c.mark : col;
        });
        AddLoft(sCatShin[leg], shin, 2, 6, X, Z, [&](int, int, float) -> Vector3 { return shinCol; });
        AddBlob(sCatShin[leg], { 0.035f, -0.105f, 0 }, { 0.095f, 0.05f, 0.078f }, pawCol);
    }

    // Tail: five tapering segments, each around the joint at its base.
    for (int i = 0; i < 5; i++) {
        auto radius = [&](int k) {
            const float taper = 0.07f - 0.008f * k;
            return c.fluff > 1.3f ? taper * (1.0f + 0.9f * sinf(kPi * (k + 0.6f) / 5.6f)) : taper;
        };
        const LoftRing seg[2] = { { { 0, 0, 0 }, radius(i), radius(i) }, { { 0, 0.19f, 0 }, radius(i + 1), radius(i + 1) } };
        Vector3 col = c.base;
        if (c.pattern == PAT_TABBY) col = (i & 1) ? c.mark : c.base;
        else if (c.pattern == PAT_TUXEDO) col = i == 4 ? c.light : c.base;
        else if (c.pattern == PAT_CALICO) col = (i & 1) ? c.mark2 : c.mark;
        else if (c.pattern == PAT_POINT) col = c.mark;
        AddLoft(sCatTail[i], seg, 2, 6, X, Z, [&](int, int, float) -> Vector3 { return col; });
    }

    // ---- On the head (head space) ----
    // The head is close to an ellipsoid centred on (0.08, 0.04, 0): 0.27 long, 0.33 tall, 0.38 wide.
    // Hats are built from ellipses that follow it, so they sit on the head rather than floating or sinking in.
    const float hx = 0.08f, hy = 0.04f, headX = 0.27f, headY = 0.33f, headZ = 0.38f * hw;
    // A point on the head: `f` is how far out from the crown (0 at the top, 1 at the widest), `a` the direction.
    auto onHead = [&](float f, float a, float out) {
        return Vector3{ hx + headX * f * cosf(a), hy + headY * sqrtf(1.0f - f * f) + out, headZ * f * sinf(a) };
    };
    // A level ellipse `rz` wide and `rx` long at height y; `dx` slides it back or forward.
    auto level = [&](float y, float rz, float rx, float dx = 0.0f) { return LoftRing{ { hx + dx, y, 0 }, rz * hw, rx }; };
    static const Vector3 kPetals[4] = { { 1.0f, 0.62f, 0.72f }, { 1.0f, 0.88f, 0.45f }, { 1.0f, 1.0f, 1.0f }, { 0.78f, 0.72f, 1.0f } };
    switch (gWearHat) {
        case 1: {   // bow, sitting on the slope of the head beside the near ear
            const Vector3 ribbon = Rgb(242, 112, 142);
            AddBlob(sCatHat, Vector3Add(onHead(0.26f, 1.2f, 0.035f), Vector3{ 0.02f, 0, 0 }), { 0.05f, 0.085f, 0.095f }, ribbon);
            AddBlob(sCatHat, Vector3Add(onHead(0.72f, 1.5f, 0.045f), Vector3{ 0.02f, 0, 0 }), { 0.05f, 0.085f, 0.095f }, ribbon);
            AddBlob(sCatHat, Vector3Add(onHead(0.50f, 1.4f, 0.035f), Vector3{ 0.035f, 0, 0 }), { 0.05f, 0.05f, 0.045f }, Rgb(214, 86, 118));
            break;
        }
        case 2:     // flower crown, resting on the head all the way round
            for (int i = 0; i < 10; i++) {
                const float a = 2 * kPi * i / 10;
                AddBlob(sCatHat, onHead(0.72f, a, 0.025f), { 0.065f, 0.05f, 0.065f }, kPetals[i & 3]);
                AddBlob(sCatHat, onHead(0.74f, a + 0.31f, 0.0f), { 0.045f, 0.03f, 0.045f }, Rgb(120, 180, 110));
            }
            break;
        case 3: {   // party hat, striped, with a pom on top
            const LoftRing cone[2] = { level(0.325f, 0.17f, 0.125f), level(0.72f, 0.012f, 0.01f, -0.02f) };
            AddLoft(sCatHat, cone, 2, 8, Z, X, [&](int, int side, float) -> Vector3 { return (side & 1) ? Rgb(255, 222, 110) : Rgb(120, 200, 236); });
            AddBlob(sCatHat, { hx - 0.02f, 0.73f, 0 }, { 0.05f, 0.05f, 0.05f }, Rgb(250, 130, 150));
            break;
        }
        case 4: {   // straw hat
            const Vector3 straw = Rgb(240, 214, 150), strawLight = Rgb(250, 230, 176), band = Rgb(226, 100, 100);
            const LoftRing brim[2] = { level(0.288f, 0.52f, 0.44f), level(0.306f, 0.52f, 0.44f) };
            const LoftRing crown[2] = { level(0.306f, 0.245f, 0.175f), level(0.46f, 0.22f, 0.155f) };
            const LoftRing ribbon[2] = { level(0.31f, 0.252f, 0.182f), level(0.352f, 0.247f, 0.178f) };
            AddLoft(sCatHat, brim, 2, 12, Z, X, [&](int, int side, float) -> Vector3 { return (side & 1) ? straw : strawLight; });
            AddLoft(sCatHat, crown, 2, 10, Z, X, [&](int, int, float) -> Vector3 { return straw; });
            AddLoft(sCatHat, ribbon, 2, 10, Z, X, [&](int, int, float) -> Vector3 { return band; });
            break;
        }
        case 5: {   // beanie: a cuff that hugs the head just above the eyes, a dome and a pom
            const Vector3 wool = Rgb(96, 180, 190), cuff = Rgb(240, 246, 246);
            const LoftRing fold[2] = { level(0.15f, 0.385f, 0.28f), level(0.235f, 0.34f, 0.245f) };
            const LoftRing dome[4] = { level(0.235f, 0.335f, 0.24f), level(0.34f, 0.255f, 0.18f), level(0.41f, 0.15f, 0.105f), level(0.44f, 0.03f, 0.02f) };
            AddLoft(sCatHat, fold, 2, 10, Z, X, [&](int, int, float) -> Vector3 { return cuff; });
            AddLoft(sCatHat, dome, 4, 10, Z, X, [&](int, int side, float) -> Vector3 { return (side & 1) ? wool : Rgb(84, 164, 176); });
            AddBlob(sCatHat, { hx, 0.475f, 0 }, { 0.075f, 0.075f, 0.075f }, cuff);
            break;
        }
        case 6: {   // witch hat, its tip bent back
            const Vector3 cloth = Rgb(110, 84, 150), clothLight = Rgb(128, 100, 170);
            const LoftRing brim[2] = { level(0.285f, 0.50f, 0.42f), level(0.302f, 0.50f, 0.42f) };
            const LoftRing cone[4] = { level(0.302f, 0.245f, 0.18f), level(0.50f, 0.15f, 0.11f, -0.02f), level(0.66f, 0.07f, 0.055f, -0.07f), level(0.76f, 0.012f, 0.01f, -0.15f) };
            const LoftRing band[2] = { level(0.306f, 0.252f, 0.187f), level(0.356f, 0.232f, 0.172f) };
            AddLoft(sCatHat, brim, 2, 12, Z, X, [&](int, int side, float) -> Vector3 { return (side & 1) ? cloth : clothLight; });
            AddLoft(sCatHat, cone, 4, 8, Z, X, [&](int, int, float) -> Vector3 { return cloth; });
            AddLoft(sCatHat, band, 2, 8, Z, X, [&](int, int, float) -> Vector3 { return Rgb(60, 46, 70); });
            AddBox(sCatHat, { hx + 0.185f, 0.33f, 0 }, { 0.015f, 0.032f, 0.045f }, gold);
            break;
        }
        case 7: {   // top hat
            const Vector3 felt = Rgb(58, 50, 68), feltLight = Rgb(78, 70, 90);
            const LoftRing brim[2] = { level(0.30f, 0.33f, 0.27f), level(0.316f, 0.33f, 0.27f) };
            const LoftRing tube[2] = { level(0.316f, 0.215f, 0.165f), level(0.62f, 0.228f, 0.176f) };
            const LoftRing band[2] = { level(0.32f, 0.222f, 0.172f), level(0.378f, 0.224f, 0.174f) };
            AddLoft(sCatHat, brim, 2, 12, Z, X, [&](int, int, float) -> Vector3 { return feltLight; });
            AddLoft(sCatHat, tube, 2, 10, Z, X, [&](int, int, float) -> Vector3 { return felt; });
            AddLoft(sCatHat, band, 2, 10, Z, X, [&](int, int, float) -> Vector3 { return Rgb(226, 100, 100); });
            break;
        }
        case 8: {   // crown
            const LoftRing band[2] = { level(0.30f, 0.235f, 0.175f), level(0.40f, 0.248f, 0.186f) };
            AddLoft(sCatHat, band, 2, 10, Z, X, [&](int, int side, float) -> Vector3 { return (side & 1) ? gold : Rgb(255, 232, 140); });
            for (int i = 0; i < 6; i++) {
                const float a = 2 * kPi * (i + 0.5f) / 6;
                AddCone(sCatHat, { hx + cosf(a) * 0.16f, 0.395f, sinf(a) * 0.215f * hw }, 0.055f, 0.13f, 4, gold);
                AddBlob(sCatHat, { hx + cosf(a) * 0.19f, 0.35f, sinf(a) * 0.25f * hw }, { 0.028f, 0.028f, 0.028f }, (i & 1) ? Rgb(236, 96, 110) : Rgb(110, 180, 240));
            }
            break;
        }
        case 9: {   // headphones: a band over the top, a cup on each side
            const Vector3 shell = Rgb(240, 128, 144), dark = Rgb(70, 60, 80);
            const float ez = headZ + 0.03f;
            const Vector3 arc[5] = { { hx, 0.14f, ez }, { hx, 0.36f, ez * 0.74f }, { hx, 0.44f, 0 }, { hx, 0.36f, -ez * 0.74f }, { hx, 0.14f, -ez } };
            for (int i = 0; i < 4; i++) AddBeam(sCatHat, arc[i], arc[i + 1], 0.022f, dark);
            for (int side = -1; side <= 1; side += 2) {
                AddBlob(sCatHat, { hx, 0.04f, side * ez }, { 0.12f, 0.14f, 0.07f }, shell);
                AddBlob(sCatHat, { hx, 0.04f, side * (ez + 0.045f) }, { 0.07f, 0.08f, 0.04f }, dark);
            }
            break;
        }
        case 10:    // halo, floating above the head
            for (int i = 0; i < 12; i++) {
                const float a0 = 2 * kPi * i / 12, a1 = 2 * kPi * (i + 1) / 12, y = 0.60f;
                const Vector3 o0 = { hx + cosf(a0) * 0.22f, y, sinf(a0) * 0.22f }, o1 = { hx + cosf(a1) * 0.22f, y, sinf(a1) * 0.22f };
                const Vector3 i0 = { hx + cosf(a0) * 0.15f, y + 0.02f, sinf(a0) * 0.15f }, i1 = { hx + cosf(a1) * 0.15f, y + 0.02f, sinf(a1) * 0.15f };
                sCatHat.push_back({ o0, o1, i1, Rgb(255, 236, 150) });
                sCatHat.push_back({ o0, i1, i0, Rgb(255, 246, 190) });
            }
            break;
    }

    // ---- Around the neck (cat space) ----
    // The head is so big that a level collar would be hidden inside it. Collars
    // lean forward instead: high behind the head, low under the chin, where the
    // front half shows as a curve across the chest.
    const Vector3 lean = Vector3Normalize(Vector3{ -0.733f, 0.68f, 0 });   // the direction the collar rises in
    const Vector3 through = { 0.68f, 0.733f, 0 };                            // at right angles to its plane
    const Vector3 neckAt = { 0.29f, 0.45f, 0 };
    const float neckW = 0.235f * w, neckH = 0.20f;
    // A point on the collar: a = -pi/2 is under the chin, 0 is the near side.
    auto onCollar = [&](float a, float grow) {
        return Vector3Add(neckAt, Vector3Add(Vector3Scale(Z, (neckW + grow) * cosf(a)), Vector3Scale(lean, (neckH + grow) * sinf(a))));
    };
    // A band `half` wide lying in the collar's plane, `grow` bigger than the neck.
    auto band = [&](float half, float grow, LoftRing out[2]) {
        out[0] = LoftRing{ Vector3Subtract(neckAt, Vector3Scale(through, half)), neckW + grow, neckH + grow };
        out[1] = LoftRing{ Vector3Add(neckAt, Vector3Scale(through, half)), neckW + grow - 0.01f, neckH + grow - 0.01f };
    };
    const Vector3 chin = onCollar(-kPi / 2, 0.0f);
    LoftRing ring[2];
    switch (gWearNeck) {
        case 1:     // bell collar, in the cat's own colour
            band(0.03f, 0.0f, ring);
            AddLoft(sCatNeck, ring, 2, 10, Z, lean, [&](int, int, float) -> Vector3 { return c.collar; });
            AddBlob(sCatNeck, { chin.x + 0.025f, chin.y - 0.045f, 0 }, { 0.052f, 0.052f, 0.052f }, gold);
            break;
        case 2: {   // bow tie
            const Vector3 silk = Rgb(226, 86, 100);
            band(0.025f, 0.0f, ring);
            AddLoft(sCatNeck, ring, 2, 10, Z, lean, [&](int, int, float) -> Vector3 { return Rgb(60, 52, 70); });
            AddBlob(sCatNeck, { chin.x + 0.03f, chin.y - 0.02f, 0.095f }, { 0.045f, 0.07f, 0.085f }, silk);
            AddBlob(sCatNeck, { chin.x + 0.03f, chin.y - 0.02f, -0.095f }, { 0.045f, 0.07f, 0.085f }, silk);
            AddBlob(sCatNeck, { chin.x + 0.045f, chin.y - 0.02f, 0 }, { 0.045f, 0.045f, 0.04f }, Rgb(190, 66, 84));
            break;
        }
        case 3: {   // scarf: a thick striped wrap with one end hanging on the near side
            band(0.065f, 0.03f, ring);
            AddLoft(sCatNeck, ring, 2, 10, Z, lean, [&](int, int side, float) -> Vector3 { return (side & 1) ? Rgb(236, 110, 110) : Rgb(250, 240, 226); });
            const Vector3 knot = onCollar(-1.0f, 0.04f);
            AddBlob(sCatNeck, knot, { 0.07f, 0.06f, 0.06f }, Rgb(236, 110, 110));
            AddBox(sCatNeck, { knot.x + 0.015f, knot.y - 0.05f, knot.z + 0.02f }, { 0.026f, 0.04f, 0.045f }, Rgb(236, 110, 110));   // short, so it stays on the chest
            AddBox(sCatNeck, { knot.x + 0.015f, knot.y - 0.10f, knot.z + 0.02f }, { 0.028f, 0.014f, 0.047f }, Rgb(250, 240, 226));
            break;
        }
        case 4: {   // bandana: a band with a triangle of cloth over the chest
            const Vector3 cloth = Rgb(232, 98, 98);
            band(0.03f, 0.005f, ring);
            AddLoft(sCatNeck, ring, 2, 10, Z, lean, [&](int, int, float) -> Vector3 { return cloth; });
            const Vector3 l = onCollar(-kPi / 2 + 0.95f, 0.02f), r = onCollar(-kPi / 2 - 0.95f, 0.02f), point = { chin.x + 0.06f, chin.y - 0.2f, 0 };
            const Vector3 front = { 0.03f, 0, 0 };
            sCatNeck.push_back({ Vector3Add(l, front), Vector3Add(r, front), point, cloth });
            sCatNeck.push_back({ Vector3Add(Vector3Lerp(l, point, 0.45f), Vector3{ 0.036f, 0, 0 }), Vector3Add(Vector3Lerp(r, point, 0.45f), Vector3{ 0.036f, 0, 0 }),
                                 Vector3Add(Vector3Lerp(chin, point, 0.85f), Vector3{ 0.04f, 0, 0 }), Rgb(250, 240, 226) });
            break;
        }
        case 5:     // flower garland, all the way round
            for (int i = 0; i < 12; i++)
                AddBlob(sCatNeck, onCollar(2 * kPi * i / 12, 0.03f), { 0.06f, 0.06f, 0.06f }, kPetals[i & 3]);
            break;
    }

    // ---- On the back (cat space). The top of the back is around y = 0.69, and
    // the head hides everything forward of x = 0.05, so these sit well back. ----
    switch (gWearBack) {
        case 1: {   // backpack: a soft bag sitting on the back, a flap over the top, a pocket and a button on each side
            const Vector3 canvas = Rgb(96, 176, 186), trim = Rgb(70, 140, 156), flap = Rgb(130, 204, 208), button = Rgb(250, 222, 130);
            const float bx = -0.21f;
            const LoftRing bag[4] = { { { bx, 0.66f, 0 }, 0.185f, 0.135f }, { { bx, 0.74f, 0 }, 0.205f, 0.15f },
                                      { { bx, 0.86f, 0 }, 0.19f, 0.14f }, { { bx, 0.915f, 0 }, 0.11f, 0.08f } };
            AddLoft(sCatBack, bag, 4, 8, Z, X, [&](int ring, int, float) -> Vector3 { return ring >= 2 ? flap : canvas; });
            for (int side = -1; side <= 1; side += 2) {
                AddBox(sCatBack, { bx, 0.735f, side * 0.205f }, { 0.085f, 0.06f, 0.022f }, trim);          // side pockets
                AddBlob(sCatBack, { bx, 0.765f, side * 0.232f }, { 0.024f, 0.024f, 0.016f }, button);
                AddBox(sCatBack, { -0.07f, 0.62f, side * 0.20f }, { 0.022f, 0.13f, 0.012f }, trim);       // straps
            }
            AddBox(sCatBack, { bx - 0.15f, 0.76f, 0 }, { 0.016f, 0.045f, 0.07f }, trim);                   // back pocket
            break;
        }
        case 2:     // balloon; modelled around the knot where its string is tied, so it can sway
            AddBeam(sCatBack, { 0, 0, 0 }, { -0.10f, 0.78f, 0 }, 0.008f, white);
            AddBlob(sCatBack, { -0.12f, 1.02f, 0 }, { 0.21f, 0.25f, 0.21f }, Rgb(240, 110, 120));
            AddCone(sCatBack, { -0.105f, 0.74f, 0 }, 0.04f, 0.05f, 4, Rgb(214, 86, 100));
            AddBox(sCatBack, { -0.05f, 1.10f, 0.15f }, { 0.02f, 0.05f, 0.02f }, Rgb(255, 214, 220));
            break;
        case 3:     // wings; one wing, drawn once for each side. Tinted so they show on a white cat too.
            sCatWing.push_back({ { 0, 0, 0 }, { -0.42f, 0.46f, 0 }, { -0.56f, 0.12f, 0 }, Rgb(255, 244, 214) });
            sCatWing.push_back({ { 0, 0, 0 }, { -0.56f, 0.12f, 0 }, { -0.40f, -0.10f, 0 }, Rgb(255, 222, 232) });
            sCatWing.push_back({ { 0, 0, 0 }, { -0.18f, 0.36f, 0 }, { -0.42f, 0.46f, 0 }, Rgb(255, 250, 236) });
            break;
    }
}

// Sky top, sky bottom, sunlight, ambient light, grass, path, stars, lamps.
static Palette DayKey(int i)
{
    switch (i) {
        case 0:  return { Rgb(112, 180, 232), Rgb(240, 228, 196), Rgb(255, 240, 214), Rgb(112, 128, 160), Rgb(140, 196, 110), Rgb(232, 206, 160), 0.0f, 0.0f };   // afternoon
        case 1:  return { Rgb(92, 104, 178), Rgb(252, 176, 124), Rgb(255, 186, 136), Rgb(128, 108, 140), Rgb(140, 168, 100), Rgb(236, 190, 150), 0.0f, 0.35f };   // sunset
        case 2:  return { Rgb(44, 46, 106), Rgb(196, 116, 146), Rgb(190, 140, 170), Rgb(92, 88, 136), Rgb(88, 128, 110), Rgb(170, 140, 150), 0.5f, 0.9f };        // dusk
        default: return { Rgb(16, 20, 56), Rgb(56, 66, 118), Rgb(130, 150, 215), Rgb(64, 74, 122), Rgb(58, 96, 104), Rgb(112, 114, 150), 1.0f, 1.0f };            // night
    }
}
static const float kDayAt[4] = { 0.0f, 0.42f, 0.7f, 1.0f };

static Palette PaletteAt(float day)
{
    day = std::clamp(day, 0.0f, 1.0f);
    int i = 0;
    while (i < 2 && day > kDayAt[i + 1]) i++;
    const float t = (day - kDayAt[i]) / (kDayAt[i + 1] - kDayAt[i]);
    const Palette a = DayKey(i), b = DayKey(i + 1);
    return Palette{ Mix(a.skyTop, b.skyTop, t), Mix(a.skyBottom, b.skyBottom, t), Mix(a.sun, b.sun, t), Mix(a.ambient, b.ambient, t),
                    Mix(a.grass, b.grass, t), Mix(a.path, b.path, t), a.stars + (b.stars - a.stars) * t, a.lamps + (b.lamps - a.lamps) * t };
}

static bool PathFollowsSong() { return gState == ST_PLAYING || gState == ST_PAUSED || gState == ST_COUNTDOWN; }
static bool PawsShown() { return gPaws && (PathFollowsSong() || gState == ST_RESULTS); }

// ---------------------------------------------------------------------------
// Places
// ---------------------------------------------------------------------------
// The walk passes through five places. During a song it starts in one chosen
// by the song's name and moves on every half minute or so; the menus stroll
// through all of them. Each place has its own ground, plants, props and weather.

enum Biome { BIOME_MEADOW, BIOME_BLOSSOM, BIOME_AUTUMN, BIOME_SNOW, BIOME_SEASIDE, BIOME_COUNT };
static const char* kBiomeName[BIOME_COUNT] = { "Meadow", "Blossom garden", "Autumn woods", "Snowy village", "Seaside" };
static const float kSeaLevel = -0.35f;

struct BiomeLook { Vector3 grass, path, sky; float skyMix; };

static BiomeLook LookOf(int biome)
{
    switch (biome) {
        case BIOME_BLOSSOM: return { Rgb(142, 200, 150), Rgb(228, 216, 200), Rgb(255, 206, 226), 0.20f };
        case BIOME_AUTUMN:  return { Rgb(198, 172, 98), Rgb(216, 172, 122), Rgb(255, 200, 140), 0.16f };
        case BIOME_SNOW:    return { Rgb(238, 244, 252), Rgb(160, 184, 220), Rgb(214, 226, 244), 0.34f };
        case BIOME_SEASIDE: return { Rgb(242, 224, 172), Rgb(200, 164, 124), Rgb(140, 224, 232), 0.20f };
        default:            return { Rgb(140, 196, 110), Rgb(232, 206, 160), Rgb(255, 255, 255), 0.0f };
    }
}

// Each place comes in three variations with their own landmarks and props:
//   Meadow          flower fields, farmland, riverside
//   Blossom garden  garden, stream and bridges, lantern festival
//   Autumn woods    deep woods, pumpkin patch, harvest village
//   Snowy village   village, frozen river, pine forest under the aurora
//   Seaside         beach, harbour, rocky cove
static const char* kVariantName[BIOME_COUNT][3] = {
    { "flower fields", "farmland", "riverside" },
    { "garden", "stream", "lantern festival" },
    { "deep woods", "pumpkin patch", "harvest village" },
    { "village", "frozen river", "pine forest" },
    { "beach", "harbour", "rocky cove" },
};

struct BiomeMix { int a, b; float t; int va, vb; };   // between place `a` (variation `va`) and place `b` (variation `vb`)

static int   gFirstBiome = 0;        // where the current song's journey starts
static float gBiomeSpan = 150.0f;    // world units spent in each place during a song
static int   gVariantSeed = 0;       // which variation the first stop uses
static int   gForceVariant = -1;     // screenshot option

static BiomeMix BiomeAt(float x)
{
    const bool song = PathFollowsSong();
    const float span = song ? gBiomeSpan : 60.0f;
    const float f = std::max(0.0f, x) / span;
    const int stop = (int)floorf(f), first = song ? gFirstBiome : 0, seed = song ? gVariantSeed : 0;
    const float edge = 9.0f / span;   // the last nine units blend into the next stop
    float t = std::clamp((f - (float)stop - (1.0f - edge)) / edge, 0.0f, 1.0f);
    t = t * t * (3.0f - 2.0f * t);

    BiomeMix m;
    if (song && gCfg.scenery > 0) {
        m.a = m.b = gCfg.scenery - 1;   // one place for the whole song; its variations still take turns
    } else {
        // Stepping by two visits all five places before repeating, and never puts similar ones side by side.
        m.a = (first + stop * 2) % BIOME_COUNT;
        m.b = (first + (stop + 1) * 2) % BIOME_COUNT;
    }
    m.va = gForceVariant >= 0 ? gForceVariant : (seed + stop) % 3;
    m.vb = gForceVariant >= 0 ? gForceVariant : (seed + stop + 1) % 3;
    m.t = t;
    return m;
}

static float BiomeWeight(const BiomeMix& m, int biome) { return (m.a == biome ? 1.0f - m.t : 0.0f) + (m.b == biome ? m.t : 0.0f); }
static int   BiomeNear(float x) { const BiomeMix m = BiomeAt(x); return m.t < 0.5f ? m.a : m.b; }
static int   VariantNear(float x) { const BiomeMix m = BiomeAt(x); return m.t < 0.5f ? m.va : m.vb; }

// Three variations put a river (or a frozen one) behind the path.
static bool  HasRiver(int biome, int variant)
{
    return (biome == BIOME_MEADOW && variant == 2) || (biome == BIOME_BLOSSOM && variant == 1) || (biome == BIOME_SNOW && variant == 1);
}
static float RiverWeight(const BiomeMix& m) { return (HasRiver(m.a, m.va) ? 1.0f - m.t : 0.0f) + (HasRiver(m.b, m.vb) ? m.t : 0.0f); }
static float RiverLevel(float x);

// Ground colours at world x: the place decides the hue, the time of day the shading.
static void GroundColours(float x, Vector3& grass, Vector3& path)
{
    const BiomeMix m = BiomeAt(x);
    const BiomeLook a = LookOf(m.a), b = LookOf(m.b);
    grass = Vector3Multiply(Mix(a.grass, b.grass, m.t), gShadeGrass);
    path = Vector3Multiply(Mix(a.path, b.path, m.t), gShadePath);
}

// ---------------------------------------------------------------------------
// Progress, fish and levels
// ---------------------------------------------------------------------------
// Every finished walk pays fish and experience. Fish buy things in the
// wardrobe. Experience raises the player's level; each level pays a few more
// fish, and some cats and items are rewards for reaching a level and cannot be
// bought. Only the fish, the experience, a bit per item bought and a handful
// of lifetime numbers are saved.

struct Progress {
    int songs = 0, perfects = 0, bestStreak = 0, bestRank = 9, fullCombos = 0;
    int places = 0;          // bit per place walked through
    float minutes = 0.0f;
    int fish = 0, xp = 0;
    int guided = 0;          // 1 once the guided walk has been finished
    unsigned homeOwned = 0;  // bit per piece of furniture bought
    int home[7] = { 0, 0, 0, 0, 0, 0, 0 };   // what is placed in each spot of the cat's room
    unsigned owned = 0;      // bit per item bought
    unsigned known = 0;      // bit per item already seen unlocked in the wardrobe
    uint64_t cards = 0;      // postcards: three stamps (been there, by night, no misses) for each of the fifteen places
};
static Progress gProgress;
static bool gUnlockAll = false;   // screenshot option

enum Slot { SLOT_CAT, SLOT_HAT, SLOT_NECK, SLOT_BACK, SLOT_COUNT };
enum How { HOW_FREE, HOW_BUY, HOW_LEVEL };   // owned from the start, bought with fish, or the reward for reaching a level

struct Item { int slot; const char* name; int how, amount; };   // amount: the price in fish, or the level

// Within a slot, the order here is the value stored in the settings. Cats match kCats.
static const Item kItems[] = {
    { SLOT_CAT, "Mango", HOW_FREE, 0 },
    { SLOT_CAT, "Domino", HOW_FREE, 0 },
    { SLOT_CAT, "Mochi", HOW_FREE, 0 },
    { SLOT_CAT, "Luna", HOW_LEVEL, 3 },
    { SLOT_CAT, "Pebble", HOW_LEVEL, 6 },
    { SLOT_CAT, "Cloud", HOW_LEVEL, 10 },
    { SLOT_CAT, "Midnight", HOW_LEVEL, 15 },

    { SLOT_HAT, "No hat", HOW_FREE, 0 },
    { SLOT_HAT, "Bow", HOW_FREE, 0 },
    { SLOT_HAT, "Flower crown", HOW_BUY, 80 },
    { SLOT_HAT, "Party hat", HOW_LEVEL, 5 },
    { SLOT_HAT, "Straw hat", HOW_BUY, 150 },
    { SLOT_HAT, "Beanie", HOW_BUY, 150 },
    { SLOT_HAT, "Witch hat", HOW_BUY, 250 },
    { SLOT_HAT, "Top hat", HOW_BUY, 400 },
    { SLOT_HAT, "Crown", HOW_LEVEL, 18 },
    { SLOT_HAT, "Headphones", HOW_LEVEL, 8 },
    { SLOT_HAT, "Halo", HOW_LEVEL, 20 },

    { SLOT_NECK, "Nothing", HOW_FREE, 0 },
    { SLOT_NECK, "Bell collar", HOW_FREE, 0 },
    { SLOT_NECK, "Bow tie", HOW_LEVEL, 2 },
    { SLOT_NECK, "Scarf", HOW_BUY, 100 },
    { SLOT_NECK, "Bandana", HOW_BUY, 120 },
    { SLOT_NECK, "Flower garland", HOW_BUY, 200 },

    { SLOT_BACK, "Nothing", HOW_FREE, 0 },
    { SLOT_BACK, "Backpack", HOW_BUY, 200 },
    { SLOT_BACK, "Balloon", HOW_BUY, 300 },
    { SLOT_BACK, "Wings", HOW_LEVEL, 12 },
};
const int kItemCount = (int)(sizeof(kItems) / sizeof(kItems[0]));

static int RankOf(float accuracy) { return accuracy >= 0.95f ? 0 : accuracy >= 0.88f ? 1 : accuracy >= 0.78f ? 2 : accuracy >= 0.65f ? 3 : 4; }

// Experience needed to go from `level` to the next one. Each level asks a little more.
static int XpForLevel(int level) { return 150 + 75 * (level - 1); }

// The level a lifetime amount of experience comes to. `into` and `span` describe the bar towards the next one.
static int LevelOf(int xp, int* into = nullptr, int* span = nullptr)
{
    int level = 1;
    while (xp >= XpForLevel(level)) { xp -= XpForLevel(level); level++; }
    if (into) *into = xp;
    if (span) *span = XpForLevel(level);
    return level;
}

// Fish paid for reaching `level`.
static int LevelFish(int level) { return 20 + 5 * level; }

static int SlotSize(int slot)
{
    int n = 0;
    for (const Item& it : kItems) n += it.slot == slot;
    return n;
}

// Index into kItems of the nth item of a slot.
static int ItemIndex(int slot, int n)
{
    for (int i = 0; i < kItemCount; i++)
        if (kItems[i].slot == slot && n-- == 0) return i;
    return 0;
}

static bool Unlocked(int index)
{
    if (gUnlockAll) return true;
    const Item& it = kItems[index];
    switch (it.how) {
        case HOW_BUY:   return (gProgress.owned >> index) & 1;
        case HOW_LEVEL: return LevelOf(gProgress.xp) >= it.amount;
        default:        return true;
    }
}

// The reward waiting at the lowest level above `level`, or -1 when every one has been earned.
static int NextLevelReward(int level)
{
    int best = -1;
    for (int i = 0; i < kItemCount; i++)
        if (kItems[i].how == HOW_LEVEL && kItems[i].amount > level && (best < 0 || kItems[i].amount < kItems[best].amount)) best = i;
    return best;
}

static int UnlockedCount()
{
    int n = 0;
    for (int i = 0; i < kItemCount; i++) n += Unlocked(i);
    return n;
}

// ---- Today's goals ----
// Three small goals a day, picked from the date so they are the same all day
// and need no server. Each pays fish once; all three together pay a bonus.

struct Daily {
    int day = -1;                // which day the numbers below belong to
    int walks = 0, perfects = 0, streak = 0, rank = 9, places = 0;
    float minutes = 0.0f, accuracy = 0.0f;
    int done = 0;                // bit per goal paid, bit 3 for the bonus
};
static Daily gDaily;

enum GoalType { GOAL_WALKS, GOAL_PERFECTS, GOAL_STREAK, GOAL_RANK, GOAL_MINUTES, GOAL_PLACE, GOAL_ACCURACY, GOAL_TYPES };
struct Goal { int type, amount, fish; };
static Goal gGoals[3];
static const int kGoalBonus = 50;
static int gFakeDay = -1;   // test option: pretend it is this day

static int Today()
{
    if (gFakeDay >= 0) return gFakeDay;
    const time_t now = time(nullptr);
    const struct tm* local = localtime(&now);
    return local ? (local->tm_year + 1900) * 372 + local->tm_mon * 31 + local->tm_mday : 0;
}

// Makes sure the goals and the day's numbers are today's.
static void EnsureToday()
{
    const int day = Today();
    static int built = -1;
    if (gDaily.day != day) { gDaily = Daily(); gDaily.day = day; }
    if (built == day) return;
    built = day;
    uint32_t seed = (uint32_t)day * 2654435761u;
    auto roll = [&](int n) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return (int)(seed % (uint32_t)n); };
    int types[GOAL_TYPES];
    for (int i = 0; i < GOAL_TYPES; i++) types[i] = i;
    for (int i = 0; i < 3; i++) {   // three different kinds
        std::swap(types[i], types[i + roll(GOAL_TYPES - i)]);
        Goal& g = gGoals[i];
        g.type = types[i];
        const int size = roll(2);   // a smaller or a larger version
        switch (g.type) {
            case GOAL_WALKS:    g.amount = size ? 3 : 2;     g.fish = size ? 60 : 40; break;
            case GOAL_PERFECTS: g.amount = size ? 300 : 150; g.fish = size ? 70 : 40; break;
            case GOAL_STREAK:   g.amount = size ? 50 : 30;   g.fish = size ? 60 : 40; break;
            case GOAL_RANK:     g.amount = 1;                g.fish = 50; break;
            case GOAL_MINUTES:  g.amount = size ? 10 : 5;    g.fish = size ? 70 : 40; break;
            case GOAL_PLACE:    g.amount = roll(BIOME_COUNT); g.fish = 40; break;
            default:            g.amount = 90;               g.fish = 50; break;
        }
    }
}

// How far along a goal is, in the same units as its amount (for a place or a rank: 0 or the amount).
static int GoalValue(const Goal& g)
{
    switch (g.type) {
        case GOAL_WALKS:    return gDaily.walks;
        case GOAL_PERFECTS: return gDaily.perfects;
        case GOAL_STREAK:   return gDaily.streak;
        case GOAL_RANK:     return gDaily.rank <= 1 ? g.amount : 0;
        case GOAL_MINUTES:  return (int)gDaily.minutes;
        case GOAL_PLACE:    return ((gDaily.places >> g.amount) & 1) ? 1 : 0;
        default:            return (int)(gDaily.accuracy * 100.0f + 0.001f);
    }
}
static bool GoalMet(const Goal& g) { return g.type == GOAL_PLACE ? GoalValue(g) == 1 : GoalValue(g) >= g.amount; }

static const char* GoalText(const Goal& g)
{
    const int v = std::min(GoalValue(g), g.amount);
    switch (g.type) {
        case GOAL_WALKS:    return TextFormat(L("Finish %d walks  %d/%d"), g.amount, v, g.amount);
        case GOAL_PERFECTS: return TextFormat(L("Land %d purrfect hits  %d/%d"), g.amount, v, g.amount);
        case GOAL_STREAK:   return TextFormat(L("Reach a streak of %d  (best %d)"), g.amount, v);
        case GOAL_RANK:     return "Earn an A or an S";
        case GOAL_MINUTES:  return TextFormat(L("Walk for %d minutes  %d/%d"), g.amount, v, g.amount);
        case GOAL_PLACE:    return TextFormat(L("Pass through the %s"), L(kBiomeName[g.amount]));
        default:            return TextFormat(L("Finish a walk at %d%% or better"), g.amount);
    }
}

static std::string ProgressPath() { return std::string(GetApplicationDirectory()) + "oniria.save"; }

static void LoadProgress()
{
    FILE* f = fopen(ProgressPath().c_str(), "r");
    if (!f) return;
    char key[32];
    double v;
    while (fscanf(f, "%31[^=]=%lf\n", key, &v) == 2) {
        if (!strcmp(key, "songs")) gProgress.songs = (int)v;
        else if (!strcmp(key, "perfects")) gProgress.perfects = (int)v;
        else if (!strcmp(key, "streak")) gProgress.bestStreak = (int)v;
        else if (!strcmp(key, "rank")) gProgress.bestRank = (int)v;
        else if (!strcmp(key, "full")) gProgress.fullCombos = (int)v;
        else if (!strcmp(key, "places")) gProgress.places = (int)v;
        else if (!strcmp(key, "minutes")) gProgress.minutes = (float)v;
        else if (!strcmp(key, "fish")) gProgress.fish = std::max(0, (int)v);
        else if (!strcmp(key, "xp")) gProgress.xp = std::max(0, (int)v);
        else if (!strcmp(key, "owned")) gProgress.owned = (unsigned)v;
        else if (!strcmp(key, "guided")) gProgress.guided = (int)v;
        else if (!strcmp(key, "home_owned")) gProgress.homeOwned = (unsigned)v;
        else if (!strcmp(key, "home_set")) { for (int i = 0; i < 7; i++) gProgress.home[i] = ((int)v >> (2 * i)) & 3; }
        else if (!strcmp(key, "day")) gDaily.day = (int)v;
        else if (!strcmp(key, "day_walks")) gDaily.walks = (int)v;
        else if (!strcmp(key, "day_perfects")) gDaily.perfects = (int)v;
        else if (!strcmp(key, "day_streak")) gDaily.streak = (int)v;
        else if (!strcmp(key, "day_rank")) gDaily.rank = (int)v;
        else if (!strcmp(key, "day_places")) gDaily.places = (int)v;
        else if (!strcmp(key, "day_minutes")) gDaily.minutes = (float)v;
        else if (!strcmp(key, "day_accuracy")) gDaily.accuracy = (float)v;
        else if (!strcmp(key, "day_done")) gDaily.done = (int)v;
        else if (!strcmp(key, "known")) gProgress.known = (unsigned)v;
        else if (!strcmp(key, "cards")) gProgress.cards = (uint64_t)v;   // 45 bits: exact in a double
    }
    fclose(f);
}

static void SaveProgress()
{
    if (gSim) return;
    FILE* f = fopen(ProgressPath().c_str(), "w");
    if (!f) return;
    fprintf(f, "songs=%d\nperfects=%d\nstreak=%d\nrank=%d\nfull=%d\nplaces=%d\nminutes=%.2f\nfish=%d\nxp=%d\nowned=%u\nknown=%u\nguided=%d\n",
            gProgress.songs, gProgress.perfects, gProgress.bestStreak, gProgress.bestRank, gProgress.fullCombos,
            gProgress.places, gProgress.minutes, gProgress.fish, gProgress.xp, gProgress.owned, gProgress.known, gProgress.guided);
    int homeSet = 0;
    for (int i = 0; i < 7; i++) homeSet |= (gProgress.home[i] & 3) << (2 * i);
    fprintf(f, "home_owned=%u\nhome_set=%d\ncards=%llu\n", gProgress.homeOwned, homeSet, (unsigned long long)gProgress.cards);
    fprintf(f, "day=%d\nday_walks=%d\nday_perfects=%d\nday_streak=%d\nday_rank=%d\nday_places=%d\nday_minutes=%.2f\nday_accuracy=%.4f\nday_done=%d\n",
            gDaily.day, gDaily.walks, gDaily.perfects, gDaily.streak, gDaily.rank, gDaily.places, gDaily.minutes, gDaily.accuracy, gDaily.done);
    fclose(f);
}

// Pays for an item if there are fish enough.
static bool Buy(int index)
{
    const Item& it = kItems[index];
    if (it.how != HOW_BUY || Unlocked(index) || gProgress.fish < it.amount) return false;
    gProgress.fish -= it.amount;
    gProgress.owned |= 1u << index;
    gProgress.known |= 1u << index;
    SaveProgress();
    return true;
}

// ---- The cat's room ----
// Seven spots, four choices for each; the first of each is free. Everything
// else is bought with fish, which gives them somewhere to go once the
// wardrobe is full.

enum HomeSlot { HOME_WALL, HOME_RUG, HOME_BED, HOME_PLANT, HOME_LAMP, HOME_TOY, HOME_ART, HOME_SLOTS };
struct Decor { const char* name; int price; };
static const Decor kDecor[HOME_SLOTS][4] = {
    { { "Cream walls", 0 },   { "Mint walls", 120 },    { "Rose walls", 120 },      { "Night-blue walls", 200 } },
    { { "Bare floor", 0 },    { "Round rug", 90 },      { "Striped rug", 140 },     { "Star rug", 220 } },
    { { "Cardboard box", 0 }, { "Cushion", 120 },       { "Basket bed", 220 },      { "Canopy bed", 450 } },
    { { "No plant", 0 },      { "Little cactus", 70 },  { "Potted fern", 130 },     { "Tall monstera", 260 } },
    { { "No lamp", 0 },       { "Floor lamp", 150 },    { "Paper lantern", 200 },   { "String lights", 320 } },
    { { "No toys", 0 },       { "Yarn basket", 80 },    { "Scratching post", 180 }, { "Cat tree", 500 } },
    { { "Bare wall", 0 },     { "Fish picture", 100 },  { "Bookshelf", 240 },       { "Cuckoo clock", 300 } },
};

static bool DecorOwned(int slot, int n) { return n == 0 || gUnlockAll || ((gProgress.homeOwned >> (slot * 4 + n)) & 1); }

static bool BuyDecor(int slot, int n)
{
    if (DecorOwned(slot, n) || gProgress.fish < kDecor[slot][n].price) return false;
    gProgress.fish -= kDecor[slot][n].price;
    gProgress.homeOwned |= 1u << (slot * 4 + n);
    SaveProgress();
    return true;
}

// What the walk that just ended paid.
struct Earnings {
    bool counted = false;                    // false in watch mode
    int fish = 0, xp = 0, levelFish = 0;     // levelFish: paid on top for the levels reached
    int lessonFish = 0;                      // part of `fish`: the one-time thank-you for finishing the guided walk
    int goalFish = 0, goals = 0, lastGoal = -1;   // part of `fish`: today's goals this walk completed, and how many
    int xpBefore = 0, levelBefore = 1, levelAfter = 1;
    int newStamps = 0, newCard = -1, newStamp = -1;   // postcards: stamps earned by this walk, and one of them to announce
    float at = 0.0f;                         // when the results appeared, for the counting-up
};
static Earnings gEarn;

// ---- Postcards ----
// Each of the fifteen places (five, three variations each) sends a postcard the
// first time a walk passes through it. Two more stamps go on it: one for
// passing through as night falls, one for a walk through it with no misses.
static const int kPlaces = BIOME_COUNT * 3;
static float gWalkSeen[kPlaces], gWalkNight[kPlaces];   // seconds of this walk spent in each place, and in it at night
static double gWalkLastT = 0.0;
static bool  gBakeCards = false;                         // the album was opened: render the postcards
static int   gAlbumSel = 0;
static bool  HasStamp(int place, int stamp) { return (gProgress.cards >> (place * 3 + stamp)) & 1; }
static int   StampCount() { int n = 0; for (int i = 0; i < kPlaces * 3; i++) n += (int)((gProgress.cards >> i) & 1); return n; }
static int   CardCount() { int n = 0; for (int i = 0; i < kPlaces; i++) n += HasStamp(i, 0); return n; }

static std::vector<int> gNewUnlocks;   // items earned by the song that just ended
static bool gSimCounts = false;        // screenshot option: let a simulated run earn progress

// Anything equipped that is not unlocked falls back to the default for its slot.
static void CheckEquipped()
{
    int* field[SLOT_COUNT] = { &gCfg.cat, &gCfg.hat, &gCfg.neck, &gCfg.back };
    static const int kDefault[SLOT_COUNT] = { 0, 0, 1, 0 };
    for (int slot = 0; slot < SLOT_COUNT; slot++)
        if (*field[slot] < 0 || *field[slot] >= SlotSize(slot) || !Unlocked(ItemIndex(slot, *field[slot]))) *field[slot] = kDefault[slot];
}

// Rebuilds the model as a given cat wearing given things.
static int gShown[SLOT_COUNT] = { -1, -1, -1, -1 };
static void ShowCat(int cat, int hat, int neck, int back)
{
    gShown[SLOT_CAT] = cat; gShown[SLOT_HAT] = gWearHat = hat; gShown[SLOT_NECK] = gWearNeck = neck; gShown[SLOT_BACK] = gWearBack = back;
    BuildCat(cat);
}
static void ShowEquipped() { ShowCat(gCfg.cat, gCfg.hat, gCfg.neck, gCfg.back); }

// Height of the path at world x. During a song the hills are the song's
// loudness: quiet passages are valleys, loud ones are hilltops.
static bool gIndoors = false;   // set while the cat's room is drawn: the floor there is level

static float PathHeight(float x)
{
    if (gIndoors) return 0.0f;
    if (gPaws && PathFollowsSong()) return 0.7f;   // toys roll in on the level, the same from both sides
    if (!PathFollowsSong() || gPathHeights.empty())
        return 0.55f + 0.35f * sinf(x * 0.11f) + 0.15f * sinf(x * 0.27f + 1.0f);
    const float f = x / gScroll / 0.5f;
    const int i = (int)floorf(f), last = (int)gPathHeights.size() - 1;
    const float u = f - (float)i;
    const float p0 = gPathHeights[std::clamp(i - 1, 0, last)], p1 = gPathHeights[std::clamp(i, 0, last)],
                p2 = gPathHeights[std::clamp(i + 1, 0, last)], p3 = gPathHeights[std::clamp(i + 2, 0, last)];
    return 0.5f * (2 * p1 + (p2 - p0) * u + (2 * p0 - 5 * p1 + 4 * p2 - p3) * u * u + (3 * p1 - p0 - 3 * p2 + p3) * u * u * u);
}

static float RiverLevel(float x) { return PathHeight(x) - 0.4f; }

static float GroundHeight(float x, float z)
{
    const float path = PathHeight(x);
    const float away = std::clamp((fabsf(z) - 1.0f) / 3.0f, 0.0f, 1.0f);
    const float bumps = 0.32f * sinf(x * 0.31f + z * 0.7f) + 0.22f * sinf(x * 0.13f - z * 0.45f);
    const float slope = z < 0.0f ? std::max(0.0f, -z - 3.0f) * 0.11f : -std::max(0.0f, z - 1.6f) * 0.16f;
    float h = path + away * away * (3 - 2 * away) * bumps + slope;

    if (z < 0.0f) {
        const BiomeMix m = BiomeAt(x);
        // At the seaside the land behind the path runs down a beach to a flat sea.
        const float sea = BiomeWeight(m, BIOME_SEASIDE);
        if (sea > 0.0f) {
            const float k = std::clamp((-z - 1.5f) / 6.0f, 0.0f, 1.0f), shore = k * k * (3 - 2 * k);
            const float beach = path + (kSeaLevel - path) * shore + 0.12f * bumps * (1.0f - shore);
            h += (beach - h) * sea;
        }
        // A river cuts a flat channel between z = -5 and z = -8, with banks on both sides.
        const float river = RiverWeight(m);
        if (river > 0.0f) {
            float in = std::clamp((-z - 2.6f) / 2.0f, 0.0f, 1.0f), out = std::clamp((-z - 8.4f) / 2.6f, 0.0f, 1.0f);
            in = in * in * (3 - 2 * in);
            out = out * out * (3 - 2 * out);
            h += (path - 0.4f - h) * river * in * (1.0f - out);
        }
    }
    return h;
}

static void BuildPathHeights()
{
    const int count = (int)(gSong.duration / 0.5) + 3;
    std::vector<float> level((size_t)count, 0.0f);
    const int n = (int)gSong.low.size();
    if (n == 0) { gPathHeights.assign((size_t)count, 0.5f); return; }
    const int half = (int)(2.0 / gSong.hop);
    for (int k = 0; k < count; k++) {
        const int centre = (int)((k * 0.5 - gSong.envOffset) / gSong.hop);
        const int lo = std::clamp(centre - half, 0, n - 1), hi = std::clamp(centre + half, 0, n - 1);
        float sum = 0.0f;
        for (int i = lo; i <= hi; i += 4) sum += gSong.low[i] + gSong.mid[i] + gSong.high[i];
        level[k] = sum / (float)((hi - lo) / 4 + 1);
    }
    const float lo = *std::min_element(level.begin(), level.end()), hi = *std::max_element(level.begin(), level.end());
    gPathHeights.resize((size_t)count);
    for (int k = 0; k < count; k++) {
        const float a = level[std::max(0, k - 1)], b = level[k], c = level[std::min(count - 1, k + 1)];
        gPathHeights[k] = 0.2f + 1.7f * ((a + 2 * b + c) * 0.25f - lo) / std::max(1e-4f, hi - lo);
    }
}

// ---------------------------------------------------------------------------
// Clock
// ---------------------------------------------------------------------------

// How well the game clock tracks the audio thread; reported by the end-to-end test.
static int    gClockChecks = 0, gClockSnaps = 0;
static double gClockDriftSum = 0.0, gClockDriftMax = 0.0;

static double PlayRate() { return gPlayer.rate.load(); }

// Keeps the smooth game clock locked to the audio thread without inheriting its jitter.
// While practising slowly the song moves at `PlayRate()` seconds per second.
static void SyncClock()
{
    double audio;
    if (!AudioPosition(audio)) return;
    const double rate = PlayRate();
    const double drift = audio - (NowSeconds() - gClockBase) * rate;
    gClockChecks++;
    gClockDriftSum += std::fabs(drift);
    gClockDriftMax = std::max(gClockDriftMax, std::fabs(drift));
    if (std::fabs(drift) > 0.05) { gClockBase -= drift / rate; gClockSnaps++; }
    else gClockBase -= drift * 0.02 / rate;
}

// What the player hears at real time `stamp` (the output latency is real time, not song time).
static double SongTimeAt(double stamp) { return gSim ? gSimTime : (stamp - gLatency - gClockBase) * PlayRate(); }
static double SongTime() { return SongTimeAt(NowSeconds()); }

static void SeekAndPlay(double from)
{
    if (gSim) { gSimTime = from; return; }
    std::lock_guard<std::mutex> lock(gPlayer.mutex);
    const int64_t pos = (int64_t)std::llround(from * gPlayer.sampleRate);
    gPlayer.pos.store(pos);
    gPlayer.frac = 0.0;
    StampLocked(pos);
    gClockBase = NowSeconds() - from / PlayRate();
    gPlayer.playing.store(true);
}

static void ResumePlayback()
{
    if (gSim) return;
    std::lock_guard<std::mutex> lock(gPlayer.mutex);
    const int64_t pos = gPlayer.pos.load();
    StampLocked(pos);
    gClockBase = NowSeconds() - (double)pos / gPlayer.sampleRate / PlayRate();
    gPlayer.playing.store(true);
}

// ---------------------------------------------------------------------------
// Loading
// ---------------------------------------------------------------------------

// Decodes an audio file to 16-bit stereo: FLAC through dr_flac, the rest through raylib.
static bool DecodeAudio(const std::string& path, Wave& wave, std::string& error)
{
    std::vector<uint8_t> bytes;
    if (!PlatformReadFile(path, bytes)) { error = "Could not read that file."; return false; }
    std::string ext = GetFileExtension(path.c_str()) ? GetFileExtension(path.c_str()) : "";
    for (char& ch : ext) ch = (char)tolower((unsigned char)ch);
    if (ext == ".flac") {
        unsigned channels = 0, rate = 0;
        uint64_t frames = 0;
        int16_t* pcm = DecodeFlac(bytes.data(), bytes.size(), &channels, &rate, &frames);
        wave = Wave{ (unsigned int)frames, rate, 16, channels, pcm };
        if (pcm && (frames == 0 || channels == 0)) { free(pcm); wave.data = nullptr; }
    } else {
        wave = LoadWaveFromMemory(ext.c_str(), bytes.data(), (int)bytes.size());
    }
    if (!IsWaveValid(wave)) { error = "Could not decode that file. Try MP3, OGG, WAV or FLAC."; return false; }
    WaveFormat(&wave, wave.sampleRate, 16, 2);
    return true;
}

// Puts one song's analysis after another's, `offset` seconds into the long walk.
static void AppendAnalysis(SongAnalysis& all, const SongAnalysis& a, double offset, bool first)
{
    if (first) { all = a; return; }
    for (int d = 0; d < DIFF_COUNT; d++) {
        for (size_t i = 0; i < a.charts[d].time.size(); i++) {
            all.charts[d].time.push_back(a.charts[d].time[i] + offset);
            all.charts[d].lane.push_back(a.charts[d].lane[i]);
            all.charts[d].hold.push_back(i < a.charts[d].hold.size() ? a.charts[d].hold[i] : 0.0f);
            all.charts[d].tune.resize(all.charts[d].time.size(), 0);
            all.charts[d].tune.back() = i < a.charts[d].tune.size() ? a.charts[d].tune[i] : 0;
        }
    }
    const size_t at = (size_t)std::max(0L, std::lround((offset + a.envOffset - all.envOffset) / all.hop));
    std::vector<float>* dst[4] = { &all.low, &all.mid, &all.high, &all.pulse };
    const std::vector<float>* src[4] = { &a.low, &a.mid, &a.high, &a.pulse };
    for (int k = 0; k < 4; k++) {
        dst[k]->resize(std::max(dst[k]->size(), at), 0.0f);
        dst[k]->resize(at);
        dst[k]->insert(dst[k]->end(), src[k]->begin(), src[k]->end());
    }
    const int barBase = (int)all.bars.size();
    for (LeadNote l : a.lead) { l.time += offset; l.end += offset; all.lead.push_back(l); }
    for (double b : a.beats) all.beats.push_back(b + offset);
    for (double b : a.bars) all.bars.push_back(b + offset);
    all.barEnergy.insert(all.barEnergy.end(), a.barEnergy.begin(), a.barEnergy.end());
    for (int r : a.barRepeats) all.barRepeats.push_back(r >= 0 ? r + barBase : -1);
    if (all.bpm <= 0.0) all.bpm = a.bpm;
    all.beatConfidence = std::min(all.beatConfidence, a.beatConfidence);
    all.duration = offset + a.duration;
}

// A long walk: every queued song decoded, brought to the first one's sample
// rate, analysed on its own (each has its own tempo), and laid end to end.
static void LoadWalk()
{
    std::vector<std::string> paths = gJob.walk;
    int16_t* all = nullptr;
    size_t frames = 0;
    int rate = 0;
    SongAnalysis merged;
    std::vector<double> starts;
    std::vector<std::string> names;
    int skipped = 0;
    for (const std::string& path : paths) {
        gJob.stage.store(1);
        Wave w;
        std::string error;
        if (!DecodeAudio(path, w, error)) { skipped++; continue; }
        if (rate == 0) rate = (int)w.sampleRate;
        else if ((int)w.sampleRate != rate) WaveFormat(&w, rate, 16, 2);
        const double offset = frames ? (double)frames / rate + kWalkGap : 0.0;
        if (offset + (double)w.frameCount / rate > kWalkMaxSeconds && frames) { UnloadWave(w); skipped++; continue; }
        gJob.stage.store(2);
        SongAnalysis a;
        if (!AnalyzeSong((const int16_t*)w.data, w.frameCount, 2, rate, a)) { UnloadWave(w); skipped++; continue; }
        const size_t gap = frames ? (size_t)(kWalkGap * rate) : 0, grown = frames + gap + w.frameCount;
        int16_t* bigger = (int16_t*)MemRealloc(all, (unsigned int)(grown * 2 * sizeof(int16_t)));
        if (!bigger) { UnloadWave(w); skipped++; break; }
        all = bigger;
        memset(all + frames * 2, 0, gap * 2 * sizeof(int16_t));
        memcpy(all + (frames + gap) * 2, w.data, (size_t)w.frameCount * 2 * sizeof(int16_t));
        AppendAnalysis(merged, a, offset, frames == 0);
        starts.push_back(offset);
        names.push_back(GetFileNameWithoutExt(path.c_str()));
        frames = grown;
        UnloadWave(w);
    }
    if (starts.size() < 2) {
        if (all) MemFree(all);
        gJob.error = starts.empty() ? "Could not open those songs." : "Only one of those songs could be opened; play it on its own.";
        return;
    }
    gJob.pcm.data = all;
    gJob.pcm.frames = frames;
    gJob.sampleRate = rate;
    gJob.song = std::move(merged);
    gJob.segStart = starts;
    gJob.segName = names;
    if (skipped) {   // not TextFormat: this runs on the loading thread
        char note[96];
        snprintf(note, sizeof(note), "%d of the songs were left out (unreadable, or past ten minutes)", skipped);
        gJob.note = note;
    }
}

static void LoadWorker(std::string path, bool demo)
{
    gJob.stage.store(1);
    gJob.error.clear();
    gJob.note.clear();
    gJob.segStart.clear();
    gJob.segName.clear();
    gJob.pcm.Free();
    if (!gJob.walk.empty()) {
        LoadWalk();
        if (gJob.pcm.data) gJob.loud = SongLoudness(gJob.pcm.data, gJob.pcm.frames, gJob.sampleRate);
        gJob.ok = gJob.error.empty();
        gJob.stage.store(3);
        return;
    }
    if (demo) {
        std::vector<int16_t> demoPcm;
        SynthDemoTrack(demoPcm, gJob.sampleRate);
        gJob.pcm.frames = demoPcm.size() / 2;
        gJob.pcm.data = (int16_t*)MemAlloc((unsigned int)(demoPcm.size() * sizeof(int16_t)));
        memcpy(gJob.pcm.data, demoPcm.data(), demoPcm.size() * sizeof(int16_t));
    } else {
        Wave wave;
        if (DecodeAudio(path, wave, gJob.error)) {
            gJob.pcm.data = (int16_t*)wave.data;   // take the decoder's buffer instead of copying it
            gJob.pcm.frames = wave.frameCount;
            gJob.sampleRate = wave.sampleRate;
        }
    }
    if (gJob.error.empty()) {
        gJob.stage.store(2);
        gJob.song = SongAnalysis();
        if (!AnalyzeSong(gJob.pcm.data, gJob.pcm.frames, 2, gJob.sampleRate, gJob.song))
            gJob.error = "That track is too short to play.";
        else if (gJob.song.charts[DIFF_NORMAL].time.size() < 8)
            gJob.error = "Could not find enough rhythm in that track.";
    }
    if (gJob.pcm.data) gJob.loud = SongLoudness(gJob.pcm.data, gJob.pcm.frames, gJob.sampleRate);
    gJob.ok = gJob.error.empty();
    gJob.stage.store(3);
}

// Long notes: a ball of yarn with a thread trailing behind it. Batting it and
// keeping the key down reels the thread in. Holding to the end is a bonus;
// letting go early costs nothing but that bonus.
static int    gHoldNote = -1;          // the long note being held, if any (they are always yarn, so one at a time)
static double gHoldNext = 0.0;         // when the next little reward for holding is due
static int    gHoldsDone = 0, gHoldsTotal = 0;
static float  HoldOf(int i) { return gChart && i >= 0 && i < (int)gChart->hold.size() ? gChart->hold[i] : 0.0f; }

static const int kTutorialParts = 6, kTutorialBeats = 16;   // sixteen beats a part; the first four are for reading
static int    gTutorialFirst[kTutorialParts + 1];           // the first note of each part
static int    gTutorialTries[kTutorialParts], gTutorialPart = 0;
static double gTutorialAgainUntil = -1.0;                   // song time until which "once more" is shown
static double TutorialBeat() { return DemoSixteenthSeconds() * 4.0; }
static double TutorialPartStart(int part) { return (4 + part * kTutorialBeats) * TutorialBeat(); }

// Replaces the analysed charts with the lesson. Here `lane` is the action itself.
static void BuildTutorialCharts(SongAnalysis& song)
{
    static const uint8_t kMix[12] = { 0, 1, 0, 2, 1, 3, 0, 2, 1, 3, 2, 0 };
    Chart chart;
    for (int part = 0; part < kTutorialParts; part++) {
        gTutorialFirst[part] = (int)chart.time.size();
        for (int beat = 4; beat < kTutorialBeats; beat += part == 5 ? 4 : part < 4 ? 2 : 1) {
            chart.time.push_back(TutorialPartStart(part) + beat * TutorialBeat());
            chart.lane.push_back(part == 5 ? (uint8_t)ACT_BAT : part < 4 ? (uint8_t)part : kMix[(beat - 4) % 12]);
            chart.hold.push_back(part == 5 ? (float)(2.0 * TutorialBeat()) : 0.0f);   // the last part is long notes
        }
    }
    gTutorialFirst[kTutorialParts] = (int)chart.time.size();
    for (Chart& c : song.charts) c = chart;
}

// ---- Practice ----
// After a walk the results can show how the timing went over the song, split
// into parts (eight bars each when the beat was found). Any part can then be
// practised on its own, looping, at full, three-quarter or half speed. Practice
// earns nothing and changes no records.
struct Part { double from, to; int first, end; };   // song time, and the notes [first, end)
static std::vector<Part> gParts;
static bool   gPractice = false;
static int    gPracticePart = 0, gPracticeSpeed = 0, gPracticeRuns = 0;
static float  gPracticeLast = -1.0f, gPracticeShown = -9.0f;    // accuracy of the last run, and when it was announced
static std::vector<float> gPracticeBest;                      // per part, best practice run; -1 if not practised
static const float  kPracticeRate[3] = { 1.0f, 0.75f, 0.5f };
static const double kPracticeLead = 1.6;                      // seconds of song before the part starts
static int    gResultsPage = 0;                               // 0 the walk, 1 timing and practice
static bool   gSimHuman = false;                              // screenshot option: the simulated player is a little human

// The walk's results, kept while practising so they can be shown again afterwards.
struct WalkResult { int count[4] = {}, score = 0, maxCombo = 0, holdsDone = 0, holdsTotal = 0; std::vector<uint8_t> state; std::vector<float> error; };
static WalkResult gWalk;

static void StartGame();

#ifdef __EMSCRIPTEN__
// The browser build has no threads: a load runs on the page's thread, after
// the loading screen has been drawn once.
static struct { bool pending = false; int wait = 0; std::string path; bool demo = false; } gWebLoad;
static void DeferLoad(const std::string& path, bool demo) { gWebLoad.pending = true; gWebLoad.wait = 2; gWebLoad.path = path; gWebLoad.demo = demo; }
#endif

static void BeginLoad(const std::string& path, bool demo)
{
    if (gState == ST_LOADING) return;
    gPlayer.playing.store(false);
    gLobbyPlaying = false;
    if (gJob.stage.load() != 0 || gJob.thread.joinable()) {   // the lobby's music is still loading: wait for it
        gPending.on = true; gPending.walk = false; gPending.demo = demo; gPending.tutorial = gWantTutorial; gPending.path = path;
        gPending.name = gWantTutorial ? "How to play" : demo ? "Demo track" : GetFileNameWithoutExt(path.c_str());
        gWantTutorial = false;
        gError.clear();
        gState = ST_LOADING;
        return;
    }
    gError.clear();
    gJob.name = demo ? "Demo track" : GetFileNameWithoutExt(path.c_str());
    if (const SongEntry* known = demo ? nullptr : FindSong(path)) gJob.name = known->name;   // as renamed on the shelf
    gJob.path = demo ? kDemoKey : path;
    gJob.walk.clear();
    gJobTutorial = demo && gWantTutorial;
    gWantTutorial = false;
    if (gJobTutorial) { gJob.name = "How to play"; gJob.path = kTutorialKey; }
    gState = ST_LOADING;
    if (gSim) { LoadWorker(path, demo); return; }
#ifdef __EMSCRIPTEN__
    DeferLoad(path, demo);
#else
    gJob.thread = std::thread(LoadWorker, path, demo);
#endif
}

static void BeginLoadWalk()
{
    if (gState == ST_LOADING || gQueue.size() < 2) return;
    gPlayer.playing.store(false);
    gLobbyPlaying = false;
    if (gJob.stage.load() != 0 || gJob.thread.joinable()) {   // the lobby's music is still loading: wait for it
        gPending.on = true; gPending.walk = true; gPending.tutorial = false;
        gPending.name = TextFormat(L("A long walk: %d songs"), (int)gQueue.size());
        gError.clear();
        gState = ST_LOADING;
        return;
    }
    gError.clear();
    gNotice.clear();
    gJob.walk = gQueue;
    gJob.name = TextFormat(L("A long walk: %d songs"), (int)gQueue.size());
    gJob.path = kWalkKey;
    gJobTutorial = false;
    gState = ST_LOADING;
    if (gSim) { LoadWorker("", false); return; }
#ifdef __EMSCRIPTEN__
    DeferLoad(std::string(), false);
#else
    gJob.thread = std::thread(LoadWorker, std::string(), false);
#endif
}

static std::string LobbyKey(const std::string& path) { return path == kTutorialKey ? std::string(kDemoKey) : path; }   // the lesson plays over the demo track

static void FinishLoad()
{
    if (gJob.thread.joinable()) gJob.thread.join();
    gJob.stage.store(0);
    bool quiet = gJobQuiet;
    gJobQuiet = false;
    if (quiet && gState == ST_LOADING) {   // a walk was picked while the lobby was loading its music
        const bool same = gJob.ok && !gPending.walk && !gPending.tutorial && gJob.path == (gPending.demo ? std::string(kDemoKey) : gPending.path);
        if (same) quiet = false;   // it was loading that very song: use it
        else {
            gJob.pcm.Free();
            const bool walk = gPending.walk, demo = gPending.demo, tutorial = gPending.tutorial;
            const std::string path = gPending.path;
            gPending.on = false;
            gState = ST_SONGS;
            if (walk) BeginLoadWalk();
            else { gWantTutorial = tutorial; BeginLoad(path, demo); }
            return;
        }
        gPending.on = false;
    }
    if (!gJob.ok) {
        gJob.pcm.Free();
        if (quiet) { gLobbyFailed = gJob.path; return; }   // the lobby just stays quiet
        gError = gJob.error;
        gState = ST_SONGS;
        return;
    }
    if (quiet && LobbyKey(gLobbyWant) != gJob.path) { gJob.pcm.Free(); return; }   // something else was chosen meanwhile
    {
        Pcm previous;
        {
            std::lock_guard<std::mutex> lock(gPlayer.mutex);
            previous = gPlayer.pcm;
            gPlayer.pcm = gJob.pcm;
            gPlayer.frames = (int64_t)gPlayer.pcm.frames;
        }
        gJob.pcm = Pcm();
        previous.Free();   // the song that was loaded before
    }
    if (!gSim) {
        if (gPlayer.hasStream && gPlayer.sampleRate != gJob.sampleRate) {
            UnloadAudioStream(gPlayer.stream);
            gPlayer.hasStream = false;
        }
        gPlayer.sampleRate = gJob.sampleRate;
        if (!gPlayer.hasStream) {
            gPlayer.stream = LoadAudioStream((unsigned)gPlayer.sampleRate.load(), 32, 2);
            SetAudioStreamCallback(gPlayer.stream, FeedAudio);
            PlayAudioStream(gPlayer.stream);
            gPlayer.hasStream = true;
        }
    }
    gPlayer.sampleRate = gJob.sampleRate;
    gSong = std::move(gJob.song);
    gSongName = gJob.name;
    gSongPath = gJob.path;
    gSongLoud = gJob.loud;
    gSegStart = gJob.segStart;
    gSegName = gJob.segName;
    {   // move the hit sounds to the song's key (its major scale, which a minor key shares with its relative major)
        const int major = (gSong.keyTonic + (gSong.keyMinor ? 3 : 0)) % 12;
        gKeyShift = gSong.keyConfidence >= 0.5f ? (major <= 6 ? major : major - 12) : 0;
    }
    gPlayer.rate.store(1.0);
    if (quiet) {   // lobby music: in place, and UpdateLobby starts it from its best part
        if (SongEntry* e = FindSong(gSongPath); e && e->duration <= 0.0f && !gSim) { e->duration = (float)gSong.duration; SaveLibrary(); }
        gTutorial = false;
        BuildPathHeights();
        gLobbyPlaying = false;
        return;
    }
    if (!gJob.note.empty()) gNotice = gJob.note;
    if (gSongPath == kWalkKey) gQueue.clear();
    gTutorial = gJobTutorial;
    if (gTutorial) BuildTutorialCharts(gSong);
    else if (!gSim && gSongPath != kWalkKey) RememberSong(gSongPath, gSongName, (float)gSong.duration);
    if (!gTutorial && gSongPath != kWalkKey) gMenuSel = 0;
    BuildPathHeights();
    gPractice = false;
    StartGame();   // straight into the walk: the song list already showed everything about it
}

// Starts loading lobby music without leaving the screen.
static void BeginQuietLoad(const std::string& key)
{
    const bool demo = key == kDemoKey;
    const SongEntry* e = FindSong(key);
    gJob.name = demo ? "Demo track" : e ? e->name : GetFileNameWithoutExt(key.c_str());
    gJob.path = key;
    gJob.walk.clear();
    gJobTutorial = false;
    gJobQuiet = true;
    if (gSim) { LoadWorker(demo ? std::string() : key, demo); FinishLoad(); return; }
    gJob.thread = std::thread(LoadWorker, demo ? std::string() : key, demo);
}

// Where lobby music starts: the beginning of the four bars around the song's
// most intense bar, as long as enough of the song is left after it.
static double LobbyStart()
{
    const std::vector<double>& bars = gSong.bars;
    const std::vector<float>& energy = gSong.barEnergy;
    if (bars.size() >= 8 && energy.size() >= bars.size() / 2) {
        int best = -1;
        for (int i = 0; i < (int)std::min(bars.size(), energy.size()); i++) {
            if (bars[i] < gSong.duration * 0.15 || bars[i] > gSong.duration * 0.7) continue;
            if (best < 0 || energy[i] > energy[best]) best = i;
        }
        if (best >= 0) {
            best -= best % 4;
            if (gSong.duration - bars[best] > 20.0) return bars[best];
        }
    }
    return gSong.duration > 60.0 ? gSong.duration * 0.3 : 0.0;
}

namespace intro { static bool Opening(); }   // see intro.h

static bool InLobby()
{
    return gState == ST_INTRO ? intro::Opening() : gState == ST_MENU || gState == ST_SONGS || gState == ST_WARDROBE || gState == ST_HOME || gState == ST_ALBUM || gState == ST_SETTINGS;
}

// Runs the lobby music: loads what is wanted, fades it in and out, loops it.
// Returns the song time while it plays, for the scene to move to.
static double UpdateLobby(float dt)
{
    gLobbyLive = false;
#ifdef __EMSCRIPTEN__
    return 0.0;   // the browser trial has no lobby music
#endif
    if (gJobQuiet && gJob.stage.load() == 3 && gState != ST_LOADING) FinishLoad();
    if (!InLobby()) {   // a walk has the player now, or the calibration needs quiet
        if (gLobbyPlaying && gState == ST_CALIBRATE) gPlayer.playing.store(false);
        gLobbyPlaying = false;
        gLobbyGain = 0.0f;
        return 0.0;
    }
    const std::string want = LobbyKey(gLobbyWant);
    const bool have = !want.empty() && want == gSongPath && !gTutorial;
    if (have && !gLobbyPlaying) {
        if (gNowPlayingName != gSongName || gScene.time - gNowPlayingAt > 30.0f) gNowPlayingAt = gScene.time;   // say what is playing
        gNowPlayingName = gSongName;
        gLobbyFrom = LobbyStart();
        gPlayer.rate.store(1.0);
        SeekAndPlay(gLobbyFrom);
        gLobbyPlaying = true;
        gLobbyGain = 0.0f;
    }
    const float target = have ? 1.0f : 0.0f;
    gLobbyGain += (target - gLobbyGain) * std::min(1.0f, dt * (target > gLobbyGain ? 1.2f : 7.0f));
    double t = 0.0;
    if (gLobbyPlaying) {
        if (gSim) gSimTime += dt; else SyncClock();
        t = SongTime();
        if (t > gSong.duration - 0.25) { SeekAndPlay(gLobbyFrom); t = gLobbyFrom; gLobbyGain = 0.0f; }   // round again
        gLobbyLive = true;
        if (!have && gLobbyGain < 0.03f) { gPlayer.playing.store(false); gLobbyPlaying = false; gLobbyLive = false; }
    }
    if (!have && !gLobbyPlaying && !want.empty() && want != gLobbyFailed && gJob.stage.load() == 0 && !gJob.thread.joinable() &&
        gScene.time - gLobbyWantAt > 0.45f)
        BeginQuietLoad(want);
    return t;
}

// ---------------------------------------------------------------------------
// Gameplay
// ---------------------------------------------------------------------------

// Splits the chart into parts to look at and practise: eight bars each when
// the beat grid was found, otherwise about twenty seconds each. Parts with only
// a few notes are joined to the one before.
static void BuildParts()
{
    gParts.clear();
    const Chart& c = *gChart;
    const int n = (int)c.time.size();
    if (n == 0) return;
    std::vector<double> cuts;
    if (gSong.bars.size() >= 12) {
        for (size_t k = 0; k < gSong.bars.size(); k += 8) cuts.push_back(gSong.bars[k]);
    } else {
        const int count = std::clamp((int)std::lround(gSong.duration / 20.0), 2, 12);
        for (int k = 0; k < count; k++) cuts.push_back(gSong.duration * k / count);
    }
    cuts[0] = 0.0;
    cuts.push_back(gSong.duration + 1.0);
    for (size_t k = 0; k + 1 < cuts.size(); k++) {
        const int first = (int)(std::lower_bound(c.time.begin(), c.time.end(), cuts[k]) - c.time.begin());
        const int end = (int)(std::lower_bound(c.time.begin(), c.time.end(), cuts[k + 1]) - c.time.begin());
        if (end - first < 6 && !gParts.empty()) { gParts.back().to = cuts[k + 1]; gParts.back().end = end; continue; }
        if (end == first) continue;
        gParts.push_back(Part{ cuts[k], cuts[k + 1], first, end });
    }
    if (gParts.size() > 1 && gParts[0].end - gParts[0].first < 6) {   // a thin first part joins the second
        gParts[1].from = gParts[0].from;
        gParts[1].first = gParts[0].first;
        gParts.erase(gParts.begin());
    }
    gParts.back().to = std::min(gParts.back().to, gSong.duration);
    gPracticeBest.assign(gParts.size(), -1.0f);
}

// Accuracy over a part's notes, counting anything unanswered as a miss.
static float PartAccuracy(const Part& p, int* misses = nullptr)
{
    float sum = 0.0f;
    int count = 0, missed = 0;
    for (int i = p.first; i < p.end && i < (int)gNoteState.size(); i++) {
        const int st = gNoteState[i];
        if (st == 5) continue;
        count++;
        if (st >= 1 && st <= 3) sum += kAccWeight[st - 1]; else missed++;
    }
    if (misses) *misses = missed;
    return count ? sum / count : 1.0f;
}

// Practising a part: a mouse that was first hit before the part begins is not in it.
static bool PawStray(int i, int first)
{
    if (!gPaws) return false;
    while (i >= first && gPawPrev[i] >= 0) i = gPawPrev[i];
    return i < first;
}

static Chart gPlayChart;   // what is played: the chart, less the second notes of chords if those are turned off

// ---- Two Paws: the chart ----
// A difficulty's chart, turned into one for two paws. Thumps come from the left
// and cracks from the right, so a plain kick and snare alternates; light sounds
// take the side the last toy did not, or now and then the same one again. Where
// a stretch has only one kind of drum the beat decides instead: one and three on
// the left, two and four on the right. Where the melody leads, the paws go with
// it: to the right when it goes up, to the left when it goes down. Chords become
// one toy.
//
// The mouse visits every six to twelve seconds, where the music gives it a
// reason: when it gets louder, before it changes, at the end of a phrase. It goes
// back and forth on the beat, more times the more intense the bar is; on Zoomies
// other toys keep coming to the free paw meanwhile, and it can end in a quick
// volley. A long note is one high, slow lob that lasts as long as the sound does.
struct PawsChart { Chart chart; std::vector<int> prev, next; std::vector<uint8_t> sound; };

static PawsChart BuildPawsChart(const SongAnalysis& song, int diff, const std::vector<double>& segStart)
{
    static const double kSoon[DIFF_COUNT] = { 0.40, 0.20, 0.17 };    // the same paw is not asked again faster than this
    static const double kRest[DIFF_COUNT] = { 6.0, 5.0, 4.5 };       // between two visits of the mouse
    static const uint32_t kAgain[DIFF_COUNT] = { 0, 25, 45 };        // how many light sounds in a hundred stay on the same side
    struct Toy { double time; int action, visit, tune; };            // visit: which of the mouse's, or -1; tune: the lane of a note of the melody, or -1
    struct Visit { std::vector<double> hits; double score; };
    const Chart& from = song.charts[diff];
    const std::vector<double>& beats = song.beats;
    const std::vector<double>& bars = song.bars;
    const bool grid = bars.size() >= 4 && beats.size() >= 8;

    std::vector<Toy> toys;
    for (size_t i = 0; i < from.time.size(); i++)
        if (toys.empty() || from.time[i] > toys.back().time + 1e-6) toys.push_back(Toy{ from.time[i], i < from.tune.size() && from.tune[i] ? (int)ACT_SWAT : kLaneAction[diff][from.lane[i]], -1, i < from.tune.size() && from.tune[i] ? (int)from.lane[i] : -1 });
    const std::vector<Toy> heard = toys;   // every sound the chart follows
    const auto soundAt = [&](double t) {   // what is heard there, or -1
        for (auto it = std::lower_bound(heard.begin(), heard.end(), t - 0.07, [](const Toy& toy, double v) { return toy.time < v; }); it != heard.end() && it->time < t + 0.07; ++it)
            if (it->action == ACT_HOP || it->action == ACT_BAT || std::next(it) == heard.end() || std::next(it)->time >= t + 0.07) return it->action;
        return -1;
    };

    // Where in the music a moment is.
    std::vector<int> barBeat;   // the beat each bar starts on
    for (double b : bars) barBeat.push_back((int)(std::lower_bound(beats.begin(), beats.end(), b - 0.01) - beats.begin()));
    struct Where { int bar, sixteenth; };
    const auto where = [&](double t) {
        if (!grid) return Where{ (int)(t / 2.0), 0 };
        const int bar = std::max(0, (int)(std::upper_bound(bars.begin(), bars.end(), t + 0.03) - bars.begin()) - 1);
        const int beat = std::clamp((int)(std::upper_bound(beats.begin(), beats.end(), t + 0.03) - beats.begin()) - 1, 0, (int)beats.size() - 2);
        return Where{ bar, std::max(0, 4 * (beat - barBeat[bar]) + (int)std::lround(4.0 * (t - beats[beat]) / (beats[beat + 1] - beats[beat]))) };
    };

    // Everywhere the mouse could come, and how good a moment each would be.
    std::vector<Visit> choices;
    const size_t segments = std::max<size_t>(1, segStart.size());
    const auto segmentEnd = [&](double t) { for (double v : segStart) if (v > t + 0.05) return v - 0.2; return song.duration; };
    for (size_t g = 0; grid && g < segments; g++) {   // each song of a long walk counts its own bars
        const double start = g < segStart.size() ? segStart[g] : 0.0, end = g + 1 < segStart.size() ? segStart[g + 1] : 1e9;
        const int b0 = (int)(std::lower_bound(bars.begin(), bars.end(), start - 0.05) - bars.begin()), b1 = (int)(std::lower_bound(bars.begin(), bars.end(), end - 0.05) - bars.begin());
        const auto energy = [&](int b) { return b >= 0 && b < (int)song.barEnergy.size() ? song.barEnergy[b] : 0.5f; };
        for (int b = b0; b < b1; b++) {
            const float e = energy(b), before = b >= b0 + 2 ? 0.5f * (energy(b - 1) + energy(b - 2)) : e, after = b + 1 < b1 ? energy(b + 1) : e;
            for (int half = 0; half <= 2; half += 2) {   // from the first beat of the bar, or the third
                const int at = barBeat[b] + half;
                if (at + 1 >= (int)beats.size()) break;
                const double beat = beats[at + 1] - beats[at];
                const int step = beat < 0.38 ? 2 : 1;   // fast songs: every other beat, so the flight can be followed
                const uint32_t seed = Hash(b - b0, half + diff * 5 + 31);
                int want = diff == DIFF_GENTLE ? (e > 0.75f ? 3 : 2) : diff == DIFF_NORMAL ? (e > 0.75f ? 4 : e > 0.4f ? 3 : 2) : (e > 0.4f ? 4 : 3);
                if (want > 2 && seed % 3 == 0) want--;
                Visit v;
                for (int k = 0; k < want && at + step * k < (int)beats.size(); k++) {
                    const double t = beats[at + step * k];
                    if (k > 0 && (t - v.hits.back() > 1.5 * step * beat || t > segmentEnd(start))) break;   // the beat stops, or the song does
                    v.hits.push_back(t);
                }
                if (diff == DIFF_INTENSE && v.hits.size() >= 3 && e > 0.4f && 0.5 * step * beat >= 0.24 && (seed >> 5) % 2) v.hits.push_back(v.hits.back() + 0.5 * step * beat);
                if (v.hits.size() < 2) continue;
                int sounded = 0;
                for (double t : v.hits) sounded += soundAt(t) >= 0;
                if (sounded * 2 < (int)v.hits.size()) continue;   // a breather in the music stays one
                v.score = 0.5 * (e - before) + 0.35 * std::fabs(after - e) + (half == 0 && (b - b0) % 4 == 3 ? 0.3 : 0.0) + 0.25 * sounded / v.hits.size() + 0.2 * Hash01(b - b0, half + 77);
                choices.push_back(v);
            }
        }
    }
    if (!grid)   // no steady beat: two toys a comfortable moment apart can be the mouse
        for (size_t i = 0; i + 1 < heard.size(); i++) {
            const double gap = heard[i + 1].time - heard[i].time;
            if (gap >= 0.42 && gap <= 1.0 && heard[i + 1].time < segmentEnd(heard[i].time)) choices.push_back(Visit{ { heard[i].time, heard[i + 1].time }, (double)Hash01((int)i, 5) });
        }
    for (size_t i = 0; i < from.time.size(); i++) {   // a sound that is held: a lob that lasts as long
        if (i >= from.hold.size() || from.hold[i] <= 0.0f) continue;
        double land = from.time[i] + from.hold[i];
        if (grid) {
            const auto it = std::lower_bound(beats.begin(), beats.end(), land);
            if (it != beats.end() && (it == beats.begin() || *it - land < land - *(it - 1))) land = *it;
            else if (it != beats.begin()) land = *(it - 1);
        }
        if (land - from.time[i] >= 0.8 && land - from.time[i] <= 1.8 && land < segmentEnd(from.time[i])) choices.push_back(Visit{ { from.time[i], land }, 0.8 });
    }
    std::sort(choices.begin(), choices.end(), [](const Visit& a, const Visit& c) { return a.hits[0] < c.hits[0]; });

    // The best moment in each few seconds, with a rest between visits.
    std::vector<Visit> visits;
    double open = 4.5;
    for (;;) {
        const Visit* best = nullptr;
        for (const Visit& v : choices) {
            if (v.hits[0] < open) continue;
            if (v.hits[0] > open + 6.0) { if (!best) best = &v; break; }
            if (!best || v.score > best->score) best = &v;
        }
        if (!best) break;
        visits.push_back(*best);
        open = best->hits.back() + kRest[diff];
    }
    for (int id = 0; id < (int)visits.size(); id++) {   // make room for it
        const std::vector<double>& hits = visits[id].hits;
        const double first = hits[0] - std::max(0.2, 0.4 * std::min(0.6, hits[1] - hits[0])), last = hits.back() + std::max(0.2, 0.4 * std::min(0.6, hits.back() - hits[hits.size() - 2]));
        double kept = -1.0;
        toys.erase(std::remove_if(toys.begin(), toys.end(), [&](const Toy& toy) {
            if (toy.visit >= 0 || toy.time <= first || toy.time >= last) return false;
            if (diff == DIFF_INTENSE)   // something for the free paw while it flies
                for (size_t k = 0; k + 1 < hits.size(); k++)
                    if (toy.time > hits[k] + 0.22 && toy.time < hits[k + 1] - 0.22 && toy.time > kept + 0.22) { kept = toy.time; return false; }
            return true;
        }), toys.end());
        for (double t : hits) toys.push_back(Toy{ t, soundAt(t), id, -1 });
        std::sort(toys.begin(), toys.end(), [](const Toy& a, const Toy& c) { return a.time < c.time; });
    }

    // Stretches of eight bars where nearly every drum is the same one.
    std::vector<int> thumps, cracks;
    for (const Toy& toy : heard) {
        const size_t stretch = (size_t)where(toy.time).bar / 8;
        if (thumps.size() <= stretch) { thumps.resize(stretch + 1); cracks.resize(stretch + 1); }
        thumps[stretch] += toy.action == ACT_HOP;
        cracks[stretch] += toy.action == ACT_BAT;
    }

    PawsChart out;
    out.prev.assign(toys.size(), -1);
    out.next.assign(toys.size(), -1);
    double lastAt[2] = { -9.0, -9.0 };
    int last = 1, run = 0, visit = -1, visitLast = -1;   // sides: 0 left, 1 right
    int tuneLane = -1, tuneSide = 1;                     // where the last note of the melody was
    double tuneAt = -9.0;
    const double unit = song.bpm > 0.0 ? 5.0 / song.bpm : 0.001;   // a twelfth of a beat: beats are found to a few milliseconds, and those must not decide
    const auto since = [&](double t, int side) { return std::round((t - lastAt[side]) / unit) * unit + 1e-6; };
    for (int i = 0; i < (int)toys.size(); i++) {
        const Toy& toy = toys[i];
        const Where w = where(toy.time);
        int side = 1 - last;
        if (toy.visit >= 0 && toy.visit == visit) {   // the mouse, back on the other side
            side = 1 - (out.chart.lane[visitLast] == ACT_BAT ? 0 : 1);
            out.prev[i] = visitLast;
            out.next[visitLast] = i;
            visitLast = i;
        } else if (toy.visit < 0 && visit >= 0 && toy.time < visits[visit].hits.back()) {   // while it flies: the paw that sent it
            side = out.chart.lane[visitLast] == ACT_BAT ? 0 : 1;
        } else {
            const size_t stretch = (size_t)w.bar / 8;
            const int drums = thumps[stretch] + cracks[stretch];
            if (toy.tune >= 0) {
                side = tuneLane < 0 || toy.time - tuneAt > 3.0 ? (toy.tune >= 2 ? 1 : 0) : toy.tune > tuneLane ? 1 : toy.tune < tuneLane ? 0 : tuneSide;
                tuneLane = toy.tune;
                tuneAt = toy.time;
            } else if (grid && drums >= 6 && std::max(thumps[stretch], cracks[stretch]) > drums * 3 / 4) {
                if (w.sixteenth % 4 == 0) side = (w.sixteenth / 4) & 1;
                else if (Hash(w.sixteenth, (int)stretch * 7 + 13) % 100 < kAgain[diff]) side = last;
            }
            else if (toy.action == ACT_HOP) side = 0;
            else if (toy.action == ACT_BAT) side = 1;
            else if (toy.action >= 0 && Hash(w.sixteenth, (int)stretch * 7 + 13) % 100 < kAgain[diff]) side = last;   // the same place in the bar does the same all through a stretch
            if ((since(toy.time, side) < kSoon[diff] || (side == last && run >= 4)) && since(toy.time, 1 - side) > since(toy.time, side) - (run >= 4 ? 9.0 : 0.0)) side = 1 - side;
            if (toy.tune >= 0) tuneSide = side;
            if (toy.visit >= 0) { visit = toy.visit; visitLast = i; }
        }
        run = side == last ? run + 1 : 1;
        last = side;
        lastAt[side] = toy.time;
        out.chart.time.push_back(toy.time);
        out.chart.lane.push_back((uint8_t)(side == 0 ? ACT_BAT : ACT_SWAT));   // the action itself, as in the lesson
        out.chart.hold.push_back(0.0f);
        out.sound.push_back((uint8_t)(toy.action >= 0 ? toy.action : ACT_SWAT));
    }
    return out;
}

static void StartGame()
{
    gPaws = gCfg.paws && !gTutorial;
    if (gPaws) {
        const PawsChart paws = BuildPawsChart(gSong, gCfg.diff, gSegStart);
        gPlayChart = paws.chart;
        gPawPrev = paws.prev;
        gPawNext = paws.next;
        gPawSound = paws.sound;
    } else gPlayChart = gSong.charts[gCfg.diff];
    gRallyClean = false;
    gRallyAge = gPawOops = 9.0f;
    gPawAge[0] = gPawAge[1] = 9.0f;
    gScroll = (gPaws ? kPawsScroll : kScrollBase) * gCfg.speed;
    if (!gCfg.chords && !gTutorial && !gPaws) {
        Chart one;
        for (size_t i = 0; i < gPlayChart.time.size(); i++) {
            if (i > 0 && gPlayChart.time[i] == gPlayChart.time[i - 1]) continue;
            one.time.push_back(gPlayChart.time[i]);
            one.lane.push_back(gPlayChart.lane[i]);
            one.hold.push_back(i < gPlayChart.hold.size() ? gPlayChart.hold[i] : 0.0f);
            one.tune.push_back(i < gPlayChart.tune.size() ? gPlayChart.tune[i] : 0);
        }
        gPlayChart = one;
    }
    gChart = &gPlayChart;
    const size_t n = gChart->time.size();
    gNoteState.assign(n, 0);
    gNoteWhen.assign(n, 0.0f);
    gNoteError.assign(n, NAN);
    gNoteAction.resize(n);
    for (size_t i = 0; i < n; i++) gNoteAction[i] = gTutorial || gPaws ? gChart->lane[i] : (uint8_t)kLaneAction[gCfg.diff][gChart->lane[i]];
    gHoldNote = -1;
    gHoldsDone = gHoldsTotal = 0;
    for (size_t i = 0; i < n; i++)
        if (HoldOf((int)i) > 0.0f) { gNoteAction[i] = ACT_BAT; gHoldsTotal++; }   // every long note is yarn
    EnsureToday();   // so the places this walk passes count for today's goals
    memset(gTutorialTries, 0, sizeof(gTutorialTries));
    gTutorialPart = 0;
    gTutorialAgainUntil = -1.0;
    if (gTutorial && !gSim) gCfg.watch = false;   // a lesson is for playing
    gHead = gTail = 0;
    gScore = gCombo = gMaxCombo = 0;
    memset(gCount, 0, sizeof(gCount));
    memset(gHeld, 0, sizeof(gHeld));
    for (Spark& s : gSparks) s.life = 0.0f;
    for (Ring& r : gRings) r.age = 9.0f;
    for (Bloom& b : gBlooms) b.x = -1e9f;
    gStreak = gJoy = gJoyKick = 0.0f;
    gMilestoneAge = 9.0f;
    gCatnip = 0.0f;
    gCatnipUntil = -kLeadIn;   // not on yet, not even in the lead-in
    gCatnipStart = -9.0f;
    gCatnipCount = 0;
    for (HitMark& m : gHitMarks) m.at = -99.0f;
    gBloomMark = (float)(-kLeadIn) * gScroll;
    for (Impact& hit : gImpacts) hit.age = 9.0f;
    gRig = CameraRig();
    gEdgePower = 0.0f;
    gNewBest = false;

    // The journey: each song starts somewhere of its own and moves on every half minute or so.
    uint32_t nameHash = 2166136261u;
    for (unsigned char c : gSongName) nameHash = (nameHash ^ c) * 16777619u;
    gFirstBiome = (int)(nameHash % BIOME_COUNT);
    gVariantSeed = (int)((nameHash >> 8) % 3);
    const int places = std::clamp((int)std::lround(gSong.duration / 30.0), 1, (int)BIOME_COUNT);
    gBiomeSpan = (float)(gSong.duration / places) * gScroll;
    gJudgeKind = -1;
    gCatAction = -1;
    gLatency = kBaseLatency + gCfg.offsetMs / 1000.0;
    if (gLog) {   // the robot's plan: mostly on time, some a little late, every 25th skipped
        gRobotPlan.resize(n);
        gRobotDid.assign(n, 0.0f);
        for (size_t i = 0; i < n; i++)
            gRobotPlan[i] = i % 25 == 24 ? NAN : 0.012f * sinf((float)i * 1.7f) + (i % 7 == 3 ? 0.06f : 0.0f);
        if (gTutorial)   // in the lesson, let the whole first part go by, to see it offered again
            for (int i = 0; i < gTutorialFirst[1]; i++) gRobotPlan[i] = NAN;
    }
    gScene.envIndex = -1;
    if (gPractice && gPracticePart < (int)gParts.size()) {
        // Only this part's notes are on the path; the rest of the song plays on unasked.
        const Part& part = gParts[gPracticePart];
        for (size_t i = 0; i < n; i++)
            if ((int)i < part.first || (int)i >= part.end || PawStray((int)i, part.first)) gNoteState[i] = 5;
        gHead = gTail = part.first;
        gPlayer.rate.store(kPracticeRate[gPracticeSpeed]);
        if (gLog) gRobotBackTo.store(part.first);
        SeekAndPlay(part.from - kPracticeLead);
    } else {
        gPractice = false;
        gPlayer.rate.store(1.0);
        BuildParts();
        memset(gWalkSeen, 0, sizeof(gWalkSeen));
        memset(gWalkNight, 0, sizeof(gWalkNight));
        gWalkLastT = -kLeadIn;
        SeekAndPlay(-kLeadIn);
    }
    gState = ST_PLAYING;
}

// From the timing page: keep the walk's results aside and practise a part.
static void StartPractice()
{
    gWalk.state = gNoteState;
    gWalk.error = gNoteError;
    memcpy(gWalk.count, gCount, sizeof(gCount));
    gWalk.score = gScore; gWalk.maxCombo = gMaxCombo; gWalk.holdsDone = gHoldsDone; gWalk.holdsTotal = gHoldsTotal;
    gPractice = true;
    gPracticeRuns = 0;
    gPracticeLast = -1.0f;
    gPracticeShown = -9.0f;
    StartGame();
}

// Back from practice to the timing page, with the walk's results as they were.
static void EndPractice()
{
    gPlayer.playing.store(false);
    gPlayer.rate.store(1.0);
    gPractice = false;
    gNoteState = gWalk.state;
    gNoteError = gWalk.error;
    memcpy(gCount, gWalk.count, sizeof(gCount));
    gScore = gWalk.score; gMaxCombo = gWalk.maxCombo; gHoldsDone = gWalk.holdsDone; gHoldsTotal = gWalk.holdsTotal;
    gHoldNote = -1;
    gResultsPage = 1;
    gEarn.at = gScene.time - 10.0f;   // the pay has already been counted up
    gState = ST_RESULTS;
}

// Two Paws: which side a toy comes to, and where the paw meets it.
static int PawSide(int i) { return gNoteAction[i] == ACT_SWAT ? 1 : -1; }
static Vector3 PawSpot(int side)
{
    const float x = gScene.worldX + side * kPawReach;
    return Vector3{ x, PathHeight(x) + 0.32f, 0.3f };
}
static bool PawWasHit(int i) { return gNoteState[i] >= 1 && gNoteState[i] <= 3; }
static bool PawWasSent(int i) { return gNoteState[i] >= 1 && gNoteState[i] <= 4; }        // missed, the mouse bumps the cushion and hops on over by itself
static bool PawInPlay(int i) { return gPawPrev[i] < 0 || PawWasSent(gPawPrev[i]); }      // it only comes back once it has been sent
static int  PawNextLive(int i) { const int k = gPawNext[i]; return k >= 0 && gNoteState[k] != 5 ? k : -1; }   // unless that is not part of what is played
static float PawFlightTime(int i) { return std::max(0.05f, (float)gChart->time[i] - gNoteWhen[gPawPrev[i]]); }
static float PawFlightHeight(int i)   // a lob goes high, a volley just clears the ears
{
    const float h = std::clamp(kRallyHeight * sqrtf(PawFlightTime(i) / 0.5f), 1.9f, 3.0f);
    return gNoteState[gPawPrev[i]] == 4 ? std::max(1.9f, 0.8f * h) : h;
}
static float PawRollSpeed() { return kPawSpeed[gCfg.diff] * gCfg.speed; }

// A toy still to be hit, at song time t. Both sides take the same time to arrive.
static Vector3 PawPosition(int i, double t)
{
    const int side = PawSide(i), prev = gPawPrev[i];
    const float left = (float)(gChart->time[i] - t);
    Vector3 at = PawSpot(side);
    if (left <= 0.0f) { at.x += side * std::max(left, -0.2f) * PawRollSpeed() * 0.4f; return at; }   // late: it creeps on towards the cushion
    if (prev >= 0 && PawWasSent(prev)) {   // in the air, from the paw that sent it to the one that waits
        const float u = std::clamp(1.0f - left / PawFlightTime(i), 0.0f, 1.0f);
        const Vector3 from = PawSpot(-side);
        at.x = from.x + (at.x - from.x) * u * u * (3.0f - 2.0f * u);   // up first, then across: clear of the cat's face
        at.y += PawFlightHeight(i) * 4.0f * u * (1.0f - u);
        return at;
    }
    at.x += side * left * PawRollSpeed();
    at.y = PathHeight(at.x) + 0.32f;
    return at;
}

// Where a note's object stands in the world.
static Vector3 NotePosition(int i)
{
    if (gPaws) return PawPosition(i, gSongNow);
    static const float kHeight[ACT_COUNT] = { 0.0f, 0.25f, 1.5f, 1.62f };
    const int action = gNoteAction[i];
    const float x = (float)gChart->time[i] * gScroll + kReach + (action == ACT_HOP ? 0.15f : 0.0f);
    return Vector3{ x, PathHeight(x) + kHeight[action], 0.0f };
}

static void AddSpark(Vector3 pos, Vector3 vel, Vector3 col, float life, int kind, float size, float gravity)
{
    gSparks[gNextSpark++ % kSparkCount] = Spark{ pos, vel, col, life, life, size, gravity, kind };
}

static void AddBloom(float x, float z)
{
    // Flowers in front of the path stay small so they never cover what is on it.
    const float size = z > 0.0f ? 0.55f + Rand01() * 0.3f : 1.1f + Rand01() * 0.9f;
    gBlooms[gNextBloom++ % kBloomCount] = Bloom{ x, z, gScene.time, (int)(Rand01() * 4.0f) & 3, size };
}

static void Burst(Vector3 at, Vector3 col, int count)
{
    for (int i = 0; i < count; i++) {
        const float a = Rand01() * 2 * kPi, speed = 1.2f + Rand01() * 2.2f;
        AddSpark(at, Vector3{ cosf(a) * speed + 1.5f, fabsf(sinf(a)) * speed + 1.0f, (Rand01() - 0.5f) * 1.5f },
                 Mix(col, Vector3{ 1, 1, 1 }, Rand01() * 0.5f), 0.35f + Rand01() * 0.35f, SPARK_SHARD, 0.1f, 7.0f);
    }
}

// Stars that pop outwards and hearts that float up, around `at`.
static void Celebrate(Vector3 at, int stars, int hearts)
{
    static const Vector3 kStar[3] = { { 1.0f, 0.93f, 0.55f }, { 1.0f, 0.8f, 0.86f }, { 0.8f, 0.93f, 1.0f } };
    for (int i = 0; i < stars; i++) {
        const float a = Rand01() * 2 * kPi, speed = 1.4f + Rand01() * 2.4f;
        AddSpark(at, Vector3{ cosf(a) * speed + 1.2f, fabsf(sinf(a)) * speed + 0.8f, (Rand01() - 0.5f) * 1.2f },
                 kStar[i % 3], 0.5f + Rand01() * 0.35f, SPARK_STAR, 0.13f + Rand01() * 0.1f, 4.5f);
    }
    for (int i = 0; i < hearts; i++)
        AddSpark(Vector3{ at.x + (Rand01() - 0.5f) * 0.7f, at.y + Rand01() * 0.3f, at.z + 0.2f },
                 Vector3{ (Rand01() - 0.5f) * 1.2f, 1.1f + Rand01() * 0.9f, 0 }, Vector3{ 1.0f, 0.52f, 0.64f },
                 0.9f + Rand01() * 0.5f, SPARK_HEART, 0.12f + Rand01() * 0.06f, -0.5f);
}

static void AddRing(Vector3 pos, Vector3 col, float size, float life, bool upright, float delay = 0.0f)
{
    gRings[gNextRing++ % kRingCount] = Ring{ pos, -delay, life, size, col, upright };
}

static void Judge(int note, double error, double t)
{
    const double e = std::fabs(error);
    const int j = e <= kPerfect ? J_PERFECT : e <= kGreat ? J_GREAT : J_GOOD;
    const int action = gNoteAction[note];
    gNoteState[note] = (uint8_t)(j + 1);
    gNoteWhen[note] = (float)t;
    gNoteError[note] = (float)error;
    gCount[j]++;
    gCombo++;
    gMaxCombo = std::max(gMaxCombo, gCombo);
    const bool catnip = CatnipOn(t);
    gScore += (int)std::lround(kPoints[j] * (1.0 + std::min(gCombo, 100) * 0.02) * (catnip ? 2.0 : 1.0));
    gHitMarks[gNextHitMark++ % 16] = HitMark{ (float)error, gScene.time };
    gLastError = (float)error;
    if (!catnip && !gTutorial) {
        gCatnip = std::min(1.0f, gCatnip + (j == J_PERFECT ? 1.0f / 32.0f : j == J_GREAT ? 1.0f / 64.0f : 0.0f));
        if (gCatnip >= 1.0f) {
            // Eight bars from here, or sixteen seconds without a beat grid.
            double until = t + 16.0;
            const auto& bars = gSong.bars;
            if (bars.size() > 2) {
                const size_t at = (size_t)(std::upper_bound(bars.begin(), bars.end(), t) - bars.begin());
                until = at + 8 < bars.size() ? bars[at + 8] : gSong.duration;
            }
            gCatnipUntil = until;
            gCatnipStart = gScene.time;
            gCatnip = 0.0f;   // it fills again from nothing
            gCatnipCount++;
            PlaySfx(SFX_MILESTONE, HitPitch(0.0f) + 12.0f, 1.8f * HitLevel());
            KickCamera(0.0f, 0.0f, 0.0f, 38.0f);
            if (gLog) fprintf(gLog, "catnip: gauge full at %.2f s, double points until %.2f s\n", t, until);
        }
    }
    gStreak += j == J_PERFECT ? 1.0f : j == J_GREAT ? 0.6f : 0.3f;
    gJudgeKind = j;
    gJudgeAge = 0.0f;
    gComboPop = 1.0f;
    if (HoldOf(note) > 0.0f) { gHoldNote = note; gHoldNext = t + 0.15; }

    if (gLog && note < (int)gRobotPlan.size()) {
        // `error` is note time minus press time, so a press meant to be 10 ms late should measure -10 ms.
        const double meant = -(double)gRobotPlan[note] * 1000.0, sent = -(double)gRobotDid[note] * 1000.0, measured = error * 1000.0;
        const double off = std::fabs(measured - sent);   // what the input path itself adds
        gHitErrorSum += off;
        gHitErrorMax = std::max(gHitErrorMax, off);
        gHitErrorCount++;
        fprintf(gLog, "hit   note %3d  key %s  meant %+6.1f ms  sent %+6.1f ms  measured %+6.1f ms  -> %s\n", note, ActionKey(action), meant, sent, measured,
                j == J_PERFECT ? "purrfect" : j == J_GREAT ? "nice" : "ok");
    }

    const float power = j == J_PERFECT ? 1.0f : j == J_GREAT ? 0.65f : 0.4f;
    const Vector3 colour = kActionColor[action], white = { 1, 1, 1 };
    Vector3 at = gPaws ? PawSpot(PawSide(note)) : NotePosition(note);
    const float ground = PathHeight(at.x);
    at.y += 0.2f;
    int rally = 0;   // how many times the mouse had already been hit
    if (gPaws) for (int k = gPawPrev[note]; k >= 0; k = gPawPrev[k]) rally++;
    Burst(at, colour, j == J_PERFECT ? 8 : j == J_GREAT ? 6 : 4);

    const float semitones = HitPitch(0.0f);
    const bool mouse = gPaws && (gPawPrev[note] >= 0 || gPawNext[note] >= 0);
    const float pan = gPaws ? PawSide(note) * kPawPan : 0.0f, touch = j == J_PERFECT ? 1.0f : j == J_GREAT ? 0.9f : 0.75f;   // even a loose hit is a hit
    if (mouse) {   // always the kalimba, climbing as it goes back and forth, in fifths and octaves that fit any key; and a squeak as it takes off
        static const float kRallyPitch[5] = { -12.0f, -5.0f, 0.0f, 7.0f, 12.0f };
        PlayHit(PawSide(note) < 0 ? 0 : 1, 0.75f * touch, semitones, pan);
        PlaySfx(SFX_SWAT, semitones + kRallyPitch[std::min(rally, 4)], (gCfg.hitSet == 0 ? 3.2f : 1.6f) * HitLevel() * touch, pan);
        if (PawNextLive(note) >= 0) PlaySfx(SFX_SQUEAK, 1.5f * rally, 2.5f * HitLevel(), pan);
    } else PlayHit(gPaws ? gPawSound[note] : action, touch, semitones, pan, !gPaws && note < (int)gChart->tune.size() && gChart->tune[note]);   // with two paws, the sound the drum would have on a walk

    // The camera answers each action differently: it bounces with a hop,
    // lunges with a bat, tips with a swat and sways with a bell.
    gRig.flip = -gRig.flip;
    const float kick = 1.5f * power;
    if (gPaws) KickCamera(PawSide(note) * 2.0f * kick, 0.0f, 0.0f, (9.0f + 5.0f * rally) * kick);   // the same push to either side
    else switch (action) {
        case ACT_HOP:  KickCamera(0.0f, 2.4f * kick, 0.0f, -7.0f * kick); break;
        case ACT_BAT:  KickCamera(2.8f * kick, 0.0f, 0.0f, 17.0f * kick); break;
        case ACT_SWAT: KickCamera(0.0f, 1.6f * kick, 0.3f * kick * gRig.flip, 9.0f * kick); break;
        case ACT_RING: KickCamera(0.0f, 0.0f, 0.5f * kick * gRig.flip, 11.0f * kick); break;
    }

    // On screen: a burst of streaks, a ring bursting towards the camera, glowing edges.
    gImpacts[gNextImpact++ % kImpactCount] = Impact{ at, 0.0f, action, j };
    gEdgeColour = colour;
    gEdgePower = std::max(gEdgePower, power);
    AddRing(at, Mix(colour, white, 0.4f), 0.45f + 0.5f * power, 0.28f, true);
    if (gPaws) {
        for (int i = 0; i < 4; i++)   // a puff of fluff, back the way it came
            AddSpark(at, Vector3{ PawSide(note) * (1.5f + Rand01() * 2.5f), (Rand01() - 0.2f) * 2.0f, 0 }, Mix(colour, white, 0.6f), 0.25f, SPARK_PUFF, 0.05f + Rand01() * 0.05f, 0.0f);
        if (mouse && rally == 0) gRallyClean = true;
        int worst = j;
        for (int k = gPawPrev[note]; k >= 0; k = gPawPrev[k]) worst = std::max(worst, (int)gNoteState[k] - 1);
        if (rally > 0 && PawNextLive(note) < 0 && worst < J_MISS && gRallyClean) {   // the last hit of a whole rally: it is sent flying for good
            gScore += (int)std::lround(200.0 * (rally + 1) * kAccWeight[worst] * (1.0 + std::min(gCombo, 100) * 0.02) * (catnip ? 2.0 : 1.0));
            if (!catnip) gCatnip = std::min(1.0f, gCatnip + 0.125f);
            gRallyShown = rally + 1;
            gRallyAge = 0.0f;
            PlaySfx(SFX_TWINKLE, HitPitch(7.0f), 2.2f * HitLevel());
            Celebrate(at, 8, 3);
            AddRing(at, Vector3{ 1.0f, 0.93f, 0.6f }, 1.5f, 0.5f, true, 0.05f);
            if (gLog) fprintf(gLog, "rally note %3d  the mouse was sent back %d time(s) and away\n", note, rally);
        }
    } else switch (action) {
        case ACT_HOP:    // dust where the cat took off
            for (int i = 0; i < 5; i++)
                AddSpark(Vector3{ at.x - 0.9f + Rand01() * 0.5f, ground + 0.1f, (Rand01() - 0.5f) * 0.8f },
                         Vector3{ -0.4f - Rand01() * 0.8f, 0.3f + Rand01() * 0.5f, 0 }, Vector3{ 0.93f, 0.86f, 0.74f }, 0.5f, SPARK_PUFF, 0.16f + Rand01() * 0.1f, -0.3f);
            break;
        case ACT_BAT:    // a puff of wool
            for (int i = 0; i < 4; i++)
                AddSpark(at, Vector3{ 0.5f + Rand01() * 1.5f, (Rand01() - 0.3f) * 1.2f, 0 }, Mix(colour, white, 0.6f), 0.4f, SPARK_PUFF, 0.12f + Rand01() * 0.08f, 0.0f);
            break;
        case ACT_SWAT:   // sparkling dust off the wings
            Celebrate(at, 3, 0);
            break;
        case ACT_RING:   // the sound itself, as rings
            AddRing(at, colour, 1.0f, 0.5f, true, 0.06f);
            AddRing(at, colour, 1.5f, 0.6f, true, 0.14f);
            break;
    }

    if (j == J_PERFECT) {
        // A perfect hit always gets stars, rings of light on the path and two new flowers (seen, not heard: the song stays in front).
        gJoyKick = 1.0f;
        if (gPaws) Celebrate(at, 4 + (int)(gJoy * 2.0f), gJoy > 0.3f ? 1 : 0);   // a few less: the next toys roll in right through them
        else Celebrate(at, 5 + (int)(gJoy * 4.0f), gJoy > 0.3f ? 1 + (int)(gJoy * 2.0f) : 0);
        if (!gPaws) {   // with two paws the next toy's ring is already closing there
            AddRing(Vector3{ at.x, ground + 0.04f, 0 }, Vector3{ 1.0f, 0.96f, 0.8f }, 1.8f, 0.45f, false);
            AddRing(Vector3{ at.x, ground + 0.04f, 0 }, Vector3{ 1.0f, 0.96f, 0.8f }, 2.6f, 0.6f, false, 0.08f);
        }
        if (!gPaws || gCount[J_PERFECT] % 4 == 0) {   // the cushion drifts slowly: a flower for every hit would grow into a hedge
            AddBloom(at.x + (Rand01() - 0.5f) * 0.8f, -1.25f - Rand01() * 0.7f);
            AddBloom(at.x + (Rand01() - 0.5f) * 0.8f, 1.8f + Rand01() * 0.6f);
        }
    }

    if (gCombo == 10 || gCombo == 25 || gCombo == 50 || (gCombo >= 100 && gCombo % 50 == 0)) {
        gMilestone = gCombo;
        gMilestoneAge = 0.0f;
        PlaySfx(SFX_MILESTONE, HitPitch(0.0f), 2.0f * HitLevel());
        KickCamera(0.0f, 0.0f, 0.0f, 42.0f);   // lean in for the big moments
        Celebrate(Vector3{ gScene.worldX + 0.4f, PathHeight(gScene.worldX) + 1.4f, 0.2f }, 10, 8);
    }
}

static void Miss(int note, double t)
{
    gNoteState[note] = 4;
    gNoteWhen[note] = (float)t;
    gCount[J_MISS]++;
    gCombo = 0;
    gStreak = 0.0f;
    if (!CatnipOn(t)) gCatnip = std::max(0.0f, gCatnip - 0.1f);
    gJudgeKind = J_MISS;
    gJudgeAge = 0.0f;
    CatDo(ACT_STUMBLE);
    if (gPaws && gPawNext[note] >= 0 && gChart->time[gPawNext[note]] - t < 0.25)   // no time to hop over: it got away, and that is one miss, not one for every hit left
        for (int k = gPawNext[note]; k >= 0; k = gPawNext[k]) if (!gNoteState[k]) gNoteState[k] = 5;
    PlaySfx(SFX_MISS, 0.0f, 3.0f * HitLevel());
    if (gLog) fprintf(gLog, "miss  note %3d  key %s%s\n", note, ActionKey(gNoteAction[note]),
                      note < (int)gRobotPlan.size() && std::isnan(gRobotPlan[note]) ? "  (on purpose)" : "  (NOT PLANNED)");
    gRig.flip = -gRig.flip;
    KickCamera(1.6f * gRig.flip, 0.0f, 0.35f * gRig.flip, -4.0f);   // a little wobble
    gEdgeColour = Vector3{ 0.6f, 0.62f, 0.75f };
    gEdgePower = std::max(gEdgePower, 0.6f);
}

// The player asked for `action` at song time `t`: the cat does it, and the
// earliest matching object within reach is judged.
static void Press(int action, double t)
{
    gScene.glow[action] = 1.0f;
    CatDo(action);
    const int n = (int)gChart->time.size();
    for (int i = gHead; i < n; i++) {
        const double d = gChart->time[i] - t;
        if (d > kGood) break;
        if (gNoteState[i] || gNoteAction[i] != action || d < -kGood) continue;
        Judge(i, d, t);
        return;
    }
    if (gPaws) {   // nothing in reach: the key answers all the same
        const int side = action == ACT_SWAT ? 1 : -1;
        gRallyClean = false;
        for (int i = gHead; i < n && gChart->time[i] - t < 0.25; i++) {   // a toy is right there, on the other side
            if (gNoteState[i] || gNoteAction[i] == action || !PawInPlay(i) || gChart->time[i] - t < -kGood) continue;
            gPawOops = 0.0f;
            if (!CatnipOn(t)) gCatnip = std::max(0.0f, gCatnip - 0.03f);
            PlaySfx(SFX_MISS, 5.0f, 2.2f * HitLevel(), side * kPawPan);
            const Vector3 at = PawSpot(side);
            for (int k = 0; k < 3; k++) AddSpark(at, Vector3{ side * (0.4f + Rand01()), 0.4f + Rand01() * 0.6f, 0 }, Vector3{ 0.75f, 0.76f, 0.85f }, 0.3f, SPARK_PUFF, 0.07f + Rand01() * 0.04f, 0.0f);
            return;
        }
        PlayEmptyHit(side < 0 ? 0 : 2, side * kPawPan);
        return;
    }
    PlayEmptyHit(action);
}

static float Accuracy()
{
    const int judged = gCount[0] + gCount[1] + gCount[2] + gCount[3];
    if (judged == 0) return 1.0f;
    return (gCount[0] * kAccWeight[0] + gCount[1] * kAccWeight[1] + gCount[2] * kAccWeight[2]) / (float)judged;
}

static void FinishGame()
{
    gPlayer.playing.store(false);
    for (size_t i = 0; i < gNoteState.size(); i++)
        if (!gNoteState[i]) { gNoteState[i] = 4; gCount[J_MISS]++; }
    gEndJoy = std::clamp((Accuracy() - 0.6f) / 0.35f, 0.0f, 1.0f) * 0.85f;
    gNewBest = false;
    gNewUnlocks.clear();
    gEarn = Earnings();
    gEarn.at = gScene.time;
    gEarn.xpBefore = gProgress.xp;
    gEarn.levelBefore = gEarn.levelAfter = LevelOf(gProgress.xp);
    if (!gCfg.watch && !gSim) {
        if (gPaws) gCfg.pawsPlayed++;
        if (SongEntry* e = FindSong(gSongPath)) {
            float& best = gPaws ? e->pawsBest[gCfg.diff] : e->best[gCfg.diff];
            if (Accuracy() > best) {
                gNewBest = best >= 0.0f;
                best = Accuracy();
                (gPaws ? e->pawsScore : e->score)[gCfg.diff] = gScore;
                SaveLibrary();
            }
        }
    }
    if ((!gCfg.watch && !gSim) || gSimCounts) {
        std::vector<bool> before;
        for (int i = 0; i < kItemCount; i++) before.push_back(Unlocked(i));
        const int notes = gCount[0] + gCount[1] + gCount[2] + gCount[3];
        const bool clean = notes > 0 && gCount[J_MISS] == 0;
        const float minutes = (float)(gSong.duration / 60.0), acc = notes > 0 ? Accuracy() : 0.0f;

        // Lifetime numbers.
        gProgress.songs++;
        gProgress.perfects += gCount[J_PERFECT];
        gProgress.bestStreak = std::max(gProgress.bestStreak, gMaxCombo);
        gProgress.bestRank = std::min(gProgress.bestRank, RankOf(acc));
        if (clean) gProgress.fullCombos++;
        gProgress.minutes += minutes;

        // Pay. Both grow with the length of the song and how well it went, and a little with the difficulty,
        // so any way of playing earns: a long relaxed walk pays about as much as a short demanding one.
        static const float kDiffPay[DIFF_COUNT] = { 1.0f, 1.15f, 1.3f };
        static const int kRankFish[5] = { 20, 12, 6, 3, 0 };
        gEarn.counted = true;
        gEarn.xp = 10 + (int)lroundf(minutes * 100.0f * acc * kDiffPay[gCfg.diff]);
        gEarn.fish = 5 + (int)lroundf(minutes * 30.0f * acc * acc * kDiffPay[gCfg.diff]) + kRankFish[RankOf(acc)] + (clean ? 15 : 0) + (gNewBest ? 5 : 0);
        // Today's goals.
        EnsureToday();
        gDaily.walks++;
        gDaily.perfects += gCount[J_PERFECT];
        gDaily.streak = std::max(gDaily.streak, gMaxCombo);
        gDaily.rank = std::min(gDaily.rank, RankOf(acc));
        gDaily.minutes += minutes;
        gDaily.accuracy = std::max(gDaily.accuracy, acc);
        for (int i = 0; i < 3; i++) {
            if (((gDaily.done >> i) & 1) || !GoalMet(gGoals[i])) continue;
            gDaily.done |= 1 << i;
            gEarn.goalFish += gGoals[i].fish;
            gEarn.goals++;
            gEarn.lastGoal = i;
        }
        if ((gDaily.done & 7) == 7 && !(gDaily.done & 8)) { gDaily.done |= 8; gEarn.goalFish += kGoalBonus; }
        gEarn.fish += gEarn.goalFish;

        if (gTutorial && !gProgress.guided) {
            gProgress.guided = 1;
            gEarn.lessonFish = 50;
            gEarn.fish += gEarn.lessonFish;
        }
        // Postcards.
        for (int place = 0; place < kPlaces; place++) {
            if (gWalkSeen[place] < 4.0f) continue;
            const bool want[3] = { true, gWalkNight[place] >= 4.0f, clean };
            for (int stamp = 0; stamp < 3; stamp++) {
                if (!want[stamp] || HasStamp(place, stamp)) continue;
                gProgress.cards |= 1ull << (place * 3 + stamp);
                gEarn.newStamps++;
                if (gEarn.newCard < 0 || stamp == 0) { gEarn.newCard = place; gEarn.newStamp = stamp; }
            }
        }
        gProgress.xp += gEarn.xp;
        gEarn.levelAfter = LevelOf(gProgress.xp);
        for (int level = gEarn.levelBefore + 1; level <= gEarn.levelAfter; level++) gEarn.levelFish += LevelFish(level);
        gProgress.fish += gEarn.fish + gEarn.levelFish;

        for (int i = 0; i < kItemCount; i++)
            if (!before[i] && Unlocked(i)) gNewUnlocks.push_back(i);
        SaveProgress();
    }
    for (Bloom& b : gBlooms) b.x = -1e9f;
    gResultsPage = 0;
    gState = ST_RESULTS;
    SaveSettings();
}

static void UpdatePlaying(double t)
{
    // Timestamped key events from the raw input thread; per-frame polling until it proves itself.
    LaneKeyEvent events[32];
    const int n = PlatformPollKeys(events, 32);
    if (n > 0) gRawKeys = true;
    const int actions = gTutorial || gPaws ? 4 : kActionCount[gCfg.diff];
    // With two paws, both keys of a hand (and both of its arrows, or half of the pad) are the same paw.
    const auto means = [](int lane) { return !gPaws ? lane : lane < 2 ? (int)ACT_BAT : (int)ACT_SWAT; };
    if (!gCfg.watch) {
        for (int i = 0; i < n; i++) {
            if (events[i].lane >= actions) continue;
            gHeld[means(events[i].lane)] = events[i].down;
            if (events[i].down) Press(means(events[i].lane), SongTimeAt(events[i].time));
        }
        if (!gRawKeys) {
            bool held[ACT_COUNT] = {};
            for (int a = 0; a < actions; a++) {
                if (Key(gCfg.keys[a]) || Key(kKeyB[a])) Press(means(a), t);
                held[means(a)] |= IsKeyDown(gCfg.keys[a]) || IsKeyDown(kKeyB[a]);
            }
            for (int a = 0; a < actions; a++) gHeld[a] = held[a];
        }
        for (int a = 0; a < actions; a++)   // pad presses are read once a frame, so they are stamped with the frame's time
            if (!gPaws && PadLanePressed(a)) Press(a, t);
        if (gPaws) for (int side = -1; side <= 1; side += 2) if (PadPawPressed(side)) Press(side < 0 ? ACT_BAT : ACT_SWAT, t);
    }

    if (gHoldNote >= 0) {   // a long note in progress
        const double from = gChart->time[gHoldNote], end = from + HoldOf(gHoldNote);
        const bool down = gCfg.watch || gHeld[ACT_BAT] || PadLaneDown(ACT_BAT);
        const Vector3 at = { gScene.worldX + kReach, PathHeight(gScene.worldX + kReach) + 0.4f, 0.0f };
        if (t >= end - 0.15 && down) {          // kept to the end (letting go a touch early still counts)
            gScore += 250;
            gHoldsDone++;
            gStreak += 0.5f;
            gJoyKick = 1.0f;
            PlaySfx(SFX_TWINKLE, HitPitch(7.0f), 2.2f * HitLevel());
            Burst(at, kActionColor[ACT_BAT], 8);
            AddRing(at, kActionColor[ACT_BAT], 1.1f, 0.5f, true);
            if (gLog) fprintf(gLog, "hold  note %3d  kept down for the whole %.2f s -> bonus\n", gHoldNote, HoldOf(gHoldNote));
            gNoteWhen[gHoldNote] = (float)t;   // the ball rolls off now
            gHoldNote = -1;
        } else if (!down || t >= end) {
            if (gLog) fprintf(gLog, "hold  note %3d  let go after %.2f s of %.2f s -> no bonus, no penalty\n", gHoldNote, t - from, HoldOf(gHoldNote));
            gNoteWhen[gHoldNote] = (float)t;
            gHoldNote = -1;
        } else if (t >= gHoldNext) {            // a little something for every moment held
            gHoldNext += 0.15;
            gScore += 12;
            Burst(at, kActionColor[ACT_BAT], 1);
            const int step = (int)((t - from) / 0.3);
            if (((int)((t - from) / 0.3) & 1) == 0) PlaySfx(SFX_TWINKLE, HitPitch(SfxStreakSemitones(step)), 0.4f * HitLevel());
        }
    }

    const int total = (int)gChart->time.size();
    if (gCfg.watch) {
        for (int i = gHead; i < total && gChart->time[i] <= t; i++)
            if (!gNoteState[i]) {
                if (gSimHuman) {   // pictures of the timing page need a player who is not perfect: a bit late, a bit loose, a few misses
                    const float r = Hash01(i, 7919), u = Hash01(i, 104729);
                    const bool hard = i % 97 > 60;   // one stretch goes worse
                    if (r < (hard ? 0.12f : 0.035f)) continue;
                    const double e = -0.014 + (u - 0.5) * (hard ? 0.17 : 0.07);
                    if (std::fabs(e) > kGood) continue;
                    gScene.glow[gNoteAction[i]] = 1.0f; CatDo(gNoteAction[i]); Judge(i, e, t);
                    continue;
                }
                gScene.glow[gNoteAction[i]] = 1.0f; CatDo(gNoteAction[i]); Judge(i, 0.0, t);
            }
    }
    while (gHead < total && (gNoteState[gHead] || gChart->time[gHead] < t - kGood)) {
        if (!gNoteState[gHead]) Miss(gHead, t);
        gHead++;
    }
    while (gTail < total && gChart->time[gTail] < t - 3.5) gTail++;
    if ((!gCfg.watch || gSimCounts) && !gPractice) {   // remember where the walk has been
        gProgress.places |= 1 << BiomeNear(gScene.worldX);
        gDaily.places |= 1 << BiomeNear(gScene.worldX);
        if (t >= 0.0 && t <= gSong.duration) {
            const int place = BiomeNear(gScene.worldX) * 3 + VariantNear(gScene.worldX);
            const float step = (float)std::clamp(t - gWalkLastT, 0.0, 0.1);
            gWalkSeen[place] += step;
            if (gScene.day > 0.72f) gWalkNight[place] += step;
        }
    }
    gWalkLastT = t;
    if (gTutorial && !gCfg.watch && gTutorialPart < kTutorialParts && t >= TutorialPartStart(gTutorialPart + 1)) {
        // The lesson waits for the player: a part where fewer than half the things were answered is
        // played again, twice at most, before moving on.
        const int first = gTutorialFirst[gTutorialPart], end = gTutorialFirst[gTutorialPart + 1];
        int answered = 0;
        for (int i = first; i < end; i++) answered += gNoteState[i] >= 1 && gNoteState[i] <= 3;
        if (answered * 2 < end - first && gTutorialTries[gTutorialPart] < 2) {
            gTutorialTries[gTutorialPart]++;
            for (int i = first; i < end; i++) {
                if (gNoteState[i]) gCount[gNoteState[i] - 1]--;
                gNoteState[i] = 0;
            }
            if (gLog) {
                fprintf(gLog, "lesson: part %d had %d of %d answered at %.2f s, playing it again from %.2f s\n", gTutorialPart + 1, answered, end - first, t,
                        TutorialPartStart(gTutorialPart));
                for (int i = first; i < end && i < (int)gRobotPlan.size(); i++) gRobotPlan[i] = 0.0f;
                gRobotBackTo.store(first);
            }
            gHead = first;
            gTail = std::min(gTail, first);
            gCombo = 0;
            SeekAndPlay(TutorialPartStart(gTutorialPart));
            gTutorialAgainUntil = TutorialPartStart(gTutorialPart) + 4.0 * TutorialBeat();
            return;
        }
        gTutorialPart++;
    }
    if (gPractice && gPracticePart < (int)gParts.size()) {
        const Part& part = gParts[gPracticePart];
        if (t > part.to + 0.4 || t > gSong.duration + 0.3) {
            // One run of the part is done: say how it went, and go round again.
            int misses = 0;
            gPracticeLast = PartAccuracy(part, &misses);
            gPracticeBest[gPracticePart] = std::max(gPracticeBest[gPracticePart], gPracticeLast);
            gPracticeRuns++;
            gPracticeShown = gScene.time;
            if (gLog) fprintf(gLog, "practice: run %d of part %d (%.2f-%.2f s, %d notes) at %.0f%% speed: %.1f%% in time, %d missed\n", gPracticeRuns,
                              gPracticePart + 1, part.from, part.to, part.end - part.first, kPracticeRate[gPracticeSpeed] * 100.0f, gPracticeLast * 100.0f, misses);
            for (int i = part.first; i < part.end; i++) { gNoteState[i] = PawStray(i, part.first) ? 5 : 0; gNoteError[i] = NAN; }
            memset(gCount, 0, sizeof(gCount));
            gScore = gCombo = 0;
            gStreak = 0.0f;
            gHoldNote = -1;
            gHead = gTail = part.first;
            if (gLog) gRobotBackTo.store(part.first);
            SeekAndPlay(part.from - kPracticeLead);
        }
        return;
    }
    if (t > gSong.duration + 0.6) FinishGame();
}

// ---------------------------------------------------------------------------
// Scene update
// ---------------------------------------------------------------------------

static float RoomMood();
static double BeatPos(double t);

static void UpdateScene(float dt, double t)
{
    Scene& s = gScene;
    float bass, mid, high, pulse = 0.0f;
    const bool live = (gState == ST_PLAYING || gLobbyLive) && !gSong.low.empty();
    if (live) {
        const int count = (int)gSong.low.size();
        int i = (int)std::floor((t - gSong.envOffset) / gSong.hop);
        if (i < 0) {
            bass = mid = high = 0.0f;
            s.envIndex = -1;
        } else {
            i = std::min(i, count - 1);
            bass = gSong.low[i]; mid = gSong.mid[i]; high = gSong.high[i];
            // Frames are longer than envelope samples: take the strongest pulse since last frame.
            for (int k = std::max(s.envIndex + 1, i - 12); k <= i; k++) pulse = std::max(pulse, gSong.pulse[k]);
            s.envIndex = i;
        }
    } else if (gState == ST_PAUSED || gState == ST_COUNTDOWN) {
        bass = mid = high = 0.1f;
    } else {
        // No music: a slow heartbeat keeps the world gently alive.
        bass = 0.4f; mid = 0.4f; high = 0.4f + 0.2f * sinf(s.time * 1.7f);
        pulse = expf(-fmodf(s.time, 0.9f) / 0.9f * 6.0f) * 0.5f;
    }
    auto follow = [dt](float& cur, float target, float up, float down) {
        cur += (target - cur) * std::min(1.0f, dt * (target > cur ? up : down));
    };
    follow(s.bass, bass, 30.0f, 8.0f);
    follow(s.mid, mid, 20.0f, 6.0f);
    follow(s.high, high, 25.0f, 9.0f);
    s.beat = std::max(s.beat * expf(-dt * 6.0f), pulse);
    if (gState == ST_PLAYING && CatnipOn(t)) {   // catnip: a trail of sparkles behind the cat, and the edges glow pink on the beat
        static float trail = 0.0f;
        trail -= dt;
        if (trail <= 0.0f) {
            trail = 0.04f;
            static const Vector3 kTrail[3] = { { 1.0f, 0.6f, 0.8f }, { 1.0f, 0.9f, 0.5f }, { 0.6f, 0.9f, 1.0f } };
            const float x = s.worldX - 0.5f;
            AddSpark(Vector3{ x, PathHeight(x) + 0.5f + Rand01() * 0.5f, (Rand01() - 0.5f) * 0.6f }, Vector3{ -1.0f, 0.3f + Rand01(), 0 }, kTrail[(int)(Rand01() * 3) % 3],
                     0.6f, SPARK_STAR, 0.1f + Rand01() * 0.06f, 0.5f);
        }
        gEdgeColour = Vector3{ 1.0f, 0.55f, 0.75f };
        gEdgePower = std::max(gEdgePower, 0.35f * s.beat);
    }
    {   // and every beat of the grid gives it a nudge, the first of a bar a stronger one
        static double lastBeat = -1.0;
        const double beat = gState == ST_PLAYING || gLobbyLive ? BeatPos(t) : -1.0;
        if (beat >= 0.0 && lastBeat >= 0.0 && floor(beat) > floor(lastBeat) && beat - lastBeat < 1.0) {
            const auto& bars = gSong.bars;
            const double at = gSong.beats[(size_t)std::min(floor(beat), (double)gSong.beats.size() - 1)];
            const bool downbeat = std::binary_search(bars.begin(), bars.end(), at);
            s.beat = std::max(s.beat, downbeat ? 1.0f : 0.7f);
        }
        lastBeat = beat;
    }

    const bool frozen = gState == ST_PAUSED || gState == ST_COUNTDOWN;
    if (!frozen) s.time += dt;
    if (PathFollowsSong()) {
        s.worldX = (float)t * gScroll;
    } else {
        s.idleX += dt * (PawsShown() ? kPawsScroll : 2.2f) * (1.0f - gSongsView);   // it stops to sit beside the song list
        s.worldX = s.idleX;
    }

    // The day goes by over the length of the song and ends at night.
    float day = 0.12f;
    if (PathFollowsSong()) day = (float)std::clamp(t / std::max(1.0, gSong.duration), 0.0, 1.0);
    else if (gState == ST_RESULTS) day = 1.0f;
    s.day += (day - s.day) * std::min(1.0f, dt * 1.5f);
    s.camY += (PathHeight(s.worldX) - s.camY) * std::min(1.0f, dt * 3.0f);

    // Happiness follows the streak: it builds with every hit and drains fast after a miss.
    float joyTarget = gJoy;
    if (gState == ST_PLAYING) joyTarget = CatnipOn(t) ? 1.0f : 1.0f - expf(-gStreak / 18.0f);
    else if (gState == ST_RESULTS) joyTarget = gEndJoy;
    else if (gState == ST_WARDROBE) joyTarget = 0.5f;   // dressing up is fun
    else if (gState == ST_HOME) joyTarget = RoomMood();
    else if (!PathFollowsSong()) joyTarget = 0.22f;   // menus keep a little sparkle
    gJoy += (joyTarget - gJoy) * std::min(1.0f, dt * (joyTarget > gJoy ? 3.0f : 5.0f));
    gJoyKick *= expf(-dt * 7.0f);
    gEdgePower *= expf(-dt * 6.0f);
    gPreview += ((gState == ST_WARDROBE ? 1.0f : 0.0f) - gPreview) * std::min(1.0f, dt * 5.0f);
    gSongsView += ((gState == ST_SONGS ? 1.0f : 0.0f) - gSongsView) * std::min(1.0f, dt * 4.0f);
    gMilestoneAge += dt;

    for (int a = 0; a < ACT_COUNT; a++) s.glow[a] = gHeld[a] ? 1.0f : s.glow[a] * expf(-dt * 9.0f);
    if (!frozen) {
        gCatActionAge += dt;
        for (float& age : gPawAge) age += dt;
        gRallyAge += dt;
        gPawOops += dt;
        if (gPaws && gChart && gState == ST_PLAYING) {   // the cat watches the next toy
            float want = 0.0f, ready[2] = { 0.0f, 0.0f }, up = 0.0f;
            bool first = true;
            for (int i = gHead; i < (int)gChart->time.size(); i++) {
                const float left = (float)(gChart->time[i] - t);
                if (left > 1.0f) break;
                if (gNoteState[i] || !PawInPlay(i)) continue;
                if (first) want = (float)PawSide(i);
                first = false;
                if (left < 0.32f) ready[PawSide(i) > 0 ? 1 : 0] = 1.0f;
                const int from = gPawPrev[i];
                if (from >= 0) up = sinf(kPi * std::clamp(1.0f - left / PawFlightTime(i), 0.0f, 1.0f));
            }
            gPawLook += (want - gPawLook) * std::min(1.0f, dt * 14.0f);
            gPawUp = up;
            for (int k = 0; k < 2; k++) gPawReady[k] += (ready[k] - gPawReady[k]) * std::min(1.0f, dt * 16.0f);
            // In the quiet before the song the cushion floats down and settles with a little bounce.
            const float in = std::clamp((float)(t + kLeadIn) / 1.3f, 0.0f, 1.0f);
            gPawArrive = 4.2f * expf(-4.5f * in) * fabsf(cosf(in * kPi * 1.5f)) * (1.0f - in);
        } else {
            gPawLook *= expf(-dt * 6.0f);
            gPawUp = gPawReady[0] = gPawReady[1] = gPawArrive = 0.0f;
            if (gPaws && gState == ST_RESULTS && Accuracy() > 0.6f) {   // pleased with itself, it waves: now one paw, now the other
                static float wave = 0.0f;
                static int paw = 0;
                wave -= dt;
                if (wave <= 0.0f) { wave = paw ? 1.5f : 0.35f; gPawAge[paw] = 0.0f; paw = 1 - paw; }
            }
        }
        s.wag += dt * (2.6f + 5.0f * gJoy);
        for (Ring& r : gRings) r.age += dt;
        for (Impact& hit : gImpacts) hit.age += dt;
        for (int step = 0; step < 4; step++) {   // camera springs, in small steps so they stay stable
            const float h = dt / 4.0f, stiff = 110.0f, damp = 13.0f;
            gRig.vx += (-stiff * gRig.x - damp * gRig.vx) * h;             gRig.x += gRig.vx * h;
            gRig.vy += (-stiff * gRig.y - damp * gRig.vy) * h;             gRig.y += gRig.vy * h;
            gRig.vroll += (-stiff * gRig.roll - damp * gRig.vroll) * h;    gRig.roll += gRig.vroll * h;
            gRig.vzoom += (-stiff * gRig.zoom - damp * gRig.vzoom) * h;    gRig.zoom += gRig.vzoom * h;
            gRigMax[0] = std::max(gRigMax[0], std::fabs(gRig.x));    gRigMax[1] = std::max(gRigMax[1], std::fabs(gRig.y));
            gRigMax[2] = std::max(gRigMax[2], std::fabs(gRig.roll)); gRigMax[3] = std::max(gRigMax[3], std::fabs(gRig.zoom));
        }
        for (Spark& p : gSparks) {
            if (p.life <= 0.0f) continue;
            p.pos = Vector3Add(p.pos, Vector3Scale(p.vel, dt));
            p.vel.y -= p.gravity * dt;
            p.life -= dt;
        }

        if (gState == ST_PLAYING || gState == ST_RESULTS) {
            const float catX = s.worldX, catY = PathHeight(catX);
            // A happy cat gives off hearts, and at full tilt it trails stars.
            gHeartTimer -= dt;
            if (gJoy > 0.3f && gHeartTimer <= 0.0f) {
                gHeartTimer = 1.2f - 0.85f * gJoy;
                AddSpark(Vector3{ catX + 0.45f, catY + 1.75f, 0.25f }, Vector3{ -0.5f - Rand01() * 0.6f, 0.9f + Rand01() * 0.5f, 0 },
                         Vector3{ 1.0f, 0.52f, 0.64f }, 1.2f, SPARK_HEART, 0.11f + 0.07f * gJoy, -0.4f);
            }
            gStarTimer -= dt;
            if (gJoy > 0.6f && gStarTimer <= 0.0f) {
                gStarTimer = 0.11f;
                AddSpark(Vector3{ catX - 0.9f, catY + 0.8f + Rand01() * 0.6f, (Rand01() - 0.5f) * 0.4f },
                         Vector3{ -1.2f, 0.3f + Rand01() * 0.5f, 0 }, Vector3{ 1.0f, 0.93f, 0.6f }, 0.5f, SPARK_STAR, 0.09f + Rand01() * 0.05f, 1.0f);
            }
            // Flowers pop up ahead of the cat; the happier it is, the more of them.
            if (gState == ST_PLAYING) {
                if (catX - gBloomMark > 20.0f) gBloomMark = catX;
                while (catX - gBloomMark > 0.55f) {
                    gBloomMark += 0.55f;
                    if (Rand01() < gJoy * 1.15f)
                        AddBloom(gBloomMark + 2.5f + Rand01() * 4.5f, Rand01() < 0.62f ? -1.25f - Rand01() * 1.7f : 1.8f + Rand01() * 1.1f);
                }
            }
        }
    }
    gJudgeAge += dt;
    gComboPop *= expf(-dt * 12.0f);
}

// ---------------------------------------------------------------------------
// Scene drawing
// ---------------------------------------------------------------------------

static void Poly2(float cx, float cy, float rx, float ry, int sides, float turn, Color c)
{
    Vector2 prev = { cx + cosf(turn) * rx, cy + sinf(turn) * ry };
    for (int i = 1; i <= sides; i++) {
        const float a = turn + 2 * kPi * i / sides;
        const Vector2 p = { cx + cosf(a) * rx, cy + sinf(a) * ry };
        DrawTriangle(Vector2{ cx, cy }, p, prev, c);
        prev = p;
    }
}

static float Wrap(float v, float m)
{
    v = fmodf(v, m);
    return v < 0.0f ? v + m : v;
}

static void Heart2(float cx, float cy, float size, Color c)
{
    Poly2(cx - size * 0.48f, cy - size * 0.25f, size * 0.55f, size * 0.55f, 8, 0, c);
    Poly2(cx + size * 0.48f, cy - size * 0.25f, size * 0.55f, size * 0.55f, 8, 0, c);
    DrawTriangle(Vector2{ cx - size, cy - size * 0.05f }, Vector2{ cx, cy + size * 1.05f }, Vector2{ cx + size, cy - size * 0.05f }, c);
}

// Rays turning slowly around the sun or moon. They stretch on every perfect hit.
static void Rays(float cx, float cy, float inner, float outer, int count, Vector3 col, float alpha)
{
    if (alpha <= 0.01f) return;
    const Color c = ToColor(col, alpha);
    for (int i = 0; i < count; i++) {
        const float a = gScene.time * 0.3f + i * 2 * kPi / count;
        const float len = outer + 5.0f * sinf(gScene.time * 3.0f + i * 1.7f) + 9.0f * gJoyKick;
        DrawTriangle(Vector2{ cx + cosf(a - 0.09f) * inner, cy + sinf(a - 0.09f) * inner }, Vector2{ cx + cosf(a) * len, cy + sinf(a) * len },
                     Vector2{ cx + cosf(a + 0.09f) * inner, cy + sinf(a + 0.09f) * inner }, c);
    }
}

static void Rainbow(float horizonY, float alpha)
{
    static const Color kBands[6] = { { 255, 150, 160, 255 }, { 255, 196, 140, 255 }, { 255, 236, 150, 255 },
                                     { 170, 232, 170, 255 }, { 150, 206, 255, 255 }, { 196, 170, 250, 255 } };
    const float cx = gVW * 0.40f, cy = horizonY + 34.0f, outer = horizonY * 0.92f + 34.0f;
    const int segments = 26;
    for (int b = 0; b < 6; b++) {
        const float r0 = outer - b * 5.0f, r1 = r0 - 5.0f;
        const Color c = Fade(kBands[b], alpha * 0.55f);
        for (int i = 0; i < segments; i++) {
            const float a0 = kPi + kPi * i / segments, a1 = kPi + kPi * (i + 1) / segments;
            const Vector2 p00 = { cx + cosf(a0) * r0, cy + sinf(a0) * r0 }, p01 = { cx + cosf(a1) * r0, cy + sinf(a1) * r0 };
            const Vector2 p10 = { cx + cosf(a0) * r1, cy + sinf(a0) * r1 }, p11 = { cx + cosf(a1) * r1, cy + sinf(a1) * r1 };
            DrawTriangle(p00, p10, p01, c);
            DrawTriangle(p01, p10, p11, c);
        }
    }
}

// Soft lights that drift up through the sky, and petals on the wind. Both
// thicken as the streak grows. `front` draws the few petals that pass in
// front of the world.
static void JoyParticles(float horizonY, bool front)
{
    static const Color kLights[4] = { { 255, 236, 170, 255 }, { 255, 190, 210, 255 }, { 190, 226, 255, 255 }, { 214, 196, 255, 255 } };
    static const Color kPetals[3] = { { 255, 190, 205, 255 }, { 255, 240, 236, 255 }, { 255, 214, 170, 255 } };
    const float time = gScene.time, joy = gJoy;
    if (joy < 0.03f) return;

    if (!front) {
        const float span = horizonY * 1.3f, lights = joy * 18.0f;
        for (int i = 0; i < (int)lights + 1; i++) {
            const float x = Wrap(Hash01(i, 101) * gVW + sinf(time * 0.4f + i) * 12.0f, (float)gVW);
            const float y = span - Wrap(Hash01(i, 102) * span + time * (5.0f + Hash01(i, 103) * 8.0f), span);
            const float r = 3.0f + Hash01(i, 104) * 5.0f;
            const float a = (0.13f + 0.08f * sinf(time * 2.0f + i)) * std::clamp(lights - i, 0.0f, 1.0f);
            Poly2(x, y, r, r, 8, 0, Fade(kLights[i & 3], a));
            Poly2(x, y, r * 0.45f, r * 0.45f, 6, 0, Fade(kLights[i & 3], a * 1.5f));
        }
    }
    const float petals = joy * (front ? 10.0f : 30.0f);
    const int seed = front ? 140 : 110;
    for (int i = 0; i < (int)petals + 1; i++) {
        const float x = Wrap(Hash01(i, seed + 1) * gVW - time * (14.0f + Hash01(i, seed + 2) * 12.0f) + sinf(time * 1.3f + i) * 6.0f, (float)gVW);
        const float y = Wrap(Hash01(i, seed + 3) * gVH + time * (16.0f + Hash01(i, seed + 4) * 14.0f), gVH * (front ? 0.92f : 0.8f));
        Poly2(x, y, 2.4f, 1.3f, 4, time * 3.0f + i, Fade(kPetals[i % 3], (front ? 0.75f : 0.9f) * std::clamp(petals - i, 0.0f, 1.0f)));
    }
}

// What stands on the horizon in each place, drawn flat behind the hills:
// balloons over the meadow, a great mountain behind the garden, a flight of
// birds in autumn, snowy peaks (and at night an aurora) in the snow, islands at sea.
static void PlaceBackdrop(float horizonY)
{
    const Palette& p = gPalette;
    const Scene& s = gScene;
    const BiomeMix m = BiomeAt(s.worldX + 2.5f);
    const float base = horizonY + 4.0f, time = s.time;
    const Vector3 distant = Mix(p.skyBottom, p.skyTop, 0.45f);

    const float meadow = BiomeWeight(m, BIOME_MEADOW);
    if (meadow > 0.02f) {   // hot-air balloons
        static const Color kStripe[3][2] = { { { 240, 120, 120, 255 }, { 255, 240, 220, 255 } }, { { 110, 180, 230, 255 }, { 255, 236, 170, 255 } }, { { 250, 190, 90, 255 }, { 250, 250, 250, 255 } } };
        for (int i = 0; i < 3; i++) {
            const float x = Wrap(Hash01(i, 301) * gVW + time * (2.0f + i) - s.worldX * 1.2f, gVW + 80.0f) - 40.0f;
            const float y = horizonY * (0.2f + 0.3f * Hash01(i, 302)) + 3.0f * sinf(time * 0.5f + i * 2.0f);
            Poly2(x, y, 9, 11, 10, 0, Fade(kStripe[i][0], meadow));
            Poly2(x, y, 4, 11, 8, 0, Fade(kStripe[i][1], meadow));
            DrawLineEx(Vector2{ x - 5, y + 9 }, Vector2{ x - 2, y + 15 }, 1.0f, Fade(Color{ 92, 64, 72, 255 }, meadow));
            DrawLineEx(Vector2{ x + 5, y + 9 }, Vector2{ x + 2, y + 15 }, 1.0f, Fade(Color{ 92, 64, 72, 255 }, meadow));
            DrawRectangle((int)x - 2, (int)y + 15, 5, 4, Fade(Color{ 150, 106, 84, 255 }, meadow));
        }
    }

    const float blossom = BiomeWeight(m, BIOME_BLOSSOM);
    if (blossom > 0.02f) {  // one great snow-capped mountain
        const float x = Wrap(gVW * 0.62f - s.worldX * 0.8f, gVW + 420.0f) - 210.0f, height = horizonY * 0.66f, half = 150.0f;
        const Vector2 peak = { x, base - height };
        DrawTriangle(Vector2{ x - half, base }, Vector2{ x + half, base }, peak, ToColor(Mix(distant, Vector3{ 0.5f, 0.52f, 0.72f }, 0.35f), blossom));
        const float cap = 0.3f;   // the snow line, as a fraction of the height
        const Vector2 l = { x - half * cap, base - height * (1 - cap) }, r = { x + half * cap, base - height * (1 - cap) };
        const Color snow = ToColor(Mix(Vector3{ 1, 1, 1 }, p.skyTop, 0.15f), blossom);
        DrawTriangle(l, r, peak, snow);
        for (int i = 0; i < 3; i++) {   // a ragged lower edge
            const float u0 = i / 3.0f, u1 = (i + 1) / 3.0f;
            DrawTriangle(Vector2{ l.x + (r.x - l.x) * u0, l.y }, Vector2{ l.x + (r.x - l.x) * (u0 + u1) * 0.5f, l.y + 7.0f }, Vector2{ l.x + (r.x - l.x) * u1, l.y }, snow);
        }
    }

    const float snowy = BiomeWeight(m, BIOME_SNOW);
    if (snowy > 0.02f) {    // a jagged range with white tops
        const float width = 130.0f, scroll = s.worldX * 1.2f;
        const int first = (int)floorf(scroll / width) - 1;
        for (int j = first; j < first + (int)(gVW / width) + 4; j++) {
            const float x = j * width - scroll, height = horizonY * (0.34f + 0.3f * Hash01(j, 311)), half = width * 0.72f;
            const Vector2 peak = { x + (Hash01(j, 312) - 0.5f) * 30.0f, base - height };
            DrawTriangle(Vector2{ x - half, base }, Vector2{ x + half, base }, peak, ToColor(Mix(distant, Vector3{ 0.56f, 0.62f, 0.8f }, 0.4f), snowy));
            const Vector2 l = { peak.x - (peak.x - (x - half)) * 0.34f, peak.y + height * 0.34f }, r = { peak.x + ((x + half) - peak.x) * 0.34f, peak.y + height * 0.34f };
            DrawTriangle(l, r, peak, ToColor(Mix(Vector3{ 1, 1, 1 }, p.skyTop, 0.2f), snowy));
        }
        // In the pine forest, once it is dark, the aurora comes out.
        const float aurora = p.stars * ((m.a == BIOME_SNOW && m.va == 2 ? 1.0f - m.t : 0.0f) + (m.b == BIOME_SNOW && m.vb == 2 ? m.t : 0.0f));
        if (aurora > 0.02f) {
            for (int band = 0; band < 2; band++) {
                const Color glow = band ? Color{ 190, 150, 255, 255 } : Color{ 130, 255, 196, 255 };
                for (int i = 0; i * 6 < gVW; i++) {
                    const float y = horizonY * (0.3f + 0.16f * band) + 12.0f * sinf(i * 0.21f + time * 0.5f + band * 2.0f) + 6.0f * sinf(i * 0.53f - time * 0.3f);
                    const float h = 24.0f + 10.0f * sinf(i * 0.37f + time * 0.8f + band);
                    DrawRectangleGradientV(i * 6, (int)(y - h), 6, (int)h, Fade(glow, 0.0f), Fade(glow, 0.34f * aurora * (0.7f + 0.3f * s.high)));
                }
            }
        }
    }

    const float sea = BiomeWeight(m, BIOME_SEASIDE);
    if (sea > 0.02f) {      // low islands on the horizon
        for (int i = 0; i < 3; i++) {
            const float x = Wrap(Hash01(i, 321) * (gVW + 200.0f) - s.worldX * 1.0f, gVW + 200.0f) - 100.0f;
            Poly2(x, base - 1.0f, 34.0f + 26.0f * Hash01(i, 322), 9.0f + 5.0f * Hash01(i, 323), 9, 0, ToColor(Mix(distant, Vector3{ 0.3f, 0.5f, 0.56f }, 0.4f), sea));
        }
    }

    const float autumn = BiomeWeight(m, BIOME_AUTUMN);
    if (autumn > 0.02f) {   // birds heading south in a V
        const float lead = Wrap(time * 9.0f - s.worldX * 0.5f, gVW + 160.0f) - 80.0f, y0 = horizonY * 0.3f + 4.0f * sinf(time * 0.4f);
        const Color c = Fade(Color{ 70, 50, 60, 255 }, 0.8f * autumn);
        for (int i = -3; i <= 3; i++) {
            const float x = lead - abs(i) * 9.0f, y = y0 + i * 5.0f, flap = 1.5f + 1.5f * sinf(time * 6.0f + i);
            DrawLineEx(Vector2{ x - 4, y - flap }, Vector2{ x, y }, 1.0f, c);
            DrawLineEx(Vector2{ x, y }, Vector2{ x + 4, y - flap }, 1.0f, c);
        }
    }
}

// Sky, sun and moon, stars, clouds and two rows of distant hills, all flat 2D.
static void DrawSky(float horizonY)
{
    const Palette& p = gPalette;
    const Scene& s = gScene;
    DrawRectangleGradientV(0, 0, gVW, (int)horizonY + 2, ToColor(p.skyTop), ToColor(p.skyBottom));
    DrawRectangle(0, (int)horizonY + 2, gVW, gVH, ToColor(p.skyBottom));

    if (p.stars > 0.01f) {
        for (int i = 0; i < 70; i++) {
            const float x = Hash01(i, 11) * gVW, y = Hash01(i, 12) * horizonY * 0.85f;
            const float twinkle = 0.55f + 0.45f * sinf(s.time * (1.0f + Hash01(i, 13) * 2.0f) + i);
            const float a = p.stars * twinkle * (0.6f + 0.6f * s.high);
            const int size = i % 7 == 0 ? 2 : 1;
            DrawRectangle((int)x, (int)y, size, size, Color{ 255, 250, 235, (unsigned char)(std::clamp(a, 0.0f, 1.0f) * 255) });
        }
    }

    Rainbow(horizonY, std::clamp((gJoy - 0.65f) / 0.25f, 0.0f, 1.0f));

    // The sun sinks during the first part of the song; the moon rises for the last.
    const float sunT = std::clamp(s.day / 0.62f, 0.0f, 1.0f), moonT = std::clamp((s.day - 0.6f) / 0.4f, 0.0f, 1.0f);
    const float pulse = 1.0f + 0.05f * s.bass;
    if (sunT < 1.0f) {
        const float y = horizonY * (0.22f + 0.82f * sunT * sunT);
        Rays(gVW * 0.76f, y, 21 * pulse, 40.0f, 12, Mix(p.sun, Vector3{ 1, 1, 0.9f }, 0.5f), 0.5f * gJoy);
        Poly2(gVW * 0.76f, y, 26 * pulse, 26 * pulse, 12, 0, ToColor(Mix(p.sun, Vector3{ 1, 1, 1 }, 0.2f), 0.25f));
        Poly2(gVW * 0.76f, y, 17 * pulse, 17 * pulse, 10, 0, ToColor(Mix(p.sun, Vector3{ 1, 1, 0.9f }, 0.5f)));
    }
    if (moonT > 0.0f) {
        const float y = horizonY * (1.05f - 0.8f * moonT * (2 - moonT));
        Rays(gVW * 0.27f, y, 16 * pulse, 30.0f, 10, Vector3{ 0.94f, 0.95f, 1.0f }, 0.35f * gJoy * moonT);
        Poly2(gVW * 0.27f, y, 13 * pulse, 13 * pulse, 9, 0.3f, Color{ 240, 242, 255, 255 });
        Poly2(gVW * 0.27f + 5, y - 3, 10, 10, 8, 0.3f, ToColor(Mix(p.skyTop, p.skyBottom, std::clamp(y / horizonY, 0.0f, 1.0f))));
    }

    const Vector3 cloud = Mix(Mix(p.skyTop, p.skyBottom, 0.6f), Vector3{ 1, 1, 1 }, 0.55f - 0.35f * p.stars);
    for (int i = 0; i < 5; i++) {
        const float span = gVW + 160.0f;
        float x = fmodf(Hash01(i, 21) * span + s.time * (2.0f + i) - s.worldX * 1.5f, span);
        if (x < 0) x += span;
        x -= 80.0f;
        const float y = horizonY * (0.12f + 0.5f * Hash01(i, 22)), w = 26.0f + 22.0f * Hash01(i, 23);
        Poly2(x, y, w, w * 0.32f, 7, 0.2f, ToColor(cloud, 0.9f));
        Poly2(x + w * 0.5f, y + 3, w * 0.7f, w * 0.25f, 7, 0.9f, ToColor(cloud, 0.9f));
        Poly2(x - w * 0.45f, y + 4, w * 0.6f, w * 0.22f, 7, 0.5f, ToColor(cloud, 0.9f));
    }

    PlaceBackdrop(horizonY);

    for (int layer = 0; layer < 2; layer++) {
        const float width = layer == 0 ? 96.0f : 64.0f, scroll = s.worldX * (layer == 0 ? 2.0f : 4.5f);
        const Vector3 col = Mix(p.skyBottom, Mix(p.grass, p.skyTop, 0.5f), layer == 0 ? 0.3f : 0.55f);
        const int first = (int)floorf(scroll / width) - 1;
        for (int j = first; j < first + (int)(gVW / width) + 4; j++) {
            const float x = j * width - scroll, peak = (layer == 0 ? 46.0f : 30.0f) * (0.45f + 0.55f * Hash01(j, 31 + layer));
            const float base = horizonY + 4;
            DrawTriangle(Vector2{ x - width * 0.75f, base }, Vector2{ x + width * 0.75f, base },
                         Vector2{ x + (Hash01(j, 41 + layer) - 0.5f) * width * 0.4f, base - peak }, ToColor(col));
        }
    }
    JoyParticles(horizonY, false);
}

static Camera3D gCamera;
static bool gCloseup = false;      // screenshot option: bring the camera right up to the cat
static float gViewCentre = 0.0f;   // world x at the middle of the screen
static float gViewHalf = 5.3f;     // half the visible width of the path, in world units
// Two Paws: a toy that is still out of sight, `margin` past the edge of the view.
static bool PawBeyond(int i, float margin) { return (float)(gChart->time[i] - gSongNow) * PawRollSpeed() > gViewHalf - kPawReach + margin; }

static void EmitGround(Vector3 a, Vector3 b, Vector3 c, Vector3 col, float glow = 0.0f)
{
    // Ground triangles must face up whatever order they were built in.
    const float ny = (b.z - a.z) * (c.x - a.x) - (b.x - a.x) * (c.z - a.z);
    if (ny < 0.0f) EmitTri(a, c, b, col, glow); else EmitTri(a, b, c, col, glow);
}

static void DrawTerrain()
{
    static const float rows[] = { 40.0f, 16.0f, 7.0f, 3.6f, 1.0f, -1.0f, -2.6f, -5.0f, -8.0f, -12.0f, -17.0f, -24.0f };
    const int rowCount = (int)(sizeof(rows) / sizeof(rows[0]));
    const int x0 = (int)floorf(gViewCentre - gViewHalf * 3.5f) - 2, x1 = (int)floorf(gViewCentre + gViewHalf * 3.5f) + 3;
    for (int x = x0; x < x1; x++) {
        Vector3 grass, pathCol;
        GroundColours((float)x + 0.5f, grass, pathCol);
        const BiomeMix mix = BiomeAt((float)x + 0.5f);
        const int here = mix.t < 0.5f ? mix.a : mix.b;
        const float sea = BiomeWeight(mix, BIOME_SEASIDE), river = RiverWeight(mix);
        // Paths have a rhythm of their own: boardwalk planks by the sea, stone slabs in the garden.
        const float pathBeat = (here == BIOME_SEASIDE || here == BIOME_BLOSSOM) && (x & 1) ? 0.9f : 1.0f;
        for (int r = 0; r + 1 < rowCount; r++) {
            const float za = rows[r], zb = rows[r + 1];
            const Vector3 v00 = { (float)x, GroundHeight((float)x, za), za }, v10 = { (float)x + 1, GroundHeight((float)x + 1, za), za };
            const Vector3 v01 = { (float)x, GroundHeight((float)x, zb), zb }, v11 = { (float)x + 1, GroundHeight((float)x + 1, zb), zb };
            const bool path = za == 1.0f, seaCell = sea > 0.5f && za <= -8.0f, riverCell = river > 0.5f && za == -5.0f;
            const float shade = 0.92f + 0.16f * Hash01(x, r);
            Vector3 colA, colB;
            float glow = 0.0f;
            if (seaCell || riverCell) {
                // Bands of lighter water drift across; ice just glints.
                const float wave = 0.5f + 0.5f * sinf(x * 0.7f + r * 1.9f + gScene.time * 1.3f);
                const bool ice = riverCell && here == BIOME_SNOW;
                const Vector3 deep = ice ? Rgb(190, 222, 242) : riverCell ? Rgb(84, 172, 196) : Rgb(64, 164, 198);
                const Vector3 pale = ice ? Rgb(232, 244, 252) : Rgb(150, 222, 232);
                colA = Vector3Multiply(Mix(deep, pale, ice ? 0.5f * Hash01(x, 77) : wave * 0.6f), gShadePath);
                colB = Vector3Scale(colA, 0.94f);
                glow = ice ? 0.2f : 0.35f;
            } else {
                const Vector3 base = path ? Vector3Scale(pathCol, pathBeat) : Mix(grass, Vector3Scale(grass, 0.82f), (float)r / rowCount);
                colA = Vector3Scale(base, shade);
                colB = Vector3Scale(base, shade * (path ? 0.96f : 0.93f));
            }
            if ((x + r) & 1) { EmitGround(v00, v10, v11, colA, glow); EmitGround(v00, v11, v01, colB, glow); }
            else             { EmitGround(v00, v10, v01, colA, glow); EmitGround(v10, v11, v01, colB, glow); }
        }
    }
}

// Soft discs of light around lamps, windows and rung bells. Collected while
// the solid world is drawn and blended on top afterwards.
struct Halo { Vector3 pos; float radius; Vector3 col; float alpha; };
static Halo gHalos[220];
static int  gHaloCount = 0;
static const Vector3 kWarm = { 1.0f, 0.86f, 0.55f };

static void AddHalo(Vector3 pos, float radius, Vector3 col, float alpha)
{
    if (gHaloCount < 220 && alpha > 0.01f) gHalos[gHaloCount++] = { pos, radius, col, alpha };
}

// Trees, houses and small things, placed by hashing the position so the same
// stretch of path always looks the same. What grows there depends on the
// place and on which of its three variations this stretch is. Everything bops
// a little on the beat.
static void DrawScenery()
{
    static const Vector3 kLeaf[5] = { { 0.47f, 0.72f, 0.42f }, { 0.38f, 0.64f, 0.44f }, { 0.60f, 0.76f, 0.40f }, { 0.96f, 0.66f, 0.42f }, { 0.96f, 0.62f, 0.68f } };
    static const Vector3 kPetal[4] = { { 1.0f, 0.86f, 0.4f }, { 1.0f, 0.62f, 0.7f }, { 0.75f, 0.7f, 1.0f }, { 1.0f, 1.0f, 1.0f } };
    static const Vector3 kFall[4] = { { 0.98f, 0.62f, 0.30f }, { 0.90f, 0.38f, 0.30f }, { 0.98f, 0.80f, 0.36f }, { 0.72f, 0.46f, 0.30f } };
    static const Vector3 kBlossom[3] = { { 1.0f, 0.72f, 0.82f }, { 1.0f, 0.88f, 0.92f }, { 0.98f, 0.62f, 0.78f } };
    static const Vector3 kShellTint[3] = { { 1.0f, 0.6f, 0.56f }, { 1.0f, 0.82f, 0.5f }, { 0.96f, 0.7f, 0.86f } };
    static const Vector3 kLantern[4] = { { 1.0f, 0.46f, 0.42f }, { 1.0f, 0.86f, 0.46f }, { 1.0f, 0.66f, 0.80f }, { 1.0f, 0.96f, 0.86f } };
    const Palette& p = gPalette;
    const float bop = 1.0f + (0.07f + 0.18f * gJoy) * gScene.beat;   // everything dances harder on a streak
    const float treeBop = 1.0f + (bop - 1.0f) * 0.6f;                // trees stretch as a whole, trunk and all, so the leaves stay on
    const float lit = std::max(p.lamps, gJoy * 0.7f);                // and lamps come on even by day
    const Vector3 white = { 1, 1, 1 };
    const Vector3 night = Mix(white, Vector3{ 0.7f, 0.8f, 1.0f }, p.stars);   // leaves cool down after dark
    const Vector3 tiles = { 0.80f, 0.42f, 0.36f }, snowTint = { 0.95f, 0.97f, 1.0f }, pineGreen = { 0.30f, 0.50f, 0.42f };
    const Vector3 redPaint = { 0.86f, 0.36f, 0.30f }, timber = { 0.76f, 0.60f, 0.46f };
    const float spacing = 2.4f, time = gScene.time;
    const int s0 = (int)floorf((gViewCentre - gViewHalf * 2.7f - 3.0f) / spacing), s1 = (int)floorf((gViewCentre + gViewHalf * 2.7f + 3.0f) / spacing);

    for (int s = s0; s <= s1; s++) {
        const float fx = s * spacing;
        const float sway = 0.08f * gJoy * sinf(time * 3.2f + fx);
        const BiomeMix mix = BiomeAt(fx + 1.2f);
        const int biome = mix.t < 0.5f ? mix.a : mix.b, variant = mix.t < 0.5f ? mix.va : mix.vb;
        const bool river = HasRiver(biome, variant);

        auto ground = [](float x, float z) { return Vector3{ x, GroundHeight(x, z), z }; };
        auto afloat = [](float x, float z, float lift) { return Vector3{ x, RiverLevel(x) + lift, z }; };
        auto tree = [&](Vector3 at, float size, const Shape& top, Vector3 leaf) {
            DrawShape(sTrunk, Place(at, size, sway, treeBop));
            DrawShape(top, Place(at, size, sway, treeBop), Vector3Multiply(leaf, night));
        };
        auto lamp = [&](Vector3 at) {
            DrawShape(sLampPost, Place(at));
            DrawShape(sLamp, Place(at), white, 0.25f + 0.75f * lit);
            AddHalo(Vector3{ at.x, at.y + 1.5f, at.z + 0.15f }, 0.5f + 0.06f * gScene.beat, kWarm, 0.13f * lit);
        };
        auto house = [&](Vector3 at, Vector3 roof, float glow) {
            DrawShape(sHouse, Place(at, 1.25f));
            DrawShape(sRoof, Place(at, 1.25f), Vector3Multiply(roof, night));
            DrawShape(sWindows, Place(at, 1.25f), white, 0.2f + 0.8f * glow);
            AddHalo(Vector3{ at.x + 0.38f, at.y + 0.88f, at.z + 1.0f }, 0.55f, kWarm, 0.12f * glow);
            for (int k = 0; k < 3; k++) {   // smoke curling out of the chimney
                const float puff = fmodf(time * 0.22f + k / 3.0f + Hash01(s, 33), 1.0f);
                AddHalo(Vector3{ at.x + 0.62f + 0.3f * puff, at.y + 2.5f + 1.3f * puff, at.z - 0.25f }, 0.14f + 0.24f * puff, Vector3{ 0.96f, 0.96f, 1.0f }, 0.3f * (1.0f - puff));
            }
        };
        auto flowers = [&](Vector3 at, int count, float spread) {
            for (int k = 0; k < count; k++) {
                const float ox = at.x + (Hash01(s, 50 + k) - 0.5f) * spread, oz = at.z + (Hash01(s, 60 + k) - 0.5f) * spread * 0.75f;
                DrawShape(sFlower, Place(ground(ox, oz), 1.0f, sway, bop), kPetal[Hash(s, 70 + k) & 3]);
            }
        };
        auto fence = [&](float z) { DrawShape(sFence, Place(ground(fx, z), 1.0f, atanf((GroundHeight(fx + 2.4f, z) - GroundHeight(fx, z)) / 2.4f))); };

        // Bands by depth: beside the path, the middle distance, far away, and in front.
        // With a river behind the path the middle band moves up onto the near bank.
        const float rNear = Hash01(s, 2), rMid = Hash01(s, 8), rFar = Hash01(s, 14), rFront = Hash01(s, 24), rExtra = Hash01(s, 30);
        const Vector3 nearAt = ground(fx + Hash01(s, 3) * 1.8f, -1.9f - Hash01(s, 4) * 1.3f);
        const Vector3 midAt = river ? ground(fx + Hash01(s, 9) * 2.0f, -3.0f - Hash01(s, 10) * 1.0f)
                                    : ground(fx + Hash01(s, 9) * 2.0f, -4.2f - Hash01(s, 10) * 3.4f);
        const Vector3 farAt = ground(fx + Hash01(s, 15) * 2.0f, -10.0f - Hash01(s, 16) * 5.5f);
        const Vector3 homeAt = ground(farAt.x, -10.0f - Hash01(s, 16) * 2.0f);
        const Vector3 frontAt = ground(fx + Hash01(s, 25) * 2.0f, 2.0f + Hash01(s, 26) * 1.6f);
        const float waterX = fx + Hash01(s, 31) * 2.0f, waterZ = -5.5f - Hash01(s, 32) * 2.0f;
        const float size = 0.95f + Hash01(s, 11) * 0.5f, farSize = 1.3f + Hash01(s, 17) * 0.8f, small = 0.8f + Hash01(s, 5) * 0.5f;

        // Along the edges of the path: little stones everywhere, tufts of grass where grass grows.
        Vector3 grassTint, pathTint;
        GroundColours(fx + 1.2f, grassTint, pathTint);
        if (Hash01(s, 40) < 0.6f) DrawShape(sRock, Place(ground(fx + Hash01(s, 41) * 2.2f, -1.12f), 0.3f), Vector3Scale(pathTint, 1.05f));
        if (Hash01(s, 42) < 0.6f) DrawShape(sRock, Place(ground(fx + Hash01(s, 43) * 2.2f, 1.12f), 0.3f), Vector3Scale(pathTint, 1.05f));
        if (biome != BIOME_SNOW && biome != BIOME_SEASIDE) {
            DrawShape(sTuft, Place(ground(fx + Hash01(s, 44) * 2.2f, -1.3f - Hash01(s, 45) * 0.5f), 1.0f, sway, bop), Vector3Scale(grassTint, 1.2f));
            DrawShape(sTuft, Place(ground(fx + Hash01(s, 46) * 2.2f, 1.3f + Hash01(s, 47) * 0.5f), 1.0f, sway, bop), Vector3Scale(grassTint, 1.2f));
        }

        switch (biome) {
            case BIOME_MEADOW: {
                if (variant == 0) {          // flower fields, with a windmill now and then
                    if (rNear < 0.5f) flowers(nearAt, 4, 1.2f);
                    else if (rNear < 0.6f) DrawShape(sBush, Place(nearAt, small, sway, bop), Vector3Multiply(kLeaf[Hash(s, 6) % 3], night));
                    else if (rNear < 0.66f) lamp(nearAt);
                    if (rMid < 0.5f) flowers(midAt, 5, 2.2f);
                    else if (rMid < 0.72f) tree(midAt, size, sCrown, kLeaf[Hash(s, 12) % 5]);
                    if (rFar < 0.09f) {
                        const Vector3 at = ground(farAt.x, -10.5f);
                        DrawShape(sWindmill, Place(at, 1.5f));
                        DrawShape(sBlades, MatrixMultiply(MatrixRotateZ(time * 0.8f + s), MatrixTranslate(at.x, at.y + 2.85f, at.z + 0.95f)), Vector3{ 1.5f, 1.5f, 1.5f });
                    } else if (rFar < 0.5f) tree(farAt, farSize, (Hash(s, 18) & 1) ? sPoplar : sCrown, Vector3Scale(kLeaf[Hash(s, 19) % 3], 0.88f));
                    if (rFront < 0.4f) DrawShape(sFlower, Place(frontAt, 1.2f, sway, bop), kPetal[Hash(s, 27) & 3]);
                } else if (variant == 1) {   // farmland: fences, rows of crops, a barn
                    fence(-1.75f);
                    for (int row = 0; row < 3; row++)
                        if (Hash01(s, 34 + row) < 0.8f)
                            DrawShape(sCrop, Place(ground(fx + 1.2f, -3.1f - row * 1.25f), 1.0f, sway, bop), Vector3Multiply(kLeaf[row == 1 ? 2 : 0], night));
                    if (rExtra < 0.1f) DrawShape(sScarecrow, Place(ground(fx + 1.2f, -6.9f), 1.2f, 0.06f * sinf(time * 2.0f + s) + sway));
                    else if (rExtra < 0.24f) DrawShape(sHay, Place(ground(fx + 0.6f, -7.2f), 0.9f));
                    if (rFar < 0.12f) DrawShape(sBarn, Place(homeAt, 1.2f));
                    else if (rFar < 0.6f) tree(farAt, farSize, sPoplar, Vector3Scale(kLeaf[Hash(s, 19) % 3], 0.9f));
                    if (rFront < 0.2f) DrawShape(sFlower, Place(frontAt, 1.2f, sway, bop), kPetal[Hash(s, 27) & 3]);
                    else if (rFront < 0.3f) DrawShape(sRock, Place(frontAt, 0.7f));
                } else {                     // riverside: reeds on the bank, ducks and lilies on the water, wooden bridges
                    if (rNear < 0.3f) flowers(nearAt, 3, 0.8f);
                    else if (rNear < 0.42f) DrawShape(sBush, Place(nearAt, small, sway, bop), Vector3Multiply(kLeaf[Hash(s, 6) % 3], night));
                    else if (rNear < 0.5f) lamp(nearAt);
                    if (rMid < 0.35f) DrawShape(sReed, Place(ground(midAt.x, -4.2f), 1.2f, sway * 2.0f, bop));
                    else if (rMid < 0.62f) tree(midAt, size * 0.9f, sCrown, kLeaf[Hash(s, 12) % 3]);
                    if (rExtra < 0.09f) DrawShape(sBridge, Place(afloat(fx + 1.2f, -6.5f, 0.02f)), timber);
                    else if (rExtra < 0.34f) DrawShape(sDuck, Place(afloat(waterX + 0.4f * sinf(time * 0.4f + s), waterZ, 0.02f * sinf(time * 2.0f + s))));
                    else if (rExtra < 0.62f) DrawShape(sLily, Place(afloat(waterX, waterZ, 0.01f), 1.0f + Hash01(s, 5) * 0.6f));
                    if (rFar < 0.12f) house(homeAt, tiles, lit);
                    else if (rFar < 0.62f) tree(farAt, farSize, (Hash(s, 18) % 3) ? sCrown : sPoplar, Vector3Scale(kLeaf[Hash(s, 19) % 3], 0.88f));
                    if (rFront < 0.2f) DrawShape(sFlower, Place(frontAt, 1.2f, sway, bop), kPetal[Hash(s, 27) & 3]);
                    else if (rFront < 0.32f) DrawShape(sBush, Place(frontAt, 0.6f, sway, bop), Vector3Multiply(kLeaf[Hash(s, 28) % 3], night));
                }
                break;
            }
            case BIOME_BLOSSOM: {
                auto stoneLantern = [&](Vector3 at) {
                    DrawShape(sStoneLantern, Place(at, 1.1f));
                    DrawShape(sLanternGlow, Place(at, 1.1f), white, 0.3f + 0.7f * lit);
                    AddHalo(Vector3{ at.x, at.y + 0.97f, at.z + 0.2f }, 0.42f, kWarm, 0.14f * lit);
                };
                if (variant == 2) {          // lantern festival: strings of paper lanterns and stalls
                    const float z = -1.85f, top = 2.15f, y0 = GroundHeight(fx, z) + top, y1 = GroundHeight(fx + spacing, z) + top;
                    DrawShape(sLanternPole, Place(ground(fx, z)));
                    for (int k = 0; k < 3; k++) {   // the string sags between this pole and the next
                        const float u = (k + 0.5f) / 3.0f;
                        const Vector3 at = { fx + spacing * u, y0 + (y1 - y0) * u - 0.32f * sinf(u * kPi), z };
                        const Vector3 tint = kLantern[(s * 3 + k) & 3];
                        DrawShape(sPaperLantern, Place(at, 1.0f, 0.12f * sinf(time * 1.8f + k + s) + sway, bop), tint, 0.45f + 0.5f * lit);
                        AddHalo(Vector3{ at.x, at.y, at.z + 0.15f }, 0.32f, tint, 0.16f * lit);
                    }
                    if (rMid < 0.26f) DrawShape(sStall, Place(ground(midAt.x, -3.6f), 1.15f));
                    else if (rMid < 0.72f) tree(midAt, size * 1.12f, sCrown, kBlossom[Hash(s, 12) % 3]);
                } else if (variant == 1) {   // a stream with red bridges, koi and lilies
                    if (rNear < 0.24f) flowers(nearAt, 3, 0.8f);
                    else if (rNear < 0.4f) stoneLantern(nearAt);
                    else if (rNear < 0.48f) DrawShape(sRock, Place(nearAt, small + 0.3f));
                    if (rMid < 0.5f) tree(midAt, size, sCrown, kBlossom[Hash(s, 12) % 3]);
                    else if (rMid < 0.7f) DrawShape(sReed, Place(ground(midAt.x, -4.2f), 1.1f, sway * 2.0f, bop));
                    if (rExtra < 0.12f) DrawShape(sBridge, Place(afloat(fx + 1.2f, -6.5f, 0.02f)), redPaint);
                    else if (rExtra < 0.5f)    // koi circling just under the surface
                        DrawShape(sKoi, Place(afloat(waterX + 0.5f * cosf(time * 0.8f + s), waterZ + 0.3f * sinf(time * 0.8f + s), 0.02f)), (s & 1) ? white : Vector3{ 1.0f, 0.9f, 0.9f });
                    else if (rExtra < 0.8f) DrawShape(sLily, Place(afloat(waterX, waterZ, 0.01f), 1.0f + Hash01(s, 5) * 0.6f));
                } else {                     // the garden: stone lanterns, bamboo, gates
                    if (rNear < 0.26f) flowers(nearAt, 3, 0.8f);
                    else if (rNear < 0.34f) DrawShape(sBush, Place(nearAt, small, sway, bop), Vector3Multiply(kLeaf[1], night));
                    else if (rNear < 0.42f) DrawShape(sRock, Place(nearAt, small + 0.3f));
                    else if (rNear < 0.58f) stoneLantern(nearAt);
                    if (rMid < 0.62f) tree(midAt, size * 1.12f, sCrown, kBlossom[Hash(s, 12) % 3]);
                    else if (rMid < 0.84f) DrawShape(sBamboo, Place(midAt, 0.9f + Hash01(s, 11) * 0.4f, sway * 0.6f), night);
                }
                if (rFar < 0.10f) DrawShape(sGate, Place(ground(farAt.x, -10.0f), 1.35f));
                else if (rFar < 0.62f) {
                    if (Hash(s, 18) % 4) tree(farAt, farSize, sCrown, Vector3Scale(kBlossom[Hash(s, 19) % 3], 0.94f));
                    else tree(farAt, farSize, sPine, Vector3Scale(kLeaf[1], 0.85f));
                }
                if (rFront < 0.22f) DrawShape(sFlower, Place(frontAt, 1.2f, sway, bop), kPetal[1 + (Hash(s, 27) & 1) * 2]);
                else if (rFront < 0.3f) DrawShape(sRock, Place(frontAt, 0.7f));
                break;
            }
            case BIOME_AUTUMN: {
                if (variant == 1) {          // pumpkin patch: rows of pumpkins behind a fence, a scarecrow keeping watch
                    fence(-1.75f);
                    for (int row = 0; row < 3; row++)
                        if (Hash01(s, 34 + row) < 0.75f)
                            DrawShape(sPumpkin, Place(ground(fx + 0.4f + Hash01(s, 37 + row) * 1.6f, -3.0f - row * 1.3f), 0.7f + Hash01(s, 5 + row) * 0.5f, 0.0f, bop));
                    if (rExtra < 0.12f) DrawShape(sScarecrow, Place(ground(fx + 1.2f, -7.0f), 1.2f, 0.06f * sinf(time * 2.0f + s) + sway));
                    if (rFar < 0.2f) DrawShape(sHay, Place(farAt, 1.3f));
                    else if (rFar < 0.68f) tree(farAt, farSize, sCrown, Vector3Scale(kFall[Hash(s, 19) % 4], 0.9f));
                } else if (variant == 2) {   // harvest village: houses with smoking chimneys, hay, lamps
                    if (rNear < 0.16f) DrawShape(sPumpkin, Place(nearAt, 0.7f + Hash01(s, 5) * 0.5f, 0.0f, bop));
                    else if (rNear < 0.32f) lamp(nearAt);
                    else if (rNear < 0.46f) DrawShape(sLeafPile, Place(nearAt, small + 0.2f), Vector3Multiply(kFall[Hash(s, 6) % 4], night));
                    else if (rNear < 0.56f) DrawShape(sBarrel, Place(nearAt, 1.0f));
                    if (rMid < 0.26f) house(ground(midAt.x, -5.6f), Vector3{ 0.62f, 0.40f, 0.34f }, lit);
                    else if (rMid < 0.42f) DrawShape(sHay, Place(midAt, 0.9f));
                    else if (rMid < 0.72f) tree(midAt, size, sCrown, kFall[Hash(s, 12) % 4]);
                    if (rFar < 0.16f) house(homeAt, tiles, lit);
                    else if (rFar < 0.66f) tree(farAt, farSize, (Hash(s, 18) % 3) ? sCrown : sPoplar, Vector3Scale(kFall[Hash(s, 19) % 4], 0.9f));
                } else {                     // deep woods: trees close together, mushrooms, stumps, leaf piles
                    if (rNear < 0.26f) DrawShape(sMushroom, Place(nearAt, 1.3f, sway, bop));
                    else if (rNear < 0.4f) DrawShape(sStump, Place(nearAt, small));
                    else if (rNear < 0.5f) DrawShape(sRock, Place(nearAt, small + 0.3f));
                    else if (rNear < 0.7f) DrawShape(sLeafPile, Place(nearAt, small + 0.2f), Vector3Multiply(kFall[Hash(s, 6) % 4], night));
                    if (rMid < 0.85f) {
                        if (Hash(s, 13) % 5) tree(midAt, size, sCrown, kFall[Hash(s, 12) % 4]);
                        else tree(midAt, size, sPine, Vector3Scale(kLeaf[1], 0.8f));
                    }
                    if (rExtra < 0.6f) tree(ground(fx + Hash01(s, 38) * 2.0f, -6.6f - Hash01(s, 39) * 2.0f), size * 1.15f, sCrown, Vector3Scale(kFall[Hash(s, 36) % 4], 0.95f));
                    if (rFar < 0.8f) tree(farAt, farSize, sCrown, Vector3Scale(kFall[Hash(s, 19) % 4], 0.9f));
                }
                if (rFront < 0.16f) DrawShape(sPumpkin, Place(frontAt, 0.6f, 0.0f, bop));
                else if (rFront < 0.28f) DrawShape(sLeafPile, Place(frontAt, 0.7f), Vector3Multiply(kFall[Hash(s, 28) % 4], night));
                else if (rFront < 0.36f) DrawShape(sRock, Place(frontAt, 0.7f));
                break;
            }
            case BIOME_SNOW: {
                auto snowyPine = [&](Vector3 at, float scale, float shade) {
                    tree(at, scale, sPine, Vector3Scale(pineGreen, shade));
                    DrawShape(sSnowCap, Place(at, scale, sway, treeBop), Vector3Multiply(snowTint, night));
                };
                if (rNear < 0.14f) DrawShape(sSnowman, Place(nearAt, 1.0f, sway, bop));
                else if (rNear < 0.28f) DrawShape(sRock, Place(nearAt, small + 0.3f), Vector3{ 0.9f, 0.94f, 1.0f });
                else if (rNear < 0.40f) lamp(nearAt);
                else if (rNear < 0.52f) DrawShape(sBush, Place(nearAt, small), Vector3Multiply(snowTint, night));   // a snowdrift
                if (variant == 1) {          // frozen river: skating marks on the ice, igloos on the far bank
                    if (rMid < 0.5f) snowyPine(midAt, size * 0.9f, 1.0f);
                    if (rExtra < 0.4f) DrawShape(sRing, Place(afloat(waterX, waterZ, 0.02f), 0.5f + Hash01(s, 5) * 0.5f), Vector3Multiply(white, night));
                    if (rFar < 0.14f) DrawShape(sIgloo, Place(ground(farAt.x, -10.4f), 1.1f), Vector3Multiply(snowTint, night));
                    else if (rFar < 0.66f) snowyPine(farAt, farSize, 0.9f);
                } else if (variant == 2) {   // pine forest: trees close together, the odd lonely cabin
                    if (rMid < 0.88f) snowyPine(midAt, size, 1.0f);
                    if (rExtra < 0.7f) snowyPine(ground(fx + Hash01(s, 38) * 2.0f, -6.8f - Hash01(s, 39) * 2.0f), size * 1.2f, 0.95f);
                    if (rFar < 0.06f) house(homeAt, snowTint, std::max(lit, 0.55f));
                    else if (rFar < 0.85f) snowyPine(farAt, farSize, 0.9f);
                } else {                     // the village: cabins that keep a light on
                    if (rMid < 0.62f) snowyPine(midAt, size, 1.0f);
                    if (rFar < 0.20f) house(homeAt, snowTint, std::max(lit, 0.55f));
                    else if (rFar < 0.66f) snowyPine(farAt, farSize, 0.9f);
                }
                if (rFront < 0.2f) DrawShape(sBush, Place(frontAt, 0.6f), Vector3Multiply(snowTint, night));
                else if (rFront < 0.3f) DrawShape(sRock, Place(frontAt, 0.7f), Vector3{ 0.9f, 0.94f, 1.0f });
                break;
            }
            case BIOME_SEASIDE: {
                auto palm = [&](float chance) {   // palms stay on the sand, above the waterline
                    if (rMid >= chance) return;
                    const Vector3 at = ground(midAt.x, -4.4f - Hash01(s, 10) * 1.8f);
                    DrawShape(sPalmTrunk, Place(at, size * 0.9f, sway * 0.7f, treeBop));
                    DrawShape(sPalmLeaves, Place(at, size * 0.9f, sway * 0.7f, treeBop), Vector3Multiply(kLeaf[Hash(s, 12) % 3], night));
                };
                auto boat = [&](float chance) {
                    if (rFar >= chance) return;
                    const Vector3 at = { farAt.x + 0.8f * sinf(time * 0.3f + s), kSeaLevel + 0.05f * sinf(time * 1.7f + s), -11.0f - Hash01(s, 16) * 6.0f };
                    DrawShape(sBoat, Place(at, 1.5f, 0.06f * sinf(time * 1.3f + s)));
                };
                if (variant == 1) {          // harbour: a pier, crates and barrels, now and then a lighthouse
                    if (rNear < 0.16f) DrawShape(sCrate, Place(nearAt, 1.0f + Hash01(s, 5) * 0.4f));
                    else if (rNear < 0.30f) DrawShape(sBarrel, Place(nearAt, 1.0f));
                    else if (rNear < 0.44f) lamp(nearAt);
                    else if (rNear < 0.54f) DrawShape(sRock, Place(nearAt, small + 0.2f));
                    if (rExtra < 0.12f) DrawShape(sPier, Place(Vector3{ fx + 1.2f, kSeaLevel + 0.1f, -6.4f }));
                    else if (rExtra < 0.19f) {
                        const Vector3 at = ground(fx + 1.2f, -6.2f);
                        const float beam = 0.5f + 0.5f * sinf(time * 2.2f + s);   // the lamp turns
                        DrawShape(sLighthouse, Place(at, 1.25f));
                        DrawShape(sLighthouseLamp, Place(at, 1.25f), white, 0.3f + 0.7f * lit * beam);
                        AddHalo(Vector3{ at.x, at.y + 4.7f, at.z + 0.4f }, 0.9f + 0.5f * beam, kWarm, 0.22f * lit * beam);
                    }
                    palm(0.15f);
                    boat(0.36f);
                } else if (variant == 2) {   // rocky cove: stacks of rock in the water, crabs on the sand
                    if (rNear < 0.3f) DrawShape(sRock, Place(nearAt, small + 0.5f));
                    else if (rNear < 0.5f) DrawShape(sCrab, Place(ground(nearAt.x + 0.35f * sinf(time * 2.4f + s), nearAt.z), 1.0f, 0.0f, bop));
                    else if (rNear < 0.62f) DrawShape(sShell, Place(nearAt, 1.0f + Hash01(s, 5)), kShellTint[Hash(s, 6) % 3]);
                    if (rExtra < 0.4f) DrawShape(sSeaStack, Place(Vector3{ fx + Hash01(s, 38) * 2.0f, kSeaLevel - 0.15f, -10.0f - Hash01(s, 39) * 6.0f }, 1.0f + Hash01(s, 5) * 0.9f));
                    palm(0.25f);
                    boat(0.1f);
                } else {                     // the beach: umbrellas, sandcastles, starfish
                    if (rNear < 0.16f) DrawShape(sUmbrella, Place(nearAt, 1.1f, sway * 0.5f));
                    else if (rNear < 0.28f) DrawShape(sCastle, Place(nearAt, 1.0f));
                    else if (rNear < 0.46f) DrawShape(sShell, Place(nearAt, 1.0f + Hash01(s, 5)), kShellTint[Hash(s, 6) % 3]);
                    else if (rNear < 0.56f) DrawShape(sRock, Place(nearAt, small + 0.2f));
                    else if (rNear < 0.62f) lamp(nearAt);
                    palm(0.4f);
                    boat(0.22f);
                }
                if (rFront < 0.24f) DrawShape(sShell, Place(frontAt, 1.2f), kShellTint[Hash(s, 27) % 3]);
                else if (rFront < 0.34f) DrawShape(sRock, Place(frontAt, 0.7f));
                break;
            }
        }

        // Small pastel butterflies join in behind the path once the streak is going.
        if (gJoy > 0.4f && Hash01(s, 90) < (gJoy - 0.4f) * 1.4f) {
            static const Vector3 kPastel[3] = { { 1.0f, 0.72f, 0.84f }, { 1.0f, 0.92f, 0.6f }, { 0.82f, 0.74f, 1.0f } };
            const float phase = Hash01(s, 91) * 6.283f;
            const float x = fx + Hash01(s, 92) * 2.0f + 0.5f * sinf(time * 0.9f + phase), z = -2.2f - Hash01(s, 93) * 3.2f;
            const float y = std::max(GroundHeight(x, z), kSeaLevel) + 1.0f + Hash01(s, 94) * 1.3f + 0.25f * sinf(time * 2.1f + phase);
            const float flap = 0.1f + 1.0f * (0.5f + 0.5f * sinf(time * 16.0f + phase));
            const Matrix body = Place(Vector3{ x, y, z }, 0.5f);
            DrawShape(sWing, MatrixMultiply(MatrixRotateY(-flap), body), kPastel[Hash(s, 95) % 3], 0.6f);
            DrawShape(sWing, MatrixMultiply(MatrixRotateY(kPi + flap), body), kPastel[Hash(s, 95) % 3], 0.6f);
        }
    }

    // Flowers that bloomed because of the streak: they spring up with a bounce.
    for (const Bloom& b : gBlooms) {
        if (b.x < gViewCentre - gViewHalf * 1.6f - 2.0f || b.x > gViewCentre + gViewHalf * 1.6f + 2.0f) continue;
        const float k = std::clamp((time - b.born) * 3.5f, 0.0f, 1.0f);
        const float size = b.size * k * (1.0f + 0.45f * sinf(k * kPi));
        DrawShape(sFlower, Place(Vector3{ b.x, GroundHeight(b.x, b.z), b.z }, size, 0.1f * gJoy * sinf(time * 3.2f + b.x), bop), kPetal[b.tint]);
    }
}

// How the cat holds itself. On the path it walks along x; at home it goes
// anywhere on the floor, turns, sits, naps and looks up.
struct CatPose {
    Vector3 at = { 0, 0, 0 };   // where its back hips stand, on the ground
    float yaw = 0.0f;           // 0 faces along +x (the way the path goes)
    float step = 0.0f;          // walk cycle, in radians
    float slope = 0.0f;         // of the ground under it
    bool  walking = false;
    float sit = 0.0f;           // 0..1
    float sleep = 0.0f;         // 0..1: lying curled up, eyes shut
    float look = 0.0f;          // 0..1: head tipped up (at a window)
    float headYaw = -0.78f;     // three-quarter view towards the camera on the path
    float eat = 0.0f;           // 0..1: head down at the bowl
    bool  pleased = false;      // eyes smile shut
    bool  paws = false;         // Two Paws: sitting up, each front paw swiping out to its own side
};

// How far out a paw is, 0..1: there almost at once, held for a moment, and back.
static float PawOut(int paw)
{
    const float v = gPawAge[paw] / kPawTime;
    if (v >= 1.0f) return 0.0f;
    if (v < 0.12f) { const float k = 1.0f - v / 0.12f; return 1.0f - k * k * k; }
    if (v < 0.4f) return 1.0f;
    const float k = (v - 0.4f) / 0.6f;
    return 1.0f - k * k * (3.0f - 2.0f * k);
}
static float CushionHeight() { return kCushionLift + 0.035f * sinf(gScene.time * 2.1f) + 0.05f * gScene.beat + gPawArrive; }
// How much light toys and cushion give off by themselves, so they never sink into the night.
static float PawGlow() { return 0.45f * std::clamp((gPalette.lamps - 0.3f) / 0.7f, 0.0f, 1.0f); }

static void DrawCatPose(const CatPose& p);

// Where the song is in beats (beat 3.5 is halfway between the fourth and
// fifth), or a negative number when there is no beat grid or no song.
static double BeatPos(double t)
{
    const std::vector<double>& b = gSong.beats;
    if (b.size() < 8 || !(PathFollowsSong() || gLobbyLive)) return -1.0;
    const auto it = std::upper_bound(b.begin(), b.end(), t);
    if (it == b.begin()) return (t - b[0]) / (b[1] - b[0]);
    if (it == b.end()) return (double)(b.size() - 1) + (t - b.back()) / (b.back() - b[b.size() - 2]);
    const size_t i = (size_t)(it - b.begin()) - 1;
    return (double)i + (t - b[i]) / (b[i + 1] - b[i]);
}

static void DrawCat(float x, bool walking, float sit = 0.0f)
{
    CatPose p;
    p.at = Vector3{ x, PathHeight(x), 0.0f };
    p.step = x * 3.0f;   // short legs take quick little steps
    // With a beat to follow, the cat's paws land in time with it: one step a beat,
    // or two for slow songs.
    const double beat = BeatPos(gSongNow);
    if (beat >= 0.0) p.step = (float)(kPi * beat * (gSong.bpm < 105.0 ? 2.0 : 1.0));
    p.slope = atanf((PathHeight(x + 0.4f) - PathHeight(x - 0.4f)) / 0.8f);
    p.walking = walking && sit < 0.3f;
    if (sit > 0.0f) {   // beside the song list it sits down and turns to you, a little towards the list
        const float k = sit * sit * (3.0f - 2.0f * sit);
        p.sit = k;
        p.yaw = (-kPi / 2 - 0.45f) * k;
        p.headYaw = -0.78f + 1.05f * k;
        p.slope *= 1.0f - k;
    }
    if (PawsShown()) {   // on its cushion, facing you, leaning after whatever it swipes at
        p.at = Vector3{ x + 0.24f * (PawOut(1) - PawOut(0)), PathHeight(x) + CushionHeight() + 0.03f, -0.05f };
        p.walking = false;
        p.sit = 1.0f;
        p.slope = 0.0f;
        p.yaw = -kPi / 2;
        p.headYaw = 0.42f * gPawLook;
        p.look = 0.9f * gPawUp;
        p.paws = true;
        DrawShape(sCushion, Place(Vector3{ x, PathHeight(x) + CushionHeight(), 0.05f }, 1.0f, 0.06f * (PawOut(0) - PawOut(1))), Vector3{ 1, 1, 1 }, 0.2f + PawGlow());
    }
    DrawCatPose(p);
}

static void DrawCatPose(const CatPose& p)
{
    const float joy = gJoy;
    const float ground = p.at.y;
    const bool walking = p.walking;
    const float u = gCatAction >= 0 ? gCatActionAge / kActionTime[gCatAction] : 1.0f;
    const float arc = u < 1.0f ? sinf(kPi * u) : 0.0f;
    // Hits are snappy: the pose is reached within a few hundredths of a second
    // of the key press, which is the moment the thing is hit, held for a
    // moment, then let go with a little dip past rest. Nothing waits on a wind-up.
    auto strike = [](float v, float attack, float hold) {
        if (v >= 1.0f) return 0.0f;
        if (v < attack) { const float k = 1.0f - v / attack; return 1.0f - k * k * k; }
        if (v < hold) return 1.0f;
        const float k = (v - hold) / (1.0f - hold);
        return 1.0f - k * k * (3.0f - 2.0f * k) - 0.12f * sinf(kPi * k) * k;
    };
    float lift = 0, pitch = 0, roll = 0, frontLegs = 0, paw = 0, tuck = 0;
    float lunge = 0, stretch = 0, hindPush = 0, reach = 0, headTurn = 0, tailFlick = 0, otherPaw = 0;
    if (p.paws) roll = 0.26f * (PawOut(0) - PawOut(1));   // the swipes themselves are in the legs, below
    if (u < 1.0f && !(p.paws && (gCatAction == ACT_BAT || gCatAction == ACT_SWAT))) switch (gCatAction) {
        case ACT_HOP: {
            // Spring off at once, stay up while the log passes underneath, land with a squash.
            const float air = std::clamp(u / 0.82f, 0.0f, 1.0f);
            lift = 1.05f * 4.0f * air * (1.0f - air);
            pitch = air < 1.0f ? 0.38f * cosf(kPi * air) : 0.0f;
            tuck = sinf(kPi * air);
            hindPush = 1.0f - std::clamp(u / 0.25f, 0.0f, 1.0f);   // the hind legs kick back as it takes off
            stretch = u < 0.3f ? 0.14f * sinf(kPi * u / 0.3f) : u > 0.82f ? -0.2f * sinf(kPi * (u - 0.82f) / 0.18f) : 0.0f;
            tailFlick = 0.6f * sinf(kPi * air);
            break;
        }
        case ACT_BAT: {
            // A quick low swipe with one paw, the body lunging after it.
            const float k = strike(u, 0.12f, 0.36f);
            lunge = 0.16f * k; pitch = -0.34f * k; lift = 0.04f * k;
            paw = 1.9f * k; otherPaw = -0.35f * k; reach = 0.5f * k;
            stretch = -0.06f * k; headTurn = 0.55f * k; tailFlick = 0.5f * k;
            break;
        }
        case ACT_SWAT: {
            // A little leap with a paw thrown up and across at the butterfly.
            const float k = strike(u, 0.14f, 0.4f);
            lift = 0.52f * k; pitch = 0.62f * k; lunge = 0.06f * k;
            paw = 2.5f * k + 0.5f * std::max(0.0f, sinf(kPi * std::clamp((u - 0.1f) / 0.5f, 0.0f, 1.0f)));
            otherPaw = 0.6f * k; reach = 0.4f * k;
            stretch = 0.1f * k; headTurn = 0.4f * k; tailFlick = 0.7f * k;
            break;
        }
        case ACT_RING: {
            // Up on the hind legs, both paws reaching for the bell, with a little shake.
            const float k = strike(u, 0.15f, 0.5f);
            pitch = 1.12f * k; lift = 0.2f * k;
            frontLegs = 2.1f * k + 0.25f * sinf(u * kPi * 7.0f) * k;
            stretch = 0.12f * k; headTurn = 0.3f * k; tailFlick = 0.4f * k;
            break;
        }
        case ACT_STUMBLE: roll += 0.35f * sinf(u * kPi * 4) * (1 - u); pitch = -0.15f * arc; break;
    }
    if (gHopToo && gCatAction >= 0) {   // and in the air at the same time, clearing the log
        const float air = std::clamp(gCatActionAge / kActionTime[ACT_HOP] / 0.82f, 0.0f, 1.0f);
        lift = std::max(lift, 1.05f * 4.0f * air * (1.0f - air));
        hindPush = std::max(hindPush, 1.0f - std::clamp(gCatActionAge / kActionTime[ACT_HOP] / 0.25f, 0.0f, 1.0f));
    }
    const float phase = p.step;
    const bool stepping = walking && lift < 0.05f;
    // Sitting: hips down, front up. Lying: everything down and tucked in.
    lift += -0.12f * p.sit - 0.2f * p.sleep;
    pitch += 0.36f * p.sit * (1.0f - p.sleep);
    tuck = std::max(tuck, p.sleep);
    // A happy cat prances: a bigger bounce in its step, and a little hop on every beat.
    const float bob = walking ? (0.03f + 0.06f * joy) * fabsf(cosf(phase)) + 0.06f * joy * gScene.beat : 0.0f;
    const float slope = p.slope;

    // The whole cat pivots around its back hips, so pitching up reads as standing.
    // It stretches upwards for an instant on every perfect hit.
    const Vector3 hips = { -0.24f, 0.31f, 0.0f };
    Matrix root = MatrixTranslate(-hips.x, -hips.y, -hips.z);
    root = MatrixMultiply(root, MatrixRotateX(roll));
    root = MatrixMultiply(root, MatrixRotateZ(pitch + slope * 0.7f));
    root = MatrixMultiply(root, MatrixTranslate(hips.x, hips.y, 0.0f));
    const float sy = 1.0f + 0.1f * gJoyKick + stretch, sxz = 1.0f - 0.5f * stretch;   // squash and stretch keep the volume
    root = MatrixMultiply(root, MatrixScale(kCatSize * sxz, kCatSize * sy, kCatSize * sxz));
    root = MatrixMultiply(root, MatrixTranslate(lunge, 0.0f, 0.0f));
    root = MatrixMultiply(root, MatrixRotateY(p.yaw));
    root = MatrixMultiply(root, MatrixTranslate(p.at.x, ground + lift + bob, p.at.z));

    const Vector3 plain = { 1, 1, 1 };
    const float lift2 = 0.3f;    // how far the cat's shading is pulled towards its true colours
    DrawShape(sCatBody, root, plain, lift2);
    DrawShape(sCatNeck, root, plain, lift2);
    if (gWearBack == 1) {
        DrawShape(sCatBack, root, plain, lift2);
    } else if (gWearBack == 2) {   // the balloon trails behind and bobs
        const float sway = 0.1f * sinf(gScene.time * 1.7f) + 0.05f * gScene.beat;
        const Matrix tied = p.paws ? MatrixMultiply(MatrixRotateX(-0.62f + sway), MatrixTranslate(-0.20f, 0.62f, -0.1f))   // beside the head, not behind it
                                   : MatrixMultiply(MatrixRotateZ(0.25f + sway), MatrixTranslate(-0.20f, 0.67f, 0));
        DrawShape(sCatBack, MatrixMultiply(tied, root), plain, 0.35f);
    } else if (gWearBack == 3) {   // wings flutter, faster when happy
        const float flap = 0.35f + 0.45f * sinf(gScene.time * (7.0f + 6.0f * joy));
        for (int side = -1; side <= 1; side += 2) {
            const Matrix wing = p.paws ? MatrixMultiply(MatrixMultiply(MatrixScale(1.25f, 1.25f, 1.25f), MatrixRotateY(side * (1.45f - 0.6f * flap))), MatrixTranslate(-0.18f, 0.56f, side * 0.2f))   // spread out to both sides
                                       : MatrixMultiply(MatrixRotateX(-side * (0.45f + flap)), MatrixTranslate(-0.08f, 0.64f, side * 0.17f));
            DrawShape(sCatWing, MatrixMultiply(wing, root), plain, p.paws ? 0.85f : 0.5f);
        }
    }

    // The head is big, stays roughly level, is turned a little towards the camera, and nods along when happy.
    Matrix head = MatrixScale(1.22f, 1.22f, 1.22f);
    head = MatrixMultiply(head, MatrixRotateX(0.05f * sinf(gScene.time * 0.9f)));   // a slow curious tilt
    head = MatrixMultiply(head, MatrixRotateY(p.headYaw + (-0.15f - p.headYaw) * headTurn));   // three-quarter view, turning to look at what it hits
    head = MatrixMultiply(head, MatrixRotateZ(-pitch * 0.55f + 0.05f * sinf(gScene.time * 1.3f) + 0.09f * joy * sinf(gScene.wag * 1.5f) + 0.45f * p.look -
                                              0.35f * p.sleep - (0.35f + 0.08f * sinf(gScene.time * 9.0f)) * p.eat));
    head = MatrixMultiply(head, MatrixTranslate(0.33f + 0.06f * p.eat, 0.76f + 0.02f * sinf(phase * 2) - 0.16f * p.sleep - 0.2f * p.eat, 0.04f));
    head = MatrixMultiply(head, root);
    DrawShape(sCatHead, head, plain, 0.48f);
    if (!p.paws) DrawShape(sCatCheeks, head, plain, 0.48f);
    DrawShape(sCatHat, head, plain, gWearHat == 10 ? 0.85f : 0.3f);
    // Rosy cheeks all the time, rosier when happy.
    DrawShape(sCatBlush, head, plain, joy > 0.3f ? 0.9f : 0.45f);
    const bool blinking = fmodf(gScene.time, 3.7f) < 0.12f;
    const bool pleased = p.pleased || (gState == ST_PLAYING && gJudgeKind == J_PERFECT && gJudgeAge < 0.3f) || joy > 0.6f;   // eyes smile shut
    const Matrix eyes = MatrixMultiply(MatrixScale(1.0f, blinking || p.sleep > 0.5f ? 0.12f : pleased ? 0.42f : 1.0f, 1.0f), MatrixTranslate(0, 0.0f, 0));
    const bool startled = p.paws && gState == ST_PLAYING && ((gCatAction == ACT_STUMBLE && gCatActionAge < 0.45f) || gPawOops < 0.3f);   // a miss, or the wrong paw: wide-eyed for a moment
    if (startled) DrawShape(sCatEyes, MatrixMultiply(MatrixScale(1.0f, 1.12f, 1.0f), head), plain, 0.55f);
    else if (p.paws && pleased) DrawShape(sCatSmile, head, plain, 0.55f);   // from the front, half-shut eyes would look cross
    else DrawShape(sCatEyes, MatrixMultiply(eyes, head), plain, 0.55f);

    // Legs: diagonal pairs step together, and each paw lifts as its leg swings forward.
    for (int i = 0; i < 4; i++) {
        const bool front = i < 2, nearSide = (i & 1) == 0;
        const float legPhase = phase + ((front == nearSide) ? 0.0f : kPi);
        float upper = stepping ? 0.55f * sinf(legPhase) : 0.0f;
        float lower = stepping ? -0.8f * std::max(0.0f, cosf(legPhase)) : 0.0f;
        const float sitting = p.sit * (1.0f - p.sleep);
        if (front) upper -= 0.36f * sitting;                                     // front legs stay upright under the raised chest
        else { upper += 1.25f * sitting; lower -= 1.7f * sitting; }              // hind legs fold forward under the hips
        const bool swinging = nearSide == gPawNear;   // the paws take turns swiping
        if (front) {
            upper += frontLegs + tuck + (swinging ? paw : otherPaw);
            lower -= 0.8f * tuck + 0.3f * frontLegs + (swinging ? 0.1f * paw - reach : 0.0f);
        } else {
            upper -= tuck * 0.9f + 0.9f * hindPush;
            lower += 0.3f * tuck + 0.5f * hindPush;
        }
        const Vector3 hip = front ? Vector3{ 0.22f, 0.30f, nearSide ? 0.14f : -0.14f } : Vector3{ -0.24f, 0.31f, (nearSide ? 1.0f : -1.0f) * (p.paws ? 0.27f : 0.16f) };
        const float out = p.paws && front ? std::max(PawOut(nearSide ? 0 : 1), 0.42f * gPawReady[nearSide ? 0 : 1]) : 0.0f, outward = nearSide ? 1.0f : -1.0f;   // facing you, its near side is on the left
        if (out != 0.0f) { upper *= 1.0f - out; lower *= 1.0f - out; }
        Matrix thigh = MatrixRotateZ(upper);
        if (p.paws && !front) thigh = MatrixMultiply(MatrixMultiply(MatrixScale(1.25f, 1.25f, 1.25f), thigh), MatrixRotateY(-outward * 0.75f));   // haunches out to the sides, as a sitting cat's are
        if (out != 0.0f) thigh = MatrixMultiply(MatrixMultiply(MatrixScale(1.0f, 1.0f + 1.1f * out, 1.0f), thigh), MatrixRotateX(-outward * 1.3f * out));   // a cartoon's long reach
        thigh = MatrixMultiply(thigh, MatrixTranslate(hip.x, hip.y, hip.z));
        const Matrix shin = MatrixMultiply(MatrixMultiply(MatrixRotateZ(lower), MatrixTranslate(0, -0.13f, 0)), thigh);
        DrawShape(sCatThigh[front ? 0 : 1], MatrixMultiply(thigh, root), plain, lift2);
        DrawShape(sCatShin[front ? 0 : 1], MatrixMultiply(shin, root), plain, lift2);
        if (out > 0.0f && gPawAge[nearSide ? 0 : 1] < 0.5f * kPawTime) {   // the arc of a swipe to the side
            gSwoosh.alpha = 0.85f * (1.0f - gPawAge[nearSide ? 0 : 1] / (0.5f * kPawTime));
            for (int k = 0; k < 10; k++) {
                const float a = 0.35f + (1.3f * out - 0.35f) * k / 9.0f;
                const Vector3 dir = { 0.0f, -cosf(a), outward * sinf(a) };
                gSwoosh.inner[k] = Vector3Transform(Vector3Add(hip, Vector3Scale(dir, 0.34f)), root);
                gSwoosh.outer[k] = Vector3Transform(Vector3Add(hip, Vector3Scale(dir, 0.72f)), root);
            }
            gSwoosh.count = 10;
        }
        // The swiping paw's arc, trailing just behind it, for the translucent pass.
        if (!p.paws && front && swinging && (gCatAction == ACT_BAT || gCatAction == ACT_SWAT) && u < 0.5f && PathFollowsSong()) {
            const float to = upper, from = std::max(-0.3f, to - 1.6f);
            gSwoosh.count = 0;
            gSwoosh.alpha = 0.8f * (1.0f - u / 0.5f);
            if (to - from > 0.3f) {
                for (int k = 0; k < 10; k++) {
                    const float a = from + (to - from) * k / 9.0f;
                    const Vector3 dir = { sinf(a), -cosf(a), 0.0f };
                    gSwoosh.inner[k] = Vector3Transform(Vector3Add(hip, Vector3Scale(dir, 0.22f)), root);
                    gSwoosh.outer[k] = Vector3Transform(Vector3Add(hip, Vector3Scale(dir, 0.5f)), root);
                }
                gSwoosh.count = 10;
            }
        }
    }

    // The tail goes up and wags faster with the mood; the wave travels from base to tip.
    // Sitting, it lies along the floor; asleep, it curls round towards the front.
    const float amp = (0.12f + 0.14f * joy) * (1.0f - 0.8f * p.sleep);
    const float rest = std::max(p.sit, p.sleep);
    Matrix seg = MatrixMultiply(MatrixRotateZ(0.95f - 0.4f * joy + 1.1f * rest - 0.5f * tailFlick + amp * sinf(gScene.wag) + 0.1f * gScene.beat), MatrixTranslate(-0.40f, 0.50f, 0));
    if (p.paws)   // out to one side, where it can be seen from the front
        seg = MatrixMultiply(MatrixMultiply(MatrixRotateZ(0.35f), MatrixRotateX(-1.35f + 0.5f * amp * sinf(gScene.wag) + 0.18f * gScene.beat)), MatrixTranslate(-0.36f, 0.42f, -0.10f));
    for (int i = 0; i < 5; i++) {
        if (p.paws && i > 0) seg = MatrixMultiply(MatrixMultiply(MatrixRotateX(0.42f + 1.2f * amp * sinf(gScene.wag - i * 0.7f)), MatrixTranslate(0, 0.18f, 0)), seg);
        else if (i > 0) seg = MatrixMultiply(MatrixMultiply(MatrixMultiply(MatrixRotateZ(-0.28f - 0.12f * rest + amp * sinf(gScene.wag - i * 0.7f)), MatrixRotateX(-0.45f * p.sleep)),
                                                       MatrixTranslate(0, 0.18f, 0)), seg);
        DrawShape(sCatTail[i], MatrixMultiply(seg, root), plain, lift2);
    }
}

// Two Paws: yarn rolls in from both sides, pink for the left paw and blue for the
// right; the mouse rolls in the same way and then flies back and forth.
static void DrawToys(double t)
{
    const int total = (int)gChart->time.size();
    const Vector3 white = { 1, 1, 1 }, dull = { 0.6f, 0.6f, 0.66f };
    for (int i = gTail; i < total; i++) {
        if (PawBeyond(i, 1.0f)) break;
        const int state = gNoteState[i], side = PawSide(i), next = PawNextLive(i);
        if (state == 5 || !PawInPlay(i)) continue;
        const bool hit = PawWasHit(i), mouse = gPawNext[i] >= 0 || gPawPrev[i] >= 0;
        const float since = state ? (float)t - gNoteWhen[i] : 0.0f;
        Vector3 at = PawPosition(i, t);
        if (hit && since < 0.12f) {
            const float k = 1.0f - since / 0.12f;
            const Vector3 spot = PawSpot(side);
            AddHalo(Vector3{ spot.x - side * 0.26f, spot.y + 0.12f, 0.6f }, 0.22f + 0.16f * (1.0f - k), Mix(kActionColor[gNoteAction[i]], white, 0.7f), (state == 1 ? 0.75f : 0.5f) * k);
        }
        if (state && next >= 0) continue;   // on its way over: drawn as the hit it is flying to
        float size = mouse ? 1.3f : 1.2f, spin = 0.0f, face = (float)-side;
        if (state == 4 && mouse) {   // it got away: a startled hop, and off it runs, behind the toys still coming
            if (since > 0.95f) continue;
            const float run = std::max(0.0f, since - 0.16f);
            at = PawSpot(side);
            at.x += side * run * 6.5f;
            at.y += since < 0.16f ? 0.45f * sinf(since / 0.16f * kPi) : 0.09f * fabsf(sinf(run * 26.0f));
            at.z -= std::min(1.0f, since * 4.0f) * 1.1f;
            face = (float)side;
        } else if (state) {
            const float life = hit ? (mouse ? 0.7f : 0.5f) : 0.55f;
            if (since > life) continue;
            at = PawSpot(side);
            // Hit, it is batted back where it came from, yarn away into the scenery so it is not taken for the next one;
            // missed, it bumps the cushion and flops away.
            at.x += side * since * (hit ? 8.0f : 1.6f) - (hit ? 0.0f : side * 0.25f);
            at.y += hit ? since * 4.5f - since * since * (mouse ? 1.0f : 6.0f) : 0.5f * sinf(std::min(1.0f, since / 0.35f) * kPi);
            if (hit && !mouse) at.z -= since * 9.0f;
            size *= 1.0f - since / life;
            spin = -side * since * 14.0f;
        } else if (gPawPrev[i] >= 0) {   // in the air over the cat, nose first
            const float u = std::clamp(1.0f - (float)(gChart->time[i] - t) / PawFlightTime(i), 0.0f, 1.0f), high = PawFlightHeight(i);
            face = (float)side;
            spin = side * atan2f(high * 4.0f * (1.0f - 2.0f * u), 1.6f * 2.0f * kPawReach * std::max(0.25f, 6.0f * u * (1.0f - u)));
            const Vector3 from = PawSpot(-side), to = PawSpot(side);
            for (int k = 1; k < 9; k++) {   // where it will come down, in the waiting paw's colour
                const float w = u + (1.0f - u) * k / 9.0f;
                AddHalo(Vector3{ from.x + (to.x - from.x) * w * w * (3.0f - 2.0f * w), from.y + high * 4.0f * w * (1.0f - w), 0.1f }, 0.075f,
                        Mix(kActionColor[gNoteAction[i]], white, 0.25f), 0.75f);
            }
        } else if (mouse) at.y += 0.05f * fabsf(sinf((float)(gChart->time[i] - t) * 14.0f));   // scurrying
        else spin = side * (float)(gChart->time[i] - t) * PawRollSpeed() / -0.3f;
        const Vector3 tint = state == 4 && !mouse ? dull : white;
        if (mouse) {
            const Matrix body = MatrixMultiply(MatrixMultiply(MatrixScale(size, size, size), MatrixRotateY(face > 0.0f ? -0.35f : kPi + 0.35f)), MatrixRotateZ(spin));
            DrawShape(sMouse, MatrixMultiply(body, MatrixTranslate(at.x, at.y, at.z)), tint, 0.25f + PawGlow());
        } else DrawShape(side < 0 ? sYarn : sYarnRight, Place(at, size, spin), tint, 0.15f + PawGlow());
    }
}

// The objects the chart placed on the path, each in its current state.
static void DrawNotes(double t)
{
    if (!gChart || !PathFollowsSong()) return;
    if (gPaws) { DrawToys(t); return; }
    const int total = (int)gChart->time.size();
    const float limit = gViewCentre + gViewHalf + 4.0f;
    const Vector3 white = { 1, 1, 1 }, dull = { 0.6f, 0.6f, 0.66f };
    for (int i = gTail; i < total; i++) {
        const Vector3 at = NotePosition(i);
        if (at.x > limit) break;
        const int state = gNoteState[i], action = gNoteAction[i];
        if (state == 5) continue;   // not part of what is being practised
        const bool hit = state >= 1 && state <= 3;
        const float since = state ? (float)t - gNoteWhen[i] : 0.0f;
        const Vector3 tint = state == 4 ? dull : white;
        if (hit && since < 0.12f) {   // the moment it is hit, a flash of light on it
            const float k = 1.0f - since / 0.12f;
            AddHalo(Vector3{ at.x, at.y + 0.25f, 0.3f }, 0.55f + 0.35f * (1.0f - k), Mix(kActionColor[action], white, 0.7f), (state == 1 ? 0.75f : 0.5f) * k);
        }

        switch (action) {
            case ACT_HOP:
                DrawShape(sLog, Place(at, 1.0f, 0.0f, hit ? 1.0f + 0.25f * expf(-since * 8.0f) * cosf(since * 30.0f) : 1.0f), tint);
                break;
            case ACT_BAT: {
                const float hold = HoldOf(i);
                if (hold > 0.0f && (state == 0 || gHoldNote == i)) {
                    // The thread lies along the path from the ball to where the long note ends; it is reeled in as it is held.
                    const float tail = (float)(gChart->time[i] + hold) * gScroll + kReach;
                    const float head = gHoldNote == i ? std::max(at.x, gScene.worldX + kReach) : at.x;
                    const Vector3 thread = Vector3Multiply(kActionColor[ACT_BAT], tint), pale = Vector3Multiply(Vector3{ 1.0f, 0.86f, 0.9f }, tint);
                    const float w = 0.07f;
                    int k = 0;
                    for (float xa = head; xa < tail; xa += 0.25f, k++) {
                        const float xb = std::min(tail, xa + 0.25f);
                        const float za = 0.13f * sinf(xa * 4.0f), zb = 0.13f * sinf(xb * 4.0f), ya = PathHeight(xa) + 0.07f, yb = PathHeight(xb) + 0.07f;
                        const Vector3 a = { xa, ya, za - w }, b = { xa, ya, za + w }, c = { xb, yb, zb + w }, d = { xb, yb, zb - w };
                        EmitTri(a, b, c, (k & 1) ? thread : pale, 0.35f);
                        EmitTri(a, c, d, (k & 1) ? thread : pale, 0.35f);
                    }
                    DrawShape(sYarn, Place(Vector3{ tail, PathHeight(tail) + 0.14f, 0.13f * sinf(tail * 4.0f) }, 0.45f), tint);   // the loose end
                    if (gHoldNote == i) {   // the ball trundles along just ahead of the cat
                        const float px = gScene.worldX + kReach + 0.15f;
                        DrawShape(sYarn, Place(Vector3{ px, PathHeight(px) + 0.25f + 0.05f * fabsf(sinf(px * 6.0f)), 0 }, 1.0f, -px * 4.0f), tint);
                        break;
                    }
                }
                if (hit && since > 0.7f) break;
                // Batted yarn rolls off ahead of the cat and shrinks away.
                const float roll = hit ? since : 0.0f;
                const float bounce = hit ? fabsf(sinf(roll * 9.0f)) * 0.5f * (1 - roll / 0.7f) : 0.03f * sinf(gScene.time * 3 + i);
                DrawShape(sYarn, Place(Vector3{ at.x + roll * 9.0f, at.y + bounce, 0 }, hit ? 1.0f - roll / 0.7f : 1.0f, -roll * 14.0f), tint);
                break;
            }
            case ACT_SWAT: {
                if (hit && since > 0.9f) break;
                // A caught butterfly flutters up and away.
                const Vector3 pos = { at.x + (hit ? since * 2.5f : 0.0f), at.y + 0.1f * sinf(gScene.time * 4 + i) + (hit ? since * since * 5.0f : 0.0f), 0 };
                const float flap = 0.1f + 1.0f * (0.5f + 0.5f * sinf(gScene.time * (hit ? 40.0f : 14.0f + 10.0f * gScene.high) + i));
                const Matrix body = Place(pos, 1.35f * (hit ? 1.0f - since / 0.9f : 1.0f));
                DrawShape(sButterflyBody, body, tint);
                DrawShape(sWing, MatrixMultiply(MatrixRotateY(-flap), body), Vector3Multiply(tint, Vector3{ 0.667f, 0.882f, 0.98f }), 0.75f);
                DrawShape(sWing, MatrixMultiply(MatrixRotateY(kPi + flap), body), Vector3Multiply(tint, Vector3{ 0.667f, 0.882f, 0.98f }), 0.75f);
                break;
            }
            case ACT_RING: {
                const Vector3 base = { at.x, PathHeight(at.x), 0 };
                DrawShape(sBellStalk, Place(base), tint);
                const float swing = hit ? 0.9f * expf(-since * 2.5f) * cosf(since * 14.0f) : 0.08f * sinf(gScene.time * 2 + i) + 0.1f * gScene.beat;
                const Matrix bell = MatrixMultiply(MatrixRotateZ(swing), MatrixTranslate(base.x, base.y + 2.4f, 0));
                DrawShape(sBell, bell, tint, hit ? 0.5f + 0.5f * expf(-since * 1.5f) : 0.0f);
                // A rung bell flashes, then stays softly lit like a lantern once it gets dark.
                if (hit) AddHalo(Vector3{ base.x, base.y + 1.75f, 0.15f }, 0.45f, kWarm, 0.10f * gPalette.lamps + 0.25f * expf(-since * 2.0f));
                break;
            }
        }
    }
}

// Translucent things, drawn last without writing depth.
static void DrawSparksAndShadows()
{
    const Vector3 shade = { 0.08f, 0.06f, 0.16f };
    const float catX = gScene.worldX;
    const bool paws = gPaws && PathFollowsSong();
    DrawShape(sShadow, Place(Vector3{ catX, PathHeight(catX) + 0.03f, 0 }, PawsShown() ? 0.95f : 0.7f), shade, 1.0f, 0.28f / (1.0f + gPawArrive));

    // A faint line across the path for every beat, a brighter one for each bar:
    // they pass the spot of light exactly on the beat.
    if (PathFollowsSong() && !paws && gSong.beats.size() >= 8) {
        const Vector3 cream = { 1.0f, 0.97f, 0.88f };
        const float far = gViewCentre + gViewHalf + 2.0f, hit = catX + kReach;
        const auto& beats = gSong.beats;
        auto first = std::lower_bound(beats.begin(), beats.end(), (hit - 1.5f - kReach) / gScroll);
        for (auto it = first; it != beats.end(); ++it) {
            const float x = (float)*it * gScroll + kReach;
            if (x > far) break;
            const bool bar = std::binary_search(gSong.bars.begin(), gSong.bars.end(), *it);
            const float w = bar ? 0.07f : 0.035f;
            const float fadeIn = std::clamp((far - x) / 4.0f, 0.0f, 1.0f), past = std::clamp(1.0f - (hit - x) / 1.2f, 0.0f, 1.0f);
            const float near = std::max(0.0f, 1.0f - fabsf(x - hit) * 2.0f);
            const float alpha = (bar ? 0.32f : 0.16f) * fadeIn * past + 0.35f * near;
            if (alpha < 0.02f) continue;
            const float y0 = PathHeight(x - w) + 0.03f, y1 = PathHeight(x + w) + 0.03f;
            const Vector3 a = { x - w, y0, -0.9f }, b = { x - w, y0, 0.9f }, c = { x + w, y1, 0.9f }, d = { x + w, y1, -0.9f };
            EmitTri(a, b, c, cream, 1.0f, alpha);
            EmitTri(a, c, d, cream, 1.0f, alpha);
        }
    }
    if (gSwoosh.count > 1 && gSwoosh.alpha > 0.02f) {
        const Vector3 white = { 1.0f, 1.0f, 1.0f };
        for (int k = 0; k + 1 < gSwoosh.count; k++) {
            const float a = gSwoosh.alpha * (0.2f + 0.8f * k / (gSwoosh.count - 1));   // brightest at the paw
            EmitTri(gSwoosh.inner[k], gSwoosh.outer[k], gSwoosh.outer[k + 1], white, 1.0f, a);
            EmitTri(gSwoosh.inner[k], gSwoosh.outer[k + 1], gSwoosh.inner[k + 1], white, 1.0f, a);
        }
    }
    gSwoosh.count = 0;
    // Approach rings: the next things to answer each have a ring that closes
    // on the spot of light, reaching it exactly when the thing should be hit.
    if (PathFollowsSong() && gChart && gState != ST_RESULTS) {
        const double lead = std::clamp(gSong.bpm > 0.0 ? 60.0 / gSong.bpm : 0.5, 0.4, 0.75);
        const int total = (int)gChart->time.size();
        int shown = 0;
        double lastTime = -1.0;
        for (int i = gHead; i < total && shown < 2; i++) {
            if (gNoteState[i]) continue;
            const double dt = gChart->time[i] - gSongNow;
            if (dt > lead) break;
            if (dt < -0.05 || gChart->time[i] == lastTime || (paws && !PawInPlay(i))) continue;
            const float px = catX + (paws ? PawSide(i) * kPawReach : kReach), pz = paws ? 0.3f : 0.0f;
            lastTime = gChart->time[i];
            const float k = (float)std::clamp(dt / lead, 0.0, 1.0);
            const Vector3 col = Mix(kActionColor[gNoteAction[i]], Vector3{ 1, 1, 1 }, paws ? 0.1f : 0.35f);
            DrawShape(sRing, Place(Vector3{ px, PathHeight(px) + 0.05f, pz }, 0.5f + (paws ? 1.3f : 1.9f) * k), col, 1.0f, paws ? 0.35f + 0.5f * (1.0f - k) : 0.2f + 0.55f * (1.0f - k));
            shown++;
        }
    }
    // A soft spot of light on the path marks where things should be answered.
    if (paws) {   // one for each paw, in its colour, brighter while its key is down
        for (int side = -1; side <= 1; side += 2) {
            const int action = side < 0 ? ACT_BAT : ACT_SWAT;
            const Vector3 spot = { catX + side * kPawReach, PathHeight(catX) + 0.035f, 0.3f }, col = Mix(kActionColor[action], Vector3{ 1.0f, 0.97f, 0.88f }, 0.45f);
            DrawShape(sShadow, Place(spot, 0.52f), col, 1.0f, 0.3f + 0.2f * gScene.beat + 0.3f * gScene.glow[action]);
            DrawShape(sShadow, Place(Vector3{ spot.x, spot.y + 0.005f, spot.z }, 0.27f), col, 1.0f, 0.35f + 0.25f * gScene.beat);
        }
        if (gChart && gState != ST_RESULTS)
            for (int i = gHead; i < (int)gChart->time.size() && !PawBeyond(i, 1.0f); i++) {
                if (gNoteState[i] || !PawInPlay(i)) continue;
                const float x = PawPosition(i, gSongNow).x;
                DrawShape(sShadow, Place(Vector3{ x, PathHeight(x) + 0.03f, 0.3f }, 0.34f), shade, 1.0f, 0.24f);
            }
    } else if (PathFollowsSong()) {
        const float px = catX + kReach;
        const Vector3 cream = { 1.0f, 0.97f, 0.88f };
        DrawShape(sShadow, Place(Vector3{ px, PathHeight(px) + 0.035f, 0 }, 0.5f), cream, 1.0f, 0.22f + 0.25f * gScene.beat);
        DrawShape(sShadow, Place(Vector3{ px, PathHeight(px) + 0.04f, 0 }, 0.26f), cream, 1.0f, 0.3f + 0.3f * gScene.beat);
    }
    if (gChart && PathFollowsSong() && !paws) {
        const int total = (int)gChart->time.size();
        for (int i = gTail; i < total; i++) {
            const Vector3 at = NotePosition(i);
            if (at.x > gViewCentre + gViewHalf + 4.0f) break;
            if (gNoteState[i] && gNoteAction[i] != ACT_HOP) continue;
            DrawShape(sShadow, Place(Vector3{ at.x, PathHeight(at.x) + 0.03f, 0 }, gNoteAction[i] == ACT_HOP ? 0.5f : 0.3f), shade, 1.0f, 0.22f);
        }
    }
    for (int i = 0; i < gHaloCount; i++) {
        const Halo& h = gHalos[i];
        DrawShape(sHalo, Place(h.pos, h.radius), h.col, 1.0f, h.alpha);
        DrawShape(sHalo, Place(h.pos, h.radius * 0.45f), h.col, 1.0f, h.alpha * 1.3f);
    }

    // Fireflies come out after dark and blink faster when the music sparkles.
    const float dark = (gPalette.lamps - 0.3f) / 0.7f;
    if (dark > 0.0f) {
        const float time = gScene.time, spacing = 3.1f;
        const int s0 = (int)floorf((gViewCentre - gViewHalf * 1.6f) / spacing), s1 = (int)floorf((gViewCentre + gViewHalf * 1.6f) / spacing);
        for (int s = s0; s <= s1; s++) {
            for (int k = 0; k < 2; k++) {
                const float phase = Hash01(s, 80 + k) * 6.283f;
                const float x = s * spacing + Hash01(s, 82 + k) * 3.0f + 0.4f * sinf(time * 0.7f + phase);
                const float z = k == 0 ? -1.4f - Hash01(s, 84) * 5.0f : 1.4f + Hash01(s, 85) * 1.6f;
                const float y = GroundHeight(x, z) + 0.5f + Hash01(s, 86 + k) * 0.9f + 0.3f * sinf(time * 1.1f + phase * 2.0f);
                const float blink = std::max(0.0f, sinf(time * (1.6f + 1.2f * gScene.high) + phase));
                const Vector3 glow = { 1.0f, 0.96f, 0.55f };
                DrawShape(sHalo, Place(Vector3{ x, y, z }, 0.035f), glow, 1.0f, dark * blink);
                DrawShape(sHalo, Place(Vector3{ x, y, z }, 0.10f), glow, 1.0f, dark * blink * 0.2f);
            }
        }
    }

    for (const Ring& ring : gRings) {
        if (ring.age < 0.0f || ring.age >= ring.life) continue;
        const float k = ring.age / ring.life, grow = 1.0f - (1.0f - k) * (1.0f - k);   // fast at first, then easing out
        DrawShape(ring.upright ? sRingUp : sRing, Place(ring.pos, ring.size * (0.2f + 0.8f * grow)), ring.col, 1.0f, (ring.upright ? 0.75f : 0.5f) * (1.0f - k) * (1.0f - k));
    }

    for (const Spark& s : gSparks) {
        if (s.life <= 0.0f) continue;
        const float k = s.life / s.span;   // 1 when born, 0 when gone
        if (s.kind == SPARK_PUFF) {        // a soft cloud that swells as it fades
            DrawShape(sHalo, Place(s.pos, s.size * (1.0f + 2.2f * (1.0f - k))), s.col, 1.0f, 0.45f * k);
            continue;
        }
        if (s.kind == SPARK_SHARD) {
            DrawShape(sSpark, Place(s.pos, s.size + s.life * 0.3f, s.life * 9.0f), s.col, 1.0f, std::min(1.0f, s.life * 4.0f));
        } else if (s.kind == SPARK_STAR) {
            const float pop = sinf(std::min(1.0f, (1.0f - k) * 6.0f) * kPi * 0.5f);   // springs open, then shrinks
            DrawShape(sStar, Place(s.pos, s.size * pop * (0.45f + 0.55f * k), (1.0f - k) * 4.0f), s.col, 1.0f, std::min(1.0f, k * 3.0f));
        } else {
            const float pop = sinf(std::min(1.0f, (1.0f - k) * 5.0f) * kPi * 0.5f);
            DrawShape(sHeart, Place(s.pos, s.size * pop, 0.25f * sinf(s.life * 7.0f)), s.col, 1.0f, std::min(1.0f, k * 2.5f));
        }
    }
}


// Keeps a colour's brightness but pulls its hue towards `hue`.
static Vector3 TintTowards(Vector3 col, Vector3 hue, float amount)
{
    const float lum = 0.3f * col.x + 0.59f * col.y + 0.11f * col.z, hueLum = 0.3f * hue.x + 0.59f * hue.y + 0.11f * hue.z;
    return Mix(col, Vector3Scale(hue, lum / std::max(0.05f, hueLum)), amount);
}

// Weather and wildlife of the place, drawn flat. `front` is the layer that passes in front of the world.
static void PlaceParticles(float horizonY, bool front)
{
    const BiomeMix m = BiomeAt(gViewCentre);
    const float time = gScene.time;
    if (!front) {
        // Seagulls drift over the sea.
        const float gulls = BiomeWeight(m, BIOME_SEASIDE) * 4.0f;
        for (int i = 0; i < (int)gulls + 1; i++) {
            const float a = std::clamp(gulls - i, 0.0f, 1.0f);
            if (a <= 0.0f) break;
            const float x = Wrap(Hash01(i, 201) * gVW + time * (7.0f + i * 3.0f), gVW + 40.0f) - 20.0f;
            const float y = horizonY * (0.18f + 0.4f * Hash01(i, 202)) + 3.0f * sinf(time * 0.8f + i);
            const float flap = 2.0f + 1.5f * sinf(time * 5.0f + i * 2.0f);
            const Color c = Color{ 255, 255, 255, (unsigned char)(220 * a) };
            DrawLineEx(Vector2{ x - 5, y - flap }, Vector2{ x, y }, 1.0f, c);
            DrawLineEx(Vector2{ x, y }, Vector2{ x + 5, y - flap }, 1.0f, c);
        }
        return;
    }
    const float snow = BiomeWeight(m, BIOME_SNOW) * 60.0f;
    for (int i = 0; i < (int)snow + 1; i++) {
        const float a = std::clamp(snow - i, 0.0f, 1.0f);
        if (a <= 0.0f) break;
        const float x = Wrap(Hash01(i, 211) * gVW + sinf(time * 0.8f + i) * 10.0f - time * 6.0f, (float)gVW);
        const float y = Wrap(Hash01(i, 212) * gVH + time * (22.0f + Hash01(i, 213) * 18.0f), (float)gVH);
        const int size = i % 5 == 0 ? 2 : 1;
        DrawRectangle((int)x, (int)y, size, size, Color{ 255, 255, 255, (unsigned char)(225 * a) });
    }
    const float petals = BiomeWeight(m, BIOME_BLOSSOM) * 22.0f;
    for (int i = 0; i < (int)petals + 1; i++) {
        const float a = std::clamp(petals - i, 0.0f, 1.0f);
        if (a <= 0.0f) break;
        const float x = Wrap(Hash01(i, 221) * gVW - time * (12.0f + Hash01(i, 222) * 10.0f) + sinf(time * 1.2f + i) * 8.0f, (float)gVW);
        const float y = Wrap(Hash01(i, 223) * gVH + time * (14.0f + Hash01(i, 224) * 12.0f), gVH * 0.86f);
        Poly2(x, y, 2.4f, 1.3f, 4, time * 2.6f + i, Color{ 255, (unsigned char)(190 + (i % 3) * 22), (unsigned char)(210 + (i % 2) * 26), (unsigned char)(215 * a) });
    }
    static const Color kLeaves[3] = { { 244, 150, 70, 255 }, { 226, 96, 76, 255 }, { 250, 204, 96, 255 } };
    const float leaves = BiomeWeight(m, BIOME_AUTUMN) * 18.0f;
    for (int i = 0; i < (int)leaves + 1; i++) {
        const float a = std::clamp(leaves - i, 0.0f, 1.0f);
        if (a <= 0.0f) break;
        const float x = Wrap(Hash01(i, 231) * gVW - time * (9.0f + Hash01(i, 232) * 9.0f) + sinf(time * 1.6f + i) * 14.0f, (float)gVW);
        const float y = Wrap(Hash01(i, 233) * gVH + time * (12.0f + Hash01(i, 234) * 10.0f), gVH * 0.86f);
        Poly2(x, y, 3.0f, 1.8f, 4, time * 2.0f + i * 1.3f, Fade(kLeaves[i % 3], 0.9f * a));
    }
}

// What a hit looks like from the screen: streaks flying out from where it
// landed, and the edges of the frame glowing in its colour.
static void DrawHitOverlay()
{
    for (const Impact& hit : gImpacts) {
        if (hit.age >= 0.18f) continue;
        const Vector2 p = GetWorldToScreenEx(hit.pos, gCamera, gVW, gVH);
        const float k = hit.age / 0.18f, reach = hit.judge == J_PERFECT ? 1.0f : 0.65f;
        const int rays = hit.judge == J_PERFECT ? 12 : 8;
        const Color c = ToColor(Mix(kActionColor[hit.action], Vector3{ 1, 1, 1 }, 0.55f), 1.0f - k);
        for (int i = 0; i < rays; i++) {
            const float a = i * 2 * kPi / rays + hit.action * 0.4f;
            const float r0 = (10.0f + 30.0f * k) * reach, r1 = r0 + (14.0f * (1.0f - k) + 3.0f) * reach;
            const Vector2 dir = { cosf(a), sinf(a) }, across = { -sinf(a) * 1.2f, cosf(a) * 1.2f };
            DrawTriangle(Vector2{ p.x + dir.x * r0 + across.x, p.y + dir.y * r0 + across.y },
                         Vector2{ p.x + dir.x * r0 - across.x, p.y + dir.y * r0 - across.y },
                         Vector2{ p.x + dir.x * r1, p.y + dir.y * r1 }, c);
        }
    }
    if (gEdgePower > 0.02f) {
        const Color c = ToColor(gEdgeColour, 0.32f * gEdgePower * (0.35f + 0.65f * MotionScale())), none = ToColor(gEdgeColour, 0.0f);
        const int w = gVW / 9, h = gVH / 7;
        DrawRectangleGradientH(0, 0, w, gVH, c, none);
        DrawRectangleGradientH(gVW - w, 0, w, gVH, none, c);
        DrawRectangleGradientV(0, 0, gVW, h, c, none);
        DrawRectangleGradientV(0, gVH - h, gVW, h, none, c);
    }
}

static void RenderWorld(double t)
{
    gSongNow = t;
    const Scene& s = gScene;
    gPalette = PaletteAt(s.day);
    gHaloCount = 0;

    // The camera rests a quarter of the way ahead of the cat. On top of that
    // come the hit springs, a breath on every kick drum, and a slow drift that
    // grows with the streak.
    const float aspect = (float)gVW / (float)gVH, tanHalf = 0.3057f;   // tan(34 deg / 2)
    const bool paws = gPaws && PathFollowsSong();   // the cat in the middle, and room for toys on both sides
    const float wide = paws ? std::clamp(5.3f / (tanHalf * aspect), 9.7f, 26.0f) : std::clamp(4.3f / (tanHalf * aspect), 9.8f, 24.0f);
    // On the song screen the camera comes closer and puts the cat, sitting, on the right.
    const float far = gCloseup ? 4.2f : wide + (5.2f - wide) * gPreview, dist = far + (6.0f - far) * gSongsView;
    const float reach = dist / 9.8f;
    gViewHalf = dist * tanHalf * aspect;
    gViewCentre = s.worldX + (paws ? 0.0f : gCloseup ? 0.2f : gViewHalf * (0.47f - 1.15f * gSongsView));
    const float motion = MotionScale();
    const float driftX = 0.3f * gJoy * motion * sinf(s.time * 0.7f), driftY = 0.1f * gJoy * motion * sinf(s.time * 1.1f);
    const float camX = gViewCentre + (gRig.x + driftX) * reach, baseY = s.camY + (gCloseup ? 0.8f : paws ? 0.46f * dist * tanHalf : 1.3f - 0.5f * gPreview - 0.4f * gSongsView);
    gCamera.position = Vector3{ camX, baseY + 1.3f * reach + (gRig.y + driftY) * reach, dist };
    gCamera.target = Vector3{ gViewCentre + gRig.x * 0.5f * reach, baseY + gRig.y * 0.5f * reach, 0.0f };
    gCamera.up = Vector3{ sinf(gRig.roll), cosf(gRig.roll), 0 };
    gCamera.fovy = 34.0f - gRig.zoom - 0.45f * motion * s.beat * (0.3f + 0.7f * gJoy);
    gCamera.projection = CAMERA_PERSPECTIVE;

    // The time of day shades the ground; the place decides its colour and tints the sky.
    // Only part of the palette's colour cast is kept, so pale ground (snow, sand) darkens at night without turning violet.
    auto shadeOf = [](Vector3 now, Vector3 day) {
        const Vector3 ratio = Vector3Divide(now, day);
        const float lum = 0.3f * ratio.x + 0.59f * ratio.y + 0.11f * ratio.z;
        return Mix(Vector3{ lum, lum, lum }, ratio, 0.45f);
    };
    gShadeGrass = shadeOf(gPalette.grass, Rgb(140, 196, 110));
    gShadePath = shadeOf(gPalette.path, Rgb(232, 206, 160));
    {
        const BiomeMix m = BiomeAt(gViewCentre);
        const BiomeLook a = LookOf(m.a), b = LookOf(m.b);
        const Vector3 hue = Mix(a.sky, b.sky, m.t);
        const float amount = a.skyMix + (b.skyMix - a.skyMix) * m.t;
        gPalette.skyTop = TintTowards(gPalette.skyTop, hue, amount * 0.6f);
        gPalette.skyBottom = TintTowards(gPalette.skyBottom, hue, amount);
        GroundColours(gViewCentre, gPalette.grass, gPalette.path);   // the far hills take the local colour
    }

    gLight.camera = gCamera.position;
    gLight.lightDir = Vector3Normalize(Vector3{ 0.4f, 0.8f, 0.5f });   // from ahead of the cat, where the sun is drawn, so its face is lit
    gLight.sun = gPalette.sun;
    gLight.ambient = Vector3Scale(gPalette.ambient, 1.0f + 0.12f * gJoy);
    gLight.saturation = 1.0f + 0.35f * gJoy;
    {   // The sky gets richer along with everything else.
        Vector3* sky[2] = { &gPalette.skyTop, &gPalette.skyBottom };
        for (Vector3* c : sky) {
            const float lum = 0.3f * c->x + 0.59f * c->y + 0.11f * c->z;
            *c = Vector3{ lum + (c->x - lum) * gLight.saturation, lum + (c->y - lum) * gLight.saturation, lum + (c->z - lum) * gLight.saturation };
        }
    }
    gLight.fog = Mix(gPalette.skyBottom, gPalette.skyTop, 0.12f);
    gLight.fogStart = dist + 6.0f;
    gLight.fogEnd = dist + 30.0f;

    // Where the far edge of the ground meets the sky on the canvas.
    Camera3D level = gCamera;
    level.up = Vector3{ 0, 1, 0 };
    const float horizonY = GetWorldToScreenEx(Vector3{ gCamera.target.x, s.camY + 2.3f, -24.0f }, level, gVW, gVH).y;
    ClearBackground(BLACK);
    DrawSky(horizonY);
    PlaceParticles(horizonY, false);

    // High contrast: the sky and the scenery fade to soft greys, the path and the cat stay as they are.
    const bool contrast = gCfg.contrast && PathFollowsSong();
    if (contrast) DrawRectangle(0, 0, gVW, gVH, Color{ 70, 70, 82, 170 });
    const Lighting keep = gLight;
    if (contrast) {
        gLight.saturation = 0.15f;
        gLight.ambient = Vector3Scale(gLight.ambient, 0.55f);
        gLight.sun = Vector3Scale(gLight.sun, 0.55f);
        gLight.fog = Vector3{ 0.3f, 0.3f, 0.34f };
        gLight.fogStart = 6.0f;
        gLight.fogEnd = 26.0f;
    }
    BeginMode3D(gCamera);
    rlBegin(RL_TRIANGLES);
    DrawTerrain();
    DrawScenery();
    gLight = keep;
    if (contrast) { gLight.saturation = 1.25f; gLight.ambient = Vector3Scale(gLight.ambient, 1.15f); }
    DrawNotes(t);
    DrawCat(s.worldX, gState != ST_PAUSED && gState != ST_COUNTDOWN, gSongsView);
    gLight = keep;
    rlEnd();
    rlDrawRenderBatchActive();
    rlDisableDepthMask();
    rlBegin(RL_TRIANGLES);
    DrawSparksAndShadows();
    rlEnd();
    rlDrawRenderBatchActive();
    rlEnableDepthMask();
    EndMode3D();

    PlaceParticles(horizonY, true);
    JoyParticles(horizonY, true);
    DrawHitOverlay();
    if (gJoyKick > 0.02f) DrawRectangle(0, 0, gVW, gVH, Color{ 255, 244, 210, (unsigned char)(26.0f * gJoyKick) });   // a soft warm glow, not a flash
}

// ---------------------------------------------------------------------------
// The cat's room
// ---------------------------------------------------------------------------
// A little diorama: a wooden floor, three walls and a window that shows the
// sky outside, with the furniture the player has chosen. It is rebuilt only
// when a choice changes.

static Shape sHome, sHomeGlow, sHomeSky, gTris;
static int gHomeShown[HOME_SLOTS] = { -1, -1, -1, -1, -1, -1, -1 };

static void BuildHome(const int* want)
{
    sHome.clear(); sHomeGlow.clear(); sHomeSky.clear();
    memcpy(gHomeShown, want, sizeof(gHomeShown));
    static const Vector3 kWalls[4] = { { 0.98f, 0.925f, 0.84f }, { 0.78f, 0.91f, 0.83f }, { 0.97f, 0.83f, 0.855f }, { 0.41f, 0.44f, 0.63f } };
    const Vector3 wall = kWalls[want[HOME_WALL]], trim = Rgb(255, 250, 240), woodA = Rgb(222, 178, 128), woodB = Rgb(210, 164, 114), wood = Rgb(170, 120, 84);
    const Vector3 coral = Rgb(240, 128, 144), cream = Rgb(252, 240, 222), leaf = Rgb(104, 176, 110), leafDark = Rgb(78, 148, 96), pot = Rgb(206, 124, 92);
    const Vector3 warm = Rgb(255, 232, 170);
    const float W = 2.5f, zBack = -2.2f, zFront = 1.6f, H = 3.4f;

    for (int i = 0; i < 8; i++) AddBox(sHome, { 0, -0.1f, zBack + 0.2375f + i * 0.475f }, { W, 0.1f, 0.2375f }, (i & 1) ? woodA : woodB);   // floorboards
    AddBox(sHome, { 0, H / 2 - 0.1f, zBack - 0.1f }, { W + 0.2f, H / 2 + 0.1f, 0.1f }, wall);
    for (int side = -1; side <= 1; side += 2)
        AddBox(sHome, { side * (W + 0.1f), H / 2 - 0.1f, (zBack + zFront) / 2 }, { 0.1f, H / 2 + 0.1f, (zFront - zBack) / 2 }, Vector3Scale(wall, 0.93f));
    AddBox(sHome, { 0, 0.11f, zBack + 0.03f }, { W, 0.11f, 0.03f }, trim);   // skirting board

    // The window, with the real sky behind the glass.
    const float wx = 1.05f, wy = 2.05f;
    AddBox(sHome, { wx, wy, zBack + 0.03f }, { 0.74f, 0.64f, 0.03f }, trim);
    AddBox(sHomeSky, { wx, wy, zBack + 0.07f }, { 0.64f, 0.54f, 0.01f }, { 1, 1, 1 });
    AddBox(sHome, { wx, wy, zBack + 0.095f }, { 0.03f, 0.54f, 0.01f }, trim);
    AddBox(sHome, { wx, wy, zBack + 0.095f }, { 0.64f, 0.03f, 0.01f }, trim);
    AddBox(sHome, { wx, wy - 0.68f, zBack + 0.12f }, { 0.82f, 0.04f, 0.12f }, trim);

    const Vector3 rugAt = { -0.15f, 0.0f, 0.15f };
    switch (want[HOME_RUG]) {
        case 1:
            AddCylinder(sHome, rugAt, 1.25f, 0.03f, 14, Rgb(248, 196, 150), Rgb(248, 196, 150));
            AddCylinder(sHome, rugAt, 0.9f, 0.05f, 14, cream, cream);
            AddCylinder(sHome, rugAt, 0.5f, 0.07f, 12, coral, coral);
            break;
        case 2:
            for (int i = 0; i < 7; i++) AddBox(sHome, { rugAt.x, 0.02f, rugAt.z - 0.78f + i * 0.26f }, { 1.4f, 0.02f, 0.13f }, (i & 1) ? cream : Rgb(120, 190, 200));
            break;
        case 3:
            AddCylinder(sHome, rugAt, 1.25f, 0.03f, 14, Rgb(70, 80, 130), Rgb(70, 80, 130));
            for (int i = 0; i < 5; i++) {
                const float a = 2 * kPi * i / 5 + 0.3f;
                AddBlob(sHome, { rugAt.x + cosf(a) * 0.8f, 0.05f, rugAt.z + sinf(a) * 0.8f }, { 0.14f, 0.02f, 0.14f }, warm);
            }
            AddBlob(sHome, { rugAt.x, 0.05f, rugAt.z }, { 0.3f, 0.02f, 0.3f }, warm);
            break;
    }

    const Vector3 bedAt = { -1.7f, 0.0f, -1.35f };
    switch (want[HOME_BED]) {
        case 0: {   // the box every cat prefers anyway
            const Vector3 card = Rgb(206, 166, 116);
            AddBox(sHome, { bedAt.x, 0.24f, bedAt.z }, { 0.58f, 0.24f, 0.45f }, card);
            AddBox(sHome, { bedAt.x, 0.485f, bedAt.z }, { 0.5f, 0.01f, 0.37f }, Rgb(120, 90, 66));
            AddBox(sHome, { bedAt.x - 0.72f, 0.5f, bedAt.z }, { 0.16f, 0.015f, 0.43f }, card);
            AddBox(sHome, { bedAt.x + 0.72f, 0.52f, bedAt.z }, { 0.16f, 0.015f, 0.43f }, card);
            break;
        }
        case 1:
            AddBlob(sHome, { bedAt.x, 0.15f, bedAt.z }, { 0.72f, 0.17f, 0.56f }, coral);
            AddBlob(sHome, { bedAt.x, 0.24f, bedAt.z }, { 0.45f, 0.1f, 0.35f }, Rgb(250, 170, 180));
            break;
        case 2:
            AddCylinder(sHome, bedAt, 0.72f, 0.32f, 10, Rgb(196, 148, 96), Rgb(150, 108, 70));
            AddBlob(sHome, { bedAt.x, 0.33f, bedAt.z }, { 0.58f, 0.1f, 0.58f }, cream);
            break;
        case 3: {
            AddBox(sHome, { bedAt.x, 0.14f, bedAt.z }, { 0.74f, 0.14f, 0.58f }, wood);
            AddBlob(sHome, { bedAt.x, 0.32f, bedAt.z }, { 0.66f, 0.1f, 0.5f }, Rgb(250, 190, 200));
            for (int i = 0; i < 4; i++) {
                const Vector3 foot = { bedAt.x + ((i & 1) ? 0.68f : -0.68f), 0.0f, bedAt.z + ((i & 2) ? 0.52f : -0.52f) };
                AddBeam(sHome, foot, { foot.x, 1.55f, foot.z }, 0.035f, wood);
            }
            AddCone(sHome, { bedAt.x, 1.5f, bedAt.z }, 1.05f, 0.5f, 4, Rgb(246, 170, 190), kPi / 4);
            AddBlob(sHome, { bedAt.x, 2.02f, bedAt.z }, { 0.07f, 0.07f, 0.07f }, warm);
            break;
        }
    }

    const Vector3 plantAt = { 1.95f, 0.0f, -1.6f };
    switch (want[HOME_PLANT]) {
        case 1:
            AddCylinder(sHome, plantAt, 0.2f, 0.26f, 8, pot, Rgb(110, 80, 60));
            AddBlob(sHome, { plantAt.x, 0.56f, plantAt.z }, { 0.15f, 0.32f, 0.15f }, leaf);
            AddBlob(sHome, { plantAt.x + 0.17f, 0.56f, plantAt.z }, { 0.08f, 0.14f, 0.08f }, leafDark);
            AddBlob(sHome, { plantAt.x, 0.9f, plantAt.z }, { 0.06f, 0.05f, 0.06f }, coral);
            break;
        case 2:
            AddCylinder(sHome, plantAt, 0.28f, 0.36f, 8, pot, Rgb(110, 80, 60));
            for (int i = 0; i < 9; i++) {
                const float a = 2 * kPi * i / 9, out = 0.5f + 0.12f * (i % 3);
                AddBeam(sHome, { plantAt.x, 0.36f, plantAt.z }, { plantAt.x + cosf(a) * out, 0.78f + 0.14f * (i % 2), plantAt.z + sinf(a) * out * 0.8f }, 0.045f, (i & 1) ? leaf : leafDark);
            }
            break;
        case 3:
            AddCylinder(sHome, plantAt, 0.34f, 0.46f, 8, cream, Rgb(110, 80, 60));
            for (int i = 0; i < 6; i++) {
                const float a = 2 * kPi * i / 6 + 0.4f, out = 0.42f + 0.1f * (i % 2), up = 1.0f + 0.22f * i;
                const Vector3 tip = { plantAt.x + cosf(a) * out, up, plantAt.z + sinf(a) * out * 0.7f };
                AddBeam(sHome, { plantAt.x, 0.46f, plantAt.z }, tip, 0.025f, leafDark);
                AddBlob(sHome, tip, { 0.3f, 0.05f, 0.24f }, (i & 1) ? leaf : leafDark);
            }
            break;
    }

    switch (want[HOME_LAMP]) {
        case 1: {
            const Vector3 at = { -0.75f, 0.0f, -1.85f };
            AddCylinder(sHome, at, 0.22f, 0.05f, 8, wood, wood);
            AddBeam(sHome, at, { at.x, 1.75f, at.z }, 0.03f, wood);
            AddCone(sHomeGlow, { at.x, 1.65f, at.z }, 0.38f, 0.45f, 8, warm);
            break;
        }
        case 2: {
            const Vector3 at = { -0.5f, 2.55f, -1.2f };
            AddBeam(sHome, { at.x, H, at.z }, { at.x, at.y + 0.4f, at.z }, 0.012f, wood);
            AddBlob(sHomeGlow, at, { 0.36f, 0.42f, 0.36f }, Rgb(255, 240, 200));
            AddCylinder(sHome, { at.x, at.y + 0.38f, at.z }, 0.14f, 0.05f, 8, coral, coral);
            AddCylinder(sHome, { at.x, at.y - 0.44f, at.z }, 0.14f, 0.05f, 8, coral, coral);
            break;
        }
        case 3: {
            static const Vector3 kBulbs[4] = { { 1.0f, 0.86f, 0.5f }, { 1.0f, 0.62f, 0.68f }, { 0.6f, 0.86f, 1.0f }, { 0.7f, 1.0f, 0.72f } };
            Vector3 last = { -W, 3.05f, zBack + 0.12f };
            for (int i = 1; i <= 12; i++) {
                const float u = i / 12.0f;
                const Vector3 at = { -W + 2 * W * u, 3.05f - 0.22f * sinf(kPi * fmodf(u * 3.0f, 1.0f)), zBack + 0.12f };
                AddBeam(sHome, last, at, 0.008f, Rgb(90, 70, 70));
                if (i < 12) AddBlob(sHomeGlow, { at.x, at.y - 0.06f, at.z }, { 0.06f, 0.075f, 0.06f }, kBulbs[i & 3]);
                last = at;
            }
            break;
        }
    }

    const Vector3 toyAt = { 1.8f, 0.0f, 0.55f };
    switch (want[HOME_TOY]) {
        case 1:
            AddCylinder(sHome, toyAt, 0.36f, 0.28f, 10, Rgb(196, 148, 96), Rgb(150, 108, 70));
            AddBlob(sHome, { toyAt.x - 0.12f, 0.36f, toyAt.z }, { 0.17f, 0.17f, 0.17f }, coral);
            AddBlob(sHome, { toyAt.x + 0.14f, 0.34f, toyAt.z + 0.06f }, { 0.15f, 0.15f, 0.15f }, Rgb(120, 190, 200));
            AddBlob(sHome, { toyAt.x - 0.62f, 0.13f, toyAt.z + 0.3f }, { 0.13f, 0.13f, 0.13f }, warm);
            break;
        case 2:
            AddBox(sHome, { toyAt.x, 0.04f, toyAt.z }, { 0.42f, 0.04f, 0.42f }, wood);
            AddCylinder(sHome, toyAt, 0.13f, 1.15f, 8, Rgb(226, 200, 160), Rgb(226, 200, 160));
            AddBox(sHome, { toyAt.x, 1.18f, toyAt.z }, { 0.3f, 0.04f, 0.3f }, coral);
            AddBeam(sHome, { toyAt.x + 0.28f, 1.16f, toyAt.z }, { toyAt.x + 0.34f, 0.8f, toyAt.z }, 0.01f, wood);
            AddBlob(sHome, { toyAt.x + 0.34f, 0.74f, toyAt.z }, { 0.08f, 0.08f, 0.08f }, warm);
            break;
        case 3:
            AddBox(sHome, { toyAt.x, 0.04f, toyAt.z }, { 0.6f, 0.04f, 0.48f }, wood);
            AddCylinder(sHome, { toyAt.x - 0.3f, 0, toyAt.z }, 0.11f, 1.0f, 8, Rgb(226, 200, 160), Rgb(226, 200, 160));
            AddCylinder(sHome, { toyAt.x + 0.3f, 0, toyAt.z }, 0.11f, 1.9f, 8, Rgb(226, 200, 160), Rgb(226, 200, 160));
            AddBox(sHome, { toyAt.x - 0.3f, 1.03f, toyAt.z }, { 0.36f, 0.04f, 0.36f }, Rgb(120, 190, 200));
            AddBox(sHome, { toyAt.x + 0.3f, 2.1f, toyAt.z }, { 0.36f, 0.24f, 0.34f }, coral);
            AddBlob(sHome, { toyAt.x + 0.3f, 2.08f, toyAt.z + 0.33f }, { 0.17f, 0.17f, 0.03f }, Rgb(96, 60, 76));
            AddBeam(sHome, { toyAt.x - 0.62f, 1.0f, toyAt.z }, { toyAt.x - 0.68f, 0.66f, toyAt.z }, 0.01f, wood);
            AddBlob(sHome, { toyAt.x - 0.68f, 0.6f, toyAt.z }, { 0.08f, 0.08f, 0.08f }, warm);
            break;
    }

    const Vector3 artAt = { -1.05f, 2.1f, zBack + 0.03f };
    switch (want[HOME_ART]) {
        case 1: {
            AddBox(sHome, artAt, { 0.5f, 0.38f, 0.03f }, wood);
            AddBox(sHome, { artAt.x, artAt.y, artAt.z + 0.035f }, { 0.43f, 0.31f, 0.01f }, Rgb(214, 238, 244));
            AddBlob(sHome, { artAt.x + 0.06f, artAt.y, artAt.z + 0.06f }, { 0.2f, 0.12f, 0.015f }, Rgb(96, 170, 214));
            const Vector3 a = { artAt.x - 0.1f, artAt.y, artAt.z + 0.07f }, b = { artAt.x - 0.3f, artAt.y + 0.13f, artAt.z + 0.07f }, c = { artAt.x - 0.3f, artAt.y - 0.13f, artAt.z + 0.07f };
            sHome.push_back({ a, c, b, Rgb(96, 170, 214) });
            sHome.push_back({ a, b, c, Rgb(96, 170, 214) });
            break;
        }
        case 2: {
            static const Vector3 kBooks[5] = { { 0.94f, 0.5f, 0.56f }, { 0.47f, 0.74f, 0.78f }, { 1.0f, 0.86f, 0.5f }, { 0.55f, 0.5f, 0.75f }, { 0.5f, 0.76f, 0.55f } };
            for (int row = 0; row < 2; row++) {
                const float y = artAt.y - 0.35f + row * 0.55f;
                AddBox(sHome, { artAt.x, y, artAt.z + 0.14f }, { 0.62f, 0.03f, 0.16f }, wood);
                for (int i = 0; i < 6 - row * 2; i++) {
                    const float h = 0.16f + 0.05f * ((i + row) % 3);
                    AddBox(sHome, { artAt.x - 0.5f + i * 0.15f, y + 0.03f + h, artAt.z + 0.14f }, { 0.06f, h, 0.11f }, kBooks[(i + row * 2) % 5]);
                }
            }
            AddCylinder(sHome, { artAt.x + 0.4f, artAt.y + 0.23f, artAt.z + 0.14f }, 0.08f, 0.1f, 6, pot, pot);
            AddBlob(sHome, { artAt.x + 0.4f, artAt.y + 0.42f, artAt.z + 0.14f }, { 0.12f, 0.12f, 0.1f }, leaf);
            break;
        }
        case 3:
            AddBox(sHome, artAt, { 0.3f, 0.34f, 0.1f }, wood);
            AddCone(sHome, { artAt.x, artAt.y + 0.34f, artAt.z + 0.02f }, 0.46f, 0.32f, 4, Rgb(206, 110, 110), kPi / 4);
            AddBlob(sHome, { artAt.x, artAt.y + 0.02f, artAt.z + 0.11f }, { 0.19f, 0.19f, 0.02f }, cream);
            AddBeam(sHome, { artAt.x, artAt.y + 0.02f, artAt.z + 0.14f }, { artAt.x + 0.08f, artAt.y + 0.1f, artAt.z + 0.14f }, 0.012f, Rgb(70, 50, 60));
            AddBeam(sHome, { artAt.x, artAt.y - 0.34f, artAt.z + 0.05f }, { artAt.x + 0.05f, artAt.y - 0.75f, artAt.z + 0.05f }, 0.012f, wood);
            AddBlob(sHome, { artAt.x + 0.05f, artAt.y - 0.8f, artAt.z + 0.05f }, { 0.07f, 0.07f, 0.03f }, warm);
            break;
    }
}

// ---- The cat at home ----
// The cat lives in its room: it wanders between the things in it, naps in its
// bed, plays with its toys, watches the window and sits by the lamp. It can be
// petted (click it, or P) and given a treat (G, 5 fish), which it walks over to
// its bowl to eat.
enum Doing { DO_SIT, DO_STROLL, DO_NAP, DO_PLAY, DO_WINDOW, DO_SNIFF, DO_LAMP, DO_EAT, DO_PET, DO_KINDS };
struct RoomCat {
    Vector3 pos = { -0.15f, 0.0f, 0.15f };
    float   yaw = -1.0f, step = 0.0f;
    int     doing = DO_SIT;
    Vector3 goal = { -0.15f, 0.0f, 0.15f };   // where the current thing is done
    Vector3 via = { 0, 0, 0 };
    bool    useVia = false, arrived = true;
    float   goalYaw = -1.0f, since = 0.0f, length = 5.0f;
    float   sit = 1.0f, sleep = 0.0f, look = 0.0f, eat = 0.0f, mood = 0.35f;
    float   lastPurr = -9.0f, nextSwat = 0.0f, lastZ = 0.0f;
    uint32_t seed = 12345u;
    int     treats = 0;
};
static RoomCat gRoom;
static float RoomMood() { return gRoom.mood; }
static const int kTreatPrice = 5;
static const Vector3 kBowlAt = { -1.15f, 0.0f, 1.05f };

static float RoomRand()
{
    gRoom.seed = gRoom.seed * 1664525u + 1013904223u;
    return (float)(gRoom.seed >> 8) * (1.0f / 16777216.0f);
}

// Where each thing is done, and which way the cat faces doing it.
static bool RoomSpot(int doing, Vector3& at, float& yaw)
{
    static const float kBedHeight[4] = { 0.2f, 0.26f, 0.3f, 0.4f };
    switch (doing) {
        case DO_NAP:    at = { -1.75f, kBedHeight[gProgress.home[HOME_BED]], -1.3f }; yaw = -0.7f; return true;
        case DO_WINDOW: at = { 0.85f, 0.0f, -1.55f }; yaw = 1.45f; return true;
        case DO_PLAY:
            if (gProgress.home[HOME_TOY] == 0) return false;
            at = gProgress.home[HOME_TOY] == 1 ? Vector3{ 0.75f, 0.0f, 0.75f } : gProgress.home[HOME_TOY] == 2 ? Vector3{ 1.05f, 0.0f, 0.95f } : Vector3{ 0.35f, 0.0f, 0.75f };
            yaw = gProgress.home[HOME_TOY] == 2 ? 0.35f : -0.15f;
            return true;
        case DO_SNIFF:  if (gProgress.home[HOME_PLANT] == 0) return false; at = { 1.05f, 0.0f, -1.2f }; yaw = 0.35f; return true;
        case DO_LAMP:   if (gProgress.home[HOME_LAMP] != 1) return false; at = { -0.55f, 0.0f, -1.3f }; yaw = -1.2f; return true;
        case DO_EAT:    at = { kBowlAt.x + 0.62f, 0.0f, kBowlAt.z - 0.05f }; yaw = kPi; return true;
        case DO_SIT:    at = { -0.15f + (RoomRand() - 0.5f) * 0.8f, 0.0f, 0.2f + (RoomRand() - 0.5f) * 0.5f }; yaw = -1.1f - RoomRand() * 0.6f; return true;
        case DO_STROLL: at = { -1.6f + RoomRand() * 3.0f, 0.0f, -0.6f + RoomRand() * 1.4f }; yaw = (RoomRand() - 0.5f) * 3.0f; return true;
        default: return false;
    }
}

static const char* RoomCaption()
{
    static const char* kBeds[4] = { "in its box", "on its cushion", "in its basket", "in its four-poster" };
    switch (gRoom.doing) {
        case DO_NAP:    return gRoom.arrived ? TextFormat(L("napping %s"), L(kBeds[gProgress.home[HOME_BED]])) : L("off for a nap");
        case DO_PLAY:   return L("playing");
        case DO_WINDOW: return L("watching the window");
        case DO_SNIFF:  return L("sniffing the plant");
        case DO_LAMP:   return L("warming up under the lamp");
        case DO_EAT:    return gRoom.arrived ? L("eating a treat") : L("heading for the bowl");
        case DO_PET:    return L("purring");
        case DO_STROLL: return L("pottering about");
        default:        return L("sitting comfortably");
    }
}

static void RoomDo(int doing, float length)
{
    Vector3 at;
    float yaw;
    if (!RoomSpot(doing, at, yaw)) { doing = DO_SIT; RoomSpot(doing, at, yaw); }
    gRoom.doing = doing;
    gRoom.goal = at;
    gRoom.goalYaw = yaw;
    gRoom.length = length;
    gRoom.since = 0.0f;
    gRoom.arrived = false;
    // Things in the middle of the room are walked around rather than through.
    const Vector3 a = gRoom.pos, b = at;
    gRoom.useVia = false;
    static const Vector3 kObstacles[3] = { { -1.75f, 0, -1.3f }, { 1.8f, 0, 0.55f }, { 1.95f, 0, -1.6f } };
    for (const Vector3& o : kObstacles) {
        const Vector3 ab = Vector3Subtract(b, a);
        const float len2 = std::max(1e-4f, Vector3DotProduct(ab, ab));
        const float k = std::clamp(Vector3DotProduct(Vector3Subtract(o, a), ab) / len2, 0.0f, 1.0f);
        const Vector3 near = Vector3Add(a, Vector3Scale(ab, k));
        if (Vector3Distance(near, o) < 0.75f && Vector3Distance(b, o) > 0.9f && Vector3Distance(a, o) > 0.9f) { gRoom.useVia = true; gRoom.via = { 0.0f, 0.0f, 0.55f }; }
    }
}

static void PetCat()
{
    if (gRoom.doing == DO_NAP && gRoom.arrived) { gRoom.mood = std::min(1.0f, gRoom.mood + 0.05f); }   // a sleeping cat gets a gentle stroke and sleeps on
    else { gRoom.doing = DO_PET; gRoom.arrived = true; gRoom.since = 0.0f; gRoom.length = 3.0f; gRoom.goalYaw = -1.3f; }
    gRoom.mood = std::min(1.0f, gRoom.mood + 0.15f);
    if (gScene.time - gRoom.lastPurr > 1.5f) { PlaySfx(SFX_PURR, 0.0f, 0.55f); gRoom.lastPurr = gScene.time; }
    const Vector3 head = { gRoom.pos.x, gRoom.pos.y + 1.1f, gRoom.pos.z + 0.2f };
    Celebrate(head, 0, 3);
}

static bool GiveTreat()
{
    if (gProgress.fish < kTreatPrice) { PlaySfx(SFX_MISS, 0.0f, 0.6f); return false; }
    gProgress.fish -= kTreatPrice;
    gRoom.treats++;
    PlaySfx(SFX_BAT, 5.0f, 0.7f);
    RoomDo(DO_EAT, 5.0f);
    return true;
}

static void UpdateRoomCat(float dt)
{
    RoomCat& r = gRoom;
    r.since += dt;
    // Moving: to the waypoint first if there is one, then to the spot.
    if (!r.arrived) {
        const Vector3 target = r.useVia ? r.via : r.goal;
        Vector3 d = Vector3Subtract(Vector3{ target.x, 0, target.z }, Vector3{ r.pos.x, 0, r.pos.z });
        const float dist = Vector3Length(d);
        const float want = atan2f(-d.z, d.x);
        float turn = want - r.yaw;
        while (turn > kPi) turn -= 2 * kPi;
        while (turn < -kPi) turn += 2 * kPi;
        r.yaw += turn * std::min(1.0f, dt * 7.0f);
        r.sit = std::max(0.0f, r.sit - dt * 4.0f);
        r.sleep = std::max(0.0f, r.sleep - dt * 3.0f);
        r.look = std::max(0.0f, r.look - dt * 3.0f);
        r.eat = std::max(0.0f, r.eat - dt * 3.0f);
        if (r.sit < 0.3f && r.sleep < 0.1f) {
            const float speed = 1.0f * std::min(1.0f, dist * 3.0f + 0.3f) * (fabsf(turn) > 1.2f ? 0.3f : 1.0f);
            const float move = std::min(dist, speed * dt);
            if (dist > 1e-4f) r.pos = Vector3Add(r.pos, Vector3Scale(d, move / dist));
            r.step += move * 3.0f;
        }
        r.pos.y += (target.y - r.pos.y) * std::min(1.0f, dt * 2.5f) * (dist < 0.5f ? 1.0f : 0.0f);
        if (dist < 0.04f) {
            if (r.useVia) r.useVia = false;
            else { r.arrived = true; r.since = 0.0f; }
        }
        return;
    }
    // There: settle into it.
    float turn = r.goalYaw - r.yaw;
    while (turn > kPi) turn -= 2 * kPi;
    while (turn < -kPi) turn += 2 * kPi;
    r.yaw += turn * std::min(1.0f, dt * 4.0f);
    r.pos.y += (r.goal.y - r.pos.y) * std::min(1.0f, dt * 5.0f);
    auto ease = [&](float& v, float to, float speed) { v += (to - v) * std::min(1.0f, dt * speed); };
    const int d = r.doing;
    ease(r.sit, d == DO_SIT || d == DO_WINDOW || d == DO_LAMP || d == DO_PET || d == DO_SNIFF ? 1.0f : 0.0f, 3.0f);
    ease(r.sleep, d == DO_NAP ? 1.0f : 0.0f, 1.2f);
    ease(r.look, d == DO_WINDOW ? 1.0f : d == DO_SNIFF ? 0.35f : 0.0f, 2.0f);
    ease(r.eat, d == DO_EAT ? 1.0f : 0.0f, 4.0f);
    if (d == DO_PLAY && r.since >= r.nextSwat) {   // bat at the toy now and then
        CatDo(RoomRand() < 0.5f ? ACT_BAT : ACT_SWAT);
        PlaySfx(SFX_BAT, 2.0f + RoomRand() * 5.0f, 0.25f);
        r.nextSwat = r.since + 0.7f + RoomRand() * 0.9f;
        r.mood = std::min(1.0f, r.mood + 0.03f);
    }
    if (d == DO_EAT && r.since > 0.4f && fmodf(r.since, 0.8f) < dt) PlaySfx(SFX_CLICK, -5.0f, 0.35f);   // munch
    if (d == DO_EAT) r.mood = std::min(1.0f, r.mood + dt * 0.08f);
    if (d == DO_PET && fmodf(r.since, 1.0f) < dt) Celebrate(Vector3{ r.pos.x, r.pos.y + 1.1f, r.pos.z + 0.2f }, 0, 1);
    r.mood = std::max(0.2f, r.mood - dt * 0.004f);
    if (r.since < r.length) return;

    // Something else to do, chosen by what the room has and a little by mood.
    if (d == DO_PET || d == DO_EAT) { RoomDo(DO_SIT, 3.0f + RoomRand() * 2.0f); return; }
    static const float kWeight[DO_KINDS] = { 1.0f, 1.2f, 1.0f, 1.4f, 1.1f, 0.6f, 0.6f, 0.0f, 0.0f };
    float total = 0.0f, w[DO_KINDS];
    for (int k = 0; k < DO_KINDS; k++) {
        Vector3 at;
        float yaw;
        w[k] = k != d && RoomSpot(k, at, yaw) ? kWeight[k] : 0.0f;
        if (k == DO_PLAY) w[k] *= 0.6f + r.mood;
        total += w[k];
    }
    float pick = RoomRand() * total;
    int next = DO_SIT;
    for (int k = 0; k < DO_KINDS; k++) { if (pick < w[k]) { next = k; break; } pick -= w[k]; }
    static const float kLength[DO_KINDS] = { 5.0f, 0.5f, 14.0f, 7.0f, 8.0f, 4.0f, 7.0f, 5.0f, 3.0f };
    RoomDo(next, kLength[next] * (0.8f + 0.5f * RoomRand()));
}

static void RenderHome()
{
    gPalette = PaletteAt(gScene.day);
    gHaloCount = 0;
    const bool lamp = gHomeShown[HOME_LAMP] > 0;
    const bool side = gVW >= 560;   // the panel sits on the right, so the room is framed on the left
    gCamera.position = Vector3{ side ? 2.75f : 0.0f, 3.0f, side ? 10.3f : 11.5f };
    gCamera.target = Vector3{ gCamera.position.x, 1.45f, -0.4f };
    gCamera.up = Vector3{ 0, 1, 0 };
    gCamera.fovy = 34.0f;
    gCamera.projection = CAMERA_PERSPECTIVE;
    gLight.camera = gCamera.position;
    gLight.lightDir = Vector3Normalize(Vector3{ 0.35f, 0.75f, 0.55f });
    gLight.sun = Vector3{ 1.0f, 0.93f, 0.82f };
    gLight.ambient = lamp ? Vector3{ 0.7f, 0.64f, 0.6f } : Vector3{ 0.62f, 0.58f, 0.6f };
    gLight.saturation = 1.05f;
    gLight.fog = Vector3{ 0, 0, 0 };
    gLight.fogStart = 1000.0f;
    gLight.fogEnd = 2000.0f;

    ClearBackground(BLACK);   // also clears the depth buffer
    DrawRectangleGradientV(0, 0, gVW, gVH, Color{ 96, 70, 86, 255 }, Color{ 60, 44, 60, 255 });
    BeginMode3D(gCamera);
    rlBegin(RL_TRIANGLES);
    const Matrix none = MatrixIdentity();
    DrawShape(sHome, none);
    DrawShape(sHomeGlow, none, Vector3{ 1, 1, 1 }, 1.0f);
    DrawShape(sHomeSky, none, Mix(gPalette.skyBottom, gPalette.skyTop, 0.5f), 1.0f);
    // The bowl by the front wall, with a fish in it while a treat is being eaten.
    AddCylinder(gTris, kBowlAt, 0.26f, 0.12f, 10, Rgb(120, 190, 200), Rgb(96, 160, 176));
    AddCylinder(gTris, { kBowlAt.x, 0.12f, kBowlAt.z }, 0.2f, 0.01f, 10, Rgb(70, 110, 130), Rgb(70, 110, 130));
    if (gRoom.doing == DO_EAT && gRoom.arrived && gRoom.since < gRoom.length - 0.6f)
        AddBlob(gTris, { kBowlAt.x, 0.16f, kBowlAt.z }, { 0.14f * (1.0f - 0.6f * gRoom.since / gRoom.length), 0.05f, 0.06f }, Rgb(96, 170, 214));
    DrawShape(gTris, none);
    gTris.clear();
    gIndoors = true;
    CatPose pose;
    pose.at = gRoom.pos;
    pose.yaw = gRoom.yaw;
    pose.step = gRoom.step;
    pose.walking = !gRoom.arrived && gRoom.sit < 0.3f && gRoom.sleep < 0.1f;
    pose.sit = gRoom.sit;
    pose.sleep = gRoom.sleep;
    pose.look = gRoom.look;
    pose.eat = gRoom.eat;
    pose.pleased = gRoom.doing == DO_PET;
    // The head turns towards whoever is looking, unless it is busy looking at something.
    float toCamera = -kPi / 2 - gRoom.yaw;
    while (toCamera > kPi) toCamera -= 2 * kPi;
    while (toCamera < -kPi) toCamera += 2 * kPi;
    pose.headYaw = gRoom.doing == DO_WINDOW || gRoom.doing == DO_EAT || gRoom.doing == DO_PLAY ? 0.0f : std::clamp(toCamera * 0.6f, -0.9f, 0.9f);
    if (gRoom.doing == DO_STROLL || !gRoom.arrived) pose.headYaw *= 0.4f;
    DrawCatPose(pose);
    gIndoors = false;
    rlEnd();
    EndMode3D();
}

// ---------------------------------------------------------------------------
// UI (drawn on the low-resolution canvas with raylib's built-in pixel font)
// ---------------------------------------------------------------------------
// Two looks: light text with a shadow for things that sit directly on the
// world (title, HUD), and cream paper cards with cocoa text for panels.

static const Color kInk       = { 255, 246, 230, 255 };
static const Color kSoft      = { 255, 246, 230, 170 };
static const Color kShade     = { 30, 22, 44, 150 };
static const Color kPaper     = { 255, 247, 233, 244 };
static const Color kPaperDeep = { 247, 232, 210, 255 };
static const Color kLine      = { 206, 172, 148, 255 };
static const Color kCocoa     = { 92, 64, 72, 255 };
static const Color kCocoaSoft = { 92, 64, 72, 150 };
static const Color kCoral     = { 240, 128, 144, 255 };
static const Color kCoralHot  = { 248, 152, 164, 255 };
static const Color kCoralLine = { 204, 96, 116, 255 };
static const Color kPeach     = { 252, 204, 150, 255 };
static const Color kPeachLine = { 226, 160, 104, 255 };
static const Color kCream     = { 255, 252, 246, 255 };

static const char* kRankLetter[5] = { "S", "A", "B", "C", "D" };
static const Color kRankColour[5] = { { 244, 178, 60, 255 }, { 92, 188, 140, 255 }, { 96, 168, 226, 255 }, { 160, 132, 220, 255 }, { 226, 122, 142, 255 } };
// align: 0 left, 1 centre, 2 right
#if __has_include("strings_es.h")
#include "strings_es.h"
#define ONIRIA_SPANISH 1
#else
static const char* const kSpanish[][2] = { { "", "" } };
static const char* const kSpanishName = nullptr;
#endif

// The text on screen in the chosen language. Strings are looked up by their
// English wording; anything without a translation stays in English. Text()
// and Button() translate what they are given, so plain strings need nothing;
// strings put together with TextFormat translate their pattern with L() first.
static const char* L(const char* en)
{
    if (gCfg.lang != 1 || !en || !*en) return en;
    static std::unordered_map<std::string, const char*> table;
    if (table.empty()) for (const auto& pair : kSpanish) table.emplace(pair[0], pair[1]);
    const auto it = table.find(en);
    return it == table.end() ? en : it->second;
}

static void Text(const char* text, int x, int y, int size, Color color, int align = 1, bool shadow = true)
{
    text = L(text);
    const int w = MeasureText(text, size);
    if (align == 1) x -= w / 2;
    else if (align == 2) x -= w;
    if (shadow) DrawText(text, x + size / 10, y + size / 10, size, Color{ 30, 22, 44, (unsigned char)(color.a * 0.6f) });
    DrawText(text, x, y, size, color);
}

static Vector2 Mouse()
{
    const Vector2 m = GetMousePosition();
    return Vector2{ m.x / gPixel, m.y / gPixel };
}

// A rectangle with its corner pixels cut, an outline and a soft drop shadow.
static void Card(int x, int y, int w, int h, Color fill, Color line, bool shadow = true)
{
    if (shadow) DrawRectangle(x + 2, y + 3, w, h - 1, Color{ 60, 36, 56, 60 });
    DrawRectangle(x + 1, y, w - 2, h, line);
    DrawRectangle(x, y + 1, w, h - 2, line);
    DrawRectangle(x + 1, y + 1, w - 2, h - 2, fill);
}

// style: 0 quiet, 1 primary, 2 selected. Buttons lift under the pointer and sink when pressed.
static bool Button(int x, int y, int w, int h, const char* label, int style = 0)
{
    label = L(label);
    const Rectangle r = { (float)x, (float)y, (float)w, (float)h };
    const bool hot = CheckCollisionPointRec(Mouse(), r), down = hot && IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    Color fill = hot ? Color{ 255, 240, 222, 255 } : kPaperDeep, line = kLine, text = kCocoa;
    if (style == 1) { fill = hot ? kCoralHot : kCoral; line = kCoralLine; text = kCream; }
    else if (style == 2) { fill = kPeach; line = kPeachLine; }
    const int lift = down ? 1 : hot ? -1 : 0;
    Card(x, y + lift, w, h, fill, line, !down);
    Text(label, x + w / 2, y + lift + (h - 10) / 2, 10, text, 1, false);
    const bool clicked = hot && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && gState == gFrameState;
    if (clicked) PlaySfx(SFX_CLICK);
    return clicked;
}

static void Panel(int w, int h, int& left, int& top, bool right = false)
{
    left = right && gVW >= w + 260 ? gVW - w - 14 : (gVW - w) / 2;
    top = (gVH - h) / 2;
    Card(left, top, w, h, kPaper, kLine);
}

// Shortens `text` with an ellipsis until it fits `maxWidth`.
static std::string Fit(const std::string& text, int size, int maxWidth)
{
    if (MeasureText(text.c_str(), size) <= maxWidth) return text;
    std::string s = text;
    while (s.size() > 1) {
        s.pop_back();
        while (!s.empty() && ((unsigned char)s.back() & 0xC0) == 0x80) s.pop_back();   // do not split UTF-8
        if (MeasureText((s + "...").c_str(), size) <= maxWidth) break;
    }
    return s + "...";
}

static void Paw2(float cx, float cy, float size, Color c)
{
    Poly2(cx, cy + size * 0.25f, size * 0.62f, size * 0.5f, 8, 0, c);
    Poly2(cx - size * 0.62f, cy - size * 0.4f, size * 0.26f, size * 0.3f, 6, 0, c);
    Poly2(cx, cy - size * 0.68f, size * 0.26f, size * 0.3f, 6, 0, c);
    Poly2(cx + size * 0.62f, cy - size * 0.4f, size * 0.26f, size * 0.3f, 6, 0, c);
}

// The currency: a little fish facing right.
static const Color kFish = { 96, 170, 214, 255 };
static void Fish2(float cx, float cy, float size, Color c)
{
    Poly2(cx + size * 0.2f, cy, size * 0.8f, size * 0.55f, 8, 0, c);
    DrawTriangle(Vector2{ cx - size * 0.4f, cy }, Vector2{ cx - size * 1.1f, cy - size * 0.6f }, Vector2{ cx - size * 1.1f, cy + size * 0.6f }, c);
    DrawRectangle((int)(cx + size * 0.5f), (int)(cy - size * 0.3f), 1, 1, Color{ 50, 40, 70, 255 });
}

// An amount of fish with the fish after it, ending at `right`.
static void FishAmount(int amount, int right, int y, Color text, bool plus = false)
{
    Fish2((float)right - 6, (float)y + 5, 5.0f, kFish);
    Text(TextFormat(plus ? "+%d" : "%d", amount), right - 15, y, 10, text, 2, false);
}

// How far into the current level the player is.
static void LevelBar(int x, int y, int w, float fill)
{
    Card(x, y, w, 7, kPaperDeep, kLine, false);
    const int inner = (int)((w - 2) * std::clamp(fill, 0.0f, 1.0f));
    if (inner > 0) DrawRectangle(x + 1, y + 1, inner, 5, kCoral);
}

// Small picture of what each action answers, used in the key legend.
static void ActionIcon(int action, int cx, int cy, bool ink = false)
{
    const Color c = ink ? kCocoa : ToColor(kActionColor[action]);
    const float x = (float)cx, y = (float)cy;
    if ((gState == ST_SONGS ? gCfg.paws : gPaws) && (action == ACT_BAT || action == ACT_SWAT)) { Paw2(x, y, 7.0f, c); return; }
    switch (action) {
        case ACT_HOP:
            DrawRectangle(cx - 7, cy - 3, 14, 6, c);
            DrawRectangle(cx - 7, cy - 3, 3, 6, Color{ 255, 226, 180, 255 });
            break;
        case ACT_BAT:
            Poly2(x, y, 6, 6, 8, 0.3f, c);
            DrawLine(cx - 4, cy - 1, cx + 4, cy + 2, Color{ 255, 200, 210, 255 });
            break;
        case ACT_SWAT:
            DrawTriangle(Vector2{ x, y }, Vector2{ x - 7, y + 5 }, Vector2{ x - 6, y - 6 }, c);
            DrawTriangle(Vector2{ x, y }, Vector2{ x + 6, y - 6 }, Vector2{ x + 7, y + 5 }, c);
            break;
        case ACT_RING:
            DrawTriangle(Vector2{ x, y - 7 }, Vector2{ x - 6, y + 4 }, Vector2{ x + 6, y + 4 }, c);
            DrawRectangle(cx - 1, cy + 4, 3, 3, Color{ 190, 140, 60, 255 });
            break;
    }
}

#ifndef __EMSCRIPTEN__
static void OpenSongDialog()
{
    std::string path;
    if (PlatformOpenAudioDialog(GetWindowHandle(), path)) { AddSongs({ path }); gState = ST_SONGS; }
}
#endif

// A parallelogram leaning right: its top edge sits `slant` pixels further
// right than its bottom edge. The song shelf is built from these.
static void Slant(float x, float y, float w, float h, float slant, Color c)
{
    const Vector2 tl = { x + slant, y }, tr = { x + w + slant, y }, bl = { x, y + h }, br = { x + w, y + h };
    DrawTriangle(tl, bl, br, c);
    DrawTriangle(tl, br, tr, c);
}

// The same with a one-pixel outline that keeps the slope.
static void SlantCard(float x, float y, float w, float h, float slant, Color fill, Color line)
{
    const float k = slant / h;
    Slant(x - 1 - k, y - 1, w + 2, h + 2, slant + 2 * k, line);
    Slant(x, y, w, h, slant, fill);
}

// The title: each letter bobs on its own, and the O has cat ears.
static void DrawTitle(int cx, int y, int size)
{
    static const char* kLetters[6] = { "O", "N", "I", "R", "I", "A" };
    const int gap = size / 10 + 2;
    int widths[6], total = 0;
    for (int i = 0; i < 6; i++) { widths[i] = MeasureText(kLetters[i], size); total += widths[i] + (i ? gap : 0); }
    const float u = size / 50.0f;
    int x = cx - total / 2;
    for (int i = 0; i < 6; i++) {
        const int ly = y + (int)lroundf(3.0f * sinf(gScene.time * 2.2f - i * 0.7f)) - (int)(3.0f * gScene.beat);
        if (i == 0) {
            for (int side = 0; side < 2; side++) {
                const float edge = side ? (float)(x + widths[0]) : (float)x, in = side ? -1.0f : 1.0f, top = (float)ly;
                const Vector2 a = { edge + in * 1 * u, top + 9 * u }, b = { edge + in * 5 * u, top - 13 * u }, c = { edge + in * 17 * u, top + 5 * u };
                DrawTriangle(Vector2{ a.x - in * 3, a.y + 2 }, Vector2{ b.x - in * 1, b.y - 4 }, Vector2{ c.x + in * 4, c.y + 1 }, kCocoa);
                DrawTriangle(a, b, c, kInk);
                DrawTriangle(Vector2{ a.x + in * 4 * u, a.y - 2 * u }, Vector2{ b.x + in * 1 * u, b.y + 7 * u }, Vector2{ c.x - in * 4 * u, c.y - 1 * u }, Color{ 250, 170, 180, 255 });
            }
        }
        for (int ox = -2; ox <= 2; ox++)
            for (int oy = -2; oy <= 3; oy++)
                if (ox || oy) DrawText(kLetters[i], x + ox, ly + oy, size, kCocoa);
        DrawText(kLetters[i], x, ly, size, kInk);
        x += widths[i] + gap;
    }
}

#include "intro.h"

static void PickSong(int index, bool watch = false)
{
    if (index < 0 || index >= (int)gLibrary.size()) return;
    const SongEntry entry = gLibrary[index];   // a copy: loading reorders the library
    gCfg.watch = watch;   // watching (the cat plays, nothing is earned) is chosen per walk
    SaveSettings();
    gPractice = false;
    if (entry.path != kTutorialKey && entry.path == gSongPath && !gTutorial && gJob.stage.load() == 0 && !gJob.thread.joinable()) {
        // The lobby is already playing it: start the walk at once.
        if (!gSim) RememberSong(gSongPath, gSongName, (float)gSong.duration);
        gMenuSel = 0;
        gLobbyPlaying = false;
        StartGame();
        return;
    }
    if (entry.path == kTutorialKey) { gWantTutorial = true; BeginLoad("", true); }
    else if (entry.path == kDemoKey) BeginLoad("", true);
    else BeginLoad(entry.path, false);
}

static State gSettingsFrom = ST_MENU;   // where the settings screen returns to
static int   gWardrobeTab = SLOT_HAT, gWardrobeSel = -1, gSettingsTab = 0;
static int   gBinding = -1;   // the action waiting for a new key on the settings screen
static int   gHomeTab = HOME_RUG, gHomeSel = -1;
static float gResetArmedUntil = -1.0f;

static void OpenSettings()
{
    gSettingsFrom = gState;
    gState = ST_SETTINGS;
}

// True while something has been unlocked that the player has not looked at yet.
static bool HasNewItems()
{
    for (int i = 0; i < kItemCount; i++)
        if (kItems[i].how != HOW_FREE && Unlocked(i) && !((gProgress.known >> i) & 1)) return true;
    return false;
}

// Title on the left over the strolling cat; on the right, a shelf with every song that has been opened.
static void DrawMenu()
{
    const int shelfW = 240, shelfX = gVW - shelfW - 12, shelfY = 16, shelfH = gVH - 32;
    const int leftCx = shelfX / 2, titleSize = shelfX >= 330 ? 50 : 40;
    DrawTitle(leftCx, 34, titleSize);
    Text("a cozy walk through your music", leftCx, 40 + titleSize, 10, kInk);

    {   // Today's goals.
        EnsureToday();
        const int w = 232, x = leftCx - w / 2, y = 53 + titleSize;
        Card(x, y, w, 54, Fade(kPaper, 0.93f), kLine);
        Text("Today", x + 8, y + 4, 10, kCocoaSoft, 0, false);
        if ((gDaily.done & 8) != 0) Text("all done, see you tomorrow", x + w - 8, y + 4, 10, kCocoaSoft, 2, false);
        else { Text("all three:", x + w - 44, y + 4, 10, kCocoaSoft, 2, false); FishAmount(kGoalBonus, x + w - 6, y + 4, kCocoaSoft, true); }
        for (int i = 0; i < 3; i++) {
            const Goal& g = gGoals[i];
            const bool done = (gDaily.done >> i) & 1;
            const int ly = y + 16 + i * 12;
            if (done) Paw2((float)x + 11, (float)ly + 5, 4.0f, kCoral);
            else Poly2((float)x + 11, (float)ly + 5, 2.5f, 2.5f, 8, 0, Fade(kLine, 0.9f));
            Text(Fit(GoalText(g), 10, w - 20 - 46).c_str(), x + 20, ly, 10, done ? kCocoaSoft : kCocoa, 0, false);
            if (done) Text("done", x + w - 8, ly, 10, kCocoaSoft, 2, false);
            else FishAmount(g.fish, x + w - 6, ly, kCocoa, true);
        }
    }

    // Dress the cat, or change how the game behaves.
    const int by0 = gVH - 62;
    {   // Level and fish, at a glance.
        int into, span;
        const int level = LevelOf(gProgress.xp, &into, &span), w = 196, x = leftCx - w / 2, y = by0 - 26;
        Card(x, y, w, 18, kPaper, kLine);
        Text(TextFormat(L("Level %d"), level), x + 8, y + 4, 10, kCocoa, 0, false);
        LevelBar(x + 62, y + 6, 66, (float)into / span);
        FishAmount(gProgress.fish, x + w - 6, y + 4, kCocoa);
    }
    if (Button(leftCx - 134, by0, 64, 22, "Wardrobe") || Key(KEY_C)) { gState = ST_WARDROBE; gWardrobeSel = -1; }
    if (HasNewItems()) {   // something new is waiting in there
        Poly2((float)leftCx - 72, (float)by0 + 1, 4.5f, 4.5f, 8, 0, kCoralLine);
        Poly2((float)leftCx - 72, (float)by0 + 1, 3.5f, 3.5f, 8, 0, kCoral);
    }
    if (Button(leftCx - 66, by0, 64, 22, "Home") || Key(KEY_H)) { gState = ST_HOME; gHomeSel = -1; }
    if (Button(leftCx + 2, by0, 64, 22, "Postcards") || Key(KEY_A)) { gState = ST_ALBUM; gBakeCards = true; }
    if (Button(leftCx + 70, by0, 64, 22, "Settings") || Key(KEY_S)) OpenSettings();
    Text(TextFormat(L("now passing: %s, %s"), L(kBiomeName[BiomeNear(gScene.worldX)]), L(kVariantName[BiomeNear(gScene.worldX)][VariantNear(gScene.worldX)])), leftCx, gVH - 30, 10, kInk);
#ifdef __EMSCRIPTEN__
    Text("Esc pauses", leftCx, gVH - 16, 10, kSoft);
#else
    Text("Esc pauses  -  F11 fullscreen", leftCx, gVH - 16, 10, kSoft);
#endif
    if (gState != ST_MENU) return;

    {   // On the right, one big button: Play, which opens your songs.
        const float bw = 196, bh = 64, bx = (float)gVW - bw - 34, by = (float)gVH * 0.5f - bh * 0.5f - 6, slant = 14;
        const bool hot = CheckCollisionPointRec(Mouse(), Rectangle{ bx, by, bw + slant, bh });
        const float lift = (hot ? -2.0f : 0.0f) - 2.0f * gScene.beat;   // it nods with the music
        Slant(bx + 7, by + 7, bw, bh, slant, Fade(kCocoa, 0.85f));
        SlantCard(bx, by + lift, bw, bh, slant, hot ? kCoralHot : kCoral, kCoralLine);
        const char* play = L("Play");
        const int tw = MeasureText(play, 40);
        Text(play, (int)(bx + slant * 0.5f + bw * 0.5f) - tw / 2 + 12 + 2, (int)(by + lift) + 14, 40, kCocoa, 0, false);
        Text(play, (int)(bx + slant * 0.5f + bw * 0.5f) - tw / 2 + 12, (int)(by + lift) + 12, 40, kCream, 0, false);
        const float ax = bx + slant * 0.5f + bw * 0.5f - tw / 2 - 14, ay = by + lift + bh * 0.5f;
        DrawTriangle(Vector2{ ax - 8, ay - 11 }, Vector2{ ax - 8, ay + 11 }, Vector2{ ax + 9, ay }, kCream);
#ifndef __EMSCRIPTEN__
        Text("or drop files or a folder here", (int)(bx + bw * 0.5f + slant * 0.5f), (int)(by + bh + 16), 10, kInk, 1);
#endif
        if ((hot && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && gState == gFrameState) || Key(KEY_ENTER) || Key(KEY_SPACE)) {
            PlaySfx(SFX_CLICK);
            gState = ST_SONGS;
        }
    }
    if (gLobbyPlaying && LobbyKey(gLobbyWant) == gSongPath && gScene.time - gNowPlayingAt > 5.0f) {   // what the lobby is playing, small, top right
        const std::string name = Fit(gSongPath == kDemoKey ? L("Demo track") : gSongName, 10, 180);
        const int right = gVW - 10, w = MeasureText(name.c_str(), 10);
        Poly2((float)right - w - 12, 15.5f, 3.0f, 2.5f, 6, 0, kInk);
        DrawRectangle(right - w - 10, 7, 1, 9, kInk);
        DrawRectangle(right - w - 10, 7, 4, 2, kInk);
        Text(name.c_str(), right, 8, 10, kInk, 2);
    }
}

static void DrawLoading()
{
    const int cx = gVW / 2, y = gVH / 2 - 34;
    Card(cx - 124, y, 248, 70, kPaper, kLine);
    for (int i = 0; i < 3; i++) {
        const float k = 0.5f + 0.5f * sinf(gScene.time * 6.0f - i * 1.1f);
        Paw2((float)cx - 22 + i * 22, (float)y + 20 - 3.0f * k, 5.0f, Fade(kCoral, 0.35f + 0.65f * k));
    }
    Text(gPending.on || gJob.stage.load() < 2 ? "Opening the song..." : "Listening to the music...", cx, y + 38, 10, kCocoa, 1, false);
    Text(Fit(gPending.on ? gPending.name : gJob.name, 10, 224).c_str(), cx, y + 52, 10, kCocoaSoft, 1, false);
}

static bool Stepper(int left, int y, int w, const char* label, const char* value, int& delta, int valueW = 50)
{
    delta = 0;
    Text(label, left, y + 4, 10, kCocoa, 0, false);
    const int right = left + w;
    if (Button(right - 18, y, 18, 18, "+")) delta = 1;
    if (Button(right - 36 - valueW, y, 18, 18, "-")) delta = -1;
    Text(value, right - 18 - valueW / 2, y + 4, 10, kCocoa, 1, false);
    return delta != 0;
}

// Small controls shared by the settings screen.

// A row of pips for a value from 0 to `count`. Clicking the first lit pip again turns it off.
static bool Pips(int right, int y, int count, int& value)
{
    bool changed = false;
    const int w = 8, gap = 2, x0 = right - count * (w + gap) + gap;
    for (int i = 0; i < count; i++) {
        const int x = x0 + i * (w + gap);
        const bool hot = CheckCollisionPointRec(Mouse(), Rectangle{ (float)x - 1, (float)y - 2, (float)w + 2, 16 }), on = i < value;
        Card(x, y + (hot ? -1 : 0), w, 12, on ? kCoral : kPaperDeep, on ? kCoralLine : kLine, false);
        if (hot && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && gState == gFrameState) {
            value = (value == 1 && i == 0) ? 0 : i + 1;
            changed = true;
        }
    }
    if (changed) PlaySfx(SFX_CLICK, (float)value);
    return changed;
}

// An on/off switch with a sliding knob.
static bool Switch(int right, int y, bool on)
{
    const int w = 28, h = 14, x = right - w;
    const bool hot = CheckCollisionPointRec(Mouse(), Rectangle{ (float)x, (float)y, (float)w, (float)h });
    Card(x, y, w, h, on ? (hot ? kCoralHot : kCoral) : kPaperDeep, on ? kCoralLine : kLine, false);
    Card(on ? x + w - 13 : x + 1, y + 1, 12, 12, kCream, on ? kCoralLine : kLine, false);
    const bool clicked = hot && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && gState == gFrameState;
    if (clicked) PlaySfx(SFX_CLICK, on ? 0.0f : 4.0f);
    return clicked;
}

// A few choices side by side; the chosen one is highlighted.
static bool Choice(int right, int y, const char* const* labels, int count, int& value, int cell = 50)
{
    bool changed = false;
    for (int i = 0; i < count; i++)
        if (Button(right - (count - i) * (cell + 2) + 2, y, cell, 18, labels[i], value == i ? 2 : 0) && value != i) { value = i; changed = true; }
    return changed;
}

static void Lock2(int x, int y, Color c)
{
    DrawRectangleLines(x + 1, y, 5, 6, c);
    DrawRectangle(x, y + 4, 7, 6, c);
}

static void Gear2(float cx, float cy, Color c)
{
    for (int i = 0; i < 6; i++) Poly2(cx + cosf(i * kPi / 3) * 5.5f, cy + sinf(i * kPi / 3) * 5.5f, 2.2f, 2.2f, 4, i * kPi / 3, c);
    Poly2(cx, cy, 5.5f, 5.5f, 10, 0, c);
    Poly2(cx, cy, 2.2f, 2.2f, 8, 0, kPaper);
}

// Renaming a song on the shelf: the chosen card's name becomes a text field.
static bool        gRenaming = false;
static std::string gRenameText;
static bool        gWheelOwned = false;   // the song list used the mouse wheel this frame, so it is not the volume

// Letters cut out of coloured paper and stuck on at angles: the song screen's title.
static void StickerTitle(const char* text, float x, float y, int size)
{
    static const Color kFill[3] = { kCoral, kCream, kCocoa }, kInkOf[3] = { kCream, kCocoa, kCream };
    const Font font = GetFontDefault();
    float pen = x;
    int n = 0;
    for (const char* c = text; *c; ) {
        int bytes = 1;
        const int code = GetCodepoint(c, &bytes);
        char letter[8] = {};
        memcpy(letter, c, std::min(bytes, 7));
        c += bytes;
        if (code == ' ') { pen += size * 0.45f; continue; }
        const int big = n == 0 ? size + 10 : size;
        const Vector2 m = MeasureTextEx(font, letter, (float)big, big / 10.0f);
        const float w = m.x + 10, h = big + 8.0f, angle = (n % 2 ? 7.0f : -6.0f) + 3.0f * sinf(n * 2.3f);
        const float cx = pen + w * 0.5f, cy = y + h * 0.5f + (n == 0 ? -4.0f : 0.0f) + 2.0f * sinf(gScene.time * 2.0f + n * 0.8f);
        const int k = n % 3;
        DrawRectanglePro(Rectangle{ cx + 3, cy + 4, w + 4, h + 4 }, Vector2{ w * 0.5f + 2, h * 0.5f + 2 }, angle, Fade(kCocoa, 0.6f));
        DrawRectanglePro(Rectangle{ cx, cy, w + 4, h + 4 }, Vector2{ w * 0.5f + 2, h * 0.5f + 2 }, angle, k == 2 ? kCream : kCocoa);
        DrawRectanglePro(Rectangle{ cx, cy, w, h }, Vector2{ w * 0.5f, h * 0.5f }, angle, kFill[k]);
        DrawTextEx(font, letter, Vector2{ roundf(cx - m.x * 0.5f), roundf(cy - m.y * 0.5f) }, (float)big, big / 10.0f, kInkOf[k]);   // upright, so the pixel letters stay crisp
        pen += w - 2;
        n++;
    }
}

static float StickerTitleWidth(const char* text, int size)
{
    const Font font = GetFontDefault();
    float w = 0;
    int n = 0;
    for (const char* c = text; *c; ) {
        int bytes = 1;
        const int code = GetCodepoint(c, &bytes);
        char letter[8] = {};
        memcpy(letter, c, std::min(bytes, 7));
        c += bytes;
        if (code == ' ') { w += size * 0.45f; continue; }
        const int big = n == 0 ? size + 10 : size;
        w += MeasureTextEx(font, letter, (float)big, big / 10.0f).x + 8;
        n++;
    }
    return w;
}

// How many toys Two Paws makes of the song that is loaded, worked out when the song or the difficulty changes.
static int PawsCount()
{
    static std::string path;
    static int diff = -1, count = 0;
    if (path != gSongPath || diff != gCfg.diff) { path = gSongPath; diff = gCfg.diff; count = (int)BuildPawsChart(gSong, diff, gSegStart).chart.time.size(); }
    return count;
}

// The song screen. A dark panel slides in from the left with the title and a
// menu of big words; in the middle, the songs are a stack of tilted cards with
// big numbers, the chosen one pulled out with everything about it; on the
// right the cat sits and waits.
static void DrawSongs()
{
    const float W = (float)gVW, H = (float)gVH;
    const float in = gSongsView * gSongsView * (3.0f - 2.0f * gSongsView), shift = -(1.0f - in) * W * 0.6f;
    const bool narrow = W < 600;   // no room for the cat: the panel takes the whole width and the cards move right
    const int count = (int)gLibrary.size();
    const Color night = { 46, 30, 44, 228 };

    // The panel, a coral edge along its slanted side, and a big swoosh behind everything.
    {
        const float top = (narrow ? W * 1.2f : W * 0.70f) + shift, bottom = (narrow ? W * 1.1f : W * 0.56f) + shift;
        DrawTriangle(Vector2{ 0, 0 }, Vector2{ 0, H }, Vector2{ bottom, H }, night);
        DrawTriangle(Vector2{ 0, 0 }, Vector2{ bottom, H }, Vector2{ top, 0 }, night);
        DrawTriangle(Vector2{ top, 0 }, Vector2{ bottom, H }, Vector2{ bottom + 9, H }, kCoral);
        DrawTriangle(Vector2{ top, 0 }, Vector2{ bottom + 9, H }, Vector2{ top + 9, 0 }, kCoral);
        DrawTriangle(Vector2{ top + 12, 0 }, Vector2{ bottom + 12, H }, Vector2{ bottom + 14, H }, kCream);
        DrawTriangle(Vector2{ top + 12, 0 }, Vector2{ bottom + 14, H }, Vector2{ top + 14, 0 }, kCream);
        const Vector2 ring = { W * 0.10f + shift, H * 0.64f };
        DrawRing(ring, 132, 152, -80.0f + 30.0f * sinf(gScene.time * 0.3f), 95.0f, 48, Fade(kCoral, 0.85f));
        DrawRing(ring, 166, 170, -60.0f, 75.0f, 48, Fade(kCream, 0.35f));
    }

    // The title, and a line under it.
    {
        const char* title = L("SONGS");
        int size = 30;
        while (size > 20 && StickerTitleWidth(title, size) > W * 0.52f) size -= 10;
        StickerTitle(title, 16 + shift, 14, size);
        const char* line = L("What shall we walk to today?");
        const int lw = MeasureText(line, 10) + 30;
        const float lx = 30 + shift + std::min(StickerTitleWidth(title, size) * 0.45f, 120.0f), ly = 14 + size + 20.0f;
        Slant(lx + 3, ly + 3, (float)lw, 18, 6, Fade(kCocoa, 0.7f));
        SlantCard(lx, ly, (float)lw, 18, 6, kCocoa, kCream);
        Text(line, (int)lx + 18, (int)ly + 4, 10, kCream, 0, false);
    }

    // The keys this difficulty uses, under the title. The difficulty itself is picked on the card (or with Left and Right).
    {
        float ax = 28 + shift;
        const float ay = 92;
        for (int a = gCfg.paws ? 1 : 0; a < (gCfg.paws ? 3 : kActionCount[gCfg.diff]); a++) {
            ActionIcon(a, (int)ax + 6, (int)ay + 5);
            const char* what = TextFormat(L("%s %s"), ActionKey(a), L(!gCfg.paws ? kActionName[a] : a == ACT_BAT ? "left paw" : "right paw"));
            Text(what, (int)ax + 16, (int)ay, 10, kCream, 0, false);
            ax += MeasureText(what, 10) + 30;
        }
        if (!gRenaming && Key(KEY_LEFT) && gCfg.diff > 0) { gCfg.diff--; PlaySfx(SFX_CLICK, 3.0f + gCfg.diff); }
        if (!gRenaming && Key(KEY_RIGHT) && gCfg.diff < DIFF_COUNT - 1) { gCfg.diff++; PlaySfx(SFX_CLICK, 3.0f + gCfg.diff); }
    }

    // Moving through the songs: keys, the wheel, or clicking a card. The stack follows on a spring.
    if (count > 0 && !gRenaming) {
        int step = 0;
        if (Key(KEY_DOWN)) step++;
        if (Key(KEY_UP)) step--;
        const float stackX = roundf(W * (narrow ? 0.68f : 0.535f) - shift * 0.4f), mx = Mouse().x;
        const float wheel = gSim || mx < stackX - 151 || mx > stackX + 171 ? 0.0f : GetMouseWheelMove();   // over the cards the wheel scrolls; elsewhere it is the volume
        if (wheel < 0.0f) step++;
        if (wheel > 0.0f) step--;
        const int was = gMenuSel;
        gMenuSel = std::clamp(gMenuSel + step, 0, count - 1);
        if (gMenuSel != was) PlaySfx(SFX_CLICK, 5.0f, 0.7f);
    }
    if (gMenuSelPending >= 0) { gMenuSel = gMenuSelPending; gMenuSelPending = -1; }
    gMenuSel = std::clamp(gMenuSel, 0, std::max(0, count - 1));
    if (count > 0 && gLibrary[gMenuSel].path != gLobbyWant) { gLobbyWant = gLibrary[gMenuSel].path; gLobbyWantAt = gScene.time; }   // the lobby plays what is chosen
    if (gShelfShown < 0) gShelfPos = (float)gMenuSel;
    if (gMenuSel != gShelfShown) { gShelfPop = gShelfShown < 0 ? 0.0f : 1.0f; gShelfShown = gMenuSel; }
    {
        const float dt = std::min(gUiDt, 1.0f / 30.0f), k = 170.0f, damp = 19.0f;
        gShelfVel += ((float)gMenuSel - gShelfPos) * k * dt - gShelfVel * damp * dt;
        gShelfPos += gShelfVel * dt;
        gShelfPop = std::max(0.0f, gShelfPop - dt * 4.0f);
    }

    int pick = -1;
    bool watchPick = false;
    const Vector2 mouse = Mouse();
    const bool click = IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && gState == gFrameState && !gRenaming;
    auto rankOf = [](const SongEntry& e) { const float b = std::max(e.Best(0), std::max(e.Best(1), e.Best(2))); return b >= 0.0f ? RankOf(b) : -1; };
    auto numberOf = [](int i) { return TextFormat("%02d", i); };

    // The stack of cards, fanned out on a diagonal. The cards stand straight so
    // their pixel lettering stays crisp; the slant is in the fan and the paper.
    {
        const float px = roundf(W * (narrow ? 0.68f : 0.535f) - shift * 0.4f), py = roundf(H * 0.58f), angle = 0.0f;
        const float cw = 222, rowH = 33, stripH = 27, featH = 100;
        const float ca = cosf(angle * kPi / 180.0f), sa = sinf(angle * kPi / 180.0f);
        // The pointer in the stack's own frame.
        const Vector2 local = { (mouse.x - px) * ca + (mouse.y - py) * sa, -(mouse.x - px) * sa + (mouse.y - py) * ca };
        auto rowY = [&](float d) { return d * rowH + std::clamp(d, -1.0f, 1.0f) * (featH + 8 - rowH) * 0.5f; };
        // How far the stack reaches up (to just under the title) and down (to the bottom edge).
        const float above = py - 112, below = H - py - 16, reach = std::max(above, below);   // the top stops short of the key line under the title
        rlDrawRenderBatchActive();
        rlPushMatrix();
        rlTranslatef(px, py, 0);
        if (count > 0 && mouse.x > px - cw * 0.5f - 40 && mouse.x < px + cw * 0.5f + 60) gWheelOwned = true;   // the wheel scrolls the list here

        for (int i = 0; i < count; i++) {
            if (i == gMenuSel) continue;
            const float d = i - gShelfPos, y = rowY(d);
            const float limit = y < 0 ? above : below;
            if (fabsf(y) > limit + 6) continue;
            const float fade = std::clamp((limit + 6 - fabsf(y)) / 24.0f, 0.0f, 1.0f);
            if (fade <= 0.02f) continue;
            const SongEntry& e = gLibrary[i];
            const float x = -cw * 0.5f + d * 9.0f, top = y - stripH * 0.5f;
            const bool hot = fade > 0.6f && local.x >= x && local.x <= x + cw && local.y >= top && local.y <= top + stripH;
            const float hx = x - (hot ? 4.0f : 0.0f);
            DrawRectangle((int)hx + 3, (int)top + 3, (int)cw, (int)stripH, Fade(kCocoa, 0.45f * fade));
            DrawRectangle((int)hx - 2, (int)top - 2, (int)cw + 4, (int)stripH + 4, Fade(kCocoa, fade));
            DrawRectangle((int)hx, (int)top, (int)cw, (int)stripH, Fade(hot ? kCream : kPaperDeep, fade));
            DrawRectangle((int)hx, (int)top, 44, (int)stripH, Fade(kCocoa, fade));
            Text("No.", (int)hx + 4, (int)top + 3, 10, Fade(kCoralHot, fade), 0, false);
            Text(numberOf(i + 1), (int)hx + 22, (int)top + 5, 20, Fade(kCream, fade), 1, false);
            const int rank = rankOf(e);
            const int right = (int)(hx + cw) - 6;
            const int queued = (int)(std::find(gQueue.begin(), gQueue.end(), e.path) - gQueue.begin());
            if (queued < (int)gQueue.size()) {
                DrawTriangle(Vector2{ hx + cw - 22, top }, Vector2{ hx + cw, top + 22 }, Vector2{ hx + cw, top }, Fade(kCoral, fade));
                Text(TextFormat("%d", queued + 1), right - 1, (int)top + 2, 10, Fade(kCream, fade), 1, false);
            }
            std::string sub;
            const int secs = (int)e.duration;
            if (e.path == kTutorialKey) sub = gProgress.songs == 0 ? L("start here") : L("a gentle lesson, one key at a time");
            else if (secs > 0) sub = TextFormat(L("%d:%02d"), secs / 60, secs % 60);
            if (rank >= 0) {
                DrawRectangle(right - 20, (int)top + 5, 16, 16, Fade(kCocoa, fade));
                DrawRectangle(right - 19, (int)top + 6, 14, 14, Fade(kRankColour[rank], fade));
                Text(kRankLetter[rank], right - 12, (int)top + 8, 10, Fade(kCream, fade), 1, false);
            }
            Text(Fit(e.name, 10, (int)cw - 50 - 28).c_str(), (int)hx + 50, (int)top + 4, 10, Fade(kCocoa, fade), 0, false);
            Text(sub.c_str(), (int)hx + 50, (int)top + 15, 10, Fade(e.path == kTutorialKey && gProgress.songs == 0 ? kCoralLine : kCocoaSoft, fade), 0, false);
            if (hot && click) { gMenuSel = i; PlaySfx(SFX_CLICK, 5.0f, 0.7f); }
        }

        if (count > 0) {   // The chosen song, pulled out of the stack and a little bigger.
            const SongEntry& e = gLibrary[gMenuSel];
            const float pop = gShelfPop * gShelfPop;
            const float fw = cw + 30, fx = -fw * 0.5f - 14 + 22.0f * pop;
            const float fy = std::clamp(rowY(gMenuSel - gShelfPos), -above + featH * 0.5f, below - featH * 0.5f) - featH * 0.5f;
            const bool hot = local.x >= fx && local.x <= fx + fw && local.y >= fy && local.y <= fy + featH;
            DrawRectangle((int)fx + 6, (int)fy + 6, (int)fw, (int)featH, Fade(kCocoa, 0.7f));
            DrawRectangle((int)fx - 3, (int)fy - 3, (int)fw + 6, (int)featH + 6, kCocoa);
            DrawRectangle((int)fx, (int)fy, (int)fw, (int)featH, hot ? kCoralHot : kCoral);
            // The number, big, on the left.
            Text("No.", (int)fx + 8, (int)fy + 8, 10, kCream, 0, false);
            Text(numberOf(gMenuSel + 1), (int)fx + 9, (int)fy + 21, 40, kCocoa, 0, false);
            Text(numberOf(gMenuSel + 1), (int)fx + 7, (int)fy + 19, 40, kCream, 0, false);
            // The name on a cream strip across the top.
            const float nx = fx + 64, nw = fw - 64 - 8;
            DrawRectangle((int)nx - 2, (int)fy + 6, (int)nw + 4, 30, kCocoa);
            DrawRectangle((int)nx, (int)fy + 8, (int)nw, 26, gRenaming ? kPeach : kCream);
            if (gRenaming) {   // typing a new name: the end of it, with a blinking caret
                std::string shown = gRenameText;
                while (!shown.empty() && MeasureText(shown.c_str(), 10) > nw - 18) {
                    size_t cut = 1;
                    while (cut < shown.size() && ((unsigned char)shown[cut] & 0xC0) == 0x80) cut++;
                    shown.erase(0, cut);
                }
                Text(shown.c_str(), (int)nx + 6, (int)fy + 16, 10, kCocoa, 0, false);
                if (fmodf(gScene.time, 1.0f) < 0.6f) DrawRectangle((int)nx + 7 + MeasureText(shown.c_str(), 10), (int)fy + 14, 1, 13, kCocoa);
            } else if (MeasureText(e.name.c_str(), 20) <= nw - 12) Text(e.name.c_str(), (int)nx + 6, (int)fy + 12, 20, kCocoa, 0, false);
            else Text(Fit(e.name, 10, (int)nw - 12).c_str(), (int)nx + 6, (int)fy + 16, 10, kCocoa, 0, false);
            // What there is to know about it.
            const int lx = (int)nx + 2;
            int ly = (int)fy + 41;
            const int secs = (int)e.duration;
            const float best = e.Best(gCfg.diff);
            if (gRenaming) {
                Text("Type a new name for this song.", lx, ly, 10, kCream, 0, false); ly += 12;
                Text("Enter saves it, Esc leaves it as it was.", lx, ly, 10, Fade(kCream, 0.8f), 0, false);
            } else if (e.path == kTutorialKey) {
                Text("a gentle lesson, one key at a time", lx, ly, 10, kCream, 0, false); ly += 12;
                Text("over the built-in song", lx, ly, 10, kCream, 0, false);
            } else {
                // Once the lobby has listened to it, its tempo, key and how much there is to do.
                const bool known = LobbyKey(e.path) == gSongPath && !gTutorial;
                const int maxW = (int)(fx + fw) - lx - 46;
                std::string first = secs > 0 ? TextFormat(L("%d:%02d"), secs / 60, secs % 60) : "";
                if (known && gSong.bpm > 0.0) first += std::string(first.empty() ? "" : "  -  ") + TextFormat(L("%.0f bpm, %s"), gSong.bpm, L(kKeyName[gSong.keyMinor ? 1 : 0][gSong.keyTonic]));
                if (!first.empty()) { Text(Fit(first, 10, maxW).c_str(), lx, ly, 10, kCream, 0, false); ly += 11; }
                if (e.Score(gCfg.diff) > 0) Text(TextFormat(L("best on %s: %d"), L(kDiffName[gCfg.diff]), e.Score(gCfg.diff)), lx, ly, 10, kCream, 0, false);
                else if (best >= 0.0f) Text(TextFormat(L("best on %s:  %s  %.1f%%"), L(kDiffName[gCfg.diff]), kRankLetter[RankOf(best)], best * 100.0f), lx, ly, 10, kCream, 0, false);
                else Text(Fit(e.path == kDemoKey ? L("the song that comes with the game") : TextFormat(L("not played yet on %s"), L(kDiffName[gCfg.diff])), 10, maxW).c_str(), lx, ly, 10, kCream, 0, false);
                ly += 11;
                if (known) Text(TextFormat(L("%d things on the path"), gCfg.paws ? PawsCount() : (int)gSong.charts[gCfg.diff].time.size()), lx, ly, 10, Fade(kCream, 0.8f), 0, false);
                else if (gJobQuiet && gJob.path == LobbyKey(e.path)) Text("listening...", lx, ly, 10, Fade(kCream, 0.6f + 0.3f * sinf(gScene.time * 5.0f)), 0, false);
            }
            // The difficulties along the bottom, with your rank on each; click one to play it.
            float bx = fx + 8;
            for (int d = 0; d < DIFF_COUNT; d++) {
                const char* name = L(kDiffName[d]);
                const bool done = e.Best(d) >= 0.0f && e.path != kTutorialKey, chosenDiff = gCfg.diff == d;
                const int nw2 = MeasureText(name, 10), pw = nw2 + 20, py0 = (int)(fy + featH) - 18 - (chosenDiff ? 3 : 0);
                const bool over = local.x >= bx && local.x <= bx + pw && local.y >= py0 - 2 && local.y <= py0 + 14;
                if (over && click && !chosenDiff) { gCfg.diff = d; PlaySfx(SFX_CLICK, 3.0f + d); }
                if (chosenDiff) DrawRectangle((int)bx - 3, py0 - 3, pw + 6, 19, kCocoa);
                DrawRectangle((int)bx - 1, py0 - 1, pw + 2, 15, chosenDiff ? kPeach : done ? kCocoa : kCoralLine);
                DrawRectangle((int)bx, py0, pw, 13, done || chosenDiff ? kCream : over ? kCoralHot : kCoralLine);
                Text(name, (int)bx + 4, py0 + 2, 10, done || chosenDiff ? kCocoa : kCream, 0, false);
                if (done) { const int rk = RankOf(e.Best(d)); Text(kRankLetter[rk], (int)bx + nw2 + 12, py0 + 2, 10, kRankColour[rk], 1, false); }
                else Text("-", (int)bx + nw2 + 12, py0 + 2, 10, chosenDiff ? kCocoa : kCream, 1, false);
                bx += pw + 5;
            }
            // The best rank as a big stamp, which jumps when the card is picked.
            const int rank = rankOf(e);
            const float sx = fx + fw - 26, sy = fy + featH - 30, rs = 17.0f * (1.0f + 0.45f * pop), turn = kPi / 4 + 0.25f - 0.6f * pop;
            const Color stamp = e.path == kTutorialKey ? kCoralLine : rank >= 0 ? kRankColour[rank] : kPeach;
            if (gRenaming) {
                // out of the way of the instructions while a name is being typed
            } else if (e.path == kTutorialKey || rank >= 0) {
                Poly2(sx + 3, sy + 3, rs + 3, rs + 3, 4, turn, Fade(kCocoa, 0.5f));
                Poly2(sx, sy, rs + 3, rs + 3, 4, turn, kCocoa);
                Poly2(sx, sy, rs, rs, 4, turn, stamp);
                const char* letter = e.path == kTutorialKey ? "?" : kRankLetter[rank];
                Text(letter, (int)sx + 1, (int)sy - 9, 20, kCocoa, 1, false);
                Text(letter, (int)sx, (int)sy - 10, 20, kCream, 1, false);
            } else {
                Poly2(sx + 3, sy + 3, rs + 3, rs + 3, 4, turn, Fade(kCocoa, 0.5f));
                Poly2(sx, sy, rs + 3, rs + 3, 4, turn, kCocoa);
                Poly2(sx, sy, rs, rs, 4, turn, stamp);
                Paw2(sx, sy, 8.0f, kCream);
            }
            const int queued = (int)(std::find(gQueue.begin(), gQueue.end(), e.path) - gQueue.begin());
            if (queued < (int)gQueue.size()) {
                Poly2(fx + 2, fy + 2, 10, 10, 10, 0, kCocoa);
                Poly2(fx + 2, fy + 2, 8, 8, 10, 0, kCream);
                Text(TextFormat("%d", queued + 1), (int)fx + 2, (int)fy - 3, 10, kCoralLine, 1, false);
            }
            if (hot && click && local.y < fy + featH - 24) { pick = gMenuSel; PlaySfx(SFX_CLICK); }
        }
        rlDrawRenderBatchActive();
        rlPopMatrix();
    }

    // The menu: big words down the left, the one under the pointer on a coral bar.
    {
        struct Action { const char* label; const char* key; bool enabled; int id; };
        const bool real = count > 0 && gLibrary[gMenuSel].path[0] != '<';
        const bool playable = count > 0 && gLibrary[gMenuSel].path != kTutorialKey;
        std::vector<Action> acts = { { "Play", "Enter", count > 0, 0 } };
        if (gQueue.size() >= 2) acts.push_back({ TextFormat(L("Walk %d songs together"), (int)gQueue.size()), "Shift+Enter", true, 1 });
        static std::string mode;   // built each frame, like the scenery below
        mode = TextFormat(L("Mode: %s"), L(gCfg.paws ? "Two Paws" : "Walk"));
        acts.push_back({ mode.c_str(), "M", true, 12 });
        acts.push_back({ "Watch it play (no XP)", "A", playable, 10 });
        const bool queued = real && std::find(gQueue.begin(), gQueue.end(), gLibrary[gMenuSel].path) != gQueue.end();
        acts.push_back({ queued ? "Leave the long walk" : "Add to a long walk", "W", real && (queued || (int)gQueue.size() < kWalkMaxSongs), 2 });
        acts.push_back({ "Rename", "R", real, 11 });
        acts.push_back({ "Forget this song", "Del", real, 3 });
        acts.push_back({ "+ Add a song", "O", true, 4 });
#ifndef __EMSCRIPTEN__
        acts.push_back({ "+ Add a folder", "", true, 5 });
#endif
        static std::string scenery;   // built each frame; kept alive for the list
        scenery = TextFormat(L("Scenery: %s"), gCfg.scenery == 0 ? L("Journey") : L(kBiomeName[gCfg.scenery - 1]));
        acts.push_back({ scenery.c_str(), "", true, 8 });
        acts.push_back({ "Settings", "S", true, 7 });
        acts.push_back({ "Back", "Esc", true, 6 });
        const float left = 22 + shift, step = 18.0f, top = H - 22 - 30 - (acts.size() - 1) * step;
        float y = top;
        int chosen = -1, hover = -1;
        const Rectangle area = { left - 10, top - 4, 230, H - top };
        for (size_t a = 0; a < acts.size(); a++) {
            const char* label = L(acts[a].label);
            const int size = a == 0 ? 20 : 10, tw = MeasureText(label, size), h = a == 0 ? 26 : 15;
            const float x = left + (acts.size() - 1 - a) * 1.5f;   // the list leans with the panel
            const Rectangle r = { x - 6, y, (float)tw + 70, (float)h };
            const bool hot = !gRenaming && acts[a].enabled && CheckCollisionPointRec(mouse, r);
            if (hot) hover = (int)a;
            const bool lit = hot || (a == 0 && hover < 0 && !gRenaming && !CheckCollisionPointRec(mouse, area));
            if (lit) {
                Slant(x - 8 + 3, y + 3, (float)tw + 22, (float)h, 7, Fade(kCocoa, 0.8f));
                Slant(x - 8, y, (float)tw + 22, (float)h, 7, kCoral);
            }
            const Color ink = !acts[a].enabled ? Fade(kCream, 0.3f) : lit ? kCocoa : kCream;
            Text(label, (int)x + 2, (int)y + (h - size) / 2, size, ink, 0, !lit);
            const bool longKey = strlen(acts[a].key) > 5;   // a long shortcut only beside the one under the pointer, so it never runs into the cards
            if (*acts[a].key && (lit || !longKey)) Text(L(acts[a].key), (int)x + tw + (lit ? 22 : 10), (int)y + (h - 10) / 2, 10, Fade(kCream, !acts[a].enabled ? 0.18f : lit ? 0.8f : 0.45f), 0, false);
            if (acts[a].id == 12 && !gCfg.paws && gCfg.pawsPlayed == 0)   // until it has been tried
                Text("new!", (int)x + tw + (lit ? 36 : 24), (int)y + (h - 10) / 2 - (int)(1.5f * fabsf(sinf(gScene.time * 3.0f))), 10, kPeach, 0);
            if (hot && click) chosen = acts[a].id;
            y += a == 0 ? 30.0f : step;
        }
        if (!gQueue.empty()) {   // the long walk being put together
            float seconds = 0.0f;
            for (const std::string& q : gQueue) if (const SongEntry* e = FindSong(q)) seconds += e->duration;
            const int secs = (int)seconds;
            const char* walk = TextFormat(L("Long walk: %d songs, %d:%02d  -  Backspace clears it"), (int)gQueue.size(), secs / 60, secs % 60);
            Text(walk, (int)left, (int)H - 14, 10, kPeach, 0);
        }
        if (gRenaming) {   // typing a name: nothing else listens to the keyboard
            int c;
            while ((c = GetCharPressed()) > 0) {
                if (c < 32 || gRenameText.size() >= 120) continue;
                int n = 0;
                const char* utf8 = CodepointToUTF8(c, &n);
                gRenameText.append(utf8, (size_t)n);
            }
            if ((IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) && !gRenameText.empty()) {
                size_t cut = gRenameText.size() - 1;
                while (cut > 0 && ((unsigned char)gRenameText[cut] & 0xC0) == 0x80) cut--;
                gRenameText.erase(cut);
            }
            if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER)) {
                std::string name = gRenameText;
                while (!name.empty() && name.back() == ' ') name.pop_back();
                while (!name.empty() && name.front() == ' ') name.erase(0, 1);
                if (!name.empty() && count > 0) {
                    SongEntry& e = gLibrary[gMenuSel];
                    e.name = name;
                    if (e.path == gSongPath) gSongName = name;
                    SaveLibrary();
                    PlaySfx(SFX_CLICK, 7.0f);
                }
                gRenaming = false;
            } else if (IsKeyPressed(KEY_ESCAPE)) gRenaming = false;
        } else {
            if (Key(KEY_ENTER) && IsKeyDown(KEY_LEFT_SHIFT) && gQueue.size() >= 2) chosen = 1;
            else if ((Key(KEY_ENTER) && !IsKeyDown(KEY_LEFT_SHIFT)) || Key(KEY_SPACE)) chosen = 0;
            if (Key(KEY_A) && playable) chosen = 10;
            if (Key(KEY_W) && real) chosen = 2;
            if (Key(KEY_R) && real) chosen = 11;
            if (Key(KEY_DELETE) && real) chosen = 3;
            if (Key(KEY_O)) chosen = 4;
            if (Key(KEY_BACKSPACE)) gQueue.clear();
            if (Key(KEY_ESCAPE)) chosen = 6;
            if (Key(KEY_S)) chosen = 7;
            if (Key(KEY_M)) { chosen = 12; if (hover < 0) PlaySfx(SFX_CLICK, gCfg.paws ? 0.0f : 7.0f); }
        }
        if (chosen >= 0 && hover >= 0) PlaySfx(SFX_CLICK);
        switch (chosen) {
            case 0: pick = gMenuSel; break;
            case 10: pick = gMenuSel; watchPick = true; break;
            case 1: gCfg.watch = false; BeginLoadWalk(); return;
            case 2: {
                const std::string& path = gLibrary[gMenuSel].path;
                auto it = std::find(gQueue.begin(), gQueue.end(), path);
                if (it != gQueue.end()) gQueue.erase(it);
                else if ((int)gQueue.size() < kWalkMaxSongs) gQueue.push_back(path);
                PlaySfx(SFX_CLICK, 4.0f + (float)gQueue.size());
                break;
            }
            case 11:
                gRenaming = true;
                gRenameText = gLibrary[gMenuSel].name;
                while (GetCharPressed() > 0) {}   // the R that opened it is not part of the name
                break;
            case 3: {
                const std::string path = gLibrary[gMenuSel].path;
                gQueue.erase(std::remove(gQueue.begin(), gQueue.end(), path), gQueue.end());
                gLibrary.erase(gLibrary.begin() + gMenuSel);   // forgets the song; the file itself is untouched
#ifdef __EMSCRIPTEN__
                remove(path.c_str());   // here that was only the page's copy of it, in memory
#endif
                SaveLibrary();
                return;
            }
#ifdef __EMSCRIPTEN__
            case 4: EM_ASM({ if (Module.pickSongs) Module.pickSongs(); }); break;   // the page opens the browser's own file dialog; what is chosen arrives through WebAddSongs
#else
            case 4: OpenSongDialog(); break;
            case 5: { std::string folder; if (PlatformPickFolder(GetWindowHandle(), folder)) UseFolder(folder); break; }
#endif
            case 6: SaveSettings(); gState = ST_MENU; return;
            case 7: OpenSettings(); return;
            case 12: gCfg.paws = !gCfg.paws; SaveSettings(); break;
            case 8: gCfg.scenery = (gCfg.scenery + 1) % (BIOME_COUNT + 1); break;
            default: break;
        }
    }

#ifdef __EMSCRIPTEN__
    Text("Your songs stay in this page and are gone when you close it.", (int)W - 10, (int)H - 14, 10, kInk, 2);
#endif

    if (gState != ST_SONGS) return;   // a dialog started a load
    PickSong(pick, watchPick);
}

static void DrawHud(double t)
{
    const int cx = gVW / 2;

    // Progress: a little cat face walking along a line.
    const int lineW = gVW / 3, lineX = cx - lineW / 2, lineY = 14;
    DrawRectangle(lineX, lineY, lineW, 1, kSoft);
    const int px = lineX + (int)(lineW * std::clamp(t / gSong.duration, 0.0, 1.0));
    const float fx = (float)px, fy = (float)lineY;
    DrawTriangle(Vector2{ fx - 4, fy - 2 }, Vector2{ fx - 1, fy - 2 }, Vector2{ fx - 3, fy - 6 }, kInk);
    DrawTriangle(Vector2{ fx + 1, fy - 2 }, Vector2{ fx + 4, fy - 2 }, Vector2{ fx + 3, fy - 6 }, kInk);
    DrawRectangle(px - 4, lineY - 3, 8, 6, kInk);

    Text(TextFormat(L("%06d"), gScore), 10, 8 - (int)lroundf(2.0f * gScene.beat), 20, kInk, 0);   // the score nods along to the beat

    // Mood: five hearts that fill as the streak grows.
    for (int i = 0; i < 5; i++) {
        const float fill = std::clamp(gJoy * 5.0f - i, 0.0f, 1.0f), cx0 = 17.0f + i * 14.0f, cy0 = 38.0f;
        Heart2(cx0, cy0, 4.5f, Color{ 30, 22, 44, 110 });
        if (fill > 0.05f) Heart2(cx0, cy0 - (i == (int)(gJoy * 5.0f) ? 1.5f * gJoyKick : 0.0f), (4.5f + 0.8f * gScene.beat) * fill, Color{ 255, 130, 160, 255 });
    }

    // The catnip gauge under the hearts; full, it drains over the eight bars of double points.
    if (!gTutorial && gState != ST_RESULTS) {
        const bool on = CatnipOn(t);
        const float fill = on ? (float)std::clamp((gCatnipUntil - t) / std::max(1.0, gCatnipUntil - (t - (gScene.time - gCatnipStart))), 0.0, 1.0) : gCatnip;
        const int gx = 10, gy = 48, gw = 66;
        DrawRectangle(gx, gy, gw, 5, Color{ 30, 22, 44, 110 });
        DrawRectangle(gx, gy, (int)(gw * fill), 5, on ? Color{ 255, 150, 200, 255 } : Color{ 150, 220, 140, 255 });
        if (on) Text("x2", gx + gw + 6, gy - 3, 10, Color{ 255, 190, 220, 255 }, 0);
        else if (gCatnip > 0.85f) Text("!", gx + gw + 6, gy - 3, 10, Color{ 190, 255, 180, (unsigned char)(150 + 100 * gScene.beat) }, 0);
    }
    if (gScene.time - gCatnipStart < 2.0f) {
        const float age = gScene.time - gCatnipStart, fade = std::clamp((2.0f - age) / 0.5f, 0.0f, 1.0f);
        static const Color kPinks[3] = { { 255, 190, 220, 255 }, { 255, 240, 170, 255 }, { 200, 240, 255, 255 } };
        Text("CATNIP TIME!  x2", cx, 70 - (int)(10.0f * std::max(0.0f, 1.0f - age * 6.0f)), 20, Fade(kPinks[(int)(age * 10.0f) % 3], fade));
    }

    // Streak milestones get a banner.
    if (gMilestoneAge < 1.6f) {
        const char* word = gMilestone >= 100 ? "MEOWGNIFICENT!" : gMilestone >= 50 ? "PAWSOME!" : gMilestone >= 25 ? "LOVELY!" : "CUTE!";
        static const Color kCheer[3] = { { 255, 214, 230, 255 }, { 255, 240, 170, 255 }, { 200, 232, 255, 255 } };
        const float in = std::min(1.0f, gMilestoneAge * 6.0f), out = std::clamp((1.6f - gMilestoneAge) / 0.4f, 0.0f, 1.0f);
        Text(TextFormat(L("x%d  %s"), gMilestone, word), cx, 44 - (int)(8.0f * sinf(in * kPi)), 20, Fade(kCheer[(int)(gMilestoneAge * 8.0f) % 3], out));
    }
    if (gTutorial) {
        const char* kTeach[kTutorialParts] = { TextFormat(L("Logs: press %s to hop over them"), ActionKey(0)), TextFormat(L("Yarn balls: press %s to bat them"), ActionKey(1)),
                                               TextFormat(L("Butterflies: press %s to swat at them"), ActionKey(2)), TextFormat(L("Bells: press %s to ring them"), ActionKey(3)),
                                               L("Now all four together!"), TextFormat(L("Long yarn: press %s and keep it down to the end"), ActionKey(1)) };
        const int part = t < TutorialPartStart(0) ? -1 : (int)((t - TutorialPartStart(0)) / (kTutorialBeats * TutorialBeat()));
        std::string line = part < 0 ? L("Things come along the path in time with the music") : part >= kTutorialParts ? L("That is all there is to it. Enjoy the walk!") : kTeach[part];
        if (t < gTutorialAgainUntil) line = L("Once more.  ") + line;
        const bool icon = part >= 0 && part != 4 && part < kTutorialParts;
        const int w = MeasureText(line.c_str(), 10) + (icon ? 40 : 20), y = 56;
        Card(cx - w / 2, y, w, 20, kPaper, kLine);
        if (icon) ActionIcon(part == 5 ? (int)ACT_BAT : part, cx - w / 2 + 14, y + 10);
        Text(line.c_str(), cx + (icon ? 10 : 0), y + 5, 10, kCocoa, 1, false);
    }
    if (gPaws && gState == ST_PLAYING && gCfg.pawsPlayed < 3) {   // all there is to know, for the first few songs: the keys at the start, the mouse the first time it comes
        const int n = (int)gChart->time.size();
        int visit = 0;
        while (visit < n && gPawNext[visit] < 0) visit++;
        int end = visit;
        while (end < n && gPawNext[end] >= 0) end = gPawNext[end];
        std::string line;
        if (t < 3.5) line = TextFormat(L("Left paw: %s     Right paw: %s"), ActionKey(ACT_BAT), ActionKey(ACT_SWAT));
        else if (visit < n && end < n && t > gChart->time[visit] - 1.8 && t < gChart->time[end] + 0.4) line = L("The mouse comes back to the other paw, on the beat!");
        if (!line.empty()) {
            const int w = MeasureText(line.c_str(), 10) + 20;
            Card(cx - w / 2, gVH - 60, w, 18, kPaper, kLine);   // by the keys, clear of the mouse's flight and the banners
            Text(line.c_str(), cx, gVH - 56, 10, kCocoa, 1, false);
        }
    }
    if (gSegStart.size() > 1) {   // a long walk names each song as it begins
        int k = 0;
        while (k + 1 < (int)gSegStart.size() && t >= gSegStart[k + 1] - 0.5) k++;
        const double since = t - gSegStart[k];
        if (since > -0.5 && since < 4.5) {
            const float fade = (float)std::clamp(std::min(since + 0.5, 4.5 - since) / 0.5, 0.0, 1.0);
            const std::string line = Fit(TextFormat(L("%d of %d:  %s"), k + 1, (int)gSegStart.size(), gSegName[k].c_str()), 10, gVW - 80);
            const int w = MeasureText(line.c_str(), 10) + 20;
            Card(cx - w / 2, 44, w, 18, Fade(kPaper, fade), Fade(kLine, fade));
            Text(line.c_str(), cx, 48, 10, Fade(kCocoa, fade), 1, false);
        }
    }
    if (gPractice && gPracticePart < (int)gParts.size()) {
        std::string line = TextFormat(L("Practice  -  part %d of %d  -  %d%% speed"), gPracticePart + 1, (int)gParts.size(), (int)lroundf(kPracticeRate[gPracticeSpeed] * 100.0f));
        if (gPracticeRuns > 0) line += TextFormat(L("  -  last run %.0f%%"), gPracticeLast * 100.0f);
        const int w = MeasureText(line.c_str(), 10) + 20;
        Card(cx - w / 2, 24, w, 18, kPaper, kLine);
        Text(line.c_str(), cx, 28, 10, kCocoa, 1, false);
        if (gScene.time - gPracticeShown < 2.2f) {
            const float age = gScene.time - gPracticeShown, fade = std::clamp((2.2f - age) / 0.4f, 0.0f, 1.0f);
            const float best = gPracticeBest[gPracticePart];
            Text(TextFormat(L("Run %d: %.0f%%%s"), gPracticeRuns, gPracticeLast * 100.0f, gPracticeLast >= best && gPracticeRuns > 1 ? L("  -  your best yet!") : ""), cx,
                 56 - (int)(6.0f * std::max(0.0f, 1.0f - age * 5.0f)), 20, Fade(Color{ 255, 240, 170, 255 }, fade));
        }
    }
    Text(TextFormat(L("%.1f%%"), Accuracy() * 100.0f), gVW - 10, 8, 10, kInk, 2);
    if (gCombo >= 3) Text(TextFormat(L("x%d"), gCombo), gVW - 10, 22, gComboPop > 0.3f ? 20 : 10, kInk, 2);

    // High contrast: a clear badge over everything that is coming, its shape in dark ink on white.
    if (gCfg.contrast && gChart && gState == ST_PLAYING) {
        const int total = (int)gChart->time.size();
        for (int i = gHead; i < total; i++) {
            if (gNoteState[i]) continue;
            if (gPaws ? PawBeyond(i, 0.3f) : NotePosition(i).x > gViewCentre + gViewHalf + 0.5f) break;
            if (gPaws && !PawInPlay(i)) continue;
            Vector3 at = NotePosition(i);
            at.y += gNoteAction[i] == ACT_RING ? 1.0f : 0.45f;
            const Vector2 p = GetWorldToScreenEx(at, gCamera, gVW, gVH);
            const int x = (int)p.x, y = (int)p.y - 22;
            Card(x - 11, y - 11, 22, 22, kCream, Color{ 20, 16, 24, 255 }, false);
            DrawRectangleLines(x - 12, y - 12, 24, 24, Color{ 20, 16, 24, 255 });
            ActionIcon(gNoteAction[i], x, y, true);
            Text(ActionKey(gNoteAction[i]), x, y + 14, 10, kCream, 1, true);
        }
    }
    // Key hints above the next objects.
    if ((gCfg.hints || gTutorial) && !gCfg.contrast && gChart && gState == ST_PLAYING) {
        const int total = (int)gChart->time.size();
        for (int i = gHead; i < total; i++) {
            if (gNoteState[i]) continue;
            if (gPaws ? PawBeyond(i, 0.3f) : NotePosition(i).x > gViewCentre + gViewHalf + 0.5f) break;
            if (gPaws && !PawInPlay(i)) continue;
            Vector3 at = NotePosition(i);
            at.y += gNoteAction[i] == ACT_RING ? 1.0f : 0.45f;
            const Vector2 p = GetWorldToScreenEx(at, gCamera, gVW, gVH);
            const int x = (int)p.x, y = (int)p.y - 14;
            DrawRectangle(x - 6, y - 1, 12, 12, kShade);
            DrawRectangleLines(x - 6, y - 1, 12, 12, ToColor(kActionColor[gNoteAction[i]]));
            Text(ActionKey(gNoteAction[i]), x + 1, y + 1, 10, kInk, 1, false);
            if (HoldOf(i) > 0.0f) Text("hold", x + 1, y - 12, 10, kInk, 1);
        }
    }
    if (gHoldNote >= 0 && gState == ST_PLAYING) {
        const Vector2 p = GetWorldToScreenEx(Vector3{ gScene.worldX + 0.3f, PathHeight(gScene.worldX) + 2.0f, 0 }, gCamera, gVW, gVH);
        Text("keep holding", (int)p.x, (int)p.y, 10, Color{ 255, 214, 230, 255 });
    }

    // Key legend along the bottom; a key lights up while it is held.
    const int first = gPaws ? (int)ACT_BAT : 0, actions = gPaws ? 2 : gTutorial ? 4 : kActionCount[gCfg.diff], slot = 46, y = gVH - 26;
    for (int a = first; a < first + actions; a++) {
        const int x = cx - actions * slot / 2 + (a - first) * slot;
        const float g = gScene.glow[a];
        const int sink = g > 0.5f ? 2 : 0;   // a pressed key sinks and fills with its colour
        DrawRectangle(x + 2, y + sink, slot - 4, 20, ColorLerp(Color{ 30, 22, 44, (unsigned char)(150 + 60 * g) }, ToColor(kActionColor[a], 0.9f), 0.55f * g));
        DrawRectangleLines(x + 2, y + sink, slot - 4, 20, ToColor(Mix(kActionColor[a], Vector3{ 1, 1, 1 }, 0.5f * g), 0.45f + 0.55f * g));
        if (!sink) DrawRectangle(x + 3, y + 20, slot - 6, 2, Color{ 30, 22, 44, 120 });
        ActionIcon(a, x + 14, y + 10 + sink);
        Text(ActionKey(a), x + 32, y + 5 + sink, 10, kInk, 1, false);
    }

    if (gJudgeKind >= 0 && gJudgeAge < 0.5f) {
        static const char* kNames[4] = { "PURRFECT", "NICE", "OK", "MISS" };
        static const Color kColors[4] = { { 255, 236, 150, 255 }, { 170, 236, 255, 255 }, { 190, 255, 200, 255 }, { 255, 160, 170, 255 } };
        // With two paws the word goes under the cushion: over the cat is where the mouse flies.
        Vector2 p = GetWorldToScreenEx(gPaws ? Vector3{ gScene.worldX, PathHeight(gScene.worldX) + 0.02f, 0.9f } : Vector3{ gScene.worldX + 0.3f, PathHeight(gScene.worldX) + 2.3f, 0 }, gCamera, gVW, gVH);
        const float k = gJudgeAge / 0.5f;
        if (gPaws) p.y += 14 * k;   // and stays put
        const int size = (gJudgeKind == J_PERFECT && gJudgeAge < 0.18f) || (gPaws && gJudgeKind == J_MISS) ? 20 : 10;   // a perfect pops big for a moment
        const float bounce = gJudgeKind == J_PERFECT ? 6.0f * expf(-gJudgeAge * 18.0f) : 0.0f;
        if (gPaws && gRallyAge < 0.7f && gJudgeKind != J_MISS) {   // a whole rally says so, instead
            const float pop = 6.0f * expf(-gRallyAge * 14.0f), fade = std::clamp((0.7f - gRallyAge) / 0.25f, 0.0f, 1.0f);
            Text(TextFormat(L("RALLY x%d!"), gRallyShown), (int)p.x, (int)(p.y - 14 * k - pop) - 5, 20, Fade(Color{ 170, 255, 206, 255 }, fade));
        } else
        Text(kNames[gJudgeKind], (int)p.x, (int)(p.y - 14 * k - bounce) - (size - 10) / 2, size, Fade(kColors[gJudgeKind], 1.0f - k * k));
        if (gJudgeKind != J_PERFECT && gJudgeKind != J_MISS && !(gPaws && gRallyAge < 0.7f))   // and which way it was off
            Text(gLastError > 0.0f ? "early" : "late", (int)p.x, (int)(p.y - 14 * k) + 11, 10, Fade(Color{ 255, 246, 230, 255 }, 0.8f * (1.0f - k * k)));
    }
    // The hit meter: where the last few hits landed, early to the left and late
    // to the right of the middle, fading as they age.
    if ((!gCfg.watch || gSimHuman) && gState == ST_PLAYING) {
        const int mw = 120, mx = cx - mw / 2, my = gVH - 36;
        const float scale = (mw / 2) / (float)kGood;
        DrawRectangle(mx, my, mw, 3, Color{ 30, 22, 44, 120 });
        DrawRectangle(cx - (int)(kGreat * scale), my, (int)(2 * kGreat * scale), 3, Color{ 120, 190, 240, 150 });
        DrawRectangle(cx - (int)(kPerfect * scale), my, (int)(2 * kPerfect * scale), 3, Color{ 255, 220, 120, 200 });
        DrawRectangle(cx, my - 3, 1, 9, kInk);
        for (const HitMark& m : gHitMarks) {
            const float age = gScene.time - m.at;
            if (age > 3.0f) continue;
            const int x = cx - (int)lroundf(std::clamp(m.error, -(float)kGood, (float)kGood) * scale);
            DrawRectangle(x, my - 4, 2, 11, Fade(kInk, 0.9f * (1.0f - age / 3.0f)));
        }
    }
    if (gCfg.watch) Text("WATCH MODE", cx, gPractice ? 46 : 24, 10, kSoft);
}

static void DrawPause()
{
    const int cx = gVW / 2;
    int left, top;
    Panel(190, 150, left, top);
    Text(gPractice ? "Practice paused" : "Paused", cx, top + 14, 20, kCocoa, 1, false);
    if (Button(cx - 65, top + 48, 130, 26, "Resume", 1) || Key(KEY_ESCAPE) || Key(KEY_ENTER)) {
        gCountdown = 3.0f;
        gState = ST_COUNTDOWN;
    } else if (Button(cx - 65, top + 82, 130, 20, gPractice ? "Start the part again" : "Restart") || Key(KEY_R)) {
        StartGame();
    } else if (Button(cx - 65, top + 108, 130, 20, gPractice ? "Back to the results" : "Quit to menu") || Key(KEY_Q)) {
        if (gPractice) EndPractice();
        else gState = ST_SONGS;
    }
}

static const Color kJudgeColour[4] = { { 236, 170, 40, 255 }, { 80, 160, 220, 255 }, { 96, 178, 120, 255 }, { 204, 96, 116, 255 } };

static std::string Clock(double seconds)
{
    const int s = std::max(0, (int)seconds);
    return TextFormat(L("%d:%02d"), s / 60, s % 60);
}

// The middle of the hits' timing, in ms; positive = late. Returns how many hits it is based on.
static int TypicalLateness(int& lateMs)
{
    std::vector<float> late;
    for (size_t i = 0; i < gNoteError.size(); i++)
        if (gNoteState[i] >= 1 && gNoteState[i] <= 3 && !std::isnan(gNoteError[i])) late.push_back(-gNoteError[i]);
    lateMs = 0;
    if (late.empty()) return 0;
    std::nth_element(late.begin(), late.begin() + late.size() / 2, late.end());
    lateMs = (int)lroundf(late[late.size() / 2] * 1000.0f);
    return (int)late.size();
}

// Page two of the results: a dot for every note, early above and late below,
// the song in parts coloured by how each went, and practice.
static void DrawTiming(int left, int top, int pw)
{
    const int cx = left + pw / 2, x0 = left + 16, inner = pw - 32;
    Text("How the timing went", cx, top + 12, 20, kCocoa, 1, false);
    if (gParts.empty() || !gChart) return;
    gPracticePart = std::clamp(gPracticePart, 0, (int)gParts.size() - 1);
    const double duration = std::max(1.0, gSong.duration);
    auto xOf = [&](double t) { return x0 + 2 + (int)((inner - 4) * std::clamp(t / duration, 0.0, 1.0)); };

    // The graph.
    const int gy = top + 38, gh = 74, mid = gy + gh / 2;
    Card(x0, gy, inner, gh, kCream, kLine, false);
    const float scale = (gh / 2 - 4) / (float)kGood;
    const Part& sel = gParts[gPracticePart];
    DrawRectangle(xOf(sel.from), gy + 1, std::max(2, xOf(sel.to) - xOf(sel.from)), gh - 2, Color{ 252, 204, 150, 70 });
    DrawRectangle(x0 + 1, mid - (int)(kPerfect * scale), inner - 2, (int)(2 * kPerfect * scale), Color{ 255, 236, 150, 60 });
    for (size_t k = 1; k < gParts.size(); k++) DrawRectangle(xOf(gParts[k].from), gy + 1, 1, gh - 2, Color{ 206, 172, 148, 90 });
    DrawRectangle(x0 + 1, mid, inner - 2, 1, kLine);
    const Chart& c = *gChart;
    for (size_t i = 0; i < c.time.size() && i < gNoteState.size(); i++) {
        const int st = gNoteState[i], x = xOf(c.time[i]);
        if (st >= 1 && st <= 3 && !std::isnan(gNoteError[i])) {
            const int y = mid - (int)lroundf(std::clamp(gNoteError[i], -(float)kGood, (float)kGood) * scale);
            DrawRectangle(x, y - 1, 2, 2, kJudgeColour[st - 1]);
        } else if (st == 4) {
            DrawRectangle(x, gy + gh - 6, 1, 4, kJudgeColour[3]);
        }
    }
    Text("early", x0 + 5, gy + 3, 10, kCocoaSoft, 0, false);
    Text("late", x0 + 5, gy + gh - 13, 10, kCocoaSoft, 0, false);
    Text("purrfect", x0 + inner - 5, mid - 13, 10, Color{ 196, 140, 40, 200 }, 2, false);
    const Rectangle graph = { (float)x0, (float)gy, (float)inner, (float)gh };

    // Early or late on the whole, and a way to fix it if it is the sound arriving late.
    int lateMs = 0;
    const int hits = TypicalLateness(lateMs);
    static int applied = 0;          // the shift last applied from this page, so it is not applied twice
    static float appliedFor = -1.0f;
    if (appliedFor != gEarn.at) { appliedFor = gEarn.at; applied = 0; }
    const int ty = gy + gh + 6;
    if (gCfg.watch && !gSimHuman) {
        Text("watch mode: the cat is always on time", cx, ty + 4, 10, kCocoaSoft, 1, false);
    } else if (hits < 12) {
        Text("not enough hits to say much about timing", cx, ty + 4, 10, kCocoaSoft, 1, false);
    } else if (applied) {
        Text(TextFormat(L("offset shifted by %+d ms; it is %+d ms now"), applied, gCfg.offsetMs), cx, ty + 4, 10, kCocoa, 1, false);
    } else if (std::abs(lateMs) < 8) {
        Text(TextFormat(L("right on time on the whole (%+d ms)"), lateMs), cx, ty + 4, 10, kCocoa, 1, false);
    } else {
        Text(TextFormat(L("%d ms %s on the whole"), std::abs(lateMs), lateMs > 0 ? L("late") : L("early")), x0, ty + 4, 10, kCocoa, 0, false);
        if (Button(x0 + inner - 110, ty, 110, 18, TextFormat(L("shift offset %+d"), lateMs))) {
            applied = lateMs;
            gCfg.offsetMs = std::clamp(gCfg.offsetMs + lateMs, -300, 300);
            SaveSettings();
        }
    }

    // The song in parts.
    const int py = ty + 28, phh = 20;
    for (size_t k = 0; k < gParts.size(); k++) {
        const Part& part = gParts[k];
        const int a = xOf(part.from), b = xOf(part.to), w = std::max(3, b - a - 1);
        const float acc = PartAccuracy(part);
        const Color fill = Fade(kRankColour[RankOf(acc)], 0.75f);
        const bool chosen = (int)k == gPracticePart;
        const Rectangle r = { (float)a, (float)py, (float)w, (float)phh };
        const bool hot = CheckCollisionPointRec(Mouse(), r);
        Card(a, py - (hot ? 1 : 0), w, phh, fill, chosen ? kCocoa : kLine, false);
        if (chosen) DrawRectangleLines(a - 1, py - 1 - (hot ? 1 : 0), w + 2, phh + 2, kCocoa);
        if (w >= 26) Text(TextFormat(L("%d"), (int)lroundf(acc * 100.0f)), a + w / 2, py + 5 - (hot ? 1 : 0), 10, kCream, 1, false);
        if (hot && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && gState == gFrameState && !chosen) { gPracticePart = (int)k; PlaySfx(SFX_CLICK, (float)k); }
    }
    if (CheckCollisionPointRec(Mouse(), graph) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && gState == gFrameState) {
        const double at = (Mouse().x - x0 - 2) / (double)(inner - 4) * duration;
        for (size_t k = 0; k < gParts.size(); k++) if (at >= gParts[k].from && at < gParts[k].to) gPracticePart = (int)k;
    }
    if (Key(KEY_LEFT) && gPracticePart > 0) { gPracticePart--; PlaySfx(SFX_CLICK, (float)gPracticePart); }
    if (Key(KEY_RIGHT) && gPracticePart + 1 < (int)gParts.size()) { gPracticePart++; PlaySfx(SFX_CLICK, (float)gPracticePart); }

    int misses = 0;
    const float acc = PartAccuracy(sel, &misses);
    std::string line = TextFormat(L("Part %d of %d  -  %s-%s  -  %.0f%%  -  %d %s"), gPracticePart + 1, (int)gParts.size(), Clock(sel.from).c_str(), Clock(sel.to).c_str(),
                                  acc * 100.0f, misses, misses == 1 ? L("miss") : L("misses"));
    if (gPracticePart < (int)gPracticeBest.size() && gPracticeBest[gPracticePart] >= 0.0f) line += TextFormat(L("  -  practised %.0f%%"), gPracticeBest[gPracticePart] * 100.0f);
    Text(Fit(line, 10, inner).c_str(), cx, py + phh + 7, 10, kCocoa, 1, false);

    // Practice.
    static const char* kSpeed[3] = { "100%", "75%", "50%" };
    const int sy = py + phh + 26;
    Text("Speed", x0, sy + 4, 10, kCocoa, 0, false);
    Choice(x0 + inner, sy, kSpeed, 3, gPracticeSpeed, 52);
    if (Key(KEY_DOWN)) gPracticeSpeed = std::min(2, gPracticeSpeed + 1);
    if (Key(KEY_UP)) gPracticeSpeed = std::max(0, gPracticeSpeed - 1);
    if (gPracticeSpeed > 0) Text("slower plays the song lower, like a slow tape", cx, sy + 22, 10, kCocoaSoft, 1, false);

    if (Button(cx - 70, top + 240, 140, 24, "Practise this part", 1) || Key(KEY_ENTER)) {
        StartPractice();
    } else if (Button(cx - 70, top + 272, 140, 18, "Back") || Key(KEY_ESCAPE)) {
        gResultsPage = 0;
    }
}

static void DrawResults()
{
    int left, top;
    const int pw = 300, ph = 302;
    Panel(pw, ph, left, top, true);
    const int cx = left + pw / 2;
    if (gResultsPage == 1) { DrawTiming(left, top, pw); return; }

    const float acc = Accuracy();
    const int rank = RankOf(acc);
    static const char* kWords[5] = { "A purrfect evening", "A lovely walk", "A nice stroll", "A sleepy stroll", "More of a nap" };
    for (int ox = -2; ox <= 2; ox++)
        for (int oy = -2; oy <= 3; oy++)
            if (ox || oy) DrawText(kRankLetter[rank], cx - MeasureText(kRankLetter[rank], 50) / 2 + ox, top + 12 + oy, 50, kCocoa);
    Text(kRankLetter[rank], cx, top + 12, 50, kRankColour[rank], 1, false);
    if (gNewBest) {
        Card(left + pw - 82, top + 12, 68, 18, kCoral, kCoralLine, false);
        Text("new best!", left + pw - 48, top + 16, 10, kCream, 1, false);
    }
    Text(L(kWords[rank]), cx, top + 66, 10, kCocoa, 1, false);
    Text(Fit(gPaws ? std::string(L(gSongName.c_str())) + "  -  " + L("Two Paws") : gSongName, 10, pw - 32).c_str(), cx, top + 80, 10, kCocoaSoft, 1, false);
    Text(TextFormat(L("%d"), gScore), cx, top + 98, 20, kCocoa, 1, false);
    Text(gHoldsTotal > 0 ? TextFormat(L("%.1f%% in time  -  streak %d  -  long yarn %d/%d"), acc * 100.0f, gMaxCombo, gHoldsDone, gHoldsTotal)
                         : TextFormat(L("%.1f%% in time  -  best streak %d"), acc * 100.0f, gMaxCombo),
         cx, top + 124, 10, kCocoa, 1, false);

    static const char* kLabel[4] = { "Purrfect", "Nice", "Ok", "Miss" };
    const int colW = (pw - 32) / 4;
    for (int i = 0; i < 4; i++) {
        const int x = left + 16 + colW * i + colW / 2;
        Text(TextFormat(L("%d"), gCount[i]), x, top + 146, 10, kCocoa, 1, false);
        Text(kLabel[i], x, top + 159, 10, kCocoaSoft, 1, false);
    }

    // What the walk paid. The bar and the fish count up, and the bar rolls over when a level is reached.
    if (gEarn.counted) {
        const float k = std::clamp((gScene.time - gEarn.at - 0.5f) / 1.4f, 0.0f, 1.0f), ease = 1.0f - (1.0f - k) * (1.0f - k);
        int into, span;
        const int level = LevelOf(gEarn.xpBefore + (int)lroundf(gEarn.xp * ease), &into, &span);
        static int shownLevel = 0;
        static float shownFor = -1.0f;
        if (shownFor != gEarn.at) { shownFor = gEarn.at; shownLevel = gEarn.levelBefore; }
        if (level > shownLevel) {   // the moment the bar rolls over
            shownLevel = level;
            PlaySfx(SFX_MILESTONE, 0.0f, 0.8f);
            CatDo(ACT_HOP);
        }
        Text(TextFormat(L("Level %d"), level), left + 16, top + 178, 10, kCocoa, 0, false);
        LevelBar(left + 70, top + 180, pw - 70 - 76, (float)into / span);
        Text(TextFormat(L("+%d xp"), gEarn.xp), left + pw - 16, top + 178, 10, kCocoaSoft, 2, false);
        Text(gEarn.lessonFish ? TextFormat(L("Fish  (%d for learning to play)"), gEarn.lessonFish) : TextFormat(L("Fish  (you have %d)"), gProgress.fish), left + 16, top + 195, 10,
             kCocoa, 0, false);
        FishAmount((int)lroundf(gEarn.fish * ease), left + pw - 16, top + 195, kCocoa, true);

        if (gEarn.levelAfter > gEarn.levelBefore && level >= gEarn.levelAfter) {
            std::string line = TextFormat(L("Level %d!  +%d fish"), gEarn.levelAfter, gEarn.levelFish);
            if (!gNewUnlocks.empty()) {
                line += std::string(L("  -  new: ")) + L(kItems[gNewUnlocks[0]].name);
                if (gNewUnlocks.size() > 1) line += TextFormat(L(" +%d"), (int)gNewUnlocks.size() - 1);
            }
            line = Fit(line, 10, pw - 62);
            const int w = MeasureText(line.c_str(), 10) + 34;
            Card(cx - w / 2, top + 212, w, 20, kPeach, kPeachLine, false);
            Paw2((float)(cx - w / 2 + 12), (float)top + 223, 4.5f, kCoral);
            Text(line.c_str(), cx + 8, top + 217, 10, kCocoa, 1, false);
        } else if (gEarn.goals > 0 && gEarn.levelAfter == gEarn.levelBefore) {
            const bool all = (gDaily.done & 8) != 0;
            std::string line = all ? TextFormat(L("all of today's goals done!  +%d fish"), gEarn.goalFish)
                                   : TextFormat(L(gEarn.goals > 1 ? "%d goals done  +%d fish" : "goal done  +%d fish"), gEarn.goals > 1 ? gEarn.goals : gEarn.goalFish, gEarn.goalFish);
            const int w = MeasureText(line.c_str(), 10) + 34;
            Card(cx - w / 2, top + 212, w, 20, kPeach, kPeachLine, false);
            Paw2((float)(cx - w / 2 + 12), (float)top + 223, 4.5f, kCoral);
            Text(line.c_str(), cx + 8, top + 217, 10, kCocoa, 1, false);
        } else if (gEarn.newStamps > 0 && gEarn.newCard >= 0) {
            const char* place = L(kVariantName[gEarn.newCard / 3][gEarn.newCard % 3]);
            std::string line = gEarn.newStamp == 0 ? TextFormat(L("a postcard from the %s!"), place)
                             : gEarn.newStamp == 1 ? TextFormat(L("a night stamp for the %s"), place) : TextFormat(L("a no-miss stamp for the %s"), place);
            if (gEarn.newStamps > 1) line += TextFormat(L("  +%d more"), gEarn.newStamps - 1);
            const int w = MeasureText(line.c_str(), 10) + 34;
            Card(cx - w / 2, top + 212, w, 20, Color{ 214, 236, 244, 255 }, Color{ 120, 170, 196, 255 }, false);
            Paw2((float)(cx - w / 2 + 12), (float)top + 223, 4.5f, Color{ 96, 150, 190, 255 });
            Text(line.c_str(), cx + 8, top + 217, 10, kCocoa, 1, false);
        } else if (gEarn.levelAfter == gEarn.levelBefore) {
            const int next = NextLevelReward(gEarn.levelAfter);
            const char* line = next >= 0 ? TextFormat(L("next reward: %s at level %d"), L(kItems[next].name), kItems[next].amount)
                                         : TextFormat(L("level %d pays %d fish"), gEarn.levelAfter + 1, LevelFish(gEarn.levelAfter + 1));
            Text(line, cx, top + 217, 10, kCocoaSoft, 1, false);
        }
    } else {
        Text("watch mode earns no fish or experience", cx, top + 195, 10, kCocoaSoft, 1, false);
    }

    if (Button(cx - 70, top + 240, 140, 24, gCfg.watch ? "Watch again" : "Walk again", 1) || Key(KEY_ENTER) || Key(KEY_R)) {
        gPractice = false;
        StartGame();
    } else if (!gTutorial && (Button(cx - 70, top + 272, 68, 18, "Timing") || Key(KEY_T))) {
        // Open on the part that went worst.
        gResultsPage = 1;
        float worst = 2.0f;
        for (size_t k = 0; k < gParts.size(); k++) {
            const float acc = PartAccuracy(gParts[k]);
            if (acc < worst) { worst = acc; gPracticePart = (int)k; }
        }
    } else if (Button(gTutorial ? cx - 70 : cx + 2, top + 272, gTutorial ? 140 : 68, 18, gTutorial ? "Back to your songs" : "Back") || Key(KEY_ESCAPE)) {
        gState = ST_SONGS;
    }
}

static void Equip(int slot, int n)
{
    int* field[SLOT_COUNT] = { &gCfg.cat, &gCfg.hat, &gCfg.neck, &gCfg.back };
    *field[slot] = n;
    ShowEquipped();
    CatDo(ACT_HOP);   // a little hop to show it off
    PlaySfx(SFX_TWINKLE, 0.0f, 0.8f);
}

// The wardrobe: the camera comes in close on the cat, and a panel lists the
// cats and everything they can wear. Things that are not owned yet show their
// price in fish or the level that brings them, and selecting one tries it on.
static void DrawWardrobe()
{
    int left, top;
    const int pw = 300, ph = 306;
    Panel(pw, ph, left, top, true);
    const int x0 = left + 12, inner = pw - 24;
    const int equipped[SLOT_COUNT] = { gCfg.cat, gCfg.hat, gCfg.neck, gCfg.back };

    Paw2((float)left + 19, (float)top + 20, 6, kCoral);
    Text("Wardrobe", left + 32, top + 9, 20, kCocoa, 0, false);
    FishAmount(gProgress.fish, left + pw - 14, top + 14, kCocoa);

    static const char* kTabs[SLOT_COUNT] = { "Cat", "Hat", "Neck", "Back" };
    const int tw = (inner - 9) / 4;
    for (int i = 0; i < SLOT_COUNT; i++)
        if (Button(x0 + i * (tw + 3), top + 36, tw, 20, kTabs[i], gWardrobeTab == i ? 2 : 0)) { gWardrobeTab = i; gWardrobeSel = -1; }
    if (Key(KEY_RIGHT)) { gWardrobeTab = (gWardrobeTab + 1) % SLOT_COUNT; gWardrobeSel = -1; }
    if (Key(KEY_LEFT)) { gWardrobeTab = (gWardrobeTab + SLOT_COUNT - 1) % SLOT_COUNT; gWardrobeSel = -1; }

    const int count = SlotSize(gWardrobeTab), rowH = 19, listY = top + 62, level = LevelOf(gProgress.xp);
    if (gWardrobeSel < 0 || gWardrobeSel >= count) gWardrobeSel = equipped[gWardrobeTab];
    if (Key(KEY_DOWN)) gWardrobeSel = std::min(count - 1, gWardrobeSel + 1);
    if (Key(KEY_UP)) gWardrobeSel = std::max(0, gWardrobeSel - 1);

    int pick = Key(KEY_ENTER) || Key(KEY_SPACE) ? gWardrobeSel : -1;
    for (int n = 0; n < count; n++) {
        const int index = ItemIndex(gWardrobeTab, n), y = listY + n * rowH;
        const Item& it = kItems[index];
        const bool open = Unlocked(index), worn = equipped[gWardrobeTab] == n;
        const bool hot = CheckCollisionPointRec(Mouse(), Rectangle{ (float)x0, (float)y, (float)inner, (float)(rowH - 2) });
        if (worn) Card(x0, y, inner, rowH - 2, kPeach, kPeachLine, false);
        else if (hot || n == gWardrobeSel) Card(x0, y, inner, rowH - 2, kPaperDeep, n == gWardrobeSel ? kPeachLine : kLine, false);

        if (worn) Paw2((float)x0 + 10, (float)y + 9, 4.5f, kCoral);
        else if (open) Poly2((float)x0 + 10, (float)y + 8, 3.0f, 3.0f, 8, 0, Fade(kLine, 0.9f));
        else Lock2(x0 + 7, y + 3, kCocoaSoft);

        const char* note = gWardrobeTab == SLOT_CAT ? kCats[n].note : nullptr;
        Text(it.name, x0 + 22, y + 4, 10, open ? kCocoa : kCocoaSoft, 0, false);
        if (!open && it.how == HOW_BUY) {
            FishAmount(it.amount, x0 + inner - 6, y + 4, gProgress.fish >= it.amount ? kCocoa : kCocoaSoft);
        } else if (!open) {
            Text(TextFormat(L("level %d"), it.amount), x0 + inner - 6, y + 4, 10, kCocoaSoft, 2, false);
        } else if (it.how != HOW_FREE && !((gProgress.known >> index) & 1)) {
            Card(x0 + inner - 34, y + 2, 30, 13, kCoral, kCoralLine, false);
            Text("new", x0 + inner - 19, y + 3, 10, kCream, 1, false);
        } else if (note) {
            Text(note, x0 + inner - 6, y + 4, 10, kCocoaSoft, 2, false);
        }
        if (hot && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && gState == gFrameState) {
            gWardrobeSel = n;   // a click wears what is owned and tries on what is not
            if (open) pick = n;
            else PlaySfx(SFX_CLICK, 3.0f);
        }
    }

    // The selected thing, if it is not owned yet: what it takes, and a way to buy it.
    const int selIndex = ItemIndex(gWardrobeTab, gWardrobeSel);
    const Item& sel = kItems[selIndex];
    const bool locked = !Unlocked(selIndex);
    bool buy = false;
    if (locked && sel.how == HOW_BUY) {
        if (gProgress.fish >= sel.amount) {
            buy = Button(x0, top + ph - 30, 150, 22, TextFormat(L("Buy for %d fish"), sel.amount), 1) || pick == gWardrobeSel;
        } else {
            Text("trying it on", x0, top + ph - 34, 10, kCocoaSoft, 0, false);
            Text(TextFormat(L("%d more fish to go"), sel.amount - gProgress.fish), x0, top + ph - 21, 10, kCocoa, 0, false);
            if (pick == gWardrobeSel) PlaySfx(SFX_MISS, 0.0f, 0.7f);
        }
    } else if (locked) {
        Text("trying it on", x0, top + ph - 34, 10, kCocoaSoft, 0, false);
        Text(TextFormat(L("a reward for level %d  (you are %d)"), sel.amount, level), x0, top + ph - 21, 10, kCocoa, 0, false);
        if (pick == gWardrobeSel) PlaySfx(SFX_MISS, 0.0f, 0.7f);
    }
    if (buy && Buy(selIndex)) {
        PlaySfx(SFX_MILESTONE, 0.0f, 0.7f);
        Equip(gWardrobeTab, gWardrobeSel);
    } else if (pick >= 0 && !locked && equipped[gWardrobeTab] != pick) {
        Equip(gWardrobeTab, pick);
    }

    // The model wears what is equipped, except that a selected thing that is not owned is tried on.
    int want[SLOT_COUNT] = { gCfg.cat, gCfg.hat, gCfg.neck, gCfg.back };
    if (!Unlocked(selIndex)) want[gWardrobeTab] = gWardrobeSel;
    if (memcmp(want, gShown, sizeof(want)) != 0) ShowCat(want[SLOT_CAT], want[SLOT_HAT], want[SLOT_NECK], want[SLOT_BACK]);

    if (Button(left + pw - 14 - 90, top + ph - 30, 90, 22, "Done", 1) || Key(KEY_ESCAPE)) {
        for (int i = 0; i < kItemCount; i++)   // everything unlocked has now been seen
            if (Unlocked(i)) gProgress.known |= 1u << i;
        ShowEquipped();
        SaveProgress();
        SaveSettings();
        gState = ST_MENU;
    }
}

// The cat's room: pick what goes in each spot. Works like the wardrobe: what is
// not owned shows its price, and selecting it puts it in the room to look at.
static void DrawHome()
{
    // What the cat is up to, and the two things to do with it.
    {
        const char* name = kCats[gCfg.cat].name;
        const std::string line = TextFormat(L("%s is %s"), name, RoomCaption());
        const int w = MeasureText(line.c_str(), 10) + 20;
        Card(12, 12, w, 18, kPaper, kLine);
        Text(line.c_str(), 22, 16, 10, kCocoa, 0, false);
        if (Button(12, 36, 98, 18, TextFormat(L("Treat  %d fish"), kTreatPrice), gProgress.fish >= kTreatPrice ? 0 : 0) || Key(KEY_G)) GiveTreat();
        if (Button(114, 36, 60, 18, "Pet") || Key(KEY_P)) PetCat();
        // Clicking the cat itself pets it.
        const Vector2 at = GetWorldToScreenEx(Vector3{ gRoom.pos.x, gRoom.pos.y + 0.6f, gRoom.pos.z }, gCamera, gVW, gVH);
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && gState == gFrameState && Vector2Distance(Mouse(), at) < 34.0f) PetCat();
        if (gRoom.sleep > 0.7f) {   // little z's float up from a sleeping cat
            const Vector2 head = GetWorldToScreenEx(Vector3{ gRoom.pos.x + 0.3f, gRoom.pos.y + 0.9f, gRoom.pos.z + 0.2f }, gCamera, gVW, gVH);
            for (int i = 0; i < 3; i++) {
                const float k = fmodf(gScene.time * 0.5f + i / 3.0f, 1.0f);
                Text("z", (int)(head.x + 6 + k * 14 + 3 * sinf(k * 6 + i)), (int)(head.y - k * 30), 10, Fade(kInk, (1.0f - k) * gRoom.sleep));
            }
        }
    }

    int left, top;
    const int pw = 300, ph = 240;
    Panel(pw, ph, left, top, true);
    const int x0 = left + 12, inner = pw - 24;

    Paw2((float)left + 19, (float)top + 20, 6, kCoral);
    Text("Home", left + 32, top + 9, 20, kCocoa, 0, false);
    FishAmount(gProgress.fish, left + pw - 14, top + 14, kCocoa);

    static const char* kTabs[HOME_SLOTS] = { "Walls", "Rug", "Bed", "Plant", "Lamp", "Toys", "Art" };
    const int tw = (inner - 9) / 4;
    for (int i = 0; i < HOME_SLOTS; i++)
        if (Button(x0 + (i % 4) * (tw + 3), top + 36 + (i / 4) * 23, tw, 20, kTabs[i], gHomeTab == i ? 2 : 0)) { gHomeTab = i; gHomeSel = -1; }
    if (Key(KEY_RIGHT)) { gHomeTab = (gHomeTab + 1) % HOME_SLOTS; gHomeSel = -1; }
    if (Key(KEY_LEFT)) { gHomeTab = (gHomeTab + HOME_SLOTS - 1) % HOME_SLOTS; gHomeSel = -1; }

    const int rowH = 19, listY = top + 88, placed = gProgress.home[gHomeTab];
    if (gHomeSel < 0 || gHomeSel > 3) gHomeSel = placed;
    if (Key(KEY_DOWN)) gHomeSel = std::min(3, gHomeSel + 1);
    if (Key(KEY_UP)) gHomeSel = std::max(0, gHomeSel - 1);

    int pick = Key(KEY_ENTER) || Key(KEY_SPACE) ? gHomeSel : -1;
    for (int n = 0; n < 4; n++) {
        const Decor& d = kDecor[gHomeTab][n];
        const int y = listY + n * rowH;
        const bool owned = DecorOwned(gHomeTab, n), here = placed == n;
        const bool hot = CheckCollisionPointRec(Mouse(), Rectangle{ (float)x0, (float)y, (float)inner, (float)(rowH - 2) });
        if (here) Card(x0, y, inner, rowH - 2, kPeach, kPeachLine, false);
        else if (hot || n == gHomeSel) Card(x0, y, inner, rowH - 2, kPaperDeep, n == gHomeSel ? kPeachLine : kLine, false);
        if (here) Paw2((float)x0 + 10, (float)y + 9, 4.5f, kCoral);
        else if (owned) Poly2((float)x0 + 10, (float)y + 8, 3.0f, 3.0f, 8, 0, Fade(kLine, 0.9f));
        else Lock2(x0 + 7, y + 3, kCocoaSoft);
        Text(d.name, x0 + 22, y + 4, 10, owned ? kCocoa : kCocoaSoft, 0, false);
        if (!owned) FishAmount(d.price, x0 + inner - 6, y + 4, gProgress.fish >= d.price ? kCocoa : kCocoaSoft);
        if (hot && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && gState == gFrameState) {
            gHomeSel = n;
            if (owned) pick = n;
            else PlaySfx(SFX_CLICK, 3.0f);
        }
    }

    const Decor& sel = kDecor[gHomeTab][gHomeSel];
    const bool locked = !DecorOwned(gHomeTab, gHomeSel);
    bool buy = false;
    if (locked && gProgress.fish >= sel.price) {
        buy = Button(x0, top + ph - 30, 150, 22, TextFormat(L("Buy for %d fish"), sel.price), 1) || pick == gHomeSel;
    } else if (locked) {
        Text("having a look", x0, top + ph - 34, 10, kCocoaSoft, 0, false);
        Text(TextFormat(L("%d more fish to go"), sel.price - gProgress.fish), x0, top + ph - 21, 10, kCocoa, 0, false);
        if (pick == gHomeSel) PlaySfx(SFX_MISS, 0.0f, 0.7f);
    }
    if (buy && BuyDecor(gHomeTab, gHomeSel)) {
        gProgress.home[gHomeTab] = gHomeSel;
        PlaySfx(SFX_MILESTONE, 0.0f, 0.7f);
        CatDo(ACT_HOP);
    } else if (pick >= 0 && !locked && placed != pick) {
        gProgress.home[gHomeTab] = pick;
        PlaySfx(SFX_TWINKLE, 0.0f, 0.8f);
        CatDo(ACT_HOP);
    }

    // The room shows what is placed, except that a selected thing that is not owned is shown in its spot.
    int want[HOME_SLOTS];
    memcpy(want, gProgress.home, sizeof(want));
    if (!DecorOwned(gHomeTab, gHomeSel)) want[gHomeTab] = gHomeSel;
    if (memcmp(want, gHomeShown, sizeof(want)) != 0) BuildHome(want);

    if (Button(left + pw - 14 - 90, top + ph - 30, 90, 22, "Done", 1) || Key(KEY_ESCAPE)) {
        SaveProgress();
        gState = ST_MENU;
    }
}

// ---------------------------------------------------------------------------
// Audio calibration
// ---------------------------------------------------------------------------
// Sound takes a while to leave the computer, and how long depends on the
// device: a few milliseconds for wired headphones, a tenth of a second or more
// for Bluetooth. The player taps along to a tick by ear; how late the taps are
// compared with when each tick left the audio thread is the offset to use.

struct Calibration {
    int phase = 0;              // 0 explaining, 1 ticking and listening for taps, 2 result
    std::vector<float> late;    // for each accepted tap, seconds after the tick it belongs to
    float median = 0.0f, spread = 0.0f, pulse = 0.0f;
    int suggest = 0;
    bool enough = false;
};
static Calibration gCal;
static const int kCalSkip = 2, kCalTaps = 16;   // ticks to find the beat with, and taps to collect

static void CalTap(double when)
{
    const int count = gMetroCount.load();
    if (count <= kCalSkip) return;
    // Measured against the latest tick; a tap nearer the next or the previous one is counted for that one.
    double late = when - (gMetroTime[(count - 1) & 63].load() + kBaseLatency);
    if (late > kMetroPeriod / 2) late -= kMetroPeriod;
    if (late < -kMetroPeriod / 2) late += kMetroPeriod;
    if (std::fabs(late) > 0.28) return;
    gCal.late.push_back((float)late);
    gCal.pulse = 1.0f;
}

static void FinishCalibration()
{
    gMetroOn.store(false);
    std::vector<float> v = gCal.late;
    gCal.enough = v.size() >= 8;
    if (gCal.enough) {
        std::sort(v.begin(), v.end());
        gCal.median = v[v.size() / 2];
        for (float& x : v) x = std::fabs(x - gCal.median);
        std::sort(v.begin(), v.end());
        gCal.spread = v[v.size() / 2];   // median distance from the median: how steady the taps were
        gCal.suggest = std::clamp((int)lroundf(gCal.median * 1000.0f / 5.0f) * 5, -300, 300);
    }
    gCal.phase = 2;
}

static void StartCalibration()
{
    gCal = Calibration();
    gCal.phase = 1;
    gMetroCount.store(0);
    gMetroOn.store(true);
}

static void UpdateCalibration(float dt)
{
    gCal.pulse = std::max(0.0f, gCal.pulse - dt * 5.0f);
    LaneKeyEvent events[32];
    const int n = PlatformPollKeys(events, 32);
    if (n > 0) gRawKeys = true;
    gLaneInput = gCal.phase == 1;
    if (gCal.phase != 1) return;
    for (int i = 0; i < n; i++)
        if (events[i].down) CalTap(events[i].time);
    for (int a = 0; a < 4; a++)
        if (PadLanePressed(a)) CalTap(NowSeconds());
    if (!gRawKeys)
        for (int a = 0; a < 4; a++)
            if (IsKeyPressed(gCfg.keys[a]) || IsKeyPressed(kKeyB[a])) CalTap(NowSeconds());
    if ((int)gCal.late.size() >= kCalTaps || gMetroCount.load() > kCalSkip + kCalTaps + 6) FinishCalibration();
}

static void DrawCalibration()
{
    int left, top;
    const int pw = 330, ph = 192;
    Panel(pw, ph, left, top);
    const int cx = left + pw / 2;
    Gear2((float)left + 20, (float)top + 20, kCoral);
    Text("Audio calibration", left + 34, top + 9, 20, kCocoa, 0, false);
    auto leave = [&]() { gMetroOn.store(false); gCal = Calibration(); gState = ST_SETTINGS; };

    if (gCal.phase == 0) {
        Text("You will hear a steady tick.", cx, top + 46, 10, kCocoa, 1, false);
        Text(TextFormat(L("Tap %s, %s, %s or %s on every tick, by ear,"), ActionKey(0), ActionKey(1), ActionKey(2), ActionKey(3)), cx, top + 62, 10, kCocoa, 1, false);
        Text("the way you would while playing.", cx, top + 75, 10, kCocoa, 1, false);
        Text("Headphones and speakers each need their own setting.", cx, top + 96, 10, kCocoaSoft, 1, false);
        if (Button(cx - 70, top + 122, 140, 24, "Start", 1) || Key(KEY_ENTER) || Key(KEY_SPACE)) StartCalibration();
        else if (Button(cx - 70, top + 156, 140, 18, "Back") || Key(KEY_ESCAPE)) leave();
    } else if (gCal.phase == 1) {
        const int taps = (int)gCal.late.size();
        Text(gMetroCount.load() <= kCalSkip ? "Listen..." : "Tap along", cx, top + 44, 20, kCocoa, 1, false);
        Paw2((float)cx, (float)top + 92, 9.0f + 3.0f * gCal.pulse, gCal.pulse > 0.05f ? kCoralHot : kCoral);   // answers the taps, not the ticks
        for (int i = 0; i < kCalTaps; i++)
            Card(cx - kCalTaps * 5 + i * 10, top + 118, 8, 8, i < taps ? kCoral : kPaperDeep, i < taps ? kCoralLine : kLine, false);
        Text("D   F   J   K", cx, top + 134, 10, kCocoaSoft, 1, false);
        if (Button(cx - 70, top + 156, 140, 18, "Cancel") || Key(KEY_ESCAPE)) leave();
    } else if (!gCal.enough) {
        Text("That was not enough taps to tell.", cx, top + 56, 10, kCocoa, 1, false);
        Text("Try to tap on every tick, sixteen times.", cx, top + 72, 10, kCocoaSoft, 1, false);
        if (Button(cx - 70, top + 110, 140, 24, "Try again", 1) || Key(KEY_ENTER)) StartCalibration();
        else if (Button(cx - 70, top + 146, 140, 18, "Back") || Key(KEY_ESCAPE)) leave();
    } else {
        const int ms = (int)lroundf(gCal.median * 1000.0f);
        Text(TextFormat(ms >= 0 ? "Your taps landed %d ms after the tick." : "Your taps landed %d ms before the tick.", std::abs(ms)), cx, top + 46, 10, kCocoa, 1, false);
        Text(TextFormat(L("Suggested audio offset:  %+d ms"), gCal.suggest), cx, top + 64, 10, kCocoa, 1, false);
        Text(TextFormat(L("it is %+d ms now"), gCfg.offsetMs), cx, top + 77, 10, kCocoaSoft, 1, false);
        Text(gCal.spread > 0.035f ? "Your taps were a little uneven; another try may help." : "Nice and steady.", cx, top + 96, 10, kCocoaSoft, 1, false);
        if (Button(cx - 70, top + 118, 140, 24, "Use it", 1) || Key(KEY_ENTER)) {
            gCfg.offsetMs = gCal.suggest;
            SaveSettings();
            leave();
        } else if (Button(cx - 70, top + 152, 68, 18, "Try again")) {
            StartCalibration();
        } else if (Button(cx + 2, top + 152, 68, 18, "Back") || Key(KEY_ESCAPE)) {
            leave();
        }
    }
}

// Settings: four tabs down the left, one setting per row with a short note under it.
static void DrawSettings()
{
    int left, top;
    const int pw = std::min(gVW - 20, 440), ph = 290;
    Panel(pw, ph, left, top);
    Gear2((float)left + 20, (float)top + 20, kCoral);
    Text("Settings", left + 34, top + 9, 20, kCocoa, 0, false);

    static const char* kTabs[5] = { "Sound", "Game", "Keys", "Display", "Progress" };
    for (int i = 0; i < 5; i++)
        if (Button(left + 12, top + 44 + i * 28, 86, 24, kTabs[i], gSettingsTab == i ? 2 : 0)) { gSettingsTab = i; gBinding = -1; }
    if (gBinding < 0 && Key(KEY_DOWN)) gSettingsTab = std::min(4, gSettingsTab + 1);
    if (gBinding < 0 && Key(KEY_UP)) gSettingsTab = std::max(0, gSettingsTab - 1);
    DrawRectangle(left + 106, top + 44, 1, ph - 86, Fade(kLine, 0.6f));

    const int x0 = left + 118, right = left + pw - 16;
    int y = top + 48;
    // Each row: a name, a control on the right, a note underneath, then a dotted rule.
    auto row = [&](const char* name, const char* note) {
        Text(name, x0, y + 3, 10, kCocoa, 0, false);
        Text(note, x0, y + 19, 10, kCocoaSoft, 0, false);
    };
    auto next = [&]() {
        y += 36;
        for (int x = x0; x < right; x += 4) DrawRectangle(x, y - 4, 2, 1, Fade(kLine, 0.7f));
        y += 4;
    };
    auto stepper = [&](const char* value, int& delta) {
        delta = 0;
        if (Button(right - 18, y, 18, 18, "+")) delta = 1;
        if (Button(right - 90, y, 18, 18, "-")) delta = -1;
        Text(value, right - 45, y + 4, 10, kCocoa, 1, false);
    };

    int delta;
    switch (gSettingsTab) {
        case 0: {
            row("Music", "how loud your song plays");
            Pips(right, y, 10, gCfg.music);
            next();
            const int sfxWas = gCfg.sfx, setWas = gCfg.hitSet;
            row("Sound effects", "how loud your hits are");
            Pips(right, y, 10, gCfg.sfx);
            next();
            static const char* kHitSets[2] = { "Drums", "Soft" };
            row("Hit sounds", "drums you can feel, or soft little notes");
            Choice(right, y, kHitSets, 2, gCfg.hitSet);
            next();
            if (gCfg.sfx != sfxWas || gCfg.hitSet != setWas) PlayHit(0, 1.0f, 0.0f);   // so you hear what you chose
            row("Audio offset", "raise it if things arrive before the beat");
            stepper(TextFormat(L("%+d ms"), gCfg.offsetMs), delta);
            gCfg.offsetMs = std::clamp(gCfg.offsetMs + delta * 5, -300, 300);
            next();
            row("Calibrate by ear", "tap along to a tick and the game sets it");
            if (Button(right - 90, y, 90, 18, "Calibrate") || Key(KEY_C)) { gCal = Calibration(); gState = ST_CALIBRATE; }
            break;
        }
        case 1: {
            row("Walking speed", "faster gives you less warning");
            stepper(TextFormat(L("%.1fx"), gCfg.speed), delta);
            if (delta) gCfg.speed = std::clamp(std::round((gCfg.speed + delta * 0.1f) * 10.0f) / 10.0f, 0.6f, 2.0f);
            next();
            row("Key hints", "show the key above each thing");
            if (Switch(right, y + 1, gCfg.hints)) gCfg.hints = !gCfg.hints;
            next();
            static const char* kMotion[3] = { "Still", "Gentle", "Full" };
            row("Camera and effects", "how much the screen moves");
            Choice(right, y, kMotion, 3, gCfg.motion);
            break;
        }
        case 2: {
            // Which keys play, chords, and high contrast.
            int layout = 3;
            for (int k = 0; k < 3; k++) if (!memcmp(gCfg.keys, kLayouts[k], sizeof(gCfg.keys))) layout = k;
            static const char* kLayoutName[4] = { "D F J K", "A S D F", "J K L ;", "Own" };
            row("Keys", layout == 0 ? "both hands" : layout == 1 ? "left hand only" : layout == 2 ? "right hand only" : "your own choice");
            int pick = layout;
            if (Choice(right, y, kLayoutName, 4, pick, 50) && pick < 3) { memcpy(gCfg.keys, kLayouts[pick], sizeof(gCfg.keys)); ApplyKeys(); gBinding = -1; }
            next();
            Text(gBinding >= 0 ? TextFormat(L("press a key for %s  (Esc: keep it)"), L(kActionName[gBinding])) : L("click one to change it; the arrow keys always work"), x0, y + 22, 10,
                 gBinding >= 0 ? kCoralLine : kCocoaSoft, 0, false);
            const int cell = (right - x0) / 4;
            for (int a = 0; a < 4; a++) {
                const int cx0 = x0 + a * cell;
                // The icons are the same as on the path and in the key legend while playing.
                ActionIcon(a, cx0 + 10, y + 9);
                if (Button(cx0 + 22, y, cell - 30, 18, gBinding == a ? "..." : ActionKey(a), gBinding == a ? 2 : 0)) gBinding = gBinding == a ? -1 : a;
            }
            if (gBinding >= 0 && gState == gFrameState) {
                const int key = GetKeyPressed();
                if (key == KEY_ESCAPE) gBinding = -1;
                else if (key && FindKey(key)) {
                    for (int a = 0; a < 4; a++) if (a != gBinding && gCfg.keys[a] == key) gCfg.keys[a] = gCfg.keys[gBinding];   // swap with whoever had it
                    gCfg.keys[gBinding] = key;
                    ApplyKeys();
                    PlayHit(gBinding, 1.0f, 0.0f);
                    gBinding = -1;
                } else if (key) PlaySfx(SFX_MISS, 0.0f, 0.5f);
            }
            next();
            row("Two at once", "Zoomies sometimes asks for two keys together");
            if (Switch(right, y + 1, gCfg.chords)) gCfg.chords = !gCfg.chords;
            next();
            row("High contrast", "the world steps back; everything to answer stands out");
            if (Switch(right, y + 1, gCfg.contrast)) gCfg.contrast = !gCfg.contrast;
            break;
        }
        case 3: {
            const bool full = !gSim && IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE);
            row("Fullscreen", "F11 does this too");
            if (Switch(right, y + 1, full) && !gSim) ToggleBorderlessWindowed();
            next();
            static const char* kRates[3] = { "60", "120", "Max" };
            row("Frame rate", "60 is the lightest on your computer");
            Choice(right, y, kRates, 3, gCfg.fps, 40);
            next();
            if (kSpanishName) {
                const char* kLang[2] = { "English", kSpanishName };
                row("Language", "for everything on screen");
                Choice(right, y, kLang, 2, gCfg.lang, 60);
            }
            break;
        }
        case 4: {
            auto line = [&](const char* name, const char* value) {
                Text(name, x0, y, 10, kCocoa, 0, false);
                Text(value, right, y, 10, kCocoa, 2, false);
                y += 17;
            };
            int into, span;
            const int level = LevelOf(gProgress.xp, &into, &span);
            line("Level", TextFormat(L("%d  (%d of %d xp)"), level, into, span));
            line("Fish", TextFormat(L("%d"), gProgress.fish));
            line("Songs finished", TextFormat(L("%d"), gProgress.songs));
            line("Purrfect hits", TextFormat(L("%d"), gProgress.perfects));
            line("Best streak", TextFormat(L("%d"), gProgress.bestStreak));
            line("Time walked", TextFormat(L("%d min"), (int)gProgress.minutes));
            line("Best rank", gProgress.bestRank <= 4 ? kRankLetter[gProgress.bestRank] : "-");
            line("Unlocked", TextFormat(L("%d of %d"), UnlockedCount(), kItemCount));
            y += 8;
            const bool armed = gScene.time < gResetArmedUntil;
            if (Button(x0, y, 170, 20, armed ? "Click again to erase it all" : "Reset progress", armed ? 2 : 0)) {
                if (armed) {   // forgets fish, level, everything bought and the lifetime numbers; songs and their best ranks stay
                    gProgress = Progress();
                    gHomeShown[0] = -1;
                    gResetArmedUntil = -1.0f;
                    CheckEquipped();
                    ShowEquipped();
                    SaveProgress();
                } else {
                    gResetArmedUntil = gScene.time + 3.0f;
                }
            }
            break;
        }
    }

    if (Button(right - 90, top + ph - 32, 90, 22, "Done", 1) || (gBinding < 0 && Key(KEY_ESCAPE))) {
        SaveSettings();
        gBinding = -1;
        gState = gSettingsFrom;
    }
}

// The postcards are pictures of the real places, rendered once when the album
// opens: for each place the camera is put where the menu's slow walk would be
// in that place, by day and by night.
static RenderTexture2D gCardTex[kPlaces][2];
static const int kCardW = 216, kCardH = 130;

static void BakePostcards()
{
    gBakeCards = false;
    const Scene keepScene = gScene;
    const Camera3D keepCamera = gCamera;
    const CameraRig keepRig = gRig;
    const int keepW = gVW, keepH = gVH;
    const float keepJoy = gJoy, keepPreview = gPreview, keepSongs = gSongsView, keepEdge = gEdgePower, keepKick = gJoyKick;
    gRig = CameraRig();
    gJoy = 0.25f; gPreview = 0.0f; gSongsView = 0.0f; gEdgePower = 0.0f; gJoyKick = 0.0f;
    gVW = kCardW; gVH = kCardH;
    for (int place = 0; place < kPlaces; place++) {
        // The menu's walk changes place every 60 units, stepping two places and one variation at a time.
        int stop = 0;
        while (((stop * 2) % BIOME_COUNT) != place / 3 || stop % 3 != place % 3) stop++;
        for (int night = 0; night < 2; night++) {
            if (!IsRenderTextureValid(gCardTex[place][night])) gCardTex[place][night] = LoadRenderTexture(kCardW, kCardH);
            gScene.worldX = stop * 60.0f + 24.0f;
            gScene.camY = PathHeight(gScene.worldX);
            gScene.day = night ? 0.93f : 0.3f;
            gScene.beat = 0.0f;
            BeginTextureMode(gCardTex[place][night]);
            RenderWorld(0.0);
            EndTextureMode();
        }
    }
    gScene = keepScene; gCamera = keepCamera; gRig = keepRig;
    gVW = keepW; gVH = keepH;
    gJoy = keepJoy; gPreview = keepPreview; gSongsView = keepSongs; gEdgePower = keepEdge; gJoyKick = keepKick;
}

static void DrawPostcard(int place, int night, int x, int y, int w, int h)
{
    const RenderTexture2D& rt = gCardTex[place][night];
    if (!IsRenderTextureValid(rt)) return;
    DrawTexturePro(rt.texture, Rectangle{ 0, 0, (float)kCardW, -(float)kCardH }, Rectangle{ (float)x, (float)y, (float)w, (float)h }, Vector2{ 0, 0 }, 0.0f, WHITE);
}

// A little stamp: a moon for night, a star for no misses, a paw for having been there.
static void Stamp2(int kind, int x, int y, bool on)
{
    const Color fill = on ? (kind == 1 ? Color{ 110, 120, 190, 255 } : kind == 2 ? Color{ 236, 170, 40, 255 } : kCoral) : kPaperDeep;
    Card(x, y, 16, 16, fill, on ? kCocoa : kLine, false);
    const Color mark = on ? kCream : kLine;
    if (kind == 0) Paw2((float)x + 8, (float)y + 9, 3.5f, mark);
    else if (kind == 1) { Poly2((float)x + 8, (float)y + 8, 4.5f, 4.5f, 10, 0, mark); Poly2((float)x + 10, (float)y + 6.5f, 4.0f, 4.0f, 10, 0, fill); }
    else for (int i = 0; i < 5; i++) {
        const float a = -kPi / 2 + i * 2 * kPi / 5, b = a + kPi / 5 * 2;
        DrawTriangle(Vector2{ x + 8 + cosf(a) * 5.5f, y + 8 + sinf(a) * 5.5f }, Vector2{ (float)x + 8, (float)y + 8 }, Vector2{ x + 8 + cosf(b - kPi / 5) * 2.2f, y + 8 + sinf(b - kPi / 5) * 2.2f }, mark);
        DrawTriangle(Vector2{ x + 8 + cosf(a) * 5.5f, y + 8 + sinf(a) * 5.5f }, Vector2{ x + 8 + cosf(a - kPi / 5) * 2.2f, y + 8 + sinf(a - kPi / 5) * 2.2f }, Vector2{ (float)x + 8, (float)y + 8 }, mark);
    }
}

static void DrawAlbum()
{
    DrawRectangle(0, 0, gVW, gVH, Color{ 40, 28, 48, 150 });
    const int cellW = 72, cellH = 44, gap = 6, cols = 5;
    const int gridW = cols * cellW + (cols - 1) * gap, previewW = kCardW, total = gridW + 16 + previewW;
    const int x0 = (gVW - total) / 2, y0 = 54, px = x0 + gridW + 16;
    Paw2((float)x0 + 7, (float)y0 - 30, 6, kCoral);
    Text("Postcards", x0 + 20, y0 - 40, 20, kInk, 0);
    Text(TextFormat(L("%d of %d places  -  %d of %d stamps"), CardCount(), kPlaces, StampCount(), kPlaces * 3), x0 + total, y0 - 34, 10, kInk, 2);

    // One column per place, its three variations down it.
    if (Key(KEY_RIGHT) && gAlbumSel + 3 < kPlaces) gAlbumSel += 3;
    if (Key(KEY_LEFT) && gAlbumSel >= 3) gAlbumSel -= 3;
    if (Key(KEY_DOWN) && gAlbumSel % 3 < 2) gAlbumSel++;
    if (Key(KEY_UP) && gAlbumSel % 3 > 0) gAlbumSel--;
    for (int i = 0; i < kPlaces; i++) {
        const int x = x0 + (i / 3) * (cellW + gap), y = y0 + (i % 3) * (cellH + gap + 10);
        const bool have = HasStamp(i, 0), chosen = i == gAlbumSel;
        const Rectangle r = { (float)x, (float)y, (float)cellW, (float)cellH };
        const bool hot = CheckCollisionPointRec(Mouse(), r);
        Card(x - 2, y - 2 - (hot ? 1 : 0), cellW + 4, cellH + 4, kCream, chosen ? kCocoa : kLine);
        if (have) DrawPostcard(i, 0, x, y - (hot ? 1 : 0), cellW, cellH);
        else { DrawRectangle(x, y - (hot ? 1 : 0), cellW, cellH, kPaperDeep); Text("?", x + cellW / 2, y + cellH / 2 - 10 - (hot ? 1 : 0), 20, kLine, 1, false); }
        for (int k = 1; k < 3; k++)
            if (have && HasStamp(i, k)) Poly2((float)(x + cellW - 6 - (2 - k) * 8), (float)(y + cellH - 5), 3.0f, 3.0f, 8, 0, k == 1 ? Color{ 150, 160, 230, 255 } : Color{ 255, 206, 80, 255 });
        if (hot && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && gState == gFrameState) { gAlbumSel = i; PlaySfx(SFX_CLICK, (float)(i % 8)); }
    }

    // The chosen card, large, turning to its night side every few seconds once it has the night stamp.
    const int sel = gAlbumSel, biome = sel / 3, variant = sel % 3;
    const bool have = HasStamp(sel, 0);
    const int night = have && HasStamp(sel, 1) && fmodf(gScene.time, 6.0f) > 3.0f ? 1 : 0;
    Card(px - 4, y0 - 4, previewW + 8, kCardH + 8, kCream, kLine);
    if (have) DrawPostcard(sel, night, px, y0, previewW, kCardH);
    else {
        DrawRectangle(px, y0, previewW, kCardH, kPaperDeep);
        Text("not visited yet", px + previewW / 2, y0 + kCardH / 2 - 5, 10, kCocoaSoft, 1, false);
    }
    std::string title = L(kVariantName[biome][variant]);
    title[0] = (char)toupper((unsigned char)title[0]);   // place names are written in lower case, to sit inside sentences
    Card(px - 4, y0 + kCardH + 10, previewW + 8, 110, kPaper, kLine);
    Text(title.c_str(), px + 4, y0 + kCardH + 16, 20, kCocoa, 0, false);
    Text(L(kBiomeName[biome]), px + 4, y0 + kCardH + 38, 10, kCocoaSoft, 0, false);
    static const char* kStamp[3] = { "been there", "by night", "no misses" };
    static const char* kHint[3] = { "walk through it", "be there as night falls", "a walk through it with no misses" };
    for (int k = 0; k < 3; k++) {
        const int y = y0 + kCardH + 54 + k * 20;
        Stamp2(k, px + 2, y, HasStamp(sel, k));
        Text(HasStamp(sel, k) ? kStamp[k] : kHint[k], px + 24, y + 3, 10, HasStamp(sel, k) ? kCocoa : kCocoaSoft, 0, false);
    }
    Text("every walk passes through several places", x0 + gridW / 2, y0 + 3 * (cellH + gap + 10) + 2, 10, kInk, 1);

    if (Button(x0 + gridW / 2 - 50, gVH - 34, 100, 22, "Back", 1) || Key(KEY_ESCAPE)) gState = ST_MENU;
}

// On top of every screen: the music volume on the mouse wheel, with a little
// meter, and cards in the top right corner for what the lobby is playing and
// for news (a song added, something that went wrong).
static float gVolumeAt = -99.0f;
static void DrawOverlays()
{
    const float now = gScene.time;
    // The wheel turns the music up and down, except where it scrolls something.
    const bool wheelFree = gState != ST_SETTINGS && gState != ST_CALIBRATE && !gWheelOwned;
    const float wheel = gSim || !wheelFree ? 0.0f : GetMouseWheelMove();
    gWheelOwned = false;
    if (wheel != 0.0f) {
        const int was = gCfg.music;
        gCfg.music = std::clamp(gCfg.music + (wheel > 0.0f ? 1 : -1), 0, 10);
        gVolumeAt = now;
        if (gCfg.music != was) { PlaySfx(SFX_CLICK, (float)gCfg.music, 0.6f); SaveSettings(); }
    }
    if (now - gVolumeAt < 1.6f) {
        const float fade = std::clamp((1.6f - (now - gVolumeAt)) / 0.3f, 0.0f, 1.0f);
        const int w = 168, x = gVW / 2 - w / 2, y = 10;
        Slant((float)x + 3, (float)y + 3, (float)w, 20, 6, Fade(kCocoa, 0.6f * fade));
        SlantCard((float)x, (float)y, (float)w, 20, 6, Fade(kCocoa, 0.92f * fade), Fade(kCream, fade));
        Text("Music", x + 12, y + 5, 10, Fade(kCream, fade), 0, false);
        for (int i = 0; i < 10; i++) {
            const bool on = i < gCfg.music;
            DrawRectangle(x + 58 + i * 9, y + 13 - i, 6, 3 + i, Fade(on ? kCoral : Color{ 120, 100, 120, 255 }, fade));
        }
        Text(TextFormat("%d", gCfg.music), x + w - 4, y + 5, 10, Fade(kCream, fade), 2, false);
    }
    if (!InLobby() || gState == ST_SETTINGS) return;
    int cardY = 8;
    auto card = [&](float since, float last, const char* tag, Color tagColour, const std::string& line) {
        if (since < 0.0f || since > last) return;
        const float in = std::min(1.0f, since / 0.25f), out = std::clamp((last - since) / 0.35f, 0.0f, 1.0f);
        const float k = std::min(in, out), ease = k * k * (3.0f - 2.0f * k);
        const std::string text = Fit(line, 10, 200);
        const int w = std::max(MeasureText(text.c_str(), 10), MeasureText(L(tag), 10) + 20) + 30;
        const float x = (float)gVW - 8 - w + (1.0f - ease) * (w + 20);
        Slant(x + 3, (float)cardY + 3, (float)w, 30, 7, Fade(kCocoa, 0.6f));
        SlantCard(x, (float)cardY, (float)w, 30, 7, kCream, kCocoa);
        SlantCard(x + 12, (float)cardY - 5, (float)MeasureText(L(tag), 10) + 12, 12, 3, tagColour, kCocoa);
        Text(tag, (int)x + 18, cardY - 4, 10, kCream, 0, false);
        Text(text.c_str(), (int)x + 14, cardY + 13, 10, kCocoa, 0, false);
        cardY += 40;
    };
    // What the lobby is playing; a few little bars jump with the music.
    if (gLobbyPlaying && now - gNowPlayingAt < 5.0f) {
        card(now - gNowPlayingAt, 5.0f, "NOW PLAYING", kCoral, gNowPlayingName == "Demo track" ? std::string(L("Demo track")) : gNowPlayingName);
        const float k = std::min(1.0f, (now - gNowPlayingAt) / 0.25f);
        for (int i = 0; i < 4 && k >= 1.0f && now - gNowPlayingAt < 4.6f; i++) {
            const float h = 3.0f + 7.0f * std::fabs(sinf(now * (5.0f + i * 1.7f) + i)) * (0.4f + 0.6f * gScene.beat);
            DrawRectangle(gVW - 22 + i * 3 - 6, 8 + 24 - (int)h, 2, (int)h, kCoral);
        }
    }
    // News: the last notice or error, for a few seconds.
    static std::string shown;
    static float shownAt = -99.0f;
    const std::string& news = !gError.empty() ? gError : gNotice;
    if (news != shown) { shown = news; shownAt = now; }
    if (!shown.empty()) card(now - shownAt, 5.0f, !gError.empty() ? "OOPS" : "NEWS", !gError.empty() ? kCoralLine : kPeachLine, L(shown.c_str()));
}

static void DrawFrame(double t)
{
    if (gState == ST_INTRO) {   // the film has a sheet of its own; here is only the menu behind its window, drawn but not yet listening
        if (!intro::Opening()) return;
        RenderWorld(t);
        gState = ST_MENU; gFrameState = ST_INTRO;
        DrawMenu();
        gState = gFrameState = ST_INTRO;
        return;
    }
    if (gState == ST_HOME) {
        if (gHomeShown[0] < 0) BuildHome(gProgress.home);
        RenderHome();
    } else {
        RenderWorld(t);
    }
    switch (gState) {
        case ST_MENU:    DrawMenu(); break;
        case ST_SONGS:   DrawSongs(); break;
        case ST_LOADING: DrawLoading(); break;
        case ST_PLAYING: DrawHud(t); break;
        case ST_PAUSED:
            DrawHud(t);
            DrawRectangle(0, 0, gVW, gVH, Color{ 20, 14, 34, 110 });
            DrawPause();
            break;
        case ST_COUNTDOWN:
            DrawHud(t);
            Text(TextFormat(L("%d"), (int)std::ceil(gCountdown)), gVW / 2, gVH / 2 - 60, 50, kInk);
            break;
        case ST_RESULTS:  DrawResults(); break;
        case ST_WARDROBE: DrawWardrobe(); break;
        case ST_SETTINGS: DrawSettings(); break;
        case ST_CALIBRATE: DrawCalibration(); break;
        case ST_HOME: DrawHome(); break;
        case ST_ALBUM: DrawAlbum(); break;
        default: break;
    }
    DrawOverlays();
}

// ---------------------------------------------------------------------------
// End-to-end test
// ---------------------------------------------------------------------------
// `--robot log.txt` plays the demo track through the real game: real window,
// real audio thread, and key presses injected through the operating system so
// they arrive the way a keyboard's do. It starts the song with Enter, pauses
// and resumes once with Esc and Enter, and follows gRobotPlan for the notes.

static std::atomic<bool> gRobotStop{ false };
static std::atomic<int>  gRobotSent{ 0 }, gRobotBlocked{ 0 };
static std::atomic<int>  gRobotPauseSeen{ 0 };   // 1 if the game was paused when checked, -1 if it was not
static std::atomic<bool> gRobotFinished{ false };
static bool gRobotPractice = false;   // --practice: after the walk, practise a part twice
static struct { int page = -1, part = -1, speed = -1, walkCount[4] = {}; bool started = false, paused = false, back = false, restored = false; } gPracticeCheck;
// What the robot saw when it went shopping after the song.
static struct { bool ate = false, petted = false; int treatFishBefore = 0, treatFishAfter = 0; float atBowl = -1.0f;
                bool inWardrobe = false, backInMenu = false; int fishBefore = 0, fishAfter = 0, triedOn = -1, hat = -1; unsigned ownedBefore = 0, ownedAfter = 0;
                bool inHome = false; int homeFishBefore = 0, homeFishAfter = 0, homeLooked = -1, homeRug = -1; unsigned homeOwned = 0; } gShop;

// Taps along to the calibration's ticks a known amount late, and checks the game measures that amount.
static void RobotCalibrate(void* window)
{
    auto tap = [&](int virtualKey) {
        PlatformSendKey(window, virtualKey, true);
        PlatformSleep(0.05);
        PlatformSendKey(window, virtualKey, false);
    };
    const double meant = 0.045;
    PlatformSleep(1.0);
    for (int tries = 0; tries < 5 && !gRobotStop && gCal.phase == 0; tries++) {
        PlatformFocusWindow(window);
        tap(0x0D);   // Start
        PlatformSleep(0.5);
    }
    int next = 0, sent = 0;
    while (!gRobotStop && gCal.phase == 1) {
        if (next >= gMetroCount.load()) { PlatformSleep(0.002); continue; }
        const double due = gMetroTime[next & 63].load() + kBaseLatency + meant;
        while (NowSeconds() < due - 0.003) PlatformSleep(0.001);
        while (NowSeconds() < due) {}
        if (PlatformSendLaneKey(window, next % 4, true)) sent++;
        PlatformSleep(0.03);
        PlatformSendLaneKey(window, next % 4, false);
        next++;
    }
    PlatformSleep(0.3);
    if (gLog) fprintf(gLog, "calibration: %d taps sent %.0f ms after each tick on purpose; the game counted %d, measured %+.1f ms (spread %.1f ms) and suggests %+d ms\n",
                      sent, meant * 1000.0, (int)gCal.late.size(), gCal.median * 1000.0f, gCal.spread * 1000.0f, gCal.suggest);
    tap(0x0D);   // Use it
    PlatformSleep(0.5);
    if (gLog) fprintf(gLog, "calibration: the offset setting is now %+d ms; back in settings: %s\n", gCfg.offsetMs, gState == ST_SETTINGS ? "yes" : "NO");
    gRobotFinished = true;
}

static void RobotThread(void* window)
{
    auto tap = [&](int virtualKey) {
        if (!PlatformSendKey(window, virtualKey, true)) gRobotBlocked++;
        PlatformSleep(0.05);
        PlatformSendKey(window, virtualKey, false);
    };
    while (!gRobotStop && gState != ST_READY && gState != ST_PLAYING) PlatformSleep(0.05);   // the lesson starts by itself
    PlatformSleep(0.8);
    // Enter on the song screen starts the walk. If something else took the keyboard for a moment, try again.
    for (int tries = 0; tries < 5 && !gRobotStop && gState == ST_READY; tries++) {
        const bool front = PlatformFocusWindow(window);
        tap(0x0D);
        PlatformSleep(0.6);
        if (gLog) fprintf(gLog, "start: Enter sent (try %d, window in front: %s), state is now %d\n", tries + 1, front ? "yes" : "NO", (int)gState);
    }
    while (!gRobotStop && gState != ST_PLAYING) PlatformSleep(0.02);

    size_t next = 0;
    bool pauseDone = false;
    double release[4] = { 0, 0, 0, 0 };
    auto playAlong = [&](auto finished) {
    while (!gRobotStop && !finished()) {
        if (gState == ST_PAUSED) {   // something else took the window and the game paused itself: take it back and carry on
            PlatformSleep(0.5);
            if (gState == ST_PAUSED && !gRobotStop) {
                const bool front = PlatformFocusWindow(window);
                tap(0x0D);
                if (gLog) fprintf(gLog, "focus: the game had paused itself; window in front again: %s; resumed with Enter\n", front ? "yes" : "NO");
                PlatformSleep(0.5);
            }
            continue;
        }
        if (gState != ST_PLAYING) { PlatformSleep(0.01); continue; }
        const int back = gRobotBackTo.exchange(-1);
        if (back >= 0) { next = (size_t)back; PlatformSleep(0.05); continue; }   // the lesson rewound
        const double now = NowSeconds(), song = SongTimeAt(now), rate = PlayRate();
        for (int lane = 0; lane < 4; lane++)
            if (release[lane] > 0.0 && now >= release[lane]) { PlatformSendLaneKey(window, lane, false); release[lane] = 0.0; }

        if (!pauseDone && song > 12.0 && !gPractice) {   // pause, check, resume
            pauseDone = true;
            tap(0x1B);
            PlatformSleep(1.0);
            gRobotPauseSeen = gState == ST_PAUSED ? 1 : -1;
            tap(0x0D);
            continue;
        }
        if (next >= gRobotPlan.size() || next >= gChart->time.size()) { PlatformSleep(0.01); continue; }
        const float plan = gRobotPlan[next];
        if (std::isnan(plan)) {   // let this one go by
            if (song > gChart->time[next]) next++; else PlatformSleep(0.002);
            continue;
        }
        const double due = gChart->time[next] + plan;
        if (song < due - 0.003) { PlatformSleep(std::min(0.004, (due - song) / rate - 0.002)); continue; }
        while (SongTimeAt(NowSeconds()) < due) {}   // the last couple of milliseconds
        const int lane = gNoteAction[next];
        gRobotDid[next] = (float)(SongTimeAt(NowSeconds()) - gChart->time[next]);
        if (PlatformSendLaneKey(window, lane, true)) gRobotSent++; else gRobotBlocked++;
        const float hold = HoldOf((int)next);
        static int longNotes = 0;
        release[lane] = NowSeconds() + 0.035;
        if (hold > 0.0f) release[lane] += ((longNotes++ & 1) ? hold * 0.4 : hold + 0.1) / rate;
        next++;
    }
    for (int lane = 0; lane < 4; lane++) PlatformSendLaneKey(window, lane, false);
    };
    playAlong([] { return gState == ST_RESULTS; });

    if (gRobotPractice) {
        // Open the timing page, take the part it offers (the worst), three-quarter speed, practise it twice, then back.
        for (int i = 0; i < 30 && !gRobotStop; i++) PlatformSleep(0.1);
        tap('T'); PlatformSleep(0.6);
        gPracticeCheck.page = gResultsPage;
        gPracticeCheck.part = gPracticePart;
        memcpy(gPracticeCheck.walkCount, gCount, sizeof(gCount));
        tap(0x28); PlatformSleep(0.4);   // Down: 75%
        gPracticeCheck.speed = gPracticeSpeed;
        tap(0x0D); PlatformSleep(0.3);   // Enter: practise
        gPracticeCheck.started = gPractice && gState == ST_PLAYING;
        playAlong([] { return gPracticeRuns >= 2 || gState == ST_RESULTS; });
        PlatformSleep(0.5);
        tap(0x1B); PlatformSleep(0.6);   // Esc: pause
        gPracticeCheck.paused = gState == ST_PAUSED;
        tap('Q'); PlatformSleep(0.6);    // Q: back to the results
        gPracticeCheck.back = gState == ST_RESULTS && gResultsPage == 1 && !gPractice;
        gPracticeCheck.restored = memcmp(gPracticeCheck.walkCount, gCount, sizeof(gCount)) == 0;
        gRobotFinished = true;
        return;
    }

    // Then go shopping: back to the menu, into the wardrobe, down to the first hat for sale, buy it, leave.
    for (int i = 0; i < 30 && !gRobotStop; i++) PlatformSleep(0.1);   // let the results count up
    if (!gRobotStop && gState == ST_RESULTS) {
        tap(0x1B); PlatformSleep(0.4);   // Esc: back to the songs
        tap(0x1B); PlatformSleep(0.4);   // Esc: back to the menu
        tap('C');  PlatformSleep(0.8);
        gShop.inWardrobe = gState == ST_WARDROBE;
        gShop.fishBefore = gProgress.fish;
        gShop.ownedBefore = gProgress.owned;
        tap(0x28); PlatformSleep(0.3);   // Down, twice: No hat -> Bow -> Flower crown
        tap(0x28); PlatformSleep(0.6);
        gShop.triedOn = gShown[SLOT_HAT];
        tap(0x0D); PlatformSleep(0.6);   // Enter buys it
        gShop.fishAfter = gProgress.fish;
        gShop.ownedAfter = gProgress.owned;
        gShop.hat = gCfg.hat;
        tap(0x1B); PlatformSleep(0.5);   // Esc: done
        gShop.backInMenu = gState == ST_MENU;

        // And the cat's room: in with H, down to the round rug, buy it, leave.
        tap('H'); PlatformSleep(0.8);
        gShop.inHome = gState == ST_HOME;
        gShop.homeFishBefore = gProgress.fish;
        tap(0x28); PlatformSleep(0.6);
        gShop.homeLooked = gHomeShown[HOME_RUG];
        tap(0x0D); PlatformSleep(0.6);
        gShop.homeFishAfter = gProgress.fish;
        gShop.homeRug = gProgress.home[HOME_RUG];
        gShop.homeOwned = gProgress.homeOwned;
        gShop.treatFishBefore = gProgress.fish;
        tap('G'); PlatformSleep(0.3);
        gShop.treatFishAfter = gProgress.fish;
        for (int i = 0; i < 60 && !(gRoom.doing == DO_EAT && gRoom.arrived); i++) PlatformSleep(0.1);
        gShop.ate = gRoom.doing == DO_EAT && gRoom.arrived;
        gShop.atBowl = Vector3Distance(gRoom.pos, Vector3{ kBowlAt.x + 0.62f, 0.0f, kBowlAt.z - 0.05f });
        tap('P'); PlatformSleep(0.4);
        gShop.petted = gRoom.doing == DO_PET;
        tap(0x1B); PlatformSleep(0.5);
    }
    gRobotFinished = true;
}

// ---------------------------------------------------------------------------
// Self-test and entry point
// ---------------------------------------------------------------------------

// Analyzes the demo track, whose notes sit on a known grid, and reports how
// far detected onsets land from it. Used to calibrate the analysis.
static bool gVerbose = false;   // --verbose: the self-test and --analyze print every beat and bar

// Decodes a file and prints what the analysis found, for checking the beat
// grid and the charts on music other than the demo track.
static const char* gDumpCharts = nullptr;   // --dump <file>: --analyze also writes every note, for checking charts against known drum hits
static const char* gDumpFlux = nullptr;     // --dump-flux <file>: and what each band did, frame by frame, and every onset candidate

// Two Paws: checks a chart keeps its promises and prints what is in it; --verbose writes it out bar by bar
// (l and r are toys, L and R the mouse, a new bar every four beats).
static bool CheckPaws(const SongAnalysis& song)
{
    static const double kFastest[DIFF_COUNT] = { 0.40, 0.20, 0.17 };
    bool ok = true;
    for (int d = 0; d < DIFF_COUNT; d++) {
        const PawsChart paws = BuildPawsChart(song, d, {});
        const Chart& c = paws.chart;
        const int n = (int)c.time.size();
        int left = 0, visits = 0, longest = 0, lobs = 0, bad = 0, run = 0, most = 0, change = 0, drums = 0, home = 0;
        double tightest = 1e9, rest = 0.0, lastEnd = -1.0, shortRest = 1e9, longRest = 0.0;
        for (int i = 0; i < n; i++) {
            left += c.lane[i] == ACT_BAT;
            change += i > 0 && c.lane[i] != c.lane[i - 1];
            run = i > 0 && c.lane[i] == c.lane[i - 1] ? run + 1 : 1;
            most = std::max(most, run);
            if (paws.sound[i] <= ACT_BAT && paws.prev[i] < 0) { drums++; home += (paws.sound[i] == ACT_HOP) == (c.lane[i] == ACT_BAT); }
            if (i > 0 && c.time[i] <= c.time[i - 1]) bad++;                                                       // in order, never two at once
            for (int k = i - 1; k >= 0; k--) if (c.lane[k] == c.lane[i]) { tightest = std::min(tightest, c.time[i] - c.time[k]); break; }
            const int next = paws.next[i];
            if (next >= 0 && (paws.prev[next] != i || c.lane[next] == c.lane[i] || c.time[next] - c.time[i] < 0.23 || c.time[next] - c.time[i] > 1.9)) bad++;   // it changes sides, in a flight that can be followed
            if (paws.prev[i] < 0 && next >= 0) {
                int hits = 1, end = i;
                for (int k = next; k >= 0; k = paws.next[k]) { hits++; end = k; }
                visits++;
                lobs += hits == 2 && c.time[end] - c.time[i] > 0.79;
                longest = std::max(longest, hits);
                if (lastEnd >= 0.0) { rest += c.time[i] - lastEnd; shortRest = std::min(shortRest, c.time[i] - lastEnd); longRest = std::max(longRest, c.time[i] - lastEnd); }
                lastEnd = c.time[end];
            }
        }
        const bool fine = bad == 0 && most <= 6 && (n < 2 || tightest >= kFastest[d] - 0.025);
        printf("paws %-8s %3d toys, %d left %d right, %d%% change sides, %d%% of drums on their own side, at most %d running, same paw after %.2f s at the soonest\n",
               kDiffName[d], n, left, n - left, n > 1 ? 100 * change / (n - 1) : 0, drums ? 100 * home / drums : 0, most, tightest);
        printf("              the mouse comes %d time(s) (%d lobs), up to %d hits, %.1f to %.1f s apart, %.1f on average%s\n", visits, lobs, longest,
               visits > 1 ? shortRest : 0.0, longRest, visits > 1 ? rest / (visits - 1) : 0.0, fine ? "" : "   FAILED");
        ok = ok && fine;
        if (gVerbose && song.bars.size() >= 4) {
            for (size_t b = 0; b < song.bars.size(); b++) {
                const double from = song.bars[b], to = b + 1 < song.bars.size() ? song.bars[b + 1] : from + (from - song.bars[b - 1]);
                char line[17] = "................";
                for (int i = 0; i < n; i++) {
                    const int at = (int)std::lround((c.time[i] - from) / (to - from) * 16.0);
                    if (at < 0 || at > 15) continue;
                    const bool mouse = paws.prev[i] >= 0 || paws.next[i] >= 0;
                    line[at] = c.lane[i] == ACT_BAT ? (mouse ? 'L' : 'l') : (mouse ? 'R' : 'r');
                }
                printf("  %3d %6.2f  %.4s|%.4s|%.4s|%.4s   energy %.2f\n", (int)b, from, line, line + 4, line + 8, line + 12, song.barEnergy[b]);
            }
        }
    }
    return ok;
}

static int AnalyzeFile(const char* path)
{
    Wave wave;
    std::string error;
    std::vector<int16_t> demo;
    if (!strcmp(path, "demo")) {   // the built-in track
        int rate = 0;
        SynthDemoTrack(demo, rate);
        wave = Wave{ (unsigned int)(demo.size() / 2), (unsigned int)rate, 16, 2, MemAlloc((unsigned int)(demo.size() * sizeof(int16_t))) };
        memcpy(wave.data, demo.data(), demo.size() * sizeof(int16_t));
    } else if (!DecodeAudio(path, wave, error)) { printf("%s: %s\n", path, error.c_str()); return 1; }
    SongAnalysis song;
    AnalysisDebug debug;
    if (gDumpFlux) gAnalysisDebug = &debug;
    const double start = NowSeconds();
    const bool ok = AnalyzeSong((const int16_t*)wave.data, wave.frameCount, 2, (int)wave.sampleRate, song);
    gAnalysisDebug = nullptr;
    const double took = NowSeconds() - start;
    UnloadWave(wave);
    if (!ok) { printf("too short\n"); return 1; }
    int repeats = 0;
    for (int r : song.barRepeats) repeats += r >= 0;
    printf("%s: %.1f s, analyzed in %.0f ms\n", GetFileName(path), song.duration, took * 1000.0);
    static const char* kNote[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    printf("key %s %s (correlation %.2f)\n", kNote[song.keyTonic], song.keyMinor ? "minor" : "major", song.keyConfidence);
    {   // the leading line: how much of it lies in the song's key (seven notes of twelve, so 58% would be chance) and on its sixteenths
        static const bool kScale[2][12] = { { 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1 }, { 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0 } };
        double all = 0.0, inKey = 0.0;
        int near = 0, counted = 0;
        for (const LeadNote& l : song.lead) {
            const double len = std::min(1.0, l.end - l.time), midi = 69.0 + 12.0 * ((double)l.pitch - std::log2(440.0));
            all += len;
            if (kScale[song.keyMinor ? 1 : 0][((((int)std::lround(midi) - song.keyTonic) % 12) + 12) % 12]) inKey += len;
            const auto it = std::upper_bound(song.beats.begin(), song.beats.end(), l.time);
            if (it == song.beats.begin() || it == song.beats.end()) continue;
            const double step = (*it - *(it - 1)) / 4.0, at = (l.time - *(it - 1)) / step;
            counted++;
            near += std::fabs(at - std::round(at)) < 0.25;
        }
        printf("melody %d notes (%.1f/s), %.0f%% of it in key, %.0f%% close to a sixteenth (half would be chance)\n", (int)song.lead.size(), song.lead.size() / song.duration,
               all > 0.0 ? 100.0 * inKey / all : 0.0, counted ? 100.0 * near / counted : 0.0);
    }
    printf("tempo %.2f bpm, confidence %.2f, %d beats, %d bars (first at %.3f s), %d repeat an earlier bar\n",
           song.bpm, song.beatConfidence, (int)song.beats.size(), (int)song.bars.size(), song.bars.empty() ? 0.0 : song.bars[0], repeats);
    for (int d = 0; d < DIFF_COUNT; d++) {
        const Chart& c = song.charts[d];
        int lanes[4] = {}, holds = 0, onBeat = 0;
        for (size_t i = 0; i < c.time.size(); i++) {
            lanes[c.lane[i]]++;
            holds += c.hold[i] > 0.0f;
            if (!song.beats.empty()) {
                const auto it = std::lower_bound(song.beats.begin(), song.beats.end(), c.time[i]);
                double nearest = 1e9;
                if (it != song.beats.end()) nearest = *it - c.time[i];
                if (it != song.beats.begin()) nearest = std::min(nearest, c.time[i] - *(it - 1));
                onBeat += nearest < 0.03;
            }
        }
        int sung = 0;
        for (uint8_t v : c.tune) sung += v;
        printf("%-8s %4d notes (%.2f/s), %d of the melody, %d long, lanes %d/%d/%d/%d, %d%% on a beat\n", kDiffName[d], (int)c.time.size(),
               c.time.size() / song.duration, sung, holds, lanes[0], lanes[1], lanes[2], lanes[3], (int)(100.0 * onBeat / std::max<size_t>(1, c.time.size())));
    }
    const bool pawsFine = CheckPaws(song);
    if (gDumpCharts) {
        if (FILE* f = fopen(gDumpCharts, "w")) {
            for (int d = 0; d < DIFF_COUNT; d++)
                for (size_t i = 0; i < song.charts[d].time.size(); i++)
                    fprintf(f, "%d\t%.4f\t%d\t%.3f\t%d\n", d, song.charts[d].time[i], kLaneAction[d][song.charts[d].lane[i]], song.charts[d].hold[i], song.charts[d].tune[i]);
            for (double b : song.beats) fprintf(f, "beat\t%.4f\n", b);
            for (const LeadNote& l : song.lead) fprintf(f, "lead\t%.4f\t%.4f\t%.3f\t%.3f\n", l.time, l.end, 69.0 + 12.0 * ((double)l.pitch - std::log2(440.0)), l.clarity);   // pitch as a MIDI note
            for (double b : song.bars) fprintf(f, "bar\t%.4f\n", b);
            fclose(f);
        }
    }
    if (gDumpFlux) {
        if (FILE* f = fopen(gDumpFlux, "w")) {
            for (size_t i = 0; i < debug.flux[0].size(); i++)
                fprintf(f, "f\t%.4f\t%.3f\t%.3f\t%.3f\n", i * debug.frameSec + debug.timeOffset, debug.flux[0][i], debug.flux[1][i], debug.flux[2][i]);
            for (size_t i = 0; i < debug.candTime.size(); i++)
                fprintf(f, "c\t%.4f\t%.3f\t%.3f\t%.3f\t%.3f\n", debug.candTime[i], debug.candStrength[i], debug.candV[0][i], debug.candV[1][i], debug.candV[2][i]);
            fclose(f);
        }
    }
    if (gVerbose) {
        for (size_t i = 0; i < song.bars.size(); i++) {
            int notes = 0;
            const Chart& c = song.charts[DIFF_NORMAL];
            const double end = i + 1 < song.bars.size() ? song.bars[i + 1] : song.duration;
            for (double t : c.time) notes += t >= song.bars[i] && t < end;
            printf("  bar %3d %7.3f energy %.2f repeats %3d notes %d\n", (int)i, song.bars[i], song.barEnergy[i], song.barRepeats[i], notes);
        }
    }
    return pawsFine ? 0 : 1;
}

// A sung line made up here, so every syllable is known, over drums and a held
// chord: the line that is found has to be the one that was sung.
static bool CheckMelody()
{
    const int rate = 44100;
    const double beat = 0.5;
    static const int kTune[16] = { 0, 3, 5, 7, 7, 5, 3, 2, 0, 0, 3, 7, 10, 7, 5, 3 };   // semitones above A3
    std::vector<float> x((size_t)(rate * 26.0), 0.0f);
    struct Sung { double time; float pitch; };
    std::vector<Sung> sung;
    uint32_t seed = 99u;
    auto noise = [&seed] { seed = seed * 1664525u + 1013904223u; return (float)(seed >> 8) / 8388608.0f - 1.0f; };
    for (int k = 0; k < 48; k++) {
        const double at = 1.0 + k * beat, len = beat * 0.92, f0 = 220.0 * std::exp2(kTune[k % 16] / 12.0);
        sung.push_back({ at, (float)std::log2(f0) });
        double phase = 0.0;
        for (int i = 0; i < (int)(len * rate); i++) {
            const double t = (double)i / rate, f = f0 * (1.0 + 0.008 * std::sin(2.0 * kPi * 5.5 * t) * std::min(1.0, t * 5.0));   // it wavers, and swells in
            phase += 2.0 * kPi * f / rate;
            const double shape = std::min(1.0, t / 0.03) * std::min(1.0, (len - t) / 0.04), vowel = k % 2 ? 0.8 : 0.3;
            x[(size_t)(at * rate) + (size_t)i] += (float)(0.16 * shape * (std::sin(phase) + vowel * std::sin(2 * phase) + (1.0 - vowel) * std::sin(3 * phase) + 0.35 * std::sin(4 * phase) + 0.2 * std::sin(5 * phase)));
        }
        for (int i = 0; i < rate / 8; i++) {   // a kick or a snare on every beat
            const double t = (double)i / rate;
            x[(size_t)(at * rate) + (size_t)i] += (float)(k % 2 ? 0.3 * noise() * std::exp(-t * 30.0) : 0.6 * std::sin(2.0 * kPi * (50.0 * t + 3.0 * (1.0 - std::exp(-t * 40.0)))) * std::exp(-t * 14.0));
        }
    }
    for (size_t i = 0; i < x.size(); i++) x[i] += (float)(0.05 * (std::sin(2.0 * kPi * 110.0 * i / rate) + std::sin(2.0 * kPi * 164.8 * i / rate)));
    std::vector<int16_t> pcm(x.size() * 2);
    for (size_t i = 0; i < x.size(); i++) pcm[2 * i] = pcm[2 * i + 1] = (int16_t)(std::clamp(x[i], -1.0f, 1.0f) * 32000.0f);
    const std::vector<LeadNote> lead = FindLead(pcm.data(), x.size(), 2, rate);
    int found = 0, inTune = 0;
    double off = 0.0;
    for (const Sung& s : sung)
        for (const LeadNote& l : lead) {
            if (std::fabs(l.time - s.time) > 0.06) continue;
            found++;
            off += std::fabs(l.time - s.time);
            inTune += std::fabs(l.pitch - s.pitch) < 0.8f / 12.0f;
            break;
        }
    const bool fine = found >= 43 && inTune >= 41 && (int)lead.size() <= 60;
    printf("melody: %d of %d sung notes found, %d in tune, %.0f ms off on average, %d notes in all%s\n", found, (int)sung.size(), inTune, found ? off / found * 1000.0 : 0.0, (int)lead.size(), fine ? "" : "   FAILED");
    return fine;
}

static int SelfTest()
{
    std::vector<int16_t> pcm;
    int rate = 0;
    SynthDemoTrack(pcm, rate);
    SongAnalysis song;
    const double start = NowSeconds();
    if (!AnalyzeSong(pcm.data(), pcm.size() / 2, 2, rate, song)) { printf("analysis failed\n"); return 1; }
    const double elapsed = NowSeconds() - start;
    printf("demo track: %.1f s, analyzed in %.0f ms\n", song.duration, elapsed * 1000.0);

    static const char* kSfxName[SFX_COUNT] = { "hop", "bat", "swat", "ring", "twinkle", "miss", "milestone", "click", "purr", "snap", "tap", "squeak", "don", "clap", "ka", "crash" };
    std::vector<float> sfx[SFX_COUNT];
    BuildSfx(sfx);
    for (int i = 0; i < SFX_COUNT; i++) {
        double peak = 0.0, energy = 0.0;
        for (float v : sfx[i]) { peak = std::max(peak, (double)std::fabs(v)); energy += (double)v * v; }
        printf("sfx %-9s %4.0f ms  peak %.2f  rms %.3f\n", kSfxName[i], sfx[i].size() * 1000.0 / kSfxRate, peak, std::sqrt(energy / sfx[i].size()));
    }
    if (!CheckMelody()) return 1;
    if (!CheckPaws(song)) return 1;
    const double grid = DemoSixteenthSeconds();
    {
        // The demo is 124 beats a minute with bars of sixteen sixteenths starting at zero.
        double worst = 0.0, sumAbs = 0.0;
        for (double b : song.beats) {
            const double e = b - std::round(b / (grid * 4)) * grid * 4;
            sumAbs += std::fabs(e); worst = std::max(worst, std::fabs(e));
        }
        int barsOk = 0, repeats = 0;
        for (double b : song.bars) barsOk += std::fabs(b - std::round(b / (grid * 16)) * grid * 16) < 0.03;
        for (int r : song.barRepeats) repeats += r >= 0;
        printf("beats: %.2f bpm (true 124.00), confidence %.2f, %d beats, error mean abs %.1f ms, worst %.1f ms\n",
               song.bpm, song.beatConfidence, (int)song.beats.size(), sumAbs / std::max<size_t>(1, song.beats.size()) * 1000.0, worst * 1000.0);
        printf("bars:  %d found, %d start on a true bar line, %d repeat an earlier bar\n", (int)song.bars.size(), barsOk, repeats);
        if (gVerbose) {
            for (size_t i = 0; i < song.beats.size(); i++) printf("  beat %3d %7.3f  err %+6.1f ms\n", (int)i, song.beats[i], (song.beats[i] - std::round(song.beats[i] / (grid * 4)) * grid * 4) * 1000.0);
            for (size_t i = 0; i < song.bars.size(); i++) printf("  bar %2d %7.3f energy %.2f repeats %d\n", (int)i, song.bars[i], song.barEnergy[i], song.barRepeats[i]);
        }
        static const char* kNote[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        printf("key:   %s %s (correlation %.2f); the demo is in A minor, whose notes are C major's\n", kNote[song.keyTonic], song.keyMinor ? "minor" : "major", song.keyConfidence);
        if ((song.keyTonic + (song.keyMinor ? 3 : 0)) % 12 != 0) { printf("key FAILED\n"); return 1; }
        if (std::fabs(song.bpm - 124.0) > 1.0 || barsOk != (int)song.bars.size()) { printf("beat grid FAILED\n"); return 1; }
    }
    for (int d = 0; d < DIFF_COUNT; d++) {
        const Chart& c = song.charts[d];
        double sum = 0.0, sumAbs = 0.0, worst = 0.0;
        int lanes[4] = {};
        for (size_t i = 0; i < c.time.size(); i++) {
            const double e = c.time[i] - std::round(c.time[i] / grid) * grid;
            sum += e; sumAbs += std::fabs(e); worst = std::max(worst, std::fabs(e));
            lanes[c.lane[i]]++;
        }
        const double n = (double)std::max<size_t>(1, c.time.size());
        int longNotes = 0;
        double widest = 0.0;
        for (size_t i = 0; i < c.time.size(); i++) {
            longNotes += i < c.hold.size() && c.hold[i] > 0.0f;
            if (i > 0) widest = std::max(widest, c.time[i] - c.time[i - 1]);
        }
        printf("%-8s %d long notes, widest gap %.1f s; long notes at", "", longNotes, widest);
        for (size_t i = 0; i < c.time.size() && i < c.hold.size(); i++)
            if (c.hold[i] > 0.0f) printf(" %.1f", c.time[i]);
        printf(" s\n");
        printf("%-8s %4d notes (%.2f/s)  lanes %d/%d/%d/%d  grid error mean %+.1f ms, mean abs %.1f ms, worst %.1f ms\n",
               kDiffName[d], (int)c.time.size(), c.time.size() / song.duration,
               lanes[0], lanes[1], lanes[2], lanes[3], sum / n * 1000.0, sumAbs / n * 1000.0, worst * 1000.0);
    }
    return 0;
}

#ifdef __EMSCRIPTEN__
// The page says whether the game has the player's attention: it is set when
// the canvas is clicked, and cleared when the page is hidden or the player
// clicks elsewhere. Losing it pauses at once, without waiting for a frame,
// because a hidden page gets no frames while its audio keeps going.
static bool gWebActive = true;
static bool GameFocused() { return gWebActive && IsWindowFocused(); }
extern "C" EMSCRIPTEN_KEEPALIVE void WebSetActive(int active)
{
    gWebActive = active != 0;
    if (!gWebActive && gState == ST_PLAYING) {
        gPlayer.playing.store(false);
        gPausedAt = SongTime();
        memset(gHeld, 0, sizeof(gHeld));
        gState = ST_PAUSED;
    }
}

// Your own songs in the browser. The page copies the files you choose or drop
// into the program's in-memory file system, which only this page can see, and
// hands over their paths, one to a line. The next frame puts them on the shelf.
static std::vector<std::string> gWebSongs;
extern "C" EMSCRIPTEN_KEEPALIVE void WebAddSongs(const char* paths)
{
    std::string path;
    for (const char* c = paths; ; c++) {
        if (*c && *c != '\n') { path += *c; continue; }
        if (!path.empty()) gWebSongs.push_back(path);
        path.clear();
        if (!*c) break;
    }
}
static void TakeWebSongs()
{
    if (gWebSongs.empty() || gState == ST_LOADING || gState == ST_CALIBRATE) return;   // in a moment
    if (gState == ST_PLAYING || gState == ST_COUNTDOWN || gState == ST_PAUSED) {        // choosing another song leaves the one being played, like quitting does
        gPlayer.playing.store(false);
        if (gPractice) EndPractice();
    }
    AddSongs(gWebSongs);
    gWebSongs.clear();
    gState = ST_SONGS;
}
#else
static bool GameFocused() { return IsWindowFocused(); }
#endif

int main(int argc, char** argv)
{
    // Work with the command line as UTF-8 from here on.
    std::vector<std::string> args = PlatformArgs(argc, argv);
    std::vector<char*> argvUtf8;
    for (std::string& a : args) argvUtf8.push_back(&a[0]);
    argvUtf8.push_back(nullptr);
    argv = argvUtf8.data();

    // <audio file> [more files]       start with that song loaded; several make a long walk
    // --selftest [--verbose]          analysis and sound check, no window
    // --analyze <file> [--verbose] [--dump notes.tsv]
    //                                 prints the tempo, bars and charts found in a song; --dump writes every note (difficulty, time, action, hold, 1 for the melody)
    // --list-folder <folder>          lists the songs "Add a folder" would find there
    // --sfx-demo <wav>                writes a short audition of the sound effects
    // --shot <png> [--view menu|ready|play|pause|results|wardrobe|settings|intro] [--at <seconds>] [--size WxH]
    //              [--diff 0..2] [--scenery 0..5] [--variant 0..2] [--cat 0..6] [--hat n] [--neck n] [--back n]
    //              [--tab 0..3] [--closeup] [--unlock-all] [--count] [--seq n] [--seq-step frames]
    //              [--fish n] [--xp n] [--sel n] [--human] [--look n] [--ending n]   (the last two choose the opening film's colours and how the name arrives)
    //              views also: wardrobe, settings, calibrate, tutorial, home, timing, practice
    // --paws [song files]             chooses Two Paws and starts with the demo, or with the songs given; also works with --shot and --robot
    // --robot <log> [--practice] [--layout 0..2] [--no-chords] [song files]
    //                                 end-to-end test: plays the demo (or the songs) with real key presses, silently, and logs what it measured;
    //                                 --practice then practises the worst part twice at 75% speed
    // --sfx-dump <folder>             writes every sound effect as its own WAV
    //                                 renders offscreen with a simulated clock and saves one frame
    static const char* shotPath = nullptr;
    static std::string songPath;
    static std::vector<std::string> songPaths;   // more than one: a long walk
    static std::string shotView = "play";
    static double shotAt = 12.0;
    static int winW = 1280, winH = 720, shotDiff = -1, shotScenery = -1, shotCat = -1, seqLeft = 0, seqStep = 2, seqIndex = 0;
    static int shotFish = -1, shotXp = -1, shotLook = 0, shotEnd = 0;
    static bool robotCalibrate = false, robotLesson = false, shotToday = false;
    static int shotHomeTab = HOME_RUG, shotHomeSel = -1, shotDoing = -1, shotQueue = 0, shotPick = -1, layoutArg = -1;
    static bool noChords = false, startPaws = false;
    static const char* robotLog = nullptr;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest")) { for (int j = i + 1; j < argc; j++) if (!strcmp(argv[j], "--verbose")) gVerbose = true; return SelfTest(); }
        if (!strcmp(argv[i], "--analyze") && i + 1 < argc) {
            for (int j = i + 2; j < argc; j++) {
                if (!strcmp(argv[j], "--verbose")) gVerbose = true;
                if (!strcmp(argv[j], "--dump") && j + 1 < argc) gDumpCharts = argv[j + 1];
                if (!strcmp(argv[j], "--dump-flux") && j + 1 < argc) gDumpFlux = argv[j + 1];
            }
            SetTraceLogLevel(LOG_WARNING);
            return AnalyzeFile(argv[i + 1]);
        }
        if (!strcmp(argv[i], "--list-folder") && i + 1 < argc) {   // what "Add a folder" would put on the shelf
            const std::vector<std::string> found = PlatformListAudio(argv[i + 1], kLibraryMax);
            printf("%d audio files in %s and the folders inside it:\n", (int)found.size(), argv[i + 1]);
            for (const std::string& f : found) printf("  %s  (shown as \"%s\")\n", f.c_str(), GetFileNameWithoutExt(f.c_str()));
            return 0;
        }
        if (!strcmp(argv[i], "--sfx-demo") && i + 1 < argc) return WriteSfxDemo(argv[i + 1]) ? 0 : 1;
        if (!strcmp(argv[i], "--shot") && i + 1 < argc) shotPath = argv[++i];
        else if (!strcmp(argv[i], "--view") && i + 1 < argc) shotView = argv[++i];
        else if (!strcmp(argv[i], "--at") && i + 1 < argc) shotAt = atof(argv[++i]);
        else if (!strcmp(argv[i], "--diff") && i + 1 < argc) shotDiff = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--scenery") && i + 1 < argc) shotScenery = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--cat") && i + 1 < argc) shotCat = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--variant") && i + 1 < argc) gForceVariant = std::clamp(atoi(argv[++i]), 0, 2);
        else if (!strcmp(argv[i], "--hat") && i + 1 < argc) gCfg.hat = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--neck") && i + 1 < argc) gCfg.neck = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--back") && i + 1 < argc) gCfg.back = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--tab") && i + 1 < argc) { gSettingsTab = std::clamp(atoi(argv[++i]), 0, 4); gWardrobeTab = std::min(gSettingsTab, 3); }
        else if (!strcmp(argv[i], "--unlock-all")) gUnlockAll = true;
        else if (!strcmp(argv[i], "--look") && i + 1 < argc) shotLook = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--ending") && i + 1 < argc) shotEnd = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--fish") && i + 1 < argc) shotFish = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--xp") && i + 1 < argc) shotXp = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--sel") && i + 1 < argc) gWardrobeSel = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--day") && i + 1 < argc) gFakeDay = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--today")) shotToday = true;
        else if (!strcmp(argv[i], "--home") && i + 1 < argc) {   // seven digits, one per spot, e.g. 1232103
            const char* digits = argv[++i];
            for (int k = 0; k < 7 && digits[k]; k++) gProgress.home[k] = std::clamp(digits[k] - '0', 0, 3);
        }
        else if (!strcmp(argv[i], "--home-tab") && i + 1 < argc) shotHomeTab = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--home-sel") && i + 1 < argc) shotHomeSel = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--count")) gSimCounts = true;
        else if (!strcmp(argv[i], "--robot") && i + 1 < argc) robotLog = argv[++i];
        else if (!strcmp(argv[i], "--calibrate")) robotCalibrate = true;
        else if (!strcmp(argv[i], "--lesson")) robotLesson = true;
        else if (!strcmp(argv[i], "--practice")) gRobotPractice = true;
        else if (!strcmp(argv[i], "--seq") && i + 1 < argc) seqLeft = std::max(0, atoi(argv[++i]) - 1);
        else if (!strcmp(argv[i], "--seq-step") && i + 1 < argc) seqStep = std::max(1, atoi(argv[++i]));
        else if (!strcmp(argv[i], "--sfx-dump") && i + 1 < argc) return WriteSfxFiles(argv[i + 1]) ? 0 : 1;
        else if (!strcmp(argv[i], "--closeup")) gCloseup = true;
        else if (!strcmp(argv[i], "--human")) gSimHuman = true;
        else if (!strcmp(argv[i], "--lang") && i + 1 < argc) gCfg.lang = std::clamp(atoi(argv[++i]), 0, 1);
        else if (!strcmp(argv[i], "--contrast")) gCfg.contrast = true;
        else if (!strcmp(argv[i], "--layout") && i + 1 < argc) layoutArg = std::clamp(atoi(argv[++i]), 0, 2);
        else if (!strcmp(argv[i], "--no-chords")) noChords = true;
        else if (!strcmp(argv[i], "--paws")) startPaws = true;
        else if (!strcmp(argv[i], "--queue") && i + 1 < argc) shotQueue = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--pick") && i + 1 < argc) shotPick = atoi(argv[++i]);   // which song the list is on, and the lobby plays
        else if (!strcmp(argv[i], "--cards") && i + 1 < argc) gProgress.cards = strtoull(argv[++i], nullptr, 0);
        else if (!strcmp(argv[i], "--doing") && i + 1 < argc) shotDoing = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &winW, &winH);
        else if (argv[i][0] != '-') { songPath = argv[i]; songPaths.push_back(argv[i]); }
    }
    gSim = shotPath != nullptr;

    SetTraceLogLevel(LOG_WARNING);
#ifdef __EMSCRIPTEN__
    winW = 960; winH = 540;   // the page scales the canvas to fit; raylib would otherwise resize it to the whole browser window
    SetConfigFlags(FLAG_VSYNC_HINT);
#else
    SetConfigFlags(gSim ? FLAG_WINDOW_HIDDEN : (FLAG_VSYNC_HINT | FLAG_WINDOW_RESIZABLE));
#endif
    InitWindow(winW, winH, "ONIRIA");
    SetWindowMinSize(480, 360);
    SetExitKey(KEY_NULL);
    rlDisableBackfaceCulling();

    if (!gSim) {
        InitAudioDevice();
        SetAudioStreamBufferSizeDefault(256);   // small buffers: a hit sound goes out about 5 ms after it is asked for, not a whole device period
        // The stream runs from the start so menus have sound; it is rebuilt if a song needs another rate.
        BuildSfx(gSfxData);
        gPlayer.stream = LoadAudioStream((unsigned)gPlayer.sampleRate.load(), 32, 2);
        SetAudioStreamCallback(gPlayer.stream, FeedAudio);
        PlayAudioStream(gPlayer.stream);
        gPlayer.hasStream = true;
        LoadSettings();
        if (robotLog || startPaws) gCfg.paws = startPaws;
        if (robotLog && layoutArg >= 0) memcpy(gCfg.keys, kLayouts[layoutArg], sizeof(gCfg.keys));   // tests only; never saved
        if (robotLog && noChords) gCfg.chords = false;
        ApplyKeys();
        LoadLibrary();
        LoadFolder();
        LoadProgress();
        if (!robotLog) {   // the lobby plays one of your songs, picked at random, and the song list opens on it
            std::vector<int> songs;
            for (int i = 0; i < (int)gLibrary.size(); i++) if (gLibrary[i].path[0] != '<') songs.push_back(i);
            if (songs.empty()) for (int i = 0; i < (int)gLibrary.size(); i++) if (gLibrary[i].path == kDemoKey) songs.push_back(i);
            if (!songs.empty()) {
                std::mt19937 pickRng((unsigned)std::chrono::steady_clock::now().time_since_epoch().count());
                gMenuSel = songs[pickRng() % songs.size()];
                gLobbyWant = gLibrary[gMenuSel].path;
            }
        }
        if (robotLog) {
            gLog = fopen(robotLog, "w");
            gKeepSettings = true;
            SetMasterVolume(0.0f);   // the whole audio path runs, but nothing is heard
            gCfg.watch = false;
            gCfg.diff = shotDiff >= 0 ? std::clamp(shotDiff, 0, 2) : DIFF_NORMAL;
            gCfg.scenery = 0;
        }
        PlatformStartKeyInput(GetWindowHandle());
    } else {
        gCfg.paws = startPaws;
        if (shotDiff >= 0) gCfg.diff = std::clamp(shotDiff, 0, DIFF_COUNT - 1);
        if (shotScenery >= 0) gCfg.scenery = std::clamp(shotScenery, 0, (int)BIOME_COUNT);
        gKeepSettings = true;   // screenshots never write the player's settings
        if (shotCat >= 0) gCfg.cat = shotCat;
        if (shotToday) {   // a day half done, for pictures
            EnsureToday();
            gDaily.walks = 1; gDaily.perfects = 212; gDaily.streak = 44; gDaily.minutes = 6.5f; gDaily.rank = 1; gDaily.accuracy = 0.93f; gDaily.places = 5;
            for (int i = 0; i < 3; i++) if (GoalMet(gGoals[i])) gDaily.done |= 1 << i;
        }
        if (shotFish >= 0) gProgress.fish = shotFish;
        if (shotXp >= 0) gProgress.xp = shotXp;
        // Screenshots never touch the real library; the menu gets a sample shelf instead.
        static const char* kSample[6] = { "Sunday Morning Tea", "Rooftop Lullaby", "Paper Lanterns", "Tiny Planet Waltz", "Rain on the Greenhouse", "Marmalade Skies" };
        static const float kSampleBest[6] = { 0.97f, 0.91f, -1.0f, 0.82f, 0.70f, -1.0f };
        for (int i = 0; i < 6; i++) {
            SongEntry e;
            e.path = kSample[i];
            e.name = kSample[i];
            e.duration = 150.0f + 23.0f * i;
            e.best[1] = kSampleBest[i];
            e.pawsBest[1] = i % 3 == 1 ? 0.93f : -1.0f;
            gLibrary.push_back(e);
        }
        for (int k = 0; k < shotQueue && k < 6; k++) gQueue.push_back(kSample[(k * 2 + 1) % 6]);
        SongEntry demo;
        demo.path = kDemoKey;
        demo.name = "Demo track";
        demo.duration = 49.0f;
        gLibrary.push_back(demo);
        SongEntry guide;
        guide.path = kTutorialKey;
        guide.name = "How to play";
        guide.duration = 49.0f;
        gLibrary.insert(gLibrary.begin(), guide);
        gMenuSel = shotPick >= 0 ? std::clamp(shotPick, 0, (int)gLibrary.size() - 1) : 2;
        if (shotPick >= 0) gLobbyWant = gLibrary[gMenuSel].path;
    }

    if (!gSim || !gUnlockAll) CheckEquipped();
    gCfg.cat = std::clamp(gCfg.cat, 0, kCatCount - 1);
    BuildShapes();
    ShowEquipped();
    UpdateCanvas();

    // Frame pacing is done here rather than left to v-sync (which drivers can
    // switch off, letting the loop spin a whole core) or to raylib's limiter
    // (which busy-waits). The game sleeps precisely until the next frame is due.
    static int refresh = gSim ? 0 : GetMonitorRefreshRate(GetCurrentMonitor());
    if (refresh < 30) refresh = 60;
    static double frameStart = NowSeconds(), nextFrame = frameStart;

    static int shotFrames = 0, shotHold = -1;
    if (gSim) {
        gCfg.watch = true;
        if (shotView == "intro") { gState = ST_INTRO; intro::Start((float)shotAt, shotLook, shotEnd); }
        else if (shotView == "wardrobe") gState = ST_WARDROBE;
        else if (shotView == "songs") gState = ST_SONGS;
        else if (shotView == "settings") gState = ST_SETTINGS;
        else if (shotView == "album") { gState = ST_ALBUM; gBakeCards = true; gAlbumSel = std::clamp(shotHomeSel, 0, kPlaces - 1); }
        else if (shotView == "home") {
            gState = ST_HOME; gHomeTab = std::min(HOME_SLOTS - 1, shotHomeTab); gHomeSel = shotHomeSel;
            if (shotDoing >= 0) {   // the cat already settled into something (0 sit, 2 nap, 3 play, 4 window, 5 plant, 6 lamp, 7 eat, 8 purr)
                if (shotDoing == DO_PET) PetCat(); else RoomDo(shotDoing, 999.0f);
                gRoom.length = 999.0f;
                if (shotDoing != DO_PET) { gRoom.pos = gRoom.goal; gRoom.yaw = gRoom.goalYaw; gRoom.arrived = true; gRoom.useVia = false; gRoom.since = 0.0f; }
                gRoom.sit = shotDoing == DO_SIT || shotDoing == DO_WINDOW || shotDoing == DO_LAMP || shotDoing == DO_PET || shotDoing == DO_SNIFF ? 1.0f : 0.0f;
                gRoom.sleep = shotDoing == DO_NAP ? 1.0f : 0.0f;
                gRoom.eat = shotDoing == DO_EAT ? 1.0f : 0.0f;
            }
        }
        else if (shotView == "calibrate") {   // --tab picks the phase
            gState = ST_CALIBRATE;
            gCal.phase = std::min(2, gWardrobeTab);
            if (gCal.phase == 1) { gCal.late.assign(7, 0.05f); gMetroCount.store(9); }
            if (gCal.phase == 2) { gCal.enough = true; gCal.median = 0.062f; gCal.spread = 0.012f; gCal.suggest = 60; }
        }
        else if (shotView != "menu") {
            gWantTutorial = shotView == "tutorial";
            if (songPaths.size() > 1) { gQueue = songPaths; BeginLoadWalk(); }
            else BeginLoad(songPath, songPath.empty());
            FinishLoad();
            if (gState != ST_PLAYING) printf("load failed: %s\n", gError.c_str());
        }
    } else if (robotLog) {
        if (gLog) fprintf(gLog, "window in front: %s\n", PlatformFocusWindow(GetWindowHandle()) ? "yes" : "NO");
        if (robotCalibrate) gState = ST_CALIBRATE;
        else if (songPath.empty()) { gWantTutorial = robotLesson; BeginLoad("", true); }
        else if (songPaths.size() > 1) { gQueue = songPaths; BeginLoadWalk(); }
        else BeginLoad(songPath, false);
    } else if (songPaths.size() > 1) {
        gQueue = songPaths;
        BeginLoadWalk();
    } else if (!songPath.empty()) {
        BeginLoad(songPath, false);
    } else if (startPaws) {
        gCfg.watch = false;
        BeginLoad("", true);
    } else if (gCfg.motion > 0) {   // nothing to open: the film, unless the player wants things still
        gState = ST_INTRO;
        intro::Start();
    }
    std::thread robot;
    if (gLog) robot = std::thread(robotCalibrate ? RobotCalibrate : RobotThread, GetWindowHandle());
    static const double robotStart = NowSeconds();
    static double robotDone = 0.0, slowest = 0.0, frameSum = 0.0;
    static int frameCount = 0, slowFrames = 0;

    [[maybe_unused]] static bool quit = false;   // the browser never quits
    // One frame of the game: run in a loop here, or once per animation frame by the browser.
    static auto frame = []() {
        float dt = 1.0f / 60.0f;
        if (!gSim) {
            // Wait until this frame is due: up to 120 a second while playing, 60 in
            // menus, 30 when the window is in the background.
            const bool playing = gState == ST_PLAYING || gState == ST_COUNTDOWN;
            const int most = gCfg.fps == 0 ? 60 : gCfg.fps == 1 ? 120 : 240;
            const int cap = !GameFocused() ? 30 : std::min(refresh, playing ? most : 60);
            gPlayer.gain.store(gCfg.music / 10.0f * (InLobby() ? 0.85f * gLobbyGain : 1.0f), std::memory_order_relaxed);
            nextFrame += 1.0 / cap;
            double now = NowSeconds();
            if (nextFrame < now - 0.05) nextFrame = now;   // fell behind: start over instead of catching up
            PlatformSleep(nextFrame - now);
            now = NowSeconds();
            dt = (float)std::clamp(now - frameStart, 0.0005, 0.1);
            if (gLog && gState == ST_PLAYING) {   // how evenly frames arrive while playing
                const double frame = now - frameStart;
                frameSum += frame; frameCount++;
                slowest = std::max(slowest, frame);
                slowFrames += frame > 0.020;
            }
            frameStart = now;
        }
        gUiDt = dt;
        UpdateCanvas();
        gFrameState = gState;

        if (!gSim) {
            if (IsKeyPressed(KEY_F11)) ToggleBorderlessWindowed();
            if (IsFileDropped()) {
                FilePathList files = LoadDroppedFiles();
                if (files.count > 0 && (gState == ST_INTRO || gState == ST_MENU || gState == ST_SONGS || gState == ST_READY || gState == ST_RESULTS)) {
                    if (PlatformIsFolder(files.paths[0])) { UseFolder(files.paths[0]); gState = ST_SONGS; }
                    else {   // songs go on the shelf, and the song list opens on them
                        std::vector<std::string> dropped;
                        for (unsigned k = 0; k < files.count; k++) dropped.push_back(files.paths[k]);
                        AddSongs(dropped);
                        gState = ST_SONGS;
                    }
                }
                UnloadDroppedFiles(files);
            }
        }

#ifdef __EMSCRIPTEN__
        TakeWebSongs();
#endif

        double t = gPausedAt;
        gLaneInput = gState == ST_PLAYING;
        switch (gState) {
            case ST_LOADING:
#ifdef __EMSCRIPTEN__
                if (gWebLoad.pending && --gWebLoad.wait <= 0) { gWebLoad.pending = false; LoadWorker(gWebLoad.path, gWebLoad.demo); }
#endif
                if (gJob.stage.load() == 3) FinishLoad();
                break;
            case ST_PLAYING:
                if (gSim) gSimTime += dt * PlayRate(); else SyncClock();
                t = SongTime();
                UpdatePlaying(t);
                if (gState == ST_PLAYING && !gSim && (Key(KEY_ESCAPE) || Key(KEY_P) || !GameFocused())) {
                    if (gLog) fprintf(gLog, "pause at %.2f s (%s)\n", t, GameFocused() ? "key" : "WINDOW LOST FOCUS");
                    gPlayer.playing.store(false);
                    gPausedAt = t;
                    memset(gHeld, 0, sizeof(gHeld));
                    gState = ST_PAUSED;
                }
                break;
            case ST_COUNTDOWN:
                gCountdown -= dt;
                if (gCountdown <= 0.0f) { ResumePlayback(); gState = ST_PLAYING; }
                break;
            case ST_CALIBRATE:
                UpdateCalibration(dt);
                break;
            case ST_HOME:
                UpdateRoomCat(dt);
                break;
            case ST_INTRO:
                if (!gSim && (GetKeyPressed() || IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || PadMenu(KEY_ENTER) || PadMenu(KEY_ESCAPE))) intro::Skip();
                intro::Update(dt);
                if (intro::Done()) gState = gFrameState = ST_MENU;
                break;
            default: break;
        }
        if (gState != ST_PLAYING) { LaneKeyEvent drop[32]; while (PlatformPollKeys(drop, 32) == 32) {} }

        const double lobbyT = UpdateLobby(dt);
        if (gLobbyLive) t = lobbyT;
        UpdateScene(dt, t);

        if (gLog && robotCalibrate) {
            if (gRobotFinished || NowSeconds() - robotStart > 60.0) quit = true;
        } else if (gLog) {   // end-to-end test: report once the walk is over, or give up
            const bool timedOut = NowSeconds() - robotStart > std::max(120.0, gSong.duration + 60.0);
            if ((gState == ST_RESULTS || timedOut) && robotDone == 0.0) {
                robotDone = NowSeconds();
                const double played = std::max(1.0, robotDone - robotStart);
                fprintf(gLog, "\n%s\n", timedOut ? "TIMED OUT before the song ended" : "song finished");
                if (timedOut) fprintf(gLog, "state %d, window focused: %s\n", (int)gState, GameFocused() ? "yes" : "no");
                fprintf(gLog, "keys: %d sent, %d blocked (window not in front); read through %s; lane keys %s %s %s %s; chords %s; %d notes in the chart played\n",
                        gRobotSent.load(), gRobotBlocked.load(), gRawKeys ? "the raw input thread" : "per-frame polling", ActionKey(0), ActionKey(1), ActionKey(2), ActionKey(3),
                        gCfg.chords ? "on" : "off", gChart ? (int)gChart->time.size() : 0);
                fprintf(gLog, "timing: %d hits, sent vs measured differs by %.2f ms on average, %.2f ms at worst\n", gHitErrorCount,
                        gHitErrorCount ? gHitErrorSum / gHitErrorCount : 0.0, gHitErrorMax);
                fprintf(gLog, "result: score %d, %d purrfect, %d nice, %d ok, %d miss, best streak %d, accuracy %.1f%%\n", gScore, gCount[0], gCount[1], gCount[2],
                        gCount[3], gMaxCombo, Accuracy() * 100.0f);
                fprintf(gLog, "music: %s (correlation %.2f), hit sounds moved %+d semitones; catnip time %d time(s)\n", kKeyName[gSong.keyMinor ? 1 : 0][gSong.keyTonic],
                        gSong.keyConfidence, gKeyShift, gCatnipCount);
                fprintf(gLog, "pause and resume: %s\n", gRobotPauseSeen == 1 ? "paused when checked, then resumed" : gRobotPauseSeen == -1 ? "DID NOT PAUSE" : "not reached");
                fprintf(gLog, "audio: %llu callbacks (%.0f per second), %.0f frames per second for a %d Hz stream\n", (unsigned long long)gAudioCallbacks.load(),
                        gAudioCallbacks.load() / played, gAudioFrames.load() / played, gPlayer.sampleRate.load());
                fprintf(gLog, "audio: %.1f s of the song sent to the device, %.0f%% of it above silence; %llu sound effects started\n",
                        (double)gAudioSongFrames.load() / gPlayer.sampleRate, 100.0 * gAudioLoudFrames.load() / std::max<uint64_t>(1, gAudioSongFrames.load()),
                        (unsigned long long)gSfxStarted.load());
                fprintf(gLog, "audio: the limiter rounded off %llu samples (%.3f%% of what was sent)\n", (unsigned long long)gAudioLimited.load(),
                        100.0 * gAudioLimited.load() / std::max<uint64_t>(1, gAudioFrames.load() * 2));
                fprintf(gLog, "clock: %d checks against the audio thread, drift %.2f ms on average, %.2f ms at worst, %d resyncs\n", gClockChecks,
                        gClockChecks ? gClockDriftSum / gClockChecks * 1000.0 : 0.0, gClockDriftMax * 1000.0, gClockSnaps);
                fprintf(gLog, "frames while playing: %d, %.2f ms on average (%.0f per second), slowest %.1f ms, %d over 20 ms\n", frameCount,
                        frameCount ? frameSum / frameCount * 1000.0 : 0.0, frameCount ? frameCount / frameSum : 0.0, slowest * 1000.0, slowFrames);
                fprintf(gLog, "camera: pushed at most %.2f sideways, %.2f up or down, %.1f degrees of roll, %.1f degrees of zoom; at rest now: %s\n", gRigMax[0],
                        gRigMax[1], gRigMax[2] * 57.2958f, gRigMax[3],
                        std::fabs(gRig.x) + std::fabs(gRig.y) + std::fabs(gRig.roll) + std::fabs(gRig.zoom) < 0.05f ? "yes" : "NO");
                fprintf(gLog, "unlocked by this walk: %d item(s)", (int)gNewUnlocks.size());
                for (int index : gNewUnlocks) fprintf(gLog, "  [%s]", kItems[index].name);
                fprintf(gLog, "\npaid: %d fish and %d xp for the walk, %d fish for levels reached (level %d -> %d)", gEarn.fish, gEarn.xp, gEarn.levelFish,
                        gEarn.levelBefore, gEarn.levelAfter);
                fprintf(gLog, "\nnow: level %d, %d xp, %d fish", LevelOf(gProgress.xp), gProgress.xp, gProgress.fish);
                if (gSegStart.size() > 1) {
                    fprintf(gLog, "\nlong walk: %d songs, %.1f s in all, %d notes on this difficulty, %d bars;", (int)gSegStart.size(), gSong.duration,
                            (int)gSong.charts[gCfg.diff].time.size(), (int)gSong.bars.size());
                    for (size_t k = 0; k < gSegStart.size(); k++) fprintf(gLog, "  [%s from %.1f s]", gSegName[k].c_str(), gSegStart[k]);
                }
                fprintf(gLog, "\npostcards: this walk earned %d stamp(s); now %d of %d places, %d of %d stamps; seconds in each place:", gEarn.newStamps, CardCount(), kPlaces,
                        StampCount(), kPlaces * 3);
                for (int i = 0; i < kPlaces; i++) if (gWalkSeen[i] > 0.0f) fprintf(gLog, "  [%s %.1f s, %.1f s by night]", kVariantName[i / 3][i % 3], gWalkSeen[i], gWalkNight[i]);
                EnsureToday();
                fprintf(gLog, "\ntoday (day %d):", gDaily.day);
                for (int i = 0; i < 3; i++) fprintf(gLog, "  [%s: %s, %d fish]", GoalText(gGoals[i]), (gDaily.done >> i) & 1 ? "done" : "open", gGoals[i].fish);
                fprintf(gLog, "  this walk finished %d goal(s) for %d fish; bonus paid: %s", gEarn.goals, gEarn.goalFish, gDaily.done & 8 ? "yes" : "no");
                if (gTutorial) fprintf(gLog, "\nlesson: parts repeated %d %d %d %d %d times; first-time thank-you %d fish; finished flag %d", gTutorialTries[0], gTutorialTries[1],
                                       gTutorialTries[2], gTutorialTries[3], gTutorialTries[4] + gTutorialTries[5], gEarn.lessonFish, gProgress.guided);
                fprintf(gLog, "\nprogress now: %d song(s), %d purrfect, best streak %d, best rank %d, places mask %d\n", gProgress.songs, gProgress.perfects,
                        gProgress.bestStreak, gProgress.bestRank, gProgress.places);
                if (const SongEntry* e = FindSong(gSongPath)) fprintf(gLog, "library: \"%s\" best on difficulty %d: %.4f, score %d\n", e->name.c_str(), gCfg.diff, e->Best(gCfg.diff), e->Score(gCfg.diff));
                fflush(gLog);
            }
            if (robotDone > 0.0 && gRobotPractice && (gRobotFinished || NowSeconds() - robotDone > 120.0)) {
                fprintf(gLog, "practice: timing page opened: %s; part offered %d of %d (the worst); speed choice %d; started: %s; runs %d; best %.1f%%; paused: %s; "
                              "back on the timing page: %s; the walk's results restored: %s; playback speed now %.2f\n",
                        gPracticeCheck.page == 1 ? "yes" : "NO", gPracticeCheck.part + 1, (int)gParts.size(), gPracticeCheck.speed, gPracticeCheck.started ? "yes" : "NO",
                        gPracticeRuns, gPracticeCheck.part >= 0 && gPracticeCheck.part < (int)gPracticeBest.size() ? gPracticeBest[gPracticeCheck.part] * 100.0f : -1.0f,
                        gPracticeCheck.paused ? "yes" : "NO", gPracticeCheck.back ? "yes" : "NO", gPracticeCheck.restored ? "yes" : "NO", PlayRate());
                quit = true;
            } else if (robotDone > 0.0 && !gRobotPractice && (gRobotFinished || NowSeconds() - robotDone > 20.0)) {
                fprintf(gLog, "shop: wardrobe opened: %s; tried on hat %d while it was not owned; fish %d -> %d; owned mask %u -> %u; wearing hat %d; back in menu: %s\n",
                        gShop.inWardrobe ? "yes" : "NO", gShop.triedOn, gShop.fishBefore, gShop.fishAfter, gShop.ownedBefore, gShop.ownedAfter, gShop.hat,
                        gShop.backInMenu ? "yes" : "NO");
                fprintf(gLog, "home: opened: %s; the room showed rug %d while it was not owned; fish %d -> %d; rug placed %d; owned mask %u\n", gShop.inHome ? "yes" : "NO",
                        gShop.homeLooked, gShop.homeFishBefore, gShop.homeFishAfter, gShop.homeRug, gShop.homeOwned);
                fprintf(gLog, "home: treat given with G: fish %d -> %d; the cat walked to its bowl and ate: %s (%.2f from the spot); petted with P: %s\n",
                        gShop.treatFishBefore, gShop.treatFishAfter, gShop.ate ? "yes" : "NO", gShop.atBowl, gShop.petted ? "yes" : "NO");
                quit = true;
            }
        }

        if (!gSim && (IsWindowMinimized() || PlatformWindowMinimized(GetWindowHandle()))) {   // nothing to show: keep the events flowing and doze
            PollInputEvents();
            PlatformSleep(0.1);
            return;
        }

        if (gBakeCards && gState == ST_ALBUM) BakePostcards();
        if (gState == ST_INTRO) intro::Render(gVW * gPixel, gVH * gPixel); else intro::Free();
        BeginTextureMode(gCanvas);
        DrawFrame(t);
        EndTextureMode();

        if (gSim) {
            shotFrames++;
            if (shotHold < 0 && shotView == "intro") shotHold = 0;   // the film is a function of time: --at is the moment
            if (shotHold < 0) {
                const bool timed = shotView == "play" || shotView == "pause" || shotView == "results" || shotView == "tutorial" || shotView == "timing" ||
                                   shotView == "practice";
                if (gState == ST_MENU || gState == ST_SONGS || gState == ST_WARDROBE || gState == ST_SETTINGS || gState == ST_CALIBRATE || gState == ST_HOME || gState == ST_ALBUM || !timed ? shotFrames >= 180 : gSimTime >= shotAt) {
                    if (shotView == "pause") { gPausedAt = t; gState = ST_PAUSED; shotHold = 40; }
                    else if (shotView == "results") { FinishGame(); shotHold = 90; }
                    else if (shotView == "timing" || shotView == "practice") {
                        FinishGame();
                        gResultsPage = 1;
                        float worst = 2.0f;
                        for (size_t k = 0; k < gParts.size(); k++)
                            if (PartAccuracy(gParts[k]) < worst) { worst = PartAccuracy(gParts[k]); gPracticePart = (int)k; }
                        if (shotHomeSel >= 0) gPracticePart = std::clamp(shotHomeSel, 0, (int)gParts.size() - 1);   // --home-sel doubles as the part to show
                        if (shotView == "practice") { gPracticeSpeed = 1; StartPractice(); shotHold = 320; }
                        else shotHold = 90;
                    }
                    else shotHold = 0;
                }
            } else if (shotHold > 0) {
                shotHold--;
            }
            if (shotHold == 0) {
                Image image = {};
                if (gState == ST_INTRO) {   // as on screen: the film, smooth, over the big pixels
                    RenderTexture2D whole = LoadRenderTexture(gVW * gPixel, gVH * gPixel);
                    BeginTextureMode(whole);
                    DrawTexturePro(gCanvas.texture, Rectangle{ 0, 0, (float)gVW, -(float)gVH }, Rectangle{ 0, 0, (float)(gVW * gPixel), (float)(gVH * gPixel) }, Vector2{ 0, 0 }, 0.0f, WHITE);
                    intro::Present(gVW * gPixel, gVH * gPixel);
                    EndTextureMode();
                    image = LoadImageFromTexture(whole.texture);
                    ImageFlipVertical(&image);
                    UnloadRenderTexture(whole);
                } else {
                    image = LoadImageFromTexture(gCanvas.texture);
                    ImageFlipVertical(&image);
                    ImageResizeNN(&image, image.width * gPixel, image.height * gPixel);
                }
                // With --seq, several frames are saved a few frames apart: name_0.png, name_1.png, ...
                std::string path = shotPath;
                if (seqLeft > 0 || seqIndex > 0) path = path.substr(0, path.rfind('.')) + TextFormat("_%d.png", seqIndex);
                ExportImage(image, path.c_str());
                UnloadImage(image);
                if (seqLeft > 0) { seqLeft--; seqIndex++; shotHold = seqStep; }
                else quit = true;
            }
        } else {
            BeginDrawing();
            ClearBackground(BLACK);
            DrawTexturePro(gCanvas.texture, Rectangle{ 0, 0, (float)gVW, -(float)gVH },
                           Rectangle{ 0, 0, (float)(gVW * gPixel), (float)(gVH * gPixel) }, Vector2{ 0, 0 }, 0.0f, WHITE);
            if (gState == ST_INTRO) intro::Present(gVW * gPixel, gVH * gPixel);
            EndDrawing();
        }
    };
#ifdef __EMSCRIPTEN__
    emscripten_set_main_loop([] { frame(); }, 0, true);   // never returns
#else
    while (!quit && (gSim || !WindowShouldClose())) frame();
#endif

    gRobotStop = true;
    if (robot.joinable()) robot.join();
    if (gLog) fclose(gLog);
    gPlayer.playing.store(false);
    if (gJob.thread.joinable()) gJob.thread.join();
    gPlayer.pcm.Free();
    gJob.pcm.Free();
    if (!gSim) {
        SaveSettings();
        PlatformStopKeyInput();
        if (gPlayer.hasStream) UnloadAudioStream(gPlayer.stream);
        CloseAudioDevice();
    }
    CloseWindow();
    return 0;
}
