"""Records every demo, with the sound, as a video. Windows only; nothing is shown or heard meanwhile.

    python tools/record/record.py <nexgen.exe> <video.mp4> [seconds for each demo] [screen] [--play] [-- game's own]

--play records a game as it plays instead, from its home screen (or the screen given), for so many seconds or until it
stops itself: for a game whose home is the game, which has no tiles for the demos to go round. What follows -- goes to
the game (System::arguments), after everything the recording itself needs.

Needs ffmpeg. The app itself hands over each frame and what is heard in it, so none is missed whatever the
machine can keep up with. Beside the video goes a .json of when each demo began.
"""
import ctypes
import json
import os
import subprocess
import sys
import threading

PIPE = r'\\.\pipe\nexgen-record-%d' % os.getpid()
# RECORD_SIZE=1920x1080 for another size; RECORD_ARGS for more of the app's own, such as --dev.
WIDTH, HEIGHT = (int(n) for n in os.environ.get('RECORD_SIZE', '1280x720').split('x'))


def main(app, video, seconds, screen, play=False, extra=()):
    app = os.path.abspath(app)   # it is started in its own folder, where a path from here would not lead
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateNamedPipeW.restype = ctypes.c_void_p
    pipe = ctypes.c_void_p(kernel.CreateNamedPipeW(PIPE, 1, 0, 1, 0, 1 << 24, 0, None))  # to be read, as bytes
    # Not called PIPE.pcm, which would be a pipe too.
    pcm = os.path.abspath(video) + '.pcm'
    game = subprocess.Popen([app, '--hidden', '--size', str(WIDTH), str(HEIGHT)] + (['--clean'] if os.environ.get('RECORD_CLEAN') else []) + os.environ.get('RECORD_ARGS', '').split()
                            + (['--frames', str(int(float(seconds) * 60))] if play else ['--demo', seconds]) + ['--record', PIPE, '--record-sound', pcm]
                            + (['--screen', screen] if screen else []) + (['--'] + list(extra) if extra else []),
                            cwd=os.path.dirname(os.path.abspath(app)), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    # What the game prints is read as it goes: left in the pipe, a game that prints much (a status line every few
    # seconds) fills it and waits on its next print while this waits on its next frame.
    printed = []
    reader = threading.Thread(target=lambda: printed.extend(game.stdout), daemon=True)
    reader.start()
    kernel.ConnectNamedPipe(pipe, None)
    picture = video + '.part.mp4'
    encoder = subprocess.Popen(['ffmpeg', '-v', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'rgba', '-s', '%dx%d' % (WIDTH, HEIGHT), '-r', '60', '-i', '-',
                                '-pix_fmt', 'yuv420p', '-c:v', 'libx264', '-preset', 'veryfast', '-crf', '17', picture], stdin=subprocess.PIPE)
    size, buffer, got, total = 1 << 22, ctypes.create_string_buffer(1 << 22), ctypes.c_ulong(), 0
    while kernel.ReadFile(pipe, buffer, size, ctypes.byref(got), None) and got.value:
        encoder.stdin.write(buffer.raw[:got.value] if got.value < size else buffer)
        total += got.value
    encoder.stdin.close()
    encoder.wait()
    kernel.CloseHandle(pipe)
    game.wait()
    reader.join()
    log = ''.join(printed)
    # Frames of another size than asked for roll the picture: say so rather than keep it.
    if total % (WIDTH * HEIGHT * 4):
        sys.exit('the frames were not %dx%d: %d bytes' % (WIDTH, HEIGHT, total))
    # When each demo began, beside the video; a game played has none.
    if not play:
        marks = [(l.split('demo: ')[1].split()[0], int(l.split(' frame ')[1]) / 60) for l in log.splitlines() if 'demo: ' in l]
        json.dump(marks, open(os.path.splitext(video)[0] + '.json', 'w'))
    subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', picture, '-f', 's16le', '-ar', '48000', '-ac', '2', '-i', pcm, '-c:v', 'copy',
                    '-c:a', 'aac', '-b:a', '160k', '-movflags', '+faststart', video], check=True)
    os.remove(picture)
    os.remove(pcm)
    print(log.strip().splitlines()[-1] if log else 'no output')
    return game.returncode


if __name__ == '__main__':
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    ours, extra = (sys.argv[1:sys.argv.index('--')], sys.argv[sys.argv.index('--') + 1:]) if '--' in sys.argv else (sys.argv[1:], [])
    play = '--play' in ours
    ours = [a for a in ours if a != '--play']
    if len(ours) < 2:
        sys.exit(__doc__)
    sys.exit(main(ours[0], ours[1], ours[2] if len(ours) > 2 else '8', ours[3] if len(ours) > 3 else None, play, extra))
