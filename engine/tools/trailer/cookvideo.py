"""Writes engine/tools/trailer/cookvideo.json, "What's been cooking, in cook": the cook tool and Nexgen Cook, on the retro
synthwave by playsound (115.4 beats a minute, 2:37), played as it is and faded out at its end. Its sections:

    0 to 11.60       the opening: the logo, and the title over the font window
    11.60 to 78.15   fonts: from anything, merged, outlines and pixels drawn by hand, effects, fitting, kerning
    78.15 to 82.30   the break: a game of your own
    82.30 to 99.46   cook new: the window, and the templates' title screens
    99.46 to 117.14  loudest: the template games, and one on the original Xbox
    117.14 to 148.33 the rest: the engine's fonts, everything at once, and the version
    148.33 on        its tail: where to find it, as the music fades

Its footage is in build/cook-video/footage: ui- clips are Nexgen Cook's windows, recorded headless a frame at a time;
t- clips the templates' games and e- clips the engine, recorded with tools/record/record.py; og- from the original Xbox.
"""
import json
import os

BPM = 115.4
BEAT = 60 / BPM


def clip(name, at, beats, way='cut', **more):
    # Recordings of the engine begin with the menu fading out; Nexgen Cook's and the Xbox's don't.
    assert at >= 2.5 or name.startswith(('ui-', 'og-')), name
    s = {'clip': name + '.mp4', 'from': at, 'beats': beats, 'in': way}
    s.update(more)
    return s


def feature(name, at, beats, way, caption, sub, **more):
    return clip(name, at, beats, way, caption=caption, captionSub=sub, **more)


def until(shot, t):
    shot = dict(shot)
    shot.pop('beats', None)
    shot['to'] = t
    return shot


opening = [
    {'to': 11.60 - 12 * BEAT, 'logo': 'build/trailer/team-resurgent.png', 'logoSize': 0.62, 'logoY': 0.42, 'logoIn': 0.5, 'logoFade': 3,
     'zoom': [1.0, 1.0], 'title': 'P  R  E  S  E  N  T  S', 'titleSize': 38, 'titleY': 0.83, 'textIn': 3, 'textOut': 8, 'titleColor': '0xE848DF', 'titleDrift': 0},
    clip('ui-font-grid', 0.6, 12, 'fade', speed=0.6, grade='dark', zoom=[1.15, 1.3], focus=[0.55, 0.55], inBeats=2,
         mark="WHAT'S BEEN COOKING", markSize=104, markY=0.47, markIn=1, sub='in cook', subSize=44),
]
fonts = [
    {'beats': 4, 'in': 'flash', 'inBeats': 0.5, 'title': 'FONTS', 'titleSize': 110, 'sub': 'For the engine, from anything', 'textIn': 0.3},
    feature('ui-font-grid', 1.2, 8, 'glitch', 'FONTS FROM ANYTHING', 'TrueType, OpenType, WOFF, WOFF 2, BDF, PSF, BMFont, .fon and pictures', zoom=[1.0, 1.12]),
    feature('ui-merge', 0.2, 8, 'slide', 'MERGED', 'Letters from one font, symbols from another', zoom=[1.05, 1.2], focus=[0.5, 0.45]),
    clip('ui-merge', 2.6, 6, 'glitch', zoom=[1.3, 1.4], focus=[0.55, 0.5]),
    feature('ui-outline', 0.6, 10, 'zoom', 'A GLYPH EDITOR', 'Points, curves, cubic curves and holes', zoom=[1.45, 1.6], focus=[0.5, 0.52]),
    feature('ui-pixels', 0.2, 14, 'glitch', 'AND PIXELS', 'Pen, fill, a wand by closeness, gradients, outlines, shadows', zoom=[1.45, 1.55], focus=[0.42, 0.55]),
    feature('ui-picture', 0.2, 6, 'flash', 'PICTURES INTO GLYPHS', 'Pasted or opened, their soft edges kept', speed=0.7, zoom=[1.4, 1.5], focus=[0.5, 0.52]),
    feature('e-zsoft', 3, 8, 'dissolve', 'IN THE ENGINE', 'Glyphs in colour, with alpha, on every platform', zoom=[1.1, 1.25], focus=[0.35, 0.3]),
    feature('ui-font-fx', 0.2, 12, 'glitch', 'A WHOLE FONT AT ONCE', 'Pixels of one size, a gradient down the line, an outline, a shadow', zoom=[1.2, 1.35], focus=[0.6, 0.5]),
    feature('e-zfx', 3, 8, 'flash', 'TITLE FONTS', 'From a plain one, in a moment', zoom=[1.25, 1.4], focus=[0.5, 0.35]),
    feature('e-zfit', 3, 8, 'wipe', 'FITTED TO THE PIXELS', 'As hinting does: even stems, square corners', zoom=[1.1, 1.2], focus=[0.3, 0.5]),
    feature('ui-kerning', 0.3, 10, 'slide', 'KERNING', 'Every pair, to see, change and add to', zoom=[1.35, 1.45], focus=[0.2, 0.9]),
    {'beats': 8, 'in': 'glitch', 'inBeats': 0.5, 'title': 'cook font --fit -B 16 Arial.ttf game.sfn', 'titleSize': 66,
     'sub': 'All of it from the command line too, for scripts and builds', 'textIn': 0.3},
] + [clip(n, f, 2, 'glitch', zoom=[1.3, 1.35], focus=[0.5, 0.5]) for n, f in [('ui-pixels', 4.5), ('ui-font-fx', 3.8), ('ui-outline', 2.2), ('ui-kerning', 3.2),
                                                                         ('e-zfx', 6), ('ui-merge', 4), ('e-zsoft', 6), ('ui-picture', 1.2)]]
fonts.append(until(clip('e-zfx', 8, 1, 'glitch', zoom=[1.4, 1.45], focus=[0.5, 0.3]), 78.15))
breaker = [
    {'to': 82.30, 'in': 'fade', 'inBeats': 1, 'title': 'A GAME OF YOUR OWN', 'titleSize': 96, 'sub': 'Started in a moment', 'textIn': 0.5},
]
games = [
    feature('ui-newgame', 0.3, 12, 'flash', 'COOK NEW', 'A game to start from: six templates', inBeats=0.5, zoom=[1.35, 1.45], focus=[0.12, 0.12]),
    feature('t-2d-all', 2.6, 6, 'glitch', 'TWO D', 'Drawn on the canvas'),
    feature('t-3d-all', 2.6, 6, 'glitch', 'THREE D', 'In space, of simple shapes'),
    feature('t-menus-all', 11.5, 6, 'slide', 'MENUS', 'A title, options kept between runs, credits'),
]
games.append(until(clip('t-menus-all', 22, 1, 'glitch'), 99.46))
loudest = [
    feature('t-platformer-play', 3, 8, 'flash', 'PLATFORMER', 'A level of rows of letters', inBeats=0.5),
    feature('t-topdown-play', 3, 8, 'glitch', 'TOP DOWN', 'Keys, doors, slimes and stairs', zoom=[1.1, 1.2]),
    feature('t-3d-play', 4, 4, 'zoom', 'GEMS IN A YARD', 'Crates to push about'),
    feature('og-platformer', 9, 8, 'flash', 'ON THE ORIGINAL XBOX', 'Every template, on every platform', fit=1),
] + [clip(n, f, 1, 'glitch') for n, f in [('t-2d-play', 6), ('t-platformer-play', 7), ('t-topdown-play', 8), ('t-3d-play', 8), ('t-menus-options', 6)]]
loudest.append(until(clip('t-platformer-play', 9, 1, 'glitch'), 117.14))
rest = [
    {'mosaic': [{'file': n + '.mp4', 'from': f} for n, f in [('ui-pixels', 0.1), ('t-platformer-play', 5), ('e-zfx', 3), ('t-topdown-play', 5),
                                                   ('ui-newgame', 1.5), ('t-3d-play', 5), ('e-zsoft', 3), ('t-2d-play', 5),
                                                   ('og-platformer', 8), ('e-zfit', 3), ('t-menus-all', 11), ('t-3d-play', 2.6)]],
     'columns': 4, 'beats': 16, 'in': 'flash', 'inBeats': 0.5, 'title': 'ALL IN COOK', 'titleSize': 96, 'titleY': 0.5,
     'sub': 'The command, and Nexgen Cook, its window', 'textIn': 1},
    feature('e-zsoft', 3.5, 8, 'dissolve', 'EVERY CHARACTER A FONT HAS', 'Beyond Latin-1, with kerning, in the engine', zoom=[1.3, 1.4], focus=[0.2, 0.3]),
    feature('ui-font-grid', 2.5, 8, 'dissolve', 'FOR EVERY OS', 'Windows, macOS and Linux, x64 and arm64', zoom=[1.1, 1.0]),
    {'beats': 8, 'in': 'flash', 'inBeats': 0.5, 'mark': 'NEXGEN 1.0.2', 'markSize': 130, 'markY': 0.45, 'markIn': 0.5,
     'sub': 'Versioned, and released', 'subSize': 40, 'title': ' ', 'titleY': 0.56, 'textIn': 1.5},
]
rest.append(until({'image': 'build/trailer/splash.png', 'fit': 0.84, 'fitY': 0.35, 'zoom': [1.08, 1.0], 'sweep': True, 'sweepAt': 1, 'sweepBeats': 6,
                   'in': 'flash', 'inBeats': 0.5, 'mark': 'STILL COOKING', 'markSize': 120, 'markY': 0.775, 'markIn': 1}, 148.33))
ending = [
    {'to': 152.8, 'in': 'fade', 'inBeats': 2, 'title': 'github.com/Team-Resurgent/NexgenRedux', 'titleSize': 60, 'titleY': 0.46,
     'sub': 'Open source, made for the community', 'subSize': 34, 'textIn': 1},
]

# Each section's own shots must end at its edge.
t = opening[0]['to']
for name, group, edge in [('opening', opening[1:], 11.60), ('fonts', fonts, 78.15), ('break', breaker, 82.30), ('games', games, 99.46),
                          ('loudest', loudest, 117.14), ('rest', rest, 148.33)]:
    for s in group:
        if 'beats' in s:
            t += s['beats'] * BEAT
        else:
            assert s['to'] > t + 0.3, (name, s['to'], t)
            t = s['to']
    print('%-8s ends at %.2f (its edge %.2f)' % (name, t, edge))
    assert abs(t - edge) < 0.02, name

shots = opening + fonts + breaker + games + loudest + rest + ending

# Every clip long enough for its slot: one that runs out stops the video there.
import subprocess
here = os.path.dirname(os.path.abspath(__file__))
footage = os.path.join(here, '..', '..', '..', 'build', 'cook-video', 'footage')
start, short = opening[0]['to'], []
for s in shots[1:]:
    length = s['beats'] * BEAT if 'beats' in s else s['to'] - start
    start += length
    if 'clip' in s and os.path.exists(os.path.join(footage, s['clip'])):
        have = float(subprocess.run(['ffprobe', '-v', 'error', '-show_entries', 'format=duration', '-of', 'csv=p=0', os.path.join(footage, s['clip'])],
                                    capture_output=True, text=True).stdout)
        need = s['from'] + (length + 1) * s.get('speed', 1)
        if need > have:
            short.append('%s from %.1f needs %.1f s, has %.1f' % (s['clip'], s['from'], need, have))
    for tile in s.get('mosaic', []):
        path = os.path.join(footage, tile['file'])
        have = float(subprocess.run(['ffprobe', '-v', 'error', '-show_entries', 'format=duration', '-of', 'csv=p=0', path], capture_output=True, text=True).stdout)
        if tile['from'] + length + 1 > have:
            short.append('mosaic tile %s from %.1f needs %.1f s, has %.1f' % (tile['file'], tile['from'], tile['from'] + length + 1, have))
for line in short:
    print('too short:', line)
cfg = {
    'output': 'build/nexgen-cook-video.mp4',
    'shots folder': 'cook-video-shots',
    'footage': 'build/cook-video/footage',
    'size': [1920, 1080],
    'fps': 30,
    'font': 'C:/Windows/Fonts/bahnschrift.ttf',
    'fontBold': 'C:/Windows/Fonts/bahnschrift.ttf',
    'music': {'file': 'C:/Users/eq2k/Downloads/playsound-retro-synthwave-full-version-176296.mp3', 'bpm': BPM,
              'parts': [[0, 153.4]], 'end': 153.4, 'fadeIn': 0.5, 'fadeOut': 5},
    'look': {'letterbox': 0.11, 'grain': 6, 'vignette': True, 'fadeOut': 2},
    'shots': shots,
}
json.dump(cfg, open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'cookvideo.json'), 'w', encoding='utf-8'), indent=2, ensure_ascii=False)
print('shots', len(shots))
