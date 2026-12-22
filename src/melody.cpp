// The line a listener would sing along to.
//
// Drums are easy to hear in a spectrum: everything rises at once. A voice is
// not. It swells rather than strikes, wavers, slides from note to note, and
// sings several syllables on one pitch. So the voice is followed first and cut
// into notes afterwards:
//
//  1. The song is thinned out to 11 kHz and seen through a long window (93 ms),
//     which tells close pitches apart. What the two channels do not share is
//     taken away: voices and leads are mixed to the middle, pads and echoes to
//     the sides.
//  2. For every moment, each pitch is given what its harmonics add up to.
//  3. The best path through those, one that would rather glide than jump, is
//     the line (the method of Salamon and Gomez's Melodia, much simplified).
//  4. Where the line stands out it is being sung. It is cut where the pitch
//     moves to another note, where the sound swells again after a consonant,
//     and where the vowel changes.
//  5. The long window that tells pitches apart blurs when they begin. So each
//     start is found again through a window a quarter as long, listening only
//     to the harmonics of the note that is now known, less what sounds between
//     them, which is the drums.
#include "melody.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#ifndef __EMSCRIPTEN__
#include <thread>
#endif

namespace {

const double kPi = 3.14159265358979323846;
const int kSize = 1024, kHalf = kSize / 2, kBits = 10;
const int kSteps = 48;            // states an octave: quarters of a semitone
const int kStates = 154;          // from kLowest up a little over three octaves
const double kLowest = 110.0;     // Hz
const int kHarmonics = 10;

float Rank(std::vector<float> v, double p)
{
    if (v.empty()) return 0.0f;
    const size_t k = (size_t)(p * (double)(v.size() - 1));
    std::nth_element(v.begin(), v.begin() + (std::ptrdiff_t)k, v.end());
    return v[k];
}

// Base-two logarithm, good to about a hundredth: plenty for levels, and it is asked for millions of times.
inline float FastLog2(float v)
{
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    const float e = (float)((int)(bits >> 23) - 127);
    bits = (bits & 0x7FFFFFu) | 0x3F800000u;
    float m;
    std::memcpy(&m, &bits, 4);
    return e + (-0.33582878f * m + 2.0f) * m - 1.65871022f;
}

// Runs work(from, to) over 0..count, split over a few threads where there are any.
template <class Work> void Share(size_t count, const Work& work)
{
#ifndef __EMSCRIPTEN__
    const size_t parts = std::min<size_t>(4, std::max(1u, std::thread::hardware_concurrency()));
    if (parts > 1 && count >= 64) {
        std::vector<std::thread> others;
        for (size_t p = 1; p < parts; p++) others.emplace_back([&work, count, parts, p] { work(count * p / parts, count * (p + 1) / parts); });
        work(0, count / parts);
        for (std::thread& t : others) t.join();
        return;
    }
#endif
    work(0, count);
}

struct Fourier {
    float window[kSize], cosT[kSize], sinT[kSize];   // the turns of each pass side by side: those of a pass of size h from h on
    uint16_t rev[kSize];
    Fourier()
    {
        for (int i = 0; i < kSize; i++) {
            window[i] = (float)(0.5 - 0.5 * std::cos(2.0 * kPi * i / (kSize - 1)));
            int r = 0;
            for (int b = 0; b < kBits; b++) if (i & (1 << b)) r |= 1 << (kBits - 1 - b);
            rev[i] = (uint16_t)r;
        }
        for (int h = 1; h < kSize; h <<= 1)
            for (int j = 0; j < h; j++) { cosT[h + j] = (float)std::cos(kPi * j / h); sinT[h + j] = (float)-std::sin(kPi * j / h); }
    }
    void Run(float* re, float* im) const
    {
        for (int h = 1; h < kSize; h <<= 1) {
            const float* c = cosT + h;
            const float* d = sinT + h;
            for (int s = 0; s < kSize; s += 2 * h) {
                float *ra = re + s, *ia = im + s, *rb = ra + h, *ib = ia + h;
                for (int j = 0; j < h; j++) {
                    const float tr = rb[j] * c[j] - ib[j] * d[j], ti = rb[j] * d[j] + ib[j] * c[j];
                    rb[j] = ra[j] - tr; ib[j] = ia[j] - ti;
                    ra[j] += tr;        ia[j] += ti;
                }
            }
        }
    }
};

} // namespace

std::vector<LeadNote> FindLead(const int16_t* pcm, size_t frames, int channels, int sampleRate)
{
    std::vector<LeadNote> notes;
    if (!pcm || channels < 1 || sampleRate < 8000) return notes;
    const int dec = std::max(1, (int)std::lround(sampleRate / 11025.0));
    const double fs = (double)sampleRate / dec;
    const size_t n = frames / (size_t)dec;
    const int hop = std::max(16, (int)std::lround(fs * 0.010));
    if (n < (size_t)kSize * 8) return notes;
    const size_t nf = (n - kSize) / (size_t)hop + 1;
    const double frameSec = hop / fs, binHz = fs / kSize;
    const double centre = 0.5 * kSize / fs - 0.018;   // the middle of the window, less what a swell is found late by (measured on songs whose syllables are known)

    // Middle and sides at 11 kHz, through a low-pass that keeps cymbals from folding down into the voice.
    std::vector<float> mid(n), side(n);
    {
        const int taps = dec > 1 ? 8 * dec : 1;
        std::vector<float> fir((size_t)taps);
        double sum = 0.0;
        for (int i = 0; i < taps; i++) {
            const double x = i - 0.5 * (taps - 1), c = 0.42 / dec * 2.0;   // cut at 0.42 of the new rate
            const double s = std::fabs(x) < 1e-9 ? c : std::sin(kPi * c * x) / (kPi * x);
            fir[(size_t)i] = (float)(taps > 1 ? s * (0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / taps)) : 1.0);
            sum += fir[(size_t)i];
        }
        for (float& v : fir) v = (float)(v / sum / 32768.0);
        Share(n, [&](size_t begin, size_t finish) {
        for (size_t i = begin; i < finish; i++) {
            const long long first = (long long)i * dec + (dec - taps) / 2;
            float l = 0.0f, r = 0.0f;
            const int k0 = (int)std::max(0LL, -first), k1 = (int)std::min((long long)taps, (long long)frames - first), right = channels > 1 ? 1 : 0;
            const int16_t* p = pcm + (first + k0) * channels;
            for (int k = k0; k < k1; k++, p += channels) { l += fir[(size_t)k] * p[0]; r += fir[(size_t)k] * p[right]; }
            mid[i] = 0.5f * (l + r);
            side[i] = 0.5f * (l - r);
        }
        });
    }

    // What each pitch's harmonics add up to, frame by frame.
    static const Fourier fourier;
    const int from = std::max(3, (int)(130.0 / binHz)), to = std::min(kHalf - 2, (int)(4300.0 / binHz)), bins = to - from;
    std::vector<float> salience(nf * (size_t)kStates, 0.0f), top(nf, 0.0f);
    std::vector<uint8_t> spectrum(nf * (size_t)bins, 0);   // the middle's level in each bin, in steps of 0.4 dB
    Share(nf, [&](size_t begin, size_t finish) {
        std::vector<float> re(kSize), im(kSize), level(kHalf);
        float weight[kHarmonics];
        for (int h = 0; h < kHarmonics; h++) weight[h] = std::pow(0.84f, (float)h);
        float likely[kStates];
        for (int j = 0; j < kStates; j++) likely[j] = std::exp(-0.16f * ((float)j / kSteps - 1.55f) * ((float)j / kSteps - 1.55f));
        for (size_t f = begin; f < finish; f++) {
            const size_t at = f * (size_t)hop;
            for (int i = 0; i < kSize; i++) {   // two real signals for the price of one
                re[fourier.rev[i]] = mid[at + (size_t)i] * fourier.window[i];
                im[fourier.rev[i]] = side[at + (size_t)i] * fourier.window[i];
            }
            fourier.Run(re.data(), im.data());
            for (int k = from - 1; k <= to; k++) {
                const float a = re[(size_t)k], b = im[(size_t)k], c = re[(size_t)(kSize - k)], d = im[(size_t)(kSize - k)];
                const float m = std::sqrt((a + c) * (a + c) + (b - d) * (b - d)), s = std::sqrt((b + d) * (b + d) + (a - c) * (a - c));
                level[(size_t)k] = std::max(0.0f, m - 0.9f * s);
            }
            uint8_t* kept = &spectrum[f * (size_t)bins];
            for (int k = from; k < to; k++) kept[k - from] = (uint8_t)std::min(255.0f, std::max(0.0f, 2.5f * (6.0206f * FastLog2(level[(size_t)k] + 1e-6f) + 60.0f)));
            float* sal = &salience[f * (size_t)kStates];
            float around = 0.0f;
            for (int k = from; k < std::min(to, from + 12); k++) around += level[(size_t)k];
            for (int k = from; k < to; k++) {
                // The average of the bins around, kept as it goes along: a peak has to stand above it.
                if (k + 12 < to) around += level[(size_t)k + 12];
                if (k - 13 >= from) around -= level[(size_t)k - 13];
                const float v = level[(size_t)k], l = level[(size_t)k - 1], r = level[(size_t)k + 1];
                const float mean = std::max(0.0f, around) / (float)(std::min(to - 1, k + 12) - std::max(from, k - 12) + 1);
                if (v <= l || v < r || v < 1.4f * mean) continue;
                const float bend = l - 2.0f * v + r, shift = bend < 0.0f ? 0.5f * (l - r) / bend : 0.0f;
                const float amp = std::sqrt(v - mean);   // a loud partial counts for more, but not for everything
                const float octave = FastLog2((float)((k + shift) * binHz / kLowest)) * kSteps;
                static const float kOver[kHarmonics] = { 0.0f, 48.0f, 76.078f, 96.0f, 111.452f, 124.078f, 134.753f, 144.0f, 152.156f, 159.452f };   // log2(h) in states
                for (int h = 0; h < kHarmonics; h++) {
                    const float x = octave - kOver[h];
                    if (x < -2.0f) break;
                    const int c = (int)std::lround(x);
                    for (int j = std::max(0, c - 2); j <= std::min(kStates - 1, c + 2); j++) sal[j] += amp * weight[h] * std::max(0.0f, 1.0f - 0.34f * std::fabs((float)j - x));
                }
            }
            for (int j = 0; j < kStates; j++) {   // where voices and leads are, gently
                sal[j] *= likely[j];
                top[f] = std::max(top[f], sal[j]);
            }
        }
    });
    const float typical = std::max(1e-6f, Rank(top, 0.9));

    // The best path. Moving within a semitone or so is free, further costs
    // more, and a leap to anywhere costs the same however far it is.
    std::vector<int16_t> path(nf);
    {
        const int kGlide = 9;
        const float kLeap = 2.6f;
        std::vector<int8_t> back(nf * (size_t)kStates, 0);   // how far away it came from; 127 for a leap from the best
        std::vector<int16_t> bestAt(nf, 0);
        std::vector<float> score((size_t)kStates, 0.0f), next((size_t)kStates);
        for (size_t f = 0; f < nf; f++) {
            const float* sal = &salience[f * (size_t)kStates];
            const float highest = f ? score[(size_t)bestAt[f - 1]] : 0.0f;
            float best[kStates];
            int come[kStates];
            for (int j = 0; j < kStates; j++) { best[j] = highest - kLeap; come[j] = 127; }
            for (int d = -kGlide; d <= kGlide && f; d++) {   // one distance at a time, for every pitch at once
                const float toll = 0.07f * (float)std::max(0, std::abs(d) - 1);
                const float* s = score.data() + d;
                for (int j = std::max(0, -d); j < std::min(kStates, kStates - d); j++) {
                    const float v = s[j] - toll;
                    come[j] = v > best[j] ? d : come[j];
                    best[j] = v > best[j] ? v : best[j];
                }
            }
            for (int j = 0; j < kStates; j++) {
                next[(size_t)j] = best[j] + 0.693147f * FastLog2(0.12f + sal[j] / typical);
                back[f * (size_t)kStates + (size_t)j] = (int8_t)come[j];
            }
            score.swap(next);
            int b = 0;
            for (int j = 1; j < kStates; j++) if (score[(size_t)j] > score[(size_t)b]) b = j;
            bestAt[f] = (int16_t)b;
            const float off = score[(size_t)b];
            for (float& v : score) v -= off;   // only the differences matter
        }
        int j = bestAt[nf - 1];
        for (size_t f = nf; f-- > 0; ) {
            path[f] = (int16_t)j;
            const int8_t d = back[f * (size_t)kStates + (size_t)j];
            if (f) j = d == 127 ? bestAt[f - 1] : j + d;
        }
    }

    // How the line sounds along the path: how clear it is, how loud, and with what vowel.
    std::vector<float> clear(nf), loud(nf), pitch(nf);
    std::vector<float> vowel(nf * (size_t)kHarmonics, 0.0f);
    float level10[256];
    for (int i = 0; i < 256; i++) level10[i] = std::pow(10.0f, ((float)i * 0.4f - 60.0f) * 0.1f);
    for (size_t f = 0; f < nf; f++) {
        const float* sal = &salience[f * (size_t)kStates];
        const int j = path[f];
        float sum = 0.0f;
        for (int i = 0; i < kStates; i++) sum += sal[i];
        // Against the average pitch: a line that is alone towers over it, noise does not.
        clear[f] = sum > 0.0f ? (sal[j] / typical) * std::min(1.0f, sal[j] / (sum / kStates) / 5.0f) : 0.0f;
        float y0 = j > 0 ? sal[j - 1] : 0.0f, y1 = sal[j], y2 = j + 1 < kStates ? sal[j + 1] : 0.0f;
        const float bend = y0 - 2.0f * y1 + y2;
        pitch[f] = ((float)j + (bend < 0.0f ? std::clamp(0.5f * (y0 - y2) / bend, -0.5f, 0.5f) : 0.0f)) / kSteps;
        const double f0 = kLowest * std::exp2(pitch[f]) / binHz;
        const uint8_t* kept = &spectrum[f * (size_t)bins];
        float power = 0.0f;
        for (int h = 1; h <= kHarmonics; h++) {
            const int k = (int)std::lround(f0 * h) - from;
            if (k < 1 || k + 1 >= bins) continue;
            const float db = (float)std::max(kept[k], std::max(kept[k - 1], kept[k + 1])) * 0.4f - 60.0f;
            vowel[f * (size_t)kHarmonics + (size_t)(h - 1)] = db;
            power += level10[std::max(kept[k], std::max(kept[k - 1], kept[k + 1]))];
        }
        loud[f] = 10.0f * std::log10(power + 1e-6f);
    }
    auto smooth = [&](std::vector<float>& v, int r) {
        std::vector<float> o(v.size());
        for (size_t i = 0; i < v.size(); i++) {
            float s = 0.0f; int c = 0;
            for (size_t k = i >= (size_t)r ? i - (size_t)r : 0; k <= std::min(v.size() - 1, i + (size_t)r); k++) { s += v[k]; c++; }
            o[i] = s / (float)c;
        }
        v.swap(o);
    };
    smooth(clear, 3);

    // Where the line is being sung: clear against the clearest moments of the
    // ten seconds around, with gaps shorter than a breath closed.
    std::vector<uint8_t> sung(nf, 0);
    {
        const size_t block = (size_t)std::max(1.0, 1.0 / frameSec);
        std::vector<float> peak;
        for (size_t b = 0; b * block < nf; b++) peak.push_back(Rank(std::vector<float>(clear.begin() + (std::ptrdiff_t)(b * block), clear.begin() + (std::ptrdiff_t)std::min(nf, (b + 1) * block)), 0.85));
        const float song = Rank(peak, 0.8);
        for (size_t f = 0; f < nf; f++) {
            const size_t b = f / block;
            float local = 0.0f;
            for (size_t k = b >= 5 ? b - 5 : 0; k <= std::min(peak.size() - 1, b + 5); k++) local = std::max(local, peak[k]);
            sung[f] = clear[f] >= std::max(0.42f * local, 0.45f * song);
        }
    }

    // Where a new note or syllable begins.
    const int w = std::max(2, (int)std::lround(0.05 / frameSec));
    std::vector<float> fresh(nf, 0.0f), a, b;
    for (size_t f = (size_t)(2 * w); f + (size_t)(2 * w) < nf; f++) {
        if (!sung[f] && !sung[f + (size_t)w]) continue;
        a.assign(pitch.begin() + (std::ptrdiff_t)(f - (size_t)(2 * w)), pitch.begin() + (std::ptrdiff_t)f);
        b.assign(pitch.begin() + (std::ptrdiff_t)f, pitch.begin() + (std::ptrdiff_t)(f + (size_t)(2 * w)));
        std::nth_element(a.begin(), a.begin() + w, a.end());
        std::nth_element(b.begin(), b.begin() + w, b.end());
        const float moved = std::fabs(b[(size_t)w] - a[(size_t)w]) * 12.0f;    // semitones
        float low = 1e9f, high = -1e9f;
        for (int k = 0; k <= 2 * w; k++) low = std::min(low, loud[f - (size_t)k]);
        for (int k = 0; k <= w + w / 2; k++) high = std::max(high, loud[f + (size_t)k]);
        const float swell = high - low;                                        // dB
        float change = 0.0f;                                                   // dB, harmonic by harmonic, the overall level aside
        float before[kHarmonics] = {}, after[kHarmonics] = {}, ma = 0.0f, mb = 0.0f;
        for (int h = 0; h < kHarmonics; h++) {
            for (int k = 1; k <= w; k++) { before[h] += vowel[(f - (size_t)k) * (size_t)kHarmonics + (size_t)h]; after[h] += vowel[(f + (size_t)k) * (size_t)kHarmonics + (size_t)h]; }
            before[h] /= (float)w; after[h] /= (float)w;
            ma += before[h] / kHarmonics; mb += after[h] / kHarmonics;
        }
        for (int h = 0; h < kHarmonics; h++) change += std::fabs((after[h] - mb) - (before[h] - ma)) / kHarmonics;
        const bool enters = !sung[f - (size_t)w] && sung[f + (size_t)w / 2];
        fresh[f] = std::min(1.5f, moved / 1.1f) + std::min(1.5f, std::max(0.0f, swell - 3.0f) / 5.0f) + std::min(1.0f, std::max(0.0f, change - 2.0f) / 5.0f) + (enters ? 0.8f : 0.0f);
    }
    smooth(fresh, 1);
    const int apart = std::max(3, (int)std::lround(0.095 / frameSec));
    std::vector<size_t> starts;
    for (size_t f = 2; f + 2 < nf; f++) {
        if (fresh[f] < 1.25f) continue;
        bool peak = true;
        for (int k = 1; k <= apart && peak; k++) peak = (f < (size_t)k || fresh[f] >= fresh[f - (size_t)k]) && (f + (size_t)k >= nf || fresh[f] > fresh[f + (size_t)k]);
        if (peak) starts.push_back(f);
    }
    for (size_t i = 0; i < starts.size(); i++) {
        const size_t s = starts[i], limit = i + 1 < starts.size() ? starts[i + 1] : nf;
        size_t e = s, quiet = 0;
        std::vector<float> p, c;
        for (size_t f = s; f < limit && quiet < (size_t)w; f++) {
            if (sung[f]) { quiet = 0; e = f; p.push_back(pitch[f]); c.push_back(clear[f]); } else quiet++;
        }
        if (p.size() < 5) continue;   // too short to have been sung
        LeadNote note;
        note.time = (double)s * frameSec + centre;
        note.end = (double)(e + 1) * frameSec + centre;
        note.pitch = Rank(p, 0.5) + (float)std::log2(kLowest);
        note.clarity = std::min(1.0f, Rank(c, 0.6));
        notes.push_back(note);
    }
    // When each note begins, closely. For every note the level of its harmonics
    // is followed in steps of 4 ms around the start found so far, and the start
    // is moved to where it steps up the most.
    {
        const int len = (int)std::lround(fs * 0.024), stride = std::max(1, (int)std::lround(fs * 0.004));
        const int reach = (int)std::lround(0.085 * fs / stride), side_ = (int)std::lround(0.045 * fs / stride), span = reach + side_;
        std::vector<float> shape((size_t)len);
        for (int i = 0; i < len; i++) shape[(size_t)i] = (float)(0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / len));
        Share(notes.size(), [&](size_t begin, size_t finish) {
        std::vector<float> level((size_t)(2 * span + 1)), wave((size_t)(4 * len));
        for (size_t which = begin; which < finish; which++) {
            LeadNote& note = notes[which];
            const long long at = (long long)std::llround(note.time * fs);
            if (at - (long long)span * stride - len < 0 || at + (long long)span * stride + len >= (long long)n) continue;
            const double f0 = std::exp2((double)note.pitch);
            std::fill(level.begin(), level.end(), 0.0f);
            for (int h = 1; h <= 8; h++) {
                if (f0 * h < 250.0 || f0 * (h + 0.5) > 4200.0) continue;
                for (int q = 0; q < 2; q++) {   // a wave at the harmonic, and one halfway to the next
                    const double w0 = 2.0 * kPi * f0 * (h + 0.5 * q) / fs;
                    for (int i = 0; i < len; i++) { wave[(size_t)(2 * q * len + i)] = shape[(size_t)i] * (float)std::cos(w0 * i); wave[(size_t)((2 * q + 1) * len + i)] = shape[(size_t)i] * (float)std::sin(w0 * i); }
                }
                for (int k = -span; k <= span; k++) {
                    const float* x = &mid[(size_t)(at + (long long)k * stride - len / 2)];
                    float mag[2];
                    for (int q = 0; q < 2; q++) {
                        const float *c = &wave[(size_t)(2 * q * len)], *d = c + len;
                        float re = 0.0f, im = 0.0f;
                        for (int i = 0; i < len; i++) { re += x[i] * c[i]; im += x[i] * d[i]; }
                        mag[q] = std::sqrt(re * re + im * im);
                    }
                    level[(size_t)(k + span)] += std::max(0.0f, mag[0] - 0.8f * mag[1]);
                }
            }
            float best = 0.0f, top_ = 1e-9f;
            int move = 0;
            for (float v : level) top_ = std::max(top_, v);
            for (int k = -reach; k <= reach; k++) {
                float before = 0.0f, after = 0.0f;
                for (int j = 1; j <= side_; j++) { before += level[(size_t)(k + span - j)]; after += level[(size_t)(k + span + j)]; }
                const float step = (after - before) / (float)side_ / top_ * (1.0f - 0.25f * std::fabs((float)k) / (float)reach);
                if (step > best) { best = step; move = k; }
            }
            if (best > 0.08f) note.time += (double)move * stride / fs;
        }
        });
        std::sort(notes.begin(), notes.end(), [](const LeadNote& x, const LeadNote& y) { return x.time < y.time; });
        std::vector<LeadNote> kept;   // two starts drawn to the same step are one note
        for (const LeadNote& note : notes) {
            if (!kept.empty() && note.time - kept.back().time < 0.07) { if (note.end - note.time > kept.back().end - kept.back().time) { const double t = kept.back().time; kept.back() = note; kept.back().time = t; } continue; }
            kept.push_back(note);
        }
        notes.swap(kept);
        for (size_t i = 0; i + 1 < notes.size(); i++) notes[i].end = std::max(notes[i].time + 0.05, std::min(notes[i].end, notes[i + 1].time));
    }

    // Now and then a note is heard an octave off, when its fundamental is weak
    // or its first overtone strong. A melody seldom leaps an octave for a
    // single note, so one that lies nearer to its neighbours an octave up or
    // down is moved there.
    std::vector<float> near;
    for (int pass = 0; pass < 2; pass++)
        for (size_t i = 0; i < notes.size(); i++) {
            near.clear();
            for (size_t k = i >= 6 ? i - 6 : 0; k < std::min(notes.size(), i + 7); k++)
                if (k != i && std::fabs(notes[k].time - notes[i].time) < 5.0) near.push_back(notes[k].pitch);
            if (near.size() < 3) continue;
            const float off = notes[i].pitch - Rank(near, 0.5);
            if (std::fabs(off) > 0.62f) notes[i].pitch -= off > 0.0f ? 1.0f : -1.0f;
        }
    return notes;
}
