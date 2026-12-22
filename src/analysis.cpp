#include "analysis.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <numeric>
#include <set>
#include <unordered_map>
#ifndef __EMSCRIPTEN__
#include <thread>
#endif

AnalysisDebug* gAnalysisDebug = nullptr;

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
    float tone = 0.0f;    // how clearly a sung or played note starts here, against what is going on around it; 0 when none does
    float pitch = 0.0f;   // that note's pitch, in octaves
    float lead = 0.0f;    // how clearly a note of the leading line (see melody.h) starts here, about 1 for a clear one; 0 when none does
    float leadPitch = 0.0f;   // and its pitch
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
    // The preference for 120 is there to choose between a tempo and its double
    // or half, but it can also pick a tempo two thirds or four thirds of the
    // true one (drum and bass at 174 also repeats every 1.5 beats, which is 116).
    // When the music itself repeats clearly better at one of those, it wins.
    {
        auto raw = [&](int lag) { return ac[(size_t)lag] + 0.5 * ac[(size_t)lag * 2]; };
        const double here = raw(bestLag);
        int pick = bestLag;
        for (double f : { 2.0 / 3.0, 4.0 / 3.0 }) {
            const int c = (int)std::lround(bestLag * f);
            for (int lag = std::max(minLag, c - 1); lag <= std::min(maxLag, c + 1); lag++)
                if (raw(lag) > 1.08 * here && (pick == bestLag || tempoScore(lag) > tempoScore(pick))) pick = lag;
        }
        bestLag = pick;
    }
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

// What the chart builder knows about the sound at each frame.
struct Bands {
    const std::vector<float>* flux[3] = {};
    float mean[3] = { 1, 1, 1 };   // each band's average flux
    float ref[3] = { 1, 1, 1 };    // each band's typical strength at an onset (median over all candidates)
    // What makes a thump in this song, and a crack (see SoundClass and the end of AnalyzeSong).
    float thumpLow = 2.0f, thumpRatio = 1.6f, crackMid = 2.0f;
    double frameSec = 0.008, timeOffset = 0.0;
    size_t frames = 0;

    // How strongly each band rose right at a frame, against what is typical for it in this song.
    void At(int frame, float out[3]) const
    {
        for (int b = 0; b < 3; b++) {
            float m = 0.0f;
            for (int f = std::max(0, frame - 2); f <= std::min((int)frames - 1, frame + 2); f++) m = std::max(m, (*flux[b])[(size_t)f]);
            out[b] = m / mean[b] / ref[b];
        }
    }
};

// What a note's sound mostly is, from how much each band rose against what is
// typical for this song: 0 a thump (kick drum, a deep bass note: strong lows,
// high against the mids), 1 a crack (snare, clap, a struck chord: strong mids;
// a snare on top of a kick counts as a crack), 2 something light (hi-hats,
// soft notes, anything quieter than the typical onset). The thresholds are the
// song's own: in a sparse mix a kick is mostly lows, but in a dense modern mix
// every drum hit rises across all three bands and a kick is simply the hit
// with more low end than this song's typical hit.
int SoundClass(const float v[3], const Bands& b)
{
    if (v[0] >= b.thumpLow && v[0] >= b.thumpRatio * v[1]) return 0;
    if (v[1] >= b.crackMid && v[1] >= 0.6f * v[0]) return 1;
    return 2;
}

// The action each kind of sound asks for. Lanes in the chart are the actions
// themselves: Cozy uses hop and bat, Playful adds swat, Zoomies ring. Thumps are
// hopped over, cracks batted, light sounds swatted; on Cozy a light sound goes
// with whichever of the two it is nearer. Bells (ring) are kept for accents.
int ActionFor(int cls, int diff, const float* v = nullptr)
{
    if (cls == 0) return 0;
    if (cls == 1) return 1;
    if (diff == DIFF_GENTLE) return v && v[0] > v[1] ? 0 : 1;
    return 2;
}

// A note the chart builder chose, before it has an action.
struct Picked {
    double time; int frame; float strength; int beat, sub, bar; bool phraseStart;
    bool accent = false;    // a big moment: the first beat of a section that comes in louder, a crash out of nowhere
    bool drop = false;      // the first beat of a drop: a hop, with something on top of it on the harder levels
    bool chordOk = false;   // in a part of the song full enough for two at once
    int  role = -1;         // what the sound is among the sounds of its groove: 0 a thump, 1 a crack, 2 light; -1 to go by the sound alone
    bool tune = false;      // a note of the tune (a voice, a piano, a lead) rather than a drum
    bool roll = false;      // one of the notes of the run that ends a build
    float pitch = 0.0f;     // for a note of the tune: how high it is, in octaves; 0 when unknown
    bool  sung = false;     // it was picked for the melody, and its key follows the pitch
    bool shared = false;    // `prof` holds the sound at this place averaged over the bars that repeat it
    float prof[3] = {};
};

// Gives the notes of the melody their keys: low on the left, high on the
// right, across all the keys of the difficulty. When the tune goes up the key
// moves right, when it goes down it moves left, and a note repeated keeps its
// key as long as that is not too fast to play. A melody has more notes than
// there are keys, so where exactly on the keyboard it sits is weighed over the
// whole line: the best way through is found by going over every choice.
void FollowTune(const std::vector<Picked>& picked, int diff, double jack, std::vector<int>& action)
{
    const int keys = diff == DIFF_GENTLE ? 2 : diff == DIFF_NORMAL ? 3 : 4;
    const size_t n = picked.size();
    std::vector<size_t> line;
    for (size_t i = 0; i < n; i++) if (picked[i].sung) line.push_back(i);
    std::vector<std::array<int8_t, 4>> from(line.size());
    std::array<float, 4> cost{};
    std::vector<float> around;
    size_t begin = 0;   // the first note of the line being worked on: a long rest begins a new one
    auto close = [&](size_t end) {
        int k = 0;
        for (int j = 1; j < keys; j++) if (cost[(size_t)j] < cost[(size_t)k]) k = j;
        for (size_t m = end; m-- > begin; ) { action[line[m]] = k; if (m > begin) k = from[m][(size_t)k]; }
    };
    for (size_t m = 0; m < line.size(); m++) {
        const Picked& p = picked[line[m]];
        // Where the note lies in the range the tune covers in the bars around it.
        around.clear();
        for (size_t q = m; q-- > 0 && p.time - picked[line[q]].time < 14.0; ) around.push_back(picked[line[q]].pitch);
        for (size_t q = m; q < line.size() && picked[line[q]].time - p.time < 14.0; q++) around.push_back(picked[line[q]].pitch);
        float lo = Percentile(around, 0.1), hi = Percentile(around, 0.9);
        const float least = 4.0f / 12.0f;   // a tune on two or three notes is not stretched over the whole keyboard
        if (hi - lo < least) { const float c = 0.5f * (lo + hi); lo = c - 0.5f * least; hi = c + 0.5f * least; }
        const float where = std::clamp((p.pitch - lo) / (hi - lo), 0.0f, 1.0f) * (float)(keys - 1);
        const bool fresh = m == begin || p.time - picked[line[m - 1]].time > 3.0;
        if (fresh && m > begin) { close(m); begin = m; }
        std::array<float, 4> next{};
        for (int k = 0; k < keys; k++) {
            float best = fresh ? 0.0f : 1e9f;
            int come = 0;
            for (int j = 0; j < keys && !fresh; j++) {
                const float up = (p.pitch - picked[line[m - 1]].pitch) * 12.0f;   // semitones
                float c = cost[(size_t)j];
                if (std::fabs(up) < 0.5f) c += k == j ? 0.0f : 0.9f;
                else {
                    const int step = up > 0.0f ? k - j : j - k;
                    c += step > 0 ? 0.12f * (float)std::max(0, step - 1) * (std::fabs(up) < 4.0f ? 2.0f : 1.0f) : step == 0 ? 1.0f : 2.4f;
                }
                if (line[m] == line[m - 1] + 1 && j == k && p.time - picked[line[m - 1]].time < jack) c += 3.0f;
                if (c < best) { best = c; come = j; }
            }
            // Not on top of a drum that has just used, or is about to use, the same key.
            const size_t i = line[m];
            if (i > 0 && !picked[i - 1].sung && action[i - 1] == k && p.time - picked[i - 1].time < jack) best += 2.0f;
            if (i + 1 < n && !picked[i + 1].sung && action[i + 1] == k && picked[i + 1].time - p.time < jack) best += 2.0f;
            next[(size_t)k] = best + 0.15f * std::fabs((float)k - where);
            from[m][(size_t)k] = (int8_t)come;
        }
        cost = next;
    }
    if (!line.empty()) close(line.size());
}

// Gives the picked notes their actions: by the kind of sound, the same sound
// always asking for the same action (and the same place in bars that repeat
// one another the same key, since those are judged by their average sound);
// the notes of a tune go up and down the two upper keys with its pitch; a
// drop lands on a hop with a second key on top; bells ring where a long
// phrase opens on Zoomies; very fast repeats of one key are moved to another;
// and strong beats where a thump and a tick land together become two at once
// where the song is at its fullest.
void AssignActions(const std::vector<Picked>& picked, const Bands& bands, int diff, double beatLen, Chart& out)
{
    // The same key again faster than this is moved to another. Never as long
    // as the song's own step for the difficulty (a beat on Cozy, an eighth on
    // Playful), or a fast song could not have two kicks in a row.
    static const double kJack[DIFF_COUNT] = { 0.42, 0.21, 0.135 }, kJackBeats[DIFF_COUNT] = { 0.8, 0.45, 0.3 };
    const double jack = std::min(kJack[diff], kJackBeats[diff] * beatLen);
    const size_t n = picked.size();
    std::vector<int> action(n);
    std::vector<uint8_t> loose(n, 0);   // a light sound or a note of the tune: no drum that must keep its key
    std::vector<std::array<float, 3>> prof(n);
    float lastPitch = 0.0f;       // the pitch of the last note of the tune, and when it was
    double lastTuneAt = -1e9;
    for (size_t i = 0; i < n; i++) {
        if (picked[i].shared) std::copy(picked[i].prof, picked[i].prof + 3, prof[i].data());
        else bands.At(picked[i].frame, prof[i].data());
        const int cls = picked[i].role >= 0 ? picked[i].role : SoundClass(prof[i].data(), bands);
        action[i] = ActionFor(cls, diff, prof[i].data());
        loose[i] = (cls == 2 || picked[i].tune) && !picked[i].sung;
        // A note of the tune is no drum, and a whole tune on one key is dull
        // and says nothing of the melody: it takes the two upper keys of the
        // difficulty by its pitch, the lower one when it is lower than the
        // note before it and the higher one otherwise (which is also where
        // the light sounds of the drums go), so the hands go up and down
        // with what is sung or played.
        if (picked[i].tune && picked[i].pitch > 0.0f && !picked[i].sung) {
            const int lower = diff == DIFF_GENTLE ? 0 : 1;
            const float third = 1.0f / 36.0f;   // a third of a semitone, in octaves
            const bool falls = picked[i].time - lastTuneAt <= 8.0 * beatLen && picked[i].pitch < lastPitch - third;   // after a long pause a new line starts: nothing to fall from
            action[i] = falls ? lower : lower + 1;
            lastTuneAt = picked[i].time;
            lastPitch = picked[i].pitch;
        }
    }
    // Cozy has two keys for every kind of sound, and in a song with few
    // thumps (or few cracks) nearly all of its notes would land on one of
    // them. The light sounds and the notes of the tune, which belong to
    // neither, are then shared out again so that the rarer key gets about a
    // third of all the notes: those with the most low end against their mids
    // hop, the rest are batted. Thumps and cracks keep their keys.
    if (diff == DIFF_GENTLE && n >= 16) {
        size_t hops = 0, free = 0, freeRare = 0;
        for (size_t i = 0; i < n; i++) hops += action[i] == 0;
        const int rare = hops * 10 < n * 3 ? 0 : (n - hops) * 10 < n * 3 ? 1 : -1;
        for (size_t i = 0; i < n && rare >= 0; i++) { free += loose[i]; freeRare += loose[i] && action[i] == rare; }
        const size_t fixedRare = rare == 0 ? hops - freeRare : rare == 1 ? n - hops - freeRare : 0;
        if (rare >= 0 && free > 0 && fixedRare * 3 < n) {
            auto lowEnd = [&](size_t i) { return prof[i][0] / std::max(prof[i][1], 0.05f); };
            std::vector<float> ratios;
            for (size_t i = 0; i < n; i++) if (loose[i]) ratios.push_back(lowEnd(i));
            const double share = std::min(1.0, (double)(n / 3 - fixedRare) / (double)free);   // of the free notes, how many go to the rarer key
            const float split = Percentile(ratios, rare == 0 ? 1.0 - share : share);
            for (size_t i = 0; i < n; i++) if (loose[i]) action[i] = lowEnd(i) > split ? 0 : 1;
        }
    }
    FollowTune(picked, diff, jack, action);
    // The run that ends a build, when it is too fast for one key (and on
    // Zoomies whenever it is a run at all), goes from paw to paw: bat, swat,
    // bat, swat. Kicks in it stay hops.
    for (size_t i = 1; i < n; i++)
        if (diff != DIFF_GENTLE && picked[i].roll && picked[i - 1].roll && picked[i].time - picked[i - 1].time < (diff == DIFF_INTENSE ? 0.25 : jack) && action[i] != 0 && action[i - 1] != 0)
            action[i] = action[i - 1] == 1 ? 2 : 1;
    for (size_t i = 0; i < n; i++) {
        // Very fast repeats of one key: one of the two goes to its sound's
        // next-best action. The one off the beat gives way, so that a kick on
        // the beat stays a hop whatever comes just before it.
        if (i == 0 || action[i] != action[i - 1] || picked[i].time - picked[i - 1].time >= jack) continue;
        const size_t moved = picked[i].sung != picked[i - 1].sung ? (picked[i].sung ? i - 1 : i) : picked[i].sub == 0 && picked[i - 1].sub != 0 ? i - 1 : i;   // the tune keeps its key where it can
        const int before = moved > 0 && picked[moved].time - picked[moved - 1].time < jack ? action[moved - 1] : -1;
        if (diff == DIFF_GENTLE) { if (before != 1 - action[moved]) action[moved] = 1 - action[moved]; continue; }
        const float* v = prof[moved].data();
        int best = -1;
        float bestV = -1.0f;
        for (int c = 0; c < 3; c++) {
            const int a = ActionFor(c, diff);
            if (a == action[moved] || a == before) continue;
            if (v[c] > bestV) { bestV = v[c]; best = a; }
        }
        if (best >= 0) action[moved] = best;
    }

    out.time.clear(); out.lane.clear(); out.hold.clear(); out.tune.clear();
    for (size_t i = 0; i < n; i++) {
        const Picked& p = picked[i];
        const double before = i > 0 ? p.time - picked[i - 1].time : 9.0, after = i + 1 < n ? picked[i + 1].time - p.time : 9.0;
        const bool roomy = before >= 0.16 && after >= 0.16;
        // Bells ring on Zoomies when a long phrase opens and at the big
        // moments: together with a thump, in place of anything else at the
        // start of a phrase, and on top of whatever a big moment is.
        const bool bell = diff == DIFF_INTENSE && (p.phraseStart || p.accent) && !p.sung;
        int lane = action[i], second = -1;
        // A drop lands the way it does in the song: on the kick, and with
        // something on top of it where the difficulty has two at once.
        if (p.drop) { lane = 0; second = diff == DIFF_INTENSE ? 3 : diff == DIFF_NORMAL ? 2 : -1; }
        else if (bell && (lane == 0 || p.accent)) { if (roomy) second = 3; else if (lane != 0) lane = 3; }
        else if (bell) lane = 3;
        // Two at once without a bell: a thump with something light on the
        // first beat of a bar where the song is full, or at a big moment on Playful.
        else if (lane == 0 && !p.sung && p.sub == 0 && before >= 0.24 && after >= 0.24) {
            const float* v = prof[i].data();
            if (diff == DIFF_INTENSE && p.chordOk && v[2] >= 1.0f && v[0] >= 1.0f) second = 2;
            if (diff == DIFF_NORMAL && p.accent) second = 2;
        }
        out.time.push_back(p.time);
        out.lane.push_back((uint8_t)lane);
        out.tune.push_back(p.sung && !p.drop);
        if (second >= 0 && second != lane) {
            out.time.push_back(p.time);
            out.lane.push_back((uint8_t)second);
            out.tune.push_back(0);
        }
    }
}

// Where the strongest of a set of readings (value, weight) stand apart from
// the rest: the highest cut that leaves `share` of the weight on each side,
// with the upper side on average `ratio` times the lower and at least
// `floor` (two shades of nothing are not two kinds), and the two sides
// either far apart against their own spread or with a clear gap between
// them (the nearest two readings a quarter apart). Loudness goes by ratios,
// so all of this is taken on a logarithmic scale. Returns a value halfway
// across the cut, or 0 when the readings are all of a kind.
float Break(std::vector<std::pair<float, float>> v, float ratio, float share, float floor)
{
    for (auto& p : v) p.first = std::log(std::max(p.first, 0.05f));
    std::sort(v.begin(), v.end());
    double total = 0.0, sum = 0.0, squares = 0.0;
    for (const auto& p : v) { total += p.second; sum += (double)p.second * p.first; squares += (double)p.second * p.first * p.first; }
    double below = 0.0, sumBelow = 0.0, squaresBelow = 0.0;
    float at = 0.0f;
    for (size_t i = 0; i + 1 < v.size(); i++) {
        below += v[i].second;
        sumBelow += (double)v[i].second * v[i].first;
        squaresBelow += (double)v[i].second * v[i].first * v[i].first;
        const double above = total - below;
        if (below < share * total || above < share * total || v[i + 1].first <= v[i].first) continue;
        const double m1 = sumBelow / below, m2 = (sum - sumBelow) / above;
        const double spread = std::sqrt(std::max(0.0, (squaresBelow - below * m1 * m1 + (squares - squaresBelow) - above * m2 * m2) / total));
        if (m2 < std::log(floor) || m2 - m1 < std::log(ratio) || (m2 - m1 < 3.0 * spread && v[i + 1].first - v[i].first < 0.223)) continue;
        at = (float)std::exp(0.5 * (v[i].first + v[i + 1].first));
    }
    return at;
}

// The shape of the song bar by bar, the same for every difficulty. Group 0
// holds the beats before the first bar; group g is bar g - 1.
struct Sections {
    int down0 = 0, groups = 0;
    std::vector<double> from;          // when each group starts, and one more for where the last one ends
    std::vector<float> full;           // how full the song is, against its fullest parts
    std::vector<float> low, high;      // how much bass and how much treble there is, against the most the song has
    std::vector<uint8_t> entry;        // 1 where a section comes in louder, 2 where it comes in hard
    std::vector<uint8_t> drop;         // the bar a drop lands on: the bass comes back, or everything comes in hard
    std::vector<int> toDrop;           // in the bars that lead up to a drop, how many are left (1 for the last); 0 elsewhere
    std::vector<uint8_t> rising;       // such a bar in a build that can be heard to rise (a riser, a filter opening, the bass falling away)
    std::vector<int> phraseFrom;       // the bar phrases are counted from
    std::vector<int> part;             // which part of the song the bar belongs to, counting from 0
};

// Finds the parts of the song and its big moments.
//
// How full each bar is comes from how loud it is in absolute terms. A section
// that comes in louder is a step up that lasts. A drop is where everything
// comes in hard, or where the bass comes back after bars without it; the bars
// before it are a build when the treble rises or the bass falls away across
// them, as a riser, a drum roll or a filter do. The song is also cut into
// parts where its bars stop sounding like the ones before (a checkerboard
// kernel run along the bars' likeness to one another, after Foote), so that
// phrases are counted from where a part begins and the bars of a part that
// belong to no larger groove have their sounds told apart among themselves.
Sections FindSections(const SongAnalysis& song, const Bands& bands)
{
    Sections s;
    const std::vector<double>& beats = song.beats;
    const int nb = (int)beats.size(), nbar = (int)song.bars.size();
    while (s.down0 < nb && std::fabs(beats[(size_t)s.down0] - song.bars[0]) > 1e-6) s.down0++;
    const int groups = s.groups = nbar + 1;
    s.from.resize((size_t)groups + 1);
    s.from[0] = beats[0];
    for (int g = 1; g < groups; g++) s.from[(size_t)g] = song.bars[(size_t)g - 1];
    s.from[(size_t)groups] = beats[(size_t)nb - 1] + (beats[(size_t)nb - 1] - beats[(size_t)nb - 2]);

    // Levels: how loud each band is in each bar.
    std::vector<float> lev[3];
    for (int b = 0; b < 3; b++) lev[b].assign((size_t)groups, 0.0f);
    const std::vector<float>* env[3] = { &song.low, &song.mid, &song.high };
    const size_t ne = std::min(song.low.size(), std::min(song.mid.size(), song.high.size()));
    for (int g = 0; g < groups; g++) {
        const size_t f0 = (size_t)std::max(0.0, (s.from[(size_t)g] - song.envOffset) / song.hop);
        const size_t f1 = std::min(ne, (size_t)std::max(0.0, (s.from[(size_t)g + 1] - song.envOffset) / song.hop));
        for (int b = 0; b < 3; b++) {
            double sum = 0.0;
            for (size_t f = f0; f < f1; f++) sum += (*env[b])[f];
            if (f1 > f0) lev[b][(size_t)g] = (float)(sum / (double)(f1 - f0));
        }
    }
    auto against = [&](const std::vector<float>& v, std::vector<float>& out) {
        const float top = std::max(1e-3f, Percentile(std::vector<float>(v.begin() + 1, v.end()), 0.9));
        out.resize(v.size());
        for (size_t i = 0; i < v.size(); i++) out[i] = std::min(1.2f, v[i] / top);
    };
    {
        std::vector<float> loud((size_t)groups);
        for (int g = 0; g < groups; g++) loud[(size_t)g] = lev[0][(size_t)g] + lev[1][(size_t)g] + lev[2][(size_t)g];
        against(loud, s.full);
        for (float& v : s.full) v = std::min(1.0f, v);
        against(lev[0], s.low);
        against(lev[2], s.high);
    }
    auto pick = [&](const std::vector<float>& v, int g) { return v[(size_t)std::min(std::max(g, 0), groups - 1)]; };

    // Where a new section comes in louder: a step up that lasts (the two bars
    // from here against the two before), at the bar that takes the biggest
    // part of it. 1 marks any such bar, 2 one that comes in hard.
    s.entry.assign((size_t)groups, 0);
    {
        auto at = [&](int g) { return pick(s.full, g); };
        auto step = [&](int g) { return at(g) - at(g - 1); };
        for (int g = 2; g < groups; g++) {
            const float lasting = 0.5f * (at(g) + at(g + 1)) - 0.5f * (at(g - 1) + at(g - 2));
            if (at(g) >= 0.45f && step(g) >= 0.08f && lasting >= 0.1f && step(g) > step(g - 1) && step(g) >= step(g + 1))
                s.entry[(size_t)g] = lasting >= 0.18f && at(g) >= 0.7f ? 2 : 1;
        }
    }
    // Drops, and the bars that build up to them.
    s.drop.assign((size_t)groups, 0);
    s.toDrop.assign((size_t)groups, 0);
    s.rising.assign((size_t)groups, 0);
    // A build can come in loud itself (a riser, a roll), so a section that
    // comes in hard is a drop only if it has its bass.
    for (int g = 2; g + 1 < groups; g++) {
        const bool bassBack = pick(s.low, g) - pick(s.low, g - 1) >= 0.25f && pick(s.low, g) >= 0.75f && pick(s.low, g + 1) - pick(s.low, g - 1) >= 0.15f
                              && pick(s.full, g) >= 0.6f;
        if (((s.entry[(size_t)g] == 2 && pick(s.low, g) >= 0.5f) || bassBack) && !s.drop[(size_t)g - 1]) s.drop[(size_t)g] = 1;
    }
    // The last bar of a build can be the loudest thing so far (a snare roll
    // on top of everything) and pass for the drop. It is a bar nothing after
    // it repeats, and the drop is the bar after it, where the groove that
    // follows begins.
    {
        const std::vector<int>& repeats = song.barRepeats;
        auto repeated = [&](int g) {   // does one of the next few bars repeat bar g?
            for (int j = g + 1; j <= g + 4 && j - 1 < (int)repeats.size(); j++)
                if (repeats[(size_t)j - 1] == g - 1) return true;
            return false;
        };
        for (int g = groups - 3; g >= 2; g--)
            if (s.drop[(size_t)g] && !s.drop[(size_t)g + 1] && !repeated(g) && repeated(g + 1) && pick(s.low, g + 1) >= 0.5f && pick(s.full, g + 1) >= 0.9f * pick(s.full, g)) {
                s.drop[(size_t)g] = 0;
                s.entry[(size_t)g] = 0;
                s.drop[(size_t)g + 1] = 1;
            }
    }
    for (int d = 2; d < groups; d++) {
        if (!s.drop[(size_t)d]) continue;
        const float highEnd = std::max(pick(s.high, d - 1), pick(s.high, d - 2)), lowEnd = std::min(pick(s.low, d - 1), pick(s.low, d - 2));
        int length = 1;
        for (int k = 2; k <= 4 && d - k >= 1; k++) {
            if (s.drop[(size_t)(d - k)] || (s.entry[(size_t)(d - k + 1)] && pick(s.low, d - k + 1) >= 0.5f)) break;
            // The treble ends up bright and well above where it was, or the bass was there and has fallen away.
            if ((highEnd >= 0.4f && highEnd - pick(s.high, d - k) >= 0.08f) || (pick(s.low, d - k) >= 0.5f && pick(s.low, d - k) - lowEnd >= 0.15f)) length = k;
        }
        for (int k = 1; k <= length; k++) {
            s.toDrop[(size_t)(d - k)] = k;
            s.rising[(size_t)(d - k)] = length >= 2;
        }
    }

    // Parts. Each bar's fingerprint is the one bars are matched by (how much
    // each band rose at each sixteenth); two bars are alike when their
    // fingerprints are and they are about as loud in each band.
    std::vector<std::array<float, 48>> print((size_t)groups);
    for (int g = 0; g < groups; g++) {
        print[(size_t)g].fill(0.0f);
        const size_t f0 = (size_t)std::max(0.0, (s.from[(size_t)g] - bands.timeOffset) / bands.frameSec);
        const size_t f1 = std::min(bands.frames, (size_t)std::max(0.0, (s.from[(size_t)g + 1] - bands.timeOffset) / bands.frameSec));
        double norm = 0.0;
        for (size_t f = f0; f < f1; f++) {
            const int slot = std::min(15, (int)((double)(f - f0) / (double)(f1 - f0) * 16.0));
            for (int b = 0; b < 3; b++) print[(size_t)g][(size_t)(slot * 3 + b)] += (*bands.flux[b])[f] / bands.mean[b];
        }
        for (float v : print[(size_t)g]) norm += (double)v * v;
        norm = std::sqrt(std::max(1e-12, norm));
        for (float& v : print[(size_t)g]) v = (float)(v / norm);
    }
    auto alike = [&](int a, int b) {
        float dot = 0.0f, apart = 0.0f, size = 1e-3f;
        for (int j = 0; j < 48; j++) dot += print[(size_t)a][(size_t)j] * print[(size_t)b][(size_t)j];
        for (int k = 0; k < 3; k++) { apart += std::fabs(lev[k][(size_t)a] - lev[k][(size_t)b]); size += lev[k][(size_t)a] + lev[k][(size_t)b]; }
        return dot * (1.0f - std::min(1.0f, 3.0f * apart / size));
    };
    std::vector<float> novelty((size_t)groups, 0.0f);
    const int reach = 4;
    for (int g = 3; g + 2 < groups; g++) {
        float sum = 0.0f, weight = 0.0f;
        for (int i = 1; i <= reach; i++)
            for (int j = 1; j <= reach; j++) {
                const int a1 = g - i, a2 = g - j, b1 = g + i - 1, b2 = g + j - 1;
                if (std::min(a1, a2) < 1 || std::max(b1, b2) >= groups) continue;
                const float w = std::exp(-(float)(i * i + j * j) / 8.0f);
                sum += w * (alike(a1, a2) + alike(b1, b2) - alike(a1, b2) - alike(b1, a2));
                weight += 2.0f * w;
            }
        if (weight > 0.0f) novelty[(size_t)g] = sum / weight;
    }
    std::vector<uint8_t> starts((size_t)groups, 0);
    {
        double mean = 0.0, sq = 0.0;
        for (float v : novelty) { mean += v; sq += (double)v * v; }
        mean /= groups;
        const float bar = std::max(0.1f, (float)(mean + std::sqrt(std::max(0.0, sq / groups - mean * mean))));
        for (int g = 1; g < groups; g++) starts[(size_t)g] = g == 1 || s.entry[(size_t)g] || s.drop[(size_t)g];
        for (int g = 3; g + 2 < groups; g++) {
            if (novelty[(size_t)g] < bar || novelty[(size_t)g] <= novelty[(size_t)g - 1] || novelty[(size_t)g] < novelty[(size_t)g + 1]) continue;
            bool near = false;
            for (int j = g - 2; j <= g + 2; j++) near = near || starts[(size_t)j];
            if (!near) starts[(size_t)g] = 1;
        }
    }
    s.phraseFrom.assign((size_t)groups, 1);
    s.part.assign((size_t)groups, 0);
    for (int g = 1; g < groups; g++) {
        s.phraseFrom[(size_t)g] = starts[(size_t)g] ? g : s.phraseFrom[(size_t)g - 1];
        s.part[(size_t)g] = s.part[(size_t)g - 1] + (starts[(size_t)g] && g > 1 ? 1 : 0);
    }
    return s;
}

// Charts on the beat grid, built the way a person would chart a song.
//
// Every onset is snapped to the nearest sixteenth (or eighth-note triplet, for
// swing) when it is close enough, and measured by how far it rises above what
// is going on around it. An onset then counts by how it compares with the
// clearest onsets of its own part of the song: the piano notes of a quiet
// intro are as much "the thing to play" there as the kick drum is in a drop,
// and a faint tick between two drum hits is not. The start of a sung or
// played note counts in the same way among the notes of the tune around it,
// so a voice over loud drums is still something to play.
//
// How many notes a bar may hold follows how full the song is there, measured
// in absolute terms, so a breakdown is sparse and the drop is the busiest,
// with room for the tune where there is little else; but a bar never gets a
// note just because it may: only onsets that stand out are used, and a beat
// with nothing on it stays empty.
//
// Bars that repeat one another get their notes in the same places, so the
// chart has patterns that can be learnt; phrases still do not all look alike:
// the last bar of a phrase takes a fill from what else that bar has, and
// where a groove is one sound over and over every other phrase leans on the
// other things that play. Where a section comes in louder, its first beat
// always gets a note and the phrases are counted from there. The bars before
// a drop grow busier step by step where the song does, the last moment before
// it is left empty, and the drop itself lands on a hop.
void BuildGridChart(const std::vector<Candidate>& cands, const Bands& bands, const SongAnalysis& song, const Sections& sec, int diff, Chart& out)
{
    static const float  kPeakRate[DIFF_COUNT] = { 1.6f, 2.9f, 4.6f };     // notes a second where the song is at its fullest
    static const double kGap[DIFF_COUNT]      = { 0.3, 0.165, 0.1 };
    static const float  kClear[DIFF_COUNT]    = { 0.5f, 0.35f, 0.22f };   // how an onset must compare with the clearest ones around it
    static const float  kTune[DIFF_COUNT]     = { 0.7f, 0.5f, 0.35f };    // and the start of a note with the clearest notes of the tune around it
    static const int    kFill[DIFF_COUNT]     = { 1, 1, 1 };              // notes a fill adds to the last bar of a phrase
    static const double kRollStep[DIFF_COUNT] = { 0.4, 0.2, 0.1 };        // the fastest a build's last bar goes, in seconds a note
    const float kStepClear = 0.45f;                                       // how clear a hit on one of a build's steps must be, on any difficulty: the faint ticks of a busy mix are no roll
    const std::vector<double>& beats = song.beats;
    const int nb = (int)beats.size();
    const int down0 = sec.down0;
    const std::vector<float>& full = sec.full;
    const std::vector<double>& from = sec.from;

    // Snap onsets to the grid; the strongest one wins each grid position.
    // sub: 0..3 the sixteenths, 4 and 5 the triplet eighths (1/3, 2/3), and 6
    // and 7 the swung sixteenths (1/6, 5/6), where a song with swing puts its
    // off-beat sixteenths.
    struct Slot {
        int beat, sub; float strength; int cand;
        float impact = 0.0f, rel = 0.0f;   // how far it rises above its surroundings, and that against the clearest onsets nearby
        float tone = 0.0f, trel = 0.0f;    // how clearly a sung or played note starts here, and that against the clearest such starts nearby
        float v[3] = {};                   // each band's rise, as Bands::At gives it
        float lead = 0.0f, pitch = 0.0f;   // a note of the leading line that starts here, and how high the note here is
        bool crash = false;
    };
    // Triplet slots only for a song that uses them, and swung slots only for a
    // song that swings: enough onsets near 1/3 and 2/3 of the beat (or 1/6 and
    // 5/6) against those on the straight off-beat sixteenths, and for
    // triplets more than on the straight eighth: a song in triplets has little
    // there, while a straight one whose bass swells back after every kick
    // (which reads as an onset a fixed moment later) has plenty. A straight
    // song then cannot have a stray onset pulled onto a triplet.
    bool swing = false, triplets = false;
    {
        int swung = 0, straight = 0, trip = 0, half = 0;
        for (const Candidate& cand : cands) {
            if (cand.strength < 1.4f) continue;
            const double t = cand.frame * bands.frameSec + bands.timeOffset;
            const int i = (int)(std::upper_bound(beats.begin(), beats.end(), t) - beats.begin()) - 1;
            if (i < 0 || i + 1 >= nb) continue;
            const double period = beats[(size_t)i + 1] - beats[(size_t)i], ph = (t - beats[(size_t)i]) / period, tol = std::min(0.025, period * 0.05);
            if (std::fabs(ph - 0.5) * period < tol) half++;
            else if (std::fabs(ph - 0.25) * period < tol || std::fabs(ph - 0.75) * period < tol) straight++;
            else if (std::fabs(ph - 1.0 / 3.0) * period < tol || std::fabs(ph - 2.0 / 3.0) * period < tol) trip++;
            else if (std::fabs(ph - 1.0 / 6.0) * period < tol || std::fabs(ph - 5.0 / 6.0) * period < tol) swung++;
        }
        swing = swung >= 16 && swung > straight;
        triplets = swing || (trip >= 16 && trip * 2 > straight && trip > half);
    }
    std::unordered_map<int, Slot> slots;
    for (size_t c = 0; c < cands.size(); c++) {
        const double t = cands[c].frame * bands.frameSec + bands.timeOffset;
        const int i = (int)(std::upper_bound(beats.begin(), beats.end(), t) - beats.begin()) - 1;
        if (i < 0 || i + 1 >= nb) continue;
        const double period = beats[(size_t)i + 1] - beats[(size_t)i], ph = (t - beats[(size_t)i]) / period;
        const int q = (int)std::lround(ph * 4.0), r = triplets ? (int)std::lround(ph * 3.0) : 0, x = swing ? (int)std::lround(ph * 6.0) : 0;
        const double dq = std::fabs(ph - q / 4.0) * period, dr = std::fabs(ph - r / 3.0) * period, dx = std::fabs(ph - x / 6.0) * period;
        int beat = i, sub;
        double dist;
        if ((r == 1 || r == 2) && dr < dq && (x != 1 && x != 5 ? true : dr <= dx)) { sub = 3 + r; dist = dr; }
        else if ((x == 1 || x == 5) && dx < dq) { sub = x == 1 ? 6 : 7; dist = dx; }
        else { sub = q; dist = dq; if (sub == 4) { beat++; sub = 0; } }
        // Between grid lines is not part of the rhythm. A voice is given a
        // little more room: singers lean on the beat rather than sit on it.
        if (dist > (cands[c].lead > 0.0f ? std::min(0.058, period * 0.125) : std::min(0.04, period * 0.09))) continue;
        const int key = beat * 8 + sub;
        auto it = slots.find(key);
        if (it == slots.end()) it = slots.emplace(key, Slot{ beat, sub, cands[c].strength, (int)c }).first;
        else if (cands[c].strength > it->second.strength) { it->second.strength = cands[c].strength; it->second.cand = (int)c; }
        // A note that starts here counts whichever onset the drums put on top of it.
        if (cands[c].tone > it->second.tone) { it->second.tone = cands[c].tone; if (it->second.lead <= 0.0f) it->second.pitch = cands[c].pitch; }
        if (cands[c].lead > it->second.lead) { it->second.lead = cands[c].lead; it->second.pitch = cands[c].leadPitch; }
    }
    const double beatLen = 60.0 / std::max(40.0, song.bpm);
    auto slotTime = [&](const Slot& sl) {
        const double a = beats[(size_t)sl.beat], b = sl.beat + 1 < nb ? beats[(size_t)sl.beat + 1] : a + (a - beats[(size_t)sl.beat - 1]);
        return a + (b - a) * (sl.sub < 4 ? sl.sub / 4.0 : sl.sub < 6 ? (sl.sub - 3) / 3.0 : sl.sub == 6 ? 1.0 / 6.0 : 5.0 / 6.0);
    };
    // Which subdivisions a difficulty plays. Cozy keeps to the beats, and to
    // the eighths between them when the song is slow; Playful to eighths, and
    // to sixteenths when the song is slow. One step finer is let in for an
    // onset that is among the clearest around (a tune that comes in off the
    // beat), and in a fill: the gap between notes still keeps those from
    // turning into runs.
    auto allowed = [&](const Slot& sl, bool fill) {
        const double period = sl.beat + 1 < nb ? beats[(size_t)sl.beat + 1] - beats[(size_t)sl.beat] : 0.5;
        const bool clear = fill || sl.rel >= 0.8f || sl.trel >= 1.0f;
        if (diff == DIFF_GENTLE) return sl.sub == 0 || (sl.sub == 2 && (period > 0.62 || clear));
        if (diff == DIFF_NORMAL) return sl.sub == 0 || sl.sub == 2 || (sl.sub >= 4 && (period > 0.45 || clear)) || (sl.sub < 4 && (period > 0.68 || clear));
        return true;
    };
    auto inBar = [&](int beat) { return ((beat - down0) % 4 + 4) % 4; };
    // Where in the bar a note sits. When a bar has more clear onsets than it
    // may hold (a kick on every beat and a bass note on every eighth), these
    // decide, so what is left is a steady pulse rather than a random handful;
    // an onset that stands well above the rest still wins from off the beat.
    auto metric = [&](const Slot& sl) {
        if (sl.sub == 0) {
            const int k = inBar(sl.beat);
            return k == 0 ? 1.0f : k == 2 ? 0.95f : 0.9f;
        }
        return sl.sub == 2 ? 0.7f : sl.sub >= 6 ? 0.5f : sl.sub >= 4 ? 0.6f : 0.5f;
    };
    const int groups = sec.groups;
    auto groupOf = [&](int beat) { return beat >= down0 ? std::min(groups - 1, (beat - down0) / 4 + 1) : 0; };

    // How far each onset rises above the half second around it, in each band.
    {
        std::vector<double> prefix[3];
        for (int b = 0; b < 3; b++) {
            prefix[b].assign(bands.frames + 1, 0.0);
            for (size_t f = 0; f < bands.frames; f++) prefix[b][f + 1] = prefix[b][f] + (*bands.flux[b])[f];
        }
        const int half = std::max(2, (int)std::lround(0.25 / bands.frameSec));
        static const float kBandWeight[3] = { 1.25f, 1.0f, 0.85f };
        for (auto& kv : slots) {
            Slot& sl = kv.second;
            const int frame = cands[(size_t)sl.cand].frame;
            float* v = sl.v;
            float rise[3];
            bands.At(frame, v);
            const size_t lo = (size_t)std::max(0, frame - half), hi = std::min(bands.frames, (size_t)(frame + half + 1));
            for (int b = 0; b < 3; b++) {
                const double floor = (prefix[b][hi] - prefix[b][lo]) / (double)(hi - lo) / bands.mean[b] / bands.ref[b];
                rise[b] = std::max(0.0f, v[b] - (float)floor);
                sl.impact += kBandWeight[b] * rise[b];
            }
            sl.crash = rise[0] >= 1.2f && rise[1] >= 1.2f && rise[2] >= 1.2f;
        }
    }

    // Each onset against the clearest onsets of its own part of the song: the
    // bars around it that are about as loud. Onsets far below what is typical
    // for the whole song are held to that instead, so the hiss of a fade-out
    // does not become a tune. The starts of sung and played notes are held
    // against one another in the same way.
    std::vector<std::vector<Slot>> byGroup((size_t)groups);
    for (const auto& kv : slots) byGroup[(size_t)groupOf(kv.second.beat)].push_back(kv.second);
    {
        std::vector<float> all, allTone;
        for (const auto& kv : slots) {
            all.push_back(kv.second.impact);
            if (kv.second.tone > 0.0f) allTone.push_back(kv.second.tone);
        }
        const float typical = Percentile(all, 0.85), typicalTone = Percentile(allTone, 0.85);
        std::vector<float> pool, poolTone;
        for (int g = 0; g < groups; g++) {
            pool.clear();
            poolTone.clear();
            for (int j = std::max(0, g - 2); j <= std::min(groups - 1, g + 2); j++) {
                if (std::fabs(full[(size_t)j] - full[(size_t)g]) > 0.12f * std::max(full[(size_t)j], full[(size_t)g])) continue;
                for (const Slot& sl : byGroup[(size_t)j]) {
                    pool.push_back(sl.impact);
                    if (sl.tone > 0.0f) poolTone.push_back(sl.tone);
                }
            }
            const float ref = std::max(std::max(Percentile(pool, 0.85), 0.3f * typical), 1e-3f);
            const float refTone = std::max(std::max(Percentile(poolTone, 0.85), 0.5f * typicalTone), 1e-3f);
            for (Slot& sl : byGroup[(size_t)g]) {
                sl.rel = sl.impact / ref;
                sl.trel = sl.tone / refTone;
                if (sl.lead > 0.0f) sl.trel = std::max(sl.trel, 0.7f + 0.4f * std::min(1.0f, sl.lead));   // it has been told from the rest already
            }
        }
    }
    // A crash out of nowhere: a hit across all bands with nothing clear in the beat before it.
    for (int g = 0; g < groups; g++)
        for (Slot& sl : byGroup[(size_t)g]) {
            if (!sl.crash) continue;
            sl.crash = sl.rel >= 1.0f;
            const double t = slotTime(sl);
            for (int j = std::max(0, g - 1); j <= g && sl.crash; j++)
                for (const Slot& o : byGroup[(size_t)j]) {
                    const double u = slotTime(o);
                    if (u < t - 0.02 && u > t - beatLen * 1.1 && o.rel >= 0.35f) { sl.crash = false; break; }
                }
        }

    // Families of bars that sound alike (a bar joins the family of the bar it
    // repeats, unless the song has become much fuller or emptier since the
    // family began). A family shares one ranking of the places in the bar,
    // from what its bars have there on average, so every bar of a groove gets
    // the same notes in the same places: a pattern that can be learnt. The
    // sound at each place is averaged over the family too, so that it asks
    // for the same key every time rather than whatever one noisy reading says.
    struct Place {
        float score = 0.0f, v[3] = {}, impact = 0.0f, tone = 0.0f;
        int have = 0, clear = 0;
        int role = 2;        // the sound here among the sounds of its groove: 0 a thump, 1 a crack, 2 light
        bool tune = false;   // the notes here belong to the tune
    };
    struct Family { int members = 0; float want = 0.0f; Place place[32]; int lead = -2; };
    std::vector<int> familyOf((size_t)groups);
    std::vector<Family> families((size_t)groups);
    std::vector<float> wantOf((size_t)groups, 0.0f);
    auto clearEnough = [&](const Slot& sl) {
        return allowed(sl, false) && (sl.rel >= kClear[diff] || sl.trel >= kTune[diff] || (sl.crash && sl.rel >= 0.8f * kClear[diff]));
    };
    // In the fuller parts the drums come first, and only a strong hook holds its own against them.
    auto ownScore = [&](const Slot& sl, int g) {
        const float heard = std::max(sl.rel, (full[(size_t)g] < 0.6f ? 1.0f : 0.85f) * sl.trel);
        return std::pow(std::min(heard, 1.2f), 0.7f) * metric(sl) * (sl.trel >= 0.5f ? 1.15f : 1.0f);
    };
    for (int g = 0; g < groups; g++) {
        const int bar = g - 1;
        int root = g;
        if (bar >= 0 && bar < (int)song.barRepeats.size() && song.barRepeats[(size_t)bar] >= 0) {
            const int r = familyOf[(size_t)song.barRepeats[(size_t)bar] + 1];
            if (std::fabs(full[(size_t)r] - full[(size_t)g]) <= 0.15f * std::max(full[(size_t)r], full[(size_t)g])) root = r;
        }
        familyOf[(size_t)g] = root;
        // Two fifths of the fullest rate where the song is nearly silent,
        // rising faster the fuller it gets; and where a tune has more notes
        // than that, room for them, up to just over half the fullest rate:
        // a busy piano or a voice over next to nothing is the thing to play.
        const double length = g == 0 ? from[1] - from[0] : 4.0 * beatLen;
        int tuneNotes = 0;
        for (const Slot& sl : byGroup[(size_t)g]) tuneNotes += allowed(sl, false) && sl.trel >= std::max(0.5f, kTune[diff]);
        wantOf[(size_t)g] = kPeakRate[diff] * (float)length * (0.4f + 0.6f * full[(size_t)g] * full[(size_t)g]);
        wantOf[(size_t)g] = std::max(wantOf[(size_t)g], std::min((float)tuneNotes, kPeakRate[diff] * (float)length * 0.55f));
        Family& fam = families[(size_t)root];
        fam.members++;
        fam.want += wantOf[(size_t)g];
        for (const Slot& sl : byGroup[(size_t)g]) {
            Place& pl = fam.place[inBar(sl.beat) * 8 + sl.sub];
            if (clearEnough(sl)) { pl.score += ownScore(sl, g); pl.clear++; }
            for (int b = 0; b < 3; b++) pl.v[b] += sl.v[b];
            pl.impact += sl.impact;
            pl.tone += sl.trel;
            pl.have++;
        }
    }

    // Who leads. A phrase in which someone sings, or a lead plays, follows
    // that line: most of its notes are the melody's, over what is left of the
    // drums, which keep the first beat. In the calm parts nearly all of them
    // are. Where the line never stops in a loud part, every fourth phrase goes
    // back to the drums, for a change of hands. The rest of the song belongs
    // to the drums, with the odd note of whatever tune there is.
    std::vector<float> tuneShare((size_t)groups, 0.3f);
    std::vector<uint8_t> tuneLed((size_t)groups, 0);
    auto isTune = [&](const Slot& sl) { return sl.pitch > 0.0f && sl.trel >= std::max(0.5f, kTune[diff]) && allowed(sl, false); };
    {
        int row = 0;
        for (int g = 1; g < groups; ) {
            int end = g + 1;
            while (end < groups && end - g < 4 && sec.phraseFrom[(size_t)end] == sec.phraseFrom[(size_t)g]) end++;
            float sings = 0.0f, loud = 0.0f;
            int busy = 0;
            for (int j = g; j < end; j++) {
                int k = 0;
                for (const Slot& sl : byGroup[(size_t)j]) k += sl.lead > 0.0f && isTune(sl);
                sings += (float)k;
                loud += full[(size_t)j];
                busy += k > 0;
            }
            sings /= (float)(end - g);
            loud /= (float)(end - g);
            const float enough = std::min(1.5f, 0.75f / (float)beatLen);
            if (sings >= enough && busy * 2 >= end - g) {
                const bool drumsTurn = loud >= 0.7f && ++row % 4 == 0;
                for (int j = g; j < end && !drumsTurn; j++) { tuneLed[(size_t)j] = 1; tuneShare[(size_t)j] = loud < 0.6f ? 0.9f : 0.72f; }
            } else row = 0;
            g = end;
        }
    }

    // What each place's sound is, told among the sounds of its own groove
    // rather than by one measure for the whole song: in a sparse mix a kick
    // is all lows and a snare all mids, but in a dense one every hit raises
    // every band, and what makes the kick the kick is that it has more low
    // end than the other things that groove plays. A groove is a family of
    // at least four bars, or the bars of one part of the song that belong to
    // no such family, taken together.
    //
    // The places a groove keeps coming back to are split by their lows into
    // those that have them and those that do not, and likewise by their crack
    // (mids and highs together, as a snare or a clap has them; a kick's click
    // has little of the highs and a hi-hat little of the mids), wherever they
    // fall into two kinds. Lows without the crack are a thump, the crack
    // without lows a crack, neither is something light. Both together are a
    // snare on top of a kick in a groove whose kicks are also heard alone;
    // where no thump comes without the crack, that is simply how the kick
    // sounds there. In a dense mix the split by crack only sets the faint
    // ticks apart from everything else, so only the places with nearly as
    // much of it as the one with the most count: the snare, not every hit.
    {
        struct Reading { int root, place; float low, mid, high, crack, impact; int have; };
        const size_t parts = (size_t)sec.part.back() + 1;
        std::vector<int> grooveOf((size_t)groups, 0);
        size_t grooves = parts;
        for (int r = 0; r < groups; r++) grooveOf[(size_t)r] = families[(size_t)r].members >= 4 ? (int)grooves++ : sec.part[(size_t)r];
        std::vector<std::vector<Reading>> byGroove(grooves);
        for (int r = 0; r < groups; r++) {
            const Family& fam = families[(size_t)r];
            for (int p = 0; p < 32 && fam.members; p++) {
                const Place& pl = fam.place[p];
                const float n = (float)pl.have;
                if (pl.have) byGroove[(size_t)grooveOf[(size_t)r]].push_back({ r, p, pl.v[0] / n, pl.v[1] / n, pl.v[2] / n, std::sqrt(pl.v[1] * pl.v[2]) / n, pl.impact / n, pl.have });
            }
        }
        // The places that tell a groove's sounds apart: played in most of
        // their family's bars, and not the faint ticks in between.
        std::vector<float> faint(grooves), values;
        for (size_t k = 0; k < grooves; k++) {
            values.clear();
            for (const Reading& rd : byGroove[k]) values.push_back(rd.impact);
            faint[k] = 0.35f * Percentile(values, 0.85);
        }
        auto counts = [&](const Reading& rd) { return rd.impact >= faint[(size_t)grooveOf[(size_t)rd.root]] && rd.have * 2 >= families[(size_t)rd.root].members; };
        // Each groove's two splits. Without a split by crack, a place that
        // stands well above the groove's usual crack still sets the line.
        struct Lines { float low = 0.0f, crack = 0.0f, most = 0.0f; };
        std::vector<Lines> lines(grooves);
        std::vector<float> mostCrack((size_t)groups, 0.0f);   // per family, among the places that count
        std::vector<std::pair<float, float>> lows, cracks;
        for (size_t k = 0; k < grooves; k++) {
            lows.clear(); cracks.clear(); values.clear();
            for (const Reading& rd : byGroove[k]) {
                if (!counts(rd)) continue;
                lows.push_back({ rd.low, (float)rd.have });
                cracks.push_back({ rd.crack, (float)rd.have });
                values.push_back(rd.crack);
                mostCrack[(size_t)rd.root] = std::max(mostCrack[(size_t)rd.root], rd.crack);
                lines[k].most = std::max(lines[k].most, rd.crack);
            }
            if (lows.size() < 3) continue;
            lines[k].low = Break(lows, 1.7f, 0.08f, 1.0f);
            lines[k].crack = Break(cracks, 1.5f, 0.08f, 1.0f);
            if (lines[k].crack <= 0.0f && lines[k].most >= 1.2f * Percentile(values, 0.5) && lines[k].most >= 1.0f) lines[k].crack = 0.88f * lines[k].most;
        }
        auto isCrack = [&](const Reading& rd, const Lines& ln) { return ln.crack > 0.0f && rd.crack >= std::max(ln.crack, 0.88f * mostCrack[(size_t)rd.root]); };
        // Where a groove's sounds are all of a kind in their lows, their
        // crack or both (bars of nothing but kicks, a drum roll, a piano on
        // its own), whatever its splits leave open is settled for all those
        // places together: thumps if they have plenty of low end and no
        // more of anything else, cracks if their mids are those of a crack
        // anywhere, and light otherwise.
        std::vector<float> lowOf, midOf, bassOf;
        for (size_t k = 0; k < grooves; k++) {
            const Lines& ln = lines[k];
            lowOf.clear(); midOf.clear(); bassOf.clear();
            for (const Reading& rd : byGroove[k]) {
                if (!counts(rd)) continue;
                lowOf.push_back(rd.low);
                if ((ln.low > 0.0f && rd.low >= ln.low) || isCrack(rd, ln)) continue;
                midOf.push_back(rd.mid);
                bassOf.push_back(rd.low / std::max(std::max(rd.mid, rd.high), 0.05f));
            }
            const float usualLow = Percentile(lowOf, 0.5);
            const bool restThump = ln.low <= 0.0f && usualLow >= 1.6f && Percentile(bassOf, 0.5) >= 0.95f;
            const bool restCrack = !restThump && ln.crack <= 0.0f && Percentile(midOf, 0.5) >= bands.crackMid;
            auto hasLow = [&](const Reading& rd) { return ln.low > 0.0f ? rd.low >= ln.low : restThump && counts(rd); };
            auto hasCrack = [&](const Reading& rd) { return ln.crack > 0.0f ? isCrack(rd, ln) : restCrack && counts(rd); };
            bool bareThumps = false;
            for (const Reading& rd : byGroove[k]) bareThumps = bareThumps || (counts(rd) && hasLow(rd) && !hasCrack(rd));
            for (const Reading& rd : byGroove[k]) {
                Place& pl = families[(size_t)rd.root].place[rd.place];
                pl.role = hasCrack(rd) && (!hasLow(rd) || bareThumps) ? 1 : hasLow(rd) ? 0 : 2;
                // The first beat of the bar, when it has its share of low end,
                // is the kick whatever else lands on it.
                if (rd.place == 0 && pl.role == 1 && counts(rd) && rd.low >= std::max(1.2f, usualLow)) pl.role = 0;
            }
        }
        for (size_t k = 0; k < grooves; k++) {
            const std::vector<Reading>& list = byGroove[k];
            // A pulse where every eighth reads as a thump (a kick on the beat
            // and a bass note with a hi-hat between the beats): when the ones
            // between the beats have the larger share of highs and the
            // smaller share of lows, they are the lighter layer.
            float on[2] = {}, off[2] = {};
            int onCount = 0, offCount = 0;
            bool allThumps = true;
            for (const Reading& rd : list) {
                if (!counts(rd) || rd.place % 8 >= 4) continue;
                allThumps = allThumps && families[(size_t)rd.root].place[rd.place].role == 0;
                const float sum = rd.low + rd.mid + rd.high + 1e-3f;
                float* to = rd.place % 8 == 0 ? on : off;
                to[0] += rd.low / sum;
                to[1] += rd.high / sum;
                (rd.place % 8 == 0 ? onCount : offCount)++;
            }
            if (allThumps && onCount >= 2 && offCount >= 2 && off[1] / offCount - on[1] / onCount >= 0.03f && on[0] / onCount >= off[0] / offCount)
                for (const Reading& rd : list)
                    if (rd.place % 8 != 0) families[(size_t)rd.root].place[rd.place].role = 2;
            // The tune: places where a sung or played note usually starts,
            // unless a drum is what is heard there. A crack counts as a drum
            // only in a groove that has kicks; without them it is a piano
            // chord or a pluck.
            bool thumps = false;
            for (const Reading& rd : list) thumps = thumps || (counts(rd) && families[(size_t)rd.root].place[rd.place].role == 0);
            for (const Reading& rd : list) {
                Place& pl = families[(size_t)rd.root].place[rd.place];
                pl.tune = pl.tone / (float)pl.have >= 0.5f && (pl.role == 2 || (pl.role == 1 && !thumps));
            }
        }
    }
    // The sound a family's bars are mostly made of at this difficulty, when
    // one sound makes up nearly all of what its bars would get; -1 otherwise.
    auto leadOf = [&](Family& fam) {
        if (fam.lead != -2) return fam.lead;
        std::vector<std::pair<float, int>> ranked;
        for (int p = 0; p < 32; p++) {
            const Place& pl = fam.place[p];
            if (pl.clear * 2 > fam.members) ranked.push_back({ -pl.score, pl.tune ? 3 : pl.role });
        }
        std::sort(ranked.begin(), ranked.end());
        const size_t count = std::min(ranked.size(), (size_t)(fam.want / (float)fam.members + 0.5f));
        int of[4] = {};
        for (size_t i = 0; i < count; i++) of[ranked[i].second]++;
        fam.lead = -1;
        for (int k = 0; k < 3; k++)
            if (count >= (diff == DIFF_GENTLE ? 2u : 3u) && of[k] * 4 >= (int)count * 3) fam.lead = k;
        return fam.lead;
    };

    // The fastest step a build may reach at this tempo, in sixteenths.
    int rollStep = 1;
    while (rollStep < 8 && beatLen / 4.0 * rollStep < kRollStep[diff]) rollStep *= 2;
    // How long before a drop nothing is played: its last beat, or on Zoomies its last half beat or so.
    const double restLen = diff == DIFF_GENTLE ? beatLen * 1.05 : diff == DIFF_NORMAL ? beatLen * 0.95 : std::max(0.45 * beatLen, std::min(0.95 * beatLen, 0.3));

    std::set<double> taken;
    std::vector<Picked> picked;
    std::vector<float> score;
    std::vector<uint8_t> used, chosen;
    for (int g = 0; g < groups; g++) {
        std::vector<Slot>& list = byGroup[(size_t)g];
        const int bar = g - 1;
        Family& fam = families[(size_t)familyOf[(size_t)g]];
        // As many notes as the rest of the family, unless this bar is clearly fuller or emptier than it.
        float want = wantOf[(size_t)g];
        if (std::fabs(want - fam.want / (float)fam.members) < 0.75f) want = fam.want / (float)fam.members;
        int quota = (int)(want + 0.5f);
        // The last moment before a drop stays empty, so that it lands.
        const bool dropNext = g + 1 < groups && sec.drop[(size_t)g + 1];
        const double restFrom = dropNext ? from[(size_t)g + 1] - restLen : 1e18;
        // A build: the bars before a drop step up from quarter notes to
        // eighths to a roll, as far as the difficulty goes, wherever the song
        // has hits to play on those steps: clear ones, or in a build that can
        // be heard to rise any at all, since the rise is what is played there.
        const int left = sec.toDrop[(size_t)g];
        const bool rising = sec.rising[(size_t)g] != 0 && left <= 2;
        const int step = left == 0 ? 0 : std::min(16, rollStep * (left == 1 ? 1 : left == 2 ? 2 : 4));
        bool rolling = false;
        if (step) {
            int have = 0;
            for (const Slot& sl : list) have += sl.sub < 4 && (inBar(sl.beat) * 4 + sl.sub) % step == 0 && sl.rel >= kStepClear;
            rolling = left <= 2 && have * 5 >= 16 / step * 3;   // most of the steps have a clear hit: a roll, and its fainter hits are played too
        }
        // A drum roll is one drum over and over: every other hit has as
        // much low end against the rest as the hits between them. A kick
        // with hi-hats between its beats, carrying on into the drop, is no
        // roll.
        bool drumRoll = false;
        if (rolling) {
            float bass[2] = {};
            int hits[2] = {};
            for (const Slot& sl : list) {
                const int at = inBar(sl.beat) * 4 + sl.sub;
                if (sl.sub >= 4 || at % step != 0 || sl.rel < kStepClear) continue;
                bass[at / step % 2] += sl.v[0] / std::max(std::max(sl.v[1], sl.v[2]), 0.05f);
                hits[at / step % 2]++;
            }
            if (hits[0] && hits[1]) {
                const float a = bass[0] / (float)hits[0], b = bass[1] / (float)hits[1];
                drumRoll = a <= 1.15f * b && b <= 1.15f * a;
            }
        }
        // Phrases of four bars, counted from where the part began.
        const int sinceStart = g > 0 ? g - sec.phraseFrom[(size_t)g] : 0;
        const bool fillBar = g > 0 && !step && !dropNext && full[(size_t)g] >= 0.35f && sinceStart % (diff == DIFF_GENTLE ? 8 : 4) == (diff == DIFF_GENTLE ? 7 : 3);
        // Every other phrase of a groove that is one sound over and over
        // leans on whatever else plays: that sound keeps the strong beats and
        // gives up the rest of its places to the other sounds, if they are clear.
        const bool led = tuneLed[(size_t)g] != 0 && !step;
        // A syllable just before the next bar must not take the place of what opens that bar.
        double keepFree = 1e18;
        if (led && g + 1 < groups)
            for (const Slot& sl : byGroup[(size_t)g + 1])
                if (sl.sub == 0 && inBar(sl.beat) == 0 && clearEnough(sl) && sl.rel >= 0.5f) keepFree = slotTime(sl) - kGap[diff] + 1e-6;
        const int lead = g > 0 && !led && (sinceStart / 4) % 2 == 1 && left != 1 && left != 2 ? leadOf(fam) : -1;
        // The notes of the melody that are played whatever the drums do: the
        // clearest, as many as its share allows. A phrase it leads may hold
        // more notes than the drums alone would ask for.
        std::vector<std::pair<float, size_t>> tune;
        for (size_t k = 0; k < list.size(); k++)
            if (isTune(list[k]) && slotTime(list[k]) <= std::min(restFrom, keepFree)) tune.push_back({ -(list[k].trel + (list[k].lead > 0.0f ? 0.4f : 0.0f)) * (0.55f + 0.45f * metric(list[k])), k });
        std::sort(tune.begin(), tune.end());
        if (led) {
            const float most = kPeakRate[diff] * 4.0f * (float)beatLen * (full[(size_t)g] < 0.6f ? 0.72f : 0.85f);
            quota = std::max(quota, (int)std::min(most, (float)tune.size() / tuneShare[(size_t)g]));
        }
        const size_t mine = step ? 0 : std::min(tune.size(), (size_t)std::ceil(tuneShare[(size_t)g] * (float)quota - 0.25f));
        std::vector<uint8_t> forTune(list.size(), 0);
        for (size_t k = 0; k < mine; k++) forTune[tune[k].second] = 1;

        score.assign(list.size(), 0.0f);
        used.assign(list.size(), 0);
        chosen.assign(list.size(), 0);
        int first = -1, onSteps = 0;
        for (size_t k = 0; k < list.size(); k++) {
            const Slot& sl = list[k];
            const int place = inBar(sl.beat) * 8 + sl.sub;
            // A place most of the family plays is played here too, as long as
            // there is something there at all.
            const Place& pl = fam.place[place];
            bool ok = clearEnough(sl) || (pl.clear * 2 > fam.members && sl.rel >= 0.5f * kClear[diff]);
            const bool onStep = step && sl.sub < 4 && (inBar(sl.beat) * 4 + sl.sub) % step == 0 && (rising || sl.rel >= (rolling ? 0.5f : 1.0f) * kStepClear);
            ok = ok || onStep;
            if (slotTime(sl) > std::min(restFrom, keepFree)) ok = false;
            if (g > 0 && (sec.entry[(size_t)g] || sec.drop[(size_t)g]) && place == 0) { first = (int)k; ok = true; }
            if (!ok) { used[k] = 1; continue; }
            // The family's ranking, except where this bar has something the
            // others do not: a fill, an accent, a crash.
            const float own = ownScore(sl, g), shared = pl.score / (float)fam.members;
            score[k] = own > 1.6f * shared && clearEnough(sl) ? own : shared;
            if (lead >= 0) {
                const bool strongBeat = sl.sub == 0 && inBar(sl.beat) % 2 == 0;
                if (pl.role == lead && !pl.tune && !strongBeat) score[k] *= 0.55f;
                else if (pl.role != lead || pl.tune) score[k] *= 1.6f;
            }
            if (sl.crash) score[k] *= 1.5f;
            if (onStep) { score[k] += 10.0f; onSteps++; }
            if (led && place == 0 && (pl.role == 0 || full[(size_t)g] >= 0.6f) && clearEnough(sl)) score[k] += 8.0f;   // what opens the bar
            else if (forTune[k]) score[k] = 4.0f + 2.0f * sl.trel;
        }
        quota = std::max(quota, onSteps);
        auto take = [&](size_t k, bool opening) {
            const Slot& sl = list[k];
            const double t = slotTime(sl);
            auto it = taken.lower_bound(t);
            if (it != taken.end() && *it - t < kGap[diff]) return false;
            if (it != taken.begin() && t - *std::prev(it) < kGap[diff]) return false;
            taken.insert(t);
            const int place = inBar(sl.beat) * 8 + sl.sub;
            const Place& pl = fam.place[place];
            const Candidate& cand = cands[(size_t)sl.cand];
            Picked p{ t, cand.frame, sl.strength, sl.beat, sl.sub, bar, false };
            // Bells: where a part begins and every eight bars from there, but not in the calm parts.
            p.phraseStart = place == 0 && g > 0 && sinceStart % 8 == 0 && full[(size_t)g] >= 0.45f;
            p.accent = opening || sl.crash;
            p.drop = opening && sec.drop[(size_t)g];
            p.chordOk = place == 0 && full[(size_t)g] >= 0.8f;
            p.role = pl.role;
            p.tune = pl.tune && sl.trel >= 0.3f;
            // The hits of a roll are one drum, whatever each of them reads as: yarn to bat, unless it is the kick that rolls.
            if (step && sl.sub < 4 && (inBar(sl.beat) * 4 + sl.sub) % step == 0) {
                if (drumRoll && p.role != 0) { p.role = 1; p.tune = false; }
                p.roll = left == 1;
            }
            p.pitch = sl.pitch;
            // A note of the melody goes by its pitch, unless it opens the bar on a kick or lands with a crash.
            p.sung = p.pitch > 0.0f && !step && !p.accent && !p.drop && (forTune[k] || (led && isTune(sl)) || (p.tune && sl.lead > 0.0f)) && !(place == 0 && pl.role == 0 && (!led || full[(size_t)g] >= 0.6f));
            p.tune = p.tune || p.sung;
            p.shared = true;
            for (int b = 0; b < 3; b++) p.prof[b] = pl.v[b] / (float)pl.have;
            // Room on both sides of a section's first note, which may be two at once.
            if (opening) { const double room = p.drop ? 0.12 : 0.07; taken.insert(t - room); taken.insert(t + room); }
            picked.push_back(p);
            chosen[k] = 1;
            return true;
        };
        int got = 0;
        while (got < quota || first >= 0) {
            int best = first;
            if (best < 0)
                for (size_t k = 0; k < list.size(); k++)
                    if (!used[k] && (best < 0 || score[k] > score[(size_t)best])) best = (int)k;
            if (best < 0) break;
            const bool opening = best == first;
            first = -1;
            used[(size_t)best] = 1;
            if (take((size_t)best, opening)) got++;
        }
        // A fill: the last bar of a phrase also takes the clearest of what
        // else it has, one step finer than the difficulty usually goes, so
        // that phrases end differently from how they run.
        for (int extra = fillBar ? kFill[diff] : 0; extra > 0; extra--) {
            int best = -1;
            float bestScore = 0.0f;
            for (size_t k = 0; k < list.size(); k++) {
                const Slot& sl = list[k];
                if (chosen[k] || !allowed(sl, true) || !(sl.rel >= kClear[diff] || sl.trel >= kTune[diff]) || slotTime(sl) > restFrom) continue;
                const float own = ownScore(sl, g);
                if (best < 0 || own > bestScore) { best = (int)k; bestScore = own; }
            }
            if (best < 0) break;
            chosen[(size_t)best] = 1;
            take((size_t)best, false);
        }
    }
    std::sort(picked.begin(), picked.end(), [](const Picked& a, const Picked& b) { return a.time < b.time; });
    // Breathers: when the notes have not let up for forty seconds (a calm
    // part of the song counts as letting up), the bar that closes the current
    // phrase keeps only its first beat, the way a drummer leaves a hole
    // before coming back in.
    {
        auto starts = [&](int g) { return sec.phraseFrom[(size_t)g] == g; };
        std::vector<uint8_t> cut(picked.size(), 0);
        double since = picked.empty() ? 0.0 : picked[0].time;
        for (size_t i = 1; i < picked.size(); i++) {
            if (picked[i].time - picked[i - 1].time >= 1.5 || full[(size_t)picked[i].bar + 1] < 0.5f) since = picked[i].time;
            if (picked[i].time - since < 40.0) continue;
            int g = picked[i].bar + 1;
            while (g + 1 < groups && !starts(g + 1) && (g + 1 - sec.phraseFrom[(size_t)g + 1]) % 4 != 0) g++;
            if (g + 1 >= groups) break;
            size_t j = i;
            for (; j < picked.size() && picked[j].bar + 1 <= g; j++)
                cut[j] = picked[j].bar + 1 == g && inBar(picked[j].beat) > 0 && !sec.toDrop[(size_t)g];
            since = from[(size_t)g + 1];
            if (j > i) i = j - 1;
        }
        size_t kept = 0;
        for (size_t i = 0; i < picked.size(); i++)
            if (!cut[i]) picked[kept++] = picked[i];
        picked.resize(kept);
    }
    AssignActions(picked, bands, diff, beatLen, out);
}

// Without a steady beat: picks the strongest onsets that respect a minimum gap.
void BuildChart(const std::vector<Candidate>& cands, const Grid& grid, const Bands& bands, const Sections& sections, double frameSec, double timeOffset,
                double duration, int diff, Chart& out)
{
    if (grid.ok()) { BuildGridChart(cands, bands, *grid.song, sections, diff, out); return; }
    static const double kGap[DIFF_COUNT]         = { 0.42, 0.24, 0.13 };   // min seconds between notes
    static const double kDensity[DIFF_COUNT]     = { 1.2, 2.2, 3.6 };      // target notes per second
    static const float  kMinStrength[DIFF_COUNT] = { 1.5f, 1.25f, 1.1f };

    out.time.clear();
    out.lane.clear();
    if (cands.empty()) return;

    // Onsets compete on their strength, weighted by where they sit in the bar
    // and how intense that part of the song is.
    std::vector<float> weight(cands.size());
    for (size_t i = 0; i < cands.size(); i++) {
        const double t = cands[i].frame * frameSec + timeOffset;
        weight[i] = (cands[i].strength + 1.2f * cands[i].lead) * GridWeight(grid, t, diff) * SectionWeight(grid, t);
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
        if (c.strength < kMinStrength[diff] && c.lead <= 0.0f) continue;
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

    // Actions follow the kind of sound, as on the grid.
    std::vector<Picked> notes;
    for (int idx : picked) {
        const Candidate& c = cands[(size_t)idx];
        notes.push_back(Picked{ std::max(0.0, c.frame * frameSec + timeOffset), c.frame, c.strength, 0, 0, -1, false });
        if (c.lead > 0.0f) { notes.back().tune = notes.back().sung = true; notes.back().pitch = c.leadPitch; }
    }
    AssignActions(notes, bands, diff, 0.5, out);
}

// Gives a chart some shape after the fact.
//
// Long notes: about once every several seconds, a note with a sustained
// sound after it and little else going on becomes one to hold. It may cost a
// note or two that it would overlap, never a run of them: a long note is for
// where the music holds a sound, not a hole in a busy passage.
//
// It never takes the place of the first note of a bar, which is where
// sections begin and accents fall.
//
// Breathers, for songs without a beat grid (with one, the chart builder
// leaves them at the ends of phrases): a stretch of three quarters of a
// minute that never lets up gets a short gap opened at its quietest moment,
// but never just before the music gets louder, where the notes lead into
// what comes next.
void ShapeChart(const SongAnalysis& song, int diff, Chart& c)
{
    static const double kBeatsLong[DIFF_COUNT] = { 2.0, 2.0, 1.5 };   // how long a long note lasts, in beats
    static const double kEvery[DIFF_COUNT]  = { 9.0, 8.0, 7.0 };   // about one per this many seconds
    static const int    kMayLose[DIFF_COUNT] = { 1, 1, 2 };          // notes a long note may take the place of
    const double kBreather = 1.8;
    const size_t n = c.time.size();
    c.hold.assign(n, 0.0f);
    if (n < 8 || song.low.empty()) return;

    auto level = [&](double t) {
        const double f = (t - song.envOffset) / song.hop;
        const size_t i = (size_t)std::min(std::max(f, 0.0), (double)song.low.size() - 1.0);
        return song.low[i] + song.mid[i] + song.high[i];
    };
    c.tune.resize(n, 0);
    auto sustain = [&](double t) {   // how long the note of the leading line that starts here is held
        double best = 0.07, held = 0.0;
        for (auto it = std::lower_bound(song.lead.begin(), song.lead.end(), t - 0.07, [](const LeadNote& a, double v) { return a.time < v; }); it != song.lead.end() && it->time < t + 0.07; ++it)
            if (std::fabs(it->time - t) < best) { best = std::fabs(it->time - t); held = it->end - t; }
        return held;
    };
    std::vector<uint8_t> drop(n, 0);
    const double len = std::clamp((song.bpm > 0.0 ? 60.0 / song.bpm : 0.55) * kBeatsLong[diff], 0.8, 1.5);

    for (double from = 4.0; from + kEvery[diff] < song.duration - 3.0; from += kEvery[diff]) {
        int best = -1;
        float bestScore = 0.0f;
        double bestLen = len;
        for (size_t i = 0; i < n; i++) {
            const double t = c.time[i];
            if (t < from) continue;
            if (t >= from + kEvery[diff]) break;
            if (drop[i] || (i > 0 && c.time[i - 1] == t) || (i + 1 < n && c.time[i + 1] == t)) continue;   // not a chord
            if (t + len + 0.5 > song.duration) continue;
            const double held = i < c.tune.size() && c.tune[i] ? sustain(t) : 0.0;   // a note of the melody that is held says so itself
            const float start = level(t + 0.06);
            if (start < 0.5f && held < 0.7) continue;
            float least = start;
            for (double u = t + 0.15; u <= t + len; u += 0.05) least = std::min(least, level(u));
            if (least < 0.55f * start && held < 0.7) continue;   // the sound dies away: nothing to hold on to
            int lost = 0;
            bool opensBar = false;
            for (size_t j = i + 1; j < n && c.time[j] < t + (held >= 0.7 ? std::clamp(held, 0.8, 1.8) : len) + 0.3; j++) {
                lost++;
                const auto bar = std::lower_bound(song.bars.begin(), song.bars.end(), c.time[j] - 0.03);
                opensBar = opensBar || (bar != song.bars.end() && *bar < c.time[j] + 0.03);
            }
            if (lost > kMayLose[diff] || opensBar) continue;
            const float score = held >= 0.7 ? 1.3f + 0.4f * (float)std::min(held, 1.8) - 0.15f * (float)lost : least / start + 0.2f * start - 0.15f * (float)lost;
            if (best < 0 || score > bestScore) { best = (int)i; bestScore = score; bestLen = held >= 0.7 ? std::clamp(held, 0.8, 1.8) : len; }
        }
        if (best < 0) continue;
        c.hold[best] = (float)bestLen;
        for (size_t j = (size_t)best + 1; j < n && c.time[j] < c.time[best] + bestLen + 0.3; j++) drop[j] = 1;
    }

    // Breathers.
    if (song.bars.size() < 4) {
        double stretch = c.time[0], lastEnd = c.time[0];
        for (size_t i = 0; i < n; i++) {
            if (drop[i]) continue;
            if (c.time[i] - lastEnd >= kBreather - 0.2) stretch = c.time[i];
            lastEnd = c.time[i] + c.hold[i];
            if (c.time[i] - stretch < 45.0) continue;
            // The quietest stretch that starts on a note, away from both ends.
            int at = -1;
            float quietest = 1e9f;
            for (size_t k = 0; k < n; k++) {
                const double w = c.time[k];
                if (drop[k] || w < stretch + 8.0 || w > c.time[i] - 6.0) continue;
                bool longNote = c.hold[k] > 0.0f;
                for (size_t j = k + 1; j < n && c.time[j] < w + kBreather; j++) longNote = longNote || c.hold[j] > 0.0f;
                if (longNote) continue;
                float sum = 0.0f, next = 0.0f;
                for (double u = w + 0.3; u < w + kBreather; u += 0.1) sum += level(u);
                for (double u = w + kBreather + 0.3; u < w + 2.0 * kBreather; u += 0.1) next += level(u);
                if (next > 1.2f * sum) continue;
                if (sum < quietest) { quietest = sum; at = (int)k; }
            }
            if (at < 0) { stretch = c.time[i]; continue; }
            for (size_t j = (size_t)at + 1; j < n && c.time[j] < c.time[at] + kBreather; j++) drop[j] = 1;
            stretch = c.time[at] + kBreather;
        }
    }

    Chart kept;
    for (size_t i = 0; i < n; i++) {
        if (drop[i]) continue;
        kept.time.push_back(c.time[i]);
        kept.lane.push_back(c.lane[i]);
        kept.hold.push_back(c.hold[i]);
        kept.tune.push_back(c.tune[i]);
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
#ifndef __EMSCRIPTEN__
    // The leading line does not depend on anything here, so it is looked for meanwhile.
    std::vector<LeadNote>& lead = out.lead;
    std::thread line([&lead, pcm, frames, channels, sampleRate] { lead = FindLead(pcm, frames, channels, sampleRate); });
#endif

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

    // Pitch class of each bin, where bins are narrow enough to tell
    // semitones apart (400 Hz to 4 kHz); -1 elsewhere. Only spectral peaks
    // count, so a tone's spread into the bins beside it does not.
    std::vector<int8_t> pitchClass(kFftHalf, -1);
    std::vector<float> mags(kFftHalf, 0.0f);
    for (int k = 1; k < kFftHalf; k++) {
        const double hz = k * binHz;
        if (hz < 400.0 || hz > 4000.0) continue;
        const int midi = (int)std::lround(12.0 * std::log2(hz / 440.0)) + 69;
        pitchClass[k] = (int8_t)(midi % 12);
    }
    double chroma[12] = {};

    // Where sung and played notes start (a voice, a piano, a lead), which the
    // flux alone cannot tell from drums. A note that starts raises a few
    // narrow peaks between 200 Hz and 2 kHz and they stay up, so each bin is
    // compared a little after a frame (the least it holds over 64 ms) with a
    // little before it (the most it held): a lasting step up. A drum raises
    // nearly every bin at once and they do not stay up, so what most bins did
    // is taken off as the broad part, and the noise of a snare never holds its
    // least for long. Bins are widened to their neighbours first, so that a
    // voice that wavers or glides is not a new note at every turn.
    const int toneFrom = std::max(2, (int)std::lround(200.0 / binHz)), toneTo = std::min(kFftHalf - 2, (int)std::lround(2000.0 / binHz));
    const int toneBins = toneTo - toneFrom, kToneSkip = 3, kToneReach = 10, kToneRing = 2 * kToneReach + 1;
    std::vector<float> ring((size_t)kToneRing * (size_t)toneBins, 0.0f), step((size_t)toneBins), sorted((size_t)toneBins);
    std::vector<float> tone(nf, 0.0f), tonePitch(nf, 0.0f);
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
                const float mag = std::sqrt(re[k] * re[k] + im[k] * im[k]);
                const float m = std::log1p(mag);
                mags[(size_t)k] = mag;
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

        // The lasting step up at the frame kToneReach frames back, now that
        // the frames after it are known.
        float* latest = &ring[(f % (size_t)kToneRing) * (size_t)toneBins];
        for (int k = 0; k < toneBins; k++) latest[k] = std::max(prev[toneFrom + k], std::max(prev[toneFrom + k - 1], prev[toneFrom + k + 1]));
        if (f >= (size_t)(2 * kToneReach)) {
            const size_t c = f - (size_t)kToneReach;
            for (int k = 0; k < toneBins; k++) {
                float after = 1e9f, before = 0.0f;
                for (int d = kToneSkip; d <= kToneReach; d++) {
                    after = std::min(after, ring[((c + (size_t)d) % (size_t)kToneRing) * (size_t)toneBins + (size_t)k]);
                    before = std::max(before, ring[((c - (size_t)d) % (size_t)kToneRing) * (size_t)toneBins + (size_t)k]);
                }
                step[(size_t)k] = std::max(0.0f, after - before);
            }
            sorted = step;
            std::nth_element(sorted.begin(), sorted.begin() + toneBins * 6 / 10, sorted.end());
            const float broad = 1.5f * sorted[(size_t)(toneBins * 6 / 10)];
            float sum = 0.0f;
            for (int k = 0; k < toneBins; k++) {
                step[(size_t)k] = std::max(0.0f, step[(size_t)k] - broad);
                sum += step[(size_t)k];
            }
            tone[c] = sum;
            // Its pitch: the fundamental whose first five harmonics gather the
            // most of what rose, which also finds a note whose fundamental is
            // hidden under the one still ringing before it.
            if (sum > 0.0f) {
                static const float kPartial[5] = { 1.0f, 0.8f, 0.6f, 0.5f, 0.4f };
                float best = 0.0f;
                for (float f0 = 7.0f; f0 < 48.0f; f0 *= 1.0145f) {   // in bins, a quarter of a semitone apart
                    float gathered = 0.0f;
                    for (int h = 1; h <= 5; h++) {
                        const float x = f0 * (float)h - (float)toneFrom;
                        if (x > (float)(toneBins - 2)) break;
                        if (x < 0.0f) continue;
                        const int k = (int)x;
                        gathered += kPartial[h - 1] * (step[(size_t)k] + (step[(size_t)k + 1] - step[(size_t)k]) * (x - (float)k));
                    }
                    if (gathered > best) { best = gathered; tonePitch[c] = std::log2(f0 * (float)binHz); }
                }
            }
        }
        for (int k = 2; k + 1 < kFftHalf; k++)
            if (pitchClass[(size_t)k] >= 0 && mags[(size_t)k] > mags[(size_t)k - 1] && mags[(size_t)k] >= mags[(size_t)k + 1])
                chroma[pitchClass[(size_t)k]] += mags[(size_t)k];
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

    // Note starts: where the lasting step up peaks, well above what is around
    // it. Nearly all of them come with an onset the flux found too, which
    // then knows a note starts there and at what pitch; the few that do not
    // (a voice sliding into a note) become onsets of their own.
    {
        std::vector<double> prefix(nf + 1, 0.0);
        for (size_t i = 0; i < nf; i++) prefix[i + 1] = prefix[i] + tone[i];
        const double globalMean = prefix[nf] / (double)nf;
        const size_t had = cands.size();
        size_t at = 0;
        for (size_t i = 4; i + 4 < nf && globalMean > 1e-9; i++) {
            const float v = tone[i];
            bool peak = v > 0.0f;
            for (size_t j = 1; j <= 4 && peak; j++) peak = v >= tone[i - j] && v > tone[i + j];
            if (!peak) continue;
            const size_t lo = i > (size_t)halfWin ? i - halfWin : 0, hi = std::min(nf, i + (size_t)halfWin + 1);
            const float s = (float)(v / ((prefix[hi] - prefix[lo]) / (double)(hi - lo) + 0.5 * globalMean));
            if (s <= 1.5f) continue;
            while (at < had && cands[at].frame < (int)i - 5) at++;
            size_t nearest = had;
            for (size_t j = at; j < had && cands[j].frame <= (int)i + 5; j++)
                if (nearest == had || std::abs(cands[j].frame - (int)i) < std::abs(cands[nearest].frame - (int)i)) nearest = j;
            if (nearest == had) cands.push_back({ (int)i, 1.2f, centroid[i], s, tonePitch[i] });
            else if (s > cands[nearest].tone) { cands[nearest].tone = s; cands[nearest].pitch = tonePitch[i]; }
        }
        std::sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) { return a.frame < b.frame; });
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

    // ---- Key ----
    // The usual key-finding method (Krumhansl and Kessler's profiles): the
    // pitch-class profile is compared with every major and minor key and the
    // best correlation wins.
    {
        static const double kMajor[12] = { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
        static const double kMinor[12] = { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };
        auto correlate = [&](const double* profile, int tonic) {
            double mx = 0, my = 0;
            for (int i = 0; i < 12; i++) { mx += chroma[(tonic + i) % 12]; my += profile[i]; }
            mx /= 12; my /= 12;
            double sxy = 0, sxx = 0, syy = 0;
            for (int i = 0; i < 12; i++) {
                const double x = chroma[(tonic + i) % 12] - mx, y = profile[i] - my;
                sxy += x * y; sxx += x * x; syy += y * y;
            }
            return sxx > 0 && syy > 0 ? sxy / std::sqrt(sxx * syy) : 0.0;
        };
        double best = -2.0;
        for (int tonic = 0; tonic < 12; tonic++)
            for (int minor = 0; minor < 2; minor++) {
                const double r = correlate(minor ? kMinor : kMajor, tonic);
                if (r > best) { best = r; out.keyTonic = tonic; out.keyMinor = minor != 0; }
            }
        out.keyConfidence = (float)best;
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
    // The leading line, voice or instrument. Most of its notes start with an
    // onset that is known already; a voice that slides in brings its own.
#ifdef __EMSCRIPTEN__
    out.lead = FindLead(pcm, frames, channels, sampleRate);
#else
    line.join();
#endif
    if (out.beats.size() >= 16) {
        // A soft sound swells into its notes, and is heard as being in time
        // although it peaks late. If the line sits off the sixteenths by about
        // the same all through the song, that is how it is played, and it is
        // taken off.
        double x = 0.0, y = 0.0, step = 0.0;
        int count = 0;
        auto phase = [&](double t, double& period) {
            const auto it = std::upper_bound(out.beats.begin(), out.beats.end(), t);
            if (it == out.beats.begin() || it == out.beats.end()) return -1.0;
            period = (*it - *(it - 1)) / 4.0;
            return (t - *(it - 1)) / period;
        };
        for (const LeadNote& l : out.lead) {
            double period = 0.0;
            const double at = phase(l.time, period);
            if (at < 0.0) continue;
            x += std::cos(kTwoPi * at); y += std::sin(kTwoPi * at);
            step += period;
            count++;
        }
        if (count >= 40 && std::hypot(x, y) / count >= 0.18) {
            const double late = std::clamp(std::atan2(y, x) / kTwoPi * step / count, -0.03, 0.07);
            for (LeadNote& l : out.lead) { l.time -= late; l.end -= late; }
        }
    }
    {
        std::vector<float> clarity;
        for (const LeadNote& l : out.lead) clarity.push_back(l.clarity);
        const float usual = std::max(0.05f, Percentile(clarity, 0.75));
        const size_t had = cands.size();
        size_t at = 0;
        for (const LeadNote& l : out.lead) {
            const int f = (int)std::lround((l.time - noteOffset) / frameSec), reach = (int)std::lround(0.045 / frameSec);
            if (f < 2 || f + 2 >= (int)nf) continue;
            while (at < had && cands[at].frame < f - reach) at++;
            size_t nearest = had;
            float bestFit = -1.0f;
            for (size_t j = at; j < had && cands[j].frame <= f + reach; j++) {   // the strongest one close by: where the syllable lands
                const float fit = std::min(3.0f, cands[j].strength) * (1.0f - 0.6f * (float)std::abs(cands[j].frame - f) / (float)(reach + 1));
                if (fit > bestFit) { bestFit = fit; nearest = j; }
            }
            if (nearest == had) { cands.push_back({ f, 1.2f, centroid[(size_t)f] }); nearest = cands.size() - 1; }
            Candidate& c = cands[nearest];
            const float lead = std::min(1.2f, l.clarity / usual);
            if (lead <= c.lead) continue;
            c.lead = lead;
            c.leadPitch = l.pitch;
        }
        std::sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) { return a.frame < b.frame; });
    }

    Grid grid;
    grid.song = &out;
    Bands bands;
    bands.frameSec = frameSec;
    bands.timeOffset = noteOffset;
    bands.frames = nf;
    for (int b = 0; b < 3; b++) { bands.flux[b] = &flux[b]; bands.mean[b] = bandMean[b]; }
    {   // what is typical for each band at an onset in this song
        std::vector<float> at[3];
        for (const Candidate& c : cands) {
            float v[3];
            bands.At(c.frame, v);
            for (int b = 0; b < 3; b++) at[b].push_back(v[b]);
        }
        for (int b = 0; b < 3; b++) bands.ref[b] = std::max(1e-3f, Percentile(at[b], 0.5));
        // What a thump is in this song: among the clear hits (where the mids or
        // highs rose well), one with more low end than most. The old fixed values
        // are the ceiling, so a sparse mix with lows-only kicks keeps working as
        // it did. Cracks keep their fixed threshold, so hi-hats stay light.
        std::vector<float> lowOf, ratioOf;
        for (const Candidate& c : cands) {
            if (c.strength < 1.4f) continue;
            float v[3];
            bands.At(c.frame, v);
            if (std::max(v[1], v[2]) < 1.2f && v[0] < 2.0f) continue;
            lowOf.push_back(v[0]);
            ratioOf.push_back(v[0] / std::max(v[1], 0.05f));
        }
        if (lowOf.size() >= 32) {
            bands.thumpLow = std::clamp(Percentile(lowOf, 0.5), 1.0f, 2.0f);
            bands.thumpRatio = std::clamp(Percentile(ratioOf, 0.6), 0.55f, 1.6f);
        }
    }
    if (gAnalysisDebug) {
        AnalysisDebug& dbg = *gAnalysisDebug;
        dbg.frameSec = frameSec;
        dbg.timeOffset = noteOffset;
        for (int b = 0; b < 3; b++) {
            dbg.flux[b].resize(nf);
            for (size_t i = 0; i < nf; i++) dbg.flux[b][i] = flux[b][i] / bands.mean[b] / bands.ref[b];
        }
        for (const Candidate& cand : cands) {
            float v[3];
            bands.At(cand.frame, v);
            dbg.candTime.push_back((float)(cand.frame * frameSec + noteOffset));
            dbg.candStrength.push_back(cand.strength);
            for (int b = 0; b < 3; b++) dbg.candV[b].push_back(v[b]);
        }
    }
    Sections sections;
    if (grid.ok()) sections = FindSections(out, bands);
    for (int d = 0; d < DIFF_COUNT; d++)
        BuildChart(cands, grid, bands, sections, frameSec, noteOffset, out.duration, d, out.charts[d]);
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
