/* Sound output on desktop. Only miniaudio's device is used: mixing and decoding are the engine's. */
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#define MINIAUDIO_IMPLEMENTATION
#include "third_party/miniaudio/miniaudio.h"

typedef void (*NxMix)(short* stereo, unsigned int frames, void* user);

typedef struct NxDevice
{
    ma_device device;
    NxMix mix;
    void* user;
    ma_uint32 lost; /* set when it stops without being asked to: unplugged, say */
} NxDevice;

static NxDevice g_device; /* there is one, and its address must not change */

static void fill(ma_device* device, void* output, const void* input, ma_uint32 frames)
{
    NxDevice* self = (NxDevice*)device->pUserData;
    (void)input;
    self->mix((short*)output, frames, self->user);
}

/* Told by miniaudio from its own thread. A stop it was asked for is told too; only the game's side knows which. */
static void told(const ma_device_notification* notification)
{
    if (notification->type == ma_device_notification_type_stopped)
    {
        NxDevice* self = (NxDevice*)notification->pDevice->pUserData;
        ma_atomic_store_32(&self->lost, 1);
    }
}

/* What there is to play on and to listen to, and those chosen: by name, "" for the system's own. */
static ma_context g_context;
static int g_contextMade = 0;
static char g_chosen[2][256];

static ma_context* contextOf(void)
{
    if (!g_contextMade)
    {
        g_contextMade = ma_context_init(NULL, 0, NULL, &g_context) == MA_SUCCESS ? 1 : -1;
    }
    return g_contextMade == 1 ? &g_context : NULL;
}

#ifdef __EMSCRIPTEN__
#include <emscripten.h>

/* In a browser miniaudio has only the browser's own speaker and microphone. The others are the browser's: listed as
   it lists them (named once the player has let the page hear the microphone), and chosen by giving each AudioContext
   the speaker as it is made (setSinkId) and getUserMedia the microphone. As miniaudio makes both again when one is
   chosen, the choice is heard at once. */
EM_JS(void, nxWebAudioStart, (void), {
    if (Module.nxAudio) return;
    var a = Module.nxAudio = { out: [], in: [], speaker: '', mic: '' };
    function list() {
        if (!navigator.mediaDevices || !navigator.mediaDevices.enumerateDevices) return;
        navigator.mediaDevices.enumerateDevices().then(function(all) {
            a.out = all.filter(function(d) { return d.kind === 'audiooutput' && d.deviceId !== 'default' && d.label; });
            a.in = all.filter(function(d) { return d.kind === 'audioinput' && d.deviceId !== 'default' && d.label; });
        });
    }
    list();
    if (navigator.mediaDevices) {
        navigator.mediaDevices.addEventListener('devicechange', list);
        var ask = navigator.mediaDevices.getUserMedia.bind(navigator.mediaDevices);
        navigator.mediaDevices.getUserMedia = function(wanted) {
            if (wanted && wanted.audio && a.mic) wanted = Object.assign({}, wanted, { audio: { deviceId: { exact: a.mic } } });
            return ask(wanted).then(function(stream) { list(); return stream; });
        };
    }
    var Made = window.AudioContext || window.webkitAudioContext;
    if (Made && Made.prototype.setSinkId) {
        var Speaking = function(options) {
            var context = new Made(options);
            if (a.speaker) context.setSinkId(a.speaker).catch(function() {});
            return context;
        };
        Speaking.prototype = Made.prototype;
        window.AudioContext = Speaking;
    }
});

EM_JS(int, nxWebAudioList, (int capture, char* names, int size, int most), {
    var a = Module.nxAudio;
    var list = a ? (capture ? a.in : a.out) : [];
    for (var i = 0; i < list.length && i < most; i++) stringToUTF8(list[i].label, names + i * size, size);
    return list.length;
});

EM_JS(void, nxWebAudioChoose, (int capture, const char* name), {
    var a = Module.nxAudio;
    if (!a) return;
    var label = UTF8ToString(name);
    var found = (capture ? a.in : a.out).filter(function(d) { return d.label === label; })[0];
    if (capture) a.mic = found ? found.deviceId : ''; else a.speaker = found ? found.deviceId : '';
});
#endif

/* Up to most names, each in size bytes: of those to play on (0), or listen to (1). How many there are. */
unsigned int nx_device_list(int capture, char* names, unsigned int size, unsigned int most)
{
#ifdef __EMSCRIPTEN__
    nxWebAudioStart();
    return (unsigned int)nxWebAudioList(capture, names, (int)size, (int)most);
#endif
    ma_device_info* playback = NULL;
    ma_device_info* microphones = NULL;
    ma_uint32 playbackCount = 0, microphoneCount = 0, i;
    ma_context* context = contextOf();
    if (context == NULL || ma_context_get_devices(context, &playback, &playbackCount, &microphones, &microphoneCount) != MA_SUCCESS)
    {
        return 0;
    }
    {
        const ma_device_info* list = capture ? microphones : playback;
        const ma_uint32 count = capture ? microphoneCount : playbackCount;
        for (i = 0; i < count && i < most; i++)
        {
            ma_strncpy_s(names + (size_t)i * size, size, list[i].name, (size_t)-1);
        }
        return count;
    }
}

void nx_device_choose(int capture, const char* name)
{
    ma_strncpy_s(g_chosen[capture ? 1 : 0], sizeof(g_chosen[0]), name ? name : "", (size_t)-1);
#ifdef __EMSCRIPTEN__
    nxWebAudioStart();
    nxWebAudioChoose(capture, g_chosen[capture ? 1 : 0]);
#endif
}

const char* nx_device_chosen(int capture)
{
    return g_chosen[capture ? 1 : 0];
}

/* The one chosen, found among them now; null for the system's own, or if it isn't there any more. */
static const ma_device_id* chosenId(int capture, ma_device_id* id)
{
    ma_device_info* playback = NULL;
    ma_device_info* microphones = NULL;
    ma_uint32 playbackCount = 0, microphoneCount = 0, i;
    ma_context* context = contextOf();
    const char* name = g_chosen[capture ? 1 : 0];
#ifdef __EMSCRIPTEN__
    /* The browser's own, which the page has been told to use. */
    (void)playback; (void)microphones; (void)playbackCount; (void)microphoneCount; (void)i; (void)context; (void)name; (void)id;
    return NULL;
#endif
    if (name[0] == 0 || context == NULL || ma_context_get_devices(context, &playback, &playbackCount, &microphones, &microphoneCount) != MA_SUCCESS)
    {
        return NULL;
    }
    for (i = 0; i < (capture ? microphoneCount : playbackCount); i++)
    {
        const ma_device_info* info = capture ? &microphones[i] : &playback[i];
        if (strcmp(info->name, name) == 0)
        {
            *id = info->id;
            return id;
        }
    }
    return NULL;
}

/* steady: more held ready, for a tool on a busy computer rather than a game, which wants it heard at once. */
int nx_device_start(NxMix mix, void* user, unsigned int rate, int steady)
{
#ifdef __EMSCRIPTEN__
    nxWebAudioStart();
#endif
    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    if (steady)
    {
        config.performanceProfile = ma_performance_profile_conservative;
        config.periodSizeInMilliseconds = 30;
        config.periods = 4;
        /* On Windows, its thread run as Pro Audio by the system: ahead of whatever else is keeping it busy. */
        config.wasapi.usage = ma_wasapi_usage_pro_audio;
    }
    ma_device_id id;
    config.playback.format = ma_format_s16;
    config.playback.channels = 2;
    config.playback.pDeviceID = chosenId(0, &id);
    config.sampleRate = rate;
    config.dataCallback = fill;
    config.notificationCallback = told;
    config.pUserData = &g_device;
    ma_atomic_store_32(&g_device.lost, 0);
    g_device.mix = mix;
    g_device.user = user;
    if (ma_device_init(contextOf(), &config, &g_device.device) != MA_SUCCESS)
    {
        return 0;
    }
    if (ma_device_start(&g_device.device) != MA_SUCCESS)
    {
        ma_device_uninit(&g_device.device);
        return 0;
    }
    return 1;
}

/* The microphone: one channel at the given rate, into a ring the game takes from; two seconds of room. */
static ma_device g_capture;
static ma_pcm_rb g_heard;
static int g_capturing = 0;

static void hear(ma_device* device, void* output, const void* input, ma_uint32 frames)
{
    (void)device;
    (void)output;
    while (frames > 0)
    {
        ma_uint32 room = frames;
        void* into = NULL;
        if (ma_pcm_rb_acquire_write(&g_heard, &room, &into) != MA_SUCCESS || room == 0)
        {
            return; /* full: what comes now is dropped, until the game takes some */
        }
        memcpy(into, input, room * sizeof(float));
        ma_pcm_rb_commit_write(&g_heard, room);
        input = (const float*)input + room;
        frames -= room;
    }
}

int nx_capture_start(unsigned int rate)
{
#ifdef __EMSCRIPTEN__
    nxWebAudioStart();
#endif
    ma_device_config config;
    ma_device_id id;
    if (g_capturing)
    {
        return 1;
    }
    if (ma_pcm_rb_init(ma_format_f32, 1, rate * 2, NULL, NULL, &g_heard) != MA_SUCCESS)
    {
        return 0;
    }
    config = ma_device_config_init(ma_device_type_capture);
    config.capture.format = ma_format_f32;
    config.capture.channels = 1;
    config.capture.pDeviceID = chosenId(1, &id);
    config.sampleRate = rate;
    config.dataCallback = hear;
    if (ma_device_init(contextOf(), &config, &g_capture) != MA_SUCCESS)
    {
        ma_pcm_rb_uninit(&g_heard);
        return 0;
    }
    if (ma_device_start(&g_capture) != MA_SUCCESS)
    {
        ma_device_uninit(&g_capture);
        ma_pcm_rb_uninit(&g_heard);
        return 0;
    }
    g_capturing = 1;
    return 1;
}

void nx_capture_stop(void)
{
    if (g_capturing)
    {
        ma_device_uninit(&g_capture);
        ma_pcm_rb_uninit(&g_heard);
        g_capturing = 0;
    }
}

unsigned int nx_capture_take(float* into, unsigned int most)
{
    unsigned int taken = 0;
    while (g_capturing && taken < most)
    {
        ma_uint32 count = most - taken;
        void* from = NULL;
        if (ma_pcm_rb_acquire_read(&g_heard, &count, &from) != MA_SUCCESS || count == 0)
        {
            break;
        }
        memcpy(into + taken, from, count * sizeof(float));
        ma_pcm_rb_commit_read(&g_heard, count);
        taken += count;
    }
    return taken;
}

void nx_device_stop(void)
{
    ma_device_uninit(&g_device.device);
}

/* Whether the one started has stopped by itself since, as one unplugged does: nothing is mixed until it is started again. */
int nx_device_lost(void)
{
    return ma_atomic_load_32(&g_device.lost) != 0 && !ma_device_is_started(&g_device.device);
}

const char* nx_device_name(void)
{
    return ma_get_backend_name(g_device.device.pContext->backend);
}
