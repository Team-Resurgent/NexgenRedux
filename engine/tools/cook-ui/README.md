# Nexgen Cook

Makes images, sounds and 3D models ready for the Nexgen engine. `nexgen-cook` is the window; `cook` is the command that does the
work, and the two must stay together. Nothing needs to be installed.

| From | What becomes of it |
|---|---|
| glTF (`.glb`, `.gltf`), FBX, OBJ, STL, PLY | A model that every platform reads, with its pictures inside; an FBX keeps its blend shapes, their animation, its materials' names and its normal maps |
| PNG, JPEG, TGA, BMP, GIF | A compressed texture; one named as a height or bump map (`height`, `displace`, `bump`, `_disp`) is kept as it is, so its heights aren't made blocky |
| WAV, Ogg, MP3, FLAC | A sound the engine plays: short ones ADPCM, which costs little to play, and long ones Ogg; or all Ogg, WAV or ADPCM, as chosen |

Files keep their names, so scripts don't change; one file cooked on its own is named for what it has become, so `cook -a wav
tune.ogg` makes `tune.wav`, and `cook song.mp3` makes `song.ogg`. The engine plays WAV, Ogg and ADPCM, so MP3 and FLAC are
always made into one of those. Only what has changed is done again.

## The window

Drop a folder or a file on it, choose the platform and press Cook. With "Again as files change" it goes on cooking as you work.

"New game…" makes a game to start from, as `cook new` does, from a template, with a title, in a folder. The templates:

| Template | What it starts with |
|---|---|
| blank | One screen, with a ball to move |
| 2d | A title screen, and a game drawn on the canvas: gather stars, keep away from the red; a best score kept |
| 3d | A title screen, and a game in space: a capsule that walks a yard of crates and gathers gems; a best time kept |
| platformer | A title screen, and a level of rows of letters in a scene file: run, jump, wall-jump, squash crawlers, light the beacon |
| topdown | A title screen, and a dungeon seen from above, of a scene file: coins, slimes, a key for locked doors, stairs down |
| digger | A title screen, and a mine of rows of letters: dig, gather gems, keep from under falling rocks, get out |
| menus | A game's shell of the engine's widgets: a title menu, options kept between runs, credits, and a screen for the game |
| lantern | A whole small game to learn from: a garden puzzle of mirrors and lanterns, eight gardens, a title, garden list, options, credits, saves, sounds and its own tracker music |

Every game has sounds made by script in `shared/sfx.as`, which its screens play until it has recordings of its own.

"Model…", or a model cooked double-clicked in the list, opens the Model window: what the engine makes of a model, as `cook
model info` says it. How big it is and how many vertices, triangles and bones; each part by its material's name, with how it
is lit (skin, eye, hair, wrinkles and the rest), and whether it has a picture and a normal map; its shapes and its animations,
and which of them move shapes; and notes on what may go wrong (too many vertices for the original Xbox to move its shapes
quickly, a size that looks like the wrong units, pictures that will be made smaller). "Add a face take…" takes a CSV that
Live Link Face recorded, or any CSV of ARKit's 52 by name, and makes it an animation of the model's shapes, named for the
file, in the glb chosen to keep it in, as `cook model face` does.

"Pictures…" opens the Pictures window. Sheet or atlas: add pictures (or drop them, or a folder) and see them made into a sheet
of equal frames, for `Canvas.sprite`, or packed into an atlas with a `.json` of where each is, for `engine:atlas.as`; trim and
gap as you like. Open atlas… takes an atlas made before back to its pictures, by its `.json`, each as big as it was and
named as it was, to add more to and make again. Colours: a picture brought down, dithered or not, to so many of its own
colours, or to a palette: its colours as swatches, each clicked to change by a colour wheel or its hex, added or taken out, started from the picture's
best or from another picture, and saved as a PNG a pixel each colour, which `cook picture --palette` reads. Pixels: a
picture of up to 256 a side drawn on pixel by pixel, with the tools at the side (pen P, eraser E, fill F, picker I, wand W,
box B), the colours the picture has as swatches to draw with, flipped across or down, turned a quarter either way, outlined, Ctrl+Z and Y, and saved bigger by whole
pixels. It is `cook picture` underneath.

"Music…" opens a tracker for FastTracker 2's XM, its cells as OpenMPT shows them (`C-4 01 v64 A0F`: note, instrument,
volume column, effect); a MOD or S3M opened becomes an XM, saved beside it, its channels' left and right kept as each
note's pan in the volume column. The pattern in the middle: arrows move, Tab goes to the next channel; in a note, the keys
Z to M are a piano's white and black keys at the octave chosen (0 to 7; 4 is a MOD's 2), Q to I the octave above, the key
left of 1 or = a note let go (===); in the instrument column, hex digits, up to 80 (128); in the volume column, the volume,
00 to 64, in tens and ones; in the effect column, 0 to 9 and A to Z, XM's extra effects (G global volume, H its slide, K
key off, L envelope position, P pan slide, R retrigger with volume, T tremor, X extra fine slides) among them, and two hex
digits for its value; Delete clears; Shift and the arrows choose a box, which Ctrl+C, X and V copy, cut and paste and
Ctrl+Up and Down (with Shift, by octaves) transpose; Ctrl+Z and Y undo and redo. The order list on the left is the patterns
in the order they play. The samples on the right: a WAV, or a sound line as the Sounds window makes them (looped, for an
instrument that holds its note), with volume, loop and finetune. Space goes into edit mode and out of it: out of it, the keys only play the sample chosen, to try notes; in it, they write them, and while the song plays they are written on the row heard. F5 plays the song, F6 the pattern, F7 from the
cursor, F8 stops, and a line follows what is heard; the button of what plays is lit. Loop (F9, and changed as it plays) plays the
pattern round and round, or the song round again as it ends. A channel's name, clicked, mutes it or brings it back; with Ctrl,
or the right button, it is heard alone, and again, all are. It plays live, held by `cook music play`: what is changed as it
plays, a note, a sample, is heard at once, where it is, nothing started again. Channels along the top adds them at the right, empty, or takes them from the right, asking first if they have anything in them, and moving the song's own effects (speed, tempo, jumps, breaks) to a channel kept. Speed and Tempo along the top are how the song begins, as an XM keeps them (and wherever the song says the same again, as a MIDI made into one does at each pattern's top); Rows is the pattern's, 1 to 256, fewer taking rows from its end, asked first if they have anything in them; Relative, beside Finetune, the semitones an instrument's sample is heard up or down (one made at twice the rate wants 12). While a song plays, it is sent again only when it has changed, and choosing an order goes there, from its first row (a pattern playing by itself goes on from the row it was on). Edit wave… opens the sample chosen large: drag across it to choose a part, and keep only it, cut it, silence, fade in or out, normalise, make louder or quieter, or reverse it (all of it, if nothing is chosen); Loop this makes the part chosen the loop, whose ends can be dragged; the wheel zooms, with Shift it goes along; Space hears it, and Ctrl+Z undoes, as the song does. Below the pattern, the cell under the cursor is said in words, its effect too, and Effects opens a key to all of them. Save as… makes an XM, or the song as it sounds, from its start and once through, as a WAV or Ogg (cook music render writes Ogg when the file it is given ends .ogg), or MIDI for a DAW, each channel a track, with its instruments as a SoundFont (.sf2) beside it (cook music export). New, Open and closing ask first if the song has changes not saved. Each note typed is heard at once, by the live player, on the cursor's channel, held while its key is, whether the song plays or not. More channels than fit: the bar under them, Shift and the wheel, or the wheel tilted, scroll across. Open… takes MIDI files and SID tunes too, and makes each an XM. A SID tune lists a SID file's tunes (its name, author and year above them, its main tune chosen first): each with how long it is and where it comes round, found after the list shows; Hear makes the one chosen and plays it, and choosing another as it plays hears that one; it is made to where it comes round, jumping back there, or to its end, unless at most so many seconds of it are asked for, and Make the XM opens it, its three voices on three channels (notes through the SID's filter sampled through one like it, as the 6581 or 8580 the tune is for has it). A MIDI file lists its channels and drums; SoundFont…, by Cancel, chooses a .sf2, whose recorded instruments each channel and drum then has ("SoundFont: " and the preset), any of them changeable to another of its presets or any sound, ▶ hearing each, and the list heard as the pointer rests on its sounds; Remove takes the SoundFont away; and lets each be a
sample: one the open song has (Auto gives each the song's sample whose name says it is one: kick, snare, hat, bass, lead and
so on), a sound made for its kind, or a line of one's own, changed in the Sounds window with Edit…; each can be moved by semitones, for a sample tuned to
another note; Hear plays it as it would be made, and goes on from where it was as anything is changed, so a line's sound can be
changed in the Sounds window while it plays; then it makes the XM, with channels enough for every note. Edit sound… does the
same for a sample made from a line here: each change in the Sounds window is the sample at once, and the song, playing, goes on
with it, with nothing to save. In the Sounds window the keys Z to M and Q to I play the sound as a piano, Z as it is; notes in turn are written by
their names, C4 middle C (hertz too), and the pitch sliders say the note nearest. All of it is cook music underneath, and the engine's own player, so it sounds as it will in the game.

"Make a sound…" opens the Sounds window (its sounds to start from, the sounds every game has or the instruments MIDI is played by, or a SoundFont's recorded instruments: Load SoundFont… under the list loads a .sf2, which then stays in it as "SoundFont: name" while Nexgen Cook is open, each preset heard at middle C and played by the keys, and Use in the song makes it the instrument being edited, all its samples across the keys, tuned, with its envelope, as `cook music soundfont` makes it; found by name as it is typed, an instrument by General MIDI's names too; the one chosen, clicked again, heard again), for sounds made from a line that says how they go: `square 260>720 0.18s vol 0.3`.
Start from one that every game has, or from "Any sound", and change it: the wave, its pitch (one, sliding, or notes in turn),
length, loudness, grit, softness, how it comes in and dies away, a wobble and a square's width. "A little different" changes
each part a little. It plays as it changes. "Copy as script" gives `Sfx::sound("…")` for a script that includes
`shared:sfx.as`; "Save as WAV…" writes it, as `cook sound` does. The game makes the same sound either way.
 It writes a `media` folder with the engine's own files
(`media/engine`), a `game.json` naming the game, and the game's screens and a `shared` folder for what they share. Given an
engine download, it copies its program too, and the game runs at once.

"Theme…" opens the Theme window, for a game's colours as its theme.json names them (accent, onAccent, strong, text, dim, panel, control,
raised, track, shade, warning): each with a swatch to choose it from and its value, and those the file doesn't name shown as the
engine's own. Beside them a page drawn in them, as its styles draw one (the file's over the engine's own, with "base" and each
state's look as the engine puts them together, so a colour a style writes out itself is drawn and checked too), and the checks:
the contrast of text on what it is drawn on, a focused button's, a chosen tab's, a key's, a dialog's and the rest, as WCAG 2 measures it (4.5 to 1 for text, 3 for titles and what isn't text), and, for each kind of colour
blindness (protanopia, deuteranopia and tritanopia, after Machado and others, and their milder kinds), no colour at all, blurred
and cloudy sight, whether what is chosen can still be told from what isn't and from a warning. "Seen with", or a click on one of
them, shows the page as they see it. Save writes only the colours into the file, so its comments, its styles and its layout stay
as they were; `nexgen-cook --theme [file]` opens the window as it starts. A check that fails because of a colour by name has
a Fix button, which makes that colour lighter or darker, its hue kept, by the least that passes with the sight chosen; when the
style writes both colours out itself, it says to change them there.

"Make a font…" opens a window for making an SSFN font, as the scalable-font2 editor does: add TrueType, OpenType, WOFF, SSFN or
bitmap fonts (BDF, PSF, .hex, BMFont, .fon), or a picture of letters (it asks which characters it has), or one of the fonts installed
on this computer, found by its name and shown in itself (Installed font…),
see their glyphs in a grid by Unicode block, keep or leave out each (Enter and Delete, or a whole block at once), keep only the
characters of a text, take a glyph from another font, and copy a glyph and paste it at another code point. A coloured dot says
which font each glyph comes from. Double-clicking a glyph opens its outline to change: drag points and controls, make a segment
a line, a curve or a cubic curve, split one, draw new shapes, reverse one to make a hole, move the advance, undo. Or its pixels:
bitmap glyphs open as pixels, and any glyph can be drawn into them, so many pixels high, sharp or with soft edges, fitted to the pixels first as hinting does, and drawn again as those change. Pen, eraser, fill and picker; a box and a wand to choose
pixels (the wand by closeness of colour, as a percentage, touching or not); gradients, one colour, outlines, shadows, thicker
strokes and flips on what is chosen; and a picture pasted (Ctrl+V) or opened becomes the glyph, as high as a line, its soft edges kept. Glyphs changed
have a green edge, and coloured pixels show in their colours in the grid. Under the grid's buttons, the glyphs chosen, or every
one kept, are made pixels of one size (so many to a line, fitted, with soft edges or not), or given an effect: a gradient down
the line, one colour, an outline, a shadow, thicker strokes. "Kerning…" lists the pairs drawn nearer together or further apart, to change, take out or add to, with a line of
text drawn as they are. It asks `cook font` to make it.

## The command

```
cook --platform xboxog media media-xbox      a folder
cook house.fbx                               one model, as house.glb
cook --sounds-as ogg loop.wav                one sound, as loop.ogg
cook font -r "Basic Latin" My.ttf my.sfn     an SSFN font of some characters of a TrueType font; cook font --help
cook new 2d star-quest --title "Star Quest"  a game to start from, from a template; cook new --help
cook model info house.fbx                    what the engine makes of a model: parts, shapes, animations, notes
cook model face face.glb take.csv            a Live Link Face take as an animation of its shapes; cook model --help
cook --help                                  everything else
```

`--json` writes a line of JSON for each file, for other programs. It ends with 0 if all went well, 1 if something failed and 2 if it
was asked wrongly.

A `cook.json` in the media folder says more about some of its files. Each rule whose pattern matches a file's path counts,
in order, so the later ones win; the file itself isn't copied, and when it changes everything is done again:

```json
{ "files": [
  { "match": "notes/**", "skip": true },
  { "match": "*.png", "size": 1024 },
  { "match": "ui/**", "compress": false },
  { "match": "music/**", "sounds": "ogg" }
] }
```

`*` is anything but a `/`, `**` anything at all, and a pattern without a `/` is a name in any folder. `skip` leaves files out,
`size` makes pictures no more than so many pixels a side, `compress: false` keeps pictures as they are (made smaller if
`size` says so), and `sounds` is `best`, `ogg`, `wav`, `adpcm` or `keep`, as `--sounds-as` is for all of them. Height and bump maps, by their
names, are kept as they are unless a rule says `compress: true`.

`cook model face` matches the take's columns to the model's shapes by name, whatever their case and however left and right
are written (`MouthSmileLeft` is `mouthSmile_L`). Live Link Face's timecode is read at 60 frames a second, or `--fps`; a
`time` column in seconds is read as it is. Its head and eye turns are columns no shape has, and are said so; the model's
shapes the take doesn't move keep their rest. `--name` names the animation (the file's name otherwise), an animation of that
name is replaced, and `--out` writes another glb rather than the one given.
