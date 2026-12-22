// How the menu arrives, once per launch. Included by main.cpp, once, just before the title.
//
// A ball of yarn comes bouncing in and plays the title like a row of keys: each letter springs
// up where it lands, with a note. It drops down to the cat, the cat bats it across the screen,
// and where it hits, the Play button pops up. Under two seconds.
//
// Nothing is covered and nothing waits for it. The menu listens from the first frame, and a key,
// a click or a button puts everything in its place at once and does what it always does.
#pragma once

namespace opening {

const float kFirst = 0.36f, kStep = 0.135f, kBat = kFirst + 5 * kStep + 0.36f, kPlay = kBat + 0.24f, kOver = kPlay + 1.1f;

// A different little tune each time, in semitones; all of them end where the Play button can answer.
static const float kTunes[4][6] = { { 0, 4, 7, 9, 7, 12 }, { 0, 2, 4, 7, 9, 12 }, { 7, 4, 0, 4, 7, 12 }, { 0, 7, 4, 9, 7, 12 } };

static float   gAt = -1.0f;        // seconds since the menu was first seen, or below zero when there is nothing to do
static int     gTune = 0, gYarn = ACT_BAT;
static Vector2 gSpots[6], gButton; // where each letter stands, and the triangle on the Play button
static float   gTall = 50.0f;      // the height of a letter

static bool  Playing() { return gAt >= 0.0f; }
static void  Stop() { gAt = -1.0f; }
static void  Start(bool dice)
{
    gAt = 0.0f;
    if (!dice) return;
    std::random_device roll;
    gTune = (int)(roll() % 4);
    gYarn = (int)(roll() % ACT_COUNT);
}

static float Since(float at) { return Playing() ? gAt - at : 9.0f; }
static float LetterAt(int i) { return kFirst + i * kStep; }

// How tall something is, `age` seconds after it sprang up: nothing at first, then a little too much, then right.
static float Pop(float age, float calm = 8.5f) { return age <= 0.0f ? 0.0f : age > 1.0f ? 1.0f : 1.0f - expf(-calm * age) * cosf(19.0f * age); }

// 1 while something is still away, 0 once it is in its place; it goes a touch too far and comes back.
static float Away(float at)
{
    const float u = std::clamp(Since(at) / 0.36f, 0.0f, 1.0f) - 1.0f;
    return -(2.4f * u * u * u + 1.4f * u * u);
}
static float Shown(float at) { return std::clamp(Since(at) / 0.25f, 0.0f, 1.0f); }

// From here on everything is drawn around (x, y), scaled. End with rlPopMatrix.
static void Around(float x, float y, float sx, float sy)
{
    rlPushMatrix();
    rlTranslatef(x, y, 0);
    rlScalef(std::max(sx, 0.001f), std::max(sy, 0.001f), 1);
    rlTranslatef(-x, -y, 0);
}

// Where the cat's paw reaches, in the world.
static Vector3 Paw() { const float x = gScene.worldX + 0.75f; return Vector3{ x, PathHeight(x) + 0.45f, 0.1f }; }

// Where the ball is: one long path, bounce by bounce.
static Vector2 BallAt(float t)
{
    if (t < kFirst) {   // in from the top left
        const float u = std::max(0.0f, t) / kFirst;
        return Vector2{ gSpots[0].x - (1 - u) * 90, gSpots[0].y * u * u - 14 * (1 - u) };
    }
    if (t < LetterAt(5)) {   // from letter to letter
        const float k = (t - kFirst) / kStep;
        const int i = std::min(4, (int)k);
        const float u = k - i;
        return Vector2{ Lerp(gSpots[i].x, gSpots[i + 1].x, u), gSpots[i].y - gTall * 1.45f * 4 * u * (1 - u) };
    }
    const Vector2 paw = GetWorldToScreenEx(Paw(), gCamera, gVW, gVH);
    if (t < kBat) {   // off the last letter and down to the cat
        const float u = (t - LetterAt(5)) / (kBat - LetterAt(5));
        return Vector2{ Lerp(gSpots[5].x, paw.x, u), Lerp(gSpots[5].y, paw.y, u) - gTall * 2.1f * 4 * u * (1 - u) };
    }
    const float u = std::min(1.0f, (t - kBat) / (kPlay - kBat));
    return Vector2{ Lerp(paw.x, gButton.x, u), Lerp(paw.y, gButton.y, u) - 26 * 4 * u * (1 - u) };
}

static Color YarnColour(float light) { return ToColor(Mix(kActionColor[gYarn], Vector3{ 1, 1, 1 }, light)); }

static void DrawBall()
{
    if (!Playing() || gAt > kPlay + 0.3f) return;
    // The thread it leaves behind, thinner and fainter towards the end.
    const float now = std::min(gAt, kPlay), left = 1.0f - std::clamp((gAt - kPlay) / 0.3f, 0.0f, 1.0f);
    Vector2 from = BallAt(now);
    for (int k = 1; k <= 26; k++) {
        const float t = now - k * 0.012f;
        if (t < 0.0f) break;
        const Vector2 to = BallAt(t);
        DrawLineEx(from, to, k < 9 ? 2.0f : 1.0f, Fade(YarnColour(0.35f), left * (1.0f - k / 27.0f)));
        from = to;
    }
    if (gAt >= kPlay) return;
    const Vector2 p = BallAt(gAt);
    const float r = gTall * 0.17f, turn = gAt * 13.0f;
    Poly2(p.x, p.y, r + 1.6f, r + 1.6f, 14, 0, kCocoa);
    Poly2(p.x, p.y, r, r, 14, 0, YarnColour(0.0f));
    for (int k = -1; k <= 1; k++) {   // its strands
        const float off = k * r * 0.5f, half = sqrtf(std::max(0.0f, r * r * 0.8f - off * off)), c = cosf(turn), s = sinf(turn);
        DrawLineEx(Vector2{ p.x + c * -half - s * off, p.y + s * -half + c * off }, Vector2{ p.x + c * half - s * off, p.y + s * half + c * off }, 1.0f, YarnColour(0.6f));
    }
    DrawRectangle((int)(p.x - r * 0.45f), (int)(p.y - r * 0.6f), 2, 2, kCream);
}

// A few specks thrown up where something was hit.
static void Specks(Vector2 at, float age, int count, float reach, Color colour)
{
    if (age < 0.0f || age > 0.42f) return;
    const float u = age / 0.42f, out = 1.0f - (1.0f - u) * (1.0f - u);
    for (int i = 0; i < count; i++) {
        const float a = kPi * (i + 0.5f) / count + 0.35f * sinf(i * 5.1f), far = reach * (0.75f + 0.25f * sinf(i * 2.7f)) * out, size = 3.6f * (1.0f - u);
        const Vector2 p = { at.x + cosf(a) * far * 1.1f, at.y - sinf(a) * far + 26 * u * u };
        if (i % 2) Poly2(p.x, p.y, size, size, 4, 0, colour); else DrawRectangle((int)p.x, (int)p.y, 2, 2, kCream);
    }
}
static Color LetterColour(int i)   // it lights up in the colour of one of the four actions
{
    const float k = std::clamp(Since(LetterAt(i)) / 0.5f, 0.0f, 1.0f);
    return ColorLerp(ToColor(Mix(kActionColor[i % ACT_COUNT], Vector3{ 1, 1, 1 }, 0.15f)), kInk, k * k);
}
static void DrawSpecks()
{
    if (!Playing()) return;
    for (int i = 0; i < 6; i++) Specks(Vector2{ gSpots[i].x, gSpots[i].y - gTall * 0.6f }, Since(LetterAt(i)), 5, gTall * 0.75f, ToColor(kActionColor[i % ACT_COUNT]));
    Specks(gButton, Since(kPlay), 11, 74, YarnColour(0.25f));
}

// One step. Slow first frames do not skip any of it.
static void Update(float dt)
{
    if (!Playing()) return;
    const float was = gAt;
    gAt += std::min(dt, 1.0f / 30.0f);
    auto passed = [was](float at) { return at > was && at <= gAt; };
    for (int i = 0; i < 6; i++) if (passed(LetterAt(i))) { PlaySfx(SFX_SWAT, kTunes[gTune][i] - 5, 0.8f); PlaySfx(SFX_BAT, kTunes[gTune][i] - 5, 0.35f); }
    if (passed(kBat)) {   // the same swipe as on a walk
        CatDo(ACT_BAT);
        PlaySfx(SFX_BAT, 7, 0.9f);
        PlaySfx(SFX_SNAP);
        Burst(Paw(), kActionColor[gYarn], 7);
        gImpacts[gNextImpact++ % kImpactCount] = Impact{ Paw(), 0.0f, gYarn, J_GREAT };
        KickCamera(1.6f, 0.0f, 0.0f, 8.0f);
    }
    if (passed(kPlay)) { PlaySfx(SFX_MILESTONE, 0, 0.9f); PlaySfx(SFX_RING, 7, 0.5f); KickCamera(0.0f, 1.2f, 0.0f, 0.0f); }
    if (gAt > kOver) Stop();
}

}   // namespace opening

