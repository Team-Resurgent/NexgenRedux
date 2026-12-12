#include "bindings/bindings.h"
#include "base/math.h"
#include "audio/decoder.h"
#include "base/version.h"
#include "assets/decode.h"
#include "input/pad_mapping.h"
#include "script/debugger.h"
#include "bindings/script_refs.h"
#include "screens/screens.h"
#include "net/net.h"
#include "screens/playlist.h"
#include "video/video.h"

#include <scriptarray/scriptarray.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <type_traits>

namespace nx
{
    void* makeStringArray(asIScriptEngine* engine, const char** items, u32 count)
    {
        CScriptArray* list = CScriptArray::Create(engine->GetTypeInfoByDecl("array<string>"), count);
        for (u32 i = 0; i < count; i++)
        {
            *static_cast<std::string*>(list->At(i)) = items[i];
        }
        return list;
    }

    void releaseArray(void* array)
    {
        static_cast<CScriptArray*>(array)->Release();
    }

    bool resolveAsset(const Services& services, const char* name, char* out, size_t size)
    {
        return resolveAssetName(services.folder, name, out, size);
    }

    namespace
    {
        template <typename T>
        T* wrap(Asset* asset, Assets& owner)
        {
            T* handle = create<T>(MemTag::Script);
            handle->asset = asset;
            handle->owner = &owner;
            handle->refs = 1;
            return handle;
        }

        TextureRef* loadTexture(const std::string& name)
        {
            Services& s = services();
            char path[192];
            if (!resolveAsset(s, name.c_str(), path, sizeof(path)))
            {
                scriptError("asset names start with asset:, shared: or engine: (" + name + ")");
                return nullptr;
            }
            return wrap<TextureRef>(s.assets->texture(path), *s.assets);
        }

        Video* loadVideo(const std::string& name)
        {
            Services& s = services();
            FileData file;
            if (!readOwn(s, name.c_str(), file))
            {
                scriptError("there is no video " + name);
                return nullptr;
            }
            Video* v = create<Video>(MemTag::Script, *s.assets, *s.audio);
            if (v == nullptr)
            {
                return nullptr;
            }
            u8* bytes = file.data;
            const size_t size = file.size;
            file.data = nullptr;
            file.size = 0;
            if (!v->open(bytes, size))
            {
                v->release();
                scriptError(name + " isn't a video that can be played: MPEG-1, with MP2 sound if any, in a .mpg");
                return nullptr;
            }
            return v;
        }

        TextureRef* videoPicture(const Video* v)
        {
            Asset* a = v->picture();
            if (a == nullptr)
            {
                return nullptr;
            }
            services().assets->addRef(a);
            return wrap<TextureRef>(a, *services().assets);
        }

        TextureRef* makePicture(u32 width, u32 height)
        {
            Services& s = services();
            Asset* a = width && height && width <= 2048 && height <= 2048 ? s.assets->target(width, height) : nullptr;
            return a ? wrap<TextureRef>(a, *s.assets) : nullptr;
        }

        ModelRef* loadModelAsset(const std::string& name)
        {
            Services& s = services();
            char path[192];
            if (!resolveAsset(s, name.c_str(), path, sizeof(path)))
            {
                scriptError("asset names start with asset:, shared: or engine: (" + name + ")");
                return nullptr;
            }
            return wrap<ModelRef>(s.assets->model(path), *s.assets);
        }

        EffectUse* loadEffectAsset(const std::string& name)
        {
            Services& s = services();
            char path[192];
            if (!resolveAsset(s, name.c_str(), path, sizeof(path)))
            {
                scriptError("asset names start with asset:, shared: or engine: (" + name + ")");
                return nullptr;
            }
            EffectUse* use = create<EffectUse>(MemTag::Script);
            *use = {};
            use->asset = s.assets->effect(path);
            use->owner = s.assets;
            use->refs = 1;
            return use;
        }

        bool canvasEffect(const EffectUse* effect, Canvas* c)
        {
            if (effect)
            {
                effect->bind(*services().device);
            }
            return effect && c->effect(*effect->asset, effect->values, static_cast<float>(services().time));
        }

        // Drawing effects in use: each held until a later frame, as the canvas reads its values when it draws, and
        // forgets it at the start of each frame.
        std::vector<EffectUse*> g_drawingHeld;
        double g_drawingHeldAt = -1;
        void releaseDrawingEffects()
        {
            for (EffectUse* e : g_drawingHeld)
            {
                e->release();
            }
            g_drawingHeld.clear();
        }
        bool canvasUseEffect(EffectUse* effect, Canvas* c)
        {
            const double now = services().time;
            if (now != g_drawingHeldAt)
            {
                // A new frame: those held before it are no longer in the canvas's state.
                if (g_drawingHeldAt >= 0 && now > g_drawingHeldAt + 0.0001)
                {
                    releaseDrawingEffects();
                }
                g_drawingHeldAt = now;
            }
            if (effect == nullptr || !effect->asset->effect)
            {
                c->setEffect({}, nullptr, 0);
                return effect == nullptr;
            }
            effect->bind(*services().device);
            effect->addRef();
            g_drawingHeld.push_back(effect);
            c->setEffect(effect->asset->effect, effect->values, static_cast<float>(now));
            return true;
        }

        // A script's look: its settings are fields, so that they can be changed as numbers are.
        struct LookRef
        {
            ColorLook::Settings settings;
            ColorLook* look;
            int refs;

            void addRef() { refs++; }
            void release()
            {
                if (--refs == 0)
                {
                    destroy(look);
                    destroy(this);
                }
            }
        };
        static_assert(std::is_standard_layout_v<LookRef>);

        LookRef* makeLook()
        {
            LookRef* l = create<LookRef>(MemTag::Script);
            l->look = create<ColorLook>(MemTag::Script);
            l->refs = 1;
            return l;
        }
        LookRef* makeLookNamed(const std::string& name)
        {
            LookRef* l = makeLook();
            if (!l->look->preset(name.c_str()))
            {
                l->release();
                scriptError("no look is called " + name);
                return nullptr;
            }
            l->settings = l->look->settings;
            return l;
        }
        bool lookPreset(const std::string& name, LookRef* l)
        {
            l->look->settings = l->settings;
            const bool known = l->look->preset(name.c_str());
            l->settings = l->look->settings;
            return known;
        }
        bool lookLoad(const std::string& name, LookRef* l)
        {
            Services& s = services();
            char path[192];
            FileData file;
            if (!resolveAsset(s, name.c_str(), path, sizeof(path)) || strncmp(path, "http", 4) == 0)
            {
                scriptError("asset names start with asset:, shared: or engine: (" + name + ")");
                return false;
            }
            return s.platform->readFile(path, file, MemTag::General) && l->look->readCube(reinterpret_cast<const char*>(file.data), file.size);
        }
        void lookForget(LookRef* l) { l->look->forgetCube(); }
        bool lookLoaded(const LookRef* l) { return l->look->hasCube(); }
        Color lookApply(const Color& c, LookRef* l)
        {
            l->look->settings = l->settings;
            float rgb[3] = { c.r, c.g, c.b };
            l->look->apply(rgb);
            return { rgb[0], rgb[1], rgb[2], c.a };
        }
        bool canvasGrade(LookRef* l, float strength, Canvas* c)
        {
            if (l == nullptr)
            {
                return false;
            }
            l->look->settings = l->settings;
            return c->grade(*l->look, strength);
        }

        FontRef* loadFont(const std::string& name, u32 size)
        {
            Services& s = services();
            char path[192];
            if (!resolveAsset(s, name.c_str(), path, sizeof(path)))
            {
                scriptError("asset names start with asset:, shared: or engine: (" + name + ")");
                return nullptr;
            }
            return wrap<FontRef>(s.assets->font(path, size), *s.assets);
        }

        FontRef* loadImageFont(const std::string& name, const std::string& glyphs, u32 size, u32 spacing)
        {
            Services& s = services();
            char path[192];
            if (!resolveAsset(s, name.c_str(), path, sizeof(path)))
            {
                scriptError("asset names start with asset:, shared: or engine: (" + name + ")");
                return nullptr;
            }
            if (glyphs.empty())
            {
                scriptError("an image font needs the glyphs it shows, in order");
                return nullptr;
            }
            return wrap<FontRef>(s.assets->imageFont(path, glyphs.c_str(), spacing, size), *s.assets);
        }

        SoundRef* loadSoundAsset(const std::string& name)
        {
            Services& s = services();
            char path[192];
            if (!resolveAsset(s, name.c_str(), path, sizeof(path)))
            {
                scriptError("asset names start with asset:, shared: or engine: (" + name + ")");
                return nullptr;
            }
            return wrap<SoundRef>(s.assets->sound(path), *s.assets);
        }

        u32 cachePending() { return services().assets->pending(); }
        u32 cacheTextureKilobytes() { return static_cast<u32>((services().assets->stats().typeBytes[0] + services().assets->stats().typeBytes[1]) / 1024); }
        u32 cacheSoundKilobytes() { return static_cast<u32>(services().assets->stats().typeBytes[2] / 1024); }
        u32 cacheSoundBudgetKilobytes() { return static_cast<u32>(services().assets->budget(AssetType::Sound) / 1024); }
        u32 cacheInUse() { return services().assets->stats().inUse; }
        u32 cacheWarm() { return services().assets->stats().warm; }
        u32 cacheHits() { return services().assets->stats().hits; }
        u32 cacheLoads() { return services().assets->stats().loads; }
        u32 cacheEvictions() { return services().assets->stats().evictions; }
        u32 cacheKilobytes()
        {
            const AssetStats a = services().assets->stats();
            return static_cast<u32>((a.inUseBytes + a.warmBytes) / 1024);
        }
        u32 cacheBudgetKilobytes() { return static_cast<u32>(services().assets->budget(AssetType::Texture) / 1024); }
        void cacheTrim() { services().assets->trim(); }

        // --- Canvas: scripts pass handles and references, the canvas takes the assets behind them ---

        const Asset* assetOf(const AssetHandle* handle)
        {
            if (handle == nullptr)
            {
                scriptError("null texture or font");
                return nullptr;
            }
            return handle->asset;
        }

        bool beginPicture(const TextureRef* t, const Color& clear, Canvas* c) { return t && t->asset && c->beginTarget(*t->asset, clear); }
        bool drawOnPicture(const TextureRef* t, Canvas* c) { return t && t->asset && c->beginTarget(*t->asset, Color{ 0, 0, 0, 0 }, true); }
        void drawPolygon(const CScriptArray* points, const Color& color, Canvas* c)
        {
            Vec2 p[Canvas::kMostPoints];
            c->polygon(p, copyArray(points, p, Canvas::kMostPoints), color);
        }
        void drawPolygonLine(const CScriptArray* points, float thickness, const Color& color, Canvas* c)
        {
            Vec2 p[Canvas::kMostPoints];
            c->polyline(p, copyArray(points, p, Canvas::kMostPoints), thickness, color, true);
        }
        void drawPolyline(const CScriptArray* points, float thickness, const Color& color, Canvas* c)
        {
            Vec2 p[Canvas::kMostPoints];
            c->polyline(p, copyArray(points, p, Canvas::kMostPoints), thickness, color, false);
        }
        void drawMesh(const TextureRef* t, const CScriptArray* points, const CScriptArray* uvs, const Color& tint, const CScriptArray* triangles, const CScriptArray* colors, Canvas* c)
        {
            constexpr u32 kMost = 4096;
            const u32 count = points ? points->GetSize() : 0;
            if ((uvs && uvs->GetSize() < count) || (colors && colors->GetSize() < count) || count > kMost)
            {
                scriptError(count > kMost ? "a mesh has up to 4096 points" : "a mesh needs as many uvs and colours as points");
                return;
            }
            // One block for the points, uvs and colours, for this draw only.
            const size_t bytes = count * (2 * sizeof(Vec2) + sizeof(Color));
            u8* block = count ? static_cast<u8*>(memAlloc(bytes, MemTag::Frame)) : nullptr;
            if (block == nullptr)
            {
                return;
            }
            Vec2* p = reinterpret_cast<Vec2*>(block);
            Vec2* uv = p + count;
            Color* k = reinterpret_cast<Color*>(uv + count);
            copyArray(points, p, count);
            copyArray(uvs, uv, count);
            copyArray(colors, k, count);
            const u32 indexCount = triangles ? triangles->GetSize() : 0;
            c->mesh(t ? assetOf(t) : nullptr, p, uvs ? uv : nullptr, colors ? k : nullptr, count, indexCount ? static_cast<const u32*>(triangles->At(0)) : nullptr, indexCount, tint);
            memFree(block);
        }
        void drawQuads(const CScriptArray* corners, const CScriptArray* which, const CScriptArray* colors, Canvas* c)
        {
            const u32 shades = colors->GetSize();
            const u32 count = which->GetSize();
            if (corners->GetSize() / 4 < count)
            {
                scriptError("quads need four corners for each");
                return;
            }
            const u32 two[6] = { 0, 1, 2, 0, 2, 3 };
            for (u32 i = 0; i < count; i++)
            {
                const u32 shade = *static_cast<const u32*>(which->At(i));
                if (shade >= shades)
                {
                    continue;
                }
                const Color& color = *static_cast<const Color*>(colors->At(shade));
                Vec2 p[4];
                for (u32 j = 0; j < 4; j++)
                {
                    p[j] = *static_cast<const Vec2*>(corners->At(i * 4 + j));
                }
                c->mesh(nullptr, p, nullptr, nullptr, 4, two, 6, color);
            }
        }
        void endPicture(Canvas* c) { c->endTarget(); }
        // Enums go to scripts as whole ints: a smaller one leaves the rest of the register as it was.
        int canvasBlend(const Canvas* c) { return static_cast<int>(c->blend()); }
        int canvasFilter(const Canvas* c) { return static_cast<int>(c->filter()); }

        // How a texture is read: kept with the image, and told to each texture it gets as it arrives or is reloaded.
        void textureSampling(TextureRef* t)
        {
            if (t->asset->texture)
            {
                services().device->setTextureSampling(t->asset->texture, t->asset->wrap, t->asset->anisotropy);
            }
        }
        int textureWrap(const TextureRef* t) { return static_cast<int>(t->asset->wrap); }
        void textureSetWrap(int wrap, TextureRef* t)
        {
            if (wrap < 0 || wrap > static_cast<int>(gpu::Wrap::Mirror))
            {
                scriptError("not a Wrap");
                return;
            }
            t->asset->wrap = static_cast<gpu::Wrap>(wrap);
            textureSampling(t);
        }
        u32 textureAnisotropy(const TextureRef* t) { return t->asset->anisotropy; }
        void textureSetAnisotropy(u32 anisotropy, TextureRef* t)
        {
            t->asset->anisotropy = static_cast<u8>(anisotropy > 16 ? 16 : anisotropy);
            textureSampling(t);
        }

        // --- Batches: many sprites of one picture, kept, and drawn at once ---

        struct BatchRef
        {
            int refs = 1;
            TextureRef* texture = nullptr;
            GrowArray<BatchSprite, MemTag::Script> sprites;

            void addRef() { refs++; }
            void release()
            {
                if (--refs == 0)
                {
                    if (texture)
                    {
                        texture->release();
                    }
                    destroy(this);
                }
            }
        };

        constexpr u32 kMostInBatch = 65536;

        BatchRef* makeBatch(TextureRef* texture)
        {
            BatchRef* b = create<BatchRef>(MemTag::Script);
            if (b && texture)
            {
                texture->addRef();
                b->texture = texture;
            }
            return b;
        }
        u32 batchPush(BatchRef* b, const BatchSprite& sprite)
        {
            if (b->sprites.count() >= kMostInBatch || !b->sprites.push(sprite))
            {
                scriptError("a batch holds up to 65536 sprites");
                return 0;
            }
            return b->sprites.count() - 1;
        }
        u32 batchAdd(float x, float y, float w, float h, const Color& color, float rotation, BatchRef* b)
        {
            return batchPush(b, { x, y, w, h, rotation, 0, 0, 1, 1, color, false });
        }
        u32 batchAddPart(float x, float y, float w, float h, float sx, float sy, float sw, float sh, const Color& color, float rotation, BatchRef* b)
        {
            return batchPush(b, { x, y, w, h, rotation, sx, sy, sx + sw, sy + sh, color, true });
        }
        BatchSprite frameOf(u32 columns, u32 rows, u32 frame, float x, float y, float w, float h, const Color& color, float rotation)
        {
            columns = columns ? columns : 1;
            rows = rows ? rows : 1;
            frame %= columns * rows;
            const float fw = 1.0f / static_cast<float>(columns), fh = 1.0f / static_cast<float>(rows);
            const float u = static_cast<float>(frame % columns) * fw, v = static_cast<float>(frame / columns) * fh;
            return { x, y, w, h, rotation, u, v, u + fw, v + fh, color, false };
        }
        u32 batchAddFrame(u32 columns, u32 rows, u32 frame, float x, float y, float w, float h, const Color& color, float rotation, BatchRef* b)
        {
            return batchPush(b, frameOf(columns, rows, frame, x, y, w, h, color, rotation));
        }
        BatchSprite* batchAt(BatchRef* b, u32 index)
        {
            if (index >= b->sprites.count())
            {
                scriptError("there is no sprite " + std::to_string(index) + " in the batch");
                return nullptr;
            }
            return &b->sprites[index];
        }
        void batchMove(u32 index, float x, float y, float rotation, BatchRef* b)
        {
            if (BatchSprite* p = batchAt(b, index))
            {
                p->x = x;
                p->y = y;
                p->rotation = rotation;
            }
        }
        void batchResize(u32 index, float w, float h, BatchRef* b)
        {
            if (BatchSprite* p = batchAt(b, index))
            {
                p->w = w;
                p->h = h;
            }
        }
        void batchColor(u32 index, const Color& color, BatchRef* b)
        {
            if (BatchSprite* p = batchAt(b, index))
            {
                p->color = color;
            }
        }
        void batchFrame(u32 index, u32 columns, u32 rows, u32 frame, BatchRef* b)
        {
            if (BatchSprite* p = batchAt(b, index))
            {
                *p = frameOf(columns, rows, frame, p->x, p->y, p->w, p->h, p->color, p->rotation);
            }
        }
        void batchPart(u32 index, float sx, float sy, float sw, float sh, BatchRef* b)
        {
            if (BatchSprite* p = batchAt(b, index))
            {
                p->u0 = sx;
                p->v0 = sy;
                p->u1 = sx + sw;
                p->v1 = sy + sh;
                p->pixels = true;
            }
        }
        Vec2 batchPlace(u32 index, BatchRef* b)
        {
            const BatchSprite* p = batchAt(b, index);
            return p ? Vec2(p->x, p->y) : Vec2();
        }
        void batchRemoveLast(BatchRef* b)
        {
            if (b->sprites.count())
            {
                b->sprites.resize(b->sprites.count() - 1);
            }
        }
        void batchClear(BatchRef* b) { b->sprites.clear(); }
        u32 batchCount(const BatchRef* b) { return b->sprites.count(); }
        TextureRef* batchTexture(const BatchRef* b)
        {
            if (b->texture)
            {
                b->texture->addRef();
            }
            return b->texture;
        }
        void drawBatch(const BatchRef* b, float x, float y, const Color& tint, Canvas* c)
        {
            if (b == nullptr || b->sprites.count() == 0)
            {
                return;
            }
            const Asset* a = b->texture ? assetOf(b->texture) : nullptr;
            if (b->texture && (a == nullptr || !a->ready))
            {
                return;  // not here yet: drawn when it is
            }
            c->batch(a, &b->sprites[0], b->sprites.count(), x, y, tint);
        }
        void drawImage(const TextureRef* t, float x, float y, const Color& tint, Canvas* c)
        {
            if (const Asset* a = assetOf(t)) c->image(*a, x, y, t->width(), t->height(), tint);
        }
        void drawImageSized(const TextureRef* t, float x, float y, float w, float h, const Color& tint, Canvas* c)
        {
            if (const Asset* a = assetOf(t)) c->image(*a, x, y, w, h, tint);
        }
        void drawImagePart(const TextureRef* t, float x, float y, float w, float h, float sx, float sy, float sw, float sh, const Color& tint, Canvas* c)
        {
            if (const Asset* a = assetOf(t)) c->imagePart(*a, x, y, w, h, sx, sy, sw, sh, tint);
        }
        void drawSprite(const TextureRef* t, u32 columns, u32 rows, u32 frame, float x, float y, float w, float h, const Color& tint, Canvas* c)
        {
            if (const Asset* a = assetOf(t)) c->sprite(*a, columns, rows, frame, x, y, w, h, tint);
        }
        void drawNineSlice(const TextureRef* t, float x, float y, float w, float h, float corner, const Color& tint, Canvas* c)
        {
            if (const Asset* a = assetOf(t)) c->nineSlice(*a, x, y, w, h, corner, tint);
        }
        void drawTile(const TextureRef* t, float x, float y, float w, float h, float tw, float th, float ox, float oy, const Color& tint, Canvas* c)
        {
            if (const Asset* a = assetOf(t)) c->tile(*a, x, y, w, h, tw, th, ox, oy, tint);
        }
        float drawText(const FontRef* f, const std::string& text, float x, float y, const Color& color, Align align, Canvas* c)
        {
            const Asset* a = assetOf(f);
            return a ? c->text(*a, text.c_str(), x, y, color, align) : 0;
        }
        float drawParagraph(const FontRef* f, const std::string& text, float x, float y, float width, const Color& color, Align align, Canvas* c)
        {
            const Asset* a = assetOf(f);
            return a ? c->paragraph(*a, text.c_str(), x, y, width, color, align) : 0;
        }
        float drawRich(const FontRef* f, const std::string& text, float x, float y, float width, const Color& color, Align align, Canvas* c)
        {
            const Asset* a = assetOf(f);
            return a ? c->rich(*a, text.c_str(), x, y, width, color, align) : 0;
        }
        float richHeight(const FontRef* f, const std::string& text, float width, Canvas* c)
        {
            const Asset* a = assetOf(f);
            return a ? c->richHeight(*a, text.c_str(), width) : 0;
        }
        Vec2 fontMeasure(const std::string& text, const FontRef* f) { return services().canvas->measure(*f->asset, text.c_str()); }

        // --- Sound ---

        // A script's name for something playing. Safe to keep after it has ended.
        struct PlayingSound
        {
            u32 value;  // no initial value: only plain types are returned the same way by every compiler
            Voice voice() const { return { value }; }
            bool playing() const { return services().audio->playing(voice()); }
            float position() const { return services().audio->position(voice()); }
            void stop(float fade) { services().audio->stop(voice(), fade); }
            void setVolume(float volume, float seconds) { services().audio->setVolume(voice(), volume, seconds); }
            void setPan(float pan) { services().audio->setPan(voice(), pan); }
            void setPitch(float pitch) { services().audio->setPitch(voice(), pitch); }
            void setPaused(bool paused) { services().audio->setPaused(voice(), paused); }
            void keep() { services().audio->keep(voice()); }
            void seek(float seconds) { services().audio->seek(voice(), seconds); }
            void loop(bool on, float start, float end) { services().audio->setLoop(voice(), on, start, end); }
        };

        static_assert(std::is_trivial_v<PlayingSound>);

        void makePlaying(void* memory) { new (memory) PlayingSound{ 0 }; }
        PlayingSound audioKept() { return PlayingSound{ services().audio->kept().value }; }

        PlayingSound playSound(const SoundRef& sound, const PlayOptions& options)
        {
            Services& s = services();
            PlayingSound playing = { 0 };
            if (sound.asset->sound)
            {
                // The voice holds on to the sound until it has finished with it.
                s.assets->addRef(sound.asset);
                playing.value = s.audio->play(*sound.asset->sound, sound.asset, options).value;
                if (playing.value == 0)
                {
                    s.assets->release(sound.asset);
                }
            }
            return playing;
        }

        PlayingSound soundPlay(float volume, float pan, float pitch, bool loop, SoundRef* sound)
        {
            PlayOptions o;
            o.volume = volume;
            o.pan = pan;
            o.pitch = pitch;
            o.loop = loop;
            return playSound(*sound, o);
        }

        // --- Sound that scripts make ---

        // Samples a script fills, one at a time, and plays: each play has a copy of its own, so they can be changed
        // while it plays.
        struct SamplesRef
        {
            int refs = 1;
            u32 frames = 0, rate = 0, channels = 0;
            i16* data = nullptr;
            void addRef() { refs++; }
            void release()
            {
                if (--refs == 0)
                {
                    memFree(data);
                    destroy(this);
                }
            }
        };

        constexpr size_t kMostSampleBytes = 32u * 1024 * 1024;

        SamplesRef* adoptSamples(i16* data, u32 frames, u32 rate, u32 channels)
        {
            SamplesRef* s = create<SamplesRef>(MemTag::Script);
            if (s == nullptr)
            {
                memFree(data);
                return nullptr;
            }
            s->data = data;
            s->frames = frames;
            s->rate = rate;
            s->channels = channels;
            return s;
        }

        // What there is to play on and listen to, and choosing one. Remembering the choice is the game's to do.
        CScriptArray* deviceList(bool microphone)
        {
            CScriptArray* out = CScriptArray::Create(asGetActiveContext()->GetEngine()->GetTypeInfoByDecl("array<string>"));
            AudioOutput* output = services().audio->output();
            static char names[32][128];
            const u32 count = output ? output->devices(microphone, names, 32) : 0;
            for (u32 i = 0; i < count && i < 32; i++)
            {
                std::string name = names[i];
                out->InsertLast(&name);
            }
            return out;
        }
        std::string deviceChosen(bool microphone)
        {
            AudioOutput* output = services().audio->output();
            return output ? output->chosen(microphone) : "";
        }
        void chooseDevice(bool microphone, const std::string& name)
        {
            if (AudioOutput* output = services().audio->output())
            {
                output->choose(microphone, name.c_str());
            }
        }
        CScriptArray* audioDevices() { return deviceList(false); }
        std::string audioDevice() { return deviceChosen(false); }
        void audioSetDevice(const std::string& name) { chooseDevice(false, name); }
        CScriptArray* micDevices() { return deviceList(true); }
        std::string micDevice() { return deviceChosen(true); }
        void micSetDevice(const std::string& name) { chooseDevice(true, name); }

        // The microphone.
        bool micListen() { return services().platform->mayListen() && services().audio->listen(true); }
        void micStop() { services().audio->listen(false); }
        bool micListening() { return services().audio->listening(); }
        float micLevel() { return services().audio->hearingLevel(); }
        u32 micRate() { return services().audio->hearingRate(); }
        // What it has heard since last asked, as samples of one channel; null if nothing.
        SamplesRef* micHeard()
        {
            Audio& audio = *services().audio;
            const u32 rate = audio.hearingRate();
            if (!audio.listening() || rate < 1000)
            {
                return nullptr;
            }
            float chunk[1024];
            GrowArray<i16, MemTag::Audio> kept;
            for (u32 got = audio.takeHeard(chunk, 1024); got; got = audio.takeHeard(chunk, 1024))
            {
                for (u32 i = 0; i < got; i++)
                {
                    const float v = chunk[i] < -1 ? -1 : chunk[i] > 1 ? 1 : chunk[i];
                    kept.push(static_cast<i16>(v * 32767));
                }
            }
            if (kept.count() == 0)
            {
                return nullptr;
            }
            i16* data = static_cast<i16*>(memAlloc(kept.count() * sizeof(i16), MemTag::Audio));
            if (data == nullptr)
            {
                return nullptr;
            }
            memcpy(data, kept.begin(), kept.count() * sizeof(i16));
            return adoptSamples(data, kept.count(), rate, 1);
        }

        SamplesRef* makeSamples(u32 frames, u32 rate, u32 channels)
        {
            const size_t bytes = static_cast<size_t>(frames) * channels * sizeof(i16);
            if (frames == 0 || channels < 1 || channels > 2 || rate < 1000 || rate > 96000 || bytes > kMostSampleBytes)
            {
                scriptError("samples are 1 or 2 channels, 1000 to 96000 a second, and up to 32 MB");
                return nullptr;
            }
            i16* data = static_cast<i16*>(memAlloc(bytes, MemTag::Audio));
            if (data == nullptr)
            {
                scriptError("there isn't the memory for so many samples");
                return nullptr;
            }
            memset(data, 0, bytes);
            return adoptSamples(data, frames, rate, channels);
        }

        SamplesRef* samplesOf(const u8* bytes, size_t size, const std::string& name)
        {
            SoundData* sound = loadSound(bytes, size);
            if (sound == nullptr)
            {
                scriptError(name + " isn't a sound that can be read: WAV, Ogg or cooked");
                return nullptr;
            }
            u32 frames = 0;
            const size_t frameBytes = (sound->channels ? sound->channels : 1) * sizeof(i16);
            i16* data = decodeAll(*sound, frames, static_cast<u32>(kMostSampleBytes / frameBytes));
            const u32 channels = sound->channels, rate = sound->rate;
            freeSound(sound);
            if (data == nullptr || frames == 0 || static_cast<size_t>(frames) * channels * sizeof(i16) > kMostSampleBytes)
            {
                memFree(data);
                scriptError(name + " is too long to hold as samples: up to 32 MB");
                return nullptr;
            }
            return adoptSamples(data, frames, rate, channels);
        }
        SamplesRef* loadSamples(const std::string& name)
        {
            Services& s = services();
            FileData file;
            std::string kept;
            const bool saved = name.compare(0, 6, "saved:") == 0;
            if (saved && !savedFileName(name, ".wav", kept))
            {
                scriptError("saved sounds have short, plain names that end in .wav (" + name + ")");
                return nullptr;
            }
            if (saved ? !s.platform->loadSave(kept.c_str(), file) : !readOwn(s, name.c_str(), file))
            {
                return nullptr;
            }
            return samplesOf(file.data, file.size, name);
        }
        SamplesRef* samplesFrom(const std::string& bytes)
        {
            return samplesOf(reinterpret_cast<const u8*>(bytes.data()), bytes.size(), "those bytes");
        }

        // As a WAV file's bytes: 16 bits, as many channels and as fast as they are.
        std::string samplesWav(const SamplesRef* s)
        {
            const u32 data = s->frames * s->channels * 2;
            std::string out(44 + data, '\0');
            u8* w = reinterpret_cast<u8*>(&out[0]);
            const auto put32 = [&](size_t at, u32 v) { for (u32 i = 0; i < 4; i++) w[at + i] = static_cast<u8>(v >> (i * 8)); };
            const auto put16 = [&](size_t at, u32 v) { w[at] = static_cast<u8>(v); w[at + 1] = static_cast<u8>(v >> 8); };
            memcpy(w, "RIFF", 4);
            put32(4, 36 + data);
            memcpy(w + 8, "WAVEfmt ", 8);
            put32(16, 16);
            put16(20, 1);
            put16(22, s->channels);
            put32(24, s->rate);
            put32(28, s->rate * s->channels * 2);
            put16(32, s->channels * 2);
            put16(34, 16);
            memcpy(w + 36, "data", 4);
            put32(40, data);
            for (size_t i = 0; i < static_cast<size_t>(s->frames) * s->channels; i++)
            {
                put16(44 + i * 2, static_cast<u16>(s->data[i]));
            }
            return out;
        }
        bool samplesSave(const std::string& name, const SamplesRef* s)
        {
            Services& sv = services();
            std::string kept;
            if (!savedFileName(name, ".wav", kept))
            {
                scriptError("sounds are saved as saved:, then a short, plain name that ends in .wav (" + name + ")");
                return false;
            }
            if (sv.save->readOnly())
            {
                return true;
            }
            const std::string wav = samplesWav(s);
            return sv.platform->writeSave(kept.c_str(), wav.data(), wav.size());
        }

        i16 toSample(float v) { return static_cast<i16>(v <= -1 ? -32767 : v >= 1 ? 32767 : v * 32767.0f); }
        float samplesGet(u32 frame, u32 channel, const SamplesRef* s)
        {
            return frame < s->frames && channel < s->channels ? s->data[static_cast<size_t>(frame) * s->channels + channel] / 32767.0f : 0;
        }
        void samplesSet(u32 frame, float value, SamplesRef* s)
        {
            if (frame < s->frames)
            {
                for (u32 c = 0; c < s->channels; c++)
                {
                    s->data[static_cast<size_t>(frame) * s->channels + c] = toSample(value);
                }
            }
        }
        void samplesSetBoth(u32 frame, float left, float right, SamplesRef* s)
        {
            if (frame < s->frames)
            {
                i16* at = s->data + static_cast<size_t>(frame) * s->channels;
                at[0] = toSample(s->channels == 2 ? left : (left + right) * 0.5f);
                if (s->channels == 2)
                {
                    at[1] = toSample(right);
                }
            }
        }
        u32 samplesFrames(const SamplesRef* s) { return s->frames; }
        u32 samplesRate(const SamplesRef* s) { return s->rate; }
        u32 samplesChannels(const SamplesRef* s) { return s->channels; }
        float samplesSeconds(const SamplesRef* s) { return static_cast<float>(s->frames) / static_cast<float>(s->rate); }

        struct OwnSound
        {
            SoundData data;
            static void free(void* p)
            {
                OwnSound* o = static_cast<OwnSound*>(p);
                memFree(o->data.data);
                destroy(o);
            }
        };

        PlayingSound samplesPlay(float volume, float pan, float pitch, bool loop, const SamplesRef* s)
        {
            Services& services_ = services();
            PlayingSound playing = { 0 };
            const size_t bytes = static_cast<size_t>(s->frames) * s->channels * sizeof(i16);
            OwnSound* own = create<OwnSound>(MemTag::Audio);
            u8* copy = own ? static_cast<u8*>(memAlloc(bytes, MemTag::Audio)) : nullptr;
            if (copy == nullptr)
            {
                destroy(own);
                return playing;
            }
            memcpy(copy, s->data, bytes);
            own->data.kind = SoundKind::Pcm;
            own->data.channels = s->channels;
            own->data.rate = s->rate;
            own->data.frames = s->frames;
            own->data.data = copy;
            own->data.bytes = bytes;
            PlayOptions o;
            o.volume = volume;
            o.pan = pan;
            o.pitch = pitch;
            o.loop = loop;
            playing.value = services_.audio->playOwn(own->data, own, OwnSound::free, o).value;
            if (playing.value == 0)
            {
                OwnSound::free(own);
            }
            return playing;
        }

        // Sound written as it plays, as a synthesiser or an emulator makes it: shared by the script and the voice
        // playing it, and freed when both have let go.
        struct StreamHolder
        {
            SoundData data;
            SoundStream stream;
            int users = 1;
            static void letGo(void* p)
            {
                StreamHolder* h = static_cast<StreamHolder*>(p);
                if (--h->users == 0)
                {
                    memFree(h->stream.samples);
                    destroy(h);
                }
            }
        };

        struct StreamRef
        {
            int refs = 1;
            StreamHolder* holder = nullptr;
            PlayingSound voice = { 0 };
            void addRef() { refs++; }
            void release()
            {
                if (--refs == 0)
                {
                    // What has been written plays to its end.
                    holder->stream.over.store(true, std::memory_order_release);
                    StreamHolder::letGo(holder);
                    destroy(this);
                }
            }
        };

        StreamRef* makeStream(u32 rate, u32 channels, float seconds)
        {
            if (channels < 1 || channels > 2 || rate < 1000 || rate > 96000)
            {
                scriptError("a stream is 1 or 2 channels, 1000 to 96000 a second");
                return nullptr;
            }
            const float kept = seconds < 0.02f ? 0.02f : seconds > 4 ? 4 : seconds;
            StreamHolder* h = create<StreamHolder>(MemTag::Audio);
            StreamRef* r = h ? create<StreamRef>(MemTag::Script) : nullptr;
            if (r == nullptr)
            {
                destroy(h);
                return nullptr;
            }
            h->stream.capacity = static_cast<u32>(static_cast<float>(rate) * kept);
            h->stream.channels = channels;
            h->stream.samples = static_cast<i16*>(memAlloc(static_cast<size_t>(h->stream.capacity) * channels * sizeof(i16), MemTag::Audio));
            if (h->stream.samples == nullptr)
            {
                destroy(r);
                destroy(h);
                scriptError("there isn't the memory for that stream");
                return nullptr;
            }
            h->data.kind = SoundKind::Stream;
            h->data.channels = channels;
            h->data.rate = rate;
            h->data.data = reinterpret_cast<u8*>(&h->stream);
            r->holder = h;
            return r;
        }

        u32 streamWrite(const CScriptArray& samples, StreamRef* r)
        {
            SoundStream& s = r->holder->stream;
            const u32 channels = s.channels;
            const u32 frames = samples.GetSize() / channels;
            i16 chunk[512 * 2];
            u32 done = 0;
            while (done < frames)
            {
                const u32 count = frames - done < 512 ? frames - done : 512;
                for (u32 i = 0; i < count * channels; i++)
                {
                    chunk[i] = toSample(*static_cast<const float*>(samples.At((done * channels) + i)));
                }
                const u32 wrote = s.write(chunk, count);
                done += wrote;
                if (wrote < count)
                {
                    break;
                }
            }
            return done;
        }
        u32 streamRoom(const StreamRef* r) { return r->holder->stream.room(); }
        u32 streamQueued(const StreamRef* r) { return r->holder->stream.waiting(); }
        u32 streamRate(const StreamRef* r) { return r->holder->data.rate; }
        u32 streamChannels(const StreamRef* r) { return r->holder->data.channels; }
        void streamClear(StreamRef* r) { r->holder->stream.flush(); }
        PlayingSound streamPlay(float volume, float pan, StreamRef* r)
        {
            Services& s = services();
            if (r->voice.value && s.audio->playing(r->voice.voice()))
            {
                return r->voice;
            }
            PlayOptions o;
            o.volume = volume;
            o.pan = pan;
            r->holder->users++;
            r->voice.value = s.audio->playOwn(r->holder->data, r->holder, StreamHolder::letGo, o).value;
            if (r->voice.value == 0)
            {
                r->holder->users--;
            }
            return r->voice;
        }
        PlayingSound streamVoice(const StreamRef* r) { return r->voice; }

        Playlist* makePlaylist()
        {
            Services& s = services();
            return create<Playlist>(MemTag::Script, *s.assets, *s.audio);
        }
        void playlistAdd(SoundRef* sound, Playlist* p)
        {
            if (sound == nullptr)
            {
                scriptError("null sound");
                return;
            }
            p->add(sound->asset);
        }
        bool playlistShuffle(const Playlist* p) { return p->shuffle; }
        void setPlaylistShuffle(bool v, Playlist* p) { p->shuffle = v; }
        bool playlistLoop(const Playlist* p) { return p->loop; }
        void setPlaylistLoop(bool v, Playlist* p) { p->loop = v; }
        float playlistCrossfade(const Playlist* p) { return p->crossfade; }
        void setPlaylistCrossfade(float v, Playlist* p) { p->crossfade = v > 0 ? v : 0; }
        void setPlaylistIndex(u32 v, Playlist* p) { p->jump(v, -1); }

        PlayingSound soundPlayMusic(float volume, float fadeIn, bool loop, SoundRef* sound)
        {
            PlayOptions o;
            o.volume = volume;
            o.fadeIn = fadeIn;
            o.loop = loop;
            o.bus = Bus::Music;
            o.priority = 255;
            return playSound(*sound, o);
        }

        // From a place in space, or from an entity, until either ends.
        PlayingSound playFrom(SoundRef* sound, u32 entity, const Vec3& place, float volume, float range, float pitch, bool loop)
        {
            Space& space = services().world->space();
            PlayOptions o;
            space.hear(place, volume, range, o.volume, o.pan);
            o.pitch = pitch;
            o.loop = loop;
            o.priority = loop ? 140 : 120;
            const PlayingSound playing = playSound(*sound, o);
            space.follow(Voice{ playing.value }, entity, place, volume, range, pitch);
            return playing;
        }
        PlayingSound soundPlayAt(const Vec3& place, float volume, float range, float pitch, SoundRef* sound)
        {
            return playFrom(sound, 0, place, volume, range, pitch, false);
        }
        PlayingSound entitySound(SoundRef* sound, float volume, float range, bool loop, EntityRef* e)
        {
            if (sound == nullptr)
            {
                scriptError("null sound");
            }
            else if (e->world && e->world->alive(e->id))
            {
                return playFrom(sound, e->id, e->world->space().worldPlace(e->id), volume, range, 1, loop);
            }
            return { 0 };
        }

        float soundSeconds(const SoundRef* sound) { const SoundData* d = sound->asset->sound; return d && d->rate ? static_cast<float>(d->frames) / static_cast<float>(d->rate) : 0; }
        bool soundKnown(Bus bus) { return bus < Bus::Count; }
        void setBus(Bus bus, float volume) { if (soundKnown(bus)) services().audio->setBusVolume(bus, volume); }
        float getBus(Bus bus) { return soundKnown(bus) ? services().audio->busVolume(bus) : 0; }
        // Each changes one part of what a bus goes through, and leaves the rest.
        template <typename Change> void changeEffects(Bus bus, float seconds, Change change)
        {
            if (soundKnown(bus))
            {
                BusEffectSettings s = services().audio->effects(bus);
                change(s);
                services().audio->setEffects(bus, s, seconds);
            }
        }
        void audioLowPass(Bus bus, float hertz, float seconds) { changeEffects(bus, seconds, [&](BusEffectSettings& s) { s.lowPass = hertz; }); }
        void audioHighPass(Bus bus, float hertz, float seconds) { changeEffects(bus, seconds, [&](BusEffectSettings& s) { s.highPass = hertz; }); }
        void audioReverb(Bus bus, float amount, float room, float seconds) { changeEffects(bus, seconds, [&](BusEffectSettings& s) { s.reverb = amount; s.room = room; }); }
        void audioEcho(Bus bus, float amount, float delay, float feedback, float seconds)
        {
            changeEffects(bus, seconds, [&](BusEffectSettings& s) { s.echo = amount; s.echoDelay = delay; s.echoFeedback = feedback; });
        }
        void audioBandPass(Bus bus, float hertz, float octaves, float seconds)
        {
            const float half = octaves > 0.1f ? powf(2, octaves * 0.5f) : powf(2, 0.05f);
            changeEffects(bus, seconds, [&](BusEffectSettings& s) { s.lowPass = hertz * half; s.highPass = hertz / half; });
        }
        void audioDistortion(Bus bus, float amount, float seconds) { changeEffects(bus, seconds, [&](BusEffectSettings& s) { s.distortion = amount; }); }
        void audioChorus(Bus bus, float amount, float rate, float seconds) { changeEffects(bus, seconds, [&](BusEffectSettings& s) { s.chorus = amount; s.chorusRate = rate; }); }
        void audioFlanger(Bus bus, float amount, float rate, float feedback, float seconds)
        {
            changeEffects(bus, seconds, [&](BusEffectSettings& s) { s.flanger = amount; s.flangerRate = rate; s.flangerFeedback = feedback; });
        }
        void audioCompressor(Bus bus, float threshold, float ratio) { changeEffects(bus, 0, [&](BusEffectSettings& s) { s.threshold = threshold; s.ratio = ratio; }); }
        void audioEqualizer(Bus bus, float low, float mid, float high, float seconds)
        {
            changeEffects(bus, seconds, [&](BusEffectSettings& s) { s.low = low; s.mid = mid; s.high = high; });
        }
        void audioClearEffects(float seconds) { services().audio->clearEffects(seconds); }
        void setMaster(float volume) { services().audio->setMasterVolume(volume); }
        float getMaster() { return services().audio->masterVolume(); }
        float audioLevel() { return services().audio->level(); }
        float audioSpectrum(u32 band) { return services().audio->spectrum(band); }
        float audioWave(u32 index) { return services().audio->wave(index); }
        u32 audioVoices() { return services().audio->voicesInUse(); }
        u32 audioVoiceLimit() { return Audio::kVoices; }
        std::string audioOutput() { return services().audio->outputName(); }

        // --- Coroutines ---

        void coStart(asIScriptFunction* function)
        {
            if (!services().coroutines->start(function))
            {
                scriptError("cannot start another coroutine");
            }
        }
        void coWait(float seconds)
        {
            if (!services().coroutines->wait(seconds))
            {
                scriptError("wait() works only inside a coroutine");
            }
        }
        void coNext() { coWait(0); }
        u32 coCount() { return services().coroutines->count(); }

        // --- Saving ---

        void saveSet(const std::string& key, const std::string& value)
        {
            if (!services().save->set(key.c_str(), value.c_str()))
            {
                scriptError("cannot save " + key);
            }
        }
        std::string saveGet(const std::string& key, const std::string& otherwise) { return services().save->get(key.c_str(), otherwise.c_str()); }
        void saveRemove(const std::string& key) { services().save->remove(key.c_str()); }

        // --- Input ---

        bool action(const std::string& name, Action& out)
        {
            if (!Input::parse(name.c_str(), out))
            {
                scriptError("no action called " + name);
                return false;
            }
            return true;
        }

        bool inputHeld(const std::string& name) { Action a; return action(name, a) && services().input->held(a); }
        bool inputPressed(const std::string& name) { Action a; return action(name, a) && services().input->pressed(a); }
        bool inputReleased(const std::string& name) { Action a; return action(name, a) && services().input->released(a); }
        bool inputRepeated(const std::string& name) { Action a; return action(name, a) && services().input->repeated(a); }
        Vec2 inputMove() { return services().input->move(); }
        bool inputUsingPad() { return services().input->usingPad(); }
        int inputTouchPad() { return static_cast<int>(services().input->touchPad().layout()); }
        void inputSetTouchPad(int layout) { services().input->touchPad().setLayout(static_cast<TouchLayout>(layout)); }
        bool inputTouchPadShown() { return services().input->touchPad().shown(); }
        bool inputTouchMenuShown() { return services().input->touchPad().menuShown(); }
        bool inputTouchDevice() { return services().input->touchPad().touchDevice(); }
        void inputSetTouchDevice(bool on) { services().input->touchPad().setTouchDevice(on); }
        bool inputTouchMenu() { return services().input->touchPad().menuButton(); }
        void inputSetTouchMenu(bool on) { services().input->touchPad().setMenuButton(on); }
        int inputTouchPadStart() { return static_cast<int>(services().input->touchPad().startLayout()); }
        void inputSetTouchPadStart(int layout) { services().input->touchPad().setStartLayout(static_cast<TouchLayout>(layout)); }
        float inputTouchPadSize() { return services().input->touchPad().size(); }
        void inputSetTouchPadSize(float size) { services().input->touchPad().setSize(size); }
        float inputTouchPadOpacity() { return services().input->touchPad().opacity(); }
        void inputSetTouchPadOpacity(float opacity) { services().input->touchPad().setOpacity(opacity); }
        bool inputTouchClicks() { return services().input->touchPad().clicks(); }
        void inputSetTouchClicks(bool on) { services().input->touchPad().setClicks(on); }
        bool inputHasMouse() { return services().input->raw().hasMouse; }
        bool inputStickPointer() { return services().input->stickPointer(); }
        void inputRumble(float strength, float seconds, int pad) { services().input->rumble(pad, strength, strength, seconds); }
        void inputRumbleMotors(float heavy, float light, float seconds, int pad) { services().input->rumble(pad, heavy, light, seconds); }
        void inputRumbleTriggers(float left, float right, float seconds, int pad) { services().input->rumbleTriggers(pad, left, right, seconds); }
        void inputStopRumble() { services().input->stopRumble(); }
        bool inputRumbleOn() { return services().input->rumbleOn(); }
        void inputSetRumbleOn(bool on) { services().input->setRumbleOn(on); }
        void inputSetStickPointer(bool on) { services().input->setStickPointer(on); }
        bool inputWantsPointer() { return services().input->wantsPointer(); }
        void inputSetWantsPointer(bool on) { services().input->setWantsPointer(on); }
        Vec2 inputMouse() { const InputState& i = services().input->raw(); return services().canvas->toDesign(i.mouseX, i.mouseY); }
        bool inputMouseDown(u32 button) { return button < InputState::kMouseButtons && services().input->raw().mouseButtons[button]; }
        bool inputMousePressed(u32 button) { return services().input->mousePressed(button); }
        bool inputMouseReleased(u32 button) { return services().input->mouseReleased(button); }
        // The pointer put somewhere, in design units, as it is read.
        void inputSetMouse(const Vec2& at)
        {
            const Vec2 pixel = services().canvas->fromDesign(at.x, at.y);
            services().platform->movePointer(pixel.x, pixel.y);
        }
        float inputWheelAcross() { return services().input->wheelAcross(); }
        bool keyOf(const std::string& name, Key& out)
        {
            for (size_t k = 1; k < static_cast<size_t>(Key::Count); k++)
            {
                if (name == Input::keyName(static_cast<Key>(k)))
                {
                    out = static_cast<Key>(k);
                    return true;
                }
            }
            scriptError("no key called " + name);
            return false;
        }
        bool inputKeyPressed(const std::string& name) { Key k; return keyOf(name, k) && services().input->keyPressed(k); }
        bool inputKeyReleased(const std::string& name) { Key k; return keyOf(name, k) && services().input->keyReleased(k); }
        // Gestures, in design units.
        Vec2 designOf(const Vec2& pixel) { return services().canvas->toDesign(pixel.x, pixel.y); }
        Vec2 designMove(const Vec2& by)
        {
            const Vec2 a = services().canvas->toDesign(0, 0), b = services().canvas->toDesign(by.x, by.y);
            return { b.x - a.x, b.y - a.y };
        }
        bool inputTapped() { return services().input->tapped(); }
        bool inputDoubleTapped() { return services().input->doubleTapped(); }
        bool inputLongPressed() { return services().input->longPressed(); }
        Vec2 inputTapPlace() { return designOf(services().input->tapPlace()); }
        Vec2 inputSwiped() { return designMove(services().input->swiped()); }
        float inputPinch() { return services().input->pinch(); }
        float inputTwist() { return services().input->twist(); }
        Vec2 inputTwoFingerMove() { return designMove(services().input->twoFingerMove()); }
        // The original Xbox's DVD remote.
        bool inputRemote(const std::string& name)
        {
            for (const RemoteButton& b : kRemoteButtons)
            {
                if (name == b.name)
                {
                    return services().input->raw().remote == b.code;
                }
            }
            scriptError("no button called " + name + " on the remote");
            return false;
        }
        // Recording, and replaying: kept as bytes, made smaller.
        void inputRecord() { services().input->record(); }
        bool inputRecording() { return services().input->recording(); }
        std::string inputStopRecording()
        {
            const std::string raw = services().input->stopRecording();
            size_t size = 0;
            u8* packed = compressBytes(reinterpret_cast<const u8*>(raw.data()), raw.size(), size, 6);
            std::string out = packed ? std::string(reinterpret_cast<const char*>(packed), size) : std::string();
            freeImage(packed);
            return out;
        }
        bool inputReplay(const std::string& recording)
        {
            size_t size = 0;
            u8* raw = uncompressBytes(reinterpret_cast<const u8*>(recording.data()), recording.size(), size);
            const bool fine = raw && services().input->replay(std::string(reinterpret_cast<const char*>(raw), size));
            freeImage(raw);
            return fine;
        }
        bool inputReplaying() { return services().input->replaying(); }
        void inputStopReplaying() { services().input->stopReplaying(); }
        u32 inputTouches() { return services().input->raw().touchCount; }
        bool inputAddPadMapping(const std::string& line) { return addPadMappings(line.c_str()) > 0; }
        Vec2 inputTouch(u32 i)
        {
            const InputState& s = services().input->raw();
            return i < s.touchCount ? services().canvas->toDesign(s.touches[i].x, s.touches[i].y) : Vec2{ -1, -1 };
        }
        u32 inputTouchId(u32 i) { const InputState& s = services().input->raw(); return i < s.touchCount ? s.touches[i].id : 0; }
        bool inputTouchStarted(u32 i) { return services().input->touchStarted(i); }
        float inputWheel() { return services().input->wheel(); }
        // In design units, as the pointer is.
        Vec2 inputTurn()
        {
            const Vec2 a = services().canvas->toDesign(0, 0), b = services().canvas->toDesign(services().input->turnX(), services().input->turnY());
            return { b.x - a.x, b.y - a.y };
        }
        void inputLock(bool on) { services().platform->lockMouse(on); }
        bool inputKey(const std::string& name)
        {
            const Input& input = *services().input;
            for (size_t k = 1; k < static_cast<size_t>(Key::Count); k++)
            {
                if (name == Input::keyName(static_cast<Key>(k)))
                {
                    return !input.typing() && input.raw().keys[k];
                }
            }
            scriptError("no key called " + name);
            return false;
        }
        const Gamepad* pad(u32 index) { return index < kMaxPads ? &services().input->raw().pads[index] : nullptr; }
        bool padConnected(u32 index) { const Gamepad* p = pad(index); return p && p->connected; }
        int padBattery(u32 index) { return services().platform->padBattery(index); }
        std::string padName(u32 index)
        {
            const Gamepad* p = pad(index);
            if (p == nullptr || !p->connected)
            {
                return "";
            }
            const char* name = services().input->raw().padNames[index];
            return name[0] ? name : "Gamepad";
        }
        Vec2 padLeft(u32 index) { const Gamepad* p = pad(index); return p ? Vec2(p->leftX, p->leftY) : Vec2(); }
        Vec2 padRight(u32 index) { const Gamepad* p = pad(index); return p ? Vec2(p->rightX, p->rightY) : Vec2(); }
        Vec2 padTriggers(u32 index) { const Gamepad* p = pad(index); return p ? Vec2(p->leftTrigger, p->rightTrigger) : Vec2(); }
        bool padButton(u32 index, u32 button) { const Gamepad* p = pad(index); return p && button < static_cast<u32>(Button::Count) && p->down(static_cast<Button>(button)); }

        void inputListen(const std::string& name) { Action a; if (action(name, a)) services().input->listen(a); }
        bool inputListening() { return services().input->listening(); }
        std::string inputKeys(const std::string& name) { Action a; return action(name, a) ? services().input->describeKeys(a) : ""; }
        std::string inputButtons(const std::string& name) { Action a; return action(name, a) ? services().input->describeButtons(a) : ""; }
        void inputReset() { services().input->resetBindings(); }

        // --- Screens ---

        void screensPush(const std::string& id) { services().screens->push(id.c_str()); }
        void screensPop() { services().screens->pop(); }
        void screensReplace(const std::string& id) { services().screens->replace(id.c_str()); }
        void screensHome() { services().screens->home(); }
        void screensPost(const std::string& name, const std::string& value) { services().screens->post(name.c_str(), value.c_str()); }
        bool appQuit() { return services().screens->quit(); }
        u32 screensCount() { return services().screens->count(); }
        const ScreenInfo* screen(u32 index)
        {
            const ScreenInfo* info = services().screens->info(index);
            if (info == nullptr)
            {
                scriptError("no such screen");
            }
            return info;
        }
        std::string screensId(u32 i) { const ScreenInfo* s = screen(i); return s ? s->id : ""; }
        std::string screensTitle(u32 i) { const ScreenInfo* s = screen(i); return s ? s->title : ""; }
        std::string screensDescription(u32 i) { const ScreenInfo* s = screen(i); return s ? s->description : ""; }
        std::string screensCategory(u32 i) { const ScreenInfo* s = screen(i); return s ? s->category : ""; }
        std::string screensNeeds(u32 i) { const ScreenInfo* s = screen(i); return s ? s->needs : ""; }

        // --- App and maths ---

        float appTime() { return static_cast<float>(services().time); }
        double appNow() { return services().platform->seconds(); }
        float appFps() { return services().fps; }
        bool appDevelopment() { return services().development; }
        void appSetDevelopment(bool on) { services().development = on; }
        bool appDebugger(u32 port, bool otherMachines)
        {
            ScriptDebugger* d = services().debugger;
            return d && (d->listening() || (port > 0 && port < 65536 && d->start(*services().host, static_cast<u16>(port), !otherMachines)));
        }
        bool appDebugging() { return services().debugger && services().debugger->connected(); }
        u32 appReloads() { return services().reloads; }
        u32 appDraws() { return services().draws; }
        std::string appVersion() { return NX_VERSION; }
        std::string appCommit() { return NX_COMMIT; }
        std::string appPlatform() { return services().platform->name(); }
        std::string appGpu() { return services().device->name(); }
        // The one to draw with from the next start, kept with the engine's settings: the player's choice.
        void appSetGpu(const std::string& name)
        {
            if (gpu::isBackend(name.c_str()) || name.empty())
            {
                services().save->set("gpu", name.c_str());
                services().save->flush();
            }
        }
        CScriptArray* appGpus()
        {
            CScriptArray* out = CScriptArray::Create(asGetActiveContext()->GetEngine()->GetTypeInfoByDecl("array<string>"), gpu::backendCount());
            for (u32 i = 0; i < gpu::backendCount(); i++)
            {
                *static_cast<std::string*>(out->At(i)) = gpu::backendName(i);
            }
            return out;
        }
        std::string appGpuChosen() { return services().save->get("gpu", ""); }
        u32 appMemoryKilobytes() { return static_cast<u32>(memStatsTotal().bytes / 1024); }
        u32 appScriptKilobytes() { return static_cast<u32>(memStats(MemTag::Script).bytes / 1024); }
        u32 appFreeKilobytes() { return static_cast<u32>(services().platform->freeMemory() / 1024); }

        float randomUnit()
        {
            u32& r = services().random;  // xorshift
            r ^= r << 13;
            r ^= r >> 17;
            r ^= r << 5;
            return static_cast<float>(r >> 8) / 16777216.0f;
        }
        float randomRange(float low, float high) { return low + (high - low) * randomUnit(); }
        int randomInt(int low, int high)
        {
            return high <= low ? low : low + static_cast<int>(randomUnit() * static_cast<float>(high - low + 1));
        }
        // --- Maths written in AngelScript (review S13b) ---
        // lerp, inverseLerp, remap and moveTowards are written in the prelude every module is given (kScriptMaths),
        // and bindApp only describes them, so the reference is as it was. They are a line of plain arithmetic each,
        // and shared, so that shared code may call them as it could the native ones. To have them native again, as
        // they were, set NX_SCRIPT_MATHS to 0: that brings back these four functions and their registrations, and
        // leaves the prelude as bind_scene's alone. tests/test_script.cpp's preludeMathsIsRightAndTimed times them.
        // Left native: clamp, min and max (in hundreds of places, many every frame), wrap and deltaAngle (floor is a
        // native call either way), smooth, bounce and ease (Tween uses them from C++), and hsv, fade, lerp of colours,
        // toLinear and toGamma (a Color made in script is a native call, and pow is native).
#ifndef NX_SCRIPT_MATHS
#define NX_SCRIPT_MATHS 1
#endif
#if NX_SCRIPT_MATHS
        const char kScriptMaths[] =
            "shared float lerp(float a, float b, float t) { return a + (b - a) * t; }\n"
            "shared float inverseLerp(float a, float b, float value) { return b == a ? 0.0f : (value - a) / (b - a); }\n"
            "shared float remap(float value, float fromLow, float fromHigh, float toLow, float toHigh)\n"
            "{ return toLow + (toHigh - toLow) * (fromHigh == fromLow ? 0.0f : (value - fromLow) / (fromHigh - fromLow)); }\n"
            "shared float moveTowards(float from, float to, float most) { return to - from <= most && from - to <= most ? to : from + (to > from ? most : -most); }\n";
#else
        float lerp(float a, float b, float t) { return a + (b - a) * t; }
        float inverseLerp(float a, float b, float v) { return b == a ? 0 : (v - a) / (b - a); }
        float remap(float v, float a1, float b1, float a2, float b2) { return a2 + (b2 - a2) * inverseLerp(a1, b1, v); }
        float towards(float from, float to, float most) { return fabsf(to - from) <= most ? to : from + (to > from ? most : -most); }
#endif
        // --- End of the maths written in AngelScript ---
        float wrapValue(float v, float low, float high)
        {
            const float span = high - low;
            return span <= 0 ? low : v - span * floorf((v - low) / span);
        }
        float deltaAngle(float from, float to) { return wrapValue(to - from, -180, 180); }
        Quat scriptLookRotation(const Vec3& forward, const Vec3& up) { return lookRotation(forward, up); }
        float leastOf(float a, float b) { return a < b ? a : b; }
        float mostOf(float a, float b) { return a > b ? a : b; }
        float smooth(float t) { t = clampFloat(t, 0, 1); return t * t * (3 - 2 * t); }
        float bounce(float t)
        {
            t = clampFloat(t, 0, 1);
            if (t < 1 / 2.75f)
            {
                return 7.5625f * t * t;
            }
            if (t < 2 / 2.75f)
            {
                t -= 1.5f / 2.75f;
                return 7.5625f * t * t + 0.75f;
            }
            if (t < 2.5f / 2.75f)
            {
                t -= 2.25f / 2.75f;
                return 7.5625f * t * t + 0.9375f;
            }
            t -= 2.625f / 2.75f;
            return 7.5625f * t * t + 0.984375f;
        }
        enum class Ease : int { Linear, Smooth, In, Out, Bounce, Overshoot, Elastic };

        float ease(Ease kind, float t)
        {
            t = clampFloat(t, 0, 1);
            switch (kind)
            {
            case Ease::Smooth: return smooth(t);
            case Ease::In: return t * t * t;
            case Ease::Out: return 1 - (1 - t) * (1 - t) * (1 - t);
            case Ease::Bounce: return bounce(t);
            case Ease::Overshoot:
            {
                const float s = t - 1;
                return s * s * (2.70158f * s + 1.70158f) + 1;
            }
            case Ease::Elastic:
                return t <= 0 || t >= 1 ? t : 1 + powf(2, -10 * t) * sinf((t * 10 - 0.75f) * 2.0943951f);
            default: return t;
            }
        }

        // A 2D transform kept as a value, as LÖVE's: x' = m0 x + m2 y + m4, y' = m1 x + m3 y + m5, as Canvas keeps it.
        struct Transform
        {
            float m[6] = { 1, 0, 0, 1, 0, 0 };

            // This, then t within it.
            Transform& apply(const Transform& t)
            {
                const float a = m[0] * t.m[0] + m[2] * t.m[1];
                const float b = m[1] * t.m[0] + m[3] * t.m[1];
                const float c = m[0] * t.m[2] + m[2] * t.m[3];
                const float d = m[1] * t.m[2] + m[3] * t.m[3];
                m[4] += m[0] * t.m[4] + m[2] * t.m[5];
                m[5] += m[1] * t.m[4] + m[3] * t.m[5];
                m[0] = a;
                m[1] = b;
                m[2] = c;
                m[3] = d;
                return *this;
            }
            Transform& with(float a, float b, float c, float d, float e, float f)
            {
                Transform t;
                t.m[0] = a;
                t.m[1] = b;
                t.m[2] = c;
                t.m[3] = d;
                t.m[4] = e;
                t.m[5] = f;
                return apply(t);
            }
            Transform& translate(float x, float y) { return with(1, 0, 0, 1, x, y); }
            Transform& rotate(float degrees)
            {
                const float r = degrees * 3.14159265358979f / 180.0f, c = cosf(r), s = sinf(r);
                return with(c, s, -s, c, 0, 0);
            }
            Transform& scale(float x, float y) { return with(x, 0, 0, y, 0, 0); }
            Transform& shear(float x, float y) { return with(1, y, x, 1, 0, 0); }
            Transform& reset()
            {
                *this = Transform();
                return *this;
            }
            Transform times(const Transform& t) const
            {
                Transform r = *this;
                r.apply(t);
                return r;
            }
            // Undoes it; one that squashes everything flat has none, and gives back itself unchanged.
            Transform inverse() const
            {
                const float det = m[0] * m[3] - m[1] * m[2];
                if (det == 0)
                {
                    return *this;
                }
                Transform r;
                r.m[0] = m[3] / det;
                r.m[1] = -m[1] / det;
                r.m[2] = -m[2] / det;
                r.m[3] = m[0] / det;
                r.m[4] = -(r.m[0] * m[4] + r.m[2] * m[5]);
                r.m[5] = -(r.m[1] * m[4] + r.m[3] * m[5]);
                return r;
            }
            Vec2 point(Vec2 p) const { return Vec2(m[0] * p.x + m[2] * p.y + m[4], m[1] * p.x + m[3] * p.y + m[5]); }
            Vec2 back(Vec2 p) const { return inverse().point(p); }
            float get(u32 i) const
            {
                if (i >= 6)
                {
                    scriptError("a transform has 6 numbers");
                    return 0;
                }
                return m[i];
            }
        };

        void makeTransform(void* memory) { new (memory) Transform(); }
        // Where something is drawn, as LÖVE's newTransform: from its origin, scaled, turned, then moved.
        void makeTransformPlaced(float x, float y, float degrees, float sx, float sy, float ox, float oy, void* memory)
        {
            Transform* t = new (memory) Transform();
            t->translate(x, y).rotate(degrees).scale(sx, sy).translate(-ox, -oy);
        }
        Transform canvasGetTransform(const Canvas& canvas)
        {
            Transform t;
            canvas.getTransform(t.m);
            return t;
        }
        void canvasSetTransform(const Transform& t, Canvas& canvas) { canvas.setTransform(t.m); }
        void canvasApply(const Transform& t, Canvas& canvas) { canvas.transform(t.m); }
        void canvasShear(float x, float y, Canvas& canvas)
        {
            const float t[6] = { 1, y, x, 1, 0, 0 };
            canvas.transform(t);
        }
        void canvasOrigin(Canvas& canvas)
        {
            const float t[6] = { 1, 0, 0, 1, 0, 0 };
            canvas.setTransform(t);
        }
        Vec2 canvasToScreen(Vec2 p, const Canvas& canvas) { return canvasGetTransform(canvas).point(p); }
        Vec2 canvasFromScreen(Vec2 p, const Canvas& canvas) { return canvasGetTransform(canvas).back(p); }

        // Keeps its own time, so there is nothing to update and nothing to clean up.
        struct Tween
        {
            float from = 0, to = 0, start = 0, length = 0;
            Ease kind = Ease::Smooth;

            float part() const
            {
                const float gone = static_cast<float>(services().time) - start;
                return length <= 0 ? 1 : clampFloat(gone / length, 0, 1);
            }
            float value() const { return from + (to - from) * ease(kind, part()); }
            bool done() const { return part() >= 1; }
            // From wherever it is now, so changing course never jumps.
            void go(float target, float seconds, Ease k)
            {
                from = value();
                to = target;
                length = seconds;
                kind = k;
                start = static_cast<float>(services().time);
            }
        };

        void makeTween(void* memory) { new (memory) Tween(); }
        void makeTweenAt(float value, void* memory)
        {
            Tween* t = new (memory) Tween();
            t->from = t->to = value;
        }
        void makeTweenFull(float from, float to, float seconds, Ease kind, void* memory)
        {
            Tween* t = new (memory) Tween();
            t->from = from;
            t->to = to;
            t->length = seconds;
            t->kind = kind;
            t->start = static_cast<float>(services().time);
        }

        float toLinearPart(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
        float toGammaPart(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1 / 2.4f) - 0.055f; }
        Color toLinear(const Color& c) { return { toLinearPart(c.r), toLinearPart(c.g), toLinearPart(c.b), c.a }; }
        Color toGamma(const Color& c) { return { toGammaPart(c.r < 0 ? 0 : c.r), toGammaPart(c.g < 0 ? 0 : c.g), toGammaPart(c.b < 0 ? 0 : c.b), c.a }; }

        Color hsv(float hue, float saturation, float value)
        {
            hue -= static_cast<float>(static_cast<int>(hue));
            hue = (hue < 0 ? hue + 1 : hue) * 6;
            const int sector = static_cast<int>(hue) % 6;
            const float f = hue - static_cast<float>(static_cast<int>(hue));
            const float p = value * (1 - saturation);
            const float q = value * (1 - saturation * f);
            const float t = value * (1 - saturation * (1 - f));
            switch (sector)
            {
            case 0: return { value, t, p, 1 };
            case 1: return { q, value, p, 1 };
            case 2: return { p, value, t, 1 };
            case 3: return { p, q, value, 1 };
            case 4: return { t, p, value, 1 };
            default: return { value, p, q, 1 };
            }
        }
        Color lerpColor(const Color& a, const Color& b, float t) { return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t }; }
        Color fade(const Color& c, float alpha) { return { c.r, c.g, c.b, c.a * alpha }; }

        void makeColor(void* memory) { new (memory) Color(); }
        void makeColorRgba(float r, float g, float b, float a, void* memory) { new (memory) Color{ r, g, b, a }; }

        const Color kWhite = { 1, 1, 1, 1 };
        const Color kBlack = { 0, 0, 0, 1 };
        const Color kRed = { 0.93f, 0.26f, 0.26f, 1 };
        const Color kOrange = { 0.98f, 0.58f, 0.18f, 1 };
        const Color kYellow = { 0.98f, 0.85f, 0.25f, 1 };
        const Color kGreen = { 0.3f, 0.82f, 0.42f, 1 };
        const Color kBlue = { 0.27f, 0.55f, 0.96f, 1 };
        const Color kPurple = { 0.66f, 0.4f, 0.93f, 1 };
        const Color kGray = { 0.55f, 0.58f, 0.63f, 1 };

        void bindColor(Binder& b)
        {
            b.valueType("Color", sizeof(Color), asOBJ_POD | asOBJ_APP_CLASS_ALLFLOATS | asGetTypeTraits<Color>(), "Red, green, blue and alpha, each 0 to 1.");
            b.constructor("void f()", NX_OBJ_LAST(makeColor), "Opaque black.");
            b.constructor("void f(float r, float g, float b, float a = 1)", NX_OBJ_LAST(makeColorRgba), "From its parts.");
            b.property("float r", offsetof(Color, r), "Red.");
            b.property("float g", offsetof(Color, g), "Green.");
            b.property("float b", offsetof(Color, b), "Blue.");
            b.property("float a", offsetof(Color, a), "Alpha: 0 is invisible.");
            const struct { const char* name; const Color* value; } all[] = {
                { "const Color White", &kWhite }, { "const Color Black", &kBlack }, { "const Color Red", &kRed }, { "const Color Orange", &kOrange }, { "const Color Yellow", &kYellow },
                { "const Color Green", &kGreen }, { "const Color Blue", &kBlue }, { "const Color Purple", &kPurple }, { "const Color Gray", &kGray },
            };
            for (const auto& c : all)
            {
                b.constant(c.name, const_cast<Color*>(c.value), "A ready-made colour.");
            }
            b.function("Color hsv(float hue, float saturation, float value)", NX_FN(hsv), "A colour from its hue (0 to 1 around the wheel), saturation and brightness.");
            b.function("Color lerp(const Color &in a, const Color &in b, float t)", NX_FN(lerpColor), "From a to b as t goes from 0 to 1.");
            b.function("Color fade(const Color &in color, float alpha)", NX_FN(fade), "The same colour, more transparent.");
            b.function("Color toLinear(const Color &in color)", NX_FN(toLinear), "A colour as screens show it (sRGB) as the light it stands for: for mixing, adding and fading lights as they really would. Alpha is kept.");
            b.function("Color toGamma(const Color &in color)", NX_FN(toGamma), "Back again, to draw.");
        }

        void bindAssets(Binder& b)
        {
            b.refType("Texture", 0, "An image. Loaded once and shared by everyone who asks for it.");
            b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(TextureRef, addRef));
            b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(TextureRef, release));
            b.method("float get_width() const property", NX_METHOD(TextureRef, width), "Width in its own pixels.");
            b.method("float get_height() const property", NX_METHOD(TextureRef, height), "Height in its own pixels.");
            b.method("bool get_failed() const property", NX_METHOD(TextureRef, failed), "Whether the file could not be loaded. It then draws as a checkerboard.");
            b.method("bool get_ready() const property", NX_METHOD(TextureRef, ready), "Whether it has arrived. Until then it draws as nothing.");

            bindSpaceTypes(b);

            b.refType("Font", 0, "A font at one size: a scalable SSFN one, or one drawn beforehand in a picture.");
            b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(FontRef, addRef));
            b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(FontRef, release));
            b.method("Vec2 measure(const string &in text) const", NX_OBJ_LAST(fontMeasure), "How much room some text takes.");
            b.method("bool get_failed() const property", NX_METHOD(FontRef, failed), "Whether the file could not be loaded.");

            b.refType("Sound", 0, "Something to play: WAV, Ogg Vorbis or cooked; the cook tool makes MP3 and FLAC into these. Short effects are kept ready; long music is decoded while it plays.");
            b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(SoundRef, addRef));
            b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(SoundRef, release));

            b.refType("Video", 0, "A film: MPEG-1 with MP2 sound, in a .mpg. Its picture is drawn like any other image, its sound comes with it, and it plays by itself while its screen is on top.");
            b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(Video, addRef));
            b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(Video, release));
            b.method("void play()", NX_METHOD(Video, play), "Plays it, from where it was, or from the start once it is done.");
            b.method("void pause()", NX_METHOD(Video, pause), "Stops it where it is.");
            b.method("void stop()", NX_METHOD(Video, stop), "Back to the start, and paused.");
            b.method("bool get_playing() const property", NX_METHOD(Video, playing), "Whether it is playing.");
            b.method("bool get_done() const property", NX_METHOD(Video, done), "Whether it has come to the end.");
            b.method("bool get_loop() const property", NX_METHOD(Video, loop), "Whether it starts again at the end.");
            b.method("void set_loop(bool) property", NX_METHOD(Video, setLoop), "Starts it again at the end, or not.");
            b.method("float get_volume() const property", NX_METHOD(Video, volume), "How loud its sound is: 1 as it is.");
            b.method("void set_volume(float) property", NX_METHOD(Video, setVolume), "Makes its sound louder or softer.");
            b.method("float get_time() const property", NX_METHOD(Video, time), "Seconds into it.");
            b.method("float get_duration() const property", NX_METHOD(Video, duration), "Seconds long.");
            b.method("float get_framerate() const property", NX_METHOD(Video, framerate), "Pictures a second.");
            b.method("uint get_width() const property", NX_METHOD(Video, width), "Its width in pixels.");
            b.method("uint get_height() const property", NX_METHOD(Video, height), "Its height in pixels.");
            b.method("uint get_frames() const property", NX_METHOD(Video, frames), "Pictures shown so far.");
            b.method("Texture@ get_picture() const property", NX_OBJ_LAST(videoPicture), "What it shows now: draw it with Canvas.image, or put it on an entity or a model like any other image.");

            b.section("Assets", "Loading. Names start with `asset:` for the screen's own files, `shared:` for those its game's screens share (in the game's `shared` folder), `engine:` for the engine's own, or `own:` for those that the player brought.");
            b.names("Assets");
            b.function("Texture@ picture(uint width, uint height)", NX_FN(makePicture), "A blank picture of its own to draw into, with Canvas.beginPicture, and then to draw like any other: a minimap, a screen in a room, a mirror, something drawn once and shown many times. Up to 2048 pixels a side; null where the machine can't.");
            b.function("Texture@ texture(const string &in name)", NX_FN(loadTexture), "An image: PNG, JPEG, TGA, BMP or GIF, or a DDS compressed as DXT1 or DXT5, up to 2048 pixels a side; from the web too, by its https:// address. What a screen asks for as it is made is ready by onEnter(); later ones arrive in the background.");
            b.function("Sound@ sound(const string &in name)", NX_FN(loadSoundAsset), "A sound. Arrives like an image.");
            b.function("Video@ video(const string &in name)", NX_FN(loadVideo), "A film, read at once: MPEG-1 with MP2 sound in a .mpg, up to 1024 pixels a side; `ffmpeg -i in.mp4 -c:v mpeg1video -q:v 4 -c:a mp2 -format mpeg out.mpg` makes one. Paused at its first picture until it is played.");
            b.function("Effect@ effect(const string &in name)", NX_FN(loadEffectAsset), "A shader of your own: a .fx file. Each time gives one whose values are its own.");
            b.function("Model@ model(const string &in name)", NX_FN(loadModelAsset), "A 3D model: glTF (.glb or .gltf), FBX, OBJ, STL or PLY. Arrives like an image. On the original Xbox an FBX has to be cooked.");
            b.function("uint get_pending() property", NX_FN(cachePending), "Files still on their way.");
            b.function("uint get_textureKilobytes() property", NX_FN(cacheTextureKilobytes), "Memory that images and fonts take.");
            b.function("uint get_soundKilobytes() property", NX_FN(cacheSoundKilobytes), "Memory that sounds take.");
            b.function("uint get_soundBudgetKilobytes() property", NX_FN(cacheSoundBudgetKilobytes), "Memory that sounds may take.");
            b.function("Font@ font(const string &in name, uint size)", NX_FN(loadFont), "A font at a size in design units: an SSFN font, drawn sharp at any size; or a BMFont .fnt, with its one picture beside it, as BMFont, Hiero and Littera make them, its line that many units high (0 as it was drawn).");
            b.function("Font@ imageFont(const string &in name, const string &in glyphs, uint size = 0, uint spacing = 1)", NX_FN(loadImageFont), "A font drawn in a picture, as pixel art often is: its glyphs side by side in the order given, with a column of the top left pixel's colour between each. Its letters as tall as the picture, or size units, with a quarter of that between lines; spacing is the pixels between letters. Draw it with FilterNearest to keep it sharp. Its own colours are kept, tinted by the text's colour, so white shows them as they are.");
            b.function("uint get_inUse() property", NX_FN(cacheInUse), "Assets that something is holding.");
            b.function("uint get_warm() property", NX_FN(cacheWarm), "Assets kept ready though nothing holds them.");
            b.function("uint get_hits() property", NX_FN(cacheHits), "Requests served without reading a file.");
            b.function("uint get_loads() property", NX_FN(cacheLoads), "Files read.");
            b.function("uint get_evictions() property", NX_FN(cacheEvictions), "Assets unloaded to make room.");
            b.function("uint get_kilobytes() property", NX_FN(cacheKilobytes), "Memory the loaded assets take.");
            b.function("uint get_budgetKilobytes() property", NX_FN(cacheBudgetKilobytes), "Memory that images and fonts may take.");
            b.function("void trim()", NX_FN(cacheTrim), "Unloads everything that isn't held. Rarely needed.");
            b.names("");
        }

        void bindCanvas(Binder& b)
        {
            b.enumType("Blend", "How drawing combines with what is there.");
            b.enumValue("BlendNone", static_cast<int>(gpu::Blend::None), "Replaces it.");
            b.enumValue("BlendAlpha", static_cast<int>(gpu::Blend::Alpha), "Covers it, by alpha.");
            b.enumValue("BlendAdd", static_cast<int>(gpu::Blend::Additive), "Adds light to it.");
            b.enumValue("BlendMultiply", static_cast<int>(gpu::Blend::Multiply), "Darkens it by the colour: white leaves it as it was. For shading, and maps of light.");
            b.enumValue("BlendScreen", static_cast<int>(gpu::Blend::Screen), "Lightens it, as two pictures shone on a wall together: black leaves it as it was, and nothing goes past white. A picture's clear parts are to be black.");
            b.enumValue("BlendSubtract", static_cast<int>(gpu::Blend::Subtract), "Takes the colour away from it, by alpha: for shadows that tint, and darkness.");
            b.enumValue("BlendLighten", static_cast<int>(gpu::Blend::Lighten), "Keeps the lighter of the two, each of red, green and blue. A picture's clear parts are to be black.");
            b.enumValue("BlendDarken", static_cast<int>(gpu::Blend::Darken), "Keeps the darker of the two, each of red, green and blue. Alpha isn't used: clear parts darken too.");
            b.enumValue("BlendPremultiplied", static_cast<int>(gpu::Blend::Premultiplied), "Covers it, by alpha, for pictures whose colours were already multiplied by their alpha, as some tools save them: their edges stay clean. Colours and fading are as usual.");
            b.enumType("Filter", "How images are scaled.");
            b.enumValue("FilterLinear", static_cast<int>(gpu::Filter::Linear), "Smoothly.");
            b.enumValue("FilterNearest", static_cast<int>(gpu::Filter::Nearest), "As sharp pixels.");
            b.enumType("Wrap", "How a texture is read past its edges, where what is drawn asks for more than it has: Canvas.mesh with uvs past 0 to 1, a model, an effect.");
            b.enumValue("WrapUsual", static_cast<int>(gpu::Wrap::Usual), "As each way of drawing has it: images stop at their edges, meshes asked to repeat repeat.");
            b.enumValue("WrapClamp", static_cast<int>(gpu::Wrap::Clamp), "Its edge pixels, on and on.");
            b.enumValue("WrapRepeat", static_cast<int>(gpu::Wrap::Repeat), "Again and again: for floors, walls, scrolling backgrounds.");
            b.enumValue("WrapMirror", static_cast<int>(gpu::Wrap::Mirror), "Again, turned over each time, so its edges always meet: for pictures that don't tile.");
            b.reopen("Texture");
            b.method("Wrap get_wrap() const property", NX_OBJ_LAST(textureWrap), "How it is read past its edges. For everyone who draws it, as it is shared. On the original Xbox, pictures drawn into and ones changed often always stop at their edges.");
            b.method("void set_wrap(Wrap) property", NX_OBJ_LAST(textureSetWrap), "Chooses how it is read past its edges.");
            b.method("uint get_anisotropy() const property", NX_OBJ_LAST(textureAnisotropy), "How sharp it stays seen far off at a slant, a floor or a road: 1 to 16, more costing more. 0 is as usual.");
            b.method("void set_anisotropy(uint) property", NX_OBJ_LAST(textureSetAnisotropy), "Chooses how sharp it stays at a slant: 1 (not), 2, 4, 8 or 16; 0 as usual.");
            b.enumType("Align", "Which part of some text sits at its position.");
            b.enumValue("AlignLeft", static_cast<int>(Align::Left), "Its left edge.");
            b.enumValue("AlignCenter", static_cast<int>(Align::Center), "Its middle.");
            b.enumValue("AlignRight", static_cast<int>(Align::Right), "Its right edge.");
            b.enumValue("AlignJustify", static_cast<int>(Align::Justify), "In a paragraph, each line but the last of it spread to fill the width, as a book's are. Elsewhere, its left edge.");

            b.refType("Look", 0, "What each colour of a picture becomes: warmer, colder, faded, harder. Settings, a preset by name, or a .cube table from a grading program, or all of them: the table first, then the settings. Given to `Canvas.grade`.");
            b.behaviour(asBEHAVE_FACTORY, "Look@ f()", NX_FN(makeLook));
            b.behaviour(asBEHAVE_FACTORY, "Look@ f(const string &in preset)", NX_FN(makeLookNamed));
            b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(LookRef, addRef));
            b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(LookRef, release));
            const size_t settings = offsetof(LookRef, settings);
            b.property("float exposure", settings + offsetof(ColorLook::Settings, exposure), "Stops brighter: 1 is twice as bright, -1 half. 0 to begin with.");
            b.property("float warmth", settings + offsetof(ColorLook::Settings, warmth), "-1 bluer to 1 more orange.");
            b.property("float tint", settings + offsetof(ColorLook::Settings, tint), "-1 greener to 1 more magenta.");
            b.property("float contrast", settings + offsetof(ColorLook::Settings, contrast), "How far colours are from the middle: 1 as they are, more is harder, less is flatter.");
            b.property("float saturation", settings + offsetof(ColorLook::Settings, saturation), "How colourful: 0 is grey, 1 as it is, more is stronger.");
            b.property("float fade", settings + offsetof(ColorLook::Settings, fade), "0 to 1: blacks lifted and whites dimmed, as old film.");
            b.property("float gamma", settings + offsetof(ColorLook::Settings, gamma), "More than 1 lifts the middle, less sinks it.");
            b.property("Color shadows", settings + offsetof(ColorLook::Settings, shadows), "A colour for what is dark, keeping how bright it is; its alpha is how much. None to begin with.");
            b.property("Color highlights", settings + offsetof(ColorLook::Settings, highlights), "A colour for what is bright, the same way.");
            b.method("bool preset(const string &in name)", NX_OBJ_LAST(lookPreset), "Sets everything to one ready-made: `none`, `warm`, `cold`, `faded`, `noir`, `sepia`, `dusk`, `vivid`, `bleach` or `night`. False if there is none of that name. A table that was loaded stays.");
            b.method("bool load(const string &in name)", NX_OBJ_LAST(lookLoad), "A .cube 3D table from a grading program (Resolve, Photoshop and others write them), up to 64 a side, read now. Colours go through it before the settings. False if it can't be read.");
            b.method("void unload()", NX_OBJ_LAST(lookForget), "Forgets the table.");
            b.method("bool get_loaded() const property", NX_OBJ_LAST(lookLoaded), "Whether it has a table.");
            b.method("Color apply(const Color &in color)", NX_OBJ_LAST(lookApply), "What it makes of one colour, worked out here rather than on the GPU.");

            b.refType("Batch", 0, "Many sprites of one picture, kept from frame to frame and drawn at once with Canvas.batch: a crowd, a starfield, a map of tiles, bullets. Each has a place, a size, a turn about its middle, a part of the picture and a colour, and is changed by its number, from 0 in the order they were added. Up to 65536.");
            b.behaviour(asBEHAVE_FACTORY, "Batch@ f(Texture@+ texture = null)", NX_FN(makeBatch));
            b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(BatchRef, addRef));
            b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(BatchRef, release));
            b.method("uint add(float x, float y, float w, float h, const Color &in color = White, float rotation = 0)", NX_OBJ_LAST(batchAdd), "The whole picture, or a plain rectangle if there is none, turned by degrees about its middle. Returns its number.");
            b.method("uint addPart(float x, float y, float w, float h, float sx, float sy, float sw, float sh, const Color &in color = White, float rotation = 0)", NX_OBJ_LAST(batchAddPart), "Part of the picture, given in its own pixels.");
            b.method("uint addFrame(uint columns, uint rows, uint frame, float x, float y, float w, float h, const Color &in color = White, float rotation = 0)", NX_OBJ_LAST(batchAddFrame), "One frame from a sheet of equal frames, counting along each row.");
            b.method("void move(uint index, float x, float y, float rotation = 0)", NX_OBJ_LAST(batchMove), "Puts one somewhere else.");
            b.method("void resize(uint index, float w, float h)", NX_OBJ_LAST(batchResize), "Changes one's size.");
            b.method("void color(uint index, const Color &in color)", NX_OBJ_LAST(batchColor), "Changes one's colour; see-through ones aren't drawn.");
            b.method("void frame(uint index, uint columns, uint rows, uint frame)", NX_OBJ_LAST(batchFrame), "Shows another frame of the sheet: to animate one.");
            b.method("void part(uint index, float sx, float sy, float sw, float sh)", NX_OBJ_LAST(batchPart), "Shows another part of the picture, in its pixels.");
            b.method("Vec2 place(uint index)", NX_OBJ_LAST(batchPlace), "Where one is.");
            b.method("void removeLast()", NX_OBJ_LAST(batchRemoveLast), "Takes away the one added last. To hide another, make it see-through.");
            b.method("void clear()", NX_OBJ_LAST(batchClear), "Takes them all away.");
            b.method("uint get_count() const property", NX_OBJ_LAST(batchCount), "How many there are.");
            b.method("Texture@ get_texture() const property", NX_OBJ_LAST(batchTexture), "The picture they are of.");

            b.valueType("Transform", sizeof(Transform), asOBJ_POD | asGetTypeTraits<Transform>(), "Moving, turning, scaling and shearing, kept to use again, as Canvas has them: for drawing with, or for finding where a point goes. Each change is within what is already there, as the Canvas's are.");
            b.constructor("void f()", NX_OBJ_LAST(makeTransform), "One that changes nothing.");
            b.constructor("void f(float x, float y, float degrees = 0, float scaleX = 1, float scaleY = 1, float originX = 0, float originY = 0)", NX_OBJ_LAST(makeTransformPlaced), "Puts the origin at x, y, turned and scaled about it.");
            b.method("Transform& translate(float x, float y)", NX_METHOD(Transform, translate), "Moves.");
            b.method("Transform& rotate(float degrees)", NX_METHOD(Transform, rotate), "Turns clockwise.");
            b.method("Transform& scale(float x, float y)", NX_METHOD(Transform, scale), "Resizes.");
            b.method("Transform& shear(float x, float y)", NX_METHOD(Transform, shear), "Slants: x moves by x times y, and y by y times x.");
            b.method("Transform& apply(const Transform &in other)", NX_METHOD(Transform, apply), "Another within this one.");
            b.method("Transform& reset()", NX_METHOD(Transform, reset), "Back to changing nothing.");
            b.method("Transform opMul(const Transform &in other) const", NX_METHOD(Transform, times), "This, then the other within it, as apply() but new.");
            b.method("Transform inverse() const", NX_METHOD(Transform, inverse), "The one that undoes it; itself if it squashes everything flat.");
            b.method("Vec2 transformPoint(Vec2 point) const", NX_METHOD(Transform, point), "Where a point goes.");
            b.method("Vec2 inverseTransformPoint(Vec2 point) const", NX_METHOD(Transform, back), "Where a point came from.");
            b.method("float opIndex(uint index) const", NX_METHOD(Transform, get), "Its six numbers: x goes to [0] x + [2] y + [4], y to [1] x + [3] y + [5].");

            b.refType("Canvas", asOBJ_NOCOUNT, "2D drawing, passed to a screen's draw(). Positions are in design units from the top left, y down.");
            b.method("void design(float width, float height)", NX_METHOD(Canvas, design), "Draws on a screen of this size, fitted inside the real one. Call it first.");
            b.method("void designHeight(float height)", NX_METHOD(Canvas, designHeight), "The same, but as wide as the real screen's shape allows. Lay out by width.");
            b.method("float get_width() const property", NX_METHOD(Canvas, width), "Design width.");
            b.method("float get_height() const property", NX_METHOD(Canvas, height), "Design height.");
            b.method("void push()", NX_METHOD(Canvas, push), "Saves position, rotation, scale, alpha, blend, filter and clip.");
            b.method("void pop()", NX_METHOD(Canvas, pop), "Goes back to the last push().");
            b.method("void translate(float x, float y)", NX_METHOD(Canvas, translate), "Moves what is drawn next.");
            b.method("void rotate(float degrees)", NX_METHOD(Canvas, rotate), "Turns it clockwise.");
            b.method("void scale(float x, float y)", NX_METHOD(Canvas, scale), "Resizes it.");
            b.method("void shear(float x, float y)", NX_OBJ_LAST(canvasShear), "Slants it: x moves by x times y, and y by y times x.");
            b.method("void applyTransform(const Transform &in transform)", NX_OBJ_LAST(canvasApply), "Moves, turns and scales it as a Transform does, within what is there already.");
            b.method("Transform get_transform() const property", NX_OBJ_LAST(canvasGetTransform), "Where what is drawn next goes, from design units.");
            b.method("void set_transform(const Transform &in) property", NX_OBJ_LAST(canvasSetTransform), "Puts it somewhere instead.");
            b.method("void origin()", NX_OBJ_LAST(canvasOrigin), "Back to design units, unmoved, unturned and unscaled; push() and pop() still keep what was.");
            b.method("Vec2 transformPoint(Vec2 point) const", NX_OBJ_LAST(canvasToScreen), "Where a point would be drawn, in design units.");
            b.method("Vec2 inverseTransformPoint(Vec2 point) const", NX_OBJ_LAST(canvasFromScreen), "Where a point in design units, such as the mouse, is in what is drawn next.");
            b.method("float get_alpha() const property", NX_METHOD(Canvas, alpha), "How opaque what is drawn next will be.");
            b.method("void set_alpha(float) property", NX_METHOD(Canvas, setAlpha), "Fades everything drawn next.");
            b.method("Blend get_blend() const property", NX_OBJ_LAST(canvasBlend), "How what is drawn next combines with what is behind.");
            b.method("void set_blend(Blend) property", NX_METHOD(Canvas, setBlend), "Chooses how it combines.");
            b.method("Filter get_filter() const property", NX_OBJ_LAST(canvasFilter), "How images that are drawn larger will look.");
            b.method("void set_filter(Filter) property", NX_METHOD(Canvas, setFilter), "Chooses how images are scaled.");
            b.method("void clip(float x, float y, float w, float h)", NX_METHOD(Canvas, clip), "Draws nothing outside an area. Clips within clips overlap.");
            b.method("void noClip()", NX_METHOD(Canvas, noClip), "Removes all clips.");
            b.method("void rect(float x, float y, float w, float h, const Color &in color)", NX_METHOD(Canvas, rect), "A filled rectangle.");
            b.method("void rectLine(float x, float y, float w, float h, float thickness, const Color &in color)", NX_METHOD(Canvas, rectLine), "A rectangle's outline.");
            b.method("void gradient(float x, float y, float w, float h, const Color &in top, const Color &in bottom)", NX_METHOD(Canvas, gradient), "A rectangle fading from one colour to another.");
            b.method("void gradientAcross(float x, float y, float w, float h, const Color &in left, const Color &in right)", NX_METHOD(Canvas, gradientAcross), "A rectangle fading from one colour at its left to another at its right.");
            b.method("void radial(float x, float y, float rx, float ry, const Color &in inner, const Color &in outer)", NX_METHOD(Canvas, radial), "An ellipse fading from one colour in its middle to another at its edge: a glow, a spotlight, or with a clear middle and a dark edge bigger than the screen, a vignette.");
            b.method("void roundRect(float x, float y, float w, float h, float radius, const Color &in color)", NX_METHOD(Canvas, roundRect), "A rectangle with round corners.");
            b.method("void line(float x1, float y1, float x2, float y2, float thickness, const Color &in color)", NX_METHOD(Canvas, line), "A straight line.");
            b.method("void circle(float x, float y, float radius, const Color &in color)", NX_METHOD(Canvas, circle), "A filled circle.");
            b.method("void ring(float x, float y, float radius, float thickness, const Color &in color)", NX_METHOD(Canvas, ring), "A circle's outline.");
            b.method("void arc(float x, float y, float radius, float thickness, float from, float to, const Color &in color)", NX_METHOD(Canvas, arc), "Part of a ring, or a slice of a circle, between two angles in degrees.");
            b.method("void glow(float x, float y, float radius, const Color &in color)", NX_METHOD(Canvas, glow), "A round glow, fading to nothing at its edge. With BlendAdd it is light.");
            b.method("void triangle(const Vec2 &in a, const Vec2 &in b, const Vec2 &in c, const Color &in ca, const Color &in cb, const Color &in cc)", NX_METHOD(Canvas, triangle), "A triangle with a colour at each corner.");
            b.method("void polygon(const array<Vec2> &in corners, const Color &in color)", NX_OBJ_LAST(drawPolygon), "A filled polygon of up to 256 corners, either way round: concave ones too, as long as their sides don't cross.");
            b.method("void polygonLine(const array<Vec2> &in corners, float thickness, const Color &in color)", NX_OBJ_LAST(drawPolygonLine), "A polygon's outline, with mitred corners.");
            b.method("void polyline(const array<Vec2> &in points, float thickness, const Color &in color)", NX_OBJ_LAST(drawPolyline), "Lines through up to 256 points, joined with mitres where they meet (bevelled where that would be sharp): a path, a graph, a trail.");
            b.method("void ellipse(float x, float y, float rx, float ry, const Color &in color)", NX_METHOD(Canvas, ellipse), "A filled ellipse, so far across to each side and up and down.");
            b.method("void ellipseLine(float x, float y, float rx, float ry, float thickness, const Color &in color)", NX_METHOD(Canvas, ellipseLine), "An ellipse's outline.");
            b.method("void mesh(const Texture@+ texture, const array<Vec2> &in points, const array<Vec2> &in uvs, const Color &in tint = White, const array<uint>@+ triangles = null, const array<Color>@+ colors = null)", NX_OBJ_LAST(drawMesh), "Triangles of a picture, each corner a point and where in the picture it comes from (uvs, 0 to 1 across it): bent, stretched, torn. Three indices to a triangle, or a fan from the first point without them. A colour for each point, if given, tints it; null texture is plain colour. For a water surface, cloth, a picture wrapped round a shape.");
            b.method("void quads(const array<Vec2> &in corners, const array<uint> &in which, const array<Color> &in colors)", NX_OBJ_LAST(drawQuads), "Many four-cornered shapes of plain colour at once: four corners in turn for each, round it, and which of colors it is. One whose number is past the colours isn't drawn. Any number of them, with far less for the script to do than a mesh: a vector picture's pieces, tiles of a map.");
            b.method("void batch(const Batch@+ batch, float x = 0, float y = 0, const Color &in tint = White)", NX_OBJ_LAST(drawBatch), "Draws all a batch's sprites at once, moved by x and y and tinted: thousands cost little more than one, and nothing until the picture has arrived.");
            b.method("void mask()", NX_METHOD(Canvas, mask), "What is drawn after this is not seen but marks out a mask: shapes, lines, text, images (all of each image's square). Each mask() starts a new mask.");
            b.method("void masked(bool inside = true)", NX_METHOD(Canvas, masked), "Then what is drawn is seen only inside the mask, or only outside it: a spotlight, a torn edge, a window into another scene. A mask doesn't last into or out of a picture, or into the next frame.");
            b.method("void unmask()", NX_METHOD(Canvas, unmask), "Everything is seen again.");
            b.method("bool effect(Effect@+ effect)", NX_OBJ_LAST(canvasEffect), "Puts all that has been drawn so far through a shader. False where there are none.");
            b.method("bool useEffect(Effect@+ effect)", NX_OBJ_LAST(canvasUseEffect), "Draws what comes next (pictures, shapes, text) through a drawing effect, one with shade(); null draws plainly again. push() and pop() keep it. False, and drawn plainly, where the GPU has none.");
            b.method("bool blur(float pixels = 8)", NX_METHOD(Canvas, blur), "Blurs all that has been drawn so far, about so many pixels across on a screen 720 high: only inside the clip, if there is one, for frosted glass behind a panel. Draw the panel after. On every GPU; false where it can't be done.");
            b.method("bool bloom(float strength = 0.8, float threshold = 0.7, float spread = 1)", NX_METHOD(Canvas, bloom), "Lets light spill from what is bright, of all that has been drawn so far. False where it can't be done.");
            b.method("bool grade(Look@+ look, float strength = 1)", NX_OBJ_LAST(canvasGrade), "Turns each colour of all that has been drawn so far into what a look makes of it, mixed with what it was by strength (0 to 1). Only inside the clip, if there is one, so a part can be shown before and after. One pass over the screen, on every GPU; the look is worked out again only when it changes. Usually last, before text that should stay as it is. False where it can't be done.");
            b.method("bool drawOnPicture(Texture@+ picture)", NX_OBJ_LAST(drawOnPicture), "As beginPicture, over what the picture has, not cleared: for trails, paint that builds up, a map uncovered as it is seen. A picture never drawn into is clear.");
            b.method("bool beginPicture(Texture@+ picture, const Color &in clear = Color(0, 0, 0, 0))", NX_OBJ_LAST(beginPicture), "Draws into a picture from Assets::picture instead of the screen, 2D and 3D alike, until endPicture: cleared to a colour first, and with a design of its own pixels until it is changed. One at a time; effects, bloom and grading are for the screen and do nothing in it. False if it can't be, and drawing goes on to the screen.");
            b.method("void endPicture()", NX_OBJ_LAST(endPicture), "Back to the screen, as it was.");
            b.method("void image(const Texture@+ texture, float x, float y, const Color &in tint = White)", NX_OBJ_LAST(drawImage), "An image at its own size.");
            b.method("void image(const Texture@+ texture, float x, float y, float w, float h, const Color &in tint = White)", NX_OBJ_LAST(drawImageSized), "An image at any size.");
            b.method("void imagePart(const Texture@+ texture, float x, float y, float w, float h, float sx, float sy, float sw, float sh, const Color &in tint = White)", NX_OBJ_LAST(drawImagePart), "Part of an image, given in its own pixels.");
            b.method("void sprite(const Texture@+ texture, uint columns, uint rows, uint frame, float x, float y, float w, float h, const Color &in tint = White)", NX_OBJ_LAST(drawSprite), "One frame from a sheet of equal frames.");
            b.method("void nineSlice(const Texture@+ texture, float x, float y, float w, float h, float corner, const Color &in tint = White)", NX_OBJ_LAST(drawNineSlice), "A stretchy panel whose corners keep their size.");
            b.method("void tile(const Texture@+ texture, float x, float y, float w, float h, float tileW, float tileH, float offsetX, float offsetY, const Color &in tint = White)", NX_OBJ_LAST(drawTile), "An image repeated over an area.");
            b.method("float text(const Font@+ font, const string &in text, float x, float y, const Color &in color = White, Align align = AlignLeft)", NX_OBJ_LAST(drawText), "Text from its top. Returns its width.");
            b.method("float paragraph(const Font@+ font, const string &in text, float x, float y, float width, const Color &in color = White, Align align = AlignLeft)", NX_OBJ_LAST(drawParagraph), "Text broken into lines to fit a width, each line from the left, centred, from the right, or justified to fill it. Returns its height.");
            b.method("float rich(const Font@+ font, const string &in text, float x, float y, float width, const Color &in color = White, Align align = AlignLeft)", NX_OBJ_LAST(drawRich), "A paragraph with parts of it marked: `[color=#ff8000]` or `[color=orange]` ... `[/color]`, `[b]` bold `[/b]`, `[u]` underlined `[/u]`, `[s]` struck through `[/s]`; `[[` is a [ itself. The colours are white, black, red, green, blue, yellow, orange, pink, purple, cyan and gray, or #rrggbb and #rrggbbaa. Returns its height.");
            b.method("float richHeight(const Font@+ font, const string &in text, float width)", NX_OBJ_LAST(richHeight), "How tall that would be, with nothing drawn.");
        }

        void bindInput(Binder& b)
        {
            b.enumType("TouchPad", "The pad drawn on a touch device, where no other is connected, on a screen that turns it on: which controls it has. Back and Start are in all but TouchPadOff.");
            b.enumValue("TouchPadOff", 0, "None: the game reads the touches itself.");
            b.enumValue("TouchPadDpad", 1, "A d-pad, A and B.");
            b.enumValue("TouchPadStick", 2, "The left stick, A, B, X and Y.");
            b.enumValue("TouchPadTwinSticks", 3, "Both sticks, and the shoulders.");
            b.enumValue("TouchPadFull", 4, "A d-pad, A, B, X, Y and the shoulders.");

            b.section("Input", "Actions are `up`, `down`, `left`, `right`, `accept`, `cancel`, `fire`, `alternate` and `menu`, from a keyboard, mouse or gamepad.");
            b.names("Input");
            b.function("bool held(const string &in action)", NX_FN(inputHeld), "Whether it is down now.");
            b.function("bool pressed(const string &in action)", NX_FN(inputPressed), "Whether it has just gone down.");
            b.function("bool released(const string &in action)", NX_FN(inputReleased), "Whether it has just been let go.");
            b.function("bool repeated(const string &in action)", NX_FN(inputRepeated), "pressed(), then again at intervals while held.");
            b.function("Vec2 get_move() property", NX_FN(inputMove), "Direction from keys, d-pad and left stick: x right, y down, never longer than 1.");
            b.function("bool get_usingPad() property", NX_FN(inputUsingPad), "Whether a gamepad was used last.");
            b.function("bool get_touchDevice() property", NX_FN(inputTouchDevice), "Whether the game is played on a touch screen: true on a phone, false elsewhere, until changed. Only on one is the on-screen pad, or the menu button, drawn.");
            b.function("void set_touchDevice(bool) property", NX_FN(inputSetTouchDevice), "Says so: a computer with a touch screen played by touch, or a phone played with keys.");
            b.function("TouchPad get_touchPad() property", NX_FN(inputTouchPad), "Which pad this screen draws on a touch device, where no other is connected: TouchPadOff until the screen, or touchPadStart, chooses.");
            b.function("void set_touchPad(TouchPad) property", NX_FN(inputSetTouchPad), "Chooses it for this screen: its touches become pad 0, as a real pad's presses would, and the game doesn't see them as touches. It shows once the screen is touched, and hides while a pad is connected or keys are used. A screen opened over this one starts with the pad as it starts; closing that brings this choice back.");
            b.function("TouchPad get_touchPadStart() property", NX_FN(inputTouchPadStart), "Which pad each screen starts with: TouchPadOff until changed.");
            b.function("void set_touchPadStart(TouchPad) property", NX_FN(inputSetTouchPadStart), "Chooses it for every screen opened from now on, once for the whole game; a screen may still choose its own with touchPad.");
            b.function("bool get_touchMenuButton() property", NX_FN(inputTouchMenu), "Whether, on a touch device where a screen draws no pad, a button in its top right corner is drawn for the engine's menu: on until changed.");
            b.function("void set_touchMenuButton(bool) property", NX_FN(inputSetTouchMenu), "Turns it off, for a game with a touch way out of its own, or on again. It is Escape: the engine's menu, from any screen.");
            b.function("bool get_touchPadShown() property", NX_FN(inputTouchPadShown), "Whether it is drawn now: to keep what matters out from under it.");
            b.function("float get_touchPadSize() property", NX_FN(inputTouchPadSize), "The player's choice: how big the pad is, 0.75 to 1.5 of how it starts. Kept with the settings.");
            b.function("void set_touchPadSize(float) property", NX_FN(inputSetTouchPadSize), "The player's choice: how big the pad is, 0.75 to 1.5 of how it starts. Kept with the settings.");
            b.function("float get_touchPadOpacity() property", NX_FN(inputTouchPadOpacity), "The player's choice: how much of the pad shows, 0.2 to 1. Kept with the settings.");
            b.function("void set_touchPadOpacity(float) property", NX_FN(inputSetTouchPadOpacity), "The player's choice: how much of the pad shows, 0.2 to 1. Kept with the settings.");
            b.function("bool get_touchClicks() property", NX_FN(inputTouchClicks), "The player's choice: whether a touch device clicks under the thumb as the pad's controls are pressed, or something on the screen is tapped. Kept with the settings.");
            b.function("void set_touchClicks(bool) property", NX_FN(inputSetTouchClicks), "The player's choice: whether a touch device clicks under the thumb as the pad's controls are pressed, or something on the screen is tapped. Kept with the settings.");
            b.function("bool get_touchMenuShown() property", NX_FN(inputTouchMenuShown), "Whether the menu button is drawn now, in the top right corner.");
            b.function("bool get_hasMouse() property", NX_FN(inputHasMouse), "Whether a mouse has moved, or the stick moves a pointer.");
            b.function("void rumble(float strength, float seconds = 0.2f, int pad = -1)", NX_FN(inputRumble), "Shakes a gamepad: strength 0 to 1, for so long. Pad -1 is every pad. Another rumble for the same pad replaces this one; the engine's menu, and leaving the screen, stop it.");
            b.function("void rumbleMotors(float heavy, float light, float seconds, int pad = -1)", NX_FN(inputRumbleMotors), "The same, with each motor its own strength: the heavy one is a slow thud, the light one a quick buzz.");
            b.function("void rumbleTriggers(float left, float right, float seconds, int pad = -1)", NX_FN(inputRumbleTriggers), "The motors in the triggers, 0 to 1 each, for so long: a kick under the finger, as an Xbox One pad has them. On UWP and the Xbox One; elsewhere nothing.");
            b.function("void stopRumble()", NX_FN(inputStopRumble), "Stops every pad.");
            b.function("bool get_rumbleOn() property", NX_FN(inputRumbleOn), "The player's choice: whether pads rumble at all. Kept with the settings.");
            b.function("void set_rumbleOn(bool) property", NX_FN(inputSetRumbleOn), "The player's choice: whether pads rumble at all. Kept with the settings.");
            b.function("bool get_stickPointer() property", NX_FN(inputStickPointer), "The player's choice: whether, on screens that want a pointer, the left stick moves one and A clicks with it, as a mouse would. Kept with the settings.");
            b.function("void set_stickPointer(bool) property", NX_FN(inputSetStickPointer), "The player's choice: whether, on screens that want a pointer, the left stick moves one and A clicks with it, as a mouse would. The stick and A then do nothing else, and a mouse that moves takes over. Kept with the settings.");
            b.function("bool get_wantsPointer() property", NX_FN(inputWantsPointer), "Whether this screen has a use for a pointer.");
            b.function("void set_wantsPointer(bool) property", NX_FN(inputSetWantsPointer), "Says this screen has a use for a pointer, such as clicking in a 3D view: then, if the player chose it, the stick moves one. Where nothing else shows a pointer, it is drawn. Off again when the screen closes.");
            b.function("Vec2 get_mouse() property", NX_FN(inputMouse), "Where the mouse is, in design units.");
            b.function("bool mouseDown(uint button)", NX_FN(inputMouseDown), "Left is 0, right 1, middle 2, back 3 and forward 4, the buttons at the side.");
            b.function("bool mousePressed(uint button)", NX_FN(inputMousePressed), "Whether it went down in this step.");
            b.function("bool mouseReleased(uint button)", NX_FN(inputMouseReleased), "Whether it was let go in this step.");
            b.function("void set_mouse(const Vec2 &in) property", NX_FN(inputSetMouse), "Puts the pointer there, as the player might: on Windows, Linux and macOS.");
            b.function("float get_wheelAcross() property", NX_FN(inputWheelAcross), "How far the wheel was tilted, or a touchpad swiped across, in this step: right is more.");
            b.function("bool keyPressed(const string &in name)", NX_FN(inputKeyPressed), "Whether a key went down in this step, by its name as key() takes it. Not while someone is typing.");
            b.function("bool keyReleased(const string &in name)", NX_FN(inputKeyReleased), "Whether a key was let go in this step.");
            b.function("bool get_tapped() property", NX_FN(inputTapped), "Whether a finger touched and lifted quickly, in this step: tapPlace says where.");
            b.function("bool get_doubleTapped() property", NX_FN(inputDoubleTapped), "Whether that was the second of two taps close together, in place and time.");
            b.function("bool get_longPressed() property", NX_FN(inputLongPressed), "Whether a finger has been held still long enough, once, in this step: tapPlace says where.");
            b.function("Vec2 get_tapPlace() property", NX_FN(inputTapPlace), "Where the last tap or long press was.");
            b.function("Vec2 get_swiped() property", NX_FN(inputSwiped), "Which way, and how far, a finger moved quickly and let go, in this step; nothing if none did.");
            b.function("float get_pinch() property", NX_FN(inputPinch), "How much further apart two fingers are than in the step before: 1 the same, more apart, less together. To zoom.");
            b.function("float get_twist() property", NX_FN(inputTwist), "How many degrees two fingers turned round each other in this step, clockwise. To turn.");
            b.function("Vec2 get_twoFingerMove() property", NX_FN(inputTwoFingerMove), "How far the point between two fingers moved in this step. To move a map.");
            b.function("bool remote(const string &in button)", NX_FN(inputRemote), "Whether a button of the original Xbox's DVD remote is held: up, down, left, right, select, back, menu, title, info, display, play, pause, stop, reverse, forward, skip back, skip on, 0 to 9. Its arrows, select, back and menu are the actions too.");
            b.function("void record()", NX_FN(inputRecord), "Keeps what every device does from now on, step by step: for a replay, a demo, a bug to see again.");
            b.function("bool get_recording() property", NX_FN(inputRecording), "Whether it is keeping them.");
            b.function("string stopRecording()", NX_FN(inputStopRecording), "Stops, and gives what was kept, as bytes: for Files::write, or to send.");
            b.function("bool replay(const string &in recording)", NX_FN(inputReplay), "Every device does what it did then, step by step, whatever the player does now, until it ends. Begun as the recording was, with the same random seed, a game plays the same again. False if it isn't a recording.");
            b.function("bool get_replaying() property", NX_FN(inputReplaying), "Whether one is being played back.");
            b.function("void stopReplaying()", NX_FN(inputStopReplaying), "The devices back to what they do now.");
            b.function("uint get_touches() property", NX_FN(inputTouches), "How many fingers are on a touch screen now, up to 10. The first is a mouse too, so menus work by touch. Windows only, so far.");
            b.function("Vec2 touch(uint finger)", NX_FN(inputTouch), "Where one is, from 0, in design units: in the order they came down. -1, -1 if there aren't that many.");
            b.function("uint touchId(uint finger)", NX_FN(inputTouchId), "A finger's own number, which stays the same while it is down, as others come and go.");
            b.function("bool touchStarted(uint finger)", NX_FN(inputTouchStarted), "Whether it has just come down, in this step: a tap begins.");
            b.function("Vec2 get_mouseMove() property", NX_FN(inputTurn), "How far the mouse has just moved, in design units, even while it is locked.");
            b.function("void lockMouse(bool locked)", NX_FN(inputLock), "Hides the pointer and keeps it in the window, for looking about. It is let go when the window is left, and when the screen closes.");
            b.function("float get_wheel() property", NX_FN(inputWheel), "How far the mouse's wheel has just turned: up is more than 0.");
            b.function("bool key(const string &in name)", NX_FN(inputKey), "Whether a key is down, by its name: `A`, `1`, `Up`, `Space`, `Shift`, `Control`. Not while someone is typing. Actions are better for playing with, as they can be changed.");
            b.function("bool padConnected(uint pad)", NX_FN(padConnected), "Whether a gamepad (0 to 3) is plugged in.");
            b.function("string padName(uint pad)", NX_FN(padName), "What it is, as the system or the pad database says: Xbox controller, a PlayStation or Switch pad's own name. Empty if none is plugged in.");
            b.function("int padBattery(uint pad)", NX_FN(padBattery), "How full a pad's battery is, 0 to 100, as the system says: in steps, from an Xbox pad on Windows or the Xbox One; also on Linux, macOS and Android 12 and later. -1 if it has none, as one on a cable, or it can't be told.");
            b.function("bool addPadMapping(const string &in line)", NX_FN(inputAddPadMapping), "Which of a gamepad's buttons and axes is which, as a line of SDL's gamecontrollerdb.txt, for pads plugged in after it: on Windows and Linux, for pads that aren't XInput's or the kernel's own gamepads. False if it isn't one, or is for another system. A gamecontrollerdb.txt in the game's shared folder is read as the engine starts.");
            b.function("Vec2 padLeft(uint pad)", NX_FN(padLeft), "Left stick, -1 to 1, y up.");
            b.function("Vec2 padRight(uint pad)", NX_FN(padRight), "Right stick, -1 to 1, y up.");
            b.function("Vec2 padTriggers(uint pad)", NX_FN(padTriggers), "Left and right triggers, 0 to 1.");
            b.function("bool padButton(uint pad, uint button)", NX_FN(padButton), "In order: up, down, left, right, Start, Back, left stick, right stick, A, B, X, Y, left and right shoulder.");
            b.function("void listen(const string &in action)", NX_FN(inputListen), "The next key or button pressed will do this. Escape or Start calls it off. Not for `menu`.");
            b.function("bool get_listening() property", NX_FN(inputListening), "Whether it is still waiting for one.");
            b.function("string keys(const string &in action)", NX_FN(inputKeys), "The keys for an action, as text.");
            b.function("string buttons(const string &in action)", NX_FN(inputButtons), "The gamepad buttons for an action, as text.");
            b.function("void resetBindings()", NX_FN(inputReset), "Puts them all back.");
            b.names("");
        }

        void bindAudio(Binder& b)
        {
            b.enumType("Bus", "Groups of sounds with a volume each.");
            b.enumValue("BusEffects", static_cast<int>(Bus::Effects), "Sounds in the game.");
            b.enumValue("BusMusic", static_cast<int>(Bus::Music), "Music.");
            b.enumValue("BusInterface", static_cast<int>(Bus::Interface), "Menus.");

            b.valueType("Voice", sizeof(PlayingSound), asOBJ_POD | asOBJ_APP_CLASS_ALLINTS | asGetTypeTraits<PlayingSound>(), "Something that is playing. Safe to use after it has ended.");
            b.constructor("void f()", NX_OBJ_LAST(makePlaying), "Nothing.");
            b.method("bool get_playing() const property", NX_METHOD(PlayingSound, playing), "Whether it still is.");
            b.method("float get_position() const property", NX_METHOD(PlayingSound, position), "Seconds in.");
            b.method("void set_position(float) property", NX_METHOD(PlayingSound, seek), "Goes there at once, in seconds, as a player's slider does. Not for an AudioStream, and a tracker's song only back to its start.");
            b.method("void loop(bool on, float start = 0, float end = 0)", NX_METHOD(PlayingSound, loop), "Loops it from now, between two points in seconds (an end of 0 is its end): music with an introduction played once, then a part over and over. Off plays on to the end.");
            b.method("void stop(float fadeSeconds = 0)", NX_METHOD(PlayingSound, stop), "Ends it.");
            b.method("void fade(float volume, float seconds)", NX_METHOD(PlayingSound, setVolume), "Changes how loud it is, over a time.");
            b.method("void set_pan(float) property", NX_METHOD(PlayingSound, setPan), "From -1, left, to 1, right.");
            b.method("void set_pitch(float) property", NX_METHOD(PlayingSound, setPitch), "1 is normal; 2 is an octave up, and twice as fast.");
            b.method("void set_paused(bool) property", NX_METHOD(PlayingSound, setPaused), "Holds it where it is.");
            b.method("void keep()", NX_METHOD(PlayingSound, keep), "Plays on as screens open and close, until it is stopped: a game's music, across its menus. The one kept before fades out. Audio::kept is it.");

            b.reopen("Sound");
            b.method("Voice play(float volume = 1, float pan = 0, float pitch = 1, bool loop = false)", NX_OBJ_LAST(soundPlay), "Plays it as an effect. Any number can play at once, up to the voices there are.");
            b.method("Voice playAt(const Vec3 &in place, float volume = 1, float range = 30, float pitch = 1)", NX_OBJ_LAST(soundPlayAt), "Plays it from a place in space: quieter farther from the camera, silent beyond a range, and from one side or the other.");
            b.method("Voice playMusic(float volume = 1, float fadeSeconds = 0, bool loop = true)", NX_OBJ_LAST(soundPlayMusic), "Plays it as music, fading in.");
            b.method("float get_seconds() const property", NX_OBJ_LAST(soundSeconds), "How long it is; 0 if that isn't known.");
            b.method("bool get_ready() const property", NX_METHOD(SoundRef, ready), "Whether it has arrived. Until then it plays as silence.");
            b.method("bool get_failed() const property", NX_METHOD(SoundRef, failed), "Whether the file could not be loaded.");

            b.refType("Samples", 0, "Sound as numbers, -1 to 1, that a script writes and reads one at a time: a laser made from a sine, an explosion from noise, a sound loaded and played backwards. Each play has a copy of its own.");
            b.behaviour(asBEHAVE_FACTORY, "Samples@ f(uint frames, uint rate = 48000, uint channels = 1)", NX_FN(makeSamples));
            b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(SamplesRef, addRef));
            b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(SamplesRef, release));
            b.method("uint get_frames() const property", NX_OBJ_LAST(samplesFrames), "How many: one a channel in each.");
            b.method("uint get_rate() const property", NX_OBJ_LAST(samplesRate), "How many a second.");
            b.method("uint get_channels() const property", NX_OBJ_LAST(samplesChannels), "1 or 2.");
            b.method("float get_seconds() const property", NX_OBJ_LAST(samplesSeconds), "How long it is.");
            b.method("float get(uint frame, uint channel = 0) const", NX_OBJ_LAST(samplesGet), "One sample, -1 to 1; 0 past the end.");
            b.method("void set(uint frame, float value)", NX_OBJ_LAST(samplesSet), "Every channel of one frame.");
            b.method("void set(uint frame, float left, float right)", NX_OBJ_LAST(samplesSetBoth), "The left and right of one frame; their middle if there is only one channel.");
            b.method("Voice play(float volume = 1, float pan = 0, float pitch = 1, bool loop = false) const", NX_OBJ_LAST(samplesPlay), "Plays them as an effect, as they are now.");
            b.method("string wav() const", NX_OBJ_LAST(samplesWav), "As the bytes of a WAV file, 16 bits: to put in a Zip, send or keep.");
            b.method("bool save(const string &in name) const", NX_OBJ_LAST(samplesSave), "Kept as a WAV, as `saved:` then a short, plain name that ends in .wav, for Assets::samples to read again. False if it couldn't be.");
            b.names("Assets");
            b.function("Samples@ samples(const string &in name)", NX_FN(loadSamples), "A sound's samples, read now, to look at or change: `asset:`, `shared:`, `engine:` or `own:`, or `saved:` for one that Samples.save kept. Null if there is none.");
            b.function("Samples@ samplesFrom(const string &in file)", NX_FN(samplesFrom), "A sound's samples from the bytes of a WAV or Ogg: from a Zip, the web or a save.");
            b.names("");

            b.refType("AudioStream", 0, "Sound written as it plays, by a synthesiser, a tracker or an emulator: write() as much as there is room for each frame, and it plays as it comes, quiet while there is none. It plays out what it has after it is let go.");
            b.behaviour(asBEHAVE_FACTORY, "AudioStream@ f(uint rate = 48000, uint channels = 1, float seconds = 0.25f)", NX_FN(makeStream));
            b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(StreamRef, addRef));
            b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(StreamRef, release));
            b.method("uint write(const array<float> &in samples)", NX_OBJ_LAST(streamWrite), "Samples, -1 to 1, left then right for two channels: as many frames as there is room for. How many were taken.");
            b.method("uint get_room() const property", NX_OBJ_LAST(streamRoom), "Frames there is room for. It holds so many seconds, as made: more is later, less risks gaps.");
            b.method("uint get_queued() const property", NX_OBJ_LAST(streamQueued), "Frames written and not yet heard.");
            b.method("uint get_rate() const property", NX_OBJ_LAST(streamRate), "Frames a second.");
            b.method("uint get_channels() const property", NX_OBJ_LAST(streamChannels), "1 or 2.");
            b.method("void clear()", NX_OBJ_LAST(streamClear), "Leaves out what has been written and not yet heard.");
            b.method("Voice play(float volume = 1, float pan = 0)", NX_OBJ_LAST(streamPlay), "Starts it; the same voice if it is playing already.");
            b.method("Voice get_voice() const property", NX_OBJ_LAST(streamVoice), "What is playing it, to change its volume, pan or pitch.");

            b.names("Microphone");
            b.function("bool listen()", NX_FN(micListen), "Listens from now: the system's own microphone on Windows, Linux and macOS, the Communicator headset on the original Xbox. False where there is none; on macOS the player is asked first, and on Android too, false until they say yes: try again later.");
            b.function("void stop()", NX_FN(micStop), "Stops listening.");
            b.function("bool get_listening() property", NX_FN(micListening), "Whether it is.");
            b.function("float get_level() property", NX_FN(micLevel), "How loud what it hears is now, 0 to 1, falling away gently: to show someone talking, or for a game played by shouting.");
            b.function("uint get_rate() property", NX_FN(micRate), "How many samples a second it hears: 48,000 on a computer, 16,000 on the original Xbox.");
            b.function("array<string>@ devices()", NX_FN(micDevices), "The microphones there are to listen to, by name: on Windows, Linux and macOS.");
            b.function("string get_device() property", NX_FN(micDevice), "The one chosen: empty for the system's own.");
            b.function("void set_device(const string &in) property", NX_FN(micSetDevice), "Listens to that one from now: empty for the system's own. One taken out is the system's own again. The engine doesn't remember it: a game that lets the player choose keeps the choice itself.");
            b.function("Samples@ heard()", NX_FN(micHeard), "What it has heard since this was last asked, as samples of one channel, to play back, save, change or send; null if nothing. Its last ten seconds are kept.");
            b.names("");

            b.refType("Playlist", 0, "Music, one track after another, the next fading in as the last fades out: in order or shuffled, round again or not. It moves on by itself while its screen is on top.");
            b.behaviour(asBEHAVE_FACTORY, "Playlist@ f()", NX_FN(makePlaylist));
            b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(Playlist, addRef));
            b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(Playlist, release));
            b.method("void add(Sound@+ track)", NX_OBJ_LAST(playlistAdd), "One more, at the end. Up to 64.");
            b.method("void clear()", NX_METHOD(Playlist, clear), "None, and quiet.");
            b.method("void play(float fadeSeconds = 0)", NX_METHOD(Playlist, play), "From the track it is at, fading in. A track that hasn't arrived starts once it has.");
            b.method("void next(float fadeSeconds = -1)", NX_METHOD(Playlist, next), "On to the next now, over crossfade seconds unless told.");
            b.method("void previous(float fadeSeconds = -1)", NX_METHOD(Playlist, previous), "Back to the one before.");
            b.method("void stop(float fadeSeconds = 1)", NX_METHOD(Playlist, stop), "Quiet, fading out; play starts the same track again.");
            b.method("uint get_count() const property", NX_METHOD(Playlist, count), "How many tracks.");
            b.method("uint get_index() const property", NX_METHOD(Playlist, index), "Which is playing, from 0.");
            b.method("void set_index(uint) property", NX_OBJ_LAST(setPlaylistIndex), "Straight to one, fading across.");
            b.method("bool get_playing() const property", NX_METHOD(Playlist, playing), "Whether it is playing, or about to.");
            b.method("bool get_shuffle() const property", NX_OBJ_LAST(playlistShuffle), "Whether each next is any but the last.");
            b.method("void set_shuffle(bool) property", NX_OBJ_LAST(setPlaylistShuffle), "Each next any but the last, or in order.");
            b.method("bool get_loop() const property", NX_OBJ_LAST(playlistLoop), "Whether it goes round again after the last; true to begin with.");
            b.method("void set_loop(bool) property", NX_OBJ_LAST(setPlaylistLoop), "Round again after the last, or stop.");
            b.method("float get_crossfade() const property", NX_OBJ_LAST(playlistCrossfade), "Seconds each track overlaps the next; 2 to begin with.");
            b.method("void set_crossfade(float) property", NX_OBJ_LAST(setPlaylistCrossfade), "Seconds each track overlaps the next; 0 for one straight after another.");
            b.method("float get_volume() const property", NX_METHOD(Playlist, volume), "How loud, 1 as it is.");
            b.method("void set_volume(float) property", NX_METHOD(Playlist, setVolume), "Louder or softer, gradually.");
            b.method("bool get_paused() const property", NX_METHOD(Playlist, paused), "Whether it is held where it is.");
            b.method("void set_paused(bool) property", NX_METHOD(Playlist, setPaused), "Holds it where it is, or lets it go on.");
            b.method("float get_position() const property", NX_METHOD(Playlist, position), "Seconds into the track playing.");
            b.method("float get_seconds() const property", NX_METHOD(Playlist, seconds), "How long the track playing is; 0 if that isn't known.");

            b.section("Audio", "Volumes, and what is being heard. A screen's sounds pause while it is covered and stop when it closes.");
            b.names("Audio");
            b.function("array<string>@ devices()", NX_FN(audioDevices), "What there is to play on, by name: speakers, headphones, a monitor's own. On Windows, Linux and macOS.");
            b.function("string get_device() property", NX_FN(audioDevice), "The one chosen: empty for the system's own.");
            b.function("void set_device(const string &in) property", NX_FN(audioSetDevice), "Plays on that one from now: empty for the system's own. The engine doesn't remember it: a game that lets the player choose keeps the choice itself.");
            b.function("void setVolume(Bus bus, float volume)", NX_FN(setBus), "0 to 1.");
            b.function("Voice get_kept() property", NX_FN(audioKept), "The voice kept playing across screens, by Voice.keep(): nothing if there is none, or it has ended. So that a title screen come back to doesn't start its music again.");
            b.function("float volume(Bus bus)", NX_FN(getBus), "0 to 1.");
            b.function("void set_masterVolume(float) property", NX_FN(setMaster), "Everything, 0 to 1.");
            b.function("float get_masterVolume() property", NX_FN(getMaster), "0 to 1.");
            b.function("void lowPass(Bus bus, float hertz, float seconds = 0)", NX_FN(audioLowPass), "Takes away what is higher than so many hertz, as if heard under water or through a wall: 600 is muffled, 20000 is everything again. Glides there over so many seconds.");
            b.function("void highPass(Bus bus, float hertz, float seconds = 0)", NX_FN(audioHighPass), "Takes away what is lower, as a small radio or a telephone does: 1000 is thin, 0 is everything again.");
            b.function("void reverb(Bus bus, float amount, float room = 0.6f, float seconds = 0)", NX_FN(audioReverb), "A room's echoes: amount 0 to 1, how much is heard; room 0 to 1, from a small, dead one to a hall or a cave. 0 for none.");
            b.function("void echo(Bus bus, float amount, float delay = 0.3f, float feedback = 0.4f, float seconds = 0)", NX_FN(audioEcho), "Each sound again, after so many seconds (up to 0.75), and again, quieter each time by feedback (0 to 0.9). 0 for none.");
            b.function("void bandPass(Bus bus, float hertz, float octaves = 1, float seconds = 0)", NX_FN(audioBandPass), "Only what is near so many hertz, so many octaves wide: a radio, a voice through a pipe. lowPass(20000) and highPass(0) take it away.");
            b.function("void distortion(Bus bus, float amount, float seconds = 0)", NX_FN(audioDistortion), "Driven too hard, as an amplifier pushed past what it can: amount 0 to 1, from none to fuzz. Glides there over so many seconds.");
            b.function("void chorus(Bus bus, float amount, float rate = 1.5f, float seconds = 0)", NX_FN(audioChorus), "A copy a little behind, swaying in time, so that one sounds like several: amount 0 to 1, rate in sways a second.");
            b.function("void flanger(Bus bus, float amount, float rate = 0.25f, float feedback = 0.5f, float seconds = 0)", NX_FN(audioFlanger), "A copy very close behind, sweeping, fed back by feedback (0 to 0.9): the whoosh of a jet, or a robot's voice.");
            b.function("void compressor(Bus bus, float threshold = -18, float ratio = 4)", NX_FN(audioCompressor), "Presses down what is louder than threshold decibels below full by ratio (1 to 20): quick to press, slow to let go, so loud and soft come closer. 0 for none.");
            b.function("void equalizer(Bus bus, float low, float mid, float high, float seconds = 0)", NX_FN(audioEqualizer), "Turns the lows (about 250 Hz), middle (1000 Hz) and highs (4000 Hz) up or down, in decibels from -24 to 24: 0, 0, 0 is as it is.");
            b.function("void clearEffects(float seconds = 0)", NX_FN(audioClearEffects), "Every bus back to none. A screen starts with none, and they go when it closes.");
            b.function("float get_level() property", NX_FN(audioLevel), "How loud it has been lately, 0 to 1.");
            b.function("float spectrum(uint band)", NX_FN(audioSpectrum), "How strong one of 32 bands is, low to high, 0 to 1.");
            b.function("float wave(uint index)", NX_FN(audioWave), "One of the last 512 samples heard, -1 to 1.");
            b.function("uint get_voices() property", NX_FN(audioVoices), "How many are playing.");
            b.function("uint get_voiceLimit() property", NX_FN(audioVoiceLimit), "How many can.");
            b.function("string get_output() property", NX_FN(audioOutput), "What is playing it.");
            b.names("");
        }

        void bindCoroutines(Binder& b)
        {
            b.funcdef("void Coroutine()", "A function that can wait. It may be a method: `Coroutine(this.intro)`.");
            b.section("Coroutines", "Functions that run over many frames. They belong to their screen, pause with it and end with it.");
            b.function("void start(Coroutine@ function)", NX_FN(coStart), "Runs it from the next update, alongside everything else.");
            b.function("void wait(float seconds)", NX_FN(coWait), "Inside a coroutine: carries on after a time.");
            b.function("void nextUpdate()", NX_FN(coNext), "Inside a coroutine: carries on at the next update.");
            b.function("uint coroutines()", NX_FN(coCount), "How many are running.");
        }

        void bindSave(Binder& b)
        {
            b.section("Save", "Text that is kept between runs, by name.");
            b.names("Save");
            b.function("void set(const string &in key, const string &in value)", NX_FN(saveSet), "Keeps something.");
            b.function("string get(const string &in key, const string &in otherwise = \"\")", NX_FN(saveGet), "What was kept, or otherwise.");
            b.function("void remove(const string &in key)", NX_FN(saveRemove), "Forgets it.");
            b.names("");
        }

        void bindScreens(Binder& b)
        {
            b.interfaceType("Screen", "One place in the app. A screen's main.as has a class that implements this; it may have any of these methods.");
            b.callback("void onEnter()", "Called once, when it opens and everything it asked for has loaded.");
            b.callback("void update(float dt)", "Called 60 times a second. dt is in seconds.");
            b.callback("void draw(Canvas@ canvas)", "Called to draw each frame.");
            b.callback("void onSuspend()", "Called when another screen opens on top.");
            b.callback("void onResume()", "Called when that one closes again.");
            b.callback("void onExit()", "Called once, before it closes.");
            b.callback("void onResize(uint width, uint height)", "Called before an update when what is drawn has changed size, in pixels: the window was resized, or went full-screen.");
            b.callback("void onPad(uint pad, bool connected)", "Called when a gamepad is plugged in or taken out, and for each that is there when the app starts: a time to pause, or to ask who is playing.");
            b.callback("void onFocus(bool focused)", "Called when the window is gone to or left for another: a time to pause.");
            b.callback("void onSleep()", "Called when the system is about to put the game to sleep, as UWP and the Xbox One do when it is left: write what must be kept now. The engine writes its settings and saves after it.");
            b.callback("void onWake()", "Called when the system wakes the game again, after onSleep. Time has passed meanwhile: what was connected may not be.");
            b.callback("void onKey(const string &in key, bool down)", "Called when a key goes down or up, by its name as Input::key() takes it. Not down while someone is typing in a field.");
            b.callback("void onText(const string &in text)", "Called with what was typed since the last update, as UTF-8, after the keyboard's layout and Shift: for a field of the screen's own. Backspace and Enter are keys, not text.");
            b.callback("bool onQuit()", "Called when the player closes the window: true keeps it open, as to ask first whether to save. App::quit() then closes it.");
            b.callback("void onEvent(const string &in name, const string &in value)", "Called before the next update with each event Screens::post() posted, in order.");

            b.section("Screens", "Moving between screens. Changes happen after the current update.");
            b.names("Screens");
            b.function("void push(const string &in id)", NX_FN(screensPush), "Opens a screen on top of this one.");
            b.function("void pop()", NX_FN(screensPop), "Closes this screen and returns to the one below.");
            b.function("void replace(const string &in id)", NX_FN(screensReplace), "Closes this screen and opens another in its place.");
            b.function("void home()", NX_FN(screensHome), "Closes everything above the first screen.");
            b.function("uint get_count() property", NX_FN(screensCount), "How many screens can be opened.");
            b.function("string id(uint index)", NX_FN(screensId), "The name to pass to push().");
            b.function("string title(uint index)", NX_FN(screensTitle), "From its screen.json.");
            b.function("string description(uint index)", NX_FN(screensDescription), "From its screen.json.");
            b.function("string category(uint index)", NX_FN(screensCategory), "From its screen.json.");
            b.function("string needs(uint index)", NX_FN(screensNeeds), "From its screen.json: what it is made to show off, which some machines lack, such as \"rays\". Empty if nothing.");
            b.function("void post(const string &in name, const string &in value = \"\")", NX_FN(screensPost), "An event of the script's own, for the screen on top's onEvent() before its next update. Up to 256 wait.");
            b.names("");
        }

        void bindApp(Binder& b)
        {
            b.section("App", "The machine and how it is doing.");
            b.names("App");
            b.function("float get_time() property", NX_FN(appTime), "Seconds since the app started.");
            b.function("double get_now() property", NX_FN(appNow), "Seconds from some moment, to a millionth or so: for timing how long something takes. Unlike `time`, it goes on during a frame.");
            b.function("float get_fps() property", NX_FN(appFps), "Frames a second, averaged.");
            b.function("bool quit()", NX_FN(appQuit), "Closes the app after this update, without asking onQuit(). On a console it goes back to the dashboard, as the menu's Quit does. False where it can't.");
            b.function("Pixels@ screenshot()", NX_FN(takeScreenshot), "The last frame shown, as pixels to look at, draw or save: from update(), not draw(). Null where the GPU can't read it back (the Xbox 360).");
            b.function("uint get_draws() property", NX_FN(appDraws), "Draw calls in the last frame.");
            b.function("string get_version() property", NX_FN(appVersion), "The engine's version, as 1.0.2.");
            b.function("string get_commit() property", NX_FN(appCommit), "The commit it was built from, short, where that is known (in a release); otherwise empty.");
            b.function("string get_platform() property", NX_FN(appPlatform), "What it is running on.");
            b.function("string get_gpu() property", NX_FN(appGpu), "What is drawing: d3d11, d3d12, vulkan, metal, opengl, d3d9 or d3d8.");
            b.function("void set_gpu(const string &in) property", NX_FN(appSetGpu), "Chooses the GPU to draw with from the next start, one of `gpus`, or \"\" for the best: kept with the engine's settings, as the player's choice. `--gpu` on the command line goes over it.");
            b.function("array<string>@ get_gpus() property", NX_FN(appGpus), "The GPUs this build can draw with, the best first.");
            b.function("string get_gpuChosen() property", NX_FN(appGpuChosen), "The one chosen for the next start, or \"\" for the best.");
            b.function("uint get_memoryKilobytes() property", NX_FN(appMemoryKilobytes), "Memory the engine has allocated, not counting video memory.");
            b.function("uint get_scriptKilobytes() property", NX_FN(appScriptKilobytes), "How much of that is scripts.");
            b.function("uint get_freeKilobytes() property", NX_FN(appFreeKilobytes), "Memory the machine has left.");

            b.function("bool get_development() property", NX_FN(appDevelopment), "Whether changed scripts and pictures are reloaded as they are saved, and Assets::write writes to the media: started with --dev, or with a folder called dev beside the title on a console, or turned on here.");
            b.function("void set_development(bool) property", NX_FN(appSetDevelopment), "Turns it on or off, as a title may for its own reasons, such as a hidden menu.");
            b.function("bool debugger(uint port = 4711, bool otherMachines = true)", NX_FN(appDebugger), "Lets a script debugger connect, as --debug does: from other machines too unless told not to, as a console needs. True if it is listening, already or now.");
            b.function("bool get_debugging() property", NX_FN(appDebugging), "Whether a debugger is connected.");
            b.function("uint get_reloads() property", NX_FN(appReloads), "How many times a script or image has been reloaded because its file changed.");

            b.names("");
            b.section("Vec2", "A place or a direction, across and down. Vec3 is the same with z.");
            b.callback("Vec2()", "Zero.");
            b.callback("Vec2(float x, float y)", "From its parts.");
            b.callback("float x", "Across.");
            b.callback("float y", "Down.");
            b.callback("Vec2 + Vec2, Vec2 - Vec2, -Vec2", "Added, taken away, turned round. += and -= too.");
            b.callback("Vec2 * float, Vec2 / float", "Longer or shorter. *= too.");
            b.callback("float dot(const Vec2 &in other) const", "How far one goes along the other.");
            b.callback("float cross(const Vec2 &in other) const", "Above 0 if the other turns clockwise from this one, on a screen whose y goes down; 0 if they are in line.");
            b.callback("float length() const", "How long it is.");
            b.callback("Vec2 normalized() const", "The same direction, 1 long; zero stays zero.");
            b.callback("float distance(const Vec2 &in other) const", "How far apart two places are.");
            b.callback("float angle() const", "Its direction in degrees: 0 is right, 90 down.");
            b.callback("Vec2 rotated(float degrees) const", "Turned clockwise on the screen.");
            b.callback("Vec2 perpendicular() const", "Turned a quarter clockwise on the screen: across a line, for its normal.");
            b.callback("Vec2 lerp(const Vec2 &in to, float t) const", "From this to another as t goes from 0 to 1.");
            b.callback("Vec2 moveTowards(const Vec2 &in to, float most) const", "Nearer another by at most so far, and no further than it: a step each update.");
            b.callback("Vec2 reflect(const Vec2 &in normal) const", "Bounced off a surface facing along a normal, 1 long.");
            b.callback("Vec2 min(const Vec2 &in other) const", "The smaller of each part; max the larger.");
            b.callback("Vec2 max(const Vec2 &in other) const", "The larger of each part.");
            b.callback("float lengthSquared() const", "Its length times itself: quicker, for comparing.");
            b.section("Vec3", "A place or a direction in space: x right, y up, z towards you, in metres.");
            b.callback("Vec3()", "Zero.");
            b.callback("Vec3(float x, float y, float z)", "From its parts.");
            b.callback("Vec3 + Vec3, Vec3 - Vec3, -Vec3, Vec3 * float, Vec3 / float", "As for Vec2.");
            b.callback("float dot(const Vec3 &in other) const", "How far one goes along the other.");
            b.callback("Vec3 cross(const Vec3 &in other) const", "The direction across both.");
            b.callback("float length() const", "How long it is.");
            b.callback("Vec3 normalized() const", "The same direction, 1 long.");
            b.callback("float distance(const Vec3 &in other) const", "How far apart two places are.");
            b.callback("Vec3 lerp(const Vec3 &in to, float t) const", "From this to another as t goes from 0 to 1.");
            b.callback("Vec3 moveTowards(const Vec3 &in to, float most) const", "Nearer another by at most so far, and no further than it.");
            b.callback("Vec3 reflect(const Vec3 &in normal) const", "Bounced off a surface facing along a normal, 1 long.");
            b.callback("Vec3 min(const Vec3 &in other) const", "The smaller of each part.");
            b.callback("Vec3 max(const Vec3 &in other) const", "The larger of each part.");
            b.callback("float lengthSquared() const", "Its length times itself.");
            b.callback("float angleTo(const Vec3 &in other) const", "The angle between two directions, in degrees, 0 to 180.");
            b.callback("Vec3 rotated(const Vec3 &in axis, float degrees) const", "Turned about an axis.");
            b.section("Quat", "A turn in space, as an entity's orientation is: put together with *, and smoothly between two with slerp, without the troubles of angles. Its parts are best left alone.");
            b.callback("Quat()", "No turn at all.");
            b.callback("Quat(const Vec3 &in axis, float degrees)", "A turn about an axis.");
            b.callback("Quat(const Vec3 &in angles)", "From degrees tipped, turned and rolled, as Entity.angles.");
            b.callback("Quat(float x, float y, float z, float w)", "From its parts.");
            b.callback("float x, y, z, w", "Its parts.");
            b.callback("Quat * Quat", "One turn and then the other within it: a * b turns by b first, as an entity's own axes see it.");
            b.callback("Quat * Vec3", "A direction or a place, turned.");
            b.callback("Quat inverse() const", "The turn that undoes it.");
            b.callback("Quat normalized() const", "Made whole again, after much putting together.");
            b.callback("Quat slerp(const Quat &in to, float t) const", "The turn between this and another, as t goes from 0 to 1, the short way round.");
            b.callback("Vec3 angles() const", "As degrees tipped, turned and rolled.");
            b.callback("Vec3 forward() const", "Which way z goes when turned: where an entity turned so faces.");
            b.callback("Vec3 up() const", "Which way y goes.");
            b.callback("Vec3 right() const", "Which way x goes.");
            b.callback("float angleTo(const Quat &in other) const", "How far apart two turns are, in degrees.");
            b.section("Maths", "As well as AngelScript's own `sin`, `cos`, `sqrt` and so on, in radians.");
            b.function("float random()", NX_FN(randomUnit), "From 0 up to 1.");
            b.function("float random(float low, float high)", NX_FN(randomRange), "Between two numbers.");
            b.function("int randomInt(int low, int high)", NX_FN(randomInt), "A whole number from low to high, including both.");
#if NX_SCRIPT_MATHS
            // Written in the prelude (kScriptMaths), so only described here.
            b.callback("float lerp(float a, float b, float t)", "From a to b as t goes from 0 to 1.");
            b.callback("float inverseLerp(float a, float b, float value)", "How far along from a to b a value is: 0 at a, 1 at b.");
            b.callback("float remap(float value, float fromLow, float fromHigh, float toLow, float toHigh)", "A value in one range, as it would be in another.");
#else
            b.function("float lerp(float a, float b, float t)", NX_FN(lerp), "From a to b as t goes from 0 to 1.");
            b.function("float inverseLerp(float a, float b, float value)", NX_FN(inverseLerp), "How far along from a to b a value is: 0 at a, 1 at b.");
            b.function("float remap(float value, float fromLow, float fromHigh, float toLow, float toHigh)", NX_FN(remap), "A value in one range, as it would be in another.");
#endif
            b.function("float wrap(float value, float low, float high)", NX_FN(wrapValue), "Kept within low and high by going round: an angle, or a place on a world that wraps.");
#if NX_SCRIPT_MATHS
            b.callback("float moveTowards(float from, float to, float most)", "Nearer to by at most so far, and no further.");
#else
            b.function("float moveTowards(float from, float to, float most)", NX_FN(towards), "Nearer to by at most so far, and no further.");
#endif
            b.function("float deltaAngle(float from, float to)", NX_FN(deltaAngle), "The shortest turn from one angle to another, in degrees: -180 to 180.");
            b.function("Quat lookRotation(const Vec3 &in forward, const Vec3 &in up = Vec3(0, 1, 0))", NX_FN(scriptLookRotation), "The turn that faces along a direction, its top towards up.");
            b.function("float clamp(float value, float low, float high)", NX_FN(clampFloat), "Kept within limits.");
            b.function("float min(float a, float b)", NX_FN(leastOf), "The smaller of two.");
            b.function("float max(float a, float b)", NX_FN(mostOf), "The larger of two.");
            b.function("float smooth(float t)", NX_FN(smooth), "0 to 1, starting and ending gently.");
            b.function("float bounce(float t)", NX_FN(bounce), "0 to 1, bouncing as it lands.");

            b.enumType("Ease", "Ways of getting from one value to another.");
            b.enumValue("EaseLinear", static_cast<int>(Ease::Linear), "Steadily.");
            b.enumValue("EaseSmooth", static_cast<int>(Ease::Smooth), "Starting and ending gently.");
            b.enumValue("EaseIn", static_cast<int>(Ease::In), "Starting gently.");
            b.enumValue("EaseOut", static_cast<int>(Ease::Out), "Ending gently.");
            b.enumValue("EaseBounce", static_cast<int>(Ease::Bounce), "Bouncing as it lands.");
            b.enumValue("EaseOvershoot", static_cast<int>(Ease::Overshoot), "Going past and coming back.");
            b.enumValue("EaseElastic", static_cast<int>(Ease::Elastic), "Springing.");
            b.valueType("Tween", sizeof(Tween), asOBJ_POD | asGetTypeTraits<Tween>(), "A number that moves by itself. There is nothing to update: just read its value.");
            b.constructor("void f()", NX_OBJ_LAST(makeTween), "Resting at 0.");
            b.constructor("void f(float value)", NX_OBJ_LAST(makeTweenAt), "Resting at a value.");
            b.constructor("void f(float from, float to, float seconds, Ease ease = EaseSmooth)", NX_OBJ_LAST(makeTweenFull), "Moving, from now.");
            b.method("float get_value() const property", NX_METHOD(Tween, value), "Where it is now.");
            b.method("bool get_done() const property", NX_METHOD(Tween, done), "Whether it has arrived.");
            b.method("void go(float to, float seconds, Ease ease = EaseSmooth)", NX_METHOD(Tween, go), "Moves somewhere else, from wherever it is.");
            b.function("float ease(Ease ease, float t)", NX_FN(ease), "The same curves, for your own use.");
        }
    }

    namespace
    {
        // The window is the engine's to remember, on a computer, as a program's is.
        bool hasWindow(const Services& s)
        {
            const char* name = s.platform->name();
            return strcmp(name, "Windows") == 0 || strcmp(name, "Linux") == 0 || strcmp(name, "macOS") == 0;
        }
    }

    void resetSettings(Services& s)
    {
        static const char* const kKeys[] = { "gpu", "volume", "bindings", "stickPointer", "rumble", "window.size", "window.place", "window.maximised",
                                             "window.fullscreen", "window.vsync" };
        for (const char* key : kKeys)
        {
            s.save->remove(key);
        }
        s.save->flush();
        NX_INFO("the engine's settings are back to how they start");
    }

    void loadSettings(Services& s, bool window)
    {
        s.input->loadBindings(s.save->get("bindings", ""));
        s.audio->setMasterVolume(static_cast<float>(atof(s.save->get("volume", "1"))));
        s.input->setStickPointer(strcmp(s.save->get("stickPointer", "0"), "1") == 0);
        s.input->setRumbleOn(strcmp(s.save->get("rumble", "1"), "1") == 0);
        s.input->touchPad().setSize(static_cast<float>(atof(s.save->get("touchPad.size", "1"))));
        s.input->touchPad().setOpacity(static_cast<float>(atof(s.save->get("touchPad.opacity", "1"))));
        s.input->touchPad().setClicks(strcmp(s.save->get("touchPad.clicks", "1"), "1") == 0);
        if (window && hasWindow(s))
        {
            // As it was left: its size and place while it was neither maximised nor full-screen, then those.
            unsigned w = 0, h = 0;
            int x = 0, y = 0;
            if (sscanf(s.save->get("window.size", ""), "%u %u", &w, &h) == 2 && w >= 160 && h >= 120 && w <= 16384 && h <= 16384)
            {
                s.platform->setWindowSize(w, h);
            }
            if (sscanf(s.save->get("window.place", ""), "%d %d", &x, &y) == 2 && s.platform->onScreen(x, y, w ? w : 640, h ? h : 480))
            {
                s.platform->setWindowPlace(x, y);
            }
            if (strcmp(s.save->get("window.maximised", "0"), "1") == 0)
            {
                s.platform->setMaximised(true);
            }
            if (strcmp(s.save->get("window.fullscreen", "0"), "1") == 0)
            {
                s.platform->setFullscreen(true);
            }
            const bool waits = strcmp(s.save->get("window.vsync", "1"), "1") == 0;
            setWindowWaits(waits);
            s.device->setWait(waits);
        }
        for (u32 i = 0; i < static_cast<u32>(Bus::Count); i++)
        {
            char key[16];
            snprintf(key, sizeof(key), "volume%u", static_cast<unsigned>(i));
            s.audio->setBusVolume(static_cast<Bus>(i), static_cast<float>(atof(s.save->get(key, "1"))));
        }
        // Every setting in the file from the first run, each as it is (as it starts, where it wasn't there), so that a
        // player can change them by hand: see "The engine's settings" in the Guide. Not in a run to repeat, which keeps
        // nothing.
        if (strcmp(s.save->get("gpu", "?"), "?") == 0)
        {
            s.save->set("gpu", "");
        }
        saveSettings(s, window, true);
        s.save->flush();
    }

    void saveSettings(Services& s, bool window, bool missing)
    {
        // Each as it is now; or only those not in the file yet.
        const auto put = [&](const char* key, const char* value)
        {
            if (!missing || strcmp(s.save->get(key, "?"), "?") == 0)
            {
                s.save->set(key, value);
            }
        };
        const auto volume = [&](const char* key, float value)
        {
            char text[16];
            snprintf(text, sizeof(text), "%.2f", static_cast<double>(value));
            put(key, text);
        };
        put("bindings", s.input->saveBindings().c_str());
        put("stickPointer", s.input->stickPointer() ? "1" : "0");
        put("rumble", s.input->rumbleOn() ? "1" : "0");
        volume("touchPad.size", s.input->touchPad().size());
        volume("touchPad.opacity", s.input->touchPad().opacity());
        put("touchPad.clicks", s.input->touchPad().clicks() ? "1" : "0");
        if (window && hasWindow(s))
        {
            const bool full = s.platform->fullscreen(), big = s.platform->maximised();
            int x = 0, y = 0;
            u32 w = 0, h = 0;
            s.device->size(w, h);
            char text[48];
            if (!full && !big && w && h && s.platform->windowPlace(x, y))
            {
                snprintf(text, sizeof(text), "%u %u", static_cast<unsigned>(w), static_cast<unsigned>(h));
                put("window.size", text);
                snprintf(text, sizeof(text), "%d %d", x, y);
                put("window.place", text);
            }
            put("window.maximised", big ? "1" : "0");
            put("window.fullscreen", full ? "1" : "0");
            put("window.vsync", windowWaits() ? "1" : "0");
        }
        volume("volume", s.audio->masterVolume());
        for (u32 i = 0; i < static_cast<u32>(Bus::Count); i++)
        {
            char key[16];
            snprintf(key, sizeof(key), "volume%u", static_cast<unsigned>(i));
            volume(key, s.audio->busVolume(static_cast<Bus>(i)));
        }
    }

    void bindColorType(Binder& binder) { bindColor(binder); }

    void forgetDrawingEffects()
    {
        releaseDrawingEffects();
        g_drawingHeldAt = -1;
    }

    bool bindEngine(Binder& binder, Services& s)
    {
        s.host->engine()->SetUserData(&s);
        bindColor(binder);
        bindAssets(binder);
        bindCanvas(binder);
        bindInput(binder);
        bindAudio(binder);
        bindCoroutines(binder);
        bindSave(binder);
        bindJson(binder);
        bindData(binder);
        bindThreads(binder);
        bindPath(binder);
        bindScene(binder);
        bindSpace(binder);
        bindUi(binder);
        bindNet(binder);
        bindXbox(binder);
        bindMachines(binder);
        binder.reopen("Entity");
        binder.method("Voice sound(Sound@+ sound, float volume = 1, float range = 30, bool loop = true)", NX_OBJ_LAST(entitySound), "Plays a sound from it, wherever it goes, until it is destroyed.");
#if NX_SCRIPT_MATHS
        static const std::string prelude = std::string(behaviourPrelude()) + kScriptMaths;
        s.host->setPrelude(prelude.c_str());
#else
        s.host->setPrelude(behaviourPrelude());
#endif
        s.entityArray = s.host->hold("array<Entity@>");
        s.host->hold("array<Widget@>");
        bindScreens(binder);
        bindApp(binder);
        return binder.ok();
    }
}
