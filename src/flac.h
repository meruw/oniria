// FLAC decoding. The prebuilt raylib is compiled without it, so it comes from
// dr_flac (public domain or MIT-0), which raylib itself uses when built with it.
#pragma once

#include <cstddef>
#include <cstdint>

// Decodes a whole FLAC file in memory to interleaved 16-bit samples. The
// returned buffer comes from malloc, so whoever takes it frees it with free().
int16_t* DecodeFlac(const void* data, size_t size, unsigned* channels, unsigned* sampleRate, uint64_t* frames);
