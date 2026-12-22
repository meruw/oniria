# How it works

How ONIRIA turns a song into a walk, and how it keeps everything in time, as the code does it today.

## From a file to a level

Everything in `src/analysis.cpp` runs once per song, on a worker thread, and does not depend on raylib.

### 1. Preparing the signal

The decoded audio (16-bit stereo) is mixed to mono and decimated by an integer factor to roughly 22 kHz. Rhythm lives well below 10 kHz, so nothing useful is lost and the rest of the analysis does half the work.

### 2. Spectral flux

The signal is cut into 1024-sample windows, one every 8 ms, and each goes through an FFT. For every frequency bin we take the log of the magnitude and compare it with the previous frame; the sum of all the *increases* is the spectral flux. A peak in the flux means energy just appeared, which is what the start of a drum hit or a note looks like.

Flux is computed separately for three bands:

| Band | Range | Typically |
| --- | --- | --- |
| Low | up to 180 Hz | kick drum, bass |
| Mid | 180 Hz to 2.5 kHz | snare, vocals, melody |
| High | 2.5 to 10 kHz | hi-hats, cymbals |

Alongside it we keep the spectral centroid of the energy that appeared (a rough "how high-pitched was this sound") and each band's loudness.

### 3. Picking onsets

A frame is an onset candidate when it is a local maximum of a band's flux and stands out from the average of the surrounding second. Its strength is how much it stands out. Candidates that several bands report within 45 ms are merged into one.

The log compression makes peaks appear slightly before the centre of the analysis window reaches the attack. That bias was measured against the demo track, where the true note times are known, and is corrected by a constant (`kOnsetBias`, 8 ms). After the correction detected onsets sit 3 ms from the grid on average.

### 4. Building the charts

Charts are built on the beat grid (section 4c) whenever the song has one.

**Placing notes.** Every onset is snapped to the nearest sixteenth of its beat, or to an eighth-note triplet when that is closer (swing), if it is within 9% of a beat (40 ms at most); onsets between grid lines are not part of the rhythm and are left out. The strongest onset wins each grid position. Cozy only uses beats (and off-beat eighths in slow songs), Playful eighths (and triplets, and sixteenths in slow songs), Zoomies everything.

Each bar then gets a number of notes: 0.62, 1.05 or 1.75 per beat by difficulty, times 0.55 to 1.45 for how intense the bar is (its loudness ranked among the song's bars), never more than 1.6, 2.9 or 4.6 a second. The bar's grid positions are taken best first, scoring `strength^0.7` times a weight for where they sit (the downbeat 1.0, the other beats 0.84 to 0.88, off-beat eighths 0.62, triplets 0.55, sixteenths 0.42), keeping 0.3, 0.165 or 0.1 s between notes. Each kind of sound (below) already taken in the bar makes the next one of that kind count 0.62 times as much, which is what turns a bar of loud kicks and slightly quieter snares into kick, snare, kick, snare.

**Which action.** At each note the three bands' rise is compared with what is typical for an onset in this song (the median over all onsets):

- a **thump** has strong lows, well above its mids (kick drum, deep bass): a log to **hop**;
- a **crack** has strong mids, at least 60% of its lows (snare, clap, a struck chord; a snare on top of a kick counts as a crack): yarn to **bat**;
- anything else is **light** (hi-hats, soft notes): a butterfly to **swat** on Playful and Zoomies, and on Cozy whichever of the two it is nearer.

So the same sound of the drums always asks for the same action (the melody goes by its pitch instead, see 4a), and a song's patterns become patterns on the keys. On Zoomies the first beat of each four-bar phrase gets a **bell**: alongside the hop when it is a thump, instead of the note otherwise. The same key twice faster than 0.42, 0.21 or 0.135 s moves the second note to the sound's next-best action. A few strong beats where a thump and something light land together (up to 4% of the notes on Playful and 10% on Zoomies) become two at once, a log and a butterfly, always something on the ground with something in the air.

Lanes in the chart are the actions themselves; `kLaneAction` in `main.cpp` maps them through unchanged for the actions each difficulty uses. Songs with no steady beat fall back to the old way of picking notes (strongest onsets first, with a minimum gap and a density per second), but their actions are given the same way.

### 4a. The melody

Drums rise all at once and are easy to find. A voice swells, wavers, slides between notes and sings several syllables on one pitch, so `src/melody.cpp` follows it first and cuts it into notes afterwards:

1. The song is thinned out to 11 kHz and seen through a 93 ms window every 10 ms. What the two channels do not share is taken away, since voices and leads are mixed to the middle and pads and echoes to the sides.
2. Each spectral peak votes for the pitches it could be a harmonic of (the first ten, each counting 0.84 times the one before), over three octaves in quarters of a semitone.
3. Dynamic programming finds the best path through those votes. Gliding is cheap and leaping is not. This is the idea of Salamon and Gomez's Melodia, much simplified.
4. Where the path stands out it is being sung. It is cut where the pitch moves by about a semitone, where the sound swells again after a consonant, and where the vowel changes.
5. The long window blurs when notes begin, so each start is found again through a 24 ms window that listens only to the harmonics of the note that is now known, less what sounds between them.

If the whole line sits off the sixteenths by the same amount, as a soft lead that swells into its notes does, that is taken off.

On eleven songs made for the purpose, with a synthesized voice over a full mix, it finds 85 to 97% of the syllables, 96 to 100% of those at the right pitch (leaving octaves aside), with starts spread over about 20 ms. On six real songs 88 to 100% of the line lies in the song's key, where chance would be 58%.

**Who leads.** Phrases of four bars in which someone sings, or a lead plays, belong to the melody: about 70% of their notes are its (90% in calm parts), over what is left of the drums, which keep the first beat. Where it never stops in a loud part, every fourth phrase goes back to the drums. The number of notes stays about the same.

**Which key.** Notes of the melody go low on the left and high on the right, across all the keys of the difficulty, so there a log is no longer always a kick. The key moves right when the tune goes up and left when it goes down, and a repeated note keeps its key. Since a tune has more notes than there are keys, `FollowTune` weighs the whole line at once and takes the cheapest way through. Held notes are the first choice for long notes, and last as long as they are held. In Two Paws the paws follow the tune in the same way.

`--analyze` prints how much of the line is in key and on the beat, `--dump` marks the notes that belong to it, and `--selftest` sings a line of its own and checks that it is found.

### 4b. Long notes and breathers

A second pass shapes each chart once the loudness envelopes exist.

About once every seven to nine seconds (depending on the difficulty) it looks for the note with the most *sustained* sound after it: the summed band envelopes must stay above 55% of their level just after the onset for the whole length of the long note (1.0 to 1.4 s). The best candidate in each window becomes a long note, and the notes it would overlap are dropped. Music with no sustained sounds simply gets none.

Then it looks for stretches of 45 seconds without a two-second gap, and opens one: the notes in the quietest 2.6 seconds of the stretch are dropped.

In the game every long note is yarn, whatever lane it came from, so there is only ever one at a time and it is always the same key. Holding pays a few points every 150 ms and a bonus at the end; releasing early just stops the points. There is deliberately no way to fail one.

### 4c. The beat grid

Before the charts are built the analysis looks for the pulse. The three bands' flux, each divided by its own average, is summed into one onset envelope, its slow trend removed and its spread normalised.

- **Tempo.** The envelope's autocorrelation is computed for every lag between 55 and 200 beats a minute, with half of the value at twice the lag added (a real beat repeats), under a broad preference for tempos near 120. The best lag is refined between frames with a parabola.
- **Beats.** Dynamic programming after Ellis (2007): every frame gets the best score of a sequence of beats ending there, where each beat adds the onset strength at it and pays for straying from the tempo (`100 x log(gap / period)^2`). Following the best sequence back from the end gives the beats. Beats in quiet lead-ins and tails are dropped.
- **Confidence.** The onset strength at the beats against the song as a whole, and how many gaps stay within 10% of the period. Music without a steady pulse falls below the threshold and simply gets no grid; the charts then work from onsets alone, as before.
- **Bars.** A coarse twelve-band spectrum is kept for every frame. The first beat of a bar is the one of four phases where the harmony changes most from the beat before, plus a little for the bass.
- **Sections and repeats.** Each bar gets its loudness, ranked against the other bars, and a fingerprint: how much each band rose at each of its sixteen sixteenths. A bar whose fingerprint is within 0.92 (cosine) of one of the sixteen before it, at a similar loudness, repeats it.

The charts are built on this grid (section 4). Note times are the grid positions. The tempo found is shown on the song screen, the cat's steps follow it (one step a beat, two in slow songs), the beat pulse that makes the scenery bounce gets a nudge on every beat, and faint lines across the path cross the spot of light on each beat, brighter at bar lines. Octave mistakes are possible: a very fast song can come out at half its tempo. Bar repeats are still found and reported; with actions following the kind of sound, a repeated bar comes out the same on its own.

### 4d. The key

While the spectrum is being computed, every spectral peak between 400 Hz and 4 kHz (where the analysis's bins are narrow enough to tell semitones apart) adds its magnitude to one of twelve pitch classes. The resulting profile is compared, by correlation, with Krumhansl and Kessler's profiles for all 24 major and minor keys, and the best one wins. A minor key and its relative major share their notes and are sometimes confused; for what the key is used for that does not matter. On the demo track and eight synthesized songs in known keys, all nine came out with the right scale (three as the relative major or minor). The key is shown on the song screen, and the hit sounds, which are written in C, are moved into it (by up to six semitones either way) when the correlation is at least 0.5.

### 5. The landscape

The path height is the song's loudness averaged over four-second windows, so quiet passages are valleys and loud ones are hilltops. The band loudness and the bass flux are also kept as envelopes, sampled every 8 ms, which the scene reads while playing: trees bop on the kick, stars and fireflies react to the highs.

## Keeping time

A rhythm game is only as good as its clock, so there are three pieces:

- **Audio.** The whole song is in memory and is fed to the device from raylib's audio thread callback. Each callback records the playback position together with a timestamp. Between callbacks the position is extrapolated from that pair.
- **Game clock.** The game runs its own smooth clock and nudges it 2% of the way towards the audio position every frame (or snaps if it is more than 50 ms off). That removes the stair-stepping of the audio buffer without letting the two drift.
- **Input.** On Windows a small thread owns a message-only window registered for Raw Input, so every key change gets a timestamp the moment the OS delivers it. A hit is judged at the song time of that timestamp, not at the time of the frame that noticed it. If raw input never delivers anything, the game falls back to polling once per frame.

Output latency cannot be measured reliably, so the game assumes 30 ms and exposes an offset setting.

Hit windows are 45 ms (purrfect), 90 ms (nice) and 140 ms (ok) either side of the note.

## Drawing

The renderer is deliberately small.

- A **shape** is a list of triangles with one colour each. Shapes are built in code from boxes, cones, cylinders and stretched icosahedra; there are no model or texture files.
- Each frame, every visible triangle is transformed on the CPU, lit with one directional light plus a sky-tinted ambient term, fogged by distance, and sent to raylib's batch with the final colour baked in. That is a few thousand triangles, which costs next to nothing and needs no custom shader.
- The frame is drawn into a canvas about 360 pixels tall (never narrower than 480) and scaled up by a whole number of pixels, which gives the chunky look and keeps the fill cost tiny on any GPU.
- The camera adapts to the window shape: in narrow windows it pulls back so the same stretch of path stays visible ahead of the cat.
- Sky, sun, moon, stars, clouds and far hills are flat 2D shapes behind the 3D scene. Lamps, lit windows and fireflies are translucent discs blended on top.
- The time of day is a palette interpolated between four keys (afternoon, sunset, dusk, night) by the song's progress.
- Scenery is placed by hashing the position along the path, so the same song always produces the same walk.

## Places

A place (biome) is a small set of choices: ground and path colour, a sky tint, which props grow in each of four depth bands (beside the path, middle distance, far away, in front), and a flat 2D weather layer (snow, petals, leaves, seagulls).

`BiomeAt(x)` answers "where are we at world position x" as a blend between two places. During a song the path is divided into equal stretches, one per roughly thirty seconds of music up to five; the first place comes from a hash of the song's name and each next one is two steps further round the list, which visits all five and never puts similar places side by side. The last nine units of a stretch blend into the next: ground colours interpolate, props switch at the midpoint. In the menus the same function runs on the idle walk, so the background strolls through every place.

Every place has three variations. A stop on the journey is a place plus a variation; the variation simply counts up from a seed taken from the song's name, so returning to a place shows a different one, and a song fixed to one place cycles through all three. A variation changes the prop mix of each depth band and brings its own landmarks: a windmill whose blades turn, fences that follow the slope, a string of paper lanterns that sags from pole to pole, a pier, a lighthouse whose lamp turns after dark.

Three variations (riverside, stream, frozen river) add a river: the terrain is pressed flat between two rows behind the path, those cells are drawn as water or ice, and the middle band of props moves up onto the near bank. Things on the water (ducks, lilies, koi, bridges) are placed at the river's level instead of on the ground.

Each place also has a flat backdrop drawn behind the hills: balloons, a mountain, a flight of birds, a range of peaks with an aurora at night, islands.

The time of day is applied on top as a shading factor, so every place goes from afternoon to night without needing its own palette keys. Only part of the palette's colour cast is used for that factor, otherwise pale ground such as snow turns violet at night.

The seaside is the one place that changes the terrain: behind the path the ground runs down to a fixed sea level, and the rows beyond the shoreline are drawn as water with bands of lighter colour drifting across.

## Camera

The camera rests a quarter of the view ahead of the cat. Four spring-damped values sit on top of that rest pose: sideways, vertical, roll and zoom. A hit adds velocity to them depending on the action (up for a hop, forward and in for a bat, up and tilted for a swat, a roll for a bell), scaled by how accurate the hit was, and the springs bring them back in about a quarter of a second. They are integrated in four sub-steps per frame so a slow frame cannot make them unstable. A milestone adds a larger zoom kick, a miss a small wobble. The camera also zooms a fraction of a degree on each kick drum and drifts slowly once the streak is high.

Screen-space effects are drawn after the 3D pass: streaks radiating from the projected hit position, and four gradients along the edges of the canvas in the action's colour.

## Song library

`oniria.songs`, next to the executable, holds one tab-separated line per song: path, name, length, and best accuracy and score for each difficulty, first for walks and then for Two Paws. A song moves to the top when a walk on it starts. Results are only recorded when a person played (not in watch mode). The built-in track has an entry too, under a placeholder key. Up to 400 songs are kept.

**Music in the menus.** The menus play one of your songs, chosen at random when the game starts and then whichever is selected in the song list. It is loaded and analysed in the background through the same job as a walk, without leaving the screen, and starts from the beginning of the four bars around its most intense bar, fading in and looping. The scenery follows it exactly as it follows a walk (the envelopes and the beat grid), so the menus bounce to the music. Once a song is loaded this way, picking it starts the walk at once; a song picked while the menu music is still loading waits for that load to finish.

**Folders.** The chosen folder's path is kept in `oniria.folder`. At start and when a folder is chosen, it and the folders inside it (two levels, hidden ones skipped) are listed with wide-character file calls, so names in any language work, and songs not on the shelf yet are added at the end with no length; the length is filled in the first time a song is played.

**Long walks.** Each queued song is decoded, brought to the first one's sample rate, and analysed on its own, since each has its own tempo. The audio is laid end to end in one buffer with 1.5 seconds of silence between songs, and the analyses are joined with their times shifted: the charts, the envelopes (padded to line up), the beats and bars, and the bar repeats (which only ever point inside their own song). To the rest of the game that is simply one long song. A walk stops at ten minutes, which keeps the decoded audio around 100 MB.

**In the browser.** A web page cannot open files by path, so the page (`site/play.js`) reads the ones the player chooses or drops and writes them to `/songs` in Emscripten's in-memory file system. From there they are ordinary paths: `WebAddSongs` puts them on the shelf and everything after that is the same code. The page has no threads to spare, so it stands still for a moment while a song is decoded and analysed. Forgetting a song deletes its copy, and closing the page drops them all.

**FLAC.** The prebuilt raylib leaves FLAC out, so `src/flac.cpp` decodes it with dr_flac, the same single-file decoder raylib uses when it is built with FLAC. Everything else goes through raylib.

## The cat

**Answering things.** Each action has its own short animation (0.3 to 0.42 s) built from a few numbers: lift, pitch, a lunge forward, squash and stretch, which paw swipes, how far the legs reach, where the head looks, a flick of the tail. They all reach their pose within 12 to 15% of their length, so the strike happens a few hundredths of a second after the key, at the moment the thing is judged; the pose is held briefly and released with a small dip past rest. A hop springs off with the hind legs, stays up while the log passes underneath and lands with a squash; batting lunges low with one paw, the paws taking turns; a swat is a little leap with a paw thrown up at the butterfly; ringing stands up with both paws reaching. When a hop and another action come together, the cat does the other one in the air. The swiping paw's path, from where it was to where it is, is drawn as a fading white arc.

All seven cats are the same skeleton built by `BuildCat` from a small description: a coat pattern (solid, tabby, tuxedo, calico, point), six colours and three proportions. The shapes are rebuilt when the player picks another cat; nothing is stored per cat.

Body, head, legs and tail are lofts: a row of elliptical rings skinned into a closed surface. A colour callback decides each quad from its position along the loft and how high on the ring it sits, which is enough to express every coat: tabby stripes are alternate spans on the upper faces, a tuxedo is the underside and the front of the chest, calico patches come from a hash of the quad, and siamese points are the last spans of the head plus the legs and tail.

The parts are modelled around their own joints so they can be posed: the head around the neck, each leg as a thigh and a shin with a paw, the tail as five tapering segments. Walking moves diagonal pairs of legs together and lifts each paw as its leg swings forward; a wave runs down the tail from base to tip. The cat is drawn with its shading pulled partly towards its true colours, and the scene's light comes from ahead of it, so its face is never in shadow.

## Fish, levels and unlocks

When a walk ends (never in watch mode) it pays fish and experience. Both are computed from the same three things: the length of the song in minutes, the accuracy, and a small factor for the difficulty (1.0, 1.15, 1.3).

- Experience is `10 + minutes x 100 x accuracy x difficulty`.
- Fish is `5 + minutes x 30 x accuracy^2 x difficulty`, plus 20, 12, 6 or 3 for an S, A, B or C, plus 15 for a walk with no misses and 5 for a new best on that song.

Paying by time rather than by notes hit means a long relaxed walk on Cozy earns about as much as a short busy one on Zoomies, so nobody is pushed towards a difficulty they do not enjoy. Accuracy is squared for fish so that playing well matters more than leaving the game running.

The level is not stored; it is derived from the experience. Going from level `n` to the next takes `150 + 75 x (n - 1)`, and arriving at level `n` pays `20 + 5 x n` fish.

Every item in the table in the code is one of three kinds: owned from the start, bought for a price, or the reward for a level. `oniria.save` holds the fish, the experience, one bit per item bought, one bit per item already seen in the wardrobe, and a handful of lifetime numbers shown on the Progress tab. Whether a level reward is unlocked is computed from the experience each time it is asked, so changing a level requirement can never corrupt a save.

In the wardrobe, the model normally wears what is equipped. Selecting something that is not owned rebuilds the model wearing it, without touching the settings, which is all "trying it on" is.

What the cat wears is three more shapes built by `BuildCat`: one in head space (so hats follow the head as it turns and nods), and two in body space. Wings and the balloon are posed separately so they can flutter and sway.

The head is close to an ellipsoid, so hats are lofts of ellipses that follow it: a brim is a ring at the height where the head is that wide, a beanie's cuff hugs it just above the eyes. The head is also so large that a level collar would be hidden inside it, so everything worn round the neck lies in a plane that leans forward, high behind the head and low under the chin, where it shows as a curve across the chest. Things on the back sit behind the point where the head stops covering it.

## Audio calibration

The offset between when sound leaves the program and when it reaches the ears cannot be measured from inside, so the player measures it. The audio thread runs a metronome itself: it starts a tick every 0.6 s at an exact sample and records the time that sample went out. The player taps along with the game keys, which come through the same timestamped input path as in play. Each tap is compared with the nearest tick (plus the same base latency the game assumes while playing), and the median of sixteen taps is the offset. The median, not the mean, so one stray tap does not matter; the median distance from the median is shown as a hint when the taps were uneven. Nothing visual moves with the tick on purpose, since the screen has its own, different delay.

## The guided walk

*How to play* is not a separate mode. It loads the built-in track through the normal path, replaces the analysed charts with a hand-written one (six parts of sixteen beats, the first four beats of each left empty for reading), and starts the game with a flag set. The flag makes the chart's lanes mean actions directly, shows the line of advice, and adds one rule: when a part ends with fewer than half its things answered, those notes are reset and playback seeks back to the start of the part, twice at most.

## Today's goals

The three goals are a function of the date: the day number seeds a small generator that picks three different kinds out of seven and a smaller or larger version of each. Progress towards them is a handful of numbers for the current day in `oniria.save`; when the date changes they are cleared. No clock is trusted beyond the local date, and nothing is fetched.

## The cat's room

A fixed diorama: floorboards, three walls, a window whose glass is drawn in the colour of the sky outside, and one object for each of seven spots, all built from the same boxes, blobs, cones and beams as the rest of the world into a single shape that is rebuilt only when a choice changes. What is owned is one bit per choice, and what is placed is two bits per spot.

The cat in the room is drawn by the same function as outdoors, which now takes a pose: where on the floor, which way it faces, and how much it is sitting (hips down, chest up, hind legs folded under), lying down (everything lowered and tucked, eyes shut, tail curled round), looking up or eating. Its head turns towards the camera unless it is busy looking at something.

What it does is a small state machine. Each activity has a spot and a facing that depend on what is placed (the nap height depends on the bed, playing needs a toy, sniffing needs a plant, sitting under the lamp needs the floor lamp). When one ends, the next is picked at random, weighted, from those the room allows, a little more often playing when the cat is happy. It walks there at a steady pace, turning as it goes, and goes round the bed, the toys and the plant through a point in the middle of the room when the straight line would pass through them. Petting and treats interrupt whatever it was doing. Its mood rises with play, treats and petting and drifts down slowly, and it drives the same happiness as on the path (tail, bounce, blush). The purr is synthesized like every other sound: low noise pulsing 26 times a second, breathing in and out.

## Practice and the timing page

Every hit keeps its timing error. The timing page plots them against the song and takes the median of the hits as the typical lateness; if it is more than 8 ms either way the page offers to shift the audio offset by that much (the median, so a few wild presses do not move it).

The song is split into parts of eight bars, or about twenty seconds without a beat grid, and parts with few notes are joined to their neighbours. Practising a part plays the song from a little before it, with only that part's notes on the path; when it ends, its notes are reset and playback seeks back, as the guided walk does. The walk's own results are kept aside and put back afterwards.

Slower practice changes the playback rate in the audio callback, which reads between samples (linear interpolation), so the music plays lower, like a slowed tape. The game clock knows the rate: song time is `(now - latency - base) x rate`, so presses, the drift correction and the judgement all stay in song time, and the judgement windows are effectively wider in real time.

## Postcards

The fifteen places are fifteen bits, and each has three stamps, so the album is 45 bits in `oniria.save`. While a walk is played the game adds up how long the cat spends in each place, and how long while it is night (the song's last stretch). At the end of a counted walk a place seen for four seconds gets its postcard, four seconds at night its night stamp, and a walk with no misses its no-miss stamp.

The pictures are not drawn by hand. When the album opens, the world renderer is pointed at each place in turn (the menu's slow walk visits them in a fixed order, so there is a spot for every place), by day and by night, into thirty small render textures. That takes a fraction of a second once, and the cards are always pictures of the places as they really look.

## Languages

Every piece of text on screen goes through `L()`, which looks the English wording up in a table and returns the translation, or the English when there is none. `Text()` and `Button()` call it themselves, so plain strings need nothing; patterns for `TextFormat` are passed through `L()` first, with the same `%` placeholders in the same order. The Spanish table is `src/strings_es.h`; a build without that file is simply English only and does not offer the choice. raylib's built-in font covers Latin-1, so accents and the Spanish punctuation marks need no extra font.

## Keys and accessibility

The raw input thread recognises keys by scan code, the position of the key rather than the letter printed on it, and the four lane scan codes can now be changed; the game keeps a table of the keys an action may take with the scan code of each, named as on a US keyboard, which is how raylib names them too. P, Esc and Enter are left out so they always pause and work menus, and the arrow keys always play as well.

With chords turned off, the game plays a copy of the chart without the second note of each pair. High contrast changes the lighting only for the ground and scenery (very low saturation, darker, a grey fog), puts a grey veil over the sky, lights the things on the path and the cat a little more strongly than usual, and draws a badge with the action's shape in dark ink above each thing still to be answered.

## Gamepad

raylib reports the first connected pad in a standard layout. While playing, its d-pad and face buttons are the four actions and are read once a frame, so unlike the keyboard they are stamped with the frame's time (at 120 frames a second that is at most 8 ms late). In menus they stand in for the arrow keys, Enter and Esc.

## Staying light

- **Frame pacing.** The game sleeps on a high-resolution waitable timer (one per thread) until the next frame is due: 120 frames a second while playing, 60 in menus, 30 in the background, and no drawing at all while minimized. V-sync is still requested, but it is not relied on: a driver can switch it off, and the first measurement of the menu showed the loop spinning more than a whole core for exactly that reason. raylib's own limiter was avoided because it busy-waits part of every frame.
- **Memory.** A song is decoded once into 16-bit stereo and that buffer is used directly for playback; it is never copied. The analysis reads it in place through a sliding window instead of first building a mono copy of the whole track.
- **Startup.** Sound effects are synthesized with phasor recurrences rather than calling `sin` and `exp` per sample.
- **Drawing.** A few thousand flat triangles lit on the CPU, into a 640x360 canvas, in a handful of batches. No textures, no model files, no custom shaders.

## Sound effects

`src/sfx.cpp` builds every sound at startup; there are no audio files. Hits come in two sets, chosen under Sound in the settings.

The **drums** are the default: a deep drum for hops (a sine that falls from 280 to 128 Hz as it starts, with the skin's overtones and the knock of a stick), a clap over a snare for bats, the rim of a drum for swats and a thin cymbal with a small bell in it for bells. They have no echo and reach their peak within a millisecond, and a little saturation gives the deep ones overtones that small speakers can play. A key pressed with nothing in reach plays the same drum, softer.

The **soft** set is the older one: a marimba bar, a pitch-sliding "bloop", a kalimba tine and a small bell, moved into the song's key, low-passed around 5.5 kHz with a quiet two-tap echo, over a crisp snap.

How loud a hit is follows the song: its own level (that of its fuller moments) and the music's volume each count part of the way, so hits hold their own in a dense drop without drowning a quiet song. The song also steps back by up to 3 dB for a few hundredths of a second under each drum. Measured over seven songs at full volume, A-weighted, over the 60 ms after each hit, hits used to sit 11 to 19 dB below the music; they are now between level with it and 7 dB above, the most in the quietest song.

They are mixed inside the same audio callback that plays the song, so they have the same latency as the music. The game thread only pushes small commands (sound, pitch, gain) onto a lock-free queue; up to sixteen voices are resampled and summed on the audio thread.

A loud song with a few effects on top can pass full scale. The last step of the callback leaves everything below 0.8 untouched and eases anything above it towards 1.0 with a `tanh` curve, so peaks are rounded off instead of clipped flat.

A hit sounds the same however long the streak is. The tune belongs to the song; only the mouse in Two Paws climbs, in fifths and octaves, as it goes back and forth.

## Staying in time

- **Approach rings.** For each of the next two things to answer (within one beat, kept between 0.4 and 0.75 s), a flat ring in the action's colour lies on the path around the spot of light and shrinks onto it, arriving exactly at the note's time.
- **Early or late.** Every hit records its timing error. Under a nice or an ok, a small word says which way it was off, and the meter above the keys shows the last sixteen hits as ticks on a bar coloured by the judgement windows, fading over three seconds.
- **On the beat.** The score and the hearts nod on every beat of the grid, which also gives the scenery's bounce a nudge (a stronger one on the first beat of a bar).

## Catnip time

Hits fill a gauge (a purrfect a thirty-second of it, a nice half that, a miss takes a tenth away). When it is full, it empties and the next eight bars (or sixteen seconds without a beat grid) score double; joy is held at its top, the cat trails sparkles and the edges of the screen glow pink on every beat. The guided walk has none.

## Two Paws

The second mode plays the same songs with two buttons. `gCfg.paws` is the mode chosen on the song screen and `gPaws` whether the song being played uses it; the lesson never does. The left paw is stored as the bat action and the right one as the swat, so keys, colours, judging, practice and the timing page work as they are, and both lanes of a hand mean the same paw.

**The chart.** `BuildPawsChart` turns a difficulty's chart into toys with a side. Thumps come from the left and cracks from the right. Light sounds take the side the last toy did not, except that on Playful and Zoomies some places in the bar stay on the same side for eight bars at a time. When more than three quarters of the drums in eight bars are of one kind, the beat decides instead: one and three left, two and four right. The same paw is not asked twice within 0.4, 0.2 or 0.17 s, nor more than four times running; gaps are rounded to a twelfth of a beat first, so a few milliseconds of jitter never decide a side.

**The mouse.** Every bar offers two places for a rally, its first and its third beat, scored by how much louder the bar is than the two before it, how much the next one changes, whether it ends a four-bar phrase and how many of the hits fall on a real sound. A long note is a candidate too, as one slow lob that lasts as long as the note. The best candidate in each six seconds wins, with a rest of 6, 5 or 4.5 seconds after the last visit. A rally has two to five hits, one beat apart (two in fast songs), more of them in louder bars. On Zoomies one toy per flight may stay, for the paw that is free, and the last flight can take half a beat.

**Missing it.** A missed mouse bumps the cushion and hops over by itself, so the rest of the rally can still be played; only when there is less than a quarter of a second left does it get away. A rally pays its bonus if every hit landed and no key was pressed for nothing in between.

**The scene.** The world drifts by at 1.1 units a second instead of 5 and the path is level, so toys take the same time to arrive from both sides. The flight goes from where the mouse really was hit to where it is due, so an early or late hit makes it slower or faster and it still lands on the beat. `--selftest` and `--analyze` check these rules on every chart, and `--verbose` prints it bar by bar.

## Happiness

Every hit adds to a streak value (a perfect counts 1, a nice 0.6, an ok 0.3) and a miss empties it. A single number, `gJoy = 1 - exp(-streak / 18)`, eased over time, drives everything festive:

- the cat: bounce in its step, a hop on each beat, tail up and wagging faster, blush, smiling eyes, hearts, a trail of stars;
- the ground: flowers spawned ahead of the cat with a probability that follows the number, in a ring buffer so they stay where they bloomed;
- the scenery: how far trees squash and sway on the beat, lamps lit even by day, small pastel butterflies;
- the sky: sun or moon rays, drifting lights, petals, and a rainbow above 0.65;
- colour: a saturation and ambient boost applied in the per-triangle lighting.

A perfect hit additionally sets a short pulse that stretches the cat, nudges the camera in by under a degree and lays a faint warm glow over the frame.
