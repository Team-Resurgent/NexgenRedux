// Android: a native activity, through the NDK's glue (third_party/android_native_app_glue), which runs android_main on a
// thread of its own and hands it the activity's events. The engine's main runs there as nxAppMain, as on UWP. Vulkan
// draws into the activity's window, which Android takes away while the app is behind another and gives back after;
// the media are in the package's assets, under media/, with media.index listing them (Android lists no folders there),
// unless a game of the player's own is in the app's folder; saves are there too, where a computer can reach them. The first finger on the screen is the mouse too, so that what is pressed with a
// mouse is pressed with a finger.

#include "platform/posix/platform_posix.h"
#include "platform/gl_window.h"
#include "base/log.h"
#include "base/memory.h"

#include <android/configuration.h>
#include <android/input.h>
#include <android/keycodes.h>
#include <android/log.h>
#include <android/looper.h>
#include <android/native_activity.h>
#include <android/native_window.h>
#include <android/window.h>
#include <android_native_app_glue.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <jni.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <vector>

int nxAppMain(int argc, char** argv);
// The system's keyboard shown or hidden, by Android's own thread: below.
void nxSoftKeyboard(bool show);
// How many pixels at the bottom of the window it covers now, as last measured; and asks for it to be measured again.
int nxKeyboardCover();

namespace nx
{
    namespace
    {
        android_app* g_app = nullptr;

        // Android has nowhere for printf to go: its log instead, which adb logcat shows under "nexgen".
        void logcatSink(LogLevel level, const char* message)
        {
            static const int priorities[] = { ANDROID_LOG_INFO, ANDROID_LOG_WARN, ANDROID_LOG_ERROR };
            __android_log_write(priorities[static_cast<int>(level)], "nexgen", message);
        }

        Key keyOf(int32_t code)
        {
            if (code >= AKEYCODE_A && code <= AKEYCODE_Z)
            {
                return static_cast<Key>(static_cast<u32>(Key::A) + static_cast<u32>(code - AKEYCODE_A));
            }
            if (code >= AKEYCODE_0 && code <= AKEYCODE_9)
            {
                return static_cast<Key>(static_cast<u32>(Key::Num0) + static_cast<u32>(code - AKEYCODE_0));
            }
            switch (code)
            {
            case AKEYCODE_DPAD_UP: return Key::Up;
            case AKEYCODE_DPAD_DOWN: return Key::Down;
            case AKEYCODE_DPAD_LEFT: return Key::Left;
            case AKEYCODE_DPAD_RIGHT: return Key::Right;
            case AKEYCODE_SPACE: return Key::Space;
            case AKEYCODE_ENTER: case AKEYCODE_NUMPAD_ENTER: case AKEYCODE_DPAD_CENTER: return Key::Enter;
            case AKEYCODE_ESCAPE: case AKEYCODE_BACK: return Key::Escape;
            case AKEYCODE_TAB: return Key::Tab;
            case AKEYCODE_DEL: return Key::Backspace;
            case AKEYCODE_SHIFT_LEFT: case AKEYCODE_SHIFT_RIGHT: return Key::Shift;
            case AKEYCODE_CTRL_LEFT: case AKEYCODE_CTRL_RIGHT: return Key::Control;
            default: return Key::None;
            }
        }

        // A pad's button by Android's key code; Count if it isn't one.
        Button buttonOf(int32_t code)
        {
            switch (code)
            {
            case AKEYCODE_BUTTON_A: return Button::A;
            case AKEYCODE_BUTTON_B: return Button::B;
            case AKEYCODE_BUTTON_X: return Button::X;
            case AKEYCODE_BUTTON_Y: return Button::Y;
            case AKEYCODE_BUTTON_L1: return Button::LeftShoulder;
            case AKEYCODE_BUTTON_R1: return Button::RightShoulder;
            case AKEYCODE_BUTTON_THUMBL: return Button::LeftStick;
            case AKEYCODE_BUTTON_THUMBR: return Button::RightStick;
            case AKEYCODE_BUTTON_START: return Button::Start;
            case AKEYCODE_BUTTON_SELECT: case AKEYCODE_BACK: return Button::Back;
            case AKEYCODE_DPAD_UP: return Button::Up;
            case AKEYCODE_DPAD_DOWN: return Button::Down;
            case AKEYCODE_DPAD_LEFT: return Button::Left;
            case AKEYCODE_DPAD_RIGHT: return Button::Right;
            default: return Button::Count;
            }
        }

        bool fromPad(int32_t source)
        {
            return (source & AINPUT_SOURCE_GAMEPAD) == AINPUT_SOURCE_GAMEPAD || (source & AINPUT_SOURCE_JOYSTICK) == AINPUT_SOURCE_JOYSTICK;
        }

        class PlatformAndroid final : public PlatformPosix
        {
        public:
            bool init()
            {
                g_app->userData = this;
                g_app->onAppCmd = [](android_app* app, int32_t command) { static_cast<PlatformAndroid*>(app->userData)->command(command); };
                g_app->onInputEvent = [](android_app* app, AInputEvent* event) { return static_cast<PlatformAndroid*>(app->userData)->inputEvent(event); };
                m_native.gl.user = this;
                m_native.gl.size = [](void* self, u32& width, u32& height)
                {
                    const AndroidWindow& w = static_cast<PlatformAndroid*>(self)->m_native;
                    ANativeWindow* window = static_cast<ANativeWindow*>(w.window);
                    width = window ? static_cast<u32>(ANativeWindow_getWidth(window)) : 0;
                    height = window ? static_cast<u32>(ANativeWindow_getHeight(window)) : 0;
                };
                // What is in the package's media: one path to a line.
                if (AAsset* index = AAssetManager_open(g_app->activity->assetManager, "media.index", AASSET_MODE_BUFFER))
                {
                    const char* text = static_cast<const char*>(AAsset_getBuffer(index));
                    const size_t size = static_cast<size_t>(AAsset_getLength(index));
                    size_t start = 0;
                    for (size_t i = 0; text && i <= size; i++)
                    {
                        if (i == size || text[i] == '\n' || text[i] == '\r')
                        {
                            if (i > start)
                            {
                                m_index.emplace_back(text + start, i - start);
                            }
                            start = i + 1;
                        }
                    }
                    AAsset_close(index);
                }
                else
                {
                    NX_ERROR("the package has no media.index");
                }
                std::sort(m_index.begin(), m_index.end());
                // Saves, the player's own files and a game of their own are in the app's folder on the phone's shared
                // storage (Android/data/com.teamresurgent.nexgen/files), which a computer sees over USB and adb pulls,
                // rather than the app's private storage, which nothing but the app can reach. What was kept there
                // before is copied over once and left where it was.
                const char* inside = g_app->activity->internalDataPath;
                const char* outside = g_app->activity->externalDataPath;
                std::string saves = inside ? inside : "/data/local/tmp";
                if (outside && makeFolders(outside))
                {
                    if (inside && !exists(std::string(inside) + "/.copied-out") && copyFolder(inside, outside))
                    {
                        if (FILE* mark = fopen((std::string(inside) + "/.copied-out").c_str(), "wb"))
                        {
                            fputs("Copied to the app's folder in the phone's shared storage.\n", mark);
                            fclose(mark);
                        }
                    }
                    saves = outside;
                }
                else
                {
                    NX_WARN("no shared storage: saves are kept where only the app can reach them");
                }
                // A game of the player's own, made on a computer and copied over: a media folder with a game.json.
                const std::string game = saves + "/media";
                m_ownGame = exists(game + "/game.json");
                if (m_ownGame)
                {
                    NX_INFO("playing the game in %s", game.c_str());
                    return setFolders(game.c_str(), saves.c_str());
                }
                // The media folder is only a name here: the media come from the package, not the file system.
                return setFolders("assets", saves.c_str());
            }

            bool openWindow(const WindowDesc&) override
            {
                // Android gives the window when the activity is shown: waited for.
                while (m_native.window == nullptr && !g_app->destroyRequested)
                {
                    poll(-1);
                }
                return m_native.window != nullptr;
            }

            void* nativeWindow() override { return &m_native; }

            bool pumpEvents() override
            {
                m_input.settle();
                // While there is nothing to draw into, or the app is behind another, it waits for Android.
                while (!g_app->destroyRequested && (m_native.window == nullptr || m_paused))
                {
                    poll(-1);
                }
                while (!g_app->destroyRequested && poll(0))
                {
                }
                if (m_sayTries > 0)
                {
                    if (JNIEnv* env = java())
                    {
                        speakWaiting(env);
                    }
                }
                return !g_app->destroyRequested;
            }

            const InputState& input() const override { return m_input; }

            // --- Media from the package; "own" from the app's own storage, as elsewhere ---

            bool readFile(const char* path, FileData& out, MemTag tag) override
            {
                if (m_ownGame || isOwn(path))
                {
                    return PlatformPosix::readFile(path, out, tag);
                }
                AAsset* asset = AAssetManager_open(g_app->activity->assetManager, assetPath(path).c_str(), AASSET_MODE_BUFFER);
                if (asset == nullptr)
                {
                    NX_ERROR("cannot read %s", path);
                    return false;
                }
                const size_t size = static_cast<size_t>(AAsset_getLength64(asset));
                u8* data = static_cast<u8*>(memAlloc(size + 1, tag));
                const bool ok = data && AAsset_read(asset, data, size) == static_cast<int>(size);
                AAsset_close(asset);
                if (!ok)
                {
                    memFree(data);
                    NX_ERROR("cannot read %s", path);
                    return false;
                }
                out.take(data, size);
                return true;
            }

            u64 fileTime(const char* path) override
            {
                if (m_ownGame || isOwn(path))
                {
                    return PlatformPosix::fileTime(path);
                }
                // The package's files don't change while it runs.
                return std::binary_search(m_index.begin(), m_index.end(), plain(path)) ? 1 : 0;
            }

            void list(const char* path, bool folders, FolderCallback callback, void* user) override
            {
                if (m_ownGame || isOwn(path))
                {
                    PlatformPosix::list(path, folders, callback, user);
                    return;
                }
                std::string prefix = plain(path);
                if (!prefix.empty())
                {
                    prefix += '/';
                }
                std::string last;
                for (auto i = std::lower_bound(m_index.begin(), m_index.end(), prefix); i != m_index.end() && i->compare(0, prefix.size(), prefix) == 0; ++i)
                {
                    const std::string rest = i->substr(prefix.size());
                    const size_t slash = rest.find('/');
                    if ((slash != std::string::npos) != folders)
                    {
                        continue;
                    }
                    const std::string name = folders ? rest.substr(0, slash) : rest;
                    if (name != last)
                    {
                        last = name;
                        callback(name.c_str(), user);
                    }
                }
            }

            // --- The rest ---

            const char* name() const override { return "Android"; }
            bool handheld() const override { return true; }
            bool focused() const override { return m_focused; }
            bool visible() const override { return m_native.window != nullptr && !m_paused; }
            void onSleep(SleepHandler handler, void* user) override
            {
                m_sleep = handler;
                m_sleepUser = user;
            }
            void keepAwake(bool on) override
            {
                if (on)
                {
                    ANativeActivity_setWindowFlags(g_app->activity, AWINDOW_FLAG_KEEP_SCREEN_ON, 0);
                }
                else
                {
                    ANativeActivity_setWindowFlags(g_app->activity, 0, AWINDOW_FLAG_KEEP_SCREEN_ON);
                }
            }
            // A real pad in that place: its own motor, where Android can drive it. Otherwise, for the first player, the
            // phone itself, as a phone's games do: the on-screen pad's, or a game's played by touch. One motor, so the
            // stronger of the two.
            void rumble(u32 pad, float heavy, float light) override
            {
                if (pad >= kMaxPads || (pad != 0 && m_padDevices[pad] == 0))
                {
                    return;
                }
                JNIEnv* env = nullptr;
                if (g_app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || env == nullptr)
                {
                    return;
                }
                const float strength = std::max(heavy, light);
                if (m_padDevices[pad] != 0)
                {
                    jclass deviceClass = env->FindClass("android/view/InputDevice");
                    jmethodID getDevice = deviceClass ? env->GetStaticMethodID(deviceClass, "getDevice", "(I)Landroid/view/InputDevice;") : nullptr;
                    jobject device = getDevice ? env->CallStaticObjectMethod(deviceClass, getDevice, m_padDevices[pad]) : nullptr;
                    jmethodID getVibrator = device ? env->GetMethodID(deviceClass, "getVibrator", "()Landroid/os/Vibrator;") : nullptr;
                    jobject vibrator = getVibrator ? env->CallObjectMethod(device, getVibrator) : nullptr;
                    if (vibrator)
                    {
                        vibrate(env, vibrator, strength);
                        env->DeleteLocalRef(vibrator);
                    }
                    if (device)
                    {
                        env->DeleteLocalRef(device);
                    }
                    if (deviceClass)
                    {
                        env->DeleteLocalRef(deviceClass);
                    }
                }
                else if (jobject vibrator = phoneVibrator(env))
                {
                    vibrate(env, vibrator, strength);
                    m_phoneBuzzing = strength > 0;
                }
                if (env->ExceptionCheck())
                {
                    env->ExceptionClear();
                }
            }

            // Until told otherwise, as a pad's motors run: a minute at a time, which the engine stops long before.
            // The phone's own motor, found once.
            jobject phoneVibrator(JNIEnv* env)
            {
                if (m_phoneVibrator == nullptr)
                {
                    jobject activity = g_app->activity->clazz;
                    jclass activityClass = env->GetObjectClass(activity);
                    jmethodID service = env->GetMethodID(activityClass, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
                    jstring name = env->NewStringUTF("vibrator");
                    jobject vibrator = service ? env->CallObjectMethod(activity, service, name) : nullptr;
                    m_phoneVibrator = vibrator ? env->NewGlobalRef(vibrator) : nullptr;
                    if (vibrator)
                    {
                        env->DeleteLocalRef(vibrator);
                    }
                    env->DeleteLocalRef(name);
                    env->DeleteLocalRef(activityClass);
                }
                return m_phoneVibrator;
            }

            // A click (VibrationEffect.EFFECT_CLICK) on the phone's motor, at the strength the phone gives it: as the
            // view's own touch feedback it is as faint as the phone's touch setting, which is often low. Not while the
            // motor rumbles, which it would stop.
            void click() override
            {
                JNIEnv* env = nullptr;
                if (m_phoneBuzzing || g_app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || env == nullptr)
                {
                    return;
                }
                jobject vibrator = phoneVibrator(env);
                jclass effectClass = vibrator ? env->FindClass("android/os/VibrationEffect") : nullptr;
                jmethodID predefined = effectClass ? env->GetStaticMethodID(effectClass, "createPredefined", "(I)Landroid/os/VibrationEffect;") : nullptr;
                jobject effect = predefined ? env->CallStaticObjectMethod(effectClass, predefined, 0) : nullptr;
                if (effect)
                {
                    // As a game's (AudioAttributes.USAGE_GAME): a predefined effect is otherwise the phone's touch
                    // feedback, as faint as its touch setting.
                    jclass builderClass = env->FindClass("android/media/AudioAttributes$Builder");
                    jmethodID make = builderClass ? env->GetMethodID(builderClass, "<init>", "()V") : nullptr;
                    jobject builder = make ? env->NewObject(builderClass, make) : nullptr;
                    jmethodID usage = builder ? env->GetMethodID(builderClass, "setUsage", "(I)Landroid/media/AudioAttributes$Builder;") : nullptr;
                    jmethodID build = builder ? env->GetMethodID(builderClass, "build", "()Landroid/media/AudioAttributes;") : nullptr;
                    if (usage)
                    {
                        env->DeleteLocalRef(env->CallObjectMethod(builder, usage, 14));
                    }
                    jobject attributes = build ? env->CallObjectMethod(builder, build) : nullptr;
                    jclass vibratorClass = env->GetObjectClass(vibrator);
                    jmethodID play = env->GetMethodID(vibratorClass, "vibrate", "(Landroid/os/VibrationEffect;Landroid/media/AudioAttributes;)V");
                    if (play && attributes)
                    {
                        env->CallVoidMethod(vibrator, play, effect, attributes);
                    }
                    for (jobject o : { attributes, builder, static_cast<jobject>(builderClass), static_cast<jobject>(vibratorClass), effect })
                    {
                        if (o)
                        {
                            env->DeleteLocalRef(o);
                        }
                    }
                }
                if (effectClass)
                {
                    env->DeleteLocalRef(effectClass);
                }
                if (env->ExceptionCheck())
                {
                    env->ExceptionClear();
                }
            }

            static void vibrate(JNIEnv* env, jobject vibrator, float strength)
            {
                jclass vibratorClass = env->GetObjectClass(vibrator);
                jmethodID has = env->GetMethodID(vibratorClass, "hasVibrator", "()Z");
                if (has == nullptr || !env->CallBooleanMethod(vibrator, has))
                {
                    env->DeleteLocalRef(vibratorClass);
                    return;
                }
                if (strength <= 0)
                {
                    jmethodID cancel = env->GetMethodID(vibratorClass, "cancel", "()V");
                    if (cancel)
                    {
                        env->CallVoidMethod(vibrator, cancel);
                    }
                    env->DeleteLocalRef(vibratorClass);
                    return;
                }
                jmethodID amplitudes = env->GetMethodID(vibratorClass, "hasAmplitudeControl", "()Z");
                const bool graded = amplitudes && env->CallBooleanMethod(vibrator, amplitudes);
                const jint amplitude = graded ? std::clamp(static_cast<jint>(strength * 255 + 0.5f), 1, 255) : -1;   // -1: the default
                jclass effectClass = env->FindClass("android/os/VibrationEffect");
                jmethodID oneShot = effectClass ? env->GetStaticMethodID(effectClass, "createOneShot", "(JI)Landroid/os/VibrationEffect;") : nullptr;
                jobject effect = oneShot ? env->CallStaticObjectMethod(effectClass, oneShot, static_cast<jlong>(60000), amplitude) : nullptr;
                jmethodID play = effect ? env->GetMethodID(vibratorClass, "vibrate", "(Landroid/os/VibrationEffect;)V") : nullptr;
                if (play)
                {
                    env->CallVoidMethod(vibrator, play, effect);
                }
                if (effect)
                {
                    env->DeleteLocalRef(effect);
                }
                if (effectClass)
                {
                    env->DeleteLocalRef(effectClass);
                }
                env->DeleteLocalRef(vibratorClass);
            }

            bool mayListen() override
            {
                JNIEnv* env = java();
                return env && permitted(env, "android.permission.RECORD_AUDIO", m_askedToListen);
            }

            // Whether the player has let the app do something; if not, the system's own question, once a run (its
            // answer is seen the next time this is asked).
            static bool permitted(JNIEnv* env, const char* permission, bool& asked)
            {
                jobject activity = g_app->activity->clazz;
                jclass activityClass = env->GetObjectClass(activity);
                jstring name = env->NewStringUTF(permission);
                jmethodID check = env->GetMethodID(activityClass, "checkSelfPermission", "(Ljava/lang/String;)I");
                const bool allowed = check && env->CallIntMethod(activity, check, name) == 0;   // PERMISSION_GRANTED
                if (!allowed && !asked && !thrown(env))
                {
                    asked = true;
                    jclass stringClass = env->FindClass("java/lang/String");
                    jobjectArray names = env->NewObjectArray(1, stringClass, name);
                    jmethodID ask = env->GetMethodID(activityClass, "requestPermissions", "([Ljava/lang/String;I)V");
                    if (ask)
                    {
                        env->CallVoidMethod(activity, ask, names, 1);
                    }
                    env->DeleteLocalRef(names);
                    env->DeleteLocalRef(stringClass);
                }
                env->DeleteLocalRef(name);
                env->DeleteLocalRef(activityClass);
                return !thrown(env) && allowed;
            }

            // Words said by the system's voice (TextToSpeech, made with no listener: until its engine is ready, speaking
            // fails, so the words are kept and tried again each frame, for a while).
            bool say(const char* text) override
            {
                JNIEnv* env = java();
                if (env == nullptr)
                {
                    return false;
                }
                if (m_voice == nullptr)
                {
                    jclass voiceClass = env->FindClass("android/speech/tts/TextToSpeech");
                    jmethodID make = voiceClass ? env->GetMethodID(voiceClass, "<init>", "(Landroid/content/Context;Landroid/speech/tts/TextToSpeech$OnInitListener;)V") : nullptr;
                    jobject voice = make ? env->NewObject(voiceClass, make, g_app->activity->clazz, nullptr) : nullptr;
                    if (voice && !thrown(env))
                    {
                        m_voice = env->NewGlobalRef(voice);
                        env->DeleteLocalRef(voice);
                    }
                    thrown(env);
                    if (voiceClass)
                    {
                        env->DeleteLocalRef(voiceClass);
                    }
                    if (m_voice == nullptr)
                    {
                        return false;
                    }
                }
                m_toSay = text ? text : "";
                m_sayTries = 300;   // about five seconds of frames for the engine to be ready
                speakWaiting(env);
                return true;
            }

            void stopSaying() override
            {
                m_toSay.clear();
                m_sayTries = 0;
                JNIEnv* env = m_voice ? java() : nullptr;
                if (env)
                {
                    jclass voiceClass = env->GetObjectClass(m_voice);
                    jmethodID stop = env->GetMethodID(voiceClass, "stop", "()I");
                    if (stop)
                    {
                        env->CallIntMethod(m_voice, stop);
                    }
                    env->DeleteLocalRef(voiceClass);
                    thrown(env);
                }
            }

            void speakWaiting(JNIEnv* env)
            {
                if (m_sayTries == 0 || m_voice == nullptr)
                {
                    return;
                }
                m_sayTries--;
                jclass voiceClass = env->GetObjectClass(m_voice);
                jmethodID speak = env->GetMethodID(voiceClass, "speak", "(Ljava/lang/CharSequence;ILandroid/os/Bundle;Ljava/lang/String;)I");
                jstring words = env->NewStringUTF(m_toSay.c_str());
                jstring id = env->NewStringUTF("nexgen");
                // QUEUE_FLUSH (0): over any said before. SUCCESS is 0; ERROR, -1, while the engine isn't ready.
                const int said = speak ? env->CallIntMethod(m_voice, speak, words, 0, nullptr, id) : -1;
                if (thrown(env) || said == 0 || m_sayTries == 0)
                {
                    if (said != 0 && m_sayTries == 0)
                    {
                        NX_WARN("android: the system's voice isn't ready, or there is none");
                    }
                    m_sayTries = 0;
                    m_toSay.clear();
                }
                env->DeleteLocalRef(id);
                env->DeleteLocalRef(words);
                env->DeleteLocalRef(voiceClass);
            }

            // A notice in the system's shade: in a channel of the app's own, with its icon. Android 13 and later ask
            // the player first, once; until they have let it, false.
            bool notify(const char* title, const char* text) override
            {
                JNIEnv* env = java();
                if (env == nullptr)
                {
                    return false;
                }
                if (g_app->config && AConfiguration_getSdkVersion(g_app->config) >= 33 && !permitted(env, "android.permission.POST_NOTIFICATIONS", m_askedToNotify))
                {
                    return false;
                }
                jobject manager = systemService(env, "notification");
                if (manager == nullptr)
                {
                    return false;
                }
                jobject activity = g_app->activity->clazz;
                jstring channelId = env->NewStringUTF("nexgen");
                jclass managerClass = env->GetObjectClass(manager);
                jclass channelClass = env->FindClass("android/app/NotificationChannel");
                jmethodID makeChannel = channelClass ? env->GetMethodID(channelClass, "<init>", "(Ljava/lang/String;Ljava/lang/CharSequence;I)V") : nullptr;
                jstring channelName = env->NewStringUTF("Notices");
                jobject channel = makeChannel ? env->NewObject(channelClass, makeChannel, channelId, channelName, 3) : nullptr;   // IMPORTANCE_DEFAULT
                jmethodID addChannel = env->GetMethodID(managerClass, "createNotificationChannel", "(Landroid/app/NotificationChannel;)V");
                if (channel && addChannel && !thrown(env))
                {
                    env->CallVoidMethod(manager, addChannel, channel);   // made once; the same again changes nothing
                }
                bool shown = false;
                jclass builderClass = thrown(env) ? nullptr : env->FindClass("android/app/Notification$Builder");
                jmethodID makeBuilder = builderClass ? env->GetMethodID(builderClass, "<init>", "(Landroid/content/Context;Ljava/lang/String;)V") : nullptr;
                jobject builder = makeBuilder ? env->NewObject(builderClass, makeBuilder, activity, channelId) : nullptr;
                if (builder && !thrown(env))
                {
                    jclass activityClass = env->GetObjectClass(activity);
                    jmethodID getInfo = env->GetMethodID(activityClass, "getApplicationInfo", "()Landroid/content/pm/ApplicationInfo;");
                    jobject info = getInfo ? env->CallObjectMethod(activity, getInfo) : nullptr;
                    jclass infoClass = info ? env->GetObjectClass(info) : nullptr;
                    jfieldID iconField = infoClass ? env->GetFieldID(infoClass, "icon", "I") : nullptr;
                    const jint icon = iconField ? env->GetIntField(info, iconField) : 0;
                    jstring heading = env->NewStringUTF(title ? title : "");
                    jstring words = env->NewStringUTF(text ? text : "");
                    const auto set = [&](const char* method, const char* signature, auto value)
                    {
                        jmethodID m = env->GetMethodID(builderClass, method, signature);
                        if (m)
                        {
                            jobject same = env->CallObjectMethod(builder, m, value);
                            if (same)
                            {
                                env->DeleteLocalRef(same);
                            }
                        }
                    };
                    set("setSmallIcon", "(I)Landroid/app/Notification$Builder;", icon);
                    set("setContentTitle", "(Ljava/lang/CharSequence;)Landroid/app/Notification$Builder;", heading);
                    set("setContentText", "(Ljava/lang/CharSequence;)Landroid/app/Notification$Builder;", words);
                    set("setAutoCancel", "(Z)Landroid/app/Notification$Builder;", static_cast<jboolean>(JNI_TRUE));
                    jmethodID build = env->GetMethodID(builderClass, "build", "()Landroid/app/Notification;");
                    jobject notice = build && !thrown(env) ? env->CallObjectMethod(builder, build) : nullptr;
                    jmethodID post = env->GetMethodID(managerClass, "notify", "(ILandroid/app/Notification;)V");
                    if (notice && post && !thrown(env))
                    {
                        env->CallVoidMethod(manager, post, static_cast<jint>(++m_notices), notice);
                        shown = !thrown(env);
                    }
                    if (notice)
                    {
                        env->DeleteLocalRef(notice);
                    }
                    env->DeleteLocalRef(words);
                    env->DeleteLocalRef(heading);
                    if (infoClass)
                    {
                        env->DeleteLocalRef(infoClass);
                    }
                    if (info)
                    {
                        env->DeleteLocalRef(info);
                    }
                    env->DeleteLocalRef(activityClass);
                    env->DeleteLocalRef(builder);
                }
                thrown(env);
                if (builderClass)
                {
                    env->DeleteLocalRef(builderClass);
                }
                if (channel)
                {
                    env->DeleteLocalRef(channel);
                }
                env->DeleteLocalRef(channelName);
                if (channelClass)
                {
                    env->DeleteLocalRef(channelClass);
                }
                env->DeleteLocalRef(managerClass);
                env->DeleteLocalRef(channelId);
                env->DeleteLocalRef(manager);
                return shown;
            }

            // Java, from the engine's thread: attached once, and an exception thrown is cleared and is a failure.
            static JNIEnv* java()
            {
                JNIEnv* env = nullptr;
                return g_app->activity->vm->AttachCurrentThread(&env, nullptr) == JNI_OK ? env : nullptr;
            }
            static bool thrown(JNIEnv* env)
            {
                if (env->ExceptionCheck())
                {
                    env->ExceptionClear();
                    return true;
                }
                return false;
            }
            jobject systemService(JNIEnv* env, const char* which)
            {
                jobject activity = g_app->activity->clazz;
                jclass activityClass = env->GetObjectClass(activity);
                jmethodID service = env->GetMethodID(activityClass, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
                jstring name = env->NewStringUTF(which);
                jobject got = service ? env->CallObjectMethod(activity, service, name) : nullptr;
                env->DeleteLocalRef(name);
                env->DeleteLocalRef(activityClass);
                return thrown(env) ? nullptr : got;
            }

            // An address opened by the app the player has for it (Intent.ACTION_VIEW): a browser for a web page.
            bool openOutside(const char* what) override
            {
                JNIEnv* env = java();
                if (env == nullptr || what == nullptr)
                {
                    return false;
                }
                jclass uriClass = env->FindClass("android/net/Uri");
                jmethodID parse = uriClass ? env->GetStaticMethodID(uriClass, "parse", "(Ljava/lang/String;)Landroid/net/Uri;") : nullptr;
                jstring text = env->NewStringUTF(what);
                jobject uri = parse ? env->CallStaticObjectMethod(uriClass, parse, text) : nullptr;
                jclass intentClass = env->FindClass("android/content/Intent");
                jmethodID make = intentClass ? env->GetMethodID(intentClass, "<init>", "(Ljava/lang/String;Landroid/net/Uri;)V") : nullptr;
                jstring action = env->NewStringUTF("android.intent.action.VIEW");
                jobject intent = make && uri ? env->NewObject(intentClass, make, action, uri) : nullptr;
                bool started = false;
                if (intent && !thrown(env))
                {
                    jobject activity = g_app->activity->clazz;
                    jclass activityClass = env->GetObjectClass(activity);
                    jmethodID start = env->GetMethodID(activityClass, "startActivity", "(Landroid/content/Intent;)V");
                    if (start)
                    {
                        env->CallVoidMethod(activity, start, intent);
                        started = !thrown(env);   // no app for it: ActivityNotFoundException
                    }
                    env->DeleteLocalRef(activityClass);
                    env->DeleteLocalRef(intent);
                }
                thrown(env);
                env->DeleteLocalRef(action);
                env->DeleteLocalRef(text);
                if (uri)
                {
                    env->DeleteLocalRef(uri);
                }
                if (intentClass)
                {
                    env->DeleteLocalRef(intentClass);
                }
                if (uriClass)
                {
                    env->DeleteLocalRef(uriClass);
                }
                return started;
            }

            // A pad's battery, where Android tells it (12 and later).
            int padBattery(u32 pad) const override
            {
                JNIEnv* env = pad < kMaxPads && m_padDevices[pad] != 0 ? java() : nullptr;
                if (env == nullptr)
                {
                    return -1;
                }
                int level = -1;
                jclass deviceClass = env->FindClass("android/view/InputDevice");
                jmethodID getDevice = deviceClass ? env->GetStaticMethodID(deviceClass, "getDevice", "(I)Landroid/view/InputDevice;") : nullptr;
                jobject device = getDevice ? env->CallStaticObjectMethod(deviceClass, getDevice, m_padDevices[pad]) : nullptr;
                jmethodID getState = device ? env->GetMethodID(deviceClass, "getBatteryState", "()Landroid/hardware/BatteryState;") : nullptr;
                thrown(env);   // before Android 12: no such method
                jobject state = getState ? env->CallObjectMethod(device, getState) : nullptr;
                if (state && !thrown(env))
                {
                    jclass stateClass = env->GetObjectClass(state);
                    jmethodID present = env->GetMethodID(stateClass, "isPresent", "()Z");
                    jmethodID capacity = env->GetMethodID(stateClass, "getCapacity", "()F");
                    if (present && capacity && env->CallBooleanMethod(state, present))
                    {
                        const float full = env->CallFloatMethod(state, capacity);   // NaN if not known
                        level = full >= 0 && full <= 1 ? static_cast<int>(full * 100 + 0.5f) : -1;
                    }
                    env->DeleteLocalRef(stateClass);
                    env->DeleteLocalRef(state);
                }
                if (thrown(env))
                {
                    level = -1;
                }
                if (device)
                {
                    env->DeleteLocalRef(device);
                }
                if (deviceClass)
                {
                    env->DeleteLocalRef(deviceClass);
                }
                return level;
            }

            int battery(bool& charging) override
            {
                charging = false;
                JNIEnv* env = java();
                jobject manager = env ? systemService(env, "batterymanager") : nullptr;
                if (manager == nullptr)
                {
                    return -1;
                }
                jclass managerClass = env->GetObjectClass(manager);
                jmethodID property = env->GetMethodID(managerClass, "getIntProperty", "(I)I");
                jmethodID isCharging = env->GetMethodID(managerClass, "isCharging", "()Z");
                const int level = property ? env->CallIntMethod(manager, property, 4) : -1;   // BATTERY_PROPERTY_CAPACITY
                charging = isCharging && env->CallBooleanMethod(manager, isCharging);
                env->DeleteLocalRef(managerClass);
                env->DeleteLocalRef(manager);
                if (thrown(env) || level < 0 || level > 100)
                {
                    charging = false;
                    return -1;
                }
                return level;
            }

            // The system's clipboard. False (the engine keeps its own) if Android won't give it.
            bool clipboard(std::string& text) override
            {
                JNIEnv* env = java();
                jobject manager = env ? systemService(env, "clipboard") : nullptr;
                if (manager == nullptr)
                {
                    return false;
                }
                bool ok = false;
                jclass managerClass = env->GetObjectClass(manager);
                jmethodID primary = env->GetMethodID(managerClass, "getPrimaryClip", "()Landroid/content/ClipData;");
                jobject clip = primary ? env->CallObjectMethod(manager, primary) : nullptr;
                text.clear();
                if (clip && !thrown(env))
                {
                    jclass clipClass = env->GetObjectClass(clip);
                    jmethodID count = env->GetMethodID(clipClass, "getItemCount", "()I");
                    jmethodID item = env->GetMethodID(clipClass, "getItemAt", "(I)Landroid/content/ClipData$Item;");
                    jobject first = count && item && env->CallIntMethod(clip, count) > 0 ? env->CallObjectMethod(clip, item, 0) : nullptr;
                    if (first && !thrown(env))
                    {
                        jclass itemClass = env->GetObjectClass(first);
                        jmethodID coerce = env->GetMethodID(itemClass, "coerceToText", "(Landroid/content/Context;)Ljava/lang/CharSequence;");
                        jobject chars = coerce ? env->CallObjectMethod(first, coerce, g_app->activity->clazz) : nullptr;
                        if (chars && !thrown(env))
                        {
                            jclass charsClass = env->GetObjectClass(chars);
                            jmethodID toString = env->GetMethodID(charsClass, "toString", "()Ljava/lang/String;");
                            jstring string = toString ? static_cast<jstring>(env->CallObjectMethod(chars, toString)) : nullptr;
                            if (string && !thrown(env))
                            {
                                const char* utf = env->GetStringUTFChars(string, nullptr);
                                text = utf ? utf : "";
                                env->ReleaseStringUTFChars(string, utf);
                                env->DeleteLocalRef(string);
                            }
                            env->DeleteLocalRef(charsClass);
                            env->DeleteLocalRef(chars);
                        }
                        env->DeleteLocalRef(itemClass);
                        env->DeleteLocalRef(first);
                    }
                    env->DeleteLocalRef(clipClass);
                    env->DeleteLocalRef(clip);
                }
                ok = !thrown(env);
                env->DeleteLocalRef(managerClass);
                env->DeleteLocalRef(manager);
                return ok;
            }

            bool setClipboard(const char* text) override
            {
                JNIEnv* env = java();
                jobject manager = env ? systemService(env, "clipboard") : nullptr;
                if (manager == nullptr)
                {
                    return false;
                }
                jclass clipClass = env->FindClass("android/content/ClipData");
                jmethodID plain = clipClass ? env->GetStaticMethodID(clipClass, "newPlainText", "(Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Landroid/content/ClipData;") : nullptr;
                jstring label = env->NewStringUTF("text");
                jstring value = env->NewStringUTF(text ? text : "");
                jobject clip = plain ? env->CallStaticObjectMethod(clipClass, plain, label, value) : nullptr;
                bool ok = false;
                if (clip && !thrown(env))
                {
                    jclass managerClass = env->GetObjectClass(manager);
                    jmethodID set = env->GetMethodID(managerClass, "setPrimaryClip", "(Landroid/content/ClipData;)V");
                    if (set)
                    {
                        env->CallVoidMethod(manager, set, clip);
                        ok = !thrown(env);
                    }
                    env->DeleteLocalRef(managerClass);
                    env->DeleteLocalRef(clip);
                }
                thrown(env);
                env->DeleteLocalRef(value);
                env->DeleteLocalRef(label);
                if (clipClass)
                {
                    env->DeleteLocalRef(clipClass);
                }
                env->DeleteLocalRef(manager);
                return ok;
            }

            bool setOrientation(int way) override
            {
                // Android's own: full user (13), sensor landscape (6), sensor portrait (7).
                const int android = way == 1 ? 6 : way == 2 ? 7 : 13;
                JNIEnv* env = nullptr;
                if (g_app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || env == nullptr)
                {
                    return false;
                }
                jobject activity = g_app->activity->clazz;
                jclass activityClass = env->GetObjectClass(activity);
                jmethodID set = env->GetMethodID(activityClass, "setRequestedOrientation", "(I)V");
                if (set)
                {
                    env->CallVoidMethod(activity, set, android);
                }
                env->DeleteLocalRef(activityClass);
                if (env->ExceptionCheck())
                {
                    env->ExceptionClear();
                    return false;
                }
                return set != nullptr;
            }
            void showKeyboard(bool show) override
            {
                nxSoftKeyboard(show);
            }
            float keyboardCover() override
            {
                return static_cast<float>(nxKeyboardCover());
            }
            bool fullscreen() const override { return true; }
            float dpiScale() override
            {
                const int32_t density = g_app->config ? AConfiguration_getDensity(g_app->config) : 0;
                return density > 0 ? static_cast<float>(density) / 160.0f : 1.0f;
            }
            bool displaySize(u32 index, u32& width, u32& height) override
            {
                ANativeWindow* window = static_cast<ANativeWindow*>(m_native.window);
                if (index > 0 || window == nullptr)
                {
                    return false;
                }
                width = static_cast<u32>(ANativeWindow_getWidth(window));
                height = static_cast<u32>(ANativeWindow_getHeight(window));
                return true;
            }
            std::string locale() override
            {
                char language[3] = {}, country[3] = {};
                if (g_app->config)
                {
                    AConfiguration_getLanguage(g_app->config, language);
                    AConfiguration_getCountry(g_app->config, country);
                }
                return language[0] ? std::string(language) + (country[0] ? "-" + std::string(country) : std::string()) : PlatformPosix::locale();
            }

        private:
            static bool isOwn(const char* path) { return strncmp(path, "own", 3) == 0 && (path[3] == '/' || path[3] == 0); }

            static bool exists(const std::string& path)
            {
                struct stat s;
                return stat(path.c_str(), &s) == 0;
            }

            // A folder and those it is in, made where they aren't yet.
            static bool makeFolders(const std::string& path)
            {
                for (size_t slash = path.find('/', 1); slash != std::string::npos; slash = path.find('/', slash + 1))
                {
                    mkdir(path.substr(0, slash).c_str(), 0700);
                }
                return mkdir(path.c_str(), 0700) == 0 || errno == EEXIST;
            }

            static bool copyFile(const std::string& from, const std::string& to)
            {
                FILE* in = fopen(from.c_str(), "rb");
                FILE* out = in ? fopen((to + ".new").c_str(), "wb") : nullptr;
                bool ok = out != nullptr;
                char block[16384];
                for (size_t got; ok && in && (got = fread(block, 1, sizeof(block), in)) > 0;)
                {
                    ok = fwrite(block, 1, got, out) == got;
                }
                ok = ok && in && !ferror(in);
                if (in)
                {
                    fclose(in);
                }
                ok = out && fclose(out) == 0 && ok;
                return ok ? rename((to + ".new").c_str(), to.c_str()) == 0 : (remove((to + ".new").c_str()), false);
            }

            // Each file and folder in one, copied into another; none already there is written over.
            static bool copyFolder(const std::string& from, const std::string& to)
            {
                DIR* folder = opendir(from.c_str());
                if (folder == nullptr)
                {
                    return false;
                }
                bool ok = true;
                while (dirent* entry = readdir(folder))
                {
                    const std::string name = entry->d_name;
                    if (name == "." || name == ".." || name == ".copied-out")
                    {
                        continue;
                    }
                    const std::string source = from + "/" + name, target = to + "/" + name;
                    struct stat s;
                    if (stat(source.c_str(), &s) != 0)
                    {
                        continue;
                    }
                    if (S_ISDIR(s.st_mode))
                    {
                        ok = makeFolders(target) && copyFolder(source, target) && ok;
                    }
                    else if (S_ISREG(s.st_mode) && !exists(target))
                    {
                        ok = copyFile(source, target) && ok;
                    }
                }
                closedir(folder);
                return ok;
            }

            // A path as the index has it: no "./", no slash at either end.
            static std::string plain(const char* path)
            {
                std::string p = path ? path : "";
                while (p.compare(0, 2, "./") == 0)
                {
                    p.erase(0, 2);
                }
                while (!p.empty() && p.front() == '/')
                {
                    p.erase(0, 1);
                }
                while (!p.empty() && p.back() == '/')
                {
                    p.pop_back();
                }
                return p == "." ? std::string() : p;
            }

            static std::string assetPath(const char* path) { return "media/" + plain(path); }

            // One of Android's events, waiting so long (-1 for as long as it takes): false if there was none.
            bool poll(int timeout)
            {
                int events = 0;
                android_poll_source* source = nullptr;
                const int id = ALooper_pollOnce(timeout, nullptr, &events, reinterpret_cast<void**>(&source));
                if (id < 0 && id != ALOOPER_POLL_CALLBACK)
                {
                    return false;
                }
                if (source)
                {
                    source->process(g_app, source);
                }
                return true;
            }

            void command(int32_t command)
            {
                switch (command)
                {
                case APP_CMD_INIT_WINDOW:
                    m_native.window = g_app->window;
                    m_native.generation++;
                    NX_INFO("android: a window, %dx%d", ANativeWindow_getWidth(g_app->window), ANativeWindow_getHeight(g_app->window));
                    break;
                case APP_CMD_TERM_WINDOW:
                    m_native.window = nullptr;
                    break;
                case APP_CMD_GAINED_FOCUS:
                    m_focused = true;
                    break;
                case APP_CMD_LOST_FOCUS:
                    m_focused = false;
                    letGo();
                    break;
                case APP_CMD_PAUSE:
                    m_paused = true;
                    letGo();
                    // Not while behind another app: the engine tells it again when it next changes.
                    if (m_phoneBuzzing)
                    {
                        rumble(0, 0, 0);
                    }
                    if (m_sleep)
                    {
                        m_sleep(m_sleepUser, true);
                    }
                    break;
                case APP_CMD_RESUME:
                    m_paused = false;
                    if (m_sleep)
                    {
                        m_sleep(m_sleepUser, false);
                    }
                    break;
                default:
                    break;
                }
            }

            int32_t inputEvent(AInputEvent* event)
            {
                const int32_t source = AInputEvent_getSource(event);
                if (AInputEvent_getType(event) == AINPUT_EVENT_TYPE_KEY)
                {
                    return keyEvent(event, source);
                }
                if (AInputEvent_getType(event) != AINPUT_EVENT_TYPE_MOTION)
                {
                    return 0;
                }
                if (fromPad(source))
                {
                    Gamepad* pad = padOf(AInputEvent_getDeviceId(event));
                    if (pad == nullptr)
                    {
                        return 0;
                    }
                    pad->leftX = removeDeadZone(AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_X, 0));
                    pad->leftY = -removeDeadZone(AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_Y, 0));
                    pad->rightX = removeDeadZone(AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_Z, 0));
                    pad->rightY = -removeDeadZone(AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_RZ, 0));
                    pad->leftTrigger = std::max(AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_LTRIGGER, 0), AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_BRAKE, 0));
                    pad->rightTrigger = std::max(AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_RTRIGGER, 0), AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_GAS, 0));
                    // The d-pad, where a pad gives it as a hat.
                    const float hatX = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_HAT_X, 0);
                    const float hatY = AMotionEvent_getAxisValue(event, AMOTION_EVENT_AXIS_HAT_Y, 0);
                    setButton(*pad, Button::Left, hatX < -0.5f, m_hats);
                    setButton(*pad, Button::Right, hatX > 0.5f, m_hats);
                    setButton(*pad, Button::Up, hatY < -0.5f, m_hats);
                    setButton(*pad, Button::Down, hatY > 0.5f, m_hats);
                    return 1;
                }
                if ((source & AINPUT_SOURCE_TOUCHSCREEN) != AINPUT_SOURCE_TOUCHSCREEN && (source & AINPUT_SOURCE_MOUSE) != AINPUT_SOURCE_MOUSE)
                {
                    return 0;
                }
                const int32_t action = AMotionEvent_getAction(event);
                const int32_t kind = action & AMOTION_EVENT_ACTION_MASK;
                const size_t which = static_cast<size_t>((action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT);
                const size_t count = AMotionEvent_getPointerCount(event);
                for (size_t i = 0; i < count; i++)
                {
                    const u32 id = static_cast<u32>(AMotionEvent_getPointerId(event, i));
                    const bool lifted = kind == AMOTION_EVENT_ACTION_CANCEL || kind == AMOTION_EVENT_ACTION_UP || (kind == AMOTION_EVENT_ACTION_POINTER_UP && i == which);
                    m_input.touch(id, AMotionEvent_getX(event, i), AMotionEvent_getY(event, i), !lifted);
                }
                // The first finger is the mouse too.
                if (m_input.touchCount > 0)
                {
                    m_input.mouseX = m_input.touches[0].x;
                    m_input.mouseY = m_input.touches[0].y;
                }
                // Down while a finger is (one lifted already, kept for the frame, isn't: the button keeps its own).
                bool held = false;
                for (u32 t = 0; t < m_input.touchCount; t++)
                {
                    held = held || !m_input.touches[t].letGo;
                }
                m_input.pressButton(0, held);
                m_input.hasMouse = true;
                return 1;
            }

            int32_t keyEvent(AInputEvent* event, int32_t source)
            {
                const int32_t code = AKeyEvent_getKeyCode(event);
                const int32_t action = AKeyEvent_getAction(event);
                if (action == AKEY_EVENT_ACTION_MULTIPLE)
                {
                    return 0;
                }
                const bool down = action == AKEY_EVENT_ACTION_DOWN;
                if (fromPad(source) || (code >= AKEYCODE_BUTTON_A && code <= AKEYCODE_BUTTON_MODE))
                {
                    const Button button = buttonOf(code);
                    Gamepad* pad = padOf(AInputEvent_getDeviceId(event));
                    if (button == Button::Count || pad == nullptr)
                    {
                        return 0;
                    }
                    u32 none = 0;
                    setButton(*pad, button, down, none);
                    return 1;
                }
                // Volume keys stay the system's.
                if (code == AKEYCODE_VOLUME_UP || code == AKEYCODE_VOLUME_DOWN || code == AKEYCODE_VOLUME_MUTE)
                {
                    return 0;
                }
                const Key key = keyOf(code);
                m_input.press(key, down);
                bool typed = false;
                if (down)
                {
                    typed = true;
                    if (code == AKEYCODE_DEL)
                    {
                        m_input.type(8);
                    }
                    else if (code == AKEYCODE_ENTER || code == AKEYCODE_NUMPAD_ENTER)
                    {
                        m_input.type(13);
                    }
                    else if (const u32 c = characterOf(code, AKeyEvent_getMetaState(event)); c >= 32)
                    {
                        m_input.type(c);
                    }
                    else
                    {
                        typed = false;
                    }
                }
                // Back is the game's Escape, not the system's leaving the app.
                return key != Key::None || typed ? 1 : 0;
            }

            // What a key types, with shift and the rest as they were: the phone's keyboard and a real one alike, by
            // Android's own KeyEvent, as the NDK doesn't say. 0 for none, or an accent that waits for the next key.
            u32 characterOf(int32_t code, int32_t meta)
            {
                JNIEnv* env = nullptr;
                if (g_app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || env == nullptr)
                {
                    return 0;
                }
                if (m_keyEventClass == nullptr)
                {
                    jclass found = env->FindClass("android/view/KeyEvent");
                    if (found == nullptr)
                    {
                        env->ExceptionClear();
                        return 0;
                    }
                    m_keyEventClass = static_cast<jclass>(env->NewGlobalRef(found));
                    env->DeleteLocalRef(found);
                    m_keyEventMake = env->GetMethodID(m_keyEventClass, "<init>", "(JJIIII)V");
                    m_keyEventChar = env->GetMethodID(m_keyEventClass, "getUnicodeChar", "(I)I");
                }
                if (m_keyEventMake == nullptr || m_keyEventChar == nullptr)
                {
                    env->ExceptionClear();
                    return 0;
                }
                jobject key = env->NewObject(m_keyEventClass, m_keyEventMake, static_cast<jlong>(0), static_cast<jlong>(0), AKEY_EVENT_ACTION_DOWN, code, 0, meta);
                const jint c = key ? env->CallIntMethod(key, m_keyEventChar, meta) : 0;
                if (key)
                {
                    env->DeleteLocalRef(key);
                }
                if (env->ExceptionCheck())
                {
                    env->ExceptionClear();
                    return 0;
                }
                return c > 0 && (c & 0x80000000) == 0 ? static_cast<u32>(c) : 0;   // the top bit: an accent, combined later
            }

            // Pads in the order they were first heard from; up to four.
            Gamepad* padOf(int32_t device)
            {
                for (u32 i = 0; i < kMaxPads; i++)
                {
                    if (m_padDevices[i] == device)
                    {
                        return &m_input.pads[i];
                    }
                }
                for (u32 i = 0; i < kMaxPads; i++)
                {
                    if (m_padDevices[i] == 0)
                    {
                        m_padDevices[i] = device;
                        m_input.pads[i].connected = true;
                        m_input.namePad(i, "Android pad");
                        return &m_input.pads[i];
                    }
                }
                return nullptr;
            }

            // Key and button ups go elsewhere while another app has focus, so nothing may stay held. Pad buttons are kept
            // from their events, not read each frame, so they are let go too.
            void letGo()
            {
                m_input.releaseAll();
                for (Gamepad& pad : m_input.pads)
                {
                    pad.buttons = 0;
                }
            }

            static void setButton(Gamepad& pad, Button button, bool down, u32&)
            {
                const u32 bit = 1u << static_cast<u32>(button);
                pad.buttons = down ? pad.buttons | bit : pad.buttons & ~bit;
            }

            AndroidWindow m_native;
            InputState m_input;
            std::vector<std::string> m_index;
            bool m_ownGame = false;   // a game of the player's own in the app's folder, not the package's
            int32_t m_padDevices[kMaxPads] = {};
            u32 m_hats = 0;
            bool m_focused = true;
            bool m_paused = false;
            jobject m_phoneVibrator = nullptr;   // a global reference, kept
            bool m_phoneBuzzing = false;
            bool m_askedToListen = false;   // the player, for the microphone: once a run
            bool m_askedToNotify = false;   // and for notices
            u32 m_notices = 0;
            jobject m_voice = nullptr;      // TextToSpeech, once something is said
            std::string m_toSay;            // waiting for its engine to be ready
            u32 m_sayTries = 0;
            jclass m_keyEventClass = nullptr;   // a global reference, kept
            jmethodID m_keyEventMake = nullptr, m_keyEventChar = nullptr;
            SleepHandler m_sleep = nullptr;
            void* m_sleepUser = nullptr;
        };

        // What the activity was started with: `adb shell am start -n com.teamresurgent.nexgen/android.app.NativeActivity
        // -e args "--screen space"` gives the engine those words, as a command line would.
        std::vector<std::string> startArguments(android_app* app)
        {
            std::vector<std::string> words;
            JNIEnv* env = nullptr;
            if (app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK || env == nullptr)
            {
                return words;
            }
            jobject activity = app->activity->clazz;
            jclass activityClass = env->GetObjectClass(activity);
            jmethodID getIntent = env->GetMethodID(activityClass, "getIntent", "()Landroid/content/Intent;");
            jobject intent = getIntent ? env->CallObjectMethod(activity, getIntent) : nullptr;
            if (intent)
            {
                jclass intentClass = env->GetObjectClass(intent);
                jmethodID getString = env->GetMethodID(intentClass, "getStringExtra", "(Ljava/lang/String;)Ljava/lang/String;");
                jstring key = env->NewStringUTF("args");
                jstring value = getString ? static_cast<jstring>(env->CallObjectMethod(intent, getString, key)) : nullptr;
                if (value)
                {
                    const char* text = env->GetStringUTFChars(value, nullptr);
                    std::string word;
                    for (const char* c = text; ; c++)
                    {
                        if (*c == ' ' || *c == 0)
                        {
                            if (!word.empty())
                            {
                                words.push_back(word);
                                word.clear();
                            }
                            if (*c == 0)
                            {
                                break;
                            }
                        }
                        else
                        {
                            word += *c;
                        }
                    }
                    env->ReleaseStringUTFChars(value, text);
                }
            }
            if (env->ExceptionCheck())
            {
                env->ExceptionClear();
            }
            app->activity->vm->DetachCurrentThread();
            return words;
        }
    }

    Platform* createPlatform()
    {
        if (g_app == nullptr)
        {
            return nullptr;
        }
        PlatformAndroid* platform = create<PlatformAndroid>(MemTag::General);
        if (platform && !platform->init())
        {
            destroy(platform);
            return nullptr;
        }
        return platform;
    }
}

void android_main(android_app* app)
{
    nx::g_app = app;
    nx::setLogSink(nx::logcatSink);
    std::vector<std::string> words = nx::startArguments(app);
    std::vector<char*> argv;
    static char program[] = "nexgen";
    argv.push_back(program);
    for (std::string& w : words)
    {
        argv.push_back(&w[0]);
    }
    argv.push_back(nullptr);
    const int code = nxAppMain(static_cast<int>(argv.size() - 1), argv.data());
    // The engine has ended: the activity too, and the process with it, so that a new start begins afresh.
    ANativeActivity_finish(app->activity);
    while (!app->destroyRequested)
    {
        int events = 0;
        android_poll_source* source = nullptr;
        if (ALooper_pollOnce(-1, nullptr, &events, reinterpret_cast<void**>(&source)) >= 0 && source)
        {
            source->process(app, source);
        }
    }
    exit(code);
}

// --- On Android's own thread ---

// The activity starts here, through the glue, which then calls on its own thread when it resumes and when it has the
// screen: the bars along the screen's edges hidden then (immersive: a swipe from an edge shows them a while), and drawn
// under the camera's cut-out too. Android lets only that thread change the window, and the engine's isn't it.
extern "C" void nxGlueOnCreate(ANativeActivity* activity, void* savedState, size_t savedStateSize);

namespace
{
    void (*g_glueResume)(ANativeActivity*) = nullptr;
    void (*g_glueFocus)(ANativeActivity*, int) = nullptr;
    void (*g_glueDestroy)(ANativeActivity*) = nullptr;
    ANativeActivity* g_uiActivity = nullptr;   // while there is one
    int g_toUi[2] = { -1, -1 };                // the engine's thread writes, Android's reads
    std::atomic<int> g_keyboardCover{ 0 };     // pixels, measured on Android's thread
    bool g_keyboardWanted = false;             // the engine's thread's

    // The keyboard on the screen: Android's InputMethodManager, as ANativeActivity_showSoftInput is ignored now. Typing
    // on it comes as key presses, as a real keyboard's.
    void softKeyboard(ANativeActivity* activity, bool show)
    {
        JNIEnv* env = activity->env;
        jclass activityClass = env->GetObjectClass(activity->clazz);
        jmethodID service = env->GetMethodID(activityClass, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
        jstring name = env->NewStringUTF("input_method");
        jobject manager = service ? env->CallObjectMethod(activity->clazz, service, name) : nullptr;
        jmethodID getWindow = env->GetMethodID(activityClass, "getWindow", "()Landroid/view/Window;");
        jobject window = getWindow ? env->CallObjectMethod(activity->clazz, getWindow) : nullptr;
        jclass windowClass = window ? env->GetObjectClass(window) : nullptr;
        jmethodID getDecorView = windowClass ? env->GetMethodID(windowClass, "getDecorView", "()Landroid/view/View;") : nullptr;
        jobject view = getDecorView ? env->CallObjectMethod(window, getDecorView) : nullptr;
        if (manager && view)
        {
            jclass managerClass = env->GetObjectClass(manager);
            if (show)
            {
                jmethodID showIt = env->GetMethodID(managerClass, "showSoftInput", "(Landroid/view/View;I)Z");
                if (showIt)
                {
                    env->CallBooleanMethod(manager, showIt, view, 0);
                }
            }
            else
            {
                jclass viewClass = env->GetObjectClass(view);
                jmethodID token = env->GetMethodID(viewClass, "getWindowToken", "()Landroid/os/IBinder;");
                jobject windowToken = token ? env->CallObjectMethod(view, token) : nullptr;
                jmethodID hideIt = env->GetMethodID(managerClass, "hideSoftInputFromWindow", "(Landroid/os/IBinder;I)Z");
                if (hideIt && windowToken)
                {
                    env->CallBooleanMethod(manager, hideIt, windowToken, 0);
                }
                if (windowToken)
                {
                    env->DeleteLocalRef(windowToken);
                }
                env->DeleteLocalRef(viewClass);
            }
            env->DeleteLocalRef(managerClass);
        }
        for (jobject o : { static_cast<jobject>(view), static_cast<jobject>(windowClass), window, manager, static_cast<jobject>(name), static_cast<jobject>(activityClass) })
        {
            if (o)
            {
                env->DeleteLocalRef(o);
            }
        }
        if (env->ExceptionCheck())
        {
            env->ExceptionClear();
        }
    }

    // How much of the window the keyboard covers, from the bottom: its insets (Android 11 on; before, none is said).
    int measureKeyboard(ANativeActivity* activity)
    {
        JNIEnv* env = activity->env;
        int cover = 0;
        jclass activityClass = env->GetObjectClass(activity->clazz);
        jmethodID getWindow = env->GetMethodID(activityClass, "getWindow", "()Landroid/view/Window;");
        jobject window = getWindow ? env->CallObjectMethod(activity->clazz, getWindow) : nullptr;
        jclass windowClass = window ? env->GetObjectClass(window) : nullptr;
        jmethodID getDecorView = windowClass ? env->GetMethodID(windowClass, "getDecorView", "()Landroid/view/View;") : nullptr;
        jobject view = getDecorView ? env->CallObjectMethod(window, getDecorView) : nullptr;
        jclass typeClass = env->FindClass("android/view/WindowInsets$Type");
        if (env->ExceptionCheck())
        {
            env->ExceptionClear();
            typeClass = nullptr;
        }
        jmethodID ime = typeClass ? env->GetStaticMethodID(typeClass, "ime", "()I") : nullptr;
        if (view && ime)
        {
            jclass viewClass = env->GetObjectClass(view);
            jmethodID getInsets = env->GetMethodID(viewClass, "getRootWindowInsets", "()Landroid/view/WindowInsets;");
            jobject insets = getInsets ? env->CallObjectMethod(view, getInsets) : nullptr;
            if (insets)
            {
                jclass insetsClass = env->GetObjectClass(insets);
                jmethodID of = env->GetMethodID(insetsClass, "getInsets", "(I)Landroid/graphics/Insets;");
                jobject sides = of ? env->CallObjectMethod(insets, of, env->CallStaticIntMethod(typeClass, ime)) : nullptr;
                if (sides)
                {
                    jclass sidesClass = env->GetObjectClass(sides);
                    jfieldID bottom = env->GetFieldID(sidesClass, "bottom", "I");
                    cover = bottom ? env->GetIntField(sides, bottom) : 0;
                    env->DeleteLocalRef(sidesClass);
                    env->DeleteLocalRef(sides);
                }
                env->DeleteLocalRef(insetsClass);
                env->DeleteLocalRef(insets);
            }
            env->DeleteLocalRef(viewClass);
        }
        for (jobject o : { static_cast<jobject>(typeClass), view, static_cast<jobject>(windowClass), window, static_cast<jobject>(activityClass) })
        {
            if (o)
            {
                env->DeleteLocalRef(o);
            }
        }
        if (env->ExceptionCheck())
        {
            env->ExceptionClear();
            cover = 0;
        }
        return cover > 0 ? cover : 0;
    }

    // On Android's thread, when the engine's has written: 1 to show the keyboard, 0 to hide it (the last one counts), 2
    // to measure it.
    int fromEngine(int fd, int, void*)
    {
        char said[16];
        int last = -1;
        bool measure = false;
        for (ssize_t n; (n = read(fd, said, sizeof(said))) > 0;)
        {
            for (ssize_t i = 0; i < n; i++)
            {
                if (said[i] == 2)
                {
                    measure = true;
                }
                else
                {
                    last = said[i];
                }
            }
        }
        if (last >= 0 && g_uiActivity)
        {
            softKeyboard(g_uiActivity, last != 0);
        }
        if (measure && g_uiActivity)
        {
            g_keyboardCover = measureKeyboard(g_uiActivity);
        }
        return 1;
    }

    void onDestroy(ANativeActivity* activity)
    {
        g_uiActivity = nullptr;
        g_glueDestroy(activity);
    }

    void immerse(ANativeActivity* activity)
    {
        JNIEnv* env = activity->env;
        jclass activityClass = env->GetObjectClass(activity->clazz);
        jmethodID getWindow = env->GetMethodID(activityClass, "getWindow", "()Landroid/view/Window;");
        jobject window = getWindow ? env->CallObjectMethod(activity->clazz, getWindow) : nullptr;
        if (window)
        {
            jclass windowClass = env->GetObjectClass(window);
            // Under the cut-out, on the short edges (LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES, 1).
            jmethodID getAttributes = env->GetMethodID(windowClass, "getAttributes", "()Landroid/view/WindowManager$LayoutParams;");
            jobject attributes = getAttributes ? env->CallObjectMethod(window, getAttributes) : nullptr;
            if (attributes)
            {
                jclass attributesClass = env->GetObjectClass(attributes);
                jfieldID cutout = env->GetFieldID(attributesClass, "layoutInDisplayCutoutMode", "I");
                jmethodID setAttributes = env->GetMethodID(windowClass, "setAttributes", "(Landroid/view/WindowManager$LayoutParams;)V");
                if (cutout && setAttributes && env->GetIntField(attributes, cutout) != 1)
                {
                    env->SetIntField(attributes, cutout, 1);
                    env->CallVoidMethod(window, setAttributes, attributes);
                }
                env->DeleteLocalRef(attributesClass);
                env->DeleteLocalRef(attributes);
            }
            // IMMERSIVE_STICKY, HIDE_NAVIGATION, FULLSCREEN and the layouts that go with them.
            jmethodID getDecorView = env->GetMethodID(windowClass, "getDecorView", "()Landroid/view/View;");
            jobject view = getDecorView ? env->CallObjectMethod(window, getDecorView) : nullptr;
            if (view)
            {
                jclass viewClass = env->GetObjectClass(view);
                jmethodID setVisibility = env->GetMethodID(viewClass, "setSystemUiVisibility", "(I)V");
                if (setVisibility)
                {
                    env->CallVoidMethod(view, setVisibility, 0x1000 | 0x400 | 0x200 | 0x100 | 0x4 | 0x2);
                }
                env->DeleteLocalRef(viewClass);
                env->DeleteLocalRef(view);
            }
            env->DeleteLocalRef(windowClass);
            env->DeleteLocalRef(window);
        }
        env->DeleteLocalRef(activityClass);
        if (env->ExceptionCheck())
        {
            env->ExceptionClear();
        }
    }

    void onResume(ANativeActivity* activity)
    {
        immerse(activity);
        g_glueResume(activity);
    }

    void onFocus(ANativeActivity* activity, int focused)
    {
        if (focused)
        {
            immerse(activity);
        }
        g_glueFocus(activity, focused);
    }
}

extern "C" JNIEXPORT void ANativeActivity_onCreate(ANativeActivity* activity, void* savedState, size_t savedStateSize)
{
    nxGlueOnCreate(activity, savedState, savedStateSize);
    g_glueResume = activity->callbacks->onResume;
    g_glueFocus = activity->callbacks->onWindowFocusChanged;
    g_glueDestroy = activity->callbacks->onDestroy;
    activity->callbacks->onResume = onResume;
    activity->callbacks->onWindowFocusChanged = onFocus;
    activity->callbacks->onDestroy = onDestroy;
    g_uiActivity = activity;
    if (g_toUi[0] < 0 && pipe2(g_toUi, O_CLOEXEC | O_NONBLOCK) == 0)
    {
        ALooper_addFd(ALooper_forThread(), g_toUi[0], ALOOPER_POLL_CALLBACK, ALOOPER_EVENT_INPUT, fromEngine, nullptr);
    }
    immerse(activity);
}

void nxSoftKeyboard(bool show)
{
    const char said = show ? 1 : 0;
    g_keyboardWanted = show;
    if (g_toUi[1] >= 0)
    {
        (void)write(g_toUi[1], &said, 1);
    }
}

int nxKeyboardCover()
{
    // Measured again each frame while it is wanted or still there, as it slides in and out.
    const int cover = g_keyboardCover;
    if ((g_keyboardWanted || cover > 0) && g_toUi[1] >= 0)
    {
        const char said = 2;
        (void)write(g_toUi[1], &said, 1);
    }
    return cover;
}
