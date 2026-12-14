<p align="center">
  <a href="https://britannia-relit.pages.dev"><img src=".github/readme/hero.jpg" alt="Trinsic in the original 1992 palette on the left and with Britannia Relit's lighting on the right" width="100%"></a>
</p>

<h1 align="center">Britannia Relit</h1>

<p align="center">
  <b>Ultima VII, lit the way you remember it.</b><br>
  The original 1992 pixel art, untouched, lit in true colour on the GPU, in an HD-2D style.<br>
  Shadows from the sun and both moons, a year of seasons and weather, a simulated sea,<br>
  hills, real-time tactical combat, and a voice for everyone who speaks.<br>
  For <b>The Black Gate</b> and, new in beta 0.2, <b>Serpent Isle</b>.
</p>

<p align="center">
  <a href="https://britannia-relit.pages.dev"><b>britannia-relit.pages.dev</b></a> ·
  <a href="https://www.youtube.com/@maximilian1612/videos"><b>YouTube</b></a> ·
  <a href="../../releases/latest"><b>Download</b></a> ·
  <a href="#getting-started"><b>Getting started</b></a> ·
  <a href="https://github.com/britannia-relit/voice-studio"><b>Voice Studio</b></a>
</p>

<p align="center">
  <img alt="Linux, Windows, macOS" src="https://img.shields.io/badge/platforms-Linux%20%C2%B7%20Windows%20%C2%B7%20macOS-c9a227">
  <img alt="GPU: Vulkan or Metal" src="https://img.shields.io/badge/GPU-Vulkan%20%C2%B7%20Metal-8a5a2b">
  <a href="COPYING"><img alt="Licence: GPL v2 or later" src="https://img.shields.io/badge/licence-GPL--2.0--or--later-3b6ea5"></a>
  <a href="https://github.com/exult/exult"><img alt="Built on Exult" src="https://img.shields.io/badge/built%20on-Exult-555"></a>
  <img alt="Status: beta" src="https://img.shields.io/badge/status-beta%200.2-b5462f">
</p>

> [!NOTE]
> **This is a beta release (v0.2).** It is very playable, but expect rough edges, and keep backups of your saves.
> It has been played and tested mostly on **Linux**. The Windows and macOS builds are made automatically and have had
> far less testing so far, so reports from those systems are especially welcome.

---

> I was a huge fan of Ultima VII when it came out in 1992. It was one of the most memorable games ever made,
> because of how complex its world was, and I always wanted it to stay in its isometric view. Octopath Traveler
> showed me that pixel graphics can look stunning, and that the feeling of the old games can be given a new lift.
> Old-school pixel art with a limited palette plus 3D HD lighting is an amazing combination: it leaves the old
> artwork intact and lifts it into the present day.
>
> **It gives the game its magic back.**

## Same game, new light

Every picture below is one game frame rendered twice: the original palette lighting on the left, the new
renderer on the right. Not a single sprite has been redrawn. The light comes from the game's own shape data.
Many more, with a slider to drag across each picture, are on the **[website](https://britannia-relit.pages.dev)**.

<p align="center"><img src=".github/readme/n2_1930.jpg" alt="Trinsic at golden hour, original and relit" width="100%"></p>
<p align="center"><sub><b>Golden hour in Trinsic.</b> The original shows plain daylight until 20:00 and then swaps palettes. Here the sun sinks in the west and throws long shadows across the street.</sub></p>

<p align="center"><img src=".github/readme/n2_w_beach_dusk.jpg" alt="A beach at dusk, original and relit" width="100%"></p>
<p align="center"><sub><b>The sea, simulated.</b> Waves break and run up the sand, foam drifts on the currents, the shallows show the seabed.</sub></p>

<p align="center"><img src=".github/readme/n_blizzard.jpg" alt="A blizzard over Yew, original and relit" width="100%"></p>
<p align="center"><sub><b>Winter.</b> Snow that lies for days and is trodden down the middle of the street, blizzards, frozen puddles, breath in the cold.</sub></p>

<p align="center"><img src=".github/readme/n_inn_night.jpg" alt="An inn at night, original and relit" width="100%"></p>
<p align="center"><sub><b>Candlelight indoors.</b> Up to fourteen lamps at once, each with its own shadows; rooms know their roof is on.</sub></p>

<p align="center"><img src=".github/readme/n2_mg_gate.jpg" alt="A moongate at night, original and relit" width="100%"></p>
<p align="center"><sub><b>Magic glows.</b> Moongates swirl, fields crackle, fireflies drift, enchanted things shine by their own light.</sub></p>

<p align="center"><img src=".github/readme/hills.jpg" alt="Minoc on flat land and with hills" width="100%"></p>
<p align="center"><sub><b>Hills.</b> Britannia's flat ground rises into slopes and dunes, and towns, roads and buildings sit on the land.</sub></p>

<table>
  <tr>
    <td width="33%"><img src=".github/readme/n4_dragon_fire.jpg" alt="A dragon breathing fire"><br><sub><b>Dragons.</b> Burning eyes, a smouldering belly, glinting scales, fire that lights the ground.</sub></td>
    <td width="33%"><img src=".github/readme/n4_tac_pause.jpg" alt="Tactical combat, paused"><br><sub><b>Tactical combat.</b> Real time that pauses itself when it matters, orders per companion, hit chances, slow motion.</sub></td>
    <td width="33%"><img src=".github/readme/n2_fo_jungle.jpg" alt="Jungle in the morning"><br><sub><b>Forests.</b> Rounded crowns, dappled shade, mist gathering where the trees are dense.</sub></td>
  </tr>
  <tr>
    <td><img src=".github/readme/n3_peaks.jpg" alt="Snowy mountain peaks"><br><sub><b>Mountains.</b> Ranges shaded as rounded shoulders, snow that glitters in the sun.</sub></td>
    <td><img src=".github/readme/n4_sea_on.jpg" alt="Surf on a beach"><br><sub><b>Surf.</b> A shallow-water simulation at every shore, whitecaps out at sea, wakes behind ships.</sub></td>
    <td><img src=".github/readme/n3_carpet.jpg" alt="The flying carpet over water"><br><sub><b>The flying carpet.</b> Its cloth ripples as it flies and its shadow falls softly below.</sub></td>
  </tr>
  <tr>
    <td><img src=".github/readme/n2_yewgrave.jpg" alt="The Yew graveyard at dusk"><br><sub><b>Long shadows.</b> A low sun throws every headstone's shadow across the grass.</sub></td>
    <td><img src=".github/readme/n2_rain.jpg" alt="Trinsic in the rain"><br><sub><b>Rain.</b> Weather fronts drift in from the west; puddles, drips and wet stone after.</sub></td>
    <td><img src=".github/readme/n2_lf_night.jpg" alt="Fireflies at night"><br><sub><b>Life.</b> Hens, cats, bats, fish, gulls, butterflies, fireflies, chimney smoke.</sub></td>
  </tr>
</table>

## A year of weather

The original rolled a dice at invisible weather eggs as you walked past them. Now **Britannia has its own climate.**
A year of four seasons runs under the corner clock, and **weather fronts drift in from the west**, each region keeping
the character the original gave it: the northern mountains snowy, the Fens and the southern seas stormy, the
lowlands foggy, Vesper's desert dry. Fog comes at dawn and thunder on summer afternoons, cloud shadows drift over the
roofs, and the sun follows the seasons, from short winter days to long summer evenings.

<p align="center"><img src=".github/readme/seasons.jpg" alt="The same street at half past six on a summer and a winter evening" width="100%"></p>
<p align="center"><sub><b>Half past six, twice.</b> On Summer 5 the sun is still high; on Winter 5 it set an hour ago, snow lies on the street and the windows have begun to glow.</sub></p>

**Winter is hard.** Snow falls in tumbling flakes and settles on roofs and streets, banks against walls, weighs down the
pines and caps the rocks. It lies for days and is trodden down the middle of the street, and footprints sink into it.
Puddles freeze over in a frost, a deep front brings a gale, and snow on a gale is a **blizzard**. People breathe out
little white puffs, chimneys smoke, and on cold evenings the windows glow warm.

<table>
  <tr>
    <td width="33%"><img src=".github/readme/snow_minoc.jpg" alt="Minoc under deep snow"><br><sub><b>Minoc under snow.</b> Deep snow glittering in a low noon sun, logs and rocks capped white.</sub></td>
    <td width="33%"><img src=".github/readme/snowfall.jpg" alt="Snow falling in Trinsic"><br><sub><b>Snowfall.</b> Flakes tumble as they fall, and the snow slowly settles.</sub></td>
    <td width="33%"><img src=".github/readme/ice.jpg" alt="Frozen puddles on a walkway"><br><sub><b>Frozen puddles.</b> Clear ice mirroring the world, white where it's thin or cracked.</sub></td>
  </tr>
  <tr>
    <td><img src=".github/readme/winter_evening.jpg" alt="A cold blue winter evening"><br><sub><b>A winter evening.</b> Five o'clock and the light is going; breath hangs white in the cold.</sub></td>
    <td><img src=".github/readme/fog.jpg" alt="Morning fog in Trinsic"><br><sub><b>Fog</b> at dawn, kept out of rooms with a roof on.</sub></td>
    <td><img src=".github/readme/clouds.jpg" alt="Cloud shadows over the Yew graveyard"><br><sub><b>Clouds passing over.</b> Soft shadows drift with the wind, over roofs and walls alike.</sub></td>
  </tr>
</table>

## Trammel and Felucca

Britannia's two moons light the night as the lore has them. **Trammel** goes through its eight phases in nine days,
**Felucca** in fourteen, and each is in the sky where its phase puts it: full, up all night; a crescent, only near
dusk or dawn. Trammel's light is a cool silver, Felucca's a pale amber, each casts its own shadows, and a double new
moon is the darkest night of the month.

<p align="center"><img src=".github/readme/n_moonsea.jpg" alt="Trammel on the sea at night, original and relit" width="100%"></p>
<p align="center"><sub><b>Trammel on the sea.</b> The full moon shows on the water with its own face, broken up on the chop, with a path of glints running in to the shore.</sub></p>

<table>
  <tr>
    <td width="50%"><img src=".github/readme/moon_grave.jpg" alt="Moonlight on the Yew graveyard"><br><sub><b>Moonlight on the graveyard.</b> Silver light on the grass, a shadow behind every headstone, fireflies between them. The original's night is one dark green.</sub></td>
    <td width="50%"><img src=".github/readme/moon_window.jpg" alt="Moonlight through a window"><br><sub><b>Through a window.</b> Felucca, full and low in the west, lays a pale pool of light on the floor.</sub></td>
  </tr>
</table>

## Caves and dungeons

The original tints a whole cave pink whenever a light is near. Now **caves are dark**, with just enough cool fill to
read their shape. Fires and torches carve out warm pools of light, cast shadows and glow in the dusty air; water seeps
down the walls, crystals in the rock flash as the flames dance, still pools mirror the torches, and bats drop from the
dark when someone comes near with a light.

<p align="center"><img src=".github/readme/n2_cv_camp.jpg" alt="A cave camp lit by a campfire, original and relit" width="100%"></p>
<p align="center"><sub><b>A campfire camp.</b> The fire lights the chamber and the people around it, the Avatar's torch adds its own pool, and embers rise into the dark.</sub></p>

<table>
  <tr>
    <td width="33%"><img src=".github/readme/cave_pool.jpg" alt="Wet rock, crystals and a still pool"><br><sub><b>Wet rock, crystals and a pool.</b> Firelight in still water, drips ringing the pool where they land.</sub></td>
    <td width="33%"><img src=".github/readme/cave_haze.jpg" alt="Firelight glowing in a cave's air"><br><sub><b>Fire in the air.</b> Light glows in the dusty air, and rocks in the way leave dark shafts in it.</sub></td>
    <td width="33%"><img src=".github/readme/cave_mine.jpg" alt="The Minoc mine by torchlight"><br><sub><b>The Minoc mine</b> by torchlight: the crusher, the belt and the gold nuggets' long shadows.</sub></td>
  </tr>
</table>

## Magic

**Enchanted things look enchanted.** Each magic item glows softly in its own colour, lights its surroundings a little
and gives off slow drifting motes: the magic sword blue, the fire sword orange, Magebane pink, the Black Sword violet.
They keep glowing in the Avatar's hand. Moongates swirl, energy fields crackle, poison and sleep fields drift in green
and violet haze, gold glints in the hoards, and spells add light, not paint.

<p align="center"><img src=".github/readme/magic_swords.jpg" alt="Enchanted weapons in the armourer's cases, original and relit" width="100%"></p>
<p align="center"><sub><b>Enchanted weapons.</b> In the armourer's display cases each blade glows in its own colour, pulsing slowly with motes drifting up from it.</sub></p>

<p align="center"><img src=".github/readme/magic_treasure.jpg" alt="A dungeon treasure hoard, original and relit" width="100%"></p>
<p align="center"><sub><b>A treasure hoard.</b> Magic armour, a shield and swords glow in the dark of a dungeon, lighting the stone around them.</sub></p>

<p align="center"><img src=".github/readme/magic_hand.jpg" alt="Magic weapons glowing in the Avatar's hand" width="100%"></p>
<p align="center"><sub><b>In hand.</b> The original, then the magic sword, the Black Sword and Magebane, each lighting the Avatar a little.</sub></p>

<p align="center"><img src=".github/readme/magic_spells.jpg" alt="Spell effects glowing and lighting the street" width="100%"></p>
<p align="center"><sub><b>Spells.</b> Sparkles, rings, starbursts and vortices glow and light the street around them.</sub></p>

## The sea, simulated

The shores run a real **shallow-water simulation** on the GPU. Swell rolls in from the open sea and steepens over a
seabed the game never had, invented from the distance to the shore: the beach, a broken sand bar, then the drop to
deep water. The waves break, run up the sand and drain back. **Foam** is carried on the currents and leaves the wet
sand darker where the wash reached. Out at sea, **whitecaps** form on the folding crests of forty wind waves, and
ships leave **wakes** fanning out behind them.

<table>
  <tr>
    <td width="33%"><img src=".github/readme/sea_d1.jpg" alt="The simulated sea surface"><br><sub><b>The surface</b> as the simulation carries it: crests red, troughs blue, coming in square to the shore.</sub></td>
    <td width="33%"><img src=".github/readme/sea_d4.jpg" alt="The invented seabed"><br><sub><b>The seabed</b>, invented from the distance to the shore.</sub></td>
    <td width="33%"><img src=".github/readme/sea_d5.jpg" alt="The foam the simulation carries"><br><sub><b>The foam</b>: the wash at the waterline and the patches that drift off it.</sub></td>
  </tr>
</table>

## A voice for everyone who speaks

<p align="center"><img src=".github/readme/talk.jpg" alt="The Avatar talking to a peasant at the Trinsic gate, the page read aloud" width="80%"></p>

**Everyone in The Black Gate now speaks.** A cast of 279 characters was written up, each with a voice of their own:
an elderly stage actor for Iolo, a gummy old sailor for Gargan, a tiny sing-song three-year-old for Kristy. From
those voices come some **29,000 lines**: every page of every conversation, and every bark people call out over their
heads.

- **Conversations** are read as each page shows, with the player's name read as "Avatar".
- **The text is untouched.** Each line is found by where it sits in the game's own script, so what you read is the 1992 text.
- **Barks** grow quieter with distance, come from where the speaker stands, and are muffled through a wall.
- **Face to face.** Double-click someone across the street and the Avatar walks over to talk. The two turn to each other, and the speaker gestures while a line is read.
- **Ambience** fades in under every conversation, matched to the place and the weather (the shore, a forest, the swamp,
  the desert, the mountains, rain, snow, a dungeon), while the music steps back. It comes with the game, so it plays
  even without a voice pack.

**Made at home, from your own game.** The lines belong to the game, so no voices are shipped. Instead,
[Voice Studio](https://github.com/britannia-relit/voice-studio) reads your copy of The Black Gate and generates the
whole voice pack on your own computer with open speech models. It comes with the full cast and an audition of every
voice, so every pack is voiced by the same cast.

## See it move

Walks recorded straight from the game, a few minutes of play each. More on the [YouTube channel](https://www.youtube.com/@maximilian1612/videos), and a short reel on the [website](https://britannia-relit.pages.dev).

<table>
  <tr>
    <td width="33%"><a href="https://www.youtube.com/watch?v=_a_Ji85ACb4"><img src=".github/readme/yt__a_Ji85ACb4.jpg" alt="Trinsic on YouTube"></a><br><sub><b>Trinsic</b> · 13:42 · where the game starts</sub></td>
    <td width="33%"><a href="https://www.youtube.com/watch?v=AiXG7HdLf4U"><img src=".github/readme/yt_AiXG7HdLf4U.jpg" alt="Britannia and the caves on YouTube"></a><br><sub><b>Britannia and the caves</b> · 8:47 · out across the land, and underground</sub></td>
    <td width="33%"><a href="https://www.youtube.com/watch?v=pmKQULYp1Jo"><img src=".github/readme/yt_pmKQULYp1Jo.jpg" alt="Britain on YouTube"></a><br><sub><b>Britain</b> · 7:41 · the capital</sub></td>
  </tr>
</table>

## What's in it

| | |
|---|---|
| **Light** | Sun, both moons, lamps, candles and fires with shadows, in true colour. People, trees and rocks shaded as rounded volumes; ambient occlusion; bloom and glow. |
| **A year in Britannia** | Four seasons and a calendar, weather fronts from the west, each region with its own climate; snow that lies for days, blizzards, fog, rain and thunder ([more above](#a-year-of-weather)). |
| **Water** | Sea, rivers, surf and fountains drawn from scratch; a simulated sea with breaking waves, foam, whitecaps and ship wakes ([more above](#the-sea-simulated)); puddles and wet stone after rain. |
| **Night and caves** | Trammel and Felucca with their phases, light and shadows ([more above](#trammel-and-felucca)); dark caves lit by fire and torch, with dripping walls, crystals and still pools ([more above](#caves-and-dungeons)). |
| **Magic** | Enchanted weapons and armour glow in their own colours, even in hand; moongates swirl, fields crackle, spells light the street ([more above](#magic)). |
| **The world** | Hills and dunes, trees that sway in the wind, snow that lies and melts, creatures about the place, monsters that stay slain for a while. |
| **Serpent Isle** | The second game plays with the same light: its snowfields and sea ice, its three cities and its own seasons. |
| **Voices** | A spoken voice for every character who speaks, some 29,000 lines, barks over people's heads and ambience under conversations ([more below](#a-voice-for-everyone-who-speaks)). |
| **Combat** | Real-time tactical combat that pauses itself when it matters, orders for each companion, hit chances, slow motion, blows you can feel. |
| **Feel** | Smooth walking and pixel-by-pixel scrolling, a clock and calendar in the corner, footsteps, colour looks from any `.cube` LUT and a CRT screen ([more below](#looks-and-the-crt-screen)). |
| **3D** | A red/cyan anaglyph mode: every pixel's height is known, so roofs and trees stand out of the screen. |

Everything is on by default and can be switched off. **F7** flips between the new and the original look at any moment.

## Looks and the CRT screen

**Colour looks.** Any 3D LUT in the `.cube` format can grade the finished picture, the way a film is graded. Twelve
come with the game, from Storybook and Warm film to Noir and an EGA throwback, and you can drop in your own.

<p align="center"><img src=".github/readme/luts.jpg" alt="The same street in twelve colour looks" width="100%"></p>

**A CRT screen.** For the full 1992 feeling, the picture can be shown through the glass of an old tube: a home TV,
an arcade monitor or a studio monitor, with scanlines, a shadow mask, a soft glow and a curved screen. **F9** steps
through them.

<p align="center"><img src=".github/readme/crt.jpg" alt="The game on a home TV, and an arcade monitor close up" width="100%"></p>

## Grab your red/cyan glasses

<p align="center"><img src=".github/readme/stereo.jpg" alt="Trinsic at noon as a red/cyan anaglyph" width="80%"></p>

The renderer knows how high every pixel stands, so the finished picture can be drawn as a **red/cyan anaglyph**.
Nearer is higher: roofs and the tree stand out of the screen, the street sits at its depth, and the Avatar stays at
screen depth. The gaps behind tall things are filled from the ground behind them. Off, low, normal or strong, in
Lighting Options (**Shift+F7**).

## Getting started

**You need your own copy of Ultima VII.** The game's files are not included and never will be.
The GOG release works as it is, and brings both The Black Gate and Serpent Isle.

1. **Download** the build for your system from the [latest release](../../releases/latest):

   | System | File |
   |---|---|
   | Windows (x64) | `BritanniaRelit-Windows-x64-Setup.exe` (installer) or the zip |
   | macOS (Apple Silicon or Intel) | `BritanniaRelit-macOS-*.dmg` |
   | Linux (x86_64) | `BritanniaRelit-Linux-x86_64.AppImage` |

   Linux is the best-tested system; on Windows and macOS this beta has seen less play.

2. **Start it, and show it your game.** No config files to edit: the first time it starts, a setup screen asks
   where your files are.

   <p align="center"><img src=".github/readme/setup.png" alt="The first-start setup screen" width="80%"></p>

   - **The game folder.** For GOG, the folder it was installed in will do: both games are found inside it.
   - **Exult's audio pack** for the recorded music, and Exult's classic sound effects if you prefer them (optional, from
     [exult.info](https://exult.info/download.html)). The game brings its own sound effects and ambience, so it plays
     with sound from the first start.
   - **A voice pack** (optional, see below).

   Choose a folder, type it, or just drop it onto the window; each row tells you at once what it found. A second page
   sets the display, voices, music and lighting. **FOLDERS** in the main menu brings the screen back any time.

3. **Voices (optional).** [Voice Studio](https://github.com/britannia-relit/voice-studio) reads your copy of the game
   and generates the whole voice pack on your own computer. No voices are ever shipped. A recent NVIDIA graphics card
   makes it practical.

You'll need a graphics card with **Vulkan** (Windows, Linux) or **Metal** (macOS).

### Keys

| Key | What it does |
|---|---|
| **F7** | The new lighting on and off |
| **Shift+F7** | Lighting options: quality presets and a switch for every effect |
| **F8** | Test window: jump to places, set the time, weather, season and moons |
| **F9** | CRT screen: TV, arcade, studio monitor, off |
| **F12** | Screenshot |
| **Shift+F12** | Record a video, with the game's sound (needs `ffmpeg`) |
| **Ctrl+1 … Ctrl+0** | Debug views of the renderer's buffers (the same key again goes back) |

Everything else plays as in Exult.

## Under the hood

While the game paints each sprite, it also records where that pixel sits in 3D and which way its surface faces,
using each object's box from Ultima VII's own shape data. The passes that follow trace the sun, both moons and up to
fourteen lamps through that picture, pixel by pixel, then add occlusion, water, weather, glow and the grade:
nineteen fragment shaders on SDL 3's GPU API, Vulkan on Windows and Linux and Metal on the Mac. The original art is
never altered; only the light is new. **Ctrl+1 to Ctrl+0** let you look at each buffer in the running game.

<p align="center">
  <img src=".github/readme/dbg_2.jpg" width="24%" alt="Height buffer">
  <img src=".github/readme/dbg_3.jpg" width="24%" alt="Surface direction buffer">
  <img src=".github/readme/dbg_5.jpg" width="24%" alt="Sun shadow buffer">
  <img src=".github/readme/dbg_9.jpg" width="24%" alt="Materials buffer">
</p>
<p align="center"><sub>One evening street through four of the buffers: height · surface direction · sun shadow · materials.</sub></p>

## Building from source

Britannia Relit builds like [Exult](https://github.com/exult/exult), and needs **SDL 3.4** or newer.

<details>
<summary><b>Linux</b></summary>

Install a compiler, autotools, `pkg-config`, and the development packages for SDL 3, libpng, zlib, libogg,
libvorbis and FreeType. Then:

```sh
autoreconf -v -i
./configure --with-optimization=normal --with-debug=no
make -j"$(nproc)"
sudo make install
```
</details>

<details>
<summary><b>Windows</b> (MSYS2, CLANG64)</summary>

```sh
pacman -S base-devel git mingw-w64-clang-x86_64-toolchain mingw-w64-clang-x86_64-sdl3 \
  mingw-w64-clang-x86_64-libogg mingw-w64-clang-x86_64-libvorbis mingw-w64-clang-x86_64-libpng \
  mingw-w64-clang-x86_64-zlib mingw-w64-clang-x86_64-freetype mingw-w64-clang-x86_64-pkgconf
make -j4 -f Makefile.mingw DISTPATH=dist dist
```
</details>

<details>
<summary><b>macOS</b> (Homebrew)</summary>

```sh
brew install automake autoconf-archive libtool pkg-config libpng libogg libvorbis freetype sdl3 spirv-cross
autoreconf -v -i
./configure --with-optimization=normal --with-debug=no
make -j"$(sysctl -n hw.ncpu)"
make bundle
```
</details>

The release builds are made by [`.github/workflows/release.yml`](.github/workflows/release.yml), which is the
most exact recipe for each system.

## Credits and licence

Britannia Relit is a fork of **[Exult](https://github.com/exult/exult)**, the engine that has kept Ultima VII
playable on modern computers for more than two decades. All credit for the engine it stands on goes to the Exult team.

- The program is free software under the **GNU General Public License, version 2 or later** (see [COPYING](COPYING)),
  with no warranty. Files changed from Exult say so in their headers.
- The sounds in [`data/relit_sounds/`](data/relit_sounds/) were generated with
  [MMAudio](https://github.com/hkchengrex/MMAudio) and are licensed
  **CC BY-NC 4.0** ([details](data/relit_sounds/LICENSE.txt)), not under the GPL.
- [pl_mpeg](https://github.com/phoboslab/pl_mpeg) is MIT licensed. The Liberation fonts are under the
  SIL Open Font License ([details](data/Liberation-LICENSE.txt)).

Britannia Relit is a non-commercial fan project. It is not affiliated with or endorsed by Electronic Arts
or Origin Systems. Ultima is a trademark of Electronic Arts.
