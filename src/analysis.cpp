#include "analysis.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>

namespace {

const double kTwoPi = 6.283185307179586;

// Analysis runs on a mono signal decimated to roughly 22 kHz.
const int kFftSize = 1024;
const int kFftHalf = kFftSize / 2;
const int kFftBits = 10;

// The log-compressed flux peaks slightly before the window centre reaches the
// attack. Measured against the demo track's known grid (see --selftest).
const double kOnsetBias = 0.008;

struct Rng {
    uint32_t s;
    float next() { s = s * 1664525u + 1013904223u; return (float)(s >> 8) * (1.0f / 16777216.0f); }
    int below(int n) { return (int)(next() * (float)n) % n; }
};

struct Candidate {
    int   frame;
    float strength;   // onset strength relative to its surroundings
    float centroid;   // spectral centroid of the energy that appeared, in FFT bins
};

float Percentile(std::vector<float> v, double p)
{
    if (v.empty()) return 0.0f;
    size_t k = (size_t)(p * (double)(v.size() - 1));
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v[k];
}

// The song's beat grid as the chart builder sees it.
struct Grid {
    const SongAnalysis* song = nullptr;
    bool ok() const { return song && song->bars.size() >= 4; }

    // Index of the last beat at or before t, or -1.
    int BeatAt(double t) const
    {
        const std::vector<double>& b = song->beats;
        return (int)(std::upper_bound(b.begin(), b.end(), t) - b.begin()) - 1;
    }
    // Index of the bar t falls in, or -1 before the first bar.
    int BarAt(double t) const
    {
        const std::vector<double>& b = song->bars;
        return (int)(std::upper_bound(b.begin(), b.end(), t) - b.begin()) - 1;
    }
    // Where t sits within its beat, 0..1, or -1 outside the grid.
    double Phase(double t) const
    {
        const int i = BeatAt(t);
        const std::vector<double>& b = song->beats;
        if (i < 0 || i + 1 >= (int)b.size()) return -1.0;
        return (t - b[i]) / (b[i + 1] - b[i]);
    }
    // Sixteenth of the bar t is nearest to, 0..15, or -1.
    int Slot(double t) const
    {
        const int bar = BarAt(t);
        const std::vector<double>& b = song->bars;
        if (bar < 0 || bar + 1 >= (int)b.size()) return -1;
        return std::min(15, (int)std::lround((t - b[bar]) / (b[bar + 1] - b[bar]) * 16.0));
    }
    bool IsDownbeat(double t) const
    {
        const int bar = BarAt(t);
        if (bar < 0) return false;
        const int i = BeatAt(t);
        return i >= 0 && std::fabs(song->beats[i] - song->bars[bar]) < 1e-6 && Phase(t) < 0.12;
    }
};

// How much a note at time t suits the grid: on the beat is best, then the
// off-beat eighth, then sixteenths; onsets between grid lines are kept only
// when they are strong. Without a grid every onset counts the same.
float GridWeight(const Grid& g, double t, int diff)
{
    if (!g.ok()) return 1.0f;
    const double ph = g.Phase(t);
    if (ph < 0.0) return 1.0f;
    const double q = ph * 4.0;                     // in sixteenths
    const double off = std::fabs(q - std::round(q));
    const int sixteenth = (int)std::lround(q) & 3;
    if (off > 0.3) return diff == DIFF_GENTLE ? 0.35f : 0.6f;   // between grid lines (swing, triplets, a loose onset)
    if (sixteenth == 0) return g.IsDownbeat(t) ? 1.45f : 1.3f;
    if (sixteenth == 2) return 1.05f;
    return diff == DIFF_GENTLE ? 0.5f : diff == DIFF_NORMAL ? 0.8f : 0.95f;
}

// Louder parts of the song (by rank among its bars) get more of the notes.
float SectionWeight(const Grid& g, double t)
{
    if (!g.ok()) return 1.0f;
    const int bar = g.BarAt(t);
    if (bar < 0 || bar >= (int)g.song->barEnergy.size()) return 1.0f;
    return 0.7f + 0.6f * g.song->barEnergy[(size_t)bar];
}

// Beat tracking after Ellis (2007): a tempo from the autocorrelation of the
// onset envelope, then the sequence of beats that best lines up with onsets
// while keeping close to that tempo, found by dynamic programming. Beats are
// returned in envelope frames.
void TrackBeats(const std::vector<float>& onset, double frameSec,
                std::vector<double>& beats, double& bpm, float& confidence)
{
    beats.clear();
    bpm = 0.0;
    confidence = 0.0f;
    const int n = (int)onset.size();
    const int minLag = (int)std::lround(60.0 / 200.0 / frameSec);
    const int maxLag = (int)std::lround(60.0 / 55.0 / frameSec);
    if (n < maxLag * 12) return;

    // Remove the slow trend, keep what rises above it, and normalize.
    std::vector<double> prefix((size_t)n + 1, 0.0);
    for (int i = 0; i < n; i++) prefix[(size_t)i + 1] = prefix[(size_t)i] + onset[(size_t)i];
    const int w = std::max(2, (int)std::lround(0.2 / frameSec));
    std::vector<float> o((size_t)n);
    double sum = 0.0, sumSq = 0.0;
    for (int i = 0; i < n; i++) {
        const int lo = std::max(0, i - w), hi = std::min(n, i + w + 1);
        const double mean = (prefix[(size_t)hi] - prefix[(size_t)lo]) / (double)(hi - lo);
        o[(size_t)i] = (float)std::max(0.0, onset[(size_t)i] - mean);
        sum += o[(size_t)i];
        sumSq += (double)o[(size_t)i] * o[(size_t)i];
    }
    const double mean = sum / n, sd = std::sqrt(std::max(1e-12, sumSq / n - mean * mean));
    for (float& v : o) v = (float)(v / sd);

    // Tempo: autocorrelation, with a little help from twice the lag, under a
    // broad preference for tempos near 120 beats a minute.
    std::vector<double> ac((size_t)maxLag * 2 + 2, 0.0);
    for (int lag = minLag; lag <= maxLag * 2 + 1 && lag < n; lag++) {
        double a = 0.0;
        for (int i = 0; i + lag < n; i++) a += (double)o[(size_t)i] * o[(size_t)(i + lag)];
        ac[(size_t)lag] = a / (double)(n - lag);
    }
    auto tempoScore = [&](int lag) {
        const double b = 60.0 / (lag * frameSec);
        const double octaves = std::log2(b / 120.0);
        return std::exp(-0.5 * octaves * octaves / (0.9 * 0.9)) * (ac[(size_t)lag] + 0.5 * ac[(size_t)lag * 2]);
    };
    int bestLag = minLag;
    for (int lag = minLag; lag <= maxLag; lag++)
        if (tempoScore(lag) > tempoScore(bestLag)) bestLag = lag;
    double period = bestLag;
    if (bestLag > minLag && bestLag < maxLag) {
        const double a = tempoScore(bestLag - 1), b = tempoScore(bestLag), c = tempoScore(bestLag + 1);
        const double den = a - 2.0 * b + c;
        if (den < 0.0) period += std::max(-0.5, std::min(0.5, 0.5 * (a - c) / den));
    }

    // Dynamic programming: each frame's best score as the latest beat of a
    // sequence, penalising gaps that stray from the period.
    const double tightness = 100.0;
    std::vector<float> score((size_t)n);
    std::vector<int> back((size_t)n, -1);
    const int far = (int)std::lround(period * 2.0), near = std::max(1, (int)std::lround(period * 0.5));
    for (int t = 0; t < n; t++) {
        double best = 0.0;
        int from = -1;
        for (int u = std::max(0, t - far); u <= t - near; u++) {
            const double r = std::log((double)(t - u) / period);
            const double v = score[(size_t)u] - tightness * r * r;
            if (v > best) { best = v; from = u; }
        }
        score[(size_t)t] = (float)(o[(size_t)t] + best);
        back[(size_t)t] = from;
    }
    int last = n - 1;
    for (int t = std::max(0, n - (int)period); t < n; t++)
        if (score[(size_t)t] > score[(size_t)last]) last = t;
    for (int t = last; t >= 0; t = back[(size_t)t]) beats.push_back((double)t);
    std::reverse(beats.begin(), beats.end());

    // Keep only the stretch where there is music: drop beats in quiet lead-ins and tails.
    int firstLoud = -1, lastLoud = -1;
    for (int i = 0; i < n; i++) if (o[(size_t)i] > 1.5f) { if (firstLoud < 0) firstLoud = i; lastLoud = i; }
    std::vector<double> kept;
    for (double b : beats)
        if (b >= firstLoud - period * 0.5 && b <= lastLoud + period * 0.5) kept.push_back(b);
    beats.swap(kept);
    if (beats.size() < 16) { beats.clear(); return; }

    // Confidence: onset strength right at the beats against the song as a whole.
    auto peak = [&](double f) {
        const int c = (int)std::lround(f);
        float m = 0.0f;
        for (int i = std::max(0, c - 2); i <= std::min(n - 1, c + 2); i++) m = std::max(m, o[(size_t)i]);
        return m;
    };
    double atBeats = 0.0, overall = 0.0;
    for (double b : beats) atBeats += peak(b);
    int samples = 0;
    for (int i = 0; i < n; i += 3) { overall += peak(i); samples++; }
    int steady = 0;
    for (size_t i = 1; i < beats.size(); i++)
        steady += std::fabs((beats[i] - beats[i - 1]) / period - 1.0) < 0.1;
    confidence = (float)((atBeats / beats.size()) / std::max(1e-6, overall / samples));
    if ((double)steady / (beats.size() - 1) < 0.8) confidence = std::min(confidence, 1.0f);
    bpm = 60.0 / (period * frameSec);
}

// Picks the strongest onsets that respect a minimum gap, then spreads them over four lanes.
void BuildChart(const std::vector<Candidate>& cands, const Grid& grid, double frameSec, double timeOffset,
                double duration, int diff, Chart& out)
{
    static const double kGap[DIFF_COUNT]         = { 0.42, 0.24, 0.13 };   // min seconds between notes
    static const double kDensity[DIFF_COUNT]     = { 1.2, 2.2, 3.6 };      // target notes per second
    static const float  kMinStrength[DIFF_COUNT] = { 1.5f, 1.25f, 1.1f };
    static const double kChordShare[DIFF_COUNT]  = { 0.0, 0.07, 0.14 };
    static const double kJackGap[DIFF_COUNT]     = { 0.5, 0.26, 0.17 };    // same lane twice faster than this is avoided
    static const int    kMaxStreak[DIFF_COUNT]   = { 3, 2, 2 };

    out.time.clear();
    out.lane.clear();
    if (cands.empty()) return;

    // Onsets compete on their strength, weighted by where they sit in the bar
    // and how intense that part of the song is.
    std::vector<float> weight(cands.size());
    for (size_t i = 0; i < cands.size(); i++) {
        const double t = cands[i].frame * frameSec + timeOffset;
        weight[i] = cands[i].strength * GridWeight(grid, t, diff) * SectionWeight(grid, t);
    }
    std::vector<int> order(cands.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return weight[a] > weight[b]; });

    const int gapFrames = std::max(1, (int)std::lround(kGap[diff] / frameSec));
    const int lastFrame = cands.back().frame;
    std::vector<uint8_t> taken((size_t)lastFrame + 1, 0);
    const size_t target = (size_t)(duration * kDensity[diff]);

    std::vector<int> picked;
    for (int idx : order) {
        if (picked.size() >= target) break;
        const Candidate& c = cands[idx];
        if (c.strength < kMinStrength[diff]) continue;
        if (weight[idx] < kMinStrength[diff] * 0.75f) break;
        int lo = std::max(0, c.frame - gapFrames + 1);
        int hi = std::min(lastFrame, c.frame + gapFrames - 1);
        bool free = true;
        for (int f = lo; f <= hi; f++) if (taken[f]) { free = false; break; }
        if (!free) continue;
        taken[c.frame] = 1;
        picked.push_back(idx);
    }
    if (picked.empty()) return;
    std::sort(picked.begin(), picked.end());   // candidates are in time order, so index order is time order

    // Lane follows pitch: quartiles of the spectral centroid, so similar sounds land together.
    std::vector<float> cents, strengths;
    cents.reserve(picked.size());
    strengths.reserve(picked.size());
    for (int idx : picked) { cents.push_back(cands[idx].centroid); strengths.push_back(cands[idx].strength); }
    std::vector<float> sorted = cents;
    std::sort(sorted.begin(), sorted.end());
    const float q1 = sorted[sorted.size() / 4];
    const float q2 = sorted[sorted.size() / 2];
    const float q3 = sorted[sorted.size() * 3 / 4];
    const float chordThreshold =
        kChordShare[diff] > 0.0 ? Percentile(strengths, 1.0 - kChordShare[diff]) : 1e30f;

    // The pitch-to-lane mapping is reshuffled every phrase so patterns keep moving.
    static const uint8_t kPerms[6][4] = {
        { 0, 1, 2, 3 }, { 1, 0, 3, 2 }, { 3, 2, 1, 0 }, { 2, 3, 0, 1 }, { 0, 2, 1, 3 }, { 1, 3, 0, 2 },
    };
    Rng rng{ 0x9E3779B9u ^ (uint32_t)picked.size() ^ ((uint32_t)diff << 20) };
    int perm = 0, prevLane = -1, streak = 0, phrase = -1;
    double prevTime = -10.0;

    for (size_t k = 0; k < picked.size(); k++) {
        const Candidate& c = cands[picked[k]];
        const double t = std::max(0.0, c.frame * frameSec + timeOffset);
        // A new phrase (four bars, or sixteen notes without a grid) reshuffles the lanes.
        const int ph = grid.ok() ? std::max(0, grid.BarAt(t)) / 4 : (int)(k / 16);
        if (phrase >= 0 && ph != phrase) perm = (perm + 1 + rng.below(5)) % 6;
        phrase = ph;

        int band = (c.centroid > q1) + (c.centroid > q2) + (c.centroid > q3);
        int lane = kPerms[perm][band];
        if (lane == prevLane) {
            if (t - prevTime < kJackGap[diff] || streak >= kMaxStreak[diff]) {
                int dir = rng.next() < 0.5f ? -1 : 1;
                int moved = lane + dir;
                if (moved < 0 || moved > 3) moved = lane - dir;
                lane = moved;
                streak = 1;
            } else {
                streak++;
            }
        } else {
            streak = 1;
        }

        out.time.push_back(t);
        out.lane.push_back((uint8_t)lane);

        // Accents with room around them become two-note chords.
        if (c.strength >= chordThreshold) {
            double nextTime = k + 1 < picked.size() ? cands[picked[k + 1]].frame * frameSec + timeOffset : 1e9;
            if (t - prevTime >= 0.22 && nextTime - t >= 0.22) {
                out.time.push_back(t);
                out.lane.push_back((uint8_t)((lane + 2) & 3));
            }
        }
        prevLane = lane;
        prevTime = t;
    }

    // When a bar sounds like an earlier one, its notes take the lanes the
    // earlier bar's notes had in the same places, so the music's repeats can
    // be learned and played again.
    if (!grid.ok()) return;
    const SongAnalysis& song = *grid.song;
    std::vector<std::vector<int>> slotLane(song.bars.size(), std::vector<int>(16, -1));
    for (size_t i = 0; i < out.time.size(); i++) {
        if (i > 0 && out.time[i - 1] == out.time[i]) continue;   // second note of a chord
        const int bar = grid.BarAt(out.time[i]), slot = grid.Slot(out.time[i]);
        if (bar < 0 || slot < 0 || bar >= (int)song.bars.size()) continue;
        const int from = bar < (int)song.barRepeats.size() ? song.barRepeats[(size_t)bar] : -1;
        if (from >= 0 && slotLane[(size_t)from][(size_t)slot] >= 0) {
            // Within a phrase the pattern comes back as it was; in a later
            // phrase it is moved over by one lane per phrase, so the rhythm
            // returns but one bar's pattern does not tilt the song towards some keys.
            const int lane = slotLane[(size_t)from][(size_t)slot];
            out.lane[i] = (uint8_t)((lane + (bar / 4 - from / 4)) & 3);
        }
        slotLane[(size_t)bar][(size_t)slot] = out.lane[i];
    }
    for (size_t i = 1; i < out.time.size(); i++)
        if (out.time[i - 1] == out.time[i]) out.lane[i] = (uint8_t)((out.lane[i - 1] + 2) & 3);
}

// Gives a chart some shape after the fact.
//
// Long notes: about once every several seconds, the note with the most
// sustained sound after it becomes one to hold, and the notes it would
// overlap are dropped.
//
// Breathers: a stretch of three quarters of a minute that never lets up gets
// a gap opened at its quietest moment.
void ShapeChart(const SongAnalysis& song, int diff, Chart& c)
{
    static const double kLength[DIFF_COUNT] = { 1.4, 1.2, 1.0 };   // how long a long note lasts
    static const double kEvery[DIFF_COUNT]  = { 9.0, 8.0, 7.0 };   // about one per this many seconds
    const size_t n = c.time.size();
    c.hold.assign(n, 0.0f);
    if (n < 8 || song.low.empty()) return;

    auto level = [&](double t) {
        const double f = (t - song.envOffset) / song.hop;
        const size_t i = (size_t)std::min(std::max(f, 0.0), (double)song.low.size() - 1.0);
        return song.low[i] + song.mid[i] + song.high[i];
    };
    std::vector<uint8_t> drop(n, 0);
    const double len = kLength[diff];

    for (double from = 4.0; from + kEvery[diff] < song.duration - 3.0; from += kEvery[diff]) {
        int best = -1;
        float bestScore = 0.0f;
        for (size_t i = 0; i < n; i++) {
            const double t = c.time[i];
            if (t < from) continue;
            if (t >= from + kEvery[diff]) break;
            if (drop[i] || (i > 0 && c.time[i - 1] == t) || (i + 1 < n && c.time[i + 1] == t)) continue;   // not a chord
            if (t + len + 0.5 > song.duration) continue;
            const float start = level(t + 0.06);
            if (start < 0.5f) continue;
            float least = start;
            for (double u = t + 0.15; u <= t + len; u += 0.05) least = std::min(least, level(u));
            if (least < 0.55f * start) continue;   // the sound dies away: nothing to hold on to
            int lost = 0;
            for (size_t j = i + 1; j < n && c.time[j] < t + len + 0.3; j++) lost++;
            const float score = least / start + 0.2f * start - 0.06f * (float)lost;
            if (best < 0 || score > bestScore) { best = (int)i; bestScore = score; }
        }
        if (best < 0) continue;
        c.hold[best] = (float)len;
        for (size_t j = (size_t)best + 1; j < n && c.time[j] < c.time[best] + len + 0.3; j++) drop[j] = 1;
    }

    // Breathers.
    {
        double stretch = c.time[0], lastEnd = c.time[0];
        for (size_t i = 0; i < n; i++) {
            if (drop[i]) continue;
            if (c.time[i] - lastEnd >= 2.0) stretch = c.time[i];
            lastEnd = c.time[i] + c.hold[i];
            if (c.time[i] - stretch < 45.0) continue;
            // The quietest 2.6 s that starts on a note, away from both ends of the stretch.
            int at = -1;
            float quietest = 1e9f;
            for (size_t k = 0; k < n; k++) {
                const double w = c.time[k];
                if (drop[k] || w < stretch + 8.0 || w > c.time[i] - 6.0) continue;
                bool longNote = c.hold[k] > 0.0f;
                for (size_t j = k + 1; j < n && c.time[j] < w + 2.6; j++) longNote = longNote || c.hold[j] > 0.0f;
                if (longNote) continue;
                float sum = 0.0f;
                for (double u = w + 0.3; u < w + 2.6; u += 0.1) sum += level(u);
                if (sum < quietest) { quietest = sum; at = (int)k; }
            }
            if (at < 0) { stretch = c.time[i]; continue; }
            for (size_t j = (size_t)at + 1; j < n && c.time[j] < c.time[at] + 2.6; j++) drop[j] = 1;
            stretch = c.time[at] + 2.6;
        }
    }

    Chart kept;
    for (size_t i = 0; i < n; i++) {
        if (drop[i]) continue;
        kept.time.push_back(c.time[i]);
        kept.lane.push_back(c.lane[i]);
        kept.hold.push_back(c.hold[i]);
    }
    c = kept;
}

} // namespace

bool AnalyzeSong(const int16_t* pcm, size_t frames, int channels, int sampleRate, SongAnalysis& out)
{
    if (!pcm || channels < 1 || sampleRate < 8000) return false;

    // Mix down to mono and decimate by an integer factor (box filter is enough here).
    const int dec = std::max(1, (int)std::lround(sampleRate / 22050.0));
    const size_t n = frames / (size_t)dec;
    if (n < (size_t)kFftSize * 8) return false;

    // Only one analysis window of mono audio exists at a time; the song itself is read in place.
    const float scale = 1.0f / (32768.0f * (float)dec * (float)channels);
    const int span = dec * channels;
    auto mono = [&](size_t i) {
        const int16_t* p = pcm + i * (size_t)span;
        int sum = 0;
        for (int j = 0; j < span; j++) sum += p[j];
        return (float)sum * scale;
    };
    std::vector<float> frame(kFftSize);

    const double fs = (double)sampleRate / dec;
    const int hop = std::max(64, (int)std::lround(fs * 0.008));
    const size_t nf = (n - kFftSize) / (size_t)hop + 1;
    const double frameSec = hop / fs;

    // FFT tables.
    std::vector<float> window(kFftSize), cosT(kFftHalf), sinT(kFftHalf);
    std::vector<uint16_t> rev(kFftSize);
    for (int i = 0; i < kFftSize; i++) {
        window[i] = (float)(0.5 - 0.5 * std::cos(kTwoPi * i / (kFftSize - 1)));
        int r = 0;
        for (int b = 0; b < kFftBits; b++) if (i & (1 << b)) r |= 1 << (kFftBits - 1 - b);
        rev[i] = (uint16_t)r;
    }
    for (int i = 0; i < kFftHalf; i++) {
        cosT[i] = (float)std::cos(kTwoPi * i / kFftSize);
        sinT[i] = (float)-std::sin(kTwoPi * i / kFftSize);
    }

    // Three bands: bass (kick), mids (snare, vocals, melody), highs (hats, cymbals).
    const double binHz = fs / kFftSize;
    const int edges[4] = {
        1,
        std::max(2, (int)std::lround(180.0 / binHz)),
        (int)std::lround(2500.0 / binHz),
        std::min(kFftHalf - 1, (int)std::lround(10000.0 / binHz)),
    };

    std::vector<float> flux[3], energy[3], centroid(nf);
    for (int b = 0; b < 3; b++) { flux[b].resize(nf); energy[b].resize(nf); }

    // A coarse spectrum (twelve log-spaced bands) kept for every frame, to see
    // where the harmony changes when looking for the first beat of each bar.
    const int kCoarse = 12;
    std::vector<uint8_t> coarseOf(kFftHalf, 255);
    for (int k = edges[0]; k < edges[3]; k++) {
        const double hz = std::max(60.0, k * binHz);
        coarseOf[k] = (uint8_t)std::min(kCoarse - 1, (int)(std::log(hz / 60.0) / std::log(10000.0 / 60.0) * kCoarse));
    }
    std::vector<float> coarse(nf * (size_t)kCoarse, 0.0f);

    std::vector<float> re(kFftSize), im(kFftSize), prev(kFftHalf, 0.0f);
    for (size_t f = 0; f < nf; f++) {
        // Slide the window along: keep the overlap, mix down only the new samples.
        const size_t start = f * (size_t)hop;
        const int fresh = f == 0 || hop >= kFftSize ? kFftSize : hop;
        if (fresh < kFftSize) memmove(frame.data(), frame.data() + fresh, (size_t)(kFftSize - fresh) * sizeof(float));
        for (int i = kFftSize - fresh; i < kFftSize; i++) frame[i] = mono(start + (size_t)i);
        for (int i = 0; i < kFftSize; i++) { re[rev[i]] = frame[i] * window[i]; }
        std::fill(im.begin(), im.end(), 0.0f);

        for (int size = 2; size <= kFftSize; size <<= 1) {
            const int h = size >> 1, step = kFftSize / size;
            for (int s = 0; s < kFftSize; s += size) {
                for (int j = 0, k = 0; j < h; j++, k += step) {
                    const int a = s + j, b = a + h;
                    const float tr = re[b] * cosT[k] - im[b] * sinT[k];
                    const float ti = re[b] * sinT[k] + im[b] * cosT[k];
                    re[b] = re[a] - tr; im[b] = im[a] - ti;
                    re[a] += tr;        im[a] += ti;
                }
            }
        }

        // Spectral flux: how much log-magnitude appeared since the previous frame.
        float centSum = 0.0f, centTotal = 0.0f;
        for (int b = 0; b < 3; b++) {
            float fl = 0.0f, en = 0.0f;
            for (int k = edges[b]; k < edges[b + 1]; k++) {
                const float m = std::log1p(std::sqrt(re[k] * re[k] + im[k] * im[k]));
                const float d = m - prev[k];
                prev[k] = m;
                en += m;
                coarse[f * (size_t)kCoarse + coarseOf[k]] += m;
                if (d > 0.0f) { fl += d; centSum += d * (float)k; centTotal += d; }
            }
            flux[b][f] = fl;
            energy[b][f] = en;
        }
        centroid[f] = centTotal > 0.0f ? centSum / centTotal : 0.0f;
    }

    // Onset candidates: local maxima of each band's flux that stand out from the local average.
    static const float kBandWeight[3] = { 1.25f, 1.0f, 0.85f };
    const int halfWin = std::max(4, (int)std::lround(0.5 / frameSec));
    std::vector<Candidate> raw;
    for (int b = 0; b < 3; b++) {
        const std::vector<float>& F = flux[b];
        std::vector<double> prefix(nf + 1, 0.0);
        for (size_t i = 0; i < nf; i++) prefix[i + 1] = prefix[i] + F[i];
        const double globalMean = prefix[nf] / (double)nf;
        if (globalMean <= 1e-9) continue;
        for (size_t i = 2; i + 2 < nf; i++) {
            const float v = F[i];
            if (v <= F[i - 1] || v < F[i + 1] || v <= F[i - 2] || v < F[i + 2]) continue;
            const size_t lo = i > (size_t)halfWin ? i - halfWin : 0;
            const size_t hi = std::min(nf, i + (size_t)halfWin + 1);
            const double localMean = (prefix[hi] - prefix[lo]) / (double)(hi - lo);
            const float s = (float)(v / (localMean + 0.5 * globalMean)) * kBandWeight[b];
            if (s > 1.0f) raw.push_back({ (int)i, s, centroid[i] });
        }
    }
    std::sort(raw.begin(), raw.end(), [](const Candidate& a, const Candidate& b) { return a.frame < b.frame; });

    // Onsets that several bands report within 45 ms are one event.
    const int mergeFrames = std::max(1, (int)std::lround(0.045 / frameSec));
    std::vector<Candidate> cands;
    for (size_t i = 0; i < raw.size();) {
        Candidate best = raw[i];
        float extra = 0.0f;
        size_t j = i + 1;
        for (; j < raw.size() && raw[j].frame - raw[i].frame <= mergeFrames; j++) {
            if (raw[j].strength > best.strength) { extra += best.strength; best = raw[j]; }
            else extra += raw[j].strength;
        }
        best.strength += 0.35f * extra;
        cands.push_back(best);
        i = j;
    }

    out.duration  = (double)frames / sampleRate;
    out.hop       = frameSec;
    out.envOffset = (kFftSize / 2) / fs;
    const double noteOffset = out.envOffset + kOnsetBias;

    // Envelopes for the visuals, normalized so typical loud passages reach about 1.
    std::vector<float>* dst[3] = { &out.low, &out.mid, &out.high };
    for (int b = 0; b < 3; b++) {
        const float ref = std::max(1e-6f, Percentile(energy[b], 0.95));
        dst[b]->resize(nf);
        for (size_t i = 0; i < nf; i++) (*dst[b])[i] = std::min(1.3f, energy[b][i] / ref);
    }

    // ---- Beat grid ----
    out.beats.clear(); out.bars.clear(); out.barEnergy.clear(); out.barRepeats.clear();
    out.bpm = 0.0; out.beatConfidence = 0.0f;
    float bandMean[3];
    for (int b = 0; b < 3; b++) {
        double m = 0.0;
        for (float v : flux[b]) m += v;
        bandMean[b] = (float)std::max(1e-9, m / (double)nf);
    }
    {
        std::vector<float> onset(nf);
        for (size_t i = 0; i < nf; i++)
            onset[i] = flux[0][i] / bandMean[0] + flux[1][i] / bandMean[1] + 0.7f * flux[2][i] / bandMean[2];
        for (size_t i = 0; i < std::min<size_t>(nf, 3); i++) onset[i] = 0.0f;   // the first frames see the whole spectrum appear at once
        std::vector<double> beatFrames;
        double bpm = 0.0;
        float confidence = 0.0f;
        TrackBeats(onset, frameSec, beatFrames, bpm, confidence);
        out.beatConfidence = confidence;
        if (confidence >= 1.35f && beatFrames.size() >= 16) {
            out.bpm = bpm;
            for (double f : beatFrames) out.beats.push_back(f * frameSec + noteOffset);

            // The first beat of a bar is where the harmony changes most (and
            // the bass is strongest): pick the one of four phases that wins.
            const size_t nb = beatFrames.size();
            std::vector<std::vector<float>> spec(nb, std::vector<float>((size_t)kCoarse, 0.0f));
            std::vector<float> bass(nb, 0.0f);
            for (size_t i = 0; i + 1 < nb; i++) {
                const size_t a = (size_t)beatFrames[i], b = std::min(nf, (size_t)beatFrames[i + 1]);
                for (size_t f = a; f < b; f++)
                    for (int j = 0; j < kCoarse; j++) spec[i][(size_t)j] += coarse[f * (size_t)kCoarse + (size_t)j];
                const float len = (float)std::max<size_t>(1, b - a);
                for (float& v : spec[i]) v /= len;
                for (size_t f = a; f < std::min(nf, a + 3); f++) bass[i] = std::max(bass[i], flux[0][f] / bandMean[0]);
            }
            double phaseScore[4] = {};
            for (size_t i = 1; i + 1 < nb; i++) {
                double change = 0.0, size = 0.0;
                for (int j = 0; j < kCoarse; j++) {
                    const double d = spec[i][(size_t)j] - spec[i - 1][(size_t)j];
                    change += d * d;
                    size += (double)spec[i][(size_t)j] * spec[i][(size_t)j];
                }
                phaseScore[i % 4] += std::sqrt(change / std::max(1e-9, size)) + 0.15 * bass[i];
            }
            int downbeat = 0;
            for (int k = 1; k < 4; k++) if (phaseScore[k] > phaseScore[downbeat]) downbeat = k;
            for (size_t i = (size_t)downbeat; i < nb; i += 4) out.bars.push_back(out.beats[i]);

            // Per bar: how loud it is, and a rhythm fingerprint (onsets in each
            // band at each sixteenth) to recognise bars that come back.
            const size_t nbar = out.bars.size();
            std::vector<float> loud(nbar, 0.0f);
            std::vector<std::vector<float>> print(nbar, std::vector<float>(48, 0.0f));
            for (size_t k = 0; k + 1 < nbar; k++) {
                const double t0 = out.bars[k], t1 = out.bars[k + 1];
                const size_t f0 = (size_t)std::max(0.0, (t0 - noteOffset) / frameSec);
                const size_t f1 = std::min(nf, (size_t)std::max(0.0, (t1 - noteOffset) / frameSec));
                for (size_t f = f0; f < f1; f++) {
                    loud[k] += out.low[f] + out.mid[f] + out.high[f];
                    const int slot = std::min(15, (int)((double)(f - f0) / std::max<size_t>(1, f1 - f0) * 16.0));
                    for (int b = 0; b < 3; b++) print[k][(size_t)(slot * 3 + b)] += flux[b][f] / bandMean[b];
                }
                loud[k] /= (float)std::max<size_t>(1, f1 - f0);
                double norm = 0.0;
                for (float v : print[k]) norm += (double)v * v;
                norm = std::sqrt(std::max(1e-12, norm));
                for (float& v : print[k]) v = (float)(v / norm);
            }
            if (nbar > 1) loud[nbar - 1] = loud[nbar - 2];
            std::vector<int> byLoud(nbar);
            std::iota(byLoud.begin(), byLoud.end(), 0);
            std::sort(byLoud.begin(), byLoud.end(), [&](int a, int b) { return loud[(size_t)a] < loud[(size_t)b]; });
            out.barEnergy.assign(nbar, 0.5f);
            for (size_t r = 0; r < nbar; r++)
                out.barEnergy[(size_t)byLoud[r]] = nbar > 1 ? (float)r / (float)(nbar - 1) : 0.5f;
            out.barRepeats.assign(nbar, -1);
            for (size_t k = 1; k + 1 < nbar; k++) {
                // The closest similar bar in the last sixteen: repeats are
                // copied along a chain, phrase by phrase.
                float best = 0.92f;
                for (size_t a = k > 16 ? k - 16 : 0; a < k; a++) {
                    if (std::fabs(loud[a] - loud[k]) > 0.25f * std::max(loud[a], loud[k])) continue;
                    float dot = 0.0f;
                    for (int j = 0; j < 48; j++) dot += print[a][(size_t)j] * print[k][(size_t)j];
                    if (dot >= best - 0.01f) { best = std::max(best, dot); out.barRepeats[k] = (int)a; }
                }
            }
        }
    }
    Grid grid;
    grid.song = &out;
    for (int d = 0; d < DIFF_COUNT; d++)
        BuildChart(cands, grid, frameSec, noteOffset, out.duration, d, out.charts[d]);
    {
        const float ref = std::max(1e-6f, Percentile(flux[0], 0.99));
        out.pulse.resize(nf);
        for (size_t i = 0; i < nf; i++) out.pulse[i] = std::min(1.0f, flux[0][i] / ref);
    }
    for (int d = 0; d < DIFF_COUNT; d++) ShapeChart(out, d, out.charts[d]);
    return true;
}

// ---------------------------------------------------------------------------
// Demo track
// ---------------------------------------------------------------------------

namespace {
const int    kDemoRate = 44100;
const double kDemoBpm  = 124.0;
}

double DemoSixteenthSeconds() { return 60.0 / kDemoBpm / 4.0; }

void SynthDemoTrack(std::vector<int16_t>& stereo, int& sampleRate)
{
    const int sr = kDemoRate;
    const double beat = 60.0 / kDemoBpm, six = beat / 4.0;
    const int bars = 24;
    const size_t len = (size_t)((bars * 4 * beat + 2.5) * sr);
    std::vector<float> out(len, 0.0f);
    Rng rng{ 987654321u };

    auto kick = [&](double t, float g) {
        size_t s = (size_t)(t * sr), n = (size_t)(0.32 * sr);
        double ph = 0.0;
        for (size_t i = 0; i < n && s + i < len; i++) {
            double tt = (double)i / sr;
            ph += kTwoPi * (48.0 + 140.0 * std::exp(-tt * 30.0)) / sr;
            out[s + i] += (float)(std::sin(ph) * std::exp(-tt * 8.0) * g * std::min(1.0, i / 40.0));
        }
    };
    // Noise burst through a one-pole high-pass; `tone` adds a pitched body (snare).
    auto noise = [&](double t, float g, double decay, float hp, double tone) {
        size_t s = (size_t)(t * sr), n = (size_t)(std::min(0.4, 6.0 / decay) * sr);
        float lp = 0.0f;
        for (size_t i = 0; i < n && s + i < len; i++) {
            double tt = (double)i / sr;
            float w = rng.next() * 2.0f - 1.0f;
            lp += (w - lp) * hp;
            double v = (w - lp);
            if (tone > 0.0) v += 0.7 * std::sin(kTwoPi * tone * tt) * std::exp(-tt * 14.0);
            out[s + i] += (float)(v * std::exp(-tt * decay) * g);
        }
    };
    // kind 0: bass, 1: plucked arpeggio, 2: slow pad
    auto tone = [&](double t, double dur, double freq, float g, int kind) {
        size_t s = (size_t)(t * sr), n = (size_t)((dur + 0.2) * sr);
        const double w = kTwoPi * freq / sr;
        for (size_t i = 0; i < n && s + i < len; i++) {
            double tt = (double)i / sr, ph = w * (double)i, v, env;
            double release = tt < dur ? 1.0 : std::exp(-(tt - dur) * 25.0);
            if (kind == 0) {
                v = std::sin(ph) + 0.5 * std::sin(2 * ph) + 0.3 * std::sin(3 * ph) + 0.15 * std::sin(4 * ph);
                env = std::min(1.0, tt * 300.0) * std::exp(-tt * 3.0) * release;
            } else if (kind == 1) {
                v = std::sin(ph + 1.8 * std::exp(-tt * 9.0) * std::sin(2 * ph));
                env = std::min(1.0, tt * 400.0) * std::exp(-tt * 7.0) * release;
            } else {
                v = std::sin(ph) + std::sin(ph * 1.006) + 0.6 * std::sin(ph * 0.5);
                env = std::min(1.0, tt * 1.2) * release;
            }
            out[s + i] += (float)(v * env * g);
        }
    };

    static const double kRoots[4]  = { 110.0, 87.31, 130.81, 98.0 };          // Am, F, C, G
    static const double kThirds[4] = { 1.1892, 1.2599, 1.2599, 1.2599 };
    static const int    kArp[8]    = { 0, 2, 1, 2, 3, 2, 1, 2 };

    for (int bar = 0; bar < bars; bar++) {
        // 0 intro, 1 build, 2 drop, 3 break, 4 second drop
        const int sec = bar < 4 ? 0 : bar < 8 ? 1 : bar < 16 ? 2 : bar < 20 ? 3 : 4;
        const bool drop = sec == 2 || sec == 4;
        const int ci = bar & 3;
        const double root = kRoots[ci];
        const double chord[4] = { 1.0, kThirds[ci], 1.4983, 2.0 };
        const double tb = bar * 4 * beat;

        for (int s = 0; s < 16; s++) {
            const double t = tb + s * six;
            if ((sec == 1 || drop) && s % 4 == 0) kick(t, 0.9f);
            if (drop && (s == 4 || s == 12)) noise(t, 0.34f, 20.0, 0.18f, 190.0);
            if (sec == 0 && s % 4 == 2) noise(t, 0.10f, 70.0, 0.6f, 0.0);
            if (sec == 1 && s % 2 == 0) noise(t, s % 4 == 2 ? 0.14f : 0.07f, 70.0, 0.6f, 0.0);
            if (drop) noise(t, s % 4 == 2 ? 0.16f : 0.06f, s % 4 == 2 ? 40.0 : 90.0, 0.6f, 0.0);
            if ((sec == 1 || drop) && (s == 2 || s == 3 || s == 6 || s == 10 || s == 11 || s == 14))
                tone(t, six * 0.8, root * 0.5, 0.26f, 0);
            const bool arpOn = drop ? true : sec == 3 ? s % 4 == 0 : s % 2 == 0;
            if (arpOn) tone(t, six * 0.9, root * 4.0 * chord[kArp[s % 8]], drop ? 0.13f : 0.16f, 1);
        }
        if (sec == 0 || sec == 3) {
            tone(tb, 4 * beat, root * 2.0, 0.05f, 2);
            tone(tb, 4 * beat, root * 2.0 * chord[1], 0.04f, 2);
            tone(tb, 4 * beat, root * 2.0 * chord[2], 0.04f, 2);
        }
        if (bar == 7 || bar == 19) {   // snare roll into each drop
            for (int s = 8; s < 16; s++)
                noise(tb + s * six, 0.10f + 0.03f * (s - 8), 28.0, 0.2f, 190.0);
        }
    }

    sampleRate = sr;
    stereo.resize(len * 2);
    for (size_t i = 0; i < len; i++) {
        const int16_t v = (int16_t)(std::tanh(out[i] * 1.1f) * 0.9f * 32767.0f);
        stereo[2 * i] = v;
        stereo[2 * i + 1] = v;
    }
}
