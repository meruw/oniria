// The opening film. Included by main.cpp, once, after the user interface helpers.
//
// A ball of yarn rolls once around and lays its thread; where it passes, flowers, stars,
// paws and more yarn pop up on three orbits. Everything spirals in, the ball bursts, and out
// come a cat drawn in one line and the name of the game. How the name arrives is different
// each time: the ball writes it with its thread, the cat sits down as its first letter, or the
// ball hops along the letters and stays as the dot of the last one. Then the cat opens as a
// window onto the menu. About five seconds; any key, click or button jumps to the window.
//
// The whole film is one function of time, drawn with flat shapes in a 1280 x 720 frame that
// is scaled and centred to fit. Unlike the rest of the game it is not made of big pixels: it
// has a sheet of its own, twice the size of the window, so that its lines come out smooth.
#pragma once

#include "intro_letters.h"

namespace intro {

// ---- its colours: a few evenings, one picked at random ----
struct Look { Color paper, ink, ink2, star, sat, glint, shapes[5]; };   // the last shape colour is the ink
static const Look kLooks[] = {
    { { 36, 29, 51, 255 },  { 251, 238, 230, 255 }, { 252, 204, 150, 255 }, { 240, 128, 144, 255 }, { 251, 214, 92, 255 },  { 198, 107, 125, 255 }, { { 240, 128, 144, 255 }, { 252, 204, 150, 255 }, { 143, 211, 168, 255 }, { 115, 199, 242, 255 }, { 251, 238, 230, 255 } } },
    { { 9, 13, 45, 255 },   { 255, 242, 216, 255 }, { 255, 190, 59, 255 },  { 255, 190, 59, 255 },  { 255, 107, 92, 255 },  { 194, 146, 56, 255 },  { { 255, 190, 59, 255 }, { 255, 107, 92, 255 }, { 47, 203, 176, 255 }, { 91, 141, 239, 255 }, { 255, 242, 216, 255 } } },
    { { 11, 34, 31, 255 },  { 255, 250, 231, 255 }, { 255, 201, 77, 255 },  { 255, 201, 77, 255 },  { 255, 143, 163, 255 }, { 194, 159, 66, 255 },  { { 111, 191, 95, 255 }, { 255, 201, 77, 255 }, { 255, 143, 163, 255 }, { 63, 167, 214, 255 }, { 255, 250, 231, 255 } } },
    { { 22, 21, 37, 255 },  { 255, 242, 219, 255 }, { 242, 183, 5, 255 },   { 242, 96, 12, 255 },   { 14, 140, 138, 255 },  { 187, 77, 18, 255 },   { { 242, 96, 12, 255 }, { 242, 183, 5, 255 }, { 14, 140, 138, 255 }, { 215, 38, 61, 255 }, { 255, 242, 219, 255 } } },
    { { 10, 15, 38, 255 },  { 241, 245, 255, 255 }, { 249, 224, 140, 255 }, { 255, 210, 63, 255 },  { 255, 94, 138, 255 },  { 194, 161, 57, 255 },  { { 255, 210, 63, 255 }, { 255, 94, 138, 255 }, { 57, 230, 200, 255 }, { 124, 140, 255, 255 }, { 241, 245, 255, 255 } } },
};
const int kLookCount = (int)(sizeof(kLooks) / sizeof(kLooks[0]));

// ---- how the name arrives ----
enum End { THREAD, SEATED, HOPS, END_COUNT };

// ---- time ----
const float kFast = 1.45f, kLap0 = 0.15f, kLap1 = 0.95f, kWind = 2.12f, kPull0 = 2.30f, kPull1 = 2.55f, kSeed = 2.48f;   // the orbits run on a faster clock, `w`
const float kShift = kSeed / kFast - 2.08f, kPop = 2.08f, kLeave = 4.55f, kHole = 4.94f, kEnd = 5.62f;                  // everything from the burst on runs on `t`
const float kCX = 640.0f, kCY = 360.0f, kTau = 2.0f * kPi, kCatY = 272.0f, kCatR = 64.0f, kSize = 158.0f, kBase = 0.36f, kSeedR = 16.0f;

static float gTime = 0.0f, gHeard = 0.0f;   // where the film is, and up to where its sounds have been played
static Look  P = kLooks[0];
static int   gEnd = THREAD, gLookDot = 0;   // which ending, and what sits on the first i

static float Clamp01(float x) { return std::clamp(x, 0.0f, 1.0f); }
static float Prog(float t, float a, float b) { return Clamp01((t - a) / (b - a)); }
static float Mixf(float a, float b, float p) { return a + (b - a) * p; }
static float Smooth(float p) { return p * p * (3.0f - 2.0f * p); }
static float EOut(float p) { return 1.0f - powf(1.0f - p, 3.0f); }
static float EIn(float p) { return p * p * p; }
static float EInOut(float p) { return p < 0.5f ? 4.0f * p * p * p : 1.0f - powf(-2.0f * p + 2.0f, 3.0f) / 2.0f; }
static float EBack(float p, float c = 1.70158f) { return 1.0f + (c + 1.0f) * powf(p - 1.0f, 3.0f) + c * powf(p - 1.0f, 2.0f); }
static float Spring(float p) { return p <= 0.0f ? 0.0f : p >= 1.0f ? 1.0f : 1.0f - expf(-7.0f * p) * cosf(11.0f * p); }
static float Bump(float t, float c, float w) { return std::max(0.0f, 1.0f - std::fabs(t - c) / w); }
static float Hash(int i) { const float v = sinf(i * 127.1f + 11.7f) * 43758.5453f; return v - std::floor(v); }
static Color MixC(Color a, Color b, float p) { return Color{ (unsigned char)Mixf(a.r, b.r, p), (unsigned char)Mixf(a.g, b.g, p), (unsigned char)Mixf(a.b, b.b, p), (unsigned char)Mixf(a.a, b.a, p) }; }

// ---- drawing ----
struct Push {   // a place to draw in, like a sheet of paper that is moved, turned and scaled
    Push(float x, float y, float turn = 0.0f, float sx = 1.0f, float sy = 0.0f)
    {
        rlPushMatrix();
        rlTranslatef(x, y, 0);
        if (turn != 0.0f) rlRotatef(turn * 180.0f / kPi, 0, 0, 1);
        rlScalef(sx, sy == 0.0f ? sx : sy, 1);
    }
    ~Push() { rlPopMatrix(); }
};
static void Dot(float x, float y, float r, Color c) { if (r > 0) Poly2(x, y, r, r, 28, 0, c); }
static void Oval(float rx, float ry, Color c) { Poly2(0, 0, rx, ry, 24, 0, c); }
static void Stroke(const std::vector<Vector2>& p, bool closed, float w, Color c)   // a line with round joins and ends; opaque colours only
{
    for (size_t i = 0; i < p.size(); i++) {
        if (i + 1 < p.size() || closed) DrawLineEx(p[i], p[(i + 1) % p.size()], w, c);
        Poly2(p[i].x, p[i].y, w * 0.5f, w * 0.5f, 14, 0, c);
    }
}
static void Curve(std::vector<Vector2>& out, Vector2 a, Vector2 b, Vector2 c, int n)
{
    for (int i = 0; i < n; i++) { const float t = i / (float)n, u = 1 - t; out.push_back({ u * u * a.x + 2 * u * t * b.x + t * t * c.x, u * u * a.y + 2 * u * t * b.y + t * t * c.y }); }
}
static void Ring(float x, float y, float r, float w, Color c) { if (r > 0) DrawRing(Vector2{ x, y }, std::max(0.0f, r - w * 0.5f), r + w * 0.5f, 0, 360, 72, c); }

// ---- the shapes: flat, soft, one colour each ----
static void SoftStar(float r, Color c)   // a plump sparkle with four rounded tips
{
    if (r <= 0) return;
    static std::vector<Vector2> unit;
    if (unit.empty()) for (int i = 0; i < 4; i++) { const float a = i * kPi / 2 - kPi / 2, b = a + kPi / 2, m = a + kPi / 4; Curve(unit, { cosf(a) * 0.87f, sinf(a) * 0.87f }, { cosf(m) * 0.348f, sinf(m) * 0.348f }, { cosf(b) * 0.87f, sinf(b) * 0.87f }, 10); }
    Push here(0, 0, 0, r);
    for (size_t i = 0; i < unit.size(); i++) DrawTriangle(Vector2{ 0, 0 }, unit[(i + 1) % unit.size()], unit[i], c);
    if (c.a > 250) Stroke(unit, true, 0.26f, c); else for (int i = 0; i < 4; i++) Dot(cosf(i * kPi / 2) * 0.87f, sinf(i * kPi / 2) * 0.87f, 0.13f, c);
}
static void Blossom(float d, float pr, float mid, Color c)
{
    for (int i = 0; i < 5; i++) { const float a = -kPi / 2 + i * kTau / 5; Dot(cosf(a) * d, sinf(a) * d, pr, c); }
    Dot(0, 0, mid, c);
}
static void Flower(float r, Color c, float bloom)   // a scalloped outline with a dot
{
    Blossom(r * 0.5f * bloom, r * 0.44f, r * 0.34f, c);
    Blossom(r * 0.5f * bloom, r * 0.31f, r * 0.32f, P.paper);
    Dot(0, 0, r * 0.11f, c);
}
static void Paw(float r, Color c)   // one pad and four toes, toes pointing up
{
    { Push pad(0, r * 0.3f); Oval(r * 0.56f, r * 0.46f, c); }
    static const float kToe[4][2] = { { -0.62f, -0.22f }, { -0.22f, -0.62f }, { 0.22f, -0.62f }, { 0.62f, -0.22f } };
    for (const auto& q : kToe) { Push toe(q[0] * r, q[1] * r, q[0] * 0.5f); Oval(r * 0.2f, r * 0.24f, c); }
}
static void Yarn(float r, Color c, bool tail = true)   // a ball with its thread wound across, cut out in the colour of the paper
{
    if (tail) {   // and a loose end
        std::vector<Vector2> end;
        for (int i = 0; i <= 16; i++) { const float k = i / 16.0f; end.push_back({ r * (0.35f + 1.35f * k), r * (0.9f + 0.2f * sinf(k * 7.5f) * (0.4f + k)) }); }
        Stroke(end, false, std::max(2.4f, r * 0.12f), c);
    }
    Dot(0, 0, r, c);
    const float w = r * 0.115f;
    for (int k = 0; k < 3; k++) {
        std::vector<Vector2> p;
        const float bow = 0.5f * (k - 1) - 0.12f;
        for (int i = 0; i <= 12; i++) { const float a = Mixf(-1.0f, 1.0f, i / 12.0f); p.push_back({ r * (bow + 0.42f * (1 - a * a)), r * 0.72f * a * sqrtf(1 - bow * bow * 0.5f) }); }
        Stroke(p, false, w, P.paper);
    }
    std::vector<Vector2> q;   // and two turns the other way, tucked under the rest
    for (int i = 0; i <= 8; i++) { const float a = Mixf(2.45f, 3.75f, i / 8.0f); q.push_back({ r * (0.12f + 0.98f * cosf(a)), r * (0.52f + 0.5f * sinf(a)) }); }
    Stroke(q, false, w, P.paper);
}

// ---- beat one: three orbits, every shape in its own slot ----
enum Kind { FLOWER, YARN, STAR, DOT, PLUS, PAW };
struct Slot { int kind; float r; int band; float a0, at, ph, tilt; bool big; int ci; };
static const struct { float R, w, v, late; } kBands[3] = { { 106, -0.5f, -2.4f, 0.07f }, { 180, 0.26f, 1.9f, 0.0f }, { 262, 0.38f, 1.5f, 0.12f } };
static std::vector<Slot> gSlots;

static float LapOf(float w) { return w < kLap1 ? Smooth(Prog(w, kLap0, kLap1)) : 1.0f + 0.45f * EOut(Prog(w, kLap1, 1.4f)); }
static Vector2 BallAt(float u)   // once around the middle orbit, then in to the centre
{
    if (u <= 1.0f) { const float a = -kPi / 2 + kTau * u; return { cosf(a) * 180, sinf(a) * 180 }; }
    const float v = std::min(1.0f, (u - 1.0f) / 0.45f), a = -kPi / 2 + 2.8f * v, r = 180 * powf(1.0f - v, 1.4f);
    return { cosf(a) * r, sinf(a) * r };
}
static void Fill()
{
    if (!gSlots.empty()) return;
    auto add = [](int band, float a0, int kind, float r, bool big = false) {
        float best = 0.15f, least = 9.0f;
        for (float w = 0.15f; w <= 0.95f; w += 0.004f) {   // when does the ball pass this slot?
            const float d = std::fabs(fmodf(fmodf(-kPi / 2 + kTau * Smooth(Prog(w, kLap0, kLap1)) - a0 - kBands[band].w * w, kTau) + kTau + kPi, kTau) - kPi);
            if (d < least) { least = d; best = w; }
        }
        const int n = (int)gSlots.size();
        gSlots.push_back(Slot{ kind, r, band, a0, best + kBands[band].late, Hash(n + 3) * kTau, (Hash(n + 71) - 0.5f) * 0.4f, big, n });
    };
    struct Item { int kind; float r; };
    static const Item kAnchors[8] = { { FLOWER, 32 }, { YARN, 27 }, { FLOWER, 29 }, { YARN, 23 }, { FLOWER, 31 }, { YARN, 26 }, { FLOWER, 28 }, { YARN, 24 } };
    static const Item kBetween[8] = { { DOT, 8 }, { PAW, 12 }, { DOT, 7 }, { PLUS, 9 }, { DOT, 9 }, { PAW, 12 }, { DOT, 7 }, { PLUS, 9 } };
    static const Item kInner[10] = { { STAR, 14 }, { DOT, 7 }, { PLUS, 8 }, { STAR, 13 }, { DOT, 6 }, { STAR, 15 }, { DOT, 8 }, { PLUS, 8 }, { STAR, 13 }, { DOT, 6 } };
    static const Item kOuter[14] = { { FLOWER, 20 }, { DOT, 8 }, { PAW, 14 }, { YARN, 13 }, { STAR, 17 }, { DOT, 6 }, { PLUS, 9 }, { FLOWER, 21 }, { DOT, 8 }, { YARN, 12 }, { PAW, 14 }, { STAR, 18 }, { DOT, 7 }, { PLUS, 9 } };
    for (int i = 0; i < 8; i++) add(1, 0.2f + i * kTau / 8, kAnchors[i].kind, kAnchors[i].r, true);
    for (int i = 0; i < 8; i++) add(1, 0.2f + (i + 0.5f) * kTau / 8, kBetween[i].kind, kBetween[i].r);
    for (int i = 0; i < 10; i++) add(0, 0.1f + i * kTau / 10, kInner[i].kind, kInner[i].r);
    for (int i = 0; i < 14; i++) add(2, i * kTau / 14, kOuter[i].kind, kOuter[i].r);
}
static void DrawShape(const Slot& o, Color c, float bloom)
{
    switch (o.kind) {
        case FLOWER: if (c.a > 200) Flower(o.r * 1.06f, c, bloom); else Ring(0, 0, o.r * 0.8f, o.r * 0.26f, c); break;
        case YARN:   if (c.a > 200) Yarn(o.r, c); else Dot(0, 0, o.r, c); break;
        case STAR:   SoftStar(o.r * 1.12f, c); break;
        case PAW:    Paw(o.r, c); break;
        case PLUS:
            DrawRectangleRec(Rectangle{ -o.r, -2, o.r * 2, 4 }, c); DrawRectangleRec(Rectangle{ -2, -o.r, 4, o.r * 2 }, c);
            for (int i = 0; i < 4; i++) Dot(cosf(i * kPi / 2) * o.r, sinf(i * kPi / 2) * o.r, 2, c);
            break;
        default:     Dot(0, 0, o.r, c); break;
    }
}
struct Pose { bool on; float x, y, scale, turn, alpha, p, pull; };
static Pose PoseOf(const Slot& o, float w, float lag)
{
    const auto& b = kBands[o.band];
    const float p = Prog(w, o.at, o.at + 0.34f), wl = w - lag, pull = EIn(Prog(wl, kPull0 + o.band * 0.04f, kPull1));
    if (p <= 0.0f || pull >= 1.0f) return Pose{};
    const float settled = Smooth(Prog(w, o.at + 0.3f, o.at + 0.75f)), ang = o.a0 + b.w * w + b.v * EIn(Prog(wl, kWind - 0.1f, kPull1)) - 0.14f * (1 - EOut(p));
    float rad = Mixf(b.R + (180 - b.R) * 0.45f, b.R, EBack(p, 1.4f));
    rad *= 1 + 0.045f * (1 - EInOut(Prog(w, 1.15f, 1.5f)));                // the ring tightens once it is full
    rad *= 1 + 0.08f * sinf(kPi * Prog(w, kWind, kPull0 + 0.02f));         // breathes out before the collapse
    rad += 3.5f * sinf(3 * ang - w * 5 + o.band * 2) * settled;            // a wave runs through each band
    rad *= 1 - pull;
    const float own = o.kind == PLUS ? 1.4f * (w - o.at) : o.kind == FLOWER ? 0.5f * (w - o.at) : o.kind == YARN ? settled * sinf(w * 2.0f + o.ph) * 0.35f : settled * sinf(w * 2.2f + o.ph) * 0.22f;
    return Pose{ true, kCX + cosf(ang) * rad, kCY + sinf(ang) * rad, EBack(p, 2.6f) * (1 + settled * 0.07f * sinf(w * 5.2f + o.ph)) * (1 - 0.82f * pull),
                 (o.kind == PAW ? ang + kPi : o.tilt) - 1.8f * (1 - EOut(p)) + own + (b.v < 0 ? -2.4f : 2.4f) * pull, Clamp01(p * 4), p, pull };   // paws walk along their orbit
}
static void DrawOrbits(float w)
{
    const Color* cols = P.shapes;
    const float collapse = EIn(Prog(w, kPull0, kPull1));
    // light gathering in the centre
    const float glow = (0.34f * EOut(Prog(w, 1.0f, 1.7f)) + 0.05f * sinf(w * 7) * Prog(w, 1.2f, 1.6f) + 0.4f * collapse) * (1 - Prog(w, kPull1, kPull1 + 0.3f));
    if (glow > 0) DrawCircleGradient(Vector2{ kCX, kCY }, Mixf(78, 140, collapse) + 6 * sinf(w * 7), Fade(P.star, Clamp01(glow)), Fade(P.star, 0));
    if (w >= kPull1) return;

    const float u = LapOf(w), seen = std::min(1.0f, u), guide = 0.24f * (1 - Prog(w, kWind, kPull0 + 0.12f));
    const float swell = (1 + 0.045f * (1 - EInOut(Prog(w, 1.15f, 1.5f)))) * (1 + 0.08f * sinf(kPi * Prog(w, kWind, kPull0 + 0.02f)));
    for (int b = 0; b < 3 && guide > 0; b += 2) {   // dotted orbits, turning with their bands
        const int n = (int)(kTau * kBands[b].R / 10);
        for (int i = 0; i < n; i++) {
            const float a = -kPi / 2 + kTau * i / n;
            if (i / (float)n > seen) break;
            Dot(kCX + cosf(a + kBands[b].w * w * 0.2f) * kBands[b].R * swell, kCY + sinf(a + kBands[b].w * w * 0.2f) * kBands[b].R * swell, 1.0f, Fade(P.ink, guide));
        }
    }
    {   // and on the middle one the thread the ball has laid, a little loose
        std::vector<Vector2> line;
        for (int i = 0, n = 140; i <= n && i / (float)n <= seen + 0.0001f; i++) {
            const float k = i / (float)n, a = -kPi / 2 + kTau * k + 1.9f * EIn(Prog(w, kWind - 0.1f, kPull1)), r = (180 * swell + 3.5f * sinf(k * 38 + w * 2.0f) + 2.0f * sinf(k * 90)) * (1 - collapse);
            line.push_back({ kCX + cosf(a) * r, kCY + sinf(a) * r });
        }
        for (int i = 0; i <= 24 && u > 1.0f; i++) { const Vector2 q = BallAt(1.0f + (std::min(u, 1.45f) - 1.0f) * i / 24.0f); line.push_back({ kCX + q.x * (1 - collapse), kCY + q.y * (1 - collapse) }); }
        if (line.size() > 1) Stroke(line, false, 3.2f, P.star);
    }
    for (int i = 0; i < 48; i++) {   // stardust shed on the way
        const float born = 0.17f + i / 48.0f * 1.2f, life = std::min(0.6f + Hash(i) * 0.6f, 2.2f - born), age = (w - born) / life;
        if (age <= 0 || age >= 1) continue;
        const Vector2 b = BallAt(LapOf(born));
        const float e = EOut(age), r = (1.8f + Hash(i + 200) * 2.8f) * (1 - 0.4f * age);
        Push here(kCX + b.x + (Hash(i + 50) - 0.5f) * 12 + (Hash(i + 90) - 0.5f) * 52 * e, kCY + b.y + (Hash(i + 130) - 0.5f) * 12 + ((Hash(i + 170) - 0.5f) * 52 + 16) * e, w * 3 + i);
        const Color c = Fade(cols[i % 5], Clamp01(sinf(kPi * age) * (0.6f + 0.4f * sinf(w * 18 + i))));
        if (i & 1) SoftStar(r * 1.7f, c); else Dot(0, 0, r, c);
    }
    for (const Slot& o : gSlots) {   // the shapes, with ghosts once they start to fall inward
        const Color c = o.kind == FLOWER || o.kind == YARN ? cols[o.ci % 4] : cols[o.ci % 5];
        const Pose s = PoseOf(o, w, 0);
        if (!s.on) continue;
        if (s.pull > 0.01f) {
            static const float kGhost[3][2] = { { 0.045f, 0.1f }, { 0.03f, 0.18f }, { 0.015f, 0.3f } };
            for (const auto& q : kGhost) { const Pose g = PoseOf(o, w, q[0]); if (g.on) { Push there(g.x, g.y, g.turn, g.scale); DrawShape(o, Fade(c, q[1]), 1); } }
        }
        if (o.big) { const float q = Prog(w, o.at + 0.12f, o.at + 0.55f); if (q > 0 && q < 1) Ring(s.x, s.y, o.r * 1.15f + 6 + 20 * EOut(q), 2, Fade(c, 0.5f * (1 - q))); }   // a soft ring blooms off each anchor as it lands
        Push here(s.x, s.y, s.turn, s.scale);
        DrawShape(o, c, Mixf(0.4f, 1, EOut(s.p)));
    }
    for (int i = 0; i < 16; i++) {   // streaks pulled into the centre
        const float q = Prog(w, kPull0 - 0.1f + (i % 4) * 0.03f, kPull1);
        if (q <= 0 || q >= 1) continue;
        const float a = i * kTau / 16 + 0.2f + 1.2f * EIn(q), r1 = Mixf(330, 24, EIn(q)), r2 = Mixf(330, 24, EIn(Clamp01(q + 0.14f)));
        DrawLineEx(Vector2{ kCX + cosf(a) * r1, kCY + sinf(a) * r1 }, Vector2{ kCX + cosf(a + 0.1f) * r2, kCY + sinf(a + 0.1f) * r2 }, 2.5f, Fade(cols[i % 5], 0.55f * sinf(kPi * q)));
    }
    // the ball: it rolls around, then sits in the middle and winds everything up
    if (w > 0.12f) {
        const Vector2 at = BallAt(std::min(u, 1.45f));
        const float grow = EBack(Prog(w, 0.12f, 0.32f), 2.4f), r = 17 * grow * (1 + 0.1f * sinf(w * 9) * Prog(w, 1.4f, 1.7f)) + 9 * EIn(Prog(w, kPull0, kSeed));
        Push here(kCX + at.x, kCY + at.y, u * 11.0f + 6.0f * EIn(Prog(w, kWind, kSeed)));
        Yarn(r, P.star, false);
    }
}

// ---- beat two: burst and lockup ----
static void DrawBurst(float t)
{
    const float p = Prog(t, kPop, 2.6f), p2 = Prog(t, kPop, 2.75f);
    if (p <= 0 || p >= 1) return;
    Ring(kCX, kCY, Mixf(36, 215, EOut(p)), Mixf(9, 0.5f, p), Fade(P.star, (1 - p) * 0.85f));
    Ring(kCX, kCY, Mixf(20, 150, EOut(Prog(t, 2.14f, 2.6f))), Mixf(5, 0.5f, p), Fade(P.sat, (1 - p) * 0.5f));
    for (int i = 0; i < 12; i++) {
        const float a = i * kTau / 12 + 0.31f + 0.5f * EOut(p2), d = Mixf(48, 170 + (i % 2) * 52.0f, EOut(p2)), r = (9 - (i % 3) * 2) * (1 - EIn(p2));
        Push here(kCX + cosf(a) * d, kCY + sinf(a) * d, a + p2 * 3);
        if (i % 2) SoftStar(r * 1.3f, P.shapes[i % 5]); else Dot(0, 0, r * 0.7f, P.shapes[i % 5]);
    }
}
// The cat's head, one unit to each cheek. `ears`: 0 folded flat, 1 up. `twitch` moves the right one.
static std::vector<Vector2> Head(float twitch, float ears)
{
    auto L = [ears](float a, float b) { return a + (b - a) * ears; };
    const float tx = L(0.7f, 0.86f), ty = L(-0.72f, -1.04f), ox = L(0.97f, 1.03f), oy = L(-0.5f, -0.72f), ix = L(0.5f, 0.58f), iy = L(-0.78f, -0.96f);
    std::vector<Vector2> p;
    Curve(p, { -0.95f, -0.18f }, { -ox, oy }, { -tx, ty }, 12); Curve(p, { -tx, ty }, { -ix, iy }, { -0.34f, -0.74f }, 12); Curve(p, { -0.34f, -0.74f }, { 0, -0.88f }, { 0.34f, -0.74f }, 12);
    Curve(p, { 0.34f, -0.74f }, { ix + twitch * 0.4f, iy - twitch * 0.3f }, { tx + twitch, ty - twitch * 0.4f }, 12); Curve(p, { tx + twitch, ty - twitch * 0.4f }, { ox + twitch * 0.5f, oy }, { 0.95f, -0.18f }, 12);
    auto cube = [&p](Vector2 a, Vector2 b, Vector2 c, Vector2 d) { for (int i = 0; i < 24; i++) { const float t = i / 24.0f, u = 1 - t, e = u * u * u, f = 3 * u * u * t, g = 3 * u * t * t, h = t * t * t; p.push_back({ e * a.x + f * b.x + g * c.x + h * d.x, e * a.y + f * b.y + g * c.y + h * d.y }); } };
    cube({ 0.95f, -0.18f }, { 1.1f, 0.3f }, { 0.78f, 0.8f }, { 0, 0.8f }); cube({ 0, 0.8f }, { -0.78f, 0.8f }, { -1.1f, 0.3f }, { -0.95f, -0.18f });
    return p;
}
static float Glad(float t) { return Smooth(Prog(t, 4.2f, 4.34f)); }   // the pleased squint just before the window
static void DrawCat(float R, float t, float aux, float weight = 0.12f)
{
    const float h = Glad(t), f = 2.2f + (t - 2.8f) * 1.5f, front = Smooth(Clamp01(sinf(f) * 2.2f)) * Smooth(Prog(t, 2.95f, 3.25f)) * (1 - h), gx = 0.045f * cosf(f) * front, gy = 0.022f * front;   // its eyes follow the flower while it passes in front
    const float breathe = 1 + 0.012f * sinf(t * 2.6f) + 0.06f * sinf(kPi * Prog(t, 4.22f, 4.5f)), open = Prog(t, 2.4f, 2.6f) * (1 - 0.92f * Bump(t, 3.3f, 0.13f)) * (1 - h * 2);
    Push size(0, 0, 0, std::max(0.01f, R)), chin(0, 0.8f, gx * 1.5f, 1, breathe), back(0, -0.8f);   // it sways and breathes from the chin
    Stroke(Head(0.09f * Bump(t, 3.82f, 0.13f), Spring(Prog(t, 2.14f, 2.78f))), true, weight, P.star);   // one ear twitches; ears spring up after the head
    if (aux <= 0) return;
    for (int s = -1; s <= 1; s += 2) {
        if (h > 0) { Push blush(s * 0.58f, 0.2f); Oval(0.13f, 0.075f, Fade(P.sat, 0.5f * h * aux)); }   // a blush comes with the squint
        if (h > 0.5f) {   // eyes: two little arches
            std::vector<Vector2> arc;
            for (int i = 0; i <= 12; i++) { const float a = Mixf(kPi * 1.14f, kPi * 1.86f, i / 12.0f); arc.push_back({ s * 0.36f + cosf(a) * 0.1125f, 0.056f + sinf(a) * 0.1125f }); }
            Stroke(arc, false, 0.055f, MixC(P.paper, P.ink, aux));
        } else { Push eye(s * 0.36f + gx, gy); Oval(0.09f, std::max(0.018f, 0.108f * open), Fade(P.ink, aux)); }   // eyes: two dots that blink
    }
    DrawTriangle(Vector2{ -0.068f, 0.25f }, Vector2{ 0, 0.335f }, Vector2{ 0.068f, 0.25f }, Fade(P.sat, aux));   // nose
}
// Fills everything between the head at size r0 and the head at size r1.
static void Between(float x, float y, float turn, float r0, float r1, Color c)
{
    static const std::vector<Vector2> o = Head(0, 1);
    if (r1 <= r0) return;
    Push here(x, y, turn);
    for (size_t i = 0; i < o.size(); i++) {
        const Vector2 a = o[i], b = o[(i + 1) % o.size()], a0 = { a.x * r0, a.y * r0 }, b0 = { b.x * r0, b.y * r0 }, a1 = { a.x * r1, a.y * r1 }, b1 = { b.x * r1, b.y * r1 };
        DrawTriangle(a0, a1, b1, c);
        DrawTriangle(a0, b1, b0, c);
    }
}
// A swirl of petals circles the head: a small flower leads, petals trail behind and thin out. It
// passes behind the head at the back and in front under the chin.
static void Swirl(float t, bool front, float y, float k0)
{
    const float gone = EIn(Prog(t, 4.45f, 4.7f)), k = k0 * (1 - gone);
    if (t < 2.4f || gone >= 1 || k <= 0) return;
    Push at(kCX, y, 0, k), low(0, 14, -0.28f);
    for (int i = 9; i >= 0; i--) {
        const float f = 2.2f + (t - 2.8f) * 1.5f - i * 0.23f, born = EBack(Prog(t, 2.45f + i * 0.05f, 2.78f + i * 0.05f), 2.2f), u = i / 9.0f, depth = 1 + 0.16f * sinf(f);
        if ((sinf(f) > 0) != front || born <= 0) continue;
        Push here(cosf(f) * 112, sinf(f) * 34 + sinf(t * 3 + i * 1.7f) * 2.2f * u, i ? f * 1.5f + i : t * 1.3f, born * depth);
        if (!i) { Flower(13, P.sat, 1); continue; }
        const float r = Mixf(8.5f, 3, u);
        const Color c = Fade(P.shapes[i % 4], Mixf(1, 0.4f, u));
        if (i % 3 == 2) SoftStar(r * 1.2f, c); else Oval(r * 0.58f, r, c);
    }
}
static void Petals(float t)   // a few tumble down behind the lockup
{
    const float gone = 1 - Prog(t, 4.35f, 4.55f);
    for (int i = 0; i < 8 && gone > 0; i++) {
        const float a = t - 2.75f - Hash(i + 300), life = Prog(a, 0, 1.7f), ph = Hash(i + 320) * kTau, r = 6 + Hash(i + 340) * 4.5f;
        if (a <= 0 || life >= 1) continue;
        Push here(kCX - 340 + Hash(i + 360) * 640 + (30 + Hash(i + 380) * 50) * a + sinf(a * 3 + ph) * 16, kCY - 230 + Hash(i + 400) * 130 + 150 * a * (0.6f + 0.35f * a), a * 2.4f + ph, 1, 0.52f + 0.48f * sinf(a * 5 + ph));
        Oval(r * 0.55f, r, Fade(P.shapes[i % 4], powf(sinf(kPi * life), 0.6f) * 0.8f * gone));
    }
}

// ---- lettering: outlines cut into flat slices once, then drawn at any size ----
struct Slice { float x0, x1, y0, x2, x3, y1; };   // left and right at the top, left and right at the bottom
static const IntroLetter* Find(int code) { for (const IntroLetter& l : kIntroLetters) if (l.code == code) return &l; return nullptr; }
struct Glyph { std::vector<Slice> slices; float top = 9; Vector2 dot = {}; float dotR = 0; };   // the dot of an i is left out: something else always takes its place
static const Glyph& GlyphOf(const IntroLetter* l)
{
    static Glyph all[8];
    Glyph& out = all[l - kIntroLetters];
    if (!out.slices.empty()) return out;
    std::vector<std::pair<Vector2, Vector2>> edges;
    std::vector<float> ys;
    size_t first = 0;
    for (int i = 0; i < l->loop; i++) first += kIntroLoops[i];
    for (int k = 0; k < l->loops; k++) {
        const int n = kIntroLoops[l->loop + k];
        const short* p = kIntroPoints + 2 * first;
        first += n;
        float lo = 9, hi = -9, left = 9, right = -9;
        for (int i = 0; i < n; i++) { const float x = p[2 * i] / 1000.0f, y = p[2 * i + 1] / 1000.0f; lo = std::min(lo, y); hi = std::max(hi, y); left = std::min(left, x); right = std::max(right, x); }
        if (l->code == 'i' && hi < 0) { out.dot = { (left + right) / 2, (lo + hi) / 2 }; out.dotR = (right - left) / 2; continue; }
        out.top = std::min(out.top, lo);
        for (int i = 0; i < n; i++) {
            const int m = (i + 1) % n;
            const Vector2 a = { p[2 * i] / 1000.0f, p[2 * i + 1] / 1000.0f }, b = { p[2 * m] / 1000.0f, p[2 * m + 1] / 1000.0f };
            ys.push_back(a.y);
            if (a.y != b.y) edges.push_back(a.y < b.y ? std::make_pair(a, b) : std::make_pair(b, a));
        }
    }
    std::sort(ys.begin(), ys.end());
    ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
    for (size_t i = 0; i + 1 < ys.size(); i++) {
        const float a = ys[i], b = ys[i + 1], m = (a + b) / 2;
        auto at = [](const std::pair<Vector2, Vector2>& e, float y) { return e.first.x + (e.second.x - e.first.x) * (y - e.first.y) / (e.second.y - e.first.y); };
        std::vector<const std::pair<Vector2, Vector2>*> across;
        for (const auto& e : edges) if (e.first.y < m && e.second.y > m) across.push_back(&e);
        std::sort(across.begin(), across.end(), [&](auto* p, auto* q) { return at(*p, m) < at(*q, m); });
        for (size_t k = 0; k + 1 < across.size(); k += 2) out.slices.push_back(Slice{ at(*across[k], a), at(*across[k + 1], a), a, at(*across[k], b), at(*across[k + 1], b), b });
    }
    return out;
}
struct Placed { const IntroLetter* letter; float x; };
static std::vector<Placed> gWord;
static float gLeft = 0, gRight = 0, gWordY = 440;

// `shade` gives the colour at a height and place across the letter, in ems. With `from` < `to` only a slanted band of the letter is drawn.
template <class F> static void DrawLetter(const IntroLetter* l, float size, F shade, float from = 0, float to = 0, float slant = 0)
{
    rlBegin(RL_TRIANGLES);
    auto put = [&](Vector2 p) { const Color c = shade(p.x, p.y); rlColor4ub(c.r, c.g, c.b, c.a); rlVertex2f(p.x * size, p.y * size); };
    for (const Slice& s : GlyphOf(l).slices) {
        Vector2 poly[8] = { { s.x0, s.y0 }, { s.x2, s.y1 }, { s.x3, s.y1 }, { s.x1, s.y0 } }, next[8];
        int n = 4;
        for (int side = 0; side < 2 && to > from; side++) {   // cut to the band
            const float edge = side ? to : from, sign = side ? -1.0f : 1.0f;
            int m = 0;
            for (int i = 0; i < n; i++) {
                const Vector2 a = poly[i], b = poly[(i + 1) % n];
                const float da = sign * (a.x + slant * a.y - edge), db = sign * (b.x + slant * b.y - edge);
                if (da >= 0) next[m++] = a;
                if ((da >= 0) != (db >= 0)) { const float k = da / (da - db); next[m++] = { a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k }; }
            }
            n = m;
            for (int i = 0; i < n; i++) poly[i] = next[i];
        }
        for (int i = 1; i + 1 < n; i++) { put(poly[0]); put(poly[i]); put(poly[i + 1]); }
    }
    rlEnd();
}
static Color InkAt(float x) { return MixC(P.ink, P.ink2, Clamp01((x - gLeft) / std::max(1.0f, gRight - gLeft))); }   // one gradient along the whole word
const float kHop0 = 3.02f, kHop = 0.17f;   // when the ball lands on the first letter, and how long each hop takes

// Something small in place of the dot of an i.
static void DrawDotShape(int which, float r, float grow, float t)
{
    if (grow <= 0) return;
    Push here(0, 0, 0, std::max(0.01f, grow));
    if (which == 0) { Push up(0, -r * 0.1f, 0.12f * sinf(t * 3)); Paw(r * 1.35f, P.sat); }
    else if (which == 1) { Push up(0, 0, 0.5f * t); Flower(r * 1.45f, P.shapes[2], 1); }
    else { Push up(0, 0, 0.2f * sinf(t * 2.4f)); SoftStar(r * 1.6f, P.shapes[3]); }
}
// The name in round letters. A sparkle spins up on each slot, then the letter pops out of it and cools to ink.
static void DrawWord(float t)
{
    const int n = (int)gWord.size();
    const float mid = (n - 1) / 2.0f, base = gWordY + kSize * kBase, towardX = gEnd == SEATED ? gWord[0].x : kCX, towardY = gEnd == SEATED ? gWordY : kCatY + 70;
    for (int i = 0; i < n; i++) {
        if (gEnd == SEATED && i == 0) continue;   // the cat is here
        const float t0 = (gEnd == SEATED ? 2.62f : 2.42f) + i * 0.07f, sp = Prog(t, t0 - 0.2f, t0 + 0.12f), X = gWord[i].x;
        const Color seed = P.shapes[i % 4];
        const Glyph& g = GlyphOf(gWord[i].letter);
        if (sp > 0 && sp < 1) { Push here(X, gWordY + 14, sp * 2.6f, std::max(0.01f, sinf(kPi * sp))); SoftStar(15, seed); }
        const float p = Prog(t, t0, t0 + 0.46f), edge = std::fabs(i - mid) / mid, o0 = 4.4f + (1 - edge) * 0.08f, q = EIn(Prog(t, o0, o0 + 0.18f));   // on the way out the letters shrink toward the cat
        if (p <= 0 || q >= 1) continue;
        const float up = -22 * sinf(kPi * Clamp01(p * 1.3f)) * (1 - p), s = EBack(p, 3) * (1 - q), cool = EOut(Clamp01(p * 1.5f - 0.15f));
        if (s <= 0) continue;
        float squash = 0, lit = 0;
        if (gEnd == HOPS) { const float since = t - kHop0 - i * kHop; if (since > 0 && i <= 4) { squash = expf(-since * 8) * cosf(since * 24); lit = expf(-since * 3.2f); } }   // the ball has just landed on it
        Push here(Mixf(X, towardX, 0.3f * q), Mixf(base, towardY + kSize * kBase, 0.4f * q) + up, (1 - EOut(p)) * (i % 2 ? 0.26f : -0.26f), s * (1 + 0.16f * squash), s * (1 - 0.26f * squash));
        Push middle(0, -kSize * kBase);
        DrawLetter(gWord[i].letter, kSize, [&](float x, float) { return Fade(MixC(MixC(InkAt(X + x * kSize), P.shapes[(i + 1) % 4], lit * 0.85f), seed, 1 - cool), Clamp01(p * 4)); });
        if (g.dotR > 0) {
            Push dot(g.dot.x * kSize, g.dot.y * kSize);
            const float r = g.dotR * kSize;
            if (gEnd == SEATED) { if (i == 2) DrawDotShape(0, r, EBack(Prog(t, 3.2f, 3.5f), 2.6f), t); else { const float b = EBack(Prog(t, 3.32f, 3.62f), 2.6f); if (b > 0) { Push ball(0, 0, 0.25f * sinf(t * 2)); Yarn(r * 1.3f * b, P.star); } } }
            else if (i == 2) DrawDotShape(gLookDot, r, EBack(Prog(t, kHop0 + 2 * kHop + 0.12f, kHop0 + 2 * kHop + 0.42f), 2.6f), t);   // what the ball leaves behind on the first i
        }
    }
    if (gEnd == HOPS && t > kHop0 - 0.3f) {   // from letter to letter, and to stay
        const float u = (t - kHop0) / kHop;
        const int k = std::clamp((int)std::floor(u) + 1, 0, 4);   // the letter it is flying to
        auto seat = [&](int i) { const Glyph& g = GlyphOf(gWord[i].letter); const float r = 22; return g.dotR > 0 && i == 4 ? Vector2{ gWord[i].x + g.dot.x * kSize, gWordY + g.dot.y * kSize } : Vector2{ gWord[i].x, gWordY + g.top * kSize - r }; };
        const Vector2 b = seat(k), a = k ? seat(k - 1) : Vector2{ gWord[0].x - 190, b.y + 130 };
        const float f = k ? Clamp01(u + 1 - k) : Clamp01((t - kHop0 + 0.3f) / 0.3f), high = (k ? 46.0f : 120.0f) * 4 * f * (1 - f), rest = std::max(0.0f, t - kHop0 - 4 * kHop);
        const float gone = EIn(Prog(t, 4.44f, 4.62f)), settle = rest > 0 ? 9 * expf(-rest * 7) * std::fabs(sinf(rest * 15)) : 0;
        Push here(Mixf(Mixf(a.x, b.x, f), kCX, 0.3f * gone), Mixf(Mixf(a.y, b.y, f) - high - settle, kCatY + 70, 0.4f * gone), std::min(u, 4.0f) * 1.7f + 0.2f * sinf(rest * 2.2f) * Clamp01(rest), std::max(0.01f, 1 - gone));
        Yarn(Mixf(20, GlyphOf(gWord[4].letter).dotR * kSize * 1.3f, Clamp01(rest * 5)), P.star, rest > 0.05f);
    }
    const float g = Prog(t, 3.75f, 4.3f);   // a slanted highlight that only shows on the letters
    if (g > 0 && g < 1) {
        const float x = Mixf(gLeft - 110, gRight + 40, EInOut(g)), gh = kSize * 0.6f, slant = 34 / (2 * gh);
        const Color c = Fade(MixC(P.star, WHITE, 0.45f), 0.55f + 0.45f * sinf(kPi * g));
        for (int i = gEnd == SEATED; i < n; i++) { Push here(gWord[i].x, gWordY); for (int k = 0; k < 2; k++) { const float a = (x + (k ? 42 : 0) + 17 - gWord[i].x) / kSize; DrawLetter(gWord[i].letter, kSize, [&](float, float) { return c; }, a, a + (k ? 8 : 28) / kSize, slant); } }
    }
}

// The name written with one thread, from the first letter to a tail that ends in the ball.
struct Script { std::vector<Vector2> p; std::vector<float> at; float dots[2] = {}, length = 0; };
static const Script& Hand()
{
    static Script s;
    if (!s.p.empty()) return s;
    static const float k[][6] = {   // cubic curves, each from where the last one ended; one unit is the height of an o
        { 0.42f, -1.12f, 0.04f, -0.92f, 0.04f, -0.46f }, { 0.04f, -0.08f, 0.26f, 0.03f, 0.46f, 0.03f }, { 0.82f, 0.03f, 0.95f, -0.28f, 0.93f, -0.52f }, { 0.91f, -0.84f, 0.70f, -1.02f, 0.56f, -0.90f }, { 0.44f, -0.78f, 0.74f, -0.60f, 1.02f, -0.68f }, { 1.20f, -0.73f, 1.30f, -0.94f, 1.42f, -0.94f },
        { 1.54f, -0.94f, 1.46f, -0.40f, 1.42f, 0.00f }, { 1.46f, -0.48f, 1.62f, -0.97f, 1.90f, -0.96f }, { 2.20f, -0.95f, 2.13f, -0.55f, 2.11f, -0.28f }, { 2.09f, -0.02f, 2.24f, 0.05f, 2.38f, -0.05f }, { 2.58f, -0.20f, 2.68f, -0.60f, 2.74f, -0.93f },
        { 2.72f, -0.60f, 2.67f, -0.32f, 2.69f, -0.16f }, { 2.72f, 0.05f, 2.90f, 0.04f, 3.02f, -0.08f }, { 3.20f, -0.28f, 3.28f, -0.62f, 3.34f, -0.98f },
        { 3.36f, -0.84f, 3.44f, -0.80f, 3.56f, -0.82f }, { 3.72f, -0.85f, 3.80f, -0.84f, 3.77f, -0.66f }, { 3.74f, -0.46f, 3.69f, -0.30f, 3.71f, -0.15f }, { 3.74f, 0.05f, 3.92f, 0.04f, 4.04f, -0.08f }, { 4.22f, -0.28f, 4.30f, -0.60f, 4.36f, -0.93f },
        { 4.34f, -0.60f, 4.29f, -0.32f, 4.31f, -0.16f }, { 4.34f, 0.05f, 4.50f, 0.05f, 4.62f, -0.06f }, { 4.74f, -0.18f, 4.78f, -0.34f, 4.86f, -0.52f },
        { 5.00f, -0.86f, 5.34f, -1.08f, 5.58f, -0.82f }, { 5.32f, -1.10f, 4.88f, -0.90f, 4.86f, -0.42f }, { 4.85f, 0.06f, 5.24f, 0.14f, 5.44f, -0.24f }, { 5.54f, -0.44f, 5.60f, -0.68f, 5.63f, -0.93f }, { 5.60f, -0.60f, 5.55f, -0.32f, 5.58f, -0.15f }, { 5.62f, 0.06f, 5.82f, 0.06f, 5.98f, -0.06f },
        { 6.24f, -0.26f, 6.34f, -0.62f, 6.62f, -0.60f }, { 6.88f, -0.58f, 6.86f, -0.24f, 6.66f, -0.26f }, { 6.52f, -0.28f, 6.56f, -0.46f, 6.68f, -0.44f } };
    Vector2 from = { 0.80f, -0.80f };
    for (const auto& c : k) {
        for (int i = 0; i < 18; i++) { const float t = i / 18.0f, u = 1 - t, a = u * u * u, b = 3 * u * u * t, d = 3 * u * t * t, e = t * t * t; s.p.push_back({ a * from.x + b * c[0] + d * c[2] + e * c[4], a * from.y + b * c[1] + d * c[3] + e * c[5] }); }
        from = { c[4], c[5] };
    }
    s.p.push_back(from);
    for (size_t i = 0; i < s.p.size(); i++) { if (i) s.length += hypotf(s.p[i].x - s.p[i - 1].x, s.p[i].y - s.p[i - 1].y); s.at.push_back(s.length); }
    return s;
}
static void DrawThread(float t)
{
    const Script& s = Hand();
    const float unit = 92, x0 = kCX - 3.36f * unit, y0 = gWordY + 52, w = 13;
    const float pen = s.length * EInOut(Prog(t, 2.42f, 3.62f)) , gone = s.length * EIn(Prog(t, 4.3f, 4.62f));   // written from the left, and reeled in from the left
    std::vector<Vector2> line;
    std::vector<float> run;
    for (size_t i = 0; i < s.p.size() && s.at[i] <= pen; i++) if (s.at[i] >= gone) { line.push_back({ x0 + s.p[i].x * unit, y0 + s.p[i].y * unit }); run.push_back(s.at[i]); }
    auto colour = [](float x) { return MixC(P.star, P.ink2, 0.75f * Clamp01((x - (kCX - 300)) / 600)); };
    auto piece = [&](size_t i) {   // a bit of thread, with its twist: short slanted strokes all along
        const Color c = colour(line[i].x);
        if (i) DrawLineEx(line[i - 1], line[i], w, c);
        Poly2(line[i].x, line[i].y, w * 0.5f, w * 0.5f, 16, 0, c);
    };
    auto twist = [&](size_t i) {
        if (!i || std::floor(run[i] * 6) == std::floor(run[i - 1] * 6)) return;
        const Vector2 d = { line[i].x - line[i - 1].x, line[i].y - line[i - 1].y };
        const float len = std::max(0.001f, hypotf(d.x, d.y)), ux = d.x / len, uy = d.y / len;
        DrawLineEx(Vector2{ line[i].x - ux * 3.2f - uy * 4.4f, line[i].y - uy * 3.2f + ux * 4.4f }, Vector2{ line[i].x + ux * 3.2f + uy * 4.4f, line[i].y + uy * 3.2f - ux * 4.4f }, 2.0f, MixC(colour(line[i].x), P.paper, 0.3f));
    };
    const size_t back = 10;   // far enough behind the pen not to be touched by the gap around it
    for (size_t i = 0; i < line.size(); i++) {
        if (i % 2 == 0 && i > back) {   // where it crosses itself a thin gap shows which part lies on top
            Poly2(line[i].x, line[i].y, w * 0.5f + 3.2f, w * 0.5f + 3.2f, 16, 0, P.paper);
            for (size_t j = i - back; j < i; j++) piece(j);
        }
        piece(i);
        if (i >= back + 4) twist(i - back - 4);   // once nothing more is laid over it
    }
    for (size_t j = line.size() > back + 4 ? line.size() - back - 4 : 0; j < line.size(); j++) twist(j);
    for (int i = 0; i < 2; i++) {   // the dots of the two i's are left by paws, once the ball has gone by
        const float p = Prog(t, 3.56f + i * 0.13f, 3.86f + i * 0.13f), q = EIn(Prog(t, 4.4f, 4.56f));
        if (p > 0 && q < 1) { Push here(x0 + (i ? 4.40f : 2.78f) * unit, y0 - 1.36f * unit - 26 * (1 - EOut(p)), (i ? 0.2f : -0.16f), std::max(0.01f, EBack(p, 2.6f) * (1 - q))); Paw(16, i ? P.shapes[2] : P.sat); }
    }
    // the ball: out of the burst to the left, along the line as a pen, and to rest inside the tail
    Vector2 at = { x0 + s.p[0].x * unit, y0 + s.p[0].y * unit };
    for (size_t i = 0; i < s.p.size() && s.at[i] <= pen; i++) at = { x0 + s.p[i].x * unit, y0 + s.p[i].y * unit };
    const float come = EInOut(Prog(t, 2.12f, 2.44f)), done = Prog(t, 3.6f, 3.85f), leave = EIn(Prog(t, 4.5f, 4.66f));
    at = { Mixf(kCX, at.x, come), Mixf(kCY, at.y, come) - 60 * sinf(kPi * come) * (come < 1) };
    if (t > 2.12f && leave < 1) { Push here(at.x + 4 * done, at.y - 1 * done, pen * 2.1f + 6 * come + gone * 1.2f); Yarn(Mixf(19, 25, EBack(done, 2.2f)) * (1 - leave) * Mixf(0.4f, 1, come), P.star, false); }
}
static void Twinkles(float t)
{
    static const float k[2][4] = { { -170, -120, 3.0f, 12 }, { 186, -50, 3.5f, 10 } };
    for (int i = 0; i < 2; i++) { const float p = Prog(t, k[i][2], k[i][2] + 0.6f); if (p > 0 && p < 1) { Push here(kCX + k[i][0], kCY + k[i][1], p * 1.2f, std::max(0.01f, sinf(kPi * p))); SoftStar(k[i][3], P.shapes[(i + 1) % 5]); } }
}

// ---- the film ----
static float T() { return gTime - kShift; }
static bool  Opening() { return T() >= kHole; }       // the menu shows through, so it has to be drawn first
static bool  Done() { return T() >= kEnd; }
static void  Skip() { if (T() < kLeave) gTime = gHeard = kLeave + kShift; }
static struct { float x, y, r; } gSeat = { kCX, kCatY, kCatR };   // where the cat sits once it is out
static void  Start(float at = 0.0f, int look = -1, int end = -1)
{
    std::random_device dice;
    P = kLooks[look >= 0 ? look % kLookCount : (int)(dice() % kLookCount)];
    gEnd = end >= 0 ? end % END_COUNT : (int)(dice() % END_COUNT);
    gLookDot = look >= 0 ? look % 3 : (int)(dice() % 3);
    gTime = gHeard = at;
    Fill();
    gWord.clear();
    float em = 0;
    for (const char c : { 'o', 'n', 'i', 'r', 'i', 'a' }) em += Find(c)->advance / 1000.0f;
    gLeft = kCX - em * kSize / 2; gRight = gLeft + em * kSize;
    float x = gLeft;
    for (const char c : { 'o', 'n', 'i', 'r', 'i', 'a' }) { const IntroLetter* l = Find(c); const float w = l->advance / 1000.0f * kSize; gWord.push_back({ l, x + w / 2 }); x += w; }
    gWordY = gEnd == SEATED ? 352.0f : 440.0f;
    gSeat = { kCX, kCatY, kCatR };
    if (gEnd == SEATED) gSeat = { gWord[0].x - 20, gWordY + (GlyphOf(gWord[0].letter).top + kBase) * 0.5f * kSize + 4, 52 };
}

static RenderTexture2D gSheet = {};
static void Free() { if (gSheet.id) UnloadRenderTexture(gSheet); gSheet = {}; }
static void Paint(float halfW, float halfH)
{
    const float t = T(), w = gTime * kFast, wide = (hypotf(halfW, halfH) + 90) / 0.70f;   // the head is narrowest at about 0.7
    const float go = EInOut(Prog(t, 4.6f, 5.2f)), x = Mixf(gSeat.x, kCX, go), y = Mixf(gSeat.y, kCY, go), turn = 0.16f * EInOut(Prog(t, 4.72f, 5.6f)), hole = wide * EIn(Prog(t, kHole, 5.6f)), sat = wide * EIn(Prog(t, 4.82f, 5.48f));
    if (Opening()) {   // a second colour follows the cat, then a cat-shaped hole opens onto the menu
        const float big = Mixf(gSeat.r * 0.8f, wide, EIn(Prog(t, 4.72f, 5.38f)));
        Between(x, y, turn, std::max(hole, big), wide * 3, P.paper);
        Between(x, y, turn, std::max(hole, sat), big, P.star);
        Between(x, y, turn, hole, sat, P.sat);
        return;
    }
    DrawRectangleRec(Rectangle{ kCX - halfW - 2, kCY - halfH - 2, 2 * halfW + 4, 2 * halfH + 4 }, P.paper);
    if (w < kPull1 + 0.3f) DrawOrbits(w);
    if (t < kPop) return;
    Petals(t); Twinkles(t); DrawBurst(t);
    if (gEnd == THREAD) DrawThread(t); else DrawWord(t);
    const float weight = gEnd == SEATED ? Mixf(0.12f, 0.27f, EInOut(Prog(t, 2.32f, 2.82f))) : 0.12f;   // as a letter it is drawn as heavy as one
    const float aux = EOut(Prog(t, 2.1f, 2.25f)) * (1 - Prog(t, 4.55f, 4.8f));
    if (t < kLeave) {
        const float k = Spring(Prog(t, kPop, 2.85f)), m = EInOut(Prog(t, 2.32f, 2.82f)), cx = Mixf(kCX, gSeat.x, m), cy = Mixf(kCY, gSeat.y, m) - (gEnd == SEATED ? 70 * sinf(kPi * m) : 0), land = gEnd == SEATED ? expf(-std::max(0.0f, t - 2.8f) * 8) * sinf(std::max(0.0f, t - 2.8f) * 26) : 0;
        if (gEnd != SEATED) Swirl(t, false, cy, k);
        { Push here(cx, cy + 8 * land, -0.234f * (1 - EOut(Prog(t, kPop, 2.6f)))); DrawCat(Mixf(kSeedR, Mixf(kCatR, gSeat.r, m), k), t, aux, weight); }
        if (gEnd != SEATED) Swirl(t, true, cy, k);
        return;
    }
    const float dip = EOut(Prog(t, kLeave, 4.72f)), r = Mixf(gSeat.r * (1 - 0.2f * dip), wide, EIn(Prog(t, 4.72f, 5.38f))), solid = Prog(t, kLeave, 4.75f), lean = turn - 0.045f * dip * (1 - Prog(t, 4.72f, 4.9f));
    if (gEnd != SEATED) Swirl(t, false, y, 1);
    if (solid < 1) { Push here(x, y, lean); DrawCat(r, t, aux, weight); }
    Between(x, y, lean, 0, r, Fade(P.star, solid));
    if (gEnd != SEATED) Swirl(t, true, y, 1);
    Between(x, y, turn, 0, sat, P.sat);
}
// Draws this moment on the film's own sheet; w and h are the window's.
static void Render(int w, int h)
{
    const int k = w > 2600 ? 1 : 2;
    if (gSheet.texture.width != w * k || gSheet.texture.height != h * k) { Free(); gSheet = LoadRenderTexture(w * k, h * k); SetTextureFilter(gSheet.texture, TEXTURE_FILTER_BILINEAR); }
    const float fit = std::min(w / 760.0f, h / 620.0f) * k;
    BeginTextureMode(gSheet);
    ClearBackground(BLANK);
    rlSetBlendFactorsSeparate(RL_SRC_ALPHA, RL_ONE_MINUS_SRC_ALPHA, RL_ONE, RL_ONE_MINUS_SRC_ALPHA, RL_FUNC_ADD, RL_FUNC_ADD);   // what is painted stays solid, whatever is laid over it
    BeginBlendMode(BLEND_CUSTOM_SEPARATE);
    rlPushMatrix();
    rlTranslatef(w * k * 0.5f - kCX * fit, h * k * 0.5f - kCY * fit, 0);
    rlScalef(fit, fit, 1);
    Paint(w * k * 0.5f / fit, h * k * 0.5f / fit);
    rlPopMatrix();
    EndBlendMode();
    EndTextureMode();
}
static void Present(int w, int h)   // over the finished frame
{
    BeginBlendMode(BLEND_ALPHA_PREMULTIPLY);
    DrawTexturePro(gSheet.texture, Rectangle{ 0, 0, (float)gSheet.texture.width, -(float)gSheet.texture.height }, Rectangle{ 0, 0, (float)w, (float)h }, Vector2{ 0, 0 }, 0.0f, WHITE);
    EndBlendMode();
}

// Moves on, and plays what is heard on the way: a note as each big shape lands, a flourish for the cat, a pluck for every letter.
static void Update(float dt)
{
    static const float kScale[8] = { -5, -3, 0, 2, 4, 7, 9, 12 };
    gTime += dt;
    auto passed = [](float at) { return at > gHeard && at <= gTime; };
    int n = 0;
    for (const Slot& o : gSlots) if (o.big) { if (passed((o.at + 0.1f) / kFast)) PlaySfx(o.kind == YARN ? SFX_BAT : SFX_SWAT, kScale[n % 8], 0.6f); n++; }
    if (passed(kPop + kShift)) { PlaySfx(SFX_MILESTONE, 0, 0.9f); PlaySfx(SFX_SNAP, 0, 0.8f); }
    if (gEnd == THREAD) { for (int i = 0; i < 7; i++) if (passed(2.5f + i * 0.17f + kShift)) PlaySfx(SFX_SWAT, kScale[i], 0.4f); for (int i = 0; i < 2; i++) if (passed(3.62f + i * 0.13f + kShift)) PlaySfx(SFX_HOP, kScale[4 + i], 0.5f); }
    else for (int i = 0; i < 6; i++) if (passed((gEnd == SEATED ? 2.67f : 2.47f) + i * 0.07f + kShift)) PlaySfx(SFX_SWAT, kScale[i + 1], 0.4f);
    if (gEnd == SEATED && passed(2.8f + kShift)) PlaySfx(SFX_HOP, 0, 0.7f);
    if (gEnd == HOPS) for (int i = 0; i < 5; i++) if (passed(kHop0 + i * kHop + kShift)) PlaySfx(SFX_BAT, kScale[i + 2], 0.6f);
    if (passed(4.24f + kShift)) PlaySfx(SFX_TWINKLE, 0, 1.0f);
    if (passed(kHole + kShift)) PlaySfx(SFX_RING, 7, 0.6f);
    gHeard = gTime;
}

}   // namespace intro
