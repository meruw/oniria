#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO   // files are read by the game itself, which handles non-ASCII paths
#ifdef _MSC_VER
#pragma warning(push, 0)   // someone else's code: its warnings are not ours to fix
#endif
#include "dr_flac.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include "flac.h"

int16_t* DecodeFlac(const void* data, size_t size, unsigned* channels, unsigned* sampleRate, uint64_t* frames)
{
    drflac_uint64 count = 0;
    // No allocation callbacks: dr_flac then uses malloc, so the buffer can be freed with free().
    drflac_int16* pcm = drflac_open_memory_and_read_pcm_frames_s16(data, size, channels, sampleRate, &count, nullptr);
    *frames = pcm ? (uint64_t)count : 0;
    return pcm;
}
