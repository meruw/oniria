// Offline music analysis: turns decoded PCM into playable charts and
// per-frame envelopes that drive the visuals. No dependency on raylib.
#pragma once

#include "melody.h"

#include <cstddef>
#include <cstdint>
#include <vector>

enum Difficulty { DIFF_GENTLE = 0, DIFF_NORMAL = 1, DIFF_INTENSE = 2, DIFF_COUNT = 3 };

// Notes sorted by time. Chord members share the same time and sit next to each other.
struct Chart {
    std::vector<double>  time;   // seconds from the start of the song
    std::vector<uint8_t> lane;   // 0..3
    std::vector<float>   hold;   // seconds to keep the key down after the hit; 0 for an ordinary note
    std::vector<uint8_t> tune;   // 1 for a note of the melody, whose lane goes up and down with its pitch; may be left empty
};

struct SongAnalysis {
    Chart charts[DIFF_COUNT];

    // Envelopes sampled every `hop` seconds; sample i describes time envOffset + i * hop.
    std::vector<float> low, mid, high;   // band loudness, roughly 0..1
    std::vector<float> pulse;            // bass onset strength, 0..1 (kick drum hits)

    std::vector<LeadNote> lead;          // the line a listener would sing along to, note by note

    // Beat grid, in the same time base as the notes. Empty when the music has
    // no steady pulse to follow; the charts then fall back to onsets alone.
    std::vector<double> beats;           // every beat, in seconds
    std::vector<double> bars;            // the first beat of every bar (four beats a bar)
    std::vector<float>  barEnergy;       // per bar: how intense that part of the song is, 0..1 by rank
    std::vector<int>    barRepeats;      // per bar: an earlier bar it sounds like, or -1
    double bpm = 0.0;
    float  beatConfidence = 0.0f;        // how clearly onsets fall on the beats (about 1 = not at all)

    // The key, from how much of the song's energy falls on each of the twelve
    // pitch classes. A minor key and its relative major share their notes.
    int   keyTonic = 0;                  // 0 = C, 1 = C sharp, ... 11 = B
    bool  keyMinor = false;
    float keyConfidence = 0.0f;          // correlation with the key profile, -1..1
    double hop       = 0.008;
    double envOffset = 0.0;
    double duration  = 0.0;
};

// For checking charts against the music (--analyze --dump-flux): when this
// points somewhere, AnalyzeSong also fills in what it measured.
struct AnalysisDebug {
    double frameSec = 0.0, timeOffset = 0.0;
    std::vector<float> flux[3];        // per frame, how much each band rose, against what is typical at an onset in this song
    std::vector<float> candTime, candStrength, candV[3];   // every onset candidate and its band profile
};
extern AnalysisDebug* gAnalysisDebug;

// `pcm` is interleaved 16-bit audio. Returns false if the audio is too short to analyze.
bool AnalyzeSong(const int16_t* pcm, size_t frames, int channels, int sampleRate, SongAnalysis& out);

// Built-in synthesized track (stereo interleaved), so the game is playable without any file.
void SynthDemoTrack(std::vector<int16_t>& stereo, int& sampleRate);

// Length of a sixteenth note in the demo track; used by the timing self-test.
double DemoSixteenthSeconds();
