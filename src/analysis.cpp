#include "analysis.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <numeric>
#include <set>
#include <unordered_map>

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

struct Picked { double time; int frame; float strength; int beat, sub, bar; bool phraseStart; };

// Gives the picked notes their actions: by the kind of sound, the same sound
// always asking for the same action; accents at the start of phrases become
// bells on Zoomies; very fast repeats of one key are moved to another; and a
// few strong beats where a thump and a tick land together become two at once.
void AssignActions(const std::vector<Picked>& picked, const Bands& bands, int diff, Chart& out)
{
    static const double kJack[DIFF_COUNT]  = { 0.42, 0.21, 0.135 };   // the same key again faster than this is moved
    static const double kChordShare[DIFF_COUNT] = { 0.0, 0.04, 0.1 };
    const size_t n = picked.size();
    std::vector<int> action(n);
    std::vector<std::array<float, 3>> prof(n);
    for (size_t i = 0; i < n; i++) {
        bands.At(picked[i].frame, prof[i].data());
        action[i] = ActionFor(SoundClass(prof[i].data(), bands), diff, prof[i].data());
    }
    // Bells ring in each four-bar phrase on Zoomies: with the thump when the
    // phrase opens on one (as two at once, below), in place of the note otherwise.
    if (diff == DIFF_INTENSE)
        for (size_t i = 0; i < n; i++)
            if (picked[i].phraseStart && action[i] != 0) action[i] = 3;

    // Very fast repeats of one key: the second goes to the sound's next-best action.
    for (size_t i = 1; i < n; i++) {
        if (action[i] != action[i - 1] || picked[i].time - picked[i - 1].time >= kJack[diff]) continue;
        if (diff == DIFF_GENTLE) { action[i] = 1 - action[i]; continue; }
        const float* v = prof[i].data();
        int best = -1;
        float bestV = -1.0f;
        for (int c = 0; c < 3; c++) {
            const int a = ActionFor(c, diff);
            if (a == action[i]) continue;
            if (v[c] > bestV) { bestV = v[c]; best = a; }
        }
        if (best >= 0 && (i + 1 >= n || best != action[i + 1] || picked[i + 1].time - picked[i].time >= kJack[diff])) action[i] = best;
    }

    out.time.clear(); out.lane.clear(); out.hold.clear();
    const size_t chordsAllowed = (size_t)(n * kChordShare[diff]);
    size_t chords = 0;
    for (size_t i = 0; i < n; i++) {
        out.time.push_back(picked[i].time);
        out.lane.push_back((uint8_t)action[i]);
        // Two at once: a thump with something light on a beat, with room on both
        // sides, or a thump with the bell that opens a phrase on Zoomies.
        if (action[i] != 0 || picked[i].sub != 0) continue;
        const bool phrase = picked[i].phraseStart && diff == DIFF_INTENSE;
        if (!phrase && chords >= chordsAllowed) continue;
        const double before = i > 0 ? picked[i].time - picked[i - 1].time : 9.0, after = i + 1 < n ? picked[i + 1].time - picked[i].time : 9.0;
        if (before < (phrase ? 0.16 : 0.24) || after < (phrase ? 0.16 : 0.24)) continue;
        const float* v = prof[i].data();
        if (!phrase && !(v[2] >= 1.0f && v[0] >= 1.0f)) continue;
        out.time.push_back(picked[i].time);
        out.lane.push_back((uint8_t)(phrase ? 3 : 2));
        chords++;
    }
}

// Charts on the beat grid. Every onset is snapped to the nearest sixteenth (or
// eighth-note triplet, for swing) when it is close enough. Each bar gets a
// number of notes from the difficulty and how intense that bar is; within it
// the strongest onsets win, with the downbeat counting most, then the other
// beats, then off-beats. Notes keep a minimum distance and, on the easier
// difficulties, stay off the finer subdivisions.
void BuildGridChart(const std::vector<Candidate>& cands, const Bands& bands, const SongAnalysis& song, int diff, Chart& out)
{
    static const float  kPerBeat[DIFF_COUNT]  = { 0.62f, 1.05f, 1.75f };   // notes per beat in an average bar
    static const float  kMaxRate[DIFF_COUNT]  = { 1.6f, 2.9f, 4.6f };      // and never more than this many a second
    static const double kGap[DIFF_COUNT]      = { 0.3, 0.165, 0.1 };
    static const float  kMinStrength[DIFF_COUNT] = { 1.3f, 1.2f, 1.1f };
    const std::vector<double>& beats = song.beats;
    const int nb = (int)beats.size();
    int down0 = 0;
    while (down0 < nb && std::fabs(beats[(size_t)down0] - song.bars[0]) > 1e-6) down0++;

    // Snap onsets to the grid; the strongest one wins each grid position.
    // sub: 0..3 the sixteenths, 4 and 5 the triplet eighths (1/3, 2/3), and 6
    // and 7 the swung sixteenths (1/6, 5/6), where a song with swing puts its
    // off-beat sixteenths.
    struct Slot { int beat, sub; float strength; int cand; };
    // Triplet slots only for a song that uses them, and swung slots only for a
    // song that swings: enough onsets near 1/3 and 2/3 of the beat (or 1/6 and
    // 5/6) against those on the straight off-beat sixteenths. A straight song
    // then cannot have a stray onset pulled onto a triplet.
    bool swing = false, triplets = false;
    {
        int swung = 0, straight = 0, trip = 0;
        for (const Candidate& cand : cands) {
            if (cand.strength < 1.4f) continue;
            const double t = cand.frame * bands.frameSec + bands.timeOffset;
            const int i = (int)(std::upper_bound(beats.begin(), beats.end(), t) - beats.begin()) - 1;
            if (i < 0 || i + 1 >= nb) continue;
            const double period = beats[(size_t)i + 1] - beats[(size_t)i], ph = (t - beats[(size_t)i]) / period, tol = std::min(0.025, period * 0.05);
            if (std::fabs(ph - 0.25) * period < tol || std::fabs(ph - 0.75) * period < tol) straight++;
            else if (std::fabs(ph - 1.0 / 3.0) * period < tol || std::fabs(ph - 2.0 / 3.0) * period < tol) trip++;
            else if (std::fabs(ph - 1.0 / 6.0) * period < tol || std::fabs(ph - 5.0 / 6.0) * period < tol) swung++;
        }
        swing = swung >= 16 && swung > straight;
        triplets = swing || (trip >= 16 && trip * 2 > straight);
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
        if (dist > std::min(0.04, period * 0.09)) continue;   // between grid lines: not part of the rhythm
        const int key = beat * 8 + sub;
        auto it = slots.find(key);
        if (it == slots.end() || cands[c].strength > it->second.strength) slots[key] = Slot{ beat, sub, cands[c].strength, (int)c };
    }
    auto slotTime = [&](const Slot& sl) {
        const double a = beats[(size_t)sl.beat], b = sl.beat + 1 < nb ? beats[(size_t)sl.beat + 1] : a + (a - beats[(size_t)sl.beat - 1]);
        return a + (b - a) * (sl.sub < 4 ? sl.sub / 4.0 : sl.sub < 6 ? (sl.sub - 3) / 3.0 : sl.sub == 6 ? 1.0 / 6.0 : 5.0 / 6.0);
    };
    auto allowed = [&](const Slot& sl) {
        const double period = sl.beat + 1 < nb ? beats[(size_t)sl.beat + 1] - beats[(size_t)sl.beat] : 0.5;
        if (diff == DIFF_GENTLE) return sl.sub == 0 || (sl.sub == 2 && period > 0.62);
        if (diff == DIFF_NORMAL) return sl.sub == 0 || sl.sub == 2 || (sl.sub >= 4 && period > 0.45) || (sl.sub < 4 && period > 0.68);
        return true;
    };
    auto metric = [&](const Slot& sl) {
        if (sl.sub == 0) {
            const int k = ((sl.beat - down0) % 4 + 4) % 4;
            return k == 0 ? 1.0f : k == 2 ? 0.88f : 0.84f;
        }
        return sl.sub == 2 ? 0.62f : sl.sub >= 6 ? 0.45f : sl.sub >= 4 ? 0.55f : 0.42f;
    };
    auto barOf = [&](int beat) { return beat >= down0 ? (beat - down0) / 4 : -1; };

    // Group by bar and fill each bar's quota.
    std::vector<std::vector<Slot>> byBar(song.bars.size() + 1);
    for (const auto& kv : slots) {
        const Slot& sl = kv.second;
        if (sl.strength < kMinStrength[diff] || !allowed(sl)) continue;
        const int bar = barOf(sl.beat);
        byBar[(size_t)std::min((int)song.bars.size(), bar + 1)].push_back(sl);   // [0] holds the beats before the first bar
    }
    std::set<double> taken;
    std::vector<Picked> picked;
    float carry = 0.0f;
    for (size_t g = 0; g < byBar.size(); g++) {
        std::vector<Slot>& list = byBar[g];
        const int bar = (int)g - 1;
        const float energy = bar >= 0 && bar < (int)song.barEnergy.size() ? song.barEnergy[(size_t)bar] : 0.4f;
        const float factor = 0.55f + 0.9f * energy;
        double length = 0.0;
        if (bar >= 0 && bar + 1 < (int)song.bars.size()) length = song.bars[(size_t)bar + 1] - song.bars[(size_t)bar];
        else if (bar >= 0) length = 4.0 * (beats[(size_t)nb - 1] - beats[(size_t)nb - 2]);
        else length = song.bars[0] - beats[0];
        const double beatLen = 60.0 / std::max(40.0, song.bpm);
        float want = kPerBeat[diff] * (float)(length / beatLen) * factor + carry;
        want = std::min(want, kMaxRate[diff] * (float)length);
        const int quota = (int)want;
        carry = std::min(1.0f, want - (float)quota);
        // Greedy, best first; each sound already used in this bar counts for a
        // little less, so a bar of kick and snare becomes kick, snare, kick,
        // snare rather than four kicks.
        std::vector<float> base(list.size());
        std::vector<int> kind(list.size());
        for (size_t k = 0; k < list.size(); k++) {
            float v[3];
            bands.At(cands[(size_t)list[k].cand].frame, v);
            kind[k] = SoundClass(v, bands);
            base[k] = std::pow(list[k].strength, 0.7f) * metric(list[k]);
        }
        std::vector<uint8_t> used(list.size(), 0);
        int got = 0, perKind[3] = {};
        while (got < quota) {
            int best = -1;
            float bestScore = 0.0f;
            for (size_t k = 0; k < list.size(); k++) {
                if (used[k]) continue;
                const float sc = base[k] * std::pow(0.62f, (float)perKind[kind[k]]);
                if (best < 0 || sc > bestScore) { best = (int)k; bestScore = sc; }
            }
            if (best < 0) break;
            used[(size_t)best] = 1;
            const Slot& sl = list[(size_t)best];
            const double t = slotTime(sl);
            auto it = taken.lower_bound(t);
            if (it != taken.end() && *it - t < kGap[diff]) continue;
            if (it != taken.begin() && t - *std::prev(it) < kGap[diff]) continue;
            taken.insert(t);
            const bool phrase = sl.sub == 0 && bar >= 0 && bar % 4 == 0 && ((sl.beat - down0) % 4 + 4) % 4 == 0;
            picked.push_back(Picked{ t, cands[(size_t)sl.cand].frame, sl.strength, sl.beat, sl.sub, bar, phrase });
            perKind[kind[(size_t)best]]++;
            got++;
        }
    }
    std::sort(picked.begin(), picked.end(), [](const Picked& a, const Picked& b) { return a.time < b.time; });
    AssignActions(picked, bands, diff, out);
}

// Without a steady beat: picks the strongest onsets that respect a minimum gap.
void BuildChart(const std::vector<Candidate>& cands, const Grid& grid, const Bands& bands, double frameSec, double timeOffset,
                double duration, int diff, Chart& out)
{
    if (grid.ok()) { BuildGridChart(cands, bands, *grid.song, diff, out); return; }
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

    // Actions follow the kind of sound, as on the grid.
    std::vector<Picked> notes;
    for (int idx : picked) {
        const Candidate& c = cands[(size_t)idx];
        notes.push_back(Picked{ std::max(0.0, c.frame * frameSec + timeOffset), c.frame, c.strength, 0, 0, -1, false });
    }
    AssignActions(notes, bands, diff, out);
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
    static const double kBeatsLong[DIFF_COUNT] = { 2.0, 2.0, 1.5 };   // how long a long note lasts, in beats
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
    const double len = std::clamp((song.bpm > 0.0 ? 60.0 / song.bpm : 0.55) * kBeatsLong[diff], 0.8, 1.5);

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
    for (int d = 0; d < DIFF_COUNT; d++)
        BuildChart(cands, grid, bands, frameSec, noteOffset, out.duration, d, out.charts[d]);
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
