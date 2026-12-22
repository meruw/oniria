// Finds the line a listener would sing along to: a voice, or the lead that
// takes its place. See melody.cpp for how.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// One note of the line, or one syllable of a voice.
struct LeadNote {
    double time = 0.0, end = 0.0;   // seconds from the start of the song
    float  pitch = 0.0f;            // octaves above 1 Hz: a semitone is 1/12
    float  clarity = 0.0f;          // 0..1: how well it can be told from everything else that plays
};

// `pcm` is interleaved 16-bit audio. Does not depend on the beat.
std::vector<LeadNote> FindLead(const int16_t* pcm, size_t frames, int channels, int sampleRate);
