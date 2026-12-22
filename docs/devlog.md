# Devlog

Newest entries first.

## 2026-12-22: levels that sing along

The levels followed the drums and lost the tune. When I measured it on songs whose melody I knew note by note, the game heard most of it, but on Playful only about a third made it into the level, and the keys went up when the tune went up about as often as a coin toss.

So now there's something that listens for the line you'd sing along to. A voice is much harder to find than a drum: it doesn't start with a bang, it swells, wavers and slides. The game follows it first, like a finger along a line, and then cuts it into syllables. The first try heard the right notes but a little early or late, so it goes back over each one with a sharper ear to find where it really starts.

When someone sings, or a lead takes over, that part of the level belongs to the melody. The keys go right when it goes up and left when it goes down, and long notes last as long as the voice holds them. The drums keep the first beat of the bar and get their own parts back when the singing stops. There are about as many notes as before, they're just better ones: roughly 60% of the tune is there on Playful and over 80% on Zoomies. Two Paws follows it too.

The levels have changed, so your old records were set on different ones.

## 2026-12-22: drums you can feel

You could hardly feel the hits. It turned out they really were buried: with the music all the way up they sat 11 to 19 decibels below it, and they were soft little notes to begin with.

Hits are drums now: a deep one for logs, a clap for yarn, the rim of a drum for butterflies and a small cymbal for bells. They're about as loud as the music, they follow how loud each song is, and the song steps aside for a blink when one lands. Pressing a key with nothing there plays the drum as well, only softer.

If you liked the old ones, they're still there. Pick Soft in the sound settings.

## 2026-12-21: your own songs in the browser
<!-- picture: song-list.png -->

The browser version only had the demo song, which rather missed the point of a game about your music. Now you can open your own songs there too: use the button under the game, drop files on it, or press `O` in the song list. MP3, OGG, WAV and FLAC work, a few at a time if you like, and so do long walks.

Nothing gets uploaded. The page reads the file on your computer and hands it to the game, and it's gone when you close the page. The game stands still for a couple of seconds while it listens to a new song, because a web page has no second thread to do that on.

The website caught up with the game as well: Two Paws has its own section, and there are new pictures of the song list.

## 2026-12-21: two paws
<!-- picture: two-paws.png -->

There's a second way to play, with only two buttons. The cat sits on a flying cushion looking at you, and balls of yarn roll in from both sides, one paw for each. Kicks come from the left and snares from the right. Press `M` in the song list and any song can be played like this, with its own records.

Two buttons get old quickly, so there's a toy mouse. Hit it and it leaps over the cat, and the other paw has to catch it on the next beat, back and forth, up to five times. It turns up where the music gives it a reason, like when a song gets louder or a phrase ends, and a long note sends it up high for as long as the note lasts.

The first version worked but had plenty wrong with it:

- On Playful the kick and the snare often landed on the same paw, because the beat is found to within a few milliseconds and those few decided the side. Gaps are rounded to the beat now.
- The mouse came every four bars, like clockwork.
- If you missed the mouse, there was nothing to do until the next toy. Now it hops over by itself and you can carry on.
- You could do well without looking, just by tapping left, right, left, right. Sometimes the same side comes twice now.
- From the front, the fluff on the cat's cheeks looked like two raised fists, and its happy squint looked cross. It smiles properly now, and its tail curls out to the side where you can see it.

One fix for the normal walks too: every song used to open with a second of catnip nobody had earned.

## 2026-12-05: levels with a shape

The levels follow the songs now, but long stretches could still feel flat, so this round gave them a shape.

A groove no longer repeats the same pattern for a whole minute. At the end of each phrase there's a little fill, and when the music has only one main sound the level trades between two keys instead of hammering one.

Builds and drops finally read like builds and drops. As the music rises the notes come faster and faster, the last beat before the drop is left empty so you can hold your breath, and the drop itself lands with a bigger move. Every new part of a song, and every eight bars inside it, is marked with a bell.

The level also listens for the melody: a clear piano or synth line gets notes of its own, and when the tune goes up or down, the keys move with it. And the keys fit the sounds better: the low thump of a kick is a hop, the snap of a snare is a swat, and the lighter sounds in between go to the other keys.

The hit sounds are calmer again. They always play on the same note of the song's key instead of climbing with your combo, they're shorter and softer, and a perfect hit no longer adds its own sparkle on top: you see it instead of hearing it.

## 2026-12-05: levels you can learn, and quieter sounds

The levels still felt random and had little to do with the songs, so they got rebuilt. The biggest problem was that the same music got a different pattern every time: a song repeats a groove for eight or sixteen bars, and the level never settled into it. Now bars that sound alike share one pattern, and the same place in a groove always asks for the same key, so you can feel the song and learn it.

How busy a level is now follows how loud the music really is: quiet intros and breakdowns get a few notes on what you can actually hear (a piano line, a pluck), while drops and choruses are full. The moment a drop hits always gets a note, often a bigger one, with a short breath just before it. Long notes no longer swallow those moments.

The game's own sounds are much quieter too. Your song is the star; the hits are a soft touch underneath it.

## 2026-12-05: a clearer song list, and a few comforts

The song list was hard to read: the cards were tilted, and the game's pixel letters don't survive being turned. The cards stand straight now and fan out on a diagonal instead, so every word is crisp, and the stack moved over so it no longer covers the menu. Every shortcut is shown next to its menu entry.

A few things you asked for:

- **Watch it play** (`A`): the cat walks the song by itself while you watch. It earns nothing, and the next time you press Play you're playing again.
- **Rename** (`R`): fix a song's name right on its card. The new name stays, even after you play it.
- **Volume on the mouse wheel**, with a little meter at the top of the screen. Over the song cards the wheel still scrolls the list.
- **Now playing**: when a song starts in the menus, a card slides in at the top right with its name and a few bars that jump to the music. News, like a song being added, shows up there too.

## 2026-12-05: levels that follow real music

The levels were tuned on simple test songs, and with real electronic music they didn't follow the drums well. I tried three NoCopyrightSounds tracks (DEAF KEV's Invincible, Different Heaven & EH!DE's My Heart and Disfigure's Blank) and drew what the game hears next to the notes it places, which showed two problems.

In a dense modern mix every drum hit rises in the lows, the mids and the highs at once, so the game hardly ever recognised a kick drum: My Heart got 18 logs on Playful and nearly everything else became yarn. Now a kick is simply a hit with more low end than that song's typical hit, so the kicks are logs again (around a hundred or more per song on Playful) while the old test songs play exactly as before.

Invincible also swings: half of its off-beat kicks land a little late, where the game had no place for a note, so they were thrown away. Songs that swing now get those places on the beat grid, and songs that don't can no longer have a stray sound pulled onto a triplet.

Three more tracks (Rameses B's Story, Rival x Cadmium's Seasons and Lost Sky's Dreams) turned up one more thing: Story is drum and bass at 174, and the game thought it was 116. That kind of beat also repeats every one and a half beats, and the game's soft preference for tempos near 120 tipped it the wrong way, so every note sat off the drums. Now, when the music clearly repeats better at a tempo a half or a third away, that one wins, and Story's snares land right on its grid.

## 2026-12-05: hits you can feel

Pressing a key felt soft, so this round was all about making it land. Every hit now has a crisp little wooden snap under its instrument, tuned differently for each action, and the instruments themselves strike sharper. Pressing a key when there's nothing to hit gives a soft tap instead of silence, so the keyboard always answers. The sound also reaches you sooner: the game now hands sound to your speakers in much smaller pieces.

You can see it too. Whatever you hit flashes with light, the camera kicks a bit harder (still following the motion setting), the keys at the bottom of the screen sink and light up in their colour when you press them, and PURRFECT bounces when it pops up.

Two fixes on the way: the purr at home had been playing at zero volume all along, and tree tops no longer float off their trunks when they dance to the music.

## 2026-12-05: music in the menus, and straight into the walk
<!-- picture: menu.png -->

The menus aren't quiet any more. When the game starts it picks one of your songs at random and plays it in the background, from its best part, and the whole meadow bounces along to the beat: trees, flowers, the cat's steps, even the Play button nods with it. When you open your songs, the list is already on that song, and as you move through the list the music follows you.

The screen that used to come between choosing a song and playing it is gone. Everything it showed now lives on the song's card: its tempo and key, how many things there are on the path, and the difficulties, which you pick right there. Scenery and watch mode moved into the menu on the left. Press Enter and you're walking, usually without even a loading screen, since the song is already playing.

The main menu itself is simpler too: one big Play button.

## 2026-12-05: a proper song screen
<!-- picture: songs.png -->

Picking a song used to happen in a little list on the side of the main menu. Now it has a screen of its own. Press Enter and a dark panel slides in with a big title made of paper cut-outs, your songs fan out as a stack of tilted cards with big numbers on them, and the cat sits down beside them to wait for you.

The song you pick slides out of the stack as a big coral card with its length, your best score and your rank on each difficulty, and the rank stamp jumps a little every time you move. The list slides along with a bit of bounce. Adding songs, putting a long walk together and forgetting a song are all big words on the left.

## 2026-12-05: the devlog gets a home

This devlog has its own page on the website now. The entries hang off a little path with paw prints, each with a date stamp and, when there's a good one, a screenshot from that day. It's built from these same notes, so nothing has to be written twice.

## 2026-12-05: a prettier website

The site moved to [oniria.meruw.dev](https://oniria.meruw.dev/) and got a lot cuter. Low-poly hills from the meadow level run along the bottom of the first screen, with the cat sitting on the path, and the game sits in a green meadow just below them.

The part that explains how to play now looks like a stretch of the real path, with rings closing in on each thing the way they do in the game, and the seven cats are drawn as little faces in their actual coat colours. I also rewrote the text so it sounds less like a feature list.

## 2026-12-03: play it in your browser
<!-- picture: menu.png -->

The website used to have a tiny toy version. Now it runs the real game, built for the web, with the demo song. Nothing downloads until you press Start, and then it's about 1 MB.

Click the game and it takes your keyboard. Click anywhere else, switch tabs or scroll away, and it pauses. On phones and tablets four big buttons appear under it so you can tap along. For your own songs you still need the download, since a web page can't go looking through your music.

The O in the title on the website finally has proper cat ears, drawn into the letter instead of stuck on top of it.

## 2026-12-02: a website

The game got a home page in its own colours: cream paper, cocoa ink, coral buttons, and an evening sky if your computer is in dark mode.

The first version had a little toy at the top, an endless tune where the kick brought logs, the snare brought yarn and a bell opened each phrase. Adding `?watch` to the address let the cat play by itself. The real game has since taken its place.

## 2026-12-02: more in time, more fun
<!-- picture: blossom.png -->

This round was about helping you stay on the beat, and about making you want one more song.

Rings now close in on the spot of light ahead of the cat and land exactly when you should press. If a hit isn't purrfect, a small word tells you whether you were early or late, and a meter above the keys remembers your last sixteen hits, so if you're always a little late you'll see it.

The hit sounds used to be in C whatever you were listening to. Now the game works out which key the song is in and plays them in that key, so they sit inside the music instead of clashing with it. The first try decided the demo song was in E minor. It's in A minor.

And there's catnip. Good hits fill a meter, and when it's full you get eight bars of double points while the whole world goes a bit wild. The score and the hearts nod along to the beat, too.

## 2026-12-02: making it feel like a rhythm game

When I played it, it didn't feel like a rhythm game, and there were a few reasons why. The cat's moves peaked late in each animation, so every hit looked slow and floaty. The key for each note was picked from its pitch and reshuffled every phrase, so the same kick drum could ask for a different key from one bar to the next. And the cat's steps had nothing to do with the music.

Now the levels are built on the beat, bar by bar, and each kind of sound always asks for the same thing. Kicks are hops, snares are bats, light sounds like hi-hats are swats, and on Zoomies a bell opens each phrase. A plain bar of drums plays as hop, bat, hop, bat, the way you'd expect.

The animations were redone to strike right away and then settle: a hop that lands with a squash, a quick low swipe with alternating paws, a leap at the butterfly, standing up tall to ring the bell. The cat walks on the beat now, and faint lines cross the path on every beat so you can feel it coming.

## 2026-12-01: six more
<!-- picture: album.png -->

A big one.

The game now finds the beat of a song and where each bar starts, notices when a part comes back, and gives choruses more to play than verses. When the music repeats, the pattern repeats too, shifted a little each time so it doesn't get stale.

After each song there's a second page with a dot for every hit, showing whether you were early or late, and a button that fixes your audio offset in one go. Any part of a song can be practised on a loop at 75% or half speed.

The cat has a home now. It naps, plays, watches the window and wanders about, and you can pet it and give it treats. It purrs.

Every place you walk through gives you a postcard for your album, and the pictures in it are the real places, drawn fresh when you open it.

You can pick your own keys, use a one-handed layout, turn off the notes that come two at once, or switch on a high-contrast mode that greys out the scenery and marks what to press. And you can point the game at a whole folder of music, chain up to six songs into one long walk, and play FLAC files.

## 2026-11-13: six things that were missing
<!-- picture: calibrate.png -->

I made a list of six gaps and filled them in one go.

You can calibrate by ear: a tick plays, you tap along, and the game works out how late your speakers or headphones are. There's a guided first walk over the demo song that teaches one key at a time, then all of them together, then long notes, and if a part goes badly the music simply rewinds and lets you try it again.

Some notes are long now: a ball of yarn with a thread that you reel in by holding the key. You can't fail them; let go early and you just miss the bonus. Songs that never let up also give you short breathers.

There are three daily goals, different every day. The cat got a room to spend fish on, with 21 things to buy. The bed you start with is a cardboard box. The first time the room was drawn it came out as an empty purple screen, all because of one forgotten line.

Every change now gets built automatically for Windows and Linux, so you can grab the game without compiling anything, and gamepads work both in play and in the menus.

## 2026-11-13: fish and levels
<!-- picture: level-up.png -->

Unlocking things by reaching one-off goals went by too fast and gave you no reason to play a song again, so now there's a gentle little economy.

Every walk pays fish, and fish buy things to wear, from 80 for the flower crown to 400 for the top hat. The pay depends on how long the song is and how well you did, not on how many notes it had, so Cozy pays nearly as well as Zoomies.

Walks also give XP. Each new level pays a few fish, and ten of the levels between 2 and 20 bring something fish can't buy: the four locked cats, and things like the bow tie, headphones, wings and a halo. The results screen counts your fish up and fills the bar, with a little fanfare when you level up.

In the wardrobe, picking something you don't own yet puts it on the cat so you can see it first. No buying blind.

## 2026-11-13: clothes that fit
<!-- picture: shop.png -->

Hats used to be placed by eye, and several sank into the cat's head or floated above it. The beanie's cuff looked like a dinner plate. Now they follow the shape of the head. Collars and scarves lean forward so you can actually see them under the chin, the backpack is a proper rounded bag with pockets, the scarf no longer hangs down to the paws, and the wings got some colour so they show up on the white cat.

Behind the scenes the game also got a robot that plays it. It presses real keys along with the song, some early, some late, some not at all, so the timing can be checked without anyone at the keyboard. On its very first run it found a way the game could freeze at the end of a song, which is fixed. Loud songs with a lot of hit sounds on top also no longer crackle.

## 2026-11-13: kittens, a wardrobe and a settings screen
<!-- picture: settings.png -->

The cats were recognisable but not cute. What fixed it was mostly proportions: a head nearly as big as the body, big eyes set low and wide, a short round body, stubby legs with big paws, and the head turned a little so both eyes look at you. Then the small things: two sparkles in each eye, rosy cheeks, whiskers. The first cheeks stuck out like bricks.

There's a wardrobe now, with hats, things for the neck and things for the back, and the cat does a little hop every time it changes clothes.

There's also a settings screen on cream paper with tabs for sound, game, display and progress. It has a music volume, a lighter 60 fps mode, and a way to calm the camera and screen effects down if the motion is too much.

## 2026-11-13: fifteen places instead of five
<!-- picture: lantern-festival.png -->

Each place used to look the same every time. Now each comes in three versions: flower fields with a windmill, farmland or a riverside; a garden, a stream with red bridges or a lantern festival; deep woods, a pumpkin patch or a harvest village; a snowy village, a frozen river or a pine forest under the aurora; a beach, a harbour with a lighthouse or a rocky cove. Coming back to a place shows you another side of it.

Every place also got a backdrop far behind the hills (hot-air balloons, mountains, birds, the aurora, islands), little stones and tufts of grass along the path, and smoke from every chimney. The snowy path got darker and bluer, because at night you could barely tell it apart from the snow.

## 2026-11-13: seven cats, and a lighter game
<!-- picture: autumn.png -->

I wanted the game to be really light, and it turned out the menu alone was using more than a whole CPU core, drawing thousands of frames a second for nothing. Now it draws 120 frames a second while you play, 60 in the menus, fewer in the background and none at all when it's minimized. With the window open it barely registers.

The cat got rebuilt too. The old one was two stretched balls on four boxes. The new one has a real body, a round head, big eyes, proper ears, paws, a bendy tail and a collar with a bell. The first try had a long snout and long legs and looked like a fox, and its face was in shadow because the light came from behind it. A shorter muzzle, shorter legs, a bigger head, and moving the sun to where it's actually drawn in the sky sorted it out.

Since every coat is just a colour pattern on the same cat, there are seven of them: a tabby, a tuxedo, a calico, a siamese, a british blue, a fluffy white and a black cat.

## 2026-11-13: places, a camera that reacts, and a song shelf
<!-- picture: seaside.png -->

The camera reacts to what you do now. A hop, a bat, a swat and a bell each nudge it in their own way, and hits throw out little streaks and rings in the action's colour. It's all small and quick, so the path stays easy to read.

Songs now take the cat through five places: a meadow, a blossom garden, autumn woods, a snowy village and the seaside. Two surprises along the way: the night colours turned the snow bright violet at first, and palm trees planted where the other places have trees leaned right across the path.

The main menu became a shelf of every song you've opened, with its length and your best rank, next to a title whose O has cat ears. The whole interface went from dark see-through panels to cream paper cards.

## 2026-11-13: sound, and a world that gets happier
<!-- picture: pumpkin-patch.png -->

Hitting things should feel great without getting loud, so every sound is a soft mallet, pluck or music box, made by the game itself. Each action has its own instrument, and as your streak grows the notes climb a little scale until they turn into a tune on top of the song.

A purrfect hit gives you a twinkle, a burst of stars, a ring of light on the path and two new flowers. The longer the streak, the happier everything gets: the cat prances, blushes and sheds hearts, the trees dance, lamps light up, petals drift by, and eventually a rainbow comes out. Miss once and it all fades in a moment, which is exactly what makes a streak worth protecting.

Nothing decorative ever goes in front of the path, so it never hides what you need to hit.

## 2026-11-13: tidying up the cat world
<!-- picture: snow.png -->

The bells used to hang from dark wooden posts that cluttered the screen on hard songs. Now they hang from tall green flower stalks that arch over the path, so the bell stands out and the stalk doesn't. A soft spot of light just ahead of the cat shows where to hit, and it pulses with the kick drum.

The cat blinks, and squints happily after a purrfect hit. The game works in any window shape, from ultrawide to portrait. And you can open a song file with the game directly.

## 2026-11-13: where it started

The first idea was a rhythm game that builds its levels from any song you give it, with a psychedelic look. I nearly made it a web page, but in a rhythm game the timing of sound and key presses matters more than anything, and a real program handles both much better than a browser. So it's C++ with raylib.

The first version flew notes out of a kaleidoscope tunnel. It worked, and it didn't look good at all: thin noisy lines on black, hardly any colour, no sense of being anywhere. So the game changed direction to something simpler and cozier, a little cat walking along a path that your music builds, in low-poly. The four lanes became four things to do (hop, bat, swat and ring), the loudness of the song became hills, and the day turns from afternoon to night as the song plays.

The name came before the cats.
