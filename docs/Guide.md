# Guide

## Your first screen

Download the showcase for your machine, or build it, and look in its `media/showcase` folder. Each folder there is a screen.
Make a new one called `hello` with two files.

`screen.json` says how it appears in the menu:

```json
{
  "title": "Hello",
  "description": "My first screen",
  "category": "Games",
  "order": 200
}
```

`"needs": "rays"` says what a screen is made to show off that some machines lack; `Screens::needs(i)` gives it, so a menu
can say so where it is missing (the showcase's does, with `Space::canTrace`). The screen still opens, drawn the way it can be.

`main.as` is the screen:

```cpp
class Hello : Screen
{
    Font@ font = Assets::font("engine:freesans.sfn", 48);
    float x = 640;

    void update(float dt)
    {
        x += Input::move.x * 300 * dt;
    }

    void draw(Canvas@ c)
    {
        c.design(1280, 720);
        c.circle(x, 360, 80, Blue);
        c.text(font, "Hello", x, 335, White, AlignCenter);
    }
}
```

Start the showcase with `--dev` and it reloads the screen each time you save. If there is a mistake, the screen shows the file
and the line; mend it, save, and it carries on. A console has no command line: there, put a folder called `dev` beside the title
(in its `media`), and copy changed scripts and pictures to it over the network, as with an FTP client or the debug monitor. A script
can also turn it on, or off, itself with `App::development`.

### Debugging

The VS Code extension in `engine/tools/vscode` (`Nexgen-vscode.vsix` in each release) stops a script where you ask it to: set a
breakpoint, press F5, and step over, into and out of functions, with the call stack, each frame's locals, the screen's members
and the module's globals. Objects open up to what they hold, the engine's own types through their properties; hovering over a
name, or typing `player.position.x` in the Debug Console, shows its value; a script error stops where it happened; and the log is
in the Debug Console. Its profiler, on the debug toolbar, shows which functions and lines took the scripts' time. *Run and debug* starts the showcase with `--debug 4711 --debug-wait`; *Attach* connects to one already
started with `--debug`, which listens on that machine only unless `--debug-remote` is given. On a console, a folder called `debug`
beside the title lets a computer on the network attach to it.

While it runs, *Nexgen entities* beside the call stack lists the entities of the screen on top, each with its children and what it
is like: where it is, how it is turned and big, its colour, model, animation, body and collider. The pencil beside a property
changes it there and then, as the game goes on: a robot moved to `1, 5, 2`, a body sent off at `0, 8, 0`.

To see what touches what, `Space::showShapes` and `Scene::showShapes` draw every collider over the picture: grey walls, green
bodies (darker asleep), blue walkers and characters, orange ragdolls, yellow areas that only feel. `Space::showNavigation` draws the
squares that `Space::navigate` found can be walked on. In Guards, Tumble, Topple and Physics, C or the left trigger shows them.

### Versions

Nexgen's version, as 1.0.2, is said once, in `VERSION` at the top of the repository: the engine, cook, Nexgen Cook, the VS Code extension and these
pages all read it there. `nexgen --version` and `cook --version` print it, the log's first line has it, and a script has it as
`App::version` (and `App::commit`, the commit a release was built from). The last number goes up for fixes, the middle one for
what is added, and the first for changes that old scripts must follow. Changing it and pushing to main makes a release: CI tags
the commit `v1.0.2` and publishes the packages under that name, with the commits since the version before as its notes.

## Screens

A screen is a class that implements `Screen`. The engine calls the methods it has:

| Method | When |
|---|---|
| `onEnter()` | Once, when everything the screen asked for has loaded |
| `update(dt)` | 60 times a second, whatever the display does |
| `draw(canvas)` | Once for each frame shown |
| `onSuspend()`, `onResume()` | When another screen opens on top, and closes again |
| `onExit()` | Once, before it closes |
| `onResize(width, height)` | Before an update, when what is drawn has changed size |
| `onPad(pad, connected)` | When a gamepad is plugged in or taken out; `Input::padName(pad)` says what it is |
| `onFocus(focused)` | When the window is left for another, and gone back to: a time to pause |
| `onKey(key, down)` | When a key goes down or up, by the name `Input::key` takes |
| `onText(text)` | With what was typed, as UTF-8, for a field of the screen's own |
| `bool onQuit()` | When the player closes the window: true keeps it open, to ask first, and `App::quit()` then closes it |
| `onEvent(name, value)` | With each event `Screens::post(name, value)` posted, before the next update |

Move in `update` and draw in `draw`. Screens form a stack: `Screens::push("id")` opens one on top, `Screens::pop()` goes back.
Each has its own script module, so nothing is shared by accident, and closing one gives back everything it had. Escape, Start,
or holding Back always opens the engine's menu: a script can't block it.

### The engine's menus

What the engine's menu does is the engine's: its items, moving between them and choosing one. How it looks is a script,
`engine/menu.as`, which draws three things. A game restyles them by changing that file:

| Function | Draws |
|---|---|
| `void drawPause(Canvas@ c, const string &in title, const array<string> &in items, int chosen)` | The menu, over the paused screen |
| `void drawLoading(Canvas@ c, const string &in title, float seconds)` | While a screen's assets arrive, every frame from the first |
| `void drawError(Canvas@ c, const string &in title, const string &in error, const array<string> &in items, int chosen)` | When a screen's script stops, with what went wrong |

Two more say which item is at a point, in the same 720-high layout, so a mouse can light an item and a click or a tap can
choose one: `int pauseItemAt(float width, uint count, float x, float y)` and `errorItemAt`, the same for the error screen's.
Each gives the item's number, or -1. Without them the menus still work, by keys and pad.

It may `#include` other files, and it is loaded again when it changes. One that is missing, doesn't compile or stops while
drawing never leaves anyone stuck: the engine draws its menus as plain words instead, and the log says why.

## Drawing

Call `design(1280, 720)` first and draw as if the screen were that size; it is fitted to the real one, with bars if the shape
differs. `designHeight(720)` fills any shape instead, and you lay out by `width`.

`push()` saves position, rotation, scale, alpha, blend, filter and clip, and `pop()` goes back. Drawing that uses one image and
one blend mode goes to the GPU together, so sort by image where you can.

A `Transform` keeps a move, turn, scale and shear to use again, as LÖVE's does: `canvas.applyTransform(t)` draws within it,
`canvas.transform` is the one in use, and `transformPoint` and `inverseTransformPoint` say where a point goes and where it came
from, such as the mouse in what was turned.

```cpp
Transform ship(x, y, angle, 1, 1, 16, 16);               // at x, y, turned about its middle
c.push();
c.applyTransform(ship);
c.image(shipImage, 0, 0);
c.pop();
Vec2 inside = ship.inverseTransformPoint(Input::mouse);  // the mouse, in the ship's own pixels
```

`gradient` fades a rectangle from top to bottom and `gradientAcross` from left to right; `radial(x, y, rx, ry, inner,
outer)` fades an ellipse from its middle to its edge, for a glow, a spotlight or, with a clear middle and a dark edge
bigger than the screen, a vignette.

Blends are `BlendAlpha` (the usual), `BlendNone`, `BlendAdd` (light), `BlendMultiply` (shade), `BlendScreen` (lighten),
`BlendSubtract` (darkness), `BlendLighten` and `BlendDarken` (the lighter or darker of each colour) and `BlendPremultiplied`, for
pictures whose colours are already multiplied by their alpha. For Screen and Lighten a picture's clear parts are to be black.

`rich` draws a paragraph with some of it marked: `[color=orange]`, `[b]`, `[u]` and `[s]`, each ended with `[/color]`, `[/b]`,
`[/u]` or `[/s]`, and `[[` for a bracket itself. Colours are names (white, black, red, green, blue, yellow, orange, pink, purple,
cyan, gray) or `#rrggbb`. It wraps as `paragraph` does, and `richHeight` says how tall it will be. Both take an alignment, and
`AlignJustify` spreads each line but the last of a paragraph to fill the width, as a book's are.

### Making SSFN fonts

`cook font` makes an SSFN font from TrueType and OpenType fonts (`.ttf`, `.otf`, and a collection's with `--face`), WOFF and
WOFF 2 (collections too), other SSFN fonts, and bitmap fonts: BDF, PSF console fonts (gzipped too), Unifont `.hex`, BMFont `.fnt`, Windows `.fon` and
`.fnt`, and image fonts (a picture, with `--glyphs` giving its characters in order). Only the characters a game needs keep it
small: `-r` takes code points or a Unicode block by name (or the start of one, as `latin-1`), `--codes` a list of them, and
`--sample` only the characters in a text file, such as all of a game's words. Several fonts merge into one, each giving what is
asked of it (the first to give a character keeps it, unless `--replace`): letters from one font, arrows from another, icons from a
third. `--copy U+0041=U+E000` puts a glyph at another code point, `--skip` leaves one out, `--edits` takes glyphs drawn by hand,
`--kerning` pairs kerned by hand (a line each of two code points and how much nearer, as `--list` gives them),
and `--bitmap 16` makes a bitmap 16 pixels high instead of outlines, sharp at that size; with `--fit` each glyph is fitted
to the pixels first, as hinting does: stems as wide as each other, corners square.

```
cook font -r "Basic Latin" -r latin-1 MyFont.ttf showcase/shared/myfont.sfn
cook font --sample words.txt Title.otf --codes 0xF004,0xF005 icons.woff2 showcase/shared/title.sfn
cook font Terminus16.psf.gz showcase/shared/console.sfn
cook font --info showcase/shared/myfont.sfn
```

Bitmap fonts on their own keep their pixels; merged with outlines, they are scaled to them. Bitmaps of one colour stay bitmaps,
and those with colours (a BMFont with a gradient, say) become SSFN's pixel maps: drawn in their own colours, which the text's
colour tints, so white leaves them as they are.

Nexgen Cook's "Make a font…" does the same in a window, as the scalable-font2 editor does: each glyph in a grid, kept or left out
one by one or a block at a time, taken from one font or another, copied and pasted to other code points, or only a text's
characters. A picture of letters can be added too, saying which characters it has. *Kerning…* lists the pairs the fonts kern,
to change, take out or add to, with a line of text drawn as they are. Double-clicking a glyph opens its outline to change: drag its points and controls, make a segment a line, a curve or a
cubic curve, split one, draw new shapes, reverse one to make a hole, move its advance. Or its pixels, as a paint program has
them: a bitmap glyph opens as pixels, and any glyph can be drawn into them, so many pixels high, sharp or with soft edges, and fitted to the pixels first as hinting does (its straight edges, tops and bottoms on their edges: stems even, corners square, round letters alike on both sides). Draw, rub out, fill, take a colour; choose pixels with
a box or a wand that takes colours as alike as a closeness asks (0% only the same colour), touching or all through the glyph; then
give what is chosen, or all of it, a gradient, one colour, an outline, a shadow, thicker strokes, or flip it. A picture pasted or
opened (a PNG, say) becomes the glyph's pixels, as high as a line, in at most 32 colours: icons and emoji of a game's own. Its
soft edges stay soft, partly see-through in four steps. `cook font --edits` takes such pixels too, as `--list` gives them, and
can make a font of them alone, with no other font given.

The font window does it to many glyphs at once, those chosen or every one kept: *Make pixels* draws them all into pixels of one
size, so many to a line, fitted and with soft edges if asked, which makes any font a pixel font; and *Effects* gives them a
gradient down the line (the same bands on every letter), one colour, an outline, a shadow or thicker strokes: a title font from
a plain one, in a moment.

An SSFN font's colours, and how see-through each is, are in a colour map of 254 that all its glyphs share (cook makes them fewer,
alike ones as one, if there would be more). A glyph in colours is at most 256 pixels square.

A font's size in `Assets::font` is the height above its baseline of the top of its grid, which is at least the font's own ascent,
so a font of a few characters is drawn as large as the whole of it would be. (A monospaced SSFN font is sized by its whole grid
instead; cook marks none so unless `--type mono` is asked.) Text can have any character a font has: Latin-1's are made when the
font loads, and the rest, Greek, Cyrillic, arrows or icons, the first time a text has them, so they cost nothing until then. The
pairs a font kerns are closer, in SSFN fonts and BMFonts. Text is drawn as the canvas's `filter` says, as images are:
`FilterLinear`, the default, smooth when it is drawn larger or smaller than the font's pixels, and `FilterNearest` sharp and
blocky, as a pixel font wants.

### Fonts drawn in pixels

`Assets::font` reads SSFN fonts, sharp at any size, and BMFont `.fnt` files too, with their one picture beside them, as BMFont,
Hiero and Littera write them: the size is a line's height, and 0 is as it was drawn. `Assets::imageFont` reads a picture of
letters side by side with a column of one colour between each, given in the order they come:

```cpp
Font@ pixel = Assets::imageFont("shared:font/pixel.png", " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,!?:-+=\'()/%", 21);
Font@ chunky = Assets::font("shared:font/chunky.fnt", 36);

c.filter = FilterNearest;                          // pixels stay square
c.paragraph(pixel, "SPREAD TO FILL ITS WIDTH.", 50, 500, 560, White, AlignJustify);
c.filter = FilterLinear;
```

Their own colours are kept and tinted by the text's, so white shows them as they are. Both are in `engine:font`, made by
`engine/tools/make_pixel_fonts.py`. The cook tool leaves pictures in a folder called `font` or `fonts` as they are, so that they
stay sharp and image fonts can be read pixel by pixel.

### Sprite batches

A `Batch` keeps many sprites of one picture from frame to frame and draws them all at once: a crowd, bullets, a starfield, a map
of tiles. Each has a place, a size, a turn about its middle, a part of the picture and a colour, and is changed by its number:

```cpp
Batch@ stars = Batch(Assets::texture("shared:picture/sprite-wisp.png"));
for (uint i = 0; i < 1500; i++)
    stars.addFrame(4, 2, i % 8, random(0, 1280), random(0, 720), 16, 16, Color(1, 1, 1, 0.3f));

stars.move(7, x, y, degrees);                      // in update()
stars.frame(7, 4, 2, frame);
c.batch(stars);                                    // in draw(): all of them, moved and tinted if asked
```

The Curves and Batches demo moves fifteen hundred every frame, at 60 frames a second on the original Xbox.

### Polygons, paths, meshes and masks

`polygon` fills up to 256 corners, either way round and concave too, as long as its sides don't cross; `polygonLine` is its
outline and `polyline` lines through points, both mitred where they turn and bevelled where that would be sharp. `ellipse` and
`ellipseLine` are circles stretched.

`mesh` draws triangles of a picture: a point and where in the picture it comes from (`uvs`, 0 to 1 across it) for each corner,
three indices to a triangle, or a fan from the first point without them. A colour for each point tints it, and with no picture it
is coloured triangles. A flag that waves, cloth, water, a picture wrapped round a shape.

A mask hides what is drawn outside a shape, or inside it:

```cpp
c.mask();                                         // what is drawn now marks the mask, and isn't seen
c.circle(spot.x, spot.y, 80, White);
c.text(font, "NEXGEN", 640, 300, White, AlignCenter);   // text and pictures mark their shapes, not their squares
c.masked();                                       // only what is inside it is seen; masked(false) for outside
c.image(scene, 0, 0, 1280, 720);
c.unmask();
```

Each `mask()` starts a new one. A mask doesn't last into or out of a picture being drawn into, or into the next frame. On every
GPU; the Paths and Masks demo has them all.

### Pictures to draw into

`Assets::picture(width, height)` makes a blank picture of its own. Between `c.beginPicture(picture)` and `c.endPicture()`,
everything drawn goes into it rather than onto the screen, 3D included; then it is drawn like any other picture:

```cpp
Texture@ map = Assets::picture(320, 320);

void draw(Canvas@ c)
{
    if (c.beginPicture(map, Color(0, 0, 0, 1)))     // cleared to a colour first, and its own pixels are the design
    {
        Space::camera(Vec3(0, 20, 0.01f), Vec3(0, 0, 0));
        Space::draw(c);                              // the world from above
        c.endPicture();
    }
    Space::camera(eye, look);
    Space::draw(c);
    c.image(map, c.width - 340, 20, 320, 320);       // a minimap
}
```

A minimap, a screen in a room, a mirror, or something drawn once and shown many times. Each has its own depth, so things
in space hide one another in it as on the screen, and with `Window::antialias` as `AntialiasMsaa` their edges are smoothed
in it too, on Windows, Linux and macOS. One is drawn into at a time; effects, bloom and grading are for the screen. Up to 2048 pixels a side, and 1024 on the original Xbox; the Pictures demo has one.

`c.drawOnPicture(picture)` is `beginPicture` over what the picture already has, not cleared: a trail, paint that builds up,
a map uncovered as it is seen. `Assets::readPicture(picture)` gives what is in it as `Pixels`, to look at, change, draw
elsewhere or save; not while it is being drawn into, and null on the Xbox 360, which can't read one back.

```cpp
if (c.drawOnPicture(trail))
{
    c.rect(0, 0, 320, 180, Color(0, 0, 0, 0.03f));  // what it had, a little darker each frame
    c.circle(x, y, 6, White);                        // and where the comet is now
    c.endPicture();
}
Pixels@ seen = Assets::readPicture(trail);           // now and then, not every frame: it waits for the GPU
```

The Surfaces demo paints a trail this way, reads back how much has been painted, and gives it to an effect.

### Pixels

`Pixels` is a picture a script reads and writes one pixel at a time: made blank, read from a file with `Assets::pixels`, or the
last frame shown with `App::screenshot()`. Its `texture` draws it, sent to the GPU again when a pixel has changed:

```cpp
Pixels@ board = Pixels(96, 54, Black);
board.set(10, 4, Yellow);
Color under = board.get(10, 4);
c.filter = FilterNearest;                          // sharp, drawn ten times as big
c.image(board.texture, 0, 0, 960, 540);

Pixels@ shot = App::screenshot();                  // in update(), not draw(); null on the Xbox 360
if (shot !is null) shot.save("saved:shot.png");    // a PNG with the saves; Assets::pixels("saved:shot.png") reads it
```

`paste` puts one on another, `copy` makes another, and `png()` is the PNG file in a string, to send. Up to 2048 a side. The Life
demo draws Conway's Life this way.

They can be changed as a whole, and drawn on, smoothly and by each colour's alpha:

```cpp
Pixels@ icon = photo.resized(64, 64);              // another, bigger or smaller
Pixels@ face = photo.part(40, 20, 128, 128);       // another, of a part of it
Pixels@ side = photo.turned(1);                    // another, a quarter clockwise; -1 the other way
photo.flip();                                      // left for right; flip(false), top for bottom
photo.blur(4);                                     // softened, about so many pixels each way
photo.rect(0, 0, 32, 8, Color(0, 0, 0, 0.5f));
photo.circle(16, 16, 6, Red);
photo.line(0, 0, 63, 63, Yellow, 2);
```

### Past a picture's edges, and at a slant

Where what is drawn asks for more of a picture than it has (`Canvas.mesh` with uvs past 0 to 1, a model, an effect), its
`wrap` says what is read there: `WrapRepeat` again and again, `WrapMirror` turned over each time so its edges always meet,
`WrapClamp` its edge pixels on and on, or `WrapUsual`, as each way of drawing has it (pictures stop at their edges, meshes
asked to repeat repeat). Its `anisotropy`, 1 to 16, keeps it sharp far off at a slant, a floor or a road, costing a little
more; 0 is as usual.

```cpp
Texture@ floor = Assets::texture("shared:picture/tiles.png");
floor.wrap = WrapRepeat;
floor.anisotropy = 8;
c.mesh(floor, corners, { Vec2(0, 0), Vec2(4, 0), Vec2(4, 4), Vec2(0, 4) });   // four times across and down
```

It is the picture's, for everyone who draws it, as pictures are shared. On every GPU; on the original Xbox, pictures drawn into
and ones changed often always stop at their edges.

### Sheets and atlases

A sheet is frames of one size in rows, drawn one at a time: `c.sprite(walk, 4, 3, frame, x, y, w, h)`, or a scene's `"sheet"`.
`cook picture sheet walk.png frames/` makes one of a folder of pictures, in the order of their names, and says its columns and
rows; `--trim` cuts away the space every frame leaves clear, so they stay lined up.

An atlas is pictures of any size packed into one, which draws many of them for the cost of one: `cook picture atlas
things.png pictures/` writes `things.png` and `things.json`, where each is. `engine:atlas.as` draws them by name:

```cpp
#include "engine:atlas.as"

Atlas things("asset:things.json");
things.draw(c, "coin", 100, 80);              // at its own size
things.draw(c, "coin", 100, 80, 64, 64);      // as big as asked
```

A picture trimmed as it was packed is drawn where it was in its picture. `c.imagePart` draws any part of a picture, given in its
own pixels, for those who keep their own lists.

`cook picture colours in.png out.png --colours 16 --dither` brings a picture down to so many colours, or with `--palette` to a
game's own; `scale --times 3` makes it bigger by whole pixels, sharp; `cut --frame 32x32` cuts a sheet back into frames. `icon --size 128` makes a square from the middle of a picture, smaller and smooth; as a `.bmp`
it is what the consoles' title image tools read (the engine's build does this with `NX_TITLE_ICON`).
Nexgen Cook's Pictures window does all of it, and draws on pictures pixel by pixel.

For a model's materials, `cook picture normals stones.png stones-normals.png --strength 3` makes a normal map, as glTF's, from
how bright a picture is as how high (`--invert` if dark is high), and `cook picture occlusion` a map of how much light
reaches it, darker where it is lower than around it. Both read round the picture's edges, so ones that repeat still meet.

## Scenes

`Canvas` draws whatever you tell it to each frame. For things that move, collide and come and go, let the engine keep them:

```cpp
Entity@ rock = Scene::spawn(Vec2(640, 100));
rock.image(texture);
rock.circle(30, 1);              // a collider in group 1
rock.velocity = Vec2(0, 80);

void draw(Canvas@ c)
{
    c.design(1280, 720);
    Scene::draw(c);
}
```

A handle is always safe: once an entity has been destroyed its `alive` is false, and nothing done to it has any effect. One can be
attached to another and moves with it. A behaviour is a script on an entity:

```cpp
class Rock : Behaviour
{
    int health = 3;
    void update(float dt) { entity.rotation += 40 * dt; }
    void onHit(Entity@ other)
    {
        other.destroy();
        if (--health == 0) entity.destroy();
    }
}

rock.add(Rock());
```

`onHit` is called when its collider begins to touch one in a group that it `hits`.

### Scene files

What things are like is better kept in a file. `Scene::load("asset:scene.json")` reads one:

```json
{
  "groups": ["player", "rock", "shot"],
  "particles": {
    "dust": { "life": [0.3, 0.8], "speed": [20, 120], "size": [20, 4], "color": "#c0a080", "blend": "alpha" }
  },
  "prefabs": {
    "rock": { "image": "asset:rock.png", "circle": 30, "group": "rock", "hits": ["shot"], "spin": 40, "behaviour": "Rock" },
    "boulder": { "base": "rock", "scale": 3 }
  },
  "entities": [ { "prefab": "boulder", "position": [300, 200] } ]
}
```

and then `Scene::spawn("rock", position)` makes one. A name that means nothing is an error with its line. Files are reloaded with
`--dev`, like scripts.

| In a prefab | What it does |
|---|---|
| `name`, `position`, `rotation`, `scale`, `layer`, `hidden` | Where it is. A position is from its parent |
| `image`, `size`, `sheet`, `frame`, `flip` | Looks like an image; a sheet is `[columns, rows]` |
| `rect`, `disc`, `text` with `font` and `fontSize` | Looks like a shape or some text |
| `color`, `blend` | `"#rrggbb"`, `"#rrggbbaa"` or `[r, g, b, a]`; `alpha`, `add`, `none`, `multiply`, `screen`, `subtract`, `lighten`, `darken` or `premultiplied`, as Canvas has them |
| `play`, `loop` | Frames: `[first, last, a second]` |
| `velocity`, `spin`, `drag`, `gravity`, `bounce`, `solid` | How it moves |
| `mass`, `friction` | Makes it a rigid body |
| `circle`, `box`, `group`, `hits`, `wall` | Its collider |
| `lifetime` | Seconds until it is destroyed |
| `emitter`, `rate`, `burst` | Particles: steadily, and at once |
| `behaviour` | A class in the script, or two |
| `base`, `children` | Start from another prefab; parts that move with it |

### Maps

A map is rows of letters, and a legend says what each is: a tile's number, or a prefab to spawn there.

```json
"map": {
  "tile": 32, "solid": [1], "platforms": [2],
  "colors": { "1": "#5b3a24", "2": "#a8763e" },
  "legend": { "#": 1, "=": 2, "o": "coin", "H": "hero" },
  "rows": [
    "      o   ",
    "     ===  ",
    " H        ",
    "##########"
  ]
}
```

With `"image"` and `"sheet"` it is drawn from a picture instead of colours.

A tile can be a terrain, which joins up with its neighbours: with `"terrains": { "2": 1 }`, tile 2 is drawn with one of 16
frames of the sheet from frame 1, chosen by which of its sides meet more tile 2: up 1, right 2, down 4 and left 8, added up. So
water gets its shores, and a path its bends, wherever they are painted, and `Scene::setTile` joins them up again as it goes.
Past the map's edge counts as more of it. A map drawn only in colours edges its terrains instead, lit along the top and
shadowed along the bottom, with rounded outer corners. `Scene::terrain(tile, firstFrame)` does the same from a script, and the
Tiles demo has both, to paint on.

`Scene::path(from, to, way)` finds a way round the solid tiles: the corners of it, as straight as it can be, ending where it was
asked to go. It goes diagonally too, but never across a corner, unless it is told to keep to straight steps. `Scene::blocked`
says whether a solid tile is at a place.

### Lights

`Scene::ambient` is the light everywhere: white, as it starts, is no lighting at all, and anything darker turns it on. Then an
entity's `light(colour, radius)` lights what is round it, fading to nothing at the edge, and solid tiles cast shadows from it, as
does any collider made an `occluder`:

```cpp
Scene::ambient = Color(0.07f, 0.07f, 0.13f);       // night
hero.light(Color(1, 0.85f, 0.6f), 260);            // a lantern that goes where it does
crate.box(44, 44);
crate.occluder = true;                             // its shadow moves with it
Scene::lightLayer = 5;                             // layers above 5 are drawn after the light, bright: flames, sparks
```

Lights add up, and are multiplied over what is drawn, so a red light on blue shows dark. `light(colour, 0)` puts one out. The
Lights demo has torches that flicker, crystals of colour, and crates and a pillar that cast moving shadows. `BlendMultiply` is
there for drawing of your own, too.

### Physics

There are two kinds. A **solid** body is stopped by walls and tiles and never turns: use it for characters, with `onGround`,
`onWall` and `onCeiling`. A body with **mass** is rigid: it pushes, stacks, bounces and turns. `Scene::join` pins two together, for
chains, hinges and wheels.

A collider is a `circle`, a `box`, a convex `polygon` of up to 8 corners (made convex if it isn't), or a `chain`: lines through
up to 256 points that never move, for ground with hills and slopes, hit from either side. Characters stand on a chain's gentle
parts, walk up and down them, and are stopped by its steep ones; to them a polygon is the box around it. A wall with `oneWay` is
solid only from above: what is under it jumps up through it and lands on it, characters and rigid bodies alike.

Joints hold rigid bodies together, or to the scene where the second is null. Bodies joined together pass through each other:

```cpp
Scene::hinge(wheel, car, wheel.position);                  // turns freely
Scene::hinge(door, null, hingePlace, -80, 80);             // between two angles, in degrees
Scene::motor(wheel, 700, 4e4f);                            // driven: degrees a second, and how strongly
Scene::weld(a, b, between);                                // as one
Scene::rope(lamp, null, lamp.position, hook, 120);         // no further apart than a length
Scene::spring(bob, null, bob.position, hook, 2, 0.2f);     // bounces twice a second, settling slowly
Scene::slider(lift, null, lift.position, Vec2(0, 1), -200, 0);   // along a line, between two places
Scene::drag(rock, mouse);                                  // pulled softly, as a hand would; dragTo moves it on
Scene::wheel(wheel, buggy, Vec2(0, 1), 4, 0.7f);           // turns freely, sprung up and down: four bounces a second
Scene::pulley(lift, weight, top1, top2, lift.position, weight.position);   // over two fixed places: one up, one down
Scene::gear(big, small, 2);                                // small turns twice as far, the other way
Scene::friction(puck, null, 1);                            // the ground seen from above: slows it, as hard as its weight
Scene::follow(cart, balloon, 3);                           // pushed to where it is now from cart, wherever cart goes
Scene::unjoin(rock);                                       // every joint it is in
```

`Scene::motor` drives wheels as it does hinges. `followTarget` says where from the first the second is pushed to now.

`Scene::contact(a, b, at, normal, impulse)` says whether two touched in the last step, where, which way and how hard: for a knock
as loud as the hit, or sparks where it was. The Contraptions demo has a car on hills, a lamp on a spring, a weight on a rope,
a block on a rail, a door, and platforms that balls come up through; the Machines demo a buggy on sprung wheels that a balloon
follows, a lift on a pulley that rocks weigh down, and a train of gears.

### Soft bodies on the plane

`softBall(radius, mass, stiffness, pressure, points)`, `softBox(w, h, ...)` and `softOutline(outline, mass, stiffness,
pressure, spacing)` make an entity soft: a skin of points round it, 6 to 128, held together by springs, kept as full as it
was made (times `pressure`, which blows it up past 1) and pulled back toward its own shape as it turns. It falls, squashes
as it lands, wobbles and settles, kept out of walls, chains, solid tiles and rigid bodies, and out of other soft bodies, so
they pile up. What it hits it pushes, as hard as it hit, and it soaks up a blow more than it gives it back: a jelly thrown
at a tower of crates knocks it down; a crate dropped on a cushion sinks in and stays. `stiffness` runs from 0 to 1: about
0.1 a water balloon, 0.4 a jelly, 0.9 a rubber ball. `softOutline` takes any shape, its corners as points or, with a
`spacing`, as many points as fit evenly round it.

Its entity is moved to its middle and turned as it turns, and `velocity` is how all of it goes: setting it throws it, and
setting `position` moves all of it there. Its look is drawn over its skin and bent with it: a colour fills it, and a
picture is laid over the shape it was made in, at the picture's size. `softPoints()` gives where the skin is, to draw it
some other way or splat where it touched; `softPush(motion)` adds to how all of it moves, and `softPoke(place, motion,
reach)` to how its skin moves near a place. `Scene::contact` counts what its skin pressed on.

```cpp
Entity@ blob = Scene::spawn(Vec2(400, 100));
blob.disc(1, Color(0.3f, 0.8f, 0.4f));
blob.softBall(40, 1, 0.3f);
blob.velocity = Vec2(600, -200);                           // thrown
```

Every soft body together is worked out on the CPU in 8 small steps a frame (4 on the original Xbox), up to 4096 points
in a scene. The **Squish** demo has blobs from wobbly to firm, a soft box, a pudding with a face laid over it, and a tower
of crates for one to be thrown at.

### What goes through what

A body's `passes` says which groups' colliders it goes through, a bit for each group, and they go through it: a grate in
group 1 stops the big turds and lets those with `passes = 2` fall through it, and droplets in group 2 with `passes = 4`
don't pile on each other. It works for rigid and soft bodies; a soft body is in its collider's group if it has one, and
in 0 if not. 0, as everything starts, goes through nothing.

```cpp
grate.box(300, 12, 1);                                     // in group 1
grate.wall = true;
nugget.passes = 1 << 1;                                    // falls through group 1
```

### Slow motion and hit-stop

`Scene::timeScale` is how fast the scene runs: 1 as it starts, 0.25 slow motion, 0 stopped. Bodies, soft bodies,
particles, animation and entities' own `update()` all take the scaled time, while the screen's `update()` still has real
time, for its own timers and menus. `Scene::slow(seconds, scale)` runs it at a scale for a while, counted in real seconds,
then goes back: a few hundredths of a second stopped as a big hit lands make it land hard, and a second of slow motion as
the last enemy falls makes a moment of it. `Scene::slowing` is how long is left.

```cpp
if (hit > 1500) Scene::slow(0.06f);                        // stops for a moment
if (enemiesLeft == 0) Scene::slow(1.2f, 0.25f);            // the last one, in slow motion
```

## Three dimensions

The same entities can be in space: x right, y up, z towards you, in metres. `Space::spawn` puts one there, and behaviours, parents,
groups, `onHit` and `lifetime` work as they do on the plane.

```cpp
Model@ robot = Assets::model("shared:model/robot.glb");
Entity@ hero;

void onEnter()
{
    Space::ground(0);
    Space::sky(Color(0.2f, 0.45f, 0.85f), Color(0.7f, 0.85f, 0.95f));
    @hero = Space::spawn(Vec3(0, 0, 0));
    hero.model(robot);
    hero.animate("idle");
}

void update(float dt)
{
    Space::camera(hero.place + Vec3(0, 3, 6), hero.place + Vec3(0, 1, 0));
}

void draw(Canvas@ c)
{
    c.designHeight(720);
    Space::draw(c);                        // all of the screen, or part of it
    c.text(font, "In front of it", 40, 40);
}
```

`Space::orthographic = 18` sees 18 metres from top to bottom with nothing smaller for being farther: isometric and strategy
views, maps. `Space::roll` banks the camera, for a plane or a car leaning into a bend. `Space::rayFrom` and `Space::ray`
together pick, whichever the camera is.

`#include "engine:camera.as"` brings in `CameraRig`, a camera that moves itself as most 3D games need: round a place
(`CameraOrbit`), behind an entity and out of walls (`CameraThirdPerson`), at its eyes (`CameraFirstPerson`) or flying
(`CameraFree`). It turns with the mouse and the right stick, and `flatForward` and `flatRight` say which way to move what walks.
The Cameras demo has each.

```cpp
CameraRig cam(CameraThirdPerson);
@cam.follow = hero;
...
cam.update(dt);                                          // each update: Space's camera goes where it says
hero.place += cam.flatRight() * Input::move.x * dt * 4;
```

To see what a script is doing, `Space::debugLine`, `debugRay`, `debugBox`, `debugSphere` and `debugGrid` draw lines in space
until it asks for others in a later update: where something aims, what it can reach, what it hit.

A `Quat` is a turn in space, as `Entity.orientation` is: `Quat(axis, degrees)`, `a * b` for one turn within another,
`slerp` to turn smoothly from one to another, `lookRotation(direction)` to face along one, and `q * v` to turn a direction.
Angles are easier to say; turns put together are better as quats.

| To look like | Use |
|---|---|
| A model | `model`, and `animate("walk")` to play one of its animations, changing smoothly from the last |
| A simple shape | `shape(SolidBox, Red)`: a box, ball, cylinder, cone, ring, capsule or sheet |
| A mesh of your own | `mesh`, with a `Mesh` built from boxes, balls and triangles |
| A soft light | `glow`. `light` is what lights other things all round, `spotlight` what is ahead of it, `panelLight` a softbox: the eight strongest reach each thing, four on the Xboxes |

A model is a glTF (`.glb` or `.gltf`), FBX, OBJ, STL or PLY file, with up to 128 bones and 65536 vertices, and the files it names in its
own folder. Anything but a `.glb` is turned into one as it loads; the cook tool does it beforehand, and has to for an FBX on the
original Xbox. FBX and glTF bring bones, animations and blend shapes; OBJ brings materials and pictures; STL and PLY are shapes. `cook model info` says
what the engine makes of one: its parts and how each is lit, its shapes, its animations and what may not work. The engine makes two simpler versions as it loads,
and draws those when it is small on the screen. What can't be seen isn't drawn.

`Space::sun`, `ambient`, `sky`, `fog` and `shadows` set the scene. Shadows are the shape of what casts them, on the original Xbox too,
where the land casts none.

### Materials

A model is lit as its glTF materials say, physically: its colour, how metal and how rough it is, and its maps of normals, of
metal and roughness, of light of its own, and of how much light reaches it. A polished metal shows the sky, its picture
(`Space::skyPicture`) or its colours, blurred the rougher it is; a plastic shows a little of it at a slant. The sun and the
lights near it make highlights that spread as it roughens. Shapes and meshes of your own are lit as `shine` and `glowing` say.

A material whose name begins with `skin` is lit as skin: light goes in and comes out further round, red furthest, so
the edge between lit and dark is soft and warm rather than a plastic's sharp line. Its highlight is as any other's.
Where `Space::depthEffects`, `Space::skinScatter` spreads its light a little further, across it after it is drawn, red
furthest: a few millimetres on the skin, not across an edge or onto what isn't skin. The skin's own freckles and pores
stay, and its colour bleeds, warm into its shadows. The **Face** screen's head is so lit.

A material whose name begins with `eye` is lit as an eye. Its iris lies deeper than its clear front, so it shifts as
you look from the side. Its wet front bulges over the iris and catches each light as a small bright spot, and the
sky too. Its lids shade it away from the iris, most from above. The material's glTF extras say where the iris is in
its picture, as its middle and its radius, from 0 to 1 across the picture: `"extras": {"iris": [0.263, 0.932, 0.017]}`.
The **Face** finishes hers as eyes are: a thin film of tears along each lower lid where it meets the eye, a strip of
glassy, see-through stuff that moves with her lids, and the pink, wet corners inside them, both made by `make_models.py`.

A material whose name begins with `hair` is lit as hair, its strands running down its picture. Light comes round it,
and its strands shine where the light falls across them (Kajiya and Kay's way). The shine is white, and a second one
further down the strands takes the hair's own colour. Hair painted on a skin picture can be lit so too: give the
skin material `"extras": {"hair": "red"}`. The red of its metal and roughness map, which glTF leaves unused, then says
how much of it is hair at each pixel. The **Face** screen's eyes, hair cards and painted hair are so lit.

Skin can wrinkle as its model's shapes are made: lines across the forehead as the brows lift, creases between them in a
frown, and lines at the eyes' corners in a squint or a smile. Paint how deep the grooves are, in three areas, in the
green, blue and alpha of the skin's occlusion map; glTF reads only its red, so keep the red as it was (white if
nothing is shaded). Then name in the material's extras the shapes that deepen each area, up to six each:
`"extras": {"wrinkles": [["browInnerUp"], ["browDown_L", "browDown_R"], ["eyeSquint_L", "eyeSquint_R"]]}`. Each area
is as deep as the most made of its shapes, whether its animations or `morph` make them. Its grooves bend
the light as a bump would, and are darker inside. The **Face** screen's head wrinkles so.

It is on Windows, Linux, macOS and the Xbox 360. The original Xbox has no shaders for it, nor room for the maps: its models
are lit as before, and a part with light of its own glows. The **Materials** showcase has plastics and metals from polished
to rough, and each of the maps.

### Lights and shadows

`light(color, range)` lights all round, out to so many metres; `spotlight(color, range, angle, softness)` lights a cone
the way the entity faces, so many degrees across, its edge soft over so much of that: a torch, a stage light, a car's
lamps. Turn it to aim it:

```cpp
Entity@ lamp = Space::spawn(Vec3(0, 9, 8));
lamp.spotlight(White, 26, 32, 0.35f, true);           // with shadows
lamp.orientation = lookRotation(target - lamp.place);
Space::spawn(Vec3(0, 1.6f, 0)).light(Color(1, 0.75f, 0.4f), 12, true);   // a lantern, its shadows every way
```

Each thing is lit by the eight strongest lights that reach it, four on the Xboxes. `Space::shadows(strength, distance)`
gives the sun's shadows round what the camera is looking at; on Windows, Linux and macOS a second, sharper map covers
what is nearest the camera, and the nearest spotlight asked for them casts shadows too, as does the nearest light all
round: it sees six ways, as the faces of a cube, each drawn at half the size of the others. On UWP too. Spotlights are on
every GPU, the original Xbox's own lights among them. The **Spotlights** showcase has them sweeping a stage, a lantern
wandering among the dancers with its shadows falling every way, and by day the sun's shadows.

A view takes the 16 lights nearest the camera. For more, set `Space::manyLights`: up to 128 in a view, the view cut into
parts (16 across, 9 down and 24 deep, thinner nearer), and each pixel lit by as many as 32 of the lights that reach its
part, rather than each thing by its eight strongest. More lights can cast shadows too: `Space::moreShadows` is how many
more, besides the nearest spotlight and light all round, each drawn in tiles of a map of their own, a spotlight in one and
a light all round in six, sixteen tiles in all. Both are off at first, and need Direct3D 11 or 12, Vulkan, Metal or
OpenGL; elsewhere things are lit as before.

```cpp
Space::manyLights = true;    // a hundred fireflies, each lighting what it passes
Space::moreShadows = 6;      // four more spotlights and two lanterns with shadows of their own
```

The **Many lights** showcase has a hundred little lights drifting over a square of columns and dancers, four spotlights
sweeping it and two lanterns wandering, all casting shadows; Accept and Alternate turn each off to compare.

`panelLight(color, width, height, range)` makes it a panel of light, so many metres across the entity and up it, shining
the way it faces: a softbox, a window, a lit sign. What is lit physically sees all of it, softly lit by as much of it as
it can see and with a highlight as wide as the panel, rather than a pinpoint; its colour is how bright it is a metre
away, brighter nearer. It casts no shadows, so it suits fill light beside a spotlight that does. On the Xbox 360 it is lit
from its middle, and where things aren't lit physically, the original Xbox among them, it is a spotlight of half all round.
The **Face** has one, as fill on the side of her face the key light doesn't reach:

```cpp
Entity@ fill = Space::spawn(Vec3(-0.75f, 0.15f, 0.85f));
fill.face(Vec3(0.75f, -0.15f, -0.85f));
fill.panelLight(Color(0.5f, 0.5f, 0.53f), 0.6f, 0.9f, 4);
```

### Copies

One entity can be drawn at thousands of places, each placed, turned, sized and tinted from where it is:

```cpp
Entity@ rocks = Space::spawn(Vec3(0, 0, 0));
rocks.model(Assets::model("shared:model/rock.glb"));
for (int i = 0; i < 2000; i++)
{
    rocks.addCopy(Vec3(random(-100, 100), 0, random(-100, 100)), Quat(Vec3(0, 1, 0), random(0, 360)), Vec3(1, 1, 1) * random(0.5f, 1.5f));
}
rocks.setCopy(0, Vec3(0, 0, 4));   // moved; clearCopies() for none, and it is drawn once again where it is
```

Once it has a copy, it is drawn at each of its copies instead of once, with everything else of its look: its model, its
picture, its effect, its shadow. Those out of view are left out. They are far cheaper than an entity each, and on Windows, Linux and macOS each
entity's copies are drawn all at once (`Space::copiesAtOnce`); on the Xboxes one after another. They don't collide: give a
few entities of their own colliders where things must stop. The **Copies** showcase is a wood of them.

They are kept in cells of the ground, so a cell out of view is passed over whole, and shadows leave out those beyond where
they fall: on a desktop GPU 100,000 trees draw in about 7 ms a frame, 200,000 in about 20. Up to 65,536 to an entity; a forest is a few
entities. `Space::copyDetail = true` gives each copy a level of detail of its own, as an entity of its own has, and leaves
out those too small to see; off at first, so every copy is drawn as its entity is.

### Mixing animations

`animate` plays one animation at a time. A model can do more:

```cpp
robot.animateBlend(array<string> = { "idle", "walk", "run" }, array<float> = { 0, 1.5f, 4 });  // each at a point
robot.blendBy = speed;                                            // between two points, some of each, in step
robot.animateLayer("wave", "chest");                              // over the top half, on top of the rest
robot.stopLayer();
robot.rootMotion = true;                                          // the animation moves it, so its feet don't slide
robot.lookAt("head", ball.place);                                 // the head turns toward a place, up to 75 degrees
robot.lookAway();
```

- **Blends** mix animations by a number, usually speed: idle at 0, walk at 1.5 metres a second, run at 4. Between two points the
  robot is some of each, and both are kept at the same point of their steps, so the feet don't stumble. `animate` changes back.
  Given `Vec2` points they are on a plane, mixed by `blendAt`: speed sideways and ahead, as idle at (0, 0), walk at (0, 1.5),
  backing off at (0, -1.5) and stepping left and right at (-1.5, 0) and (1.5, 0), so one facing a foe walks round it. Asking for
  other animations changes from the blend there was over some seconds; asking for the same ones only moves their points.
- **A layer** plays an animation over one bone and every bone that hangs from it: waving with `"chest"` while the legs keep
  walking. It comes in and goes over a quarter of a second; `layerPlayed` says when one that doesn't loop has finished.
- **Root motion** moves the whole thing as far as the animation carries its highest moving bone along the ground, which way it faces,
  so a stride made in a modelling program covers exactly the ground its feet do. A walker so moved still stops at walls.
- **Looking** turns a bone after the animation, smoothly, and can be asked every update as the place moves.

The Moves demo has one of each, and the robot's "stride" is a walk that goes forward, for root motion.

`robot.animationTime` is how many seconds into its one animation it is, and setting it goes there at once: with
`animationSpeed = 0` it stays, to scrub through an animation or pose it by hand. `robot.animationLength`, and the model's
`animationLength("wave")`, say how long one lasts.
`robot.animationPhase` is how far through it is, 0 to 1, and of a blend how far through its steps: a foot comes down at the
same phase whatever the speed. Setting it goes there at once, in a blend too, to scrub through one.

`robot.reach("hand.r", place)` bends a limb's two bones, over whatever it plays, so that its end touches a place: a hand on a lever,
a foot on a step. Up to four at once; amount 0 lets one go. In the Moves demo, Fire makes the robots reach for the drone.

For more than a few animations, `#include "engine:states.as"` brings in `AnimationStates`: states, each an animation, and links
between them, with how long each change takes and whether it waits for the first to finish. `travel` goes the shortest way along
the links, playing each state between, and a state that doesn't loop can say what comes after it:

```cpp
AnimationStates moves(robot);
moves.add("idle");
moves.add("walk");
moves.add("leap", "jump", false, "idle");    // jumps once, then idles
moves.link("idle", "walk", 0.2f, true);      // both ways
moves.link("walk", "leap", 0.1f);
moves.start("idle");
// each update:
moves.update(dt);
moves.travel(jumping ? "leap" : speed > 0.1f ? "walk" : "idle");
```

Or the graph goes by itself, from values the game sets each update. A link given conditions goes when they all hold, from its
state or, from `"*"`, from any; a trigger stays set until a change uses it. A blend state follows its values, on a line or a
plane, and marks at phases of a state are heard as they are passed, each update or by a callback:

```cpp
moves.addBlend("move", array<string> = { "idle", "walk", "run", "back", "left", "right" },
               array<Vec2> = { Vec2(0, 0), Vec2(0, 1.5f), Vec2(0, 4), Vec2(0, -1.5f), Vec2(-1.5f, 0), Vec2(1.5f, 0) }, "side", "ahead");
moves.add("jump", "jump", false, "move");
moves.add("wave", "wave", false, "move");
moves.link("*", "jump", 0.1f).when("jump");                           // from anywhere, when asked
moves.link("move", "wave", 0.3f).when("wave").when("speed", "<", 0.4f);   // only standing
moves.mark("move", 0.25f, "step");                                     // a foot down
moves.mark("move", 0.75f, "step");
// each update:
moves.set("side", sideways);  moves.set("ahead", forwards);  moves.set("speed", speed);
if (Input::pressed("accept")) moves.trigger("jump");
moves.update(dt);
if (moves.happened("step")) footstep.play();
```

Conditions compare a value with `>`, `<`, `>=`, `<=`, `==` or `!=`; `when("grounded")` and `whenNot("grounded")` are true and
false. `@moves.heard = AnimationHeard(this.onMark)` is told each mark with its state. The Animation graph demo walks a robot round
a drone like this, its steps heard, and the robot model has "back", "left" and "right" for it.

A graph can be kept as a file: `moves.text()` is its JSON (states, blends, marks, links and their conditions, and where each
box sits), `moves.read(text)` builds it again from that, and `moves.load("asset:robot-moves.json")` from a file. `start()` with
no name goes to the state it starts in. The **Animation editor** showcase makes one by hand: choose a model (yours too, dropped
on the window), add states and blends, drag a blend's points and the graph's boxes, link them with conditions, scrub the
timeline and put marks on it, then run the graph with the stick and buttons and save it as `own:` JSON for your game to load.
`nexgen --screen animator -- mine.glb mine-moves.json` opens your own files from the start.

### Moves from another model

A model can take another's animations, fitted to its own bones: retargeting. `mine.borrow(theirs)` bakes each of
`theirs`'s animations onto `mine`, and then any entity with `mine` plays them by name. Bones are matched by name, the
same name or the same part of a body: "mixamorig:LeftForeArm", "Bip01 L Forearm", "forearm.L" and "lowerarm_l" are all
the left forearm, and a rig with one bone down each leg has it as the upper leg. Each bone of `mine` turns as much as its
match turns from how it stands at rest, whatever way its own axes point, so both should rest the same way, both in a T
or both arms down; the hips' steps are scaled by how high the hips are. Bones a rig calls something else can be paired
by hand, as "ours=theirs".

```cpp
Model@ wood = Assets::model("shared:model/mannequin.glb");     // Mixamo's names, no animations of its own
Model@ robot = Assets::model("shared:model/robot.glb");
// once both are ready:
wood.borrow(robot);                                             // all ten, by their names
wood.borrow(robot, "wave", "robot-");                           // one, as "robot-wave"
wood.borrow(robot, "", "", array<string> = { "mixamorig:LeftForeArm=hand.l" });
```

It returns how many it added, 0 if too few bones match. They are the model's from then on, for everyone who shows it.
The **Borrowed moves** showcase has the mannequin play the robot's beside it; drop a model of your own on it to give
it them too.

### Cutscenes

`#include "engine:cutscene.as"` brings in `Cutscene`: keys on a timeline for where the camera is and looks, where actors
stand and face and what they play, words under the picture, sounds, fades, black bars, and marks the game hears. The
camera and actors go smoothly through their keys, a curve through all of them, or each key says it eases in, goes in a
line or cuts. `seek(time)` goes to any moment, the actors' animations too, as a timeline is scrubbed; `skip()` to the end.

```cpp
Cutscene scene;
scene.actor("Robo", robot);
scene.fade(0, 0, Color(0, 0, 0, 1));                             // from black
scene.fade(0.2f, 1.2f, Color(0, 0, 0, 0));
scene.bars(0, 1, 1);
scene.camera(0, Vec3(-7, 2.4f, 7), Vec3(-3.5f, 1, 0), 50);
scene.camera(3.4f, Vec3(2.7f, 1.75f, 1.5f), Vec3(-1.2f, 1.25f, 0), 38, "cut");
scene.move(0, "Robo", Vec3(-5, 0, 1.6f), 70);
scene.move(3, "Robo", Vec3(-1.2f, 0, 0), 90, "ease");
scene.animate(0, "Robo", "walk");
scene.animate(3.5f, "Robo", "wave", false);
scene.say(3.5f, 2.4f, "Robo", "Hello! Nice joints.");
scene.sound(3.5f, "shared:sound/bell.wav");
scene.mark(9, "dance");                                          // scene.happened("dance"), or @scene.heard
scene.play();
// each update: scene.update(dt);   in draw, after Space::draw: scene.draw(c, font);
```

While it plays it sets Space's camera. It keeps as JSON, `text()`, `read(text)` and `load(name)`, its actors by name.
The **Cutscene** showcase is a short scene of the robot and the mannequin, with its timeline shown under it to scrub.

### Morph targets

A glTF or FBX model can carry shapes of itself, morph targets or blend shapes: a smile, a blink, a squash. Each vertex is
pulled toward each shape by its weight, before the bones move it, so a face can talk while its head is carried by an
animation. Its animations can set the weights over time, as they move bones, and they are mixed as bones are: changes,
blends and layers (a layer sets only the shapes its animation moves).

```cpp
for (uint i = 0; i < head.morphs; i++)
    print(head.morphName(i));                   // "jawOpen", "eyeBlink_L", ...
head.morph("jawOpen", 0.6f);                   // held there, over whatever its animations do
float open = head.morph("jawOpen");            // what it is now
head.unmorph("jawOpen");                       // back to the animations; unmorph() lets all go
```

Only the vertices a shape moves are kept, whether the file has every vertex or only those (sparse). It works on every
GPU, the original Xbox too, as bending does: on the CPU, for each model near enough to see. Shapes named as capture
apps name them (ARKit's 52) drive any face the same way. The **Morphs** screen mixes a blob's shapes by hand and plays
its own animation of weights; the **Face** screen has a head with all 52, Female_Adult_07 of Microsoft's
[Rocketbox](https://github.com/microsoft/Microsoft-Rocketbox) people (MIT), who blinks, glances, follows the pointer,
plays expressions from her file, wears a mood you mix and talks with what the microphone hears.

A face recorded with Live Link Face on an iPhone is a CSV of those 52 over time; `cook model face face.glb take.csv`
makes it an animation of the model's shapes, named for the take, to play as any other (Nexgen Cook's Model window does it too).

### Tessellation

Where the GPU has a tessellation stage, a model can be cut into more triangles as it is drawn: many near the eye, none
far off, so a close look costs more only where it is close. Cut finely, a few flat faces can be bulged round between
their corners' directions, and a height map can push them out, which makes stones stand up out of a street, not just
look as if they do.

```cpp
if (space.tessellates)
{
    street.tessellate(32, cobblesHeight, 0.1f);   // up to 32 pieces an edge, pushed out up to 10 cm at white
    ball.tessellate(16, null, 0, 1);               // no heights: just rounded between its corners
}
street.tessellate(0);                              // back to as it was made
```

The cut goes from `most` pieces an edge nearer than `near` metres down to none at `far`. The height map's red pushes
outward only, so it never sinks below its shadow, which is cast as the model was made. Where there is no tessellation
stage the model is drawn as it is, so the call is safe everywhere. It works on Direct3D 11 and 12, Vulkan (where the GPU has `tessellationShader`), OpenGL 4 (Linux, and macOS's 4.1), Metal and the Xbox 360, whose own tessellator (Xenos's) cuts a whole draw evenly, as finely as its nearest point needs, up to 15 pieces an edge; not on WebGL or the original Xbox. Metal has no stage that chooses how finely each triangle is cut, so there the CPU works it out from the mesh as it is drawn. The **Tessellation**
screen has a cobbled street and a ball with six sides; Alternate shows the lines and Left and Right change how finely
it is cut.

### Ragdolls

`ragdoll(true)` makes a model go limp. It gets a body for each bone that moves some of its skin, sized from that skin and pinned
where the bones meet, and each swings no more than about 57 degrees from how it sits on the one above. It falls from the pose it
was in, carried on as it was moving, plus whatever push you give it:

```cpp
robot.ragdoll(true, away * 4 + Vec3(0, 2, 0));   // knocked over
robot.push(blow, hitPlace);                      // limp, a blow moves the limb nearest the place
robot.ragdoll(false);                            // gets up where it lies, into what it plays, over 0.6 seconds
```

While it is limp its own collider isn't there, what hits one of its limbs (a ray, say) hits it, and its `place` follows where it lies.
The robot has a dozen bodies; a few robots at once suit the original Xbox. The Topple demo knocks robots off a ledge.

### Holding things, and joints

`attach(parent)` makes one thing move with another. `attach(parent, "hand.r")` makes it move with one of the parent's bones instead,
through every animation: a sword in a hand, a hat on a head, a light held up. `bones` and `bone(i)` list a model's.

Bodies with mass can be joined, to each other or, with `null`, to the world, at places in the world:

```cpp
Space::join(link, above, top);                                   // pinned, free to turn: chains
Space::hinge(door, null, Vec3(0, 1, 0), Vec3(0, 1, 0));          // turning about an axis: doors, lids, wheels
Space::rope(seat, null, Vec3(5, 1.3f, 0), Vec3(5, 6, 0));        // no further apart than now: it pulls, never pushes
Space::spring(weight, null, Vec3(3, 3, 0), Vec3(3, 6, 0), 40, 1, 2);  // stiffness, damping and length
```

A joint goes when either thing does, or with `Space::unjoin`. The Tumble demo's *Swings* has one of each.

Joints can be held within limits, as a door stops against a wall or a neck turns only so far:

```cpp
Space::hinge(door, null, Vec3(0, 1, 0), Vec3(0, 1, 0), 0, 100);   // opens one way, to 100 degrees
Space::join(head, neck, at, 40);                                    // swings no more than 40 degrees from how it hangs now
```

A ray can slip past what something thick would hit. `Space::sphereCast` moves a ball along a line instead, and says where its
middle is when it first touches, and which way that faces; `Space::spherePick` says what it touched. For a character's way ahead,
a thrown thing, or a camera kept out of walls:

```cpp
Vec3 at, normal;
if (Space::sphereCast(target, wanted, 0.3f, at, normal))
    camera = at;                    // as near as it can be without going into the wall
```

### Cloth

`cloth(columns, rows, width, height, pins, weight)` makes an entity a sheet of cloth, hanging down from where it is across
its own x: points kept so far from those beside them, falling, blown by `Space::wind` as they face it, and kept out of
whatever has a collider and of the ground, its points and the middle of each square, pushing what moves as they go. `pins` holds its `"top"` edge (a
curtain), its `"left"` (a flag), its `"corners"`, or `"none"` of it (a sheet thrown over something). Moving the entity moves
what is pinned to it; `pinCloth(column, row, other)` holds a point to something else, a hand or a cart, and `unpinCloth`
lets it go. weight is kilograms a square metre: the lighter, the more the wind moves it.

```cpp
Entity@ flag = Space::spawn(Vec3(1.5f, 6, 0));
flag.cloth(24, 15, 3, 1.9f, "left", 0.2f);
flag.skin(Assets::texture("flag.png"));
```

It is worked out on the CPU, a few hundred points to a thousand or so in a scene, the original Xbox included, where it
is made right fewer times a step. The **Cloth** showcase has a flag, a sheet dropped over a ball and a box, and a curtain
that balls are thrown at.

### Soft bodies

`softBody(shape, size, mass, stiffness, pressure, detail)` makes an entity soft: a `"ball"` or a `"box"` so many metres
across each way, its skin a net of points held together by springs, kept as full as it was made (times `pressure`, which
blows it up past 1) and pulled back toward its own shape as it turns. It falls, squashes, wobbles and settles, kept out of
whatever has a collider, of the land and of other soft things, so that soft things pile up. What moves pushes into it and
is pushed back: a ball dropped on a jelly dents it and rests on it or bounces off. `stiffness` runs from 0 to 1: about
0.1 a water balloon, 0.3 a jelly, 0.9 a rubber ball. `detail` is squares along each edge, 2 to 12; 6 is plenty for most.

It moves and turns its entity as it goes, so `place` is where it is now, and setting `place` or `angles` moves the whole of
it there. `softPush(motion)` adds to how all of it moves, a jump or a throw; `softPoke(place, motion, reach)` to how its
skin moves near a place, a finger or a blow.

```cpp
Entity@ jelly = Space::spawn(Vec3(0, 1, 0));
jelly.shape(SolidBox, Color(0.9f, 0.2f, 0.3f));
jelly.softBody("box", Vec3(1, 1, 1), 2, 0.3f);
jelly.softPoke(jelly.place + Vec3(0, 0.3f, 0.5f), Vec3(0, 0, -8), 0.6f);
```

Like cloth it is worked out on the CPU, every soft thing together, a few thousand points in a scene (about a thousand on
the original Xbox, with fewer steps). The **Jelly** showcase has four jellies from wobbly to firm with balls dropped on
them, a pile of soft balls and boxes in a tray, and a big jelly poked beside a bouncing water balloon.

### Breaking things

`#include "engine:fracture.as"` brings in `shatter`, which breaks a box (a crate, a brick, a pane of glass) into pieces
where it is hit. Each piece is a body of its own with a convex collider, where the box was and moving as it was, thrown out
from the hit; they are smaller near the hit and larger further from it, the box's colour outside and another where it
broke. The original goes, and its mass is shared out among them.

```cpp
array<Entity@>@ bits = shatter(crate, 12, hitPlace, 3, Color(0.7f, 0.5f, 0.3f), Color(0.9f, 0.8f, 0.6f));
for (uint i = 0; i < bits.length(); i++)
    bits[i].lifetime = 8;        // gone after a while
```

The pieces are cut from the box around points scattered in it, each what is nearer its point than any other, by
`Mesh.boxCell` in the engine; the rest is a script, so a game can change it. On the original Xbox a pane in 26 pieces
breaks in about 16 ms, a frame, and they fall at 60 frames a second. The **Fracture** showcase has a wall
a ball goes through, a pane broken where it is struck, and crates that burst as they land.

### A world to walk in

```cpp
Space::land(21, 192, 1.5f, 34, 0.45f, true);   // a seed, squares, metres to each, height, roughness, an island
Space::flatten(0, 0, 40, 3);                   // somewhere to build
Space::water(0, Color(0.16f, 0.42f, 0.55f, 0.8f));

hero.capsule(0.35f, 1.6f, 1);
hero.colliderAt = Vec3(0, 0.8f, 0);            // its place is at its feet
hero.walker = true;
```

A **walker** stays upright, slides along walls, climbs small steps and pushes what has mass. Set `motion` each update, keeping
its y so that it falls. Something with **mass** is a rigid body, as on the plane, with a `sphere`, `cube` or `capsule` collider; a
collider with `wall` stops both. `Space::raycast` says what is on a line, including the land.

For anything else, `convex` gives it a collider the shape of what it looks like, made once from its model, mesh or solid and
kept for every other thing that looks the same:

```cpp
rock.convex(24);        // one hull round it, with 24 corners at most: fewer is quicker, more fits closer
bowl.convex(32, 8);     // what bends inward is split into up to 8 hulls, so things fall into it
crate.mass = 2;         // and it moves: what is flat rests flat, what is round tumbles
```

Corners are 4 to 64 for each hull, pieces 1 to 32. A bowl, an arch or a ring is split only where that makes its hulls fit much
closer, so something round all the way, as a rock, stays one hull whatever pieces says. Hulls touch every other collider, the land
and the blocks, and rays and `sphereCast` find them. They are made when the model has come; until then, it is a box its size. A
model that bends keeps the hull of how it stands. `Space::showShapes` draws them. The showcase's **Convex Hulls** screen drops
things of every shape into a ring lying down and through one standing up, with them split and not.

### A world that streams

`Space::endlessLand` has no edge. Regions of 32 squares are made in the background as the camera comes near and go as it leaves. Ask
which have come, fill them, and let what is in them go with them:

```cpp
int x, z;
bool arrived;
while (Space::nextRegion(x, z, arrived))
    if (arrived)
        Space::load("asset:region_" + x + "_" + z + ".json", Vec3(), true);   // true: streamed
```

The land itself may be the game's own: give `endlessLand` a function that fills a region from a height it works out, a
planet's or any other, and it is called once for each region as it comes, on the main thread:

```cpp
void fill(float x, float z, float spacing, uint across, array<float>@ heights, array<Color>@ colors)
{
    for (uint j = 0; j < across; j++)
        for (uint i = 0; i < across; i++)
            heights[j * across + i] = height(x + i * spacing, z + j * spacing);
    // colors: leave it empty to be coloured by height, or give one for each corner
}
Space::endlessLand(fill, 2);       // corners 2 metres apart, regions within 5 of the camera
```

`heightAt`, `groundColor`, flats and hand edits work on it as on the other.

A region may come from a file, or be made up from its numbers so that it is the same each time. A file lists entities:

```json
{ "entities": [
  { "model": "shared:model/oak.glb", "place": [4, 0, 2], "onLand": true, "angles": 90, "size": 1.2, "capsule": [0.3, 4], "wall": true },
  { "shape": "box", "color": "#b08048", "place": [3, 0.5, 1], "cube": [1, 1, 1], "mass": 5 },
  { "glow": 2, "light": [1, 0.7, 0.3], "range": 8, "place": [0, 3, 0] }
] }
```

| In such a file | What it does |
|---|---|
| `name`, `place`, `onLand`, `angles`, `size` | Where it is; `onLand` measures up from the ground |
| `model`, `shape`, `glow`, `skin`, `color`, `shine`, `glowing`, `twoSided`, `shadow` | What it looks like |
| `light`, `range` | Lights other things |
| `sphere`, `cube`, `capsule`, `colliderAt`, `group`, `hits`, `wall` | Its collider |
| `mass`, `friction`, `bounce`, `gravity`, `drag`, `walker` | How it moves |
| `exact` | Every triangle of its model is its collider |
| `convex` | `true`, or `[corners, pieces, follow]`: hulls round what it looks like, as `convex` |
| `moves`, `seconds`, `pathTime` | It goes that far and back again, for ever, and takes walkers along |
| `sound`, `reach`, `volume` | Something to hear from where it is, over and over |
| `behaviour` | A class in the script |

`Space::make` makes one entity from a `Json` of the same kind. The showcase's **Scene editor** makes such files: fly about, add
things, move, turn, size and colour them, shape and paint the land, lay roads, join caves together, set the sky and the fog, then walk,
drive or fly through the place, and save it; there can be several. It is a screen like any other, in
`showcase/editor`, and can be taken for your own tools. Models of your own appear at the end of its list: drop them on the window,
or put them in the folder `own` beside the saves, or in `media/own` on the original Xbox. Names there are small letters,
digits, dots and dashes.

### Using a scene in a game

A screen can include files of script that are shared: `#include "engine:scene.as"` brings in `Level`, which makes a scene just as
the editor does, land, sky, roads and all:

```cpp
#include "engine:scene.as"

Level level;
void onEnter() { level.load("asset:village.json"); level.set("health", 100); }
void update(float dt)
{
    string out = level.update(dt, player);          // "file|arrival" when the player went through a way out
    if (level.isOn("gate") && score > 10)
        level.show("treasure", 0.8f, "rise");       // hidden until now: it grows, rises or drops in
}
void draw(Canvas@ c) { Space::draw(c); level.drawHud(c); }
```

Anything with a name can be found (`level.find`), shown, hidden and switched on and off. **Triggers** are boxes that do something
when someone goes into them, or a shot lands in them: show or hide a thing, switch something on or off, play a sound, or only
tell the screen, through `level.onTouch`. **Ways out** lead to another scene, to an **arrival** of a name there. The HUD shows
bars and text by name, set with `level.set`. On endless land, what is in each region comes and goes with it.

The **Lost key** showcase is a whole game made this way: two scene files, a village at dusk and an island at night, say what is
where, which trigger opens the stone ring and what the HUD shows. Its script only walks, follows, keeps the score, and remembers
what was taken so it stays gone when you go back.

### Land by hand

Land that has an end can be changed, while a game runs too, and things on it follow:

```cpp
Space::raise(x, z, 6, 2);                            // a hill six metres round; less than 0 digs
Space::smooth(x, z, 6, 0.5f);
Space::level(x, z, 6, height, 1);                    // somewhere to build
Space::paint(x, z, 4, Color(0.55f, 0.42f, 0.28f), 1);  // a path; a clear colour takes it away
string kept = Space::landEdits;                      // all of it, as text for a Json
Space::restoreLand(kept);                            // on land of as many squares
```

`Space::hole(x, z, 3)` opens the land, so that there can be something under it: the cave pieces in `engine:model` (`cave-mouth`,
`cave-tunnel`, `cave-bend`, `cave-slope`, `cave-room` and `cave-end`) meet on a grid of 4 metres. A model of your own whose name begins with one of those joins them in the editor, so an entrance can look
like anything. Road pieces (`road-straight`, `road-bend`, `road-t`, `road-cross` and `road-end`) meet on a grid of 8 metres. The sun doesn't reach what has a material whose name begins with `indoors`. `Space::edges = true` puts walls that
can't be seen at the sides of the land.

Land can come from a picture, its brightness as how high: a pixel to each square, up to 256 each way, its middle at 0, 0.
Drawn by the script as `Pixels`, or a heightmap made elsewhere:

```cpp
Space::landFrom(Assets::pixels("asset:island.png"), 2, 30);   // 2 metres to a square, black 0 and white 30 high
```

It is then raised, flattened and painted as any land.

`Space::lines = true` draws only the edges of triangles, to see how things are made.

### Meshes that move

A `Mesh`'s vertices can be changed where they are, each frame, with no new mesh made: a flag, water, a dent.

```cpp
for (uint i = 0; i < cloth.vertices; i++)
{
    Vec3 p = rest[i];
    cloth.setPlace(i, Vec3(p.x, p.y, sin(p.x * 2 - time * 5) * 0.2f * p.x));
}
cloth.smooth();                                    // faced again, as they now are
```

`place(i)`, `normal(i)` and `color(i)` read one; `setNormal`, `setColor` and `setUv` change one. Once its vertices have
been moved, the GPU keeps the mesh where it can be written over; adding vertices or triangles still makes it again.
The **Making Things** showcase has a flag, land from a picture the script draws, and a robot posed by hand.

### Those who move by themselves

`#include "engine:ai.as"` brings in `Agent` and `Crowd`. An agent is a walker with a role: a **guard** stands where it was
put and chases what it sees, a **patrol** walks a route of places, a **wanderer** walks about near home, and there are
**chase**, **flee**, **follow** and **still**. It sees with a range and a field of view, and only what no wall is in front of;
it hears noises the game makes; it searches where it last saw you, and goes back to what it was doing. Its `state`
("walking", "chasing", "searching" and so on) is there for animations and sounds, and `onEvent` tells the game when it
spots, loses, catches or hears something.

```cpp
Crowd crowd;
Agent@ guard = crowd.add(robot, "patrol");
guard.route = { Vec3(-10, 0, 0), Vec3(10, 0, 0), Vec3(10, 0, 12) };
@guard.target = player;
...each update: crowd.update(dt);         // crowd.noise(place) when the player runs; crowd.draw(c) shows what they see
```

Ways round what is in the way come from the engine: `Space::navigate(middle, size)` works out where things can walk, in
squares over a part of the world, and `Space::path(from, to, way)` gives the shortest way between two places, made as
straight as it can be. Where floors are over each other, a building's storeys or a bridge over a road, give it
how many: `Space::navigate(middle, size, 0.5f, 0.6f, 0xFFFD, 3)` finds up to three over each square, each with room to
stand (`headroom`, 1.8 metres unless told), and ways go between them by ramps and stairs; `path` and `walkable` go by the
floor nearest the height asked about. The **Floors** showcase has robots going between the ground, a floor and the one
above it. In a scene file, a thing with a `"role"` moves by itself as the level's crowd, and a patrol's
`"route"` is the waypoints of that name; the editor has both. The **Guards** showcase is a game of getting past them.

For hundreds at once, a market or a stadium, `#include "engine:people.as"` brings in `People`. They walk about an area,
each to somewhere and then stand a while, keep out of each other's way, and run from what `fear(place, radius)` says is
coming. However many there are, only a few models are posed each frame (walking at six points of the stride, running
and standing at three; fewer if you say) and everyone is a copy of one of them, in its own place, facing its own way,
tinted and sized its own, so a crowd costs little more than its copies. `farModel(model, from)` gives a plainer one, with
the same bones and animations, for those further than so far from the camera.

```cpp
People town(Assets::model("shared:model/robot.glb"), Vec3(-20, 0, -20), Vec3(20, 0, 20));
town.farModel(Assets::model("shared:model/robot-far.glb"), 24);
for (uint i = 0; i < 400; i++)
    town.add(Vec3(random(-20, 20), 0, random(-20, 20)), hsv(random(0, 1), 0.4f, 0.9f));
...each update: town.update(dt);        // town.fear(boulder.place, 6) as it rolls through
```

They are a script, so a game can give them more to do. The **Crowds** showcase is a square of 400 and a boulder; on the
original Xbox 100, without shadows, at 60 frames a second (each copy that shadows fall on costs it about twice as much).

### Water

`Space::water(height, color)` fills everything below a height: clear in the shallows and dark where it is deep, the sky in
it at a low angle, and foam where it meets the land. `Space::waterStyle` sets how it moves: `calm`, `sea`, `choppy` (crests
that lean and break white), `storm`, or `cartoon` (flat light and a hard line of foam). Or set it yourself with
`waterWaves(height, length, speed, choppy)`, `waterColors(shallow, deep)` and `waterFoam(shore, crests)`. The waves are moved
on the CPU, so they look and cost the same everywhere; a scene file says `"seaStyle"` in its sky, and the editor has it on
the Sky tab. The **Water** showcase goes round an island in each style.

`ocean` is the open sea instead: `Space::waterOcean(wind, direction, choppy)` makes waves of every length a wind of so many
metres a second raises (a Tessendorf spectrum, made into a sea each frame by FFT), sharp-crested by choppy, with foam where
they fold. It is two tiles that repeat, a large one for the swell and a small one for the chop, worked out on the CPU like
the rest: 64 by 64 points each, 32 on the original Xbox. Another wind's sea comes in over a second, the one before fading
out as it still moves. A wind of 0 goes back to the trains of waves. To float things on
it, `Space::waterHeight(x, z)` and `waterNormal(x, z)` say where the surface is, as it was drawn. The **Ocean** showcase is
boats riding a breeze, a fresh wind and a gale.

### Mist, smoke and fire

`Space::mist(middle, size, color, thickness, swirl, grain)` puts a box of mist in the world that can be walked into: billows
of noise in three dimensions, drifting with the wind and soft at the box's edges. The colour's alpha is how much it hides;
swirl is how fast it moves and grain how many metres its billows are. Low and wide it is a bank of fog over a valley; tall
and grey over a fire it is smoke; small, orange and swift it is the fire's glow. It gives an id, for `moveMist` and
`removeMist`. It is drawn as slices that face the camera, coloured from a texture with three dimensions, which every
platform has, the original Xbox included; there, where there is less to fill the screen with, with fewer slices. The
**Mist** showcase is a valley at dawn.

### Haze

`Space::haze(thickness, color, height, thinning)` fills the air with something light shows in: dust in a barn, smoke
on a stage, the haze of a summer's day. The sun comes through it in shafts where shadows fall across it, through the
gaps in a wall or the leaves of a wood, and each light glows in it, a spotlight as a cone, with the shadows of what is
in the way if it casts them. thickness is how much of the light a metre of it scatters (0.01 is a light haze, 0.1 thick
smoke; 0 for none), color the colour it scatters, and above height it thins, by thinning a metre, so that it can lie in
a valley. It is gone when the screen changes.

```cpp
Space::shadows(1, 24);                          // the shafts are where the sun's shadows are not
Space::haze(0.05f, Color(1, 0.88f, 0.7f));      // dust
Space::hazeAhead = 0.25f;                       // smoke on a stage, seen as well from the side
```

`Space::hazeAhead` is how much more of the light goes on ahead than back, 0 to 0.95: 0.6 at first, so it shines most
looking toward the light. `Space::hazeSteps` is how many steps it is worked out in on the way to each pixel, 24 at
first (fewer are faster and grainier, for a game's settings), and `Space::hazeReach` how far over the sky, 120 metres.
It is worked out as each thing is drawn, on Windows, Linux, macOS, Android and the Xbox One; `Space::hazes` says so. On
the original Xbox and the Xbox 360 it is fog of its colour, as the light lights it, unless the scene has fog of its own.
The **Haze** showcase is a dusty barn by day and a stage in smoke at night.

### Planets

`Space::planet(seed, radius, height, sea)` makes a whole world, round: land and sea over a ball of `radius` metres,
its land up to about `height` above and below that, and the sea at `sea` metres. It is seen from orbit down to a few
metres up. The ball is a cube blown round, each face cut into four again and again where the camera is near, and every
piece is made on another thread, so the land comes in finer as the camera comes down. The land is the same at every
distance: `Space::planetHeight(direction)` gives its height toward a direction, as it is drawn, so land made around a
landing place with `endlessLand` can match it. `Space::planetAltitude(place)` is how high a place is above the land or
sea under it. `Space::planetColors` sets its sand, grass, rock, snow and shallow and deep sea. It is gone when the
screen changes.

```cpp
Space::planet(7, 60000, 2500);                    // 60 km round, mountains to 2.5 km, the sea at 0
Space::planetAir(30000);                          // a sky: blue from the ground, a rim from orbit, red at sunset
Space::planetClouds(0.5f, 2600, 40);              // half the sky, 2.6 km up, going 40 metres a second
Space::cameraUp = (eye - Space::planetPlace).normalized();   // the horizon level wherever the camera is
```

`Space::planetAir(thickness, scatter, haze)` puts air round it, worked out along the way to each pixel. Light is
scattered blue first, so the sky is blue and the sunset red, and the land is faded with distance. `scatter` is how much
of each colour it scatters, and `haze` the dust that whitens it toward the sun. The air is as thick as Earth's, however
thick it is: make it about ten times as thick as the land is high. `Space::planetClouds(cover, height, speed)` is a layer
of clouds in it, lit by the sun through the air, with their shadows on the land. Air and clouds need a GPU that sees
depth.

`Space::planetSharpShore = true` works its sea out for each pixel, in the air's pass: the land goes on down under the
sea, and the water's surface is in front of it wherever it is lower, so the shore is sharp however coarse the land is
there, near or from orbit. Shallow water is clear over the sea's floor, deeper water the sea's colours, with the sun
shining off it. `Space::planetLights(picture, brightness)` lights its night side, as its cities' lights: a picture of
the whole planet, twice as wide as high, whose colours glow where the sun has set, through the air and under the
clouds. A way `w` on the planet, in its own frame, is at `atan2(w.z, w.x) / 2π + 0.5` across it and `acos(w.y) / π`
down; make it with `Pixels` and give it `.texture`. Both need the air.

```cpp
Pixels lights(1024, 512);
lights.fill(Color(0, 0, 0));
for (uint i = 0; i < cities.length(); i++)
{
    Vec3 w = cities[i];
    lights.set(uint((atan2(w.z, w.x) / 6.2831853f + 0.5f) * 1024), uint(acos(w.y) / 3.1415927f * 512), Color(1, 0.7f, 0.35f));
}
Space::planetLights(lights.texture, 1.5f);
Space::planetSharpShore = true;
```

`Space::planetVariety = true` varies its land's colours as it is made: grass lusher where it is wet and yellower where
dry, darker woods in patches on low, gentle land, rock in bands, a narrower beach and a ragged snow line.
`Space::planetGrain`, from 0 to 1, puts grain over the land, worked out for each pixel in the air's pass: bumps lit by
the sun and a little colour, in layers a few pixels wide wherever it is seen, so finer nearer, on what faces up and not
on walls. Both are off at first.

`Space::planetCloudDepth`, in metres, gives its clouds depth: from their base, at `planetClouds`' height, up to their
tops. They are then worked out through for each pixel, and lit by light scattered through them: the sun's, dimmed by
the cloud between it and each place, and the sky's. Their tops are bright and their bases darker, their edges glow
round the sun, and they are worn finer near the camera, so they can be flown into and through. Their shadows fall on
the land through them. 0, at first, keeps the layer as thin as a sheet, which costs far less.

```cpp
Space::planetClouds(0.45f, 3500, 30);
Space::planetCloudDepth = 1800;   // from 3.5 km up to 5.3 km
```

`Space::planetFineAir = true` works the air out in finer steps, closest together where each way through it is lowest,
so the air along the horizon, thin only a few kilometres up but crossed for hundreds, is all counted: the bright band
round the planet's edge, and redder sunsets. `Space::planetSeaReflects = true`, with the sharp shore, has the sea
reflect the sky and the clouds in it, more the flatter it is seen, worked out for each pixel on every GPU, with no ray
tracing. Both are off at first, and cost more.

`Space::planetPlace` and `Space::planetTurn` move and turn it. Turn it through its day; and far from the middle, keep
the camera near 0, 0, 0 and move the planet instead, as `float`s are exact only so far. Near it, nothing nearer the
camera than about a two-hundredth of its height is drawn, and it is seen to the horizon, so that depth is exact enough.
`Space::planetDetail` makes it finer or coarser near the camera (1 at first), and `Space::planetPieces` says how many
pieces were drawn. The **Planet** showcase goes from orbit down through the clouds and on over the mountains.

### Blocks

`Space::voxels(corner, across, high, deep, size)` makes a world of blocks, up to 1024 across, 256 high and 1024 deep, each
`size` metres. It is empty until it is filled: `setVoxel(x, y, z, kind)` one at a time, `fillVoxels` a box, `voxelBall` a
ball (0 digs a hole), or `voxelHills(seed, height, roughness, sea, caves)` hills from a number, with grass and earth over
stone, sand at the sea, snow on the tops and hollows under them. Kind 0 is nothing; 1 to 255 are kinds, coloured on top and
on their sides by `voxelColor` (twelve to begin with: grass, earth, stone, sand, wood, leaves, brick, snow, planks, dark
stone, gold, ice). `voxelRay(from, to, cell, face, hit)` finds the block a line meets and the face it goes into, so cell
plus face is where a new block goes; `voxelCell` and `voxelPlace` turn places into blocks and back.

The blocks are kept in chunks of 16 each way, and only where there is something. Each is made into the faces that can be
seen, side by side faces of the same kind joined into one, and corners darker where blocks crowd them: a new world is made
a few chunks a frame, nearest first, and a block that is dug or built is seen at once. They are part of the land: walkers
stand on them and bump into them, things fall onto them, and `raycast` meets them as group 0. The **Blocks** showcase is
hills to dig and build in, in the first person; at 60 frames a second on the original Xbox too.

### Wind

Plants lean with the wind: give a thing a `sway`, how far its top moves for each metre of height (about 0.02 for a tree, 0.15 for
`shared:model/grass.glb`), or `"sway"` in a scene file. `Space::wind = Vec3(1, 0, 0.4f)` says which way it blows and how hard, and
gusts roll across a wood as a wave. The base stays where it is, it is only how things are drawn, and it costs the same on every
platform. The editor gives trees, bushes and grass their sway when they are added.

### Grass, impostors and sprites

`Space::grass(Assets::model("shared:model/grass.glb"), 3, 30)` grows tufts over the land near the camera, so many to a
square metre and out to a distance: only where the land is green, flat enough and dry, coloured as the land is there, and
bending in the wind. It is made a few squares at a time as you move, and again where the land is changed. A scene file says
`"grass": 2.5`, and the editor has it on the Land tab. On the original Xbox, where vertices can't be moved, it stands still.

Things with `impostor = true` are drawn, further away than `Space::impostors` metres, as a picture of themselves: made from
the model when it is first needed, from four sides, and drawn with all the others that share it at once. A wood of
two thousand trees costs about half as many triangles, and looks the same.

A sprite is a picture that stands upright and turns to face the camera, as the characters of old maze games did:

```cpp
Entity@ wisp = Space::spawn(place);
wisp.sprite(Assets::texture("shared:picture/sprite-wisp.png"), 4, 2);  // four sides across, two frames down
wisp.size = Vec3(1.3f, 1.3f, 1.3f);
wisp.spriteFrame = uint(App::time * 5) % 2;
```

Across the sheet is how it looks from each side, the first from in front and then going round to its left; which one is
shown follows from where the camera is and which way it faces. In a scene file it is `"sprite"`, with `"views"` and
`"frames"`. The **Wisps** showcase is a maze of them, and the wisps in **Guards** run from you.

### Files that players bring

`Assets::list("own:")` has the names of the player's own files, and `Assets::dropped()` those that were just dropped on the window. They
are loaded like any others: `Assets::model("own:chair.obj")`. A tool may write one of its own there too, a JSON file:
`Assets::write("own:chair-moves.json", text)`, beside the others in `<saves>/own`.

### Particles and sounds in space

Particles are described in a scene file, as on the plane, with lengths in metres. `spread` is in degrees: 90 is a cone, and 360 goes
every way. They face the camera, are lit by nothing, and hide behind things.

```cpp
Scene::load("asset:scene.json");                        // "particles": { "flame": {...}, "sparks": {...} }
fire.emit("flame", 60);                                 // steadily, upwards from it as it is turned
Space::burst("sparks", place, 40);                      // at once
fire.sound(crackle, 0.9f, 18);                          // heard from where it is, within 18 metres
boom.playAt(place, 1, 60);                              // once, from a place
```

What is heard fades with distance from the camera, and moves from one side to the other.

A style with `"gpu": true` is kept and moved on the GPU, where it can be: hundreds of thousands at once, as many as `most`
(up to a million), and `turbulence` swirls them, in metres a second each second:

```json
"fireflies": { "gpu": true, "most": 262144, "life": [6, 10], "speed": [0.4, 2], "size": [0.05, 0.02], "radius": 10,
               "color": "#ffd070a0", "colorEnd": "#ff803000", "drag": 0.4, "turbulence": 1.6 }
```

They are burst and emitted as any others, up to 65,536 new ones a frame for each style; when there are `most`, the newest
take the place of the oldest. They aren't sorted, nor spun, and `Space::particles` doesn't count them. Where the GPU has no
float pictures (`Space::floatPictures`: the Xboxes), they are ordinary particles, as many as there is room for. The
**Bright Light** showcase has a quarter of a million fireflies, and a hundred thousand sparks with Accept.

### Light brighter than white

```cpp
Space::hdr = true;                    // drawn in light brighter than white
Space::exposure = 1.2f;               // made brighter or darker for the screen
Space::hdrBloom(0.6f, 1);             // light spills from what is brighter than white; 0 for none
ball.shape(SolidSphere, Color(6, 2.4f, 0.8f));
ball.glowing = 1;                     // six times as bright as orange: it glows, and spills light round it
```

What is drawn then keeps light brighter than white, and is brought back for the screen softly: as it was below a knee, and
rolling off toward white above it, instead of being cut off flat. Colours, lights and glows above 1 then mean something:
highlights stay coloured, and bright things spill light. Looks that read depth come after, on what the screen shows. On
Windows, Linux and macOS (`Space::floatPictures`); elsewhere it is drawn as before. In the **Bright Light** showcase,
Alternate shows the same the old way.

```cpp
if (Window::canHdr10)                 // the display is in HDR: Windows' "Use HDR", or a Mac's that shows more than white
    Window::hdr10 = true;             // the screen sent as HDR10; off at first, and the player's choice to keep
Window::paperWhite = 250;             // nits: how bright white is, the interface's too; 0 for the system's own
Window::peakBrightness = 1000;        // nits: the brightest anything is; 0 for what the display says it reaches
```

On a display in HDR, `Window::hdr10` sends the screen as HDR10, so what a space with `hdr` keeps brighter than white is
shown brighter than white: it rolls off towards the display's brightest instead of towards white. The interface, text
and spaces without `hdr` are as bright as `paperWhite`, cut off at white as on any other screen, so a menu doesn't
dazzle. It is shown from the next frame, and a game that lets the player choose keeps the choice itself, with
`Save::set`, with sliders for the two brightnesses if it likes. With Direct3D 11 and 12 and Vulkan; with Metal, as
macOS's extended range, where white is the system's own and the brightest counted from it as 200 nits. A capture is as
it would be without, white and brighter white. In the **Bright Light** showcase, Fire turns it on and off.

### Ray tracing

```cpp
if (Space::canTrace)                  // Vulkan with ray queries, Direct3D 12 with DXR 1.1 (UWP too), or Metal
    Space::rayTracing = true;         // shadows and reflections traced by rays
Space::rayReflections = true;         // on at first; off, only the shadows are traced
ball.material(1, 0.02f);              // metal and smooth: a mirror
floor.material(0.55f, 0.1f);          // polished stone
Space::raySunSize = 1.5f;             // degrees across: shadows' edges soften the further they fall (0.5 is the real sun)
Space::rayLightSize = 0.15f;          // metres across, each light
Space::raySamples = 4;                // rays to each light from each place, 1 to 16: 1 is sharp
Space::rayOcclusion = 0.8f;           // metres: corners and where things stand are darker; 0 for not
```

Traced by rays, the sun and every light cast shadows, from what is out of view as well, not only the sun, a spotlight
and one light all round as shadow maps have them; and what is smooth and lit physically shows what is really round it:
the things themselves, lit by the sun and the lights, where shadow maps and the sky are all it showed before. What is
seen in a reflection shines too, with the lights' highlights, and what is mirror-like in it mirrors once more: a chrome
ball seen in a polished floor shows what is round it, not only the sky. Everything
solid is traced: shapes, meshes, models and their copies, dancers as they move, the land, blocks, and the shapes that
melt (as triangles standing in for them, made again as they change; not where they repeat for ever). Shadows are as soft
as the sun or the light is wide: sharp where something touches what it falls on, softer the further it falls. Each is
found from `raySamples` rays spread over the sun or the light, each pixel's turned a little from its neighbours', so
that a soft edge is fine grain rather than steps. Light from all round (the sky's and the ground's) is darker in
corners, creases and where things stand, by short rays that find what is near. What glows shows in what shines but
casts no shadow, so that a light's own ball doesn't hide it. `Entity::material(metal, rough)` lights a shape or mesh
physically, as a model's parts are. Where the GPU can't, or `rayTracing` is off, it is drawn with shadow maps as before;
`Space::traced` says how the last view was drawn. Rays are traced on Vulkan where the GPU has ray queries, and on
Direct3D 12 where it has DXR 1.1 and shader model 6.5: on Windows, and in the UWP build on Windows (not on the Xbox in
Developer Mode, which is held to feature level 11_0). Direct3D 12's ray shaders are mesh.hlsl's, compiled by the Windows
SDK's dxc (`tools/build_shaders.py`), not the GDK's. On a Mac, Metal traces them where the GPU can (Apple silicon, in
hardware from the M3; macOS 13 and later), from the same GLSL as Vulkan's. `NX_NO_RAYS=1` turns them off on
any, to compare. A game that lets the player choose keeps the choice itself. The **Ray
Tracing** showcase is a stage at dusk with a chrome ball, a gold ring, dancers and orbs of light, each casting its own
shadow; Accept turns the rays off and on. **Traced Hills** is the land, a tower of blocks and melting shapes under a low
sun; Up and Down make the sun wider or narrower, and Left and Right turn the darkened corners off and on.

### Light probes

```cpp
void onEnter()
{
    // Kept from before, or found again: probes a metre apart over the room.
    if (!Space::useLightProbes(Assets::read("asset:light.json")))
        Space::bakeLight(Vec3(0, 2, 0), Vec3(9.6f, 3.6f, 9.6f), 1);
}

void onUpdate(float dt)
{
    if (Space::lightBaking)
        status.text = "Finding the light: " + int(Space::lightBaked * 100) + "%";
    else if (saving)
        Assets::write("asset:light.json", Space::lightProbeText());   // kept for next time
}
```

Light from all round is the sky's and the ground's, the same everywhere, unless the space has light probes: places in
rows over a box of the world, each with the light that reaches it from six ways (+x, -x, +y, -y, +z and -z). Each thing
is then lit from all round by the probes nearest its middle, by which way each part of it faces: inside a room, by the
light that comes in through its window and off its walls, redder by a red wall, rather than by the open sky. `bakeLight`
finds them over a few frames, as the space is drawn: each probe's six views are drawn by the engine itself, small, and
what they see becomes its light. They are found twice, the second time lit by the first, so light that bounces once off
a wall is in them as well. Probes inside something solid, or under the land, have none of their own, and those beside
them stand in for them. `lightBaked` says how far it has got, and `lightBaking` whether it still is.

`lightProbeText` gives them as JSON, about 50 characters a probe, and `useLightProbes` takes them back, so a game finds
them while it is made and ships them. `Space::lightProbes = false` lights from the sky and ground again without
forgetting them; `forgetLight` forgets them; `lightAt(place, facing)` is the light they give a place, facing a way. With
none, nothing is drawn differently.

Every GPU uses them: Direct3D 11 and 12, Vulkan, Metal and OpenGL, and the 360, by which way each pixel faces; the
original Xbox has a light from all round and one from above, made from them. On Windows, Linux and macOS each pixel is
lit by the probes round that very pixel, from a volume made of them that the GPU blends between: a long wall is lit
along its length, and the floor is redder only near the red wall. On the Xboxes each thing is lit by the probes round
its middle. `Space::lightProbesEachPixel = false` lights each thing so everywhere, to compare; `lightProbesInPixels`
says whether pixels are lit by them now. Finding them reads back what was drawn, which every GPU can but which is slow
on the original Xbox (about 40 seconds for a room of 400): games for the Xboxes should ship them found. In the **Light
Probes** showcase a room is lit by the sun through a window, and by what bounces off its red and green walls; Accept
turns the probes off and on, Up finds them again, and Down lights each thing rather than each pixel.

### Reflection boxes

```cpp
floor.material(0, 0.03f);             // polished: it shows what is round it
ball.material(1, 0.04f);              // chrome
// The room, from just under its floor to its ceiling; its picture taken from its middle.
Space::reflectionBox(Vec3(-5, -0.2f, -5), Vec3(5, 4, 5), Vec3(0, 1.6f, 0));
```

What shines (lit physically, by `Entity::material` or a model's own) shows the sky all round it, which is right outdoors
but not in a room: a polished floor indoors would show a blue sky. A reflection box is a box of the world with a picture
all round, taken from a place in it: what shines inside the box shows that picture in place of the sky. The way each
pixel sees is followed to the box's walls and that place is looked up from where the picture was taken, so the room
is seen where it is, and moves as the camera does, not as if far off. The rougher, the more blurred. A thing is in the
box its middle is in; where boxes overlap, the smallest. Up to 16.

Without a picture, `reflectionBox` takes one of the space as drawn, in a frame soon after any light probes have been
found, six small views from that place; `reflectionsTaking` says whether any are left, and `retakeReflections` takes
them all again after the room has changed. `reflectionPicture(box)` gives a picture to keep, and
`reflectionBox(low, high, from, Assets::pixels("asset:hall.png"))` uses it, so a game ships it. `reflectionBoxes =
false` shows the sky again, to compare. They are shown on Windows, Linux and macOS (`canReflect`); on the Xboxes what
shines shows the sky as before, and no pictures are taken. The **Reflection Boxes** showcase is the Light Probes room
with a polished floor, a chrome ball and a block of gold; Accept turns the box off and on, and Up takes its picture
again.

### Light that changes

```cpp
Space::useLightProbes(Assets::read("asset:light.json"));   // or bakeLight
Space::relight(3);                    // each probe found again every three seconds, as the sun goes round
Space::relight(120, 1);               // on the original Xbox: one a frame at most, each every two minutes
Space::relight(0);                    // stops: the light from all round stays as it is
```

Light probes and reflection boxes are found once, for light that stays. Where it changes (the sun going round, a door
opening, a lamp lit) `Space::relight(seconds, perFrame)` keeps finding the probes' light again as the frames go, each
where it is, every probe once every `seconds`, lit by what was found before, so light that bounces builds up as it
did when they were first found. No more than `perFrame` are found a frame (up to 16), each six small views of the
space, read back the frame after so that the GPU isn't waited for, and the sun's shadows drawn once for all six; after
each time round each pixel's volume is made again, and each reflection box's picture is taken again. `relighting` says
whether it is going. On Windows, Linux and macOS three seconds for a room of 400 costs little; on the original Xbox
`relight(120, 1)` keeps the **Daylight** showcase at about 45 frames a second rather than 50, its day slowed to three
minutes to match, and on the 360 `relight(8, 4)`. The **Daylight** showcase is the polished room as the sun goes round outside, from morning
low on one side of the window to evening on the other; Accept stops it, to see the light from all round stay as it was
while the sun moves on.

### Shapes that melt

`Space::field` adds one of up to 24 shapes that are drawn by marching along rays, so that they join softly, cut each other and
reflect. They mix with meshes. Clear them and add them again each update to move them. The original Xbox makes triangles of them.

## Interfaces

Menus and forms are widgets. Add them to `Ui::root`, say what to do when they are used, and draw the page:

```cpp
void onEnter()
{
    Widget@ page = Ui::root;
    page.padding = 40;
    page.label("Settings", "title");
    Widget@ row = page.row();
    row.label("Volume").grow = 1;                       // takes what is left over
    row.slider(0.7f, 0, 1, WidgetEvent(this.onVolume));
    page.toggle("Subtitles", true, WidgetEvent(this.onSubtitles));
    page.button("Done", WidgetEvent(this.onDone));
}

void onVolume(Widget@ w) { Audio::masterVolume = w.value; }

void draw(Canvas@ c)
{
    c.designHeight(720);
    Ui::draw(c);
}
```

Nothing has a position. Columns, rows, grids and stacks share out their room by `grow`, `gap`, `padding`, `align` and `justify`, and
text that wraps is as tall as it needs. The d-pad, arrows and mouse all move the same focus, scrolling to what they reach, and the
shoulder buttons turn tabs and pages of a list. What the interface does with a press isn't seen by `Input::pressed` too.

| There are | Made with |
|---|---|
| Containers | `column`, `row`, `grid`, `stack`, `scroll`, `panel`, `tabs` |
| Things to use | `button`, `toggle`, `slider`, `choice`, `field`, `list` |
| Things to see | `label`, `paragraph`, `image`, `progress`, `line`, `space`, `custom` |

A `list` may have any number of rows: it makes those that can be seen and uses them again. A `custom` widget is drawn by you, and may
be a view of `Space`. With a gamepad, a `field` brings up a keyboard on the screen.

`Ui::dialog` asks something, `Ui::toast` says something, and `Ui::popup` is a page in front of the page.
`Ui::navigate = false` leaves the pad and arrow keys to the game, while the mouse still works the page: as the Animation
editor does while its graph runs. Something in front still takes them.

### Pages, themes and languages from files

```json
{ "column": [
  { "label": "@title", "style": "title" },
  { "row": [ { "label": "@name", "grow": 1 }, { "field": "", "id": "name", "change": "onName" } ] },
  { "button": "@send", "click": "onSend" }
], "padding": 40, "gap": 16 }
```

`Ui::load("asset:page.json")` adds that; `click`, `change`, `focus`, `done`, `draw` and `makeRow` name methods of the screen, and
`Ui::find("name")` finds a widget by its id. Text that begins with `@` is looked up in what `Ui::words("asset:english.json")` read,
which is one name and text after another.

A theme changes colours, or whole styles in each of their states:

```json
{
  "colors": { "accent": "#ff2fb0", "panel": "#120026" },
  "styles": {
    "button": { "base": "control", "radius": 4, "focused": { "back": "$accent", "scale": 1.05 }, "pressed": { "scale": 0.97 } },
    "big": { "base": "plain", "size": 60 }
  }
}
```

The colours a theme may name are `accent` (what is chosen), `onAccent` (text on it), `strong` (titles, and text on what is
focused), `text`, `dim`, `panel`, `control`, `raised` (a control focused, or under the pointer), `track` (what a slider has yet
to fill), `shade` (over the game behind a dialog) and `warning`. The engine's own pass WCAG's contrast for text, 4.5 to 1,
and stay apart for each kind of colour blindness: a bright accent with dark text on it, and a light warning.

A style has `back`, `text`, `line`, `track`, `lineWidth`, `radius`, `scale` and `shadow`, all of which move smoothly between
`hovered`, `checked`, `focused`, `pressed` and `disabled`; and `font`, `size`, `image` and `slice`, `padding`, `gap`, `minWidth`,
`minHeight`, `align` and `seconds`.

Nexgen Cook's "Theme…" changes a theme's colours while a page drawn in them is seen, and checks them: whether text can be
read on what it is drawn on (contrast as WCAG 2 measures it), and whether what is chosen still stands out from what isn't,
and from a warning, for eyes that see colour differently: without red, green or blue cones or with weak ones, without colour
at all, blurred or cloudy. The page is shown as each sees it, drawn by the theme's styles over the engine's own, so a colour a
style writes out (`"focused": { "text": "#ffffff" }`) is checked as well as those by name. A check a colour by name fails has a
Fix button: that colour lighter or darker, its hue kept, by the least that passes. It writes only the colours into the file, so
its comments and styles stay. `nexgen-cook --theme shared/theme.json` opens it at once.

## Shaders, bloom and grading

```cpp
Effect@ tube = Assets::effect("shared:effect/tube.fx");
Effect@ flag = Assets::effect("asset:flag.fx");

cloth.effect(flag);                // on a thing in space
flag.set(0, 1);                    // values[0].x
Effect@ sheen = Assets::effect("shared:effect/shimmer.fx");

void draw(Canvas@ c)
{
    Space::draw(c);
    c.bloom(0.7f, 0.7f);           // light spills from what is brighter than 0.7
    c.effect(tube);                // over all that has been drawn so far
    c.text(font, "Not through it", 40, 40);
    c.useEffect(sheen);            // what is drawn next goes through it: pictures, shapes, text
    c.roundRect(20, 600, 400, 80, 12, Color(0, 0, 0, 0.5f));
    c.useEffect(null);             // plainly again; push() and pop() keep it too
}
```

An effect is one file, for every GPU that has shaders: Direct3D 11, OpenGL and the Xbox 360. The original Xbox has bloom but no such shaders;
there, a line `// xbox: lava` in the file names something close that it can do: `lava`, `dissolve`, `hologram` or `flag` on a thing, and
`tube`, `pixels`, `ripple`, `glitch`, `grade` or `ink` over the picture. Without one, `effect` gives false and things are drawn as they are. A mistake in one is in the
log with its line, and it is left out.

Over the picture:

```hlsl
float4 effect(float2 uv, float4 color)
{
    float grey = dot(color.rgb, float3(0.3, 0.6, 0.1));
    return float4(lerp(color.rgb, float3(grey, grey, grey), values[0].x), 1.0);
}
```

On a thing:

```hlsl
#define MOVES                                     // only if it has move()
float3 move(float3 place, float3 normal, float2 uv)
{
    return place + normal * sin(time * 3.0 + place.y * 4.0) * values[0].x;
}

float4 paint(float4 color, float2 uv, float3 place, float3 normal, inout float glow)
{
    glow = max(glow, frac(uv.y * 8.0 - time));    // 1 is bright whatever the light
    return color;                                 // before it is lit
}
```

On what is drawn, as LÖVE's shaders are (the Shaders screen's panels go through `shared:effect/shimmer.fx`):

```hlsl
float4 shade(float4 tint, float2 uv)
{
    float4 color = picture(uv) * tint;            // as it would be drawn
    float stripe = step(0.5, frac(place.y / 4.0));
    return float4(color.rgb * (0.7 + stripe * 0.3), color.a);   // scanlines
}
```

There, `picture(uv)` is the image being drawn (white for shapes, a font's sheet for text), `tint` its colour with alpha,
and `place` the pixel being coloured, from the top left.

Any effect can read two pictures more, given with `fx.texture(1, noise)` and `fx.texture(2, palette)` and read as
`extra1(uv)` and `extra2(uv)`, repeated: a noise, a palette, a map of flow, a picture drawn into. One not given reads white.
On the Xbox 360 they are read where colours are made, not in `move`.

```hlsl
float4 shade(float4 tint, float2 uv)
{
    float4 bricks = picture(uv);
    float been = saturate(extra1(uv / 3.0).r);                      // where a trail painted into a picture has been
    return float4(lerp(bricks.rgb * 0.1, bricks.rgb, been), bricks.a) * tint;
}
``` A file with `shade` in it is one of these, one with `paint` is
for things, and the rest are over the picture. They work on Direct3D 11, OpenGL and the Xbox 360; elsewhere `useEffect`
gives false and things are drawn as they are.

| There is | Which is |
|---|---|
| `picture(uv)` | The picture so far, anywhere; `uv` is 0 to 1 from the top left |
| `size`, `time` | Of the picture in pixels, and seconds |
| `values[0]` to `values[7]` | 32 numbers, set with `Effect::set`: one at a time, or a `Vec3`, a `Color` or a `Quat` from one on |
| `extra1(uv)`, `extra2(uv)` | Its two pictures more, from `Effect::texture`, repeated; white if not given |
| `depthAt(uv)` | After `Space::draw`, how far away what is there is, in metres; `farthest` for the sky |
| `sunPlace`, `sunInFront` | Where the sun is, 0 to 1 across the view, and 1 if it is ahead of the camera |
| `upward`, `farthest` | Which way is up as the camera sees it (right, up, away), and how far it sees |

The last three rows are on GPUs where `Space::depthEffects`: Windows, Linux, macOS, the Xbox One and the Xbox 360. They are enough for god rays,
fog by distance, outlines where things meet and the like: `shared:effect/rays.fx` is god rays, written that way.

`set(n, turn)` with a `Quat` fills three rows from `n` (a multiple of 4) with where it takes x, y and z, so a shader can turn a ray
as the camera is turned: a sky, a planet, clouds drawn by marching rays.

```cpp
sky.set(0, lookRotation(target - eye));   // values[0] to values[2], as the camera is turned
sky.set(12, sunWay);               // values[3].xyz
sky.set(16, steps);                // values[4].x: how fine, from the game's own settings
```

```hlsl
float3 ray = way.x * values[0].xyz + way.y * values[1].xyz + way.z * values[2].xyz;
```

### Drawn at less than full size

An effect that makes its whole picture itself, as a sky or a planet marched through ray by ray, can be drawn into a smaller
picture and then stretched over the screen: a quarter as many pixels at half the size each way. Inside a picture, `size` and `place`
are its own, so the effect needs no change:

```cpp
void draw(Canvas@ c)
{
    uint w = uint(c.width * scale), h = uint(c.height * scale);   // scale from the game's settings: 1 is full size
    if (small is null || uint(small.width) != w || uint(small.height) != h)
        @small = Assets::picture(w, h);                          // made again whenever the setting changes
    c.beginPicture(small);
    c.useEffect(sky);
    c.rect(0, 0, w, h, White);
    c.useEffect(null);
    c.endPicture();
    c.image(small, 0, 0, c.width, c.height);
}
```

Nothing is made smaller unless the game asks: it keeps the player's choice in its own settings and can change it while it runs.

It is written as HLSL is, and every number with a point in it. `float2` to `float4`, `lerp`, `frac`, `saturate` and `fmod` have their
OpenGL names put in for you; keep to what both have. Don't name anything `out`, `in`, `sample`, `texture`, `step`, `distance`, `effectExtra1`, `effectExtra2` or any
of the words in the table.

### Blur, and finishing a view

`c.blur(8)` blurs all that has been drawn so far, about 8 pixels across on a screen 720 high, or only inside the clip: frosted glass
behind a pause menu, or a dream. It works on every GPU.

Where `Space::depthEffects`, each view in space can be finished from how far away each of its pixels is:

```cpp
Space::occlusion(1, 0.6f);          // corners and creases darker, within 0.6 metres
Space::reflections(0.6f);           // wet floors and still water show what is around
Space::focus(5, 1, 12);             // sharp at 5 metres, 1 either side; 12 pixels of blur, with bokeh
Space::autoExposure(0.4f);          // brighter in the dark and darker in the light, gradually
Space::skinScatter(1, 0.004f);      // light spread under skin, 4 mm across it
```

Each takes 0 for none. Reflections show only what is on the screen and in what faces up; the further a pixel is from the focus, the
more it is blurred, and the brightest spread into round bokeh. The Lens demo has them all, god rays and decals too, behind a frosted
panel.

For a wet street, reflections can show the sky where what would be reflected isn't on the screen, and puddles:

```cpp
Space::reflections(0.8f, 1);        // and the sky's colours where nothing on the screen is found
Space::puddles(0.45f, 2.5f, 1);     // puddles over 45% of the ground, 2.5 metres across, rain on them
```

With `puddles`, what faces up is damp, darker and reflecting a little, and puddles lie over `cover` of it, from 0 to 1,
staying where they are in the world as the camera moves; they are darker still and reflect as mirrors. `rain`, from 0 to
1, spreads rings on them where drops fall. `puddles(0)`, as at first, reflects all of what faces up alike. The **Wet
street** showcase goes from dry to reflections, the sky in them, puddles and rain.

### Decals

```cpp
Vec3 hit, normal;
if (Space::raycast(from, to, hit, normal))
    Space::decal(splash, hit, normal, 1.2f, random(0, 360), Red);
```

A decal lays a picture over whatever is at a place, as a sticker would be: a mark, a hole, a splash or a footprint. It wraps over the
models and meshes there that don't bend, the land and the ground, and stays where it is put, as an entity of its own that can be
coloured, faded or destroyed. `Space::decals` is how many there can be, 64 to begin with; past it, the oldest goes. They work on every
GPU. `shared:picture/decal-splash.png` (white, for colouring), `decal-scorch.png` and `decal-hole.png` are there to use.

### Grading

```cpp
Look@ look = Look("dusk");         // or Look(), and settings of your own
look.saturation = 0.8f;
look.shadows = Color(0.3f, 0.4f, 1, 0.4f);   // bluer where it is dark; alpha is how much
look.load("asset:film.cube");      // a table from a grading program, first, if you like

void draw(Canvas@ c)
{
    Space::draw(c);
    c.bloom(0.3f, 0.8f);
    c.grade(look);                 // strength 0 to 1 is a second number
    c.text(font, "Not graded", 40, 40);
}
```

A `Look` is what each colour of the picture becomes. It has settings: `exposure` in stops, `warmth` and `tint`, `contrast`,
`saturation`, `fade` (blacks lifted, as old film), `gamma`, and colours for the `shadows` and the `highlights`. `preset` sets them all
to one ready-made: `none`, `warm`, `cold`, `faded`, `noir`, `sepia`, `dusk`, `vivid`, `bleach` or `night`. `load` reads a .cube 3D
table, as Resolve, Photoshop and other grading programs write them, and colours go through it before the settings; `apply` gives what
it makes of one colour, without the GPU.

Whatever it is, it is worked out once into a table of 32 by 32 by 32 colours, a texture with three dimensions, and again only when
something about it changes. `grade` then looks each pixel up in it, in one pass over the screen: with a shader on Direct3D 11 and
OpenGL, and on the original Xbox with its own texture stages, which can look a colour up in a table, so it costs little there too.
Within a clip, only that part is graded. The **Looks** showcase shows them all, before and after, at 60 frames a second on the
original Xbox.

## Assets

```cpp
Texture@ ship = Assets::texture("asset:ship.png");   // this screen's asset folder
Sound@ hit = Assets::sound("shared:sound/hit.wav");  // the game's shared folder, for all its screens
Font@ font = Assets::font("engine:freesans.sfn", 24); // the engine's own
```

A game's media is three things. Its folder (`media/showcase` for the showcase) has a folder for each screen, each with its
`asset` folder, and a `shared` folder for what its screens share: pictures, sounds, music, models, and `theme.json`, the look of
every screen's widgets and the sounds they make, under a screen's own theme. `media/engine` is the engine's own, and holds nothing
of any game's: its menus (`menu.as`), scripts to include (`scene.as`, `states.as`, `ai.as`), the font its menus fall back on, and
the certificates it reaches secure sites with. And `media/game.json`, if there is one, says which folder is the game, the screen
it opens on, and the window's title:

```json
{ "title": "Star Quest", "folder": "star-quest", "home": "main" }
```

Its saves are kept by its folder's name. Without one, the game is the showcase. On macOS the media is inside `Nexgen.app`, unless a `media`
folder with a `game.json` is beside the app: then that is the game. `cook new` makes a game to start from (see the
cook tool's README): `cook new 2d star-quest --title "Star Quest"` writes a media folder with the engine's files, a `game.json`, and a title screen
and a game to change. Its templates are blank, 2d (drawn on the canvas), 3d (in space), platformer and topdown (levels of rows of
letters in a scene file), digger (a mine where rocks fall), menus (a title menu, options and credits made of widgets), and lantern, a whole small game to learn from (a garden puzzle of mirrors and lanterns: eight gardens in `shared/levels.txt`, a title, a garden list, options, credits, the gardens reached and fewest moves saved, and its own tracker music, made by `engine/tools/make_lantern_music.py`); `cook new --list` says what each has. Every game it makes has `shared/sfx.as`, sounds made by script (chimes, jumps, thuds, a win
and a loss) that its screens `#include` and play until the game has recordings of its own: see Sounds from a line.

A name can be an address too: `Assets::texture("https://...")` fetches a picture from the web.

Ask for what a screen needs in its fields: `onEnter()` waits for those. Anything asked for later arrives in the background, and
draws as nothing until `ready`. Asking twice gives the same one. Letting go doesn't unload it: it stays warm, so going back to a
screen is instant, until the budget needs the room. A missing image draws as a checkerboard.

| What | Formats |
|---|---|
| Images | PNG, JPEG, TGA, BMP and GIF, up to 2048 pixels a side; and DDS compressed as DXT1 or DXT5 (BC1 or BC3), as other tools make them, used as they are. On the original Xbox those are to be powers of two a side, which the cook tool makes them |
| Sounds | WAV and Ogg Vorbis; the cook tool makes MP3 and FLAC into these, and short sounds into ADPCM |
| Fonts | SSFN, BMFont (.fnt) and image fonts |
| Models | glTF 2.0 (`.glb`, `.gltf`), FBX, OBJ, STL and PLY. Pictures in them up to 4096 pixels a side, made smaller if need be |

## Sound

```cpp
hit.play();                      // as an effect
hit.play(0.5f, -1, 1.2f);        // quieter, from the left, higher
Voice music = tune.playMusic(0.8f, 2);
music.loop(true, 12.5f, 60);     // its introduction once, then 12.5 to 60 seconds over and over
music.position = 30;             // on to 30 seconds in, at once
music.stop(1.5f);                // fading out
```

A `Voice` is safe to use after the sound has ended. A screen's sounds pause while it is covered and stop when it closes.

`cook music render song.mod out.wav` plays a MOD or XM as the engine does, into a WAV: `--from 3,16` from that order and
row, `--pattern 2` only that pattern, `--timeline` when each row is heard. `cook music import song.mid out.xm` makes a MIDI file
into an XM: its notes on rows, four to a beat (`--rows-per-beat`), over eight channels (`--channels`, up to 32). Each
instrument has channels of its own, side by side, as many as it plays notes at once, in the order they first play; if there
aren't enough, those with the biggest chords give some up and the lowest notes of a chord are left out, which it says. Each MIDI
channel is a sample of its own, named for the channel and what it is; the drums share channels, but each drum key is a sample of
its own, so the sample says which it is. `--info` lists them, a line of JSON each, with the notes each plays at once. Each is a
sound made for what General MIDI says it is, each of its 128 instruments the nearest of piano, epiano, bells, vibes, marimba,
organ, accordion, guitar, dist guitar, pluck, sitar, harp, bass, sid bass, strings, choir, brass, trumpet, reed, flute, lead,
sid lead, chip, pad, synth, steel and timpani, and each drum the nearest of kick, snare, rim, clap, closed hat, open hat, crash,
splash, ride, tom, timbale, conga, cowbell, shaker, triangle, woodblock and guiro. Those that hold their note
are looped a second long and move as they are held, strings and pads with a chorus of voices a little apart, leads with their
width swinging as the SID's did, organs with a tremolo, reeds and flutes with vibrato, each moving a whole number of times in the
loop so that it joins without a click; the struck ones are sound lines, the electric piano and marimba by FM, the SID bass by its
filter sweeping. Each is that unless it is given another: `--sound 2=bass` for a channel, `--drum 42=open hat` for a
drum key, and either can be `wav:FILE`, `line:LINE` (as cook sound reads it), or `mod:SONG.xm:3`, an XM's own instrument (or a MOD's sample) with its
loop and finetune, so that a MIDI file can be played by a song's instruments. `--transpose 2=-12` moves a channel's notes, and
`--transpose d42=5` a drum key's, for a sample tuned to another note than C. Its tempo, and its changes, are the XM's.
`--soundfont FluidR3_GM.sf2` plays them with a SoundFont's recorded instruments: each channel its program's preset (in
bank 0, or the nearest), the drums its kit (bank 128), every one not given another sound; each preset an XM instrument
of up to 16 of its samples across the keyboard, tuned from their root keys, with its volume envelope (attack, hold,
decay to its sustain) and its release as the fading after a key off, which ends each of its notes.
`cook music soundfont FluidR3_GM.sf2` lists a SoundFont's presets, and `cook music soundfont FluidR3_GM.sf2 0:24 guitar.xm`
makes one an XM of that one instrument. In Nexgen Cook, the Sounds window lists a SoundFont beside the sound effects and
instruments, as "SoundFont: name", and Use in the song puts the preset chosen in the song's instrument being edited.
`cook music export song.xm out.mid` goes the other way, for a DAW: a MIDI file of the song as it plays (its speed and
tempo, breaks, jumps, loops, delays and cuts), each channel a track and each instrument a program, its notes' loudness their
velocity and changes while they sound the expression; and `out.sf2` beside it, a SoundFont of the instruments, their samples
across the keys, tuned so that MIDI's 60 is the XM's C-4, their envelopes as near as a SoundFont's come. Load both in a
sampler that plays SoundFonts. Slides, vibratos and the like are a tracker's, and stay behind. A MOD or S3M is saved as an
XM first (the Music window's Save as… does both).
`cook music import tune.sid out.xm` makes a Commodore 64 SID tune (PSID or RSID) an XM: its 6502 code is run, as a C64 would,
and what it writes to the SID's three voices each frame becomes notes on three channels. `--info` says its name, author and
tunes (a SID can hold several), `--tune 3` makes that one (the file's main tune if not said), `--seconds 60` how much of it
at most (a tune that neither comes round nor ends, 180 if not said). Its plain notes are each a wave, held; its drums, and sounds made with noise,
sync or ring, are sampled from what they do frame by frame. A tune tuned a little off a piano's notes, as many are, is brought
to the nearest ones, which it says. Notes through the SID's filter are sampled through one like it, its cutoff as the chip the
tune was written for has it (a 6581's as reSID's curve, an 8580's evenly), a sweep in the sample; a glide is slid to row
by row, a pulse with a triangle is narrow peaks of the triangle ringed, as reSID mixes them; a vibrato is the XM's, 4xy; up to 128 instruments, each made at up to eight times the rate (its relative note
playing it at its pitch), its own tuning as each sample's finetune; instruments that sound near enough the same merged,
and those whose waves read alike named by what else they do (the steps of a chord, `0,+7,+4`, a glide's range, the
interval a ring follows, `r-5`), or numbered. It is made as far as the tune comes round, with a jump back to where
it does (B), or to its end; `--info --lengths` says each tune's length, and where it comes round. Nexgen
Cook's Music window is a tracker for MODs: patterns typed as trackers have them (the letter keys a piano, hex for the samples
and effects), the order they play in, samples from WAVs or from sound lines, MIDI and SID imported, and all of it heard as the engine
plays it: live, by `cook music play`, which holds a song playing on the computer's sound and takes what an editor tells it a
line at a time (`open`, `update` a song changed, taken in as it plays, `play ORDER ROW`, `stop`, `loop off|song|pattern|once`,
`mute CHANNEL 0|1`), saying `at ORDER ROW` as each row is heard.

A screen's music stops with it; `keep()` makes a voice play on as screens open and close, as a game's music does across its
menus, until it is stopped: `if (!Audio::kept.playing) Assets::sound("shared:music/night.mod").playMusic(0.8f, 1).keep();`.

Tracker music plays as any other sound: `Assets::sound("asset:tune.xm").playMusic()`. The engine plays MOD (ProTracker and
the like, 4 to 32 channels) and XM (FastTracker 2) itself, its patterns as it goes, so a whole song is the size of its
samples: small enough for the original Xbox. A song ends where it would go back to a part already played; looping, it plays
from its start again. Its effects are played as OpenMPT plays them (an XM as FastTracker 2 would, a MOD as ProTracker), but E0x (the Amiga's filter), EFx (invert loop) and ProTracker's own few quirks (its period limits, its one-shot loops). An XM plays a little quieter than a MOD, as OpenMPT has them, but one Nexgen wrote (the Music window, a MIDI or SID made into one) is as loud as the MOD it was. S3M and IT aren't read by the engine: the Music window opens an S3M as an XM, and a tracker (OpenMPT) saves either as one. The cook tool copies them as they are.

Everything on a bus can be heard through effects, each gliding to its new setting over the seconds given:

```cpp
Audio::lowPass(BusEffects, 600, 0.4f);     // muffled, as under water or through a wall; 20000 is clear again
Audio::highPass(BusEffects, 1000);         // thin, as a small radio
Audio::reverb(BusEffects, 0.7f, 0.9f);     // how much of the room, and how big it is
Audio::echo(BusEffects, 0.5f, 0.4f, 0.3f); // how loud, how late, and how much echoes again
Audio::bandPass(BusEffects, 900, 1);       // only what is near 900 Hz, an octave wide: a voice through a pipe
Audio::distortion(BusEffects, 0.7f);       // driven too hard, 0 to 1
Audio::chorus(BusMusic, 0.6f);             // a swaying copy, so that one sounds like several
Audio::flanger(BusEffects, 0.8f, 0.25f, 0.6f);  // a sweeping copy fed back: a jet's whoosh, a robot's voice
Audio::compressor(BusMusic, -18, 4);       // what is louder than -18 dB pressed down four times; 0 for none
Audio::equalizer(BusMusic, 6, -3, 4);      // lows, middle and highs, in dB
Audio::clearEffects();
```

A screen starts with none, and they go when it closes. The Sounds demo puts its pads in a room, a hall, a canyon, under water and
on the radio.

Sounds in space, from `playAt` or an entity's `sound`, are quieter further away and come from where they are. `Space::doppler = 1`
bends them as well, higher coming closer and lower going away, as a car or a siren passing is; more than 1 makes it plainer. A
camera that cuts somewhere new isn't taken for a speed. The Moves demo's drone is heard going by.

Music from one track to the next is a `Playlist`:

```cpp
Playlist@ list = Playlist();
list.add(Assets::sound("asset:one.ogg"));
list.add(Assets::sound("asset:two.ogg"));
list.shuffle = true;                // any but the last, each time
list.crossfade = 3;                 // each fades into the next over 3 seconds
list.play();
list.next();                        // now, over crossfade; previous(), stop(), index, paused, position and seconds too
```

It goes on by itself while its screen is on top, round again unless `loop` is false. The Music demo is one.

### Sound a script makes

`Samples` is sound as numbers, -1 to 1, written and read one at a time, and played like a sound: each play has a copy of its own.
`Assets::samples` reads a sound's own, to look at or change.

```cpp
Samples@ zap = Samples(12000);                      // a quarter of a second at 48000 a second, one channel
float p = 0;
for (uint i = 0; i < zap.frames; i++)
{
    float t = float(i) / zap.frames;
    p += (1800 - 1500 * t) * 6.2831853f / 48000;    // falling in pitch
    zap.set(i, sin(p) * (1 - t));                    // and fading
}
zap.play();
```

### Keeping sounds

`Samples` that a script made, changed or heard can be kept and sent as WAV files:

```cpp
string bytes = heard.wav();                        // a WAV file's bytes, 16 bits: for a Zip, the web, a save
heard.save("saved:voice.wav");                     // kept with the saves
Samples@ back = Assets::samples("saved:voice.wav");
Samples@ sent = Assets::samplesFrom(bytes);        // from a WAV's or an Ogg's bytes
```

### The microphone

```cpp
if (Microphone::listen())                   // the system's own, or a Communicator on the original Xbox
{
    meter = Microphone::level;              // how loud it is now, 0 to 1
    Samples@ heard = Microphone::heard();   // what it has heard since last asked, null if nothing
    if (heard !is null) heard.play(1, 0, 1.5f);   // played back, higher
}
Microphone::stop();
```

It hears 48,000 samples a second on a computer and 16,000 on the original Xbox, one channel, and keeps its last ten
seconds for `heard()` to take. On macOS the player is asked first. On a phone too: the first `listen()` asks them, and
is false until they say yes, so a game tries again now and then, as the showcase does each second.

On Windows, Linux and macOS, `Audio::devices()` and `Microphone::devices()` name what there is to play on and listen to,
and `Audio::device = name` and `Microphone::device = name` choose one, empty for the system's own. The engine doesn't
remember the choice, nor antialias: a game that lets the player choose keeps it itself, with `Save::set`, and sets it
again as it starts. The **Microphone** showcase shows how loud it is, keeps a few seconds while Accept is held, plays them
back high or low, and chooses among the microphones.

### Sounds from a line

A game made by `cook new` has `shared/sfx.as`, which makes a sound from a line that says how it goes:

```cpp
#include "shared:sfx.as"

Samples@ zap = Sfx::sound("saw 1400>180 0.22s vol 0.3 soft 0.3");   // null, and why in the log, if it can't be read
zap.play();
Sfx::coin().play();                                                   // one of those every game has, made once and kept
```

A line is words in any order: the wave (`square`, `sine`, `triangle`, `saw` or `noise`); a pitch in hertz, `440`, one sliding
to another, `260>720`, or notes in turn, `988,1319`, or the same by the notes' names, `A4`, `C4>C5`, `G4,E4,C4` (C4 is middle C;
with `#` or `b`, `F#3`, `Bb2`); how long, `0.18s`; `vol` how loud, `grit` noise mixed in, `soft` how dull,
`attack` seconds to come in, `fade` how it dies away (0 not at all, 1 evenly, 2 quickly at first), `vibrato` how much and how
fast it wobbles, `duty` a square's width, `seed` other noise. Noise at a pitch changes that often; `noise 0` is white.

Much of what the Commodore 64's SID chip did is there too: `tremolo 0.5 8` the loudness wobbling, how much (0 to 1) and how
fast; `fm 3.5 0.8` another wave, at 3.5 times the pitch, shaking this one's by 0.8 of a turn, for bells, zaps and electric
pianos; `pwm 0.3 4` a square's width swinging 0.3 either way of its duty, 4 times a second, the C64's swirling leads; `ring
2.5` the sound multiplied by a sine at 2.5 times the pitch, for metal and gongs; `arp 0,4,7 50` a chord in one voice, the note
and 4 and 7 semitones above it in turn 50 times a second; and `filter low 2000>200 0.7`, a resonant filter, `low`, `band` or
`high` pass, its cutoff in hertz sliding from one to the other (or steady, if one), and its resonance, 0 to 1, singing as it
nears 1: `saw C2 0.5s filter low 3000>150 0.85` is a SID bass.

`cook sound "<line>" out.wav` makes the same sound as a WAV, sample for sample; `cook sound --list` gives the lines of the ones
every game has (coin, jump, hurt, thud, crunch, step, win, lose, blip, select, open, pop, laser, explosion, powerup, ding,
alarm, c64, engine, zap, squelch, chord, gong, wah). Nexgen
Cook's Sounds window makes them by ear: start from one of those or from chance, move the sliders and hear it as it changes,
then copy it as script or save a WAV.

An `AudioStream` plays sound as it is written, for a synthesiser, a tracker or an emulator: write as much as there is `room` for
each frame. It holds so many seconds, as made; it is quiet while it has none, and plays out what it has after it is let go.

```cpp
AudioStream@ out = AudioStream(48000, 1, 0.1f);
array<float> chunk;

void update(float dt)
{
    chunk.resize(out.room);
    for (uint i = 0; i < chunk.length(); i++)
        chunk[i] = nextSample();
    out.write(chunk);
}
```

The Synth demo plays an arpeggio this way, with a laser made from `Samples`, through every effect.

### Video

Films are MPEG-1 with MP2 sound, in a `.mpg`, decoded as they play on every machine, the original Xbox included. ffmpeg makes
one from anything:

```
ffmpeg -i in.mp4 -c:v mpeg1video -q:v 4 -c:a mp2 -b:a 128k -format mpeg film.mpg
```

```cpp
Video@ film = Assets::video("asset:film.mpg");   // paused at its first picture
film.loop = true;
film.play();

void draw(Canvas@ c)
{
    c.image(film.picture, 0, 0, 1280, 720);      // an image like any other
}
```

It plays by itself while its screen is on top, with its sound, and pauses with the screen's other sounds while it is covered.
`pause()`, `stop()` (back to the start), `time`, `duration`, `done` and `volume` do what they say, and `film.picture` can go on
an entity or a model as well. Up to 1024 pixels a side; on the original Xbox, 640 by 360 or smaller keeps it smooth. The Video
demo shows one on the screen and on a card that turns.

## Input

Scripts ask for actions, not keys: `up`, `down`, `left`, `right`, `accept`, `cancel`, `fire`, `alternate` and `menu`. Players
can change every one except `menu`; the Settings demo shows how. `Input::move` gives a direction from keys, d-pad or stick.

On the original Xbox, a USB keyboard and mouse work too, through an adapter in a controller port or its bottom slot: keys,
typing and the mouse are read as they are on a computer, and the engine draws the pointer, since nothing else there does.
Where there is only a controller, the stick can move a pointer instead, and A click with it: the player chooses that in
Settings (`Input::stickPointer`, kept with the other settings), and a screen says it has a use for one with
`Input::wantsPointer = true`, as the scene editor does while editing. The stick and A then do nothing else, and a mouse
that moves takes over.

Pads rumble: `Input::rumble(0.6f, 0.2f)` shakes every pad for a fifth of a second, and `Input::rumbleMotors(heavy, light, seconds,
pad)` sets the slow, heavy motor and the quick, light one each. It stops when the engine's menu opens and when the screen changes,
and players can turn it off in Settings (`Input::rumbleOn`, kept with the other settings). On a phone the first player's is the
phone's own vibration, with the on-screen pad or without, at the stronger motor's strength; a pad connected to it shakes
itself, where Android can drive it. It stops while the game is behind another app.

Gamepads: XInput's on Windows, the kernel's gamepads on Linux and Apple's on macOS work as they are. Others, as a
PlayStation pad on Windows or a joystick on Linux, are read as they are and turned into the engine's buttons and sticks by a
line of SDL's gamecontrollerdb.txt. The engine knows PlayStation 4 and 5 pads itself; a `gamecontrollerdb.txt` in the game's
shared folder (the community's, or lines of your own) adds the rest as the engine starts, and `Input::addPadMapping(line)`
one at a time. A pad nothing knows is taken as the common layout: buttons 0 to 3 the four on its face, its first axes the sticks.

A touch screen's fingers, on Windows and Android: `Input::touches` is how many are down, `Input::touch(i)` where each is in design
units, in the order they came, `Input::touchId(i)` a number that stays with a finger while it is down, and
`Input::touchStarted(i)` whether it has just come down. The first finger is a mouse too, so menus and buttons work by touch.

Gestures are worked out from the fingers, each for one step, in design units:

```cpp
if (Input::doubleTapped) zoomTo(Input::tapPlace);
else if (Input::tapped) select(Input::tapPlace);
if (Input::longPressed) menuAt(Input::tapPlace);
Vec2 swipe = Input::swiped;              // which way and how far a quick flick went; nothing if none did
camera.zoom *= Input::pinch;             // two fingers: 1 the same, more apart, less together
camera.turn += Input::twist;             // degrees they turned round each other
camera.place -= Input::twoFingerMove;
```

Keys and buttons themselves, as they go down and up: `Input::keyPressed("F5")`, `keyReleased`, `mousePressed(b)` and
`mouseReleased(b)`, for the times an action won't do, such as a key to take a screenshot. The mouse has five buttons, the
back and forward ones at its side 3 and 4; `Input::wheelAcross` is the wheel tilted, or a touchpad swiped, sideways; and
`Input::mouse = Vec2(640, 360)` puts the pointer somewhere, on Windows, Linux and macOS.

On the original Xbox, the DVD kit's remote works too: its arrows, Select, Back and Menu are the actions, and
`Input::remote("play")` asks for any of its buttons by name.

### Recording and replaying

```cpp
Input::record();                          // every device, step by step, from now
string kept = Input::stopRecording();     // bytes, small: Files::write("run.rec", kept), or sent to someone
Input::replay(Files::read("run.rec"));    // every device does that again, whatever the player does, until it ends
```

The engine's steps are always the same length, so a game that is begun as it was when it was recorded (the same screen, the
same random seed) plays out the same again: a demo that runs itself, a bug to see again, a race against a ghost. Wheel, mouse
movement and typing are kept as what happened in each step, so a replay can begin at any time.

## Paths and noise

`Rect` and the tests beside it say whether things on the plane meet, without colliders: `contains` for the mouse over a button,
`overlaps`, `intersection` and `touchesCircle`, then `circlesTouch`, `insidePolygon`, `linesCross` and `lineHitsCircle` with
where they meet. `Vec2` and `Vec3` have `lerp`, `moveTowards`, `reflect`, `min` and `max`, and Vec3 `distance`, `angleTo` and
`rotated`; `inverseLerp`, `remap`, `wrap`, `moveTowards` and `deltaAngle` work on numbers.

A `Path` is a smooth way through points, passing through every one, for things to follow at a steady speed:

```cpp
Path@ track = Path({ Vec3(0, 0, 0), Vec3(10, 0, 4), Vec3(20, 2, 0), Vec3(10, 0, -6) }, true);   // a loop
float along = 0;

void update(float dt)
{
    along += 6 * dt;                                    // metres a second, however far apart the points are
    car.place = track.at(along);
    car.angles = Vec3(0, atan2(-track.direction(along).z, track.direction(along).x) * 57.3f, 0);
}
```

On the plane, give it `Vec2`s with `add` and ask `at2` and `direction2`. `nearest` says how far along it a place is closest.

`noise(x, y, z)` is smooth randomness, -1 to 1, with hills and dips about a unit apart and the same at the same place every time:
scale the place for bigger or smaller ones, and move through `z` for noise that changes over time. `fractalNoise` adds finer
layers, for land, clouds and fire; `noiseSeed` picks another pattern.

A `Curve` is a Bezier curve, as drawing programs make: it starts at its first control point, ends at its last, and is pulled
towards those between without passing through them. It is asked for by `t`, from 0 to 1:

```cpp
array<Vec2> controls = { Vec2(80, 400), Vec2(140, 130), Vec2(380, 120), Vec2(580, 380) };
Curve@ road = Curve(controls);
c.polyline(road.points(64), 6, Gray);              // 64 places along it, to draw
Vec2 at = road.at(t), heading = road.slope(t).normalized();
Curve@ middle = road.part(0.4f, 0.6f);             // a curve of its own
```

`triangulate` cuts a polygon, concave too, into triangles, three corner indices each, for `Canvas.mesh` or convex pieces for
physics; `isConvex` says whether it bulges out at every corner. A `Vec2` has `length`, `normalized`, `distance`, `angle`,
`rotated`, `perpendicular` and `cross`. `toLinear` and `toGamma` turn a colour into the light it stands for and back, to mix lights
as they really would.

## Coroutines and tweens

A coroutine is a function that can wait:

```cpp
void onEnter() { start(Coroutine(this.intro)); }

void intro()
{
    title.go(1, 0.5f, EaseOvershoot);
    wait(2);
    title.go(0, 0.3f);
    while (!title.done) nextUpdate();
    Screens::replace("game");
}
```

A `Tween` is a number that moves by itself. There is nothing to update: read `value` when drawing. `go()` starts from wherever
it is, so changing course never jumps.

## Threads

A coroutine shares the frame; a `Thread` doesn't. It runs a script file of its own, from its `void main()`, on a thread of its
own, in an engine of its own: strings, arrays, maths, Json, Data and Random, and nothing that draws, plays or loads. It shares
nothing with the screen but `Channel`s: text passed one way or the other, first in, first out. Channels of the same name are the
same, in every thread.

```cpp
// asset:worker.as
void main()
{
    Channel jobs("jobs"), results("results");
    while (!Worker::stopping)                    // true as the screen closes
    {
        string job = jobs.demand(0.5f);          // waits for one, here only
        if (!job.isEmpty()) results.push(work(job));
    }
}
```

```cpp
Thread@ worker = Thread("asset:worker.as");
Channel jobs("jobs"), results("results");

void onEnter() { worker.start(); jobs.push("level 3"); }

void update(float dt)
{
    string done;
    while (results.pop(done)) use(done);         // never waits
    if (!worker.error.isEmpty()) print(worker.error);
}
```

Numbers go as text and anything with parts as Json's. A thread is asked to stop, and waited for, when nothing holds it any more,
as its screen closes: its `demand` and `Worker::sleep` end at once, and long loops should look at `Worker::stopping`. Up to 8 at
once. `System::processors` says how many can truly run together: on the original Xbox one, so a thread there gets the time the
screen leaves. The Threads demo draws the Mandelbrot set this way while the screen turns smoothly.

## Networking

Nothing here waits: ask, and look each update at what has come. Who sends what is up to you, so never trust what arrives.

### Playing together

A `Room` is a game on the local network, or on the internet with a meeting place. One player hosts; others find it by the game's name and join.

```cpp
Room@ room = Room();

room.host("my game", "Sam");                  // or
room.find("my game");                         // ...and then, when room.found > 0,
room.join("my game", 0, "Alex");

Message@ m = Message();
m.writeInt(1);
m.writeVec2(position);
room.send(m, false);                          // false: quickly; true: for sure, and in order

for (Message@ m = room.receive(); m !is null; @m = room.receive())
    if (m.readInt() == 1)
        where[m.from] = m.readVec2();         // m.whole says whether it was all there
```

`room.state` is `RoomIn` once you are in, and `RoomLost` if the host goes. `arrived()` and `departed()` say who has come and gone. Use
quick messages for what is out of date in a moment, such as where things are, and sure ones for what happened.

### Shared entities

Rather than saying where everything is yourself, share it: the room keeps an entity of yours alike in every other copy of the
game, where it is, how it is turned, its frame, flip, alpha and whether it is shown, or in space its place, turn and animation.

```cpp
room.share(ship, "ship");                     // this player's; the kind says what to make of it elsewhere

Entity@ make(const string &in kind, int player)   // makes this game's copy of another player's
{
    Entity@ e = Scene::spawn(Vec2(0, 0));
    e.rect(46, 22, colorOf(player));
    return e;
}

void update(float dt)
{
    room.sync(Copy(this.make));               // once a frame
}
```

`sync` says where this player's are, 20 times a second, and moves the copies of everyone else's smoothly after theirs, going on
the way they were going for a moment if a message is late; one that jumps a long way is jumped, not glided. Copies are hidden
until it is known where they are. Whoever joins later is told of everything already shared, a copy goes when its original is
unshared or destroyed, and all of a player's go when they leave. `ownerOf(e)` says whose an entity is. This travels on the
room's own channel, alongside your messages, which still say everything else: who scored, what was picked up. A copy is placed
by its owner, so give it no body of its own. The Arena demo shares each player's ship and the sparks it leaves.

### Playing over the internet

Players on different networks meet at a **meeting place**: a machine every one of them can reach, such as a small server
somewhere, running the engine with `--meeting 27300` (no window, nothing else; it says now and then how many rooms and players
it has). Give it to a room before hosting, finding or joining:

```cpp
room.meet("games.example.com");               // or "1.2.3.4:27300"
room.host("my game", "Sam");                  // listed there, as well as on this network
```

`Net::meetingPlace` sets one for every room made after it. It is the game's: the engine doesn't keep it between runs, so a
game that lets the player choose a server saves it with `Save::set` and sets it again as it starts.

A room that is hosted is listed there; `find` asks it as well as the local network, and `foundFar(i)` says which were found
there. Joining one of those, the meeting place introduces the two players, so that each one's router lets the other's packets
in, and they play directly; if a router won't have it, the meeting place passes their packets on, between those two only and
only so much a second, and `relayed(player)` says so. A game can let the player choose a meeting place, as
`Net::meetingPlace`, which it keeps itself; every room meets there unless it is told otherwise. A room whose host has let its port
(27310) through the router can also be joined by address, as `room.join("my game", "games.example.com:27310", "Alex")`, with
no meeting place at all.

### The web

```cpp
Request@ request = Net::get("https://example.com/scores");

if (request.done && !request.failed)
    show(request.status, request.text);
```

Certificates are checked, against those in `media/engine/certificates.pem`: a server that can't be trusted is refused, and `error`
says why. An answer may be up to 4 MB. `Net::post` sends something.

A `WebSocket` stays open, for messages both ways with a web server: a chat, a lobby, scores as they change.

```cpp
WebSocket@ socket = WebSocket("wss://example.com/chat");

if (socket.connected)
    socket.send("hello");
string message;
while (socket.receive(message))
    show(message);
if (socket.closed)
    show(socket.error);
```

It connects, sends and reads on a thread of its own, so nothing waits; `wss://` is over TLS, its certificate checked as for `Net::get`.
Messages may be up to 4 MB, and pings are answered for you.

### Anything else

`Connection` is a stream of text over TCP, to a server or from those who connect to you; `Datagrams` sends short texts over UDP.

## The window and the system

On a computer, `Window` changes the window; on a console there is only the screen, `Window::available` is false, and changing it
does nothing:

```cpp
Window::fullscreen = true;                 // over the whole screen, without a border; Alt and Enter too, on Windows
Window::title = "Level 3";
Window::resize(1600, 900);                 // its inside, in pixels, while it isn't full-screen
Window::vsync = false;                     // as many frames as it can make; consoles always wait for the refresh
Window::antialias = AntialiasTaa;          // smooth edges in space: AntialiasFxaa, AntialiasMsaa, AntialiasTaa, or AntialiasOff
Window::hdr10 = Window::canHdr10;          // brighter than white on a display in HDR (see Light brighter than white)
Window::pointer = PointerHand;             // over a button; PointerText over a field, PointerCrosshair to aim
Window::pointerPicture(Assets::pixels("asset:sword.png"), 2, 2);   // a picture as the pointer, pointing from 2, 2
if (!Window::focused) pause();             // the player is in another window
Vec2 screen = Window::displaySize();       // the display it is on, in pixels; Window::displays says how many
float sharp = Window::dpiScale;            // 1.5 at 150%, 2 on a Retina display: for text the system's own size
if (Window::ask("Quit", "Leave without saving?")) Screens::home();   // the system's own box, waited for
Window::maximised = true;                  // fills the desktop, its frame still round it
Window::place = Vec2(100, 80);             // its top left on the desktop
Window::smallest(800, 450);                // the player can't make its inside smaller
Window::icon(Assets::pixels("asset:icon.png"));   // on its title and in the task bar; the Dock on macOS
float hz = Window::refreshRate;            // how often the display it is on refreshes: 60, 144; 0 where it can't be said
```

On Android the game fills the screen, under the camera's cut-out too, with the system's bars hidden until a swipe from an
edge shows them for a while. It is drawn with Vulkan: 1.3, or 1.1 with the extensions most phones have, where it draws with
render passes. The Back button is Escape, and a pad connected to the phone is a pad as anywhere else. A `field` tapped
brings up the phone's own keyboard, and what is typed on it is typed into the field, as on keys; the page moves up while
the field would be under it. A keyboard connected to the phone types too. While another app is
in front, the game waits, and `onSleep` and `onWake` are called. Its media are in its package. Its saves, and the
player's `own` files, are in the app's folder on the phone's shared storage, `Android/data/com.teamresurgent.nexgen/files`:
a computer sees it when the phone is plugged in over USB, and `adb pull` copies it, so nothing made on the phone is
lost. Uninstalling asks whether to keep it. A game of your own plays there too: make and cook it on a computer, then copy
its media folder, `game.json` and all, into that folder as `media`, and it is played in place of the package's.
Take the folder away to play the package's again. It starts on its side, either way up; `System::orientation` turns it upright (`OrientationPortrait`), or lets
it turn as the player turns it (`OrientationAny`), and the window's width and height follow once it has turned.

```cpp
System::orientation = OrientationPortrait;   // a game played upright; elsewhere nothing happens
```

In a browser, the game is a page: WebAssembly drawing with WebGL 2, one canvas filling the page, as sharp as the screen's
pixels. Its media come with it, and its saves are kept in the browser's own storage for the site, so they stay between
visits. Keys, the mouse, a pad (as the browser has it, with the standard layout) and fingers on a touch screen are as
anywhere else. On a phone, a `field` tapped brings up the phone's keyboard. `Window::fullscreen` asks the browser, which allows it only
just after the player has clicked or pressed something, so it happens at the next press if not at once.
`System::keepAwake` keeps the screen on where the browser can, and a pad's motors rumble where it has them. The browser's
Back is Escape, as a phone's is. Choosing a file or a folder opens the browser's own picker, and a file written where the
player chose is downloaded; files dropped on the page, notices and the clipboard work as on a desktop. The speakers and
microphones listed are the browser's, by their names once the player has let the page use the microphone. A page runs
on one thread, so the script's threads take turns with the game, a few milliseconds each frame: a thread that loops or
sleeps lets the game draw between its turns, and `join` waits as before.

On the network, a page has only what the browser gives it. `Net::get`, `Net::post` and `WebSocket` work, the browser
asking for them: what comes is there between frames, as elsewhere. A server must let pages from other sites ask (CORS), and
a page served over https can't reach http:// or ws://, but for `localhost`. A WebSocket's messages are sent as text, or as
bytes if they aren't UTF-8. Rooms, meeting places, `Connection`, `Datagrams` and FTP need sockets, which a page hasn't:
they return false and say why in the log. A picture asked for by its web address isn't loaded either, as a page can't
wait for it; `Net::get` can ask.

A screen played with a pad can have one drawn on a touch device where none is connected: a d-pad on the left, A, B, X
and Y on the right, the shoulders above them, and Back and Start low in the middle, faintly over the game. What is touched
on it is pad 0, as a real pad would be, so a game played with a pad plays the same on a phone; those touches aren't
touches to the game, nor clicks. A finger that comes down on a stick or the d-pad keeps it, wherever it slides, until it
is lifted. A pad connected, or keys used, hides it until the screen is touched again. `Input::touchPad` turns it on for
the screen, with the controls it wants, and a screen opened over it starts without one, unless `Input::touchPadStart` gives
every screen one; closing that screen brings back the choice of the one under it. `Input::touchDevice` says whether the game
is played on a touch screen: true on a phone, and set by code for a computer with one.

On a touch device a screen with no pad has a button in its top right corner instead, which is Escape, for the engine's
menu, so every screen can be left by touch; `Input::touchMenuButton = false` takes it away, for a game with its own, and
`Input::touchMenuShown` says whether it is drawn now, to leave the corner free. The engine's menu is chosen by a tap.

How the pad looks is the player's, kept with the other settings: `Input::touchPadSize` (0.75 to 1.5 of how it starts) and
`Input::touchPadOpacity` (0.2 to 1, how much of it shows), and `Input::touchClicks`, a click felt under the thumb as one
of its controls is pressed, a thing on the page is chosen by a tap, or the engine's menu is. The **Settings** showcase has them, on a touch device.

```cpp
Input::touchPadStart = TouchPadFull;    // every screen from now on, once for the whole game
Input::touchPad = TouchPadTwinSticks;   // this screen: or TouchPadDpad, TouchPadStick, TouchPadFull, TouchPadOff
if (Input::touchPadShown) hudBottom = 0.7f;   // keep what matters out from under it
```

`Window::antialias` smooths the edges of things in space, for every view; a game that lets the player choose keeps the choice itself, with `Save::set`: `AntialiasFxaa` by a
pass over each view once it is drawn, cheap and on every GPU with effects; `AntialiasMsaa` with four samples to a pixel on
Windows, Linux and macOS, the cleanest. A view whose look reads its depth (occlusion, reflections, focus, exposure) is smoothed
as by FXAA instead, and so is every view where the GPU can't. `AntialiasTaa` smooths over time: each frame is nudged by
a different part of a pixel, and each pixel takes in what was at the same place in the world last frame, found from how
far away it is and where the camera was, kept within the colours around it now so that what moves leaves little ghost. It
is as clean as MSAA, works with every look, and is what wires, fences and painted lines need to stop crawling as the camera
moves; what moves by itself is a little soft, unless `objectMotion` is on. It is for a view of the whole screen in perspective, on Windows, Linux,
macOS and the Xbox 360; other views, and GPUs that can't, are smoothed as by FXAA. Text and the interface stay sharp
whichever it is.

`Space::motionBlur` blurs everything along the way it moves across the screen as the camera moves: 1 as far as it moved
in a frame, 0 (as at first) not at all, up to 4. It needs what TAA needs, but not TAA itself, and isn't there with MSAA;
it is gone when the screen changes.

`Space::objectMotion = true` has both follow what moves by itself as well as the camera: a car, a ball, someone walking.
Up to 16 things on the screen that moved since last frame, those that show it most, are each taken as an upright ball
stretched round their box, as they are placed; a pixel whose place is inside one moved across the screen as its middle
did. TAA takes in where such a pixel was, so what moves stays sharp, and motion blur blurs it along its way while what
stands still stays sharp. A thing is followed as it moves as a whole, not its turning or its parts, and the blur stays
within its own outline. Off at first, and gone when the screen changes. The **Smooth** showcase is a yard of fences,
wires and a lattice tower, gone round with each of them in turn, and a ball rolling quickly past with the camera still.

The engine remembers the window as the player left it, as any program does: its size and place, whether it was maximised or
full-screen, and vsync. It opens so next time; a game that sets them as it starts sets them over that. Runs that are to be
repeated (`--frames`, `--demo`, `--tour`, `--hidden`, `--size`) open as they always do, and change nothing kept.

Which GPU draws is picked before the window opens, so before any script runs: the best this build has that starts, or
the one chosen last time, or `--gpu NAME` on the command line. A script lists them and chooses for the next start:

```cpp
array<string>@ all = App::gpus;      // the best first: "d3d11", "d3d12", "vulkan" on Windows; "vulkan", "opengl" on Linux; "metal", "opengl" on macOS
string now = App::gpu;               // what is drawing
App::gpu = "vulkan";                 // from the next start, kept with the engine's settings; "" for the best again
```

Any that won't start is passed over for the next. If a choice goes wrong, `nexgen --reset` puts the engine's settings back
to how they start (the GPU, the window, volume, bindings, rumble and the stick pointer) and leaves the game's own alone.

Vulkan, on Windows and on Linux (X11), draws all that Direct3D 11 does, the same to a few pixels: 2D, space and its
shadows, pictures drawn into, effects, blur, bloom, grading, `Space::hdr`, a view's look, many samples to a pixel and
particles on the GPU. It needs a GPU with Vulkan 1.3. Where the only Vulkan draws on the CPU (Mesa's lavapipe), it is
used only when asked for by name, so that OpenGL on the real GPU comes first. `NX_VULKAN_CHECK=1` in the environment turns
on Khronos' validation, where it is installed, and logs what it finds.

Metal, on macOS, draws the same as OpenGL there, from the same GLSL: glslang makes it SPIR-V, as for Vulkan, and
SPIRV-Cross makes that Metal's own shading language as the engine starts, compiled by the Mac itself (no Xcode needed).
It is the first choice on a Mac, with OpenGL after it, which Apple no longer improves. It traces rays as Vulkan does,
where the GPU can and macOS is 13 or later.

Direct3D 12, on Windows and in the UWP build (and so on the Xbox in Developer Mode), draws the same as Direct3D 11 from the
same shaders. `NX_D3D12_CHECK=1` turns on its debug layer, where the Graphics Tools are installed, and logs what it finds.

### The engine's settings

What the engine keeps is in the game's save file, beside the game's own: `<game>.sav`, named for the game's folder
(`showcase.sav`), as text in JSON, each value a string. From the first run it has every one of the engine's settings, each as
it starts if it wasn't there, so that a player (or a tester, or a UWP app, which takes no command line) can change them by
hand while the game isn't running. Runs to repeat (`--frames`, `--tour`, `--demo`, `--docs`) read it and write nothing.

| Where | The file |
| --- | --- |
| Windows | `%LOCALAPPDATA%\Nexgen\<game>.sav` |
| UWP, on Windows and the Xbox | the app's `LocalState` folder, beside `nexgen.log` |
| Linux | `$XDG_DATA_HOME/nexgen/<game>.sav`, or `~/.local/share/nexgen/<game>.sav` |
| macOS | `~/Library/Application Support/Nexgen/<game>.sav` |
| Xbox 360 | `game:\saves\<game>.sav` |
| Original Xbox | the title's own place on the hard disk (`T:`) |

| Setting | As it starts | What it is |
| --- | --- | --- |
| `gpu` | `""` | The GPU to draw with, by name (`d3d11`, `d3d12`, `vulkan`, `metal`, `opengl`); `""` for the best this build has. Read before the window opens. |
| `volume` | `"1.00"` | All sound, 0 to 1. |
| `volume0`, `volume1`, `volume2` | `"1.00"` | Sound effects, music, the interface's sounds, 0 to 1. |
| `bindings` | the game's | Each action's keys and buttons: `action=key,key,button,button;`, `None` where there is none. |
| `stickPointer` | `"0"` | `"1"`: a stick moves a pointer. |
| `rumble` | `"1"` | `"0"`: no rumble. |
| `window.size` | as it opens | Its inside in pixels, `"width height"`, while neither maximised nor full-screen. On a computer. |
| `window.place` | as it opens | Its top left, `"x y"`; not used where no display is any more. On a computer. |
| `window.maximised` | `"0"` | `"1"`: maximised. On a computer. |
| `window.fullscreen` | `"0"` | `"1"`: full-screen. On a computer. |
| `window.vsync` | `"1"` | `"0"`: drawn as soon as it can be, not waiting for the display. On a computer. |

Anything the engine can't read is left as it starts. `nexgen --reset` takes them all out of the file, and they are written
again as they start on the next run.

Who keeps what the player chooses: the engine keeps the GPU, the volumes, key and button bindings, rumble, the stick
pointer and the window. The game keeps everything else it lets the player choose, with `Save::set`, and sets it again as it starts: the
audio output and microphone, antialias, `Space::hdr` and `Space::exposure`, and the meeting place.

A picture as the pointer is the system's own on Windows and macOS; elsewhere the engine hides the system's and draws the
picture where it is, and on a console it is drawn instead of the arrow. Up to 256 pixels a side; null, or choosing a pointer,
goes back to the shapes.

On a computer, the system's own does more for a game:

```cpp
string name = System::chooseFile("Open a level", "json");   // its own dialog: the file is brought in as "own:level.json"
string text = Assets::read(name);                   // read as any of the player's own files are
array<string>@ pack = System::chooseFolder("Open a level pack");   // each file in a folder, brought in as "own:..."
if (System::chooseFile("Save the level", "json", true, "level.json") != "")
    System::writeChosen(text);                      // written there, where the player chose, and nowhere else
System::notify("Built", "The level is ready");      // a notice outside the window
System::keepAwake = true;                           // the screen stays on, for a film or a long wait
System::say("Level three");                         // the system's own voice; stopSaying() stops it
array<string>@ given = System::arguments;           // what followed -- on the command line: nexgen -- level3
int battery = Input::padBattery(0);                 // 0 to 100, or -1 for one on a cable
Input::rumbleTriggers(0.6f, 0, 0.15f);              // a kick in the left trigger, as an Xbox One pad has them
```

```cpp
void onSleep() { Save::set("level", "" + level); }  // the system is putting the game to sleep: keep what matters now
void onWake() { paused = true; }                     // and has woken it again, some time later
```

Dialogs are waited for, as the system's always are. On Windows they are its common dialogs, the notice a balloon from an
icon beside the clock, and the voice SAPI's; on macOS its panels, notices and voice; on Linux, zenity or kdialog,
notify-send, and spd-say or espeak-ng, if they are there. On UWP and the Xbox One they are its pickers, its toasts and
its voice. Pad batteries are told for Xbox pads on Windows and on UWP, and the triggers' motors turn there only. UWP
puts a game to sleep when it is left, and onSleep is the last chance to write: the engine writes its settings and saves
straight after it. While something is typed into there without a pad, the system's own keyboard is shown, and the page
moves up while what is typed into would be under it. `System::keepAwake` keeps the screen on, and so does a film playing,
anywhere. The **Desktop** showcase tries each, as its cards are pressed.

`System` is the same on every machine:

```cpp
System::clipboard = code;                  // copied, to paste elsewhere; a console keeps one of the game's own
string words = System::language;           // "en", "ja": which words to show; System::locale is "en-GB"
uint threads = System::processors;
System::open("https://example.com");       // in the browser, or a file in what opens it
int left = System::battery;                // 0 to 100, or -1 without one; System::charging
string now = System::clock(true);          // "4:55 pm", as the machine's clock is set; System::hour and minute too
```

On Linux the clipboard needs wl-copy, xclip or xsel, and messages zenity, kdialog or xmessage. The System demo has them all.

On Windows the window's frame is dark when Windows' apps are set to look dark, and changes when they do. Windows 11 lets a game
dress it to suit its look:

```cpp
Windows::titleLook = TitleDark;                     // or TitleLight; TitleSystem follows Windows, as it starts
if (Windows::titleColors)                           // Windows 11: colours, border and corners
{
    Windows::titleColor = Color(0.16f, 0.1f, 0.22f);  // the title bar; anything see-through puts back the system's
    Windows::titleTextColor = Color(1, 0.7f, 0.25f);
    Windows::borderColor = Color(1, 0.5f, 0.2f);      // or Windows::noBorder = true
    Windows::corners = CornersSquare;                 // CornersRound, CornersSmall, CornersSystem
}
if (Windows::backdrops)                             // Windows 11 from its 2022 update
    Windows::backdrop = BackdropMica;               // BackdropAcrylic, BackdropTabbed, BackdropNone
```

What a Windows can't do is left as it is, and nothing goes wrong asking; elsewhere they do nothing.

## What only an Xbox can do

`Xbox::available` is true on an original Xbox. Its temperatures, fan, light, tray, drives and files are there, as are ways out:

```cpp
if (Xbox::available)
{
    string cpu = formatInt(Xbox::cpuTemperature) + " C";
    array<string>@ games = Xbox::folders("E:\\Games");
    Xbox::launch("E:\\Games\\Thing\\default.xbe");   // or toDashboard(), toFirmware(), restart(), powerOff()
}
```

`Xbox::busRead` and `busWrite` reach anything on the SMBus, at any address, and check nothing: a wrong write to the console's
settings at 0xA8 can stop it starting. Elsewhere readings are -1 or empty and the rest do nothing.

Files can go to and from the console over the network. Nothing listens until it is asked to, and nothing can be changed unless
that is asked for too:

```cpp
Xbox::startFtp("xbox", password, false);             // drives E, F and G; true lets it write
```

Only machines on the same network are answered. FTP hides nothing from them, so start it when it is wanted and then `Xbox::stopFtp()`.

### Files, drives and disks on the original Xbox

Any drive's files, by the system's own handles:

```cpp
Xbox::File@ f = Xbox::open("E:\\UDATA\\notes.txt", true);   // to write: made if it isn't there
f.seek(f.size);
f.write("another line\n");
f.close();
string all = Xbox::open("E:\\UDATA\\notes.txt").read(65536);
Xbox::makeFolder("E:\\Backups");  Xbox::rename(from, to);  Xbox::remove(path);  Xbox::removeFolder(path);
bool there = Xbox::exists(path);  uint64 bytes = Xbox::fileSize(path);
f.flush();                                           // what was written goes to the disk now: before a save is "done"
array<int>@ when = Xbox::fileTime(path);             // last written, universal time; 0 made, 2 last read
Xbox::setFileTime(path, 1, 2026, 12, 2, 21, 0, 0);
uint attributes = Xbox::attributes(path);            // 1 read-only, 2 hidden, 4 system, 16 a folder, 32 archive
Xbox::setAttributes(path, attributes | 1);
```

FATX keeps times from 2000 on, to two seconds; an earlier one isn't set.

More drives: `Xbox::mount("H", "\\Device\\Harddisk0\\Partition8")` gives a partition, or a second disk, a letter, and it is
then a drive like any other; `unmount` takes it away. Memory units are mounted by the system: `Xbox::memoryUnits` has a bit for
each that is in (port * 2 + slot), `mountMemoryUnit(port, slot)` gives one a letter and says which, and `unmountMemoryUnit`
lets it go before it is taken out.

A whole disk as sectors, through the system's disk driver, and what is on it, in script: `#include "engine:disk.as"`.

```cpp
Xbox::Disk@ disk = Xbox::disk(0);                     // sectors of the size the disk says: 512 for a hard disk
string first = disk.read(0);
array<XboxPartition@>@ parts = xboxPartitions(disk);   // as the system has them
FatxInfo@ fatx = fatxInfo(disk, parts[0]);          // null if it isn't FATX
string model = Xbox::text(Xbox::Text::DiskModel);   // and DiskSerial, as the system read them
```

On the console's own disk, `xboxPartitions` asks the system where each partition is (`Xbox::partition`), as its firmware
set them up: some firmware keeps a table at the start of the disk, and some, as Cerbios does, decides by its own settings,
leaving none there. `xboxPartitionsOnDisk` reads only what the disk says: its table, or the usual seven.

`Xbox::Disk(bytes, sectorSize)` is a picture of a disk in memory, on any machine: what the library reads on the console it reads
there too, for tools and for tests. `engine:ata.as` asks a drive itself, by its registers over the ports: `ataIdentify()` its
model, size and whether it is locked, `ataHealth()` and `ataTemperature()` its SMART, `ataStandby()` and `ataPowerMode()`.

Ports and memory, as the console maps them:

```cpp
uint id = Xbox::portIn(0xEE);                       // ports of 1, 2 or 4 bytes; portOut to write
uint word = Xbox::peek(0xFF000000);                 // memory: the flash from 0xFF000000; poke to write
string flash = Xbox::peekBytes(0xFF000000, 1048576);
if (Xbox::readable(address, 4)) ...                 // and writable: whether it is mapped, to read or to write
uint at = Xbox::mapPhysical(0xFED00000, 4096);       // physical memory or a chip's registers, uncached, for peek and poke
Xbox::unmapPhysical(at, 4096);
uint physical = Xbox::physicalOf(at);
```

An address that isn't mapped would stop the console, so `peek` gives 0 for it, `poke` writes nothing and says false, and
`peekBytes` stops where the mapping does. That is all they check: they do what they are asked, on drive C, the disk's first
sectors, the flash, the settings and the SMBus alike. What could stop a console starting is the game's or tool's to ask about
first, in its own words.

### The original Xbox's settings, and what it is

The dashboard's settings are raw by the system's index (`Xbox::setting(7)` the language, `0xFFFF` all 256 bytes of the
EEPROM) and saved with `Xbox::setSetting`. `#include "engine:settings.as"` reads and writes them by name:

```cpp
XboxSettings@ s = xboxSettings();                   // language, video, audio, time zone, parental control, DVD region
s.hd720p = true;
saveXboxSettings(s);                                // only what changed is written
XboxNetwork@ net = xboxNetwork();                   // as saved: DHCP or fixed, the addresses; saveXboxNetwork, then
Xbox::restartNetwork();                             // ...the network starts again with them
string what = xboxRevision() + ", " + xboxEncoder();   // "1.4 or 1.5, Focus"
XboxClocks@ clocks = xboxClocks();                  // the processor, its bus, memory and graphics, in MHz
XboxRefurb@ r = xboxRefurb();                       // how many times it has been turned on, and since when
```

More of the console:

```cpp
Xbox::formatMemoryUnit(0, 0);                       // as the dashboard does: one that won't mount too
array<int>@ now = Xbox::universalTime();            // and Xbox::setClock(2026, 11, 30, 21, 0, 0)
Xbox::launch("E:\\Games\\Other\\default.xbe", data); // up to 3072 bytes, which it finds in Xbox::launchData
Xbox::toDashboard(3, 8);                            // at a page: the settings, at video
if (Xbox::shuttingDown) save();                     // the power button was pressed
int kind = Xbox::padKind(0);                        // 1 a controller, 0x10 a wheel, 0x50 a light gun, 0x80 a dance pad
setXboxPicture(1.1f, 1.0f, 1.0f);                   // brightness, contrast, gamma, through Xbox::setGamma
Xbox::setTelevisionFilters(2, true);                // less flicker, softer
setXboxVideoMode(xboxVideoModes()[1]);              // those the dashboard allows on the cable that is in: 720p, say
```

`Xbox::memoryMegabytes`, `link` (the cable and its speed), `powerDownIn`, `pciRead`, `msr` and `refurb` are there for what
these are made of. Sound follows the dashboard's own speaker setting, as DirectSound does by itself. The **Console** showcase
reads all of this and changes nothing.

What the kernel itself has, as the 360 says it too:

```cpp
array<string>@ devices = Xbox::devices();           // "Harddisk0", "CdRom0", "MU_0"...
array<string>@ letters = Xbox::drives();            // the letters the kernel links, whoever mounted them
string where = Xbox::mounted("Z");                  // "\\Device\\Harddisk0\\Partition4"
string label, system;
uint serial;
Xbox::volume("E", label, serial, system);           // "FATX"; "GDFX" for a game disc
uint64 free = Xbox::memory(Xbox::Memory::Free);     // and Total, Committed, Reserved, Pool, Stacks, Images, Cache
uint64 on = Xbox::uptime;                           // milliseconds; and Xbox::threads, Xbox::handles
Xbox::setFileCache(1024);                           // kilobytes of files kept; Xbox::fileCache says
uint kept = Xbox::keepMemory(65536);                // stays when another title is launched
Xbox::launch("E:\\Games\\Next\\default.xbe", formatUInt(Xbox::physicalOf(kept)));   // which maps it with mapPhysical
```

`Xbox::setScratch(bits)` sets the system controller's scratch bits, raw, which the firmware reads when it starts again, and
`Xbox::secureTrayEject()` makes opening the tray restart the console. These were tried in xemu; memory kept across a
launch has been read back through its physical address there, though not yet from another title.

`Xbox::portSteps` runs a list of port reads, writes and waits as one, with the disk's interrupt held off, so that the system's
own driver doesn't come between them: `engine:ata.as` is made of them. Talking to a drive this way goes round the driver all the
same, so a command can arrive while the driver has one under way, which it then has to give up and try again: the **Disks**
showcase reads only through the driver. Writing, formatting and raw commands have been tried on pictures of disks, not yet on a
console.

### The Xbox 360

`Xbox360` has the 360's own: its temperatures, tray and ring of light, as before, and now its drives, players, pads and
the system's boxes. Drives are mounted by name, and then their files are as on the original, in `Xbox360::File`, with the
same flushing, times and attributes:

```cpp
Xbox360::mount("hdd", "\\Device\\Harddisk0\\Partition1");     // "usb0" for "\\Device\\Mass0"
uint free = Xbox360::driveFree("hdd");
array<string>@ folders = Xbox360::folders("hdd:\\");
Xbox360::File@ f = Xbox360::open("hdd:\\Notes\\a.txt", true);
if (Xbox360::guideOpen) pause();                    // the system's guide is over the game
if (Xbox360::playerMusic) music.volume = 0;         // the player's own music, from the guide
string name = Xbox360::playerName(1);               // and signedIn, playerId, playerPicture: players 0 to 3
int kind = Xbox360::padKind(0);                     // 1 a controller, 2 a wheel, 6 a guitar, 8 drums
```

The 360's FATX keeps only one attribute, hidden: read-only, system and archive are taken and then lost.

Its memory is looked at as the original's is, with `Xbox360::peek`, `poke`, `peekBytes`, `readable`, `writable` and
`physicalOf`, in what the 360 maps for a title. Physical memory can't be mapped there: the hypervisor keeps it.

The console says what it is, what it is set to and what it has, as the original does:

```cpp
string cable = Xbox360::text(Xbox360::Text::Cable);   // and Kernel, Region, Language, Video, Player, Ethernet, Graphics, Hardware
string language = Xbox360::setting(3, 9);           // a setting, raw, by the kernel's category and number
array<int>@ now = Xbox360::universalTime();         // and setClock(year, month, day, hour, minute, second)
uint64 free = Xbox360::memory(Xbox360::Memory::Free);   // and Total, Physical, Virtual, Pool, Stacks, Images, Cache
uint64 on = Xbox360::uptime;                        // milliseconds since it was turned on
Xbox360::launch("game:\\Other\\default.xex", data);   // the other title finds data in Xbox360::launchData
array<string>@ devices = Xbox360::devices();        // "Harddisk0", "Mass0", "CdRom0"...: what mount takes
array<string>@ drives = Xbox360::drives();          // the title's drives by name; mounted(name) says where each goes
string label, system;
uint serial;
Xbox360::volume("game", label, serial, system);     // "FATX"; "STFS" for a save package
Xbox360::Disk@ disk = Xbox360::disk(0);             // the hard disk as sectors; 1 to 3 USB storage
```

The settings that are secrets aren't given: the reset key, Live's credentials, the parental code and its hint, and the
media centre's keys. The console's serial number is kept with its keys, so there is none. All of this has been read on a
360 development kit, and launching with data tried there; setting the clock and USB disks haven't been yet.

What only one console has is in its own namespace, types too (`Xbox::Disk`, `Xbox::PortStep`, `Xbox::Text`); what both have
is in each (`Xbox::File` and `Xbox360::File`, `Xbox::Tray` and `Xbox360::Tray`). Values are written with their type, as
`Xbox::Text::Kernel` or `Xbox360::Tray::Open`.

The system's own boxes go on while the game does: one is started, and then `asked` says when it is done.

```cpp
Xbox360::askText("Your name", "As it will be shown", "Player", 24);   // its keyboard
Xbox360::askChoice("Save?", "Keep what you have?", buttons);          // its message, up to three buttons
Xbox360::askStorage(4);                             // where to keep saves, with 4 MB free...
...
if (Xbox360::asked == 1) name = Xbox360::answer;    // ...or Xbox360::choice, Xbox360::storage
Xbox360::useStorage(Xbox360::storage);              // saves go there from now on
```

More of the 360's own, raw:

```cpp
uint kind;
string invert = Xbox360::profileSetting(0, id, kind);  // by the SDK's own id (XPROFILE_...): bytes, and their kind
Xbox360::setProfileSetting(0, titleSpecific1, bytes);  // the title's own, about 1 KB, which go with the profile
string packed = Xbox360::compress(bytes);           // LZX; decompress(packed, size) back
if (Xbox360::startKinect() && Xbox360::readKinect() != 0)
    array<Vec3>@ body = Xbox360::joints(0);         // twenty joints, in metres from the sensor; jointsSure how sure
Xbox360::showAvatar(0, 40, 40, 200, 400);           // player 1's avatar, by the system's renderer, over this frame
Xbox360::animateAvatar(0, 8);                       // waving, one of the system's own
if (Xbox360::startVoice())                          // chat voice through headsets
    send(Xbox360::xuid(0), Xbox360::voiceData(0));  // what was said, to send; the other console calls hearVoice(xuid, data)
bool wireless = (Xbox360::padFlags(0) & 0x2) != 0;  // and 0x4 a headset port, 0x8 a chatpad's
bool caps = (Xbox360::keyLocks & 1) != 0;           // the chatpad's caps lock; 2 num lock
Xbox360::screenSaver = false;                       // while a film plays, or a dance game is danced
uint speakers = Xbox360::speakers;                  // 0x10001: surround, and Dolby Digital
```

The Xbox Live Vision camera sends frames, takes stills, and is set up raw:

```cpp
if (Xbox360::cameraState == 2 && Xbox360::startCamera(320, 240))
    ...
Pixels@ frame = Xbox360::cameraFrame();             // each update: the newest, or null
Pixels@ still = Xbox360::cameraSnapshot(1280, 960);
Xbox360::setCameraSetting(102, 40);                 // by the SDK's id: 102 brightness, 103 contrast...
Xbox360::cameraView(2, 100, 0);                     // twice as near, looking right of the middle
```

Pad flags and speakers have been read on a 360 development kit. Its camera library starts there, but no camera has been
plugged in yet, nor a chatpad. A pad's battery, the voice-chat ducker and turning the picture off have no call in the
SDK, only kernel entries no header describes, so they're left out.

An XMV or WMV film is opened as any other, with `Assets::video`, and its own player draws each frame into the picture;
its sound goes out by itself. Films play on a 360 development kit, 1280 by 720 at 24 a second, as does the system's
keyboard; in Xenia a film stops after its first frames. A signed-in player's name, xuid, gamer pictures (64 by 64 and
32 by 32) and avatar show on a 360 development kit; Xenia leaves them out. Chat voice also needs a headset, and Kinect
its sensor, and neither has been tried on a console yet.

`Xbox360::smc(request)` sends sixteen bytes to the system controller and gives back its sixteen, checking nothing. The
network is the same as everywhere else's on the 360 too. The **Xbox 360** showcase reads all of this, and shows the keyboard
and message box.

## Saving

```cpp
Save::set("best", formatInt(score));
int best = int(parseInt(Save::get("best", "0")));
```

`Save` keeps short settings and scores. Longer text a game makes goes in `Files`, kept with the saves for all its screens, on
consoles too: a log, a replay, a level the player made. Names are short and plain, as `log.txt`, and each holds up to a megabyte.

```cpp
Files::append("log.txt", "reached level " + level + "\n");
array<string>@ lines = Files::lines("log.txt");
for (uint i = 0; i < Files::list().length(); i++) { /* every file the game has */ }
double when = Files::modified("log.txt");           // seconds since 1970
```

## Files and JSON

`Json` reads and makes JSON. What isn't there is null, and can be asked things all the same:

```cpp
Json j;
string error;
if (j.parse(Assets::read("asset:level.json"), error))
{
    float x = float(j["player"]["place"][0].number());
    Vec3 at = j["door"].vec3();                      // [x, y, z]
}
j.set("score", 40);                                  // text, flags, places, colours and other Json too
Assets::write("asset:level.json", j.write());
```

`Assets::write` writes only a screen's own `asset:` files that end in `.json`, or an `own:` one of its own name. With `--dev` it is the file in the media; otherwise
it is kept with the saves, on consoles too, and `Assets::read` and `Space::load` read that one from then on. `Assets::forget` goes
back to the one that came with the screen.

### Bytes

A string holds any bytes, and `Data` works on them: `compress` and `uncompress` in zlib's format, which most languages read;
`md5`, `sha1` and `sha256`, fingerprints as hex digits; `base64` and `unbase64`, `hex` and `unhex`, to carry bytes as text.

```cpp
string packed = Data::base64(Data::compress(level.write()));   // small enough to share as a code
string sum = Data::sha256(Assets::read("asset:level.json"));  // has it changed?
```

`gzip` and `gunzip` make and read `.gz` files; `deflate` and `inflate` are the same with nothing round it, as some servers and
formats want; `crc32` is the check that zip, gzip and PNG files keep.

`Packed` lays numbers and text out in bytes as a file format or another program wants them, and reads them back in the same
order: bytes, 16, 32 and 64-bit whole numbers, floats, doubles, text that ends in a zero or fills so many bytes. It is
little-endian unless `bigEndian` is set. `whole` is false if more was read than there was.

```cpp
Packed header(Assets::read("asset:level.bin"));
uint magic = header.readU32();
int width = header.readI16(), height = header.readI16();
string name = header.readFixed(16);
```

A `Zip` reads a zip file's files, or puts some together to make one: a level pack, a player's mod, a save with its pictures.
`Assets::pixelsFrom` turns a picture's bytes, from a zip or anywhere else, into `Pixels`:

```cpp
Zip pack(Assets::read("own:mod.zip"));
for (uint i = 0; i < pack.count; i++)
    if (pack.name(i).findLast(".png") > 0)
        pictures.insertLast(Assets::pixelsFrom(pack.read(pack.name(i))));

Zip out;
out.add("level.json", level.write());
out.add("shot.png", App::screenshot().png());
string file = out.bytes;                           // any zip program opens it
```

### Random numbers from a seed

`random()` and `randomInt` share one generator. A `Random` is one of a script's own: the same seed gives the same numbers in the
same order on every machine, for a world made from a number, a replay, or the same deal twice. `normal(mean, deviation)` is mostly
near the mean and seldom far from it, in a bell curve; `randomNormal` is the same from the shared one. `state` is where it has got
to, as text to keep in a save and give back.

```cpp
Random r(seed);
float height = r.normal(1.7f, 0.1f);
int card = r.randomInt(0, 51);
```

## On the original Xbox

- 64 MB in all. Images and fonts may take 20 MB and sounds 6 MB by default.
- A scene may have 4096 entities and 1500 particles at once; elsewhere 16384 and 8000.
- Build the disc with the cook tool, which makes images a quarter to an eighth of the size in memory and sounds a quarter,
  under the same names.
- A model's own pictures are halved down to 512 by 512 as it loads, so that a head with eight of 1024 fits.
- Three dimensions use the fixed pipeline: lights are worked out at corners, so give a floor plenty of squares. Ray-marched shapes
  become triangles. Effects are stand-ins.
- Live reload works with a `dev` folder beside the title: copy changed scripts to the console over the network and the screen
  reloads. The debugger works over the network too: put a `debug` folder there, or call `App::debugger()`, and attach to the
  console's address.
