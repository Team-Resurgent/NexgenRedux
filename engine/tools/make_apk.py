"""Makes the Android package (.apk) from a built libnexgen.so and a media folder, and installs it if asked.

    python tools/make_apk.py <libnexgen.so> <media folder> <out.apk> [--install] [--keystore K]

Needs Python and Android's SDK (ANDROID_HOME or ANDROID_SDK_ROOT, else the usual places): its build tools (aapt2,
zipalign, apksigner), a platform's android.jar, and Java for apksigner and keytool. No Gradle: the activity is Android's
own NativeActivity, so the package holds the manifest, the icon, the library and the media, with media.index listing
every media file, as Android lists no folders among a package's assets. It is signed with the debug key (made in
~/.android/debug.keystore if there is none), which is fine for a phone of one's own, not for a store.
"""
import glob
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ENGINE = os.path.dirname(HERE)
EXE = ".exe" if os.name == "nt" else ""
BAT = ".bat" if os.name == "nt" else ""


def sdk_root():
    for name in ("ANDROID_HOME", "ANDROID_SDK_ROOT"):
        if os.environ.get(name) and os.path.isdir(os.environ[name]):
            return os.environ[name]
    for path in (r"C:\Program Files (x86)\Android\android-sdk", os.path.expanduser("~/AppData/Local/Android/Sdk"),
                 os.path.expanduser("~/Android/Sdk"), os.path.expanduser("~/Library/Android/sdk")):
        if os.path.isdir(path):
            return path
    sys.exit("make_apk: no Android SDK: set ANDROID_HOME")


def newest(pattern):
    # By the numbers in the name alone: a runner has names such as android-36-ext19 and 36.0.0-rc1 among them.
    found = sorted(glob.glob(pattern), key=lambda p: [int(x) for x in re.findall(r"\d+", os.path.basename(p))])
    if not found:
        sys.exit("make_apk: nothing at " + pattern)
    return found[-1]


def run(*words):
    print(" ".join(os.path.basename(w) if i == 0 else w for i, w in enumerate(words)))
    subprocess.run(words, check=True)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    install = "--install" in sys.argv
    keystore = os.path.expanduser("~/.android/debug.keystore")
    if "--keystore" in sys.argv:
        keystore = sys.argv[sys.argv.index("--keystore") + 1]
        args.remove(keystore)
    if len(args) != 3:
        sys.exit(__doc__)
    library, media, out = (os.path.abspath(a) for a in args)
    sdk = sdk_root()
    tools = newest(os.path.join(sdk, "build-tools", "*"))
    platform = newest(os.path.join(sdk, "platforms", "android-*"))
    work = tempfile.mkdtemp(prefix="nexgen-apk-")
    try:
        # The icon, compiled as Android's resources are.
        icon = os.path.join(work, "res", "mipmap-xxxhdpi")
        os.makedirs(icon)
        shutil.copy(os.path.join(ENGINE, "app", "nexgen.png"), os.path.join(icon, "ic_launcher.png"))
        compiled = os.path.join(work, "res.zip")
        run(os.path.join(tools, "aapt2" + EXE), "compile", "--dir", os.path.join(work, "res"), "-o", compiled)

        # The media, under assets/media, and their index.
        assets = os.path.join(work, "assets")
        shutil.copytree(media, os.path.join(assets, "media"))
        names = []
        for folder, _, files in os.walk(os.path.join(assets, "media")):
            for f in files:
                names.append(os.path.relpath(os.path.join(folder, f), os.path.join(assets, "media")).replace(os.sep, "/"))
        names.sort()
        with open(os.path.join(assets, "media.index"), "w", newline="\n", encoding="utf-8") as index:
            index.write("\n".join(names) + "\n")

        bare = os.path.join(work, "bare.apk")
        run(os.path.join(tools, "aapt2" + EXE), "link", "-o", bare, "-I", os.path.join(platform, "android.jar"),
            "--manifest", os.path.join(ENGINE, "platform", "android", "AndroidManifest.xml"), "-A", assets, compiled)

        # The library, which aapt2 doesn't take.
        with zipfile.ZipFile(bare, "a", zipfile.ZIP_DEFLATED) as apk:
            apk.write(library, "lib/arm64-v8a/libnexgen.so")

        aligned = os.path.join(work, "aligned.apk")
        run(os.path.join(tools, "zipalign" + EXE), "-f", "-p", "4", bare, aligned)

        if not os.path.exists(keystore):
            os.makedirs(os.path.dirname(keystore), exist_ok=True)
            run("keytool", "-genkeypair", "-keystore", keystore, "-storepass", "android", "-keypass", "android",
                "-alias", "androiddebugkey", "-dname", "CN=Android Debug,O=Android,C=US", "-keyalg", "RSA",
                "-keysize", "2048", "-validity", "10000")
        os.makedirs(os.path.dirname(out), exist_ok=True)
        run(os.path.join(tools, "apksigner" + BAT), "sign", "--ks", keystore, "--ks-pass", "pass:android",
            "--key-pass", "pass:android", "--ks-key-alias", "androiddebugkey", "--out", out, aligned)
        print("made", out, "%.1f MB" % (os.path.getsize(out) / 1048576))
        if install:
            run(os.path.join(sdk, "platform-tools", "adb" + EXE), "install", "-r", out)
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
