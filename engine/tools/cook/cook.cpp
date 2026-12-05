// Prepares media for a platform, on the machine that builds the game: a folder of it, or one file.
//
// Images become compressed textures, sounds become ADPCM, Ogg or WAV (MP3 and FLAC always, as the engine plays
// neither) and models of every kind become .glb, under the same names, so scripts don't change. Whatever wouldn't get smaller is copied. Only files that have changed
// are done again, and files whose originals are gone are removed.
#include "assets/decode.h"
#include "assets/import.h"
#include "assets/model.h"
#include "audio/decoder.h"
#include "base/json_value.h"
#include "base/log.h"
#include "base/memory.h"
#include "base/version.h"
#include "formats/formats.h"

#include "third_party/stb/stb_dxt.h"
#include "tools/cook/third_party.h"
#include "tools/cook/wav.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <stdio.h>
#include <string.h>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;
using namespace nx;

namespace
{
    // Goes up when the output changes, so everything is done again.
    constexpr u32 kVersion = 3;
    // Compression suits photographs and large art. Small images cost little and show every flaw.
    constexpr u32 kSmallestCompressed = 64 * 64;
    // Longer sounds are Ogg: music is smaller as Ogg than as ADPCM.
    constexpr u32 kLongestAdpcmBytes = 512 * 1024;
    // Vorbis's quality, 0 to 1: about 160 kilobits a second for stereo, which few can tell from the original.
    constexpr float kOggQuality = 0.5f;

    using Bytes = std::vector<u8>;

    struct Totals
    {
        u32 done = 0, copied = 0, kept = 0, removed = 0, failed = 0;
        u64 before = 0, after = 0;
    };

    bool readAll(const fs::path& path, Bytes& out)
    {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file)
        {
            return false;
        }
        out.resize(static_cast<size_t>(file.tellg()));
        file.seekg(0);
        return out.empty() || static_cast<bool>(file.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size())));
    }

    void put16(Bytes& out, u32 value)
    {
        out.push_back(static_cast<u8>(value));
        out.push_back(static_cast<u8>(value >> 8));
    }

    // Room for a header at the end of out, for formats.h's writers to fill.
    u8* grow(Bytes& out, size_t bytes)
    {
        out.resize(out.size() + bytes);
        return out.data() + out.size() - bytes;
    }

    u32 powerOfTwo(u32 value)
    {
        u32 p = 4;
        while (p < value)
        {
            p *= 2;
        }
        return p;
    }

    bool isImage(const std::string& extension)
    {
        return extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".tga" || extension == ".bmp" || extension == ".gif";
    }

    bool isSound(const std::string& extension)
    {
        return extension == ".wav" || extension == ".ogg" || extension == ".mp3" || extension == ".flac";
    }

    // Made no more than so many pixels a side, its shape kept: each new pixel the average of those it covers.
    u8* shrink(u8* pixels, u32& width, u32& height, u32 most)
    {
        const double scale = static_cast<double>(most) / static_cast<double>(width > height ? width : height);
        const u32 w = static_cast<u32>(width * scale + 0.5) < 1 ? 1 : static_cast<u32>(width * scale + 0.5);
        const u32 h = static_cast<u32>(height * scale + 0.5) < 1 ? 1 : static_cast<u32>(height * scale + 0.5);
        u8* out = static_cast<u8*>(memAlloc(static_cast<size_t>(w) * h * 4, MemTag::General));
        if (out == nullptr)
        {
            freeImage(pixels);
            return nullptr;
        }
        for (u32 y = 0; y < h; y++)
        {
            const u32 y0 = static_cast<u32>(static_cast<u64>(y) * height / h), y1 = static_cast<u32>(static_cast<u64>(y + 1) * height / h);
            for (u32 x = 0; x < w; x++)
            {
                const u32 x0 = static_cast<u32>(static_cast<u64>(x) * width / w), x1 = static_cast<u32>(static_cast<u64>(x + 1) * width / w);
                u64 sum[4] = {}, count = 0;
                for (u32 sy = y0; sy < (y1 > y0 ? y1 : y0 + 1); sy++)
                {
                    for (u32 sx = x0; sx < (x1 > x0 ? x1 : x0 + 1); sx++)
                    {
                        const u8* from = pixels + (static_cast<size_t>(sy) * width + sx) * 4;
                        for (u32 c = 0; c < 4; c++) sum[c] += from[c];
                        count++;
                    }
                }
                for (u32 c = 0; c < 4; c++) out[(static_cast<size_t>(y) * w + x) * 4 + c] = static_cast<u8>((sum[c] + count / 2) / count);
            }
        }
        freeImage(pixels);
        width = w;
        height = h;
        return out;
    }

    // False if the file is broken. Leaves out empty if it is better copied. Made no more than `most` a side first, if
    // it is more and that is said; kept as a PNG rather than compressed, if that is said.
    bool cookImage(const Bytes& in, bool powersOfTwo, Bytes& out, u32 most = 0, bool compress = true)
    {
        u32 width = 0, height = 0;
        const bool known = imageSize(in.data(), in.size(), width, height);
        const bool fits = known && (gpu::validTextureSize(width, height) || (most && width <= 16384 && height <= 16384));
        u8* pixels = fits ? decodeImage(in.data(), in.size(), width, height) : nullptr;
        if (pixels == nullptr)
        {
            return false;
        }
        const bool smaller = most && (width > most || height > most);
        Bytes shrunk;   // as a PNG, made smaller: what is written if it isn't compressed
        if (smaller)
        {
            u8* made = shrink(pixels, width, height, most);
            if (made == nullptr)
            {
                return false;
            }
            // Kept by the same freeing as a decoded picture's.
            size_t size = 0;
            u8* png = encodePng(made, width, height, size);
            memFree(made);
            if (png == nullptr)
            {
                return false;
            }
            pixels = decodeImage(png, size, width, height);
            shrunk.assign(png, png + size);
            freeImage(png);
            if (pixels == nullptr)
            {
                return false;
            }
        }
        if (!compress)
        {
            freeImage(pixels);
            out = shrunk;
            return true;
        }
        bool solid = true;
        for (size_t i = 0; i < static_cast<size_t>(width) * height; i++)
        {
            solid = solid && pixels[i * 4 + 3] == 255;
        }
        const gpu::PixelFormat format = solid ? gpu::PixelFormat::Bc1 : gpu::PixelFormat::Bc3;
        const u32 fullWidth = powersOfTwo ? powerOfTwo(width) : (width + 3) / 4 * 4;
        const u32 fullHeight = powersOfTwo ? powerOfTwo(height) : (height + 3) / 4 * 4;
        const size_t compressed = gpu::pixelBytes(format, fullWidth, fullHeight);
        if (width * height >= kSmallestCompressed && gpu::validTextureSize(fullWidth, fullHeight) && compressed < static_cast<size_t>(width) * height * 4)
        {
            writeCookedTextureHeader(grow(out, kTextureHeader), width, height, fullWidth, fullHeight, format);
            for (u32 y = 0; y < fullHeight; y += 4)
            {
                for (u32 x = 0; x < fullWidth; x += 4)
                {
                    u8 block[16 * 4];
                    for (u32 i = 0; i < 16; i++)
                    {
                        // The padding repeats the edge, so filtering doesn't bring in anything else.
                        const u32 px = x + i % 4 < width ? x + i % 4 : width - 1;
                        const u32 py = y + i / 4 < height ? y + i / 4 : height - 1;
                        memcpy(block + static_cast<size_t>(i) * 4, pixels + (static_cast<size_t>(py) * width + px) * 4, 4);
                    }
                    u8 packed[16];
                    stb_compress_dxt_block(packed, block, solid ? 0 : 1, STB_DXT_HIGHQUAL);
                    out.insert(out.end(), packed, packed + (solid ? 8 : 16));
                }
            }
        }
        if (out.empty())
        {
            out = shrunk;   // too small to compress: made smaller, if it was, else as it is
        }
        freeImage(pixels);
        return true;
    }

    enum class SoundFormat : u8 { Best, Ogg, Wav, Adpcm };

    // Every frame of a sound, 16-bit, one or two channels: what the engine reads itself, or MP3 or FLAC. More channels
    // than two are mixed down to two.
    struct Samples
    {
        std::vector<i16> data;
        u32 channels = 0, rate = 0, frames = 0;
    };

    bool readSamples(const Bytes& in, const std::string& extension, Samples& out)
    {
        if (extension == ".mp3" || extension == ".flac")
        {
            unsigned channels = 0, rate = 0;
            unsigned long long frames = 0;
            short* s = extension == ".mp3" ? cook_mp3(in.data(), in.size(), &channels, &rate, &frames) : cook_flac(in.data(), in.size(), &channels, &rate, &frames);
            if (s == nullptr || channels == 0 || frames == 0 || frames > 0x7FFFFFFF || rate < 1000 || rate > 192000)
            {
                cook_free(s);
                return false;
            }
            out.channels = channels > 2 ? 2 : channels;
            out.rate = rate;
            out.frames = static_cast<u32>(frames);
            out.data.resize(static_cast<size_t>(frames) * out.channels);
            for (size_t f = 0; f < frames; f++)
            {
                if (channels <= 2)
                {
                    memcpy(&out.data[f * channels], s + f * channels, channels * sizeof(i16));
                    continue;
                }
                // Even channels to the left, odd to the right.
                int sum[2] = {}, count[2] = {};
                for (u32 c = 0; c < channels; c++)
                {
                    sum[c & 1] += s[f * channels + c];
                    count[c & 1]++;
                }
                out.data[f * 2] = static_cast<i16>(sum[0] / count[0]);
                out.data[f * 2 + 1] = static_cast<i16>(sum[1] / count[1]);
            }
            cook_free(s);
            return true;
        }
        SoundData* sound = loadSound(in.data(), in.size());
        if (sound == nullptr)
        {
            return false;
        }
        u32 frames = 0;
        i16* samples = decodeAll(*sound, frames);
        out.channels = sound->channels;
        out.rate = sound->rate;
        freeSound(sound);
        if (samples == nullptr || frames == 0)
        {
            memFree(samples);
            return false;
        }
        out.frames = frames;
        out.data.assign(samples, samples + static_cast<size_t>(frames) * out.channels);
        memFree(samples);
        return true;
    }

    void writeAdpcm(const Samples& s, Bytes& out)
    {
        writeAdpcmHeader(grow(out, kAdpcmHeader), s.rate, s.frames, s.channels);
        int steps[2] = {};
        for (u32 at = 0; at < s.frames; at += kAdpcmFrames)
        {
            u8 block[kAdpcmChannelBytes * 2];
            adpcmEncodeBlock(s.data.data() + static_cast<size_t>(at) * s.channels, s.frames - at < kAdpcmFrames ? s.frames - at : kAdpcmFrames, s.channels, steps, block);
            out.insert(out.end(), block, block + adpcmBlockBytes(s.channels));
        }
    }

    void writeWav(const Samples& s, Bytes& out)
    {
        const std::string header = wavHeader(s.channels, s.rate, s.frames);
        out.insert(out.end(), header.begin(), header.end());
        for (const i16 v : s.data)
        {
            put16(out, static_cast<u16>(v));
        }
    }

    bool writeOgg(const Samples& s, Bytes& out)
    {
        size_t size = 0;
        unsigned char* ogg = cook_ogg(s.data.data(), s.frames, s.channels, s.rate, kOggQuality, &size);
        if (ogg == nullptr)
        {
            return false;
        }
        out.assign(ogg, ogg + size);
        cook_free(ogg);
        return true;
    }

    // Leaves out empty if it is best copied as it is. Best: short sounds ADPCM, which costs far less to play than Ogg and
    // is worth a little more memory; long ones as they are, or Ogg where the engine can't play them as they are.
    bool cookSound(const Bytes& in, const std::string& extension, SoundFormat format, Bytes& out)
    {
        Samples s;
        if (!readSamples(in, extension, s))
        {
            return false;
        }
        const bool playable = extension == ".wav" || extension == ".ogg";
        const bool isOgg = in.size() >= 4 && memcmp(in.data(), "OggS", 4) == 0, isWav = in.size() >= 4 && memcmp(in.data(), "RIFF", 4) == 0;
        if ((format == SoundFormat::Ogg && isOgg) || (format == SoundFormat::Wav && isWav))
        {
            return true;   // already that
        }
        if (format == SoundFormat::Best)
        {
            const size_t blocks = (s.frames + kAdpcmFrames - 1) / kAdpcmFrames;
            const size_t size = kAdpcmHeader + blocks * adpcmBlockBytes(s.channels);
            const bool compressed = extension != ".wav";
            if (size < in.size() || (compressed && size <= kLongestAdpcmBytes))
            {
                format = SoundFormat::Adpcm;
            }
            else if (playable)
            {
                return true;
            }
            else
            {
                format = SoundFormat::Ogg;
            }
        }
        if (format == SoundFormat::Adpcm)
        {
            writeAdpcm(s, out);
            return true;
        }
        if (format == SoundFormat::Wav)
        {
            writeWav(s, out);
            return true;
        }
        return writeOgg(s, out);
    }

    // What a sound of its own becomes named, as one file: its kind's own ending, where it has one.
    const char* soundEnding(SoundFormat format, const std::string& extension)
    {
        if (format == SoundFormat::Ogg || (format == SoundFormat::Best && (extension == ".mp3" || extension == ".flac")))
        {
            return ".ogg";
        }
        return format == SoundFormat::Wav || format == SoundFormat::Adpcm ? ".wav" : nullptr;
    }

    // Where a model's own files are, and, if asked, each one it asked for: a .bin, an .mtl, its pictures.
    struct Beside
    {
        fs::path folder;
        std::vector<std::string>* asked = nullptr;
    };

    // What it names is beside it, as it was, not as it is cooked.
    bool readBeside(const char* name, Bytes& out, void* user)
    {
        const Beside& beside = *static_cast<const Beside*>(user);
        if (beside.asked != nullptr)
        {
            // Asked for and not there is noted too: when it turns up, the model is made again.
            beside.asked->push_back(name);
        }
        return readAll(beside.folder / fs::path(name), out);
    }

    bool cookModel(const fs::path& source, const Bytes& in, Bytes& out, std::string& why, std::vector<std::string>* asked)
    {
        Beside beside{ source.parent_path(), asked };
        if (!importModel(source.filename().string().c_str(), in.data(), in.size(), readBeside, &beside, out, why))
        {
            return false;
        }
        // One that the engine would refuse is better known of now.
        ModelData* model = loadModel(out.data(), out.size(), "model");
        if (model == nullptr)
        {
            why = "the engine can't use it: up to 65536 vertices and 128 moving nodes";
            return false;
        }
        destroy(model);
        return true;
    }

    std::string lower(std::string text)
    {
        for (char& c : text)
        {
            c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }
        return text;
    }

    const char kHelp[] =
        "Prepares media for Nexgen: images, sounds and 3D models.\n"
        "\n"
        "  cook [options] <media folder> <new folder>    a folder, and all in it, under the same names\n"
        "  cook [options] <file> [<file or folder>]      one file; a model becomes a .glb\n"
        "  cook font ...                                 an SSFN font from TrueType, OpenType and SSFN fonts: cook font --help\n"
        "  cook new <template> <folder>                  a game to start from: cook new --help\n"
        "  cook sound \"<line>\" <out.wav>                 a sound from a line saying how it goes: cook sound --help\n"
        "  cook picture sheet|atlas|colours|scale|cut ...  pictures made ready for a game: cook picture --help\n"
        "  cook music render <song> <out.wav>            tracker music as the engine plays it: cook music --help\n"
        "  cook model info|face ...                      what a model has; a captured face added: cook model --help\n"
        "\n"
        "  -p, --platform NAME   desktop, or xboxog for the original Xbox (desktop if not said)\n"
        "  -s, --skip WHAT       leave images, sounds or models as they are; can be given again\n"
        "  -a, --sounds-as KIND  best (short ADPCM, long Ogg), ogg, wav or adpcm: what sounds become (best if not said)\n"
        "  -f, --force           do everything again, not only what changed\n"
        "  -n, --dry-run         say what would be done, and write nothing\n"
        "  -q, --quiet           only errors and the last line\n"
        "  -j, --json            a line of JSON for each file, for other programs\n"
        "  -h, --help\n"
        "      --version\n"
        "\n"
        "Models: glTF (.glb, .gltf), FBX, OBJ, STL, PLY. Images: PNG, JPEG, TGA, BMP, GIF. Sounds: WAV, Ogg, MP3, FLAC.\n"
        "The engine plays WAV, Ogg and ADPCM: MP3 and FLAC always become one of them. In a folder, names stay as they\n"
        "were; one file on its own is named for what it has become, as house.ogg from house.mp3.\n"
        "\n"
        "A cook.json beside the media says more about some of its files, the later rules winning; it isn't copied:\n"
        "  { \"files\": [ { \"match\": \"notes/**\", \"skip\": true },\n"
        "               { \"match\": \"*.png\", \"size\": 1024 },\n"
        "               { \"match\": \"ui/**\", \"compress\": false },\n"
        "               { \"match\": \"music/**\", \"sounds\": \"ogg\" } ] }\n"
        "  * is anything but /, ** anything at all; a pattern without / is a name in any folder. size is the most\n"
        "  pixels a side; compress false keeps pictures as they are; sounds is best, ogg, wav, adpcm or keep.\n"
        "  Pictures named for heights, displacement or bumps (height, displace, bump, _disp) are kept as they are,\n"
        "  as compressed a height rises in steps; a rule with compress true compresses them.\n"
        "0 if all went well, 1 if something failed, 2 if it was asked wrongly.\n";

    struct Options
    {
        bool xbox = false, force = false, dry = false, quiet = false, json = false;
        bool images = true, sounds = true, models = true;
        SoundFormat soundsAs = SoundFormat::Best;
        std::vector<std::string> paths;
    };

    Options g_options;

    // What cook.json, beside the media, says about some of its files: each rule whose pattern a file's path matches,
    // in order, so the later ones win.
    struct FileSettings
    {
        bool skip = false;       // not in what is made at all
        bool compress = true;    // pictures compressed as usual; false, they stay as they are
        u32 size = 0;            // pictures made no more than so many pixels a side; 0, as they are
        int sounds = -1;         // a SoundFormat, or 4 to leave it as it is; -1, as the command says
    };
    struct FileRule
    {
        std::string match;
        int skip = -1, compress = -1, sounds = -1;
        u32 size = 0;
    };

    // `*` is anything but a slash, `**` anything at all, `?` one letter; a pattern without a slash is a name in any folder.
    bool matches(const char* pattern, const char* path)
    {
        if (*pattern == 0)
        {
            return *path == 0;
        }
        if (pattern[0] == '*' && pattern[1] == '*')
        {
            const char* rest = pattern + 2;
            if (*rest == '/' && matches(rest + 1, path))
            {
                return true;   // no folders at all
            }
            for (const char* p = path;; p++)
            {
                if (matches(rest, p))
                {
                    return true;
                }
                if (*p == 0)
                {
                    return false;
                }
            }
        }
        if (*pattern == '*')
        {
            for (const char* p = path;; p++)
            {
                if (matches(pattern + 1, p))
                {
                    return true;
                }
                if (*p == 0 || *p == '/')
                {
                    return false;
                }
            }
        }
        if (*path == 0 || (*pattern != '?' && *pattern != *path) || (*pattern == '?' && *path == '/'))
        {
            return false;
        }
        return matches(pattern + 1, path + 1);
    }

    // Read from cook.json's text; false, and why, if it says something that can't be done.
    bool readRules(const std::string& text, std::vector<FileRule>& rules, std::string& why)
    {
        JsonValue* json = create<JsonValue>(MemTag::General);
        if (json == nullptr || !json->parse(text.data(), text.size(), why))
        {
            if (json) json->release();
            why = "cook.json isn't JSON: " + why;
            return false;
        }
        const JsonValue* files = json->find("files");
        const char* const kinds[] = { "best", "ogg", "wav", "adpcm", "keep" };
        for (u32 i = 0; files && i < files->count() && why.empty(); i++)
        {
            const JsonValue* rule = files->at(i);
            const JsonValue* match = rule ? rule->find("match") : nullptr;
            if (match == nullptr || match->type() != JsonValue::Type::String || match->text().empty())
            {
                why = "each of cook.json's files has a \"match\", as \"music/**\" or \"*.png\"";
                break;
            }
            FileRule r;
            r.match = lower(match->text());
            if (r.match.find('/') == std::string::npos)
            {
                r.match = "**/" + r.match;
            }
            for (u32 k = 0; k < rule->count(); k++)
            {
                const std::string key = rule->key(k);
                const JsonValue* v = rule->at(k);
                if (key == "skip" || key == "compress")
                {
                    if (v->type() != JsonValue::Type::Bool)
                    {
                        why = "\"" + key + "\" is true or false";
                    }
                    (key == "skip" ? r.skip : r.compress) = v->flag() ? 1 : 0;
                }
                else if (key == "size")
                {
                    if (v->type() != JsonValue::Type::Number || v->number() < 4 || v->number() > 2048)
                    {
                        why = "\"size\" is the most pixels a side, 4 to 2048";
                    }
                    r.size = static_cast<u32>(v->number());
                }
                else if (key == "sounds")
                {
                    for (u32 n = 0; n < 5; n++)
                    {
                        r.sounds = v->text() == kinds[n] ? static_cast<int>(n) : r.sounds;
                    }
                    if (r.sounds < 0)
                    {
                        why = "\"sounds\" is best, ogg, wav, adpcm or keep";
                    }
                }
                else if (key != "match")
                {
                    why = "cook.json's files can say match, skip, compress, size and sounds, not \"" + key + "\"";
                }
            }
            rules.push_back(r);
        }
        json->release();
        return why.empty();
    }

    FileSettings settingsFor(const std::vector<FileRule>& rules, const std::string& path)
    {
        FileSettings s;
        const std::string name = lower(path);
        // A height or bump map stays as it is: compressed, a height rises in steps, which displacing it shows.
        const size_t slash = name.find_last_of('/');
        const std::string file = slash == std::string::npos ? name : name.substr(slash + 1);
        for (const char* word : { "height", "displace", "bump", "_disp.", "-disp." })
        {
            s.compress = s.compress && file.find(word) == std::string::npos;
        }
        for (const FileRule& r : rules)
        {
            if (matches(r.match.c_str(), name.c_str()))
            {
                s.skip = r.skip >= 0 ? r.skip == 1 : s.skip;
                s.compress = r.compress >= 0 ? r.compress == 1 : s.compress;
                s.size = r.size ? r.size : s.size;
                s.sounds = r.sounds >= 0 ? r.sounds : s.sounds;
            }
        }
        return s;
    }

    std::string quoted(const std::string& text)
    {
        std::string out = "\"";
        for (const char c : text)
        {
            if (c == '"' || c == '\\')
            {
                out += '\\';
            }
            out += static_cast<unsigned char>(c) < 32 ? ' ' : c;
        }
        return out + "\"";
    }

    std::string utf8(const fs::path& path)
    {
        const auto text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    // What was done with a file: "image", "sound", "model", "copied", "unchanged", "removed" or "failed".
    void tell(const fs::path& name, const char* what, u64 before, u64 after, const std::string& why = "")
    {
        if (g_options.json)
        {
            printf("{\"file\":%s,\"what\":\"%s\",\"before\":%llu,\"after\":%llu%s%s}\n", quoted(utf8(name)).c_str(), what, static_cast<unsigned long long>(before), static_cast<unsigned long long>(after),
                why.empty() ? "" : ",\"why\":", why.empty() ? "" : quoted(why).c_str());
        }
        else if (!why.empty())
        {
            fprintf(stderr, "%s: %s\n", utf8(name).c_str(), why.c_str());
        }
        else if (!g_options.quiet && strcmp(what, "unchanged") != 0)
        {
            printf("%-9s %s  %llu KB -> %llu KB\n", what, utf8(name).c_str(), static_cast<unsigned long long>((before + 1023) / 1024), static_cast<unsigned long long>((after + 1023) / 1024));
        }
        fflush(stdout);
    }

    // Pictures in a folder called font or fonts are fonts drawn in pixels: kept as they are, sharp, and readable
    // pixel by pixel, as image fonts need.
    bool inFontFolder(const fs::path& source)
    {
        for (const fs::path& part : source.parent_path())
        {
            const std::string name = lower(utf8(part));
            if (name == "font" || name == "fonts")
            {
                return true;
            }
        }
        return false;
    }

    // A DDS for the original Xbox, whose compressed pictures are powers of two a side: its blocks in the corner of one
    // that is, the last row and column of them repeated, as a cooked picture. False if it can't be read.
    bool cookDds(const Bytes& in, Bytes& out)
    {
        gpu::TextureData dds;
        if (!readDdsTexture(in.data(), in.size(), dds))
        {
            return false;
        }
        const u32 fullWidth = powerOfTwo(dds.fullWidth), fullHeight = powerOfTwo(dds.fullHeight);
        if (fullWidth == dds.fullWidth && fullHeight == dds.fullHeight)
        {
            return true;   // as it is
        }
        const size_t block = dds.format == gpu::PixelFormat::Bc1 ? 8 : 16;
        const u32 across = dds.fullWidth / 4, down = dds.fullHeight / 4;
        writeCookedTextureHeader(grow(out, kTextureHeader), dds.width, dds.height, fullWidth, fullHeight, dds.format);
        for (u32 y = 0; y < fullHeight / 4; y++)
        {
            for (u32 x = 0; x < fullWidth / 4; x++)
            {
                const u8* from = dds.pixels + (static_cast<size_t>(y < down ? y : down - 1) * across + (x < across ? x : across - 1)) * block;
                out.insert(out.end(), from, from + block);
            }
        }
        return true;
    }

    // What to do with a file, and what comes of it. Nothing in `out`: it stays as it is. `asked`, if given, gets the
    // names of the other files that went into it, as they are named beside it.
    const char* cookOne(const fs::path& source, const Bytes& in, Bytes& out, std::string& why, const FileSettings& settings = {}, std::vector<std::string>* asked = nullptr)
    {
        const std::string extension = lower(utf8(source.extension()));
        if (isImage(extension) && g_options.images && !inFontFolder(source))
        {
            if (!cookImage(in, g_options.xbox, out, settings.size, settings.compress))
            {
                why = "the image can't be read, or is more than 2048 pixels a side";
                return "failed";
            }
            return out.empty() ? "copied" : "image";
        }
        if (extension == ".dds" && g_options.xbox && g_options.images)
        {
            if (!cookDds(in, out))
            {
                why = "it isn't a DDS the engine can read: DXT1 or DXT5 (BC1 or BC3)";
                return "failed";
            }
            return out.empty() ? "copied" : "image";
        }
        if (isSound(extension) && g_options.sounds && !(settings.sounds == 4 && (extension == ".wav" || extension == ".ogg")))
        {
            if (!cookSound(in, extension, settings.sounds >= 0 && settings.sounds < 4 ? static_cast<SoundFormat>(settings.sounds) : g_options.soundsAs, out))
            {
                why = "the sound can't be read";
                return "failed";
            }
            return out.empty() ? "copied" : "sound";
        }
        if (modelKindByName(utf8(source).c_str()) > ModelKind::Glb && g_options.models)
        {
            return cookModel(source, in, out, why, asked) ? "model" : "failed";
        }
        return "copied";
    }

    // Written beside the old one and swapped in, so that stopping never leaves half a file.
    bool writeAll(const fs::path& path, const Bytes& bytes)
    {
        std::error_code error;
        fs::create_directories(path.parent_path(), error);
        fs::path fresh = path;
        fresh += ".new";
        {
            std::ofstream file(fresh, std::ios::binary | std::ios::trunc);
            file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            file.close();
            if (!file)
            {
                return false;
            }
        }
        fs::rename(fresh, path, error);
        return !error;
    }

    // A file's size and time as they are now, or "none" when it isn't there. Only the same is unchanged: a file put
    // back with an older time (a copy, an unzip) is changed too.
    std::string fileState(const fs::path& path)
    {
        std::error_code sized, timed;
        const u64 size = fs::file_size(path, sized);
        const auto time = fs::last_write_time(path, timed);
        if (sized || timed)
        {
            return "none";
        }
        return std::to_string(size) + " " + std::to_string(static_cast<long long>(time.time_since_epoch().count()));
    }

    // What a source was when it was cooked, and each file it read then (a model's .bin, .mtl and pictures, by the
    // names it gave them), with what that was.
    struct Noted
    {
        std::string state;
        std::vector<std::pair<std::string, std::string>> read;
    };

    // A name with a tab or a line break in it can't be kept in the list: that source is cooked every time.
    bool notable(const std::string& name)
    {
        return !name.empty() && name.find_first_of("\t\r\n") == std::string::npos;
    }

    // The list kept beside the stamp: a line "name<tab>state" for each source, and below it "<tab>name<tab>state" for
    // each file it read. Anything not in that shape and the whole list is set aside, so that everything is cooked again.
    std::map<std::string, Noted> readNoted(const fs::path& path)
    {
        std::map<std::string, Noted> noted;
        Bytes bytes;
        if (!readAll(path, bytes))
        {
            return noted;
        }
        const std::string text(bytes.begin(), bytes.end());
        Noted* last = nullptr;
        for (size_t at = 0; at < text.size();)
        {
            size_t end = text.find('\n', at);
            end = end == std::string::npos ? text.size() : end;
            const std::string line = text.substr(at, end - at);
            at = end + 1;
            const bool read = !line.empty() && line[0] == '\t';
            const size_t start = read ? 1 : 0;
            const size_t tab = line.find('\t', start);
            if (tab == std::string::npos || tab == start || (read && last == nullptr))
            {
                return {};
            }
            const std::string name = line.substr(start, tab - start), state = line.substr(tab + 1);
            if (read)
            {
                last->read.emplace_back(name, state);
            }
            else
            {
                last = &noted[name];
                *last = Noted{ state, {} };
            }
        }
        return noted;
    }

    void writeNoted(const fs::path& path, const std::map<std::string, Noted>& noted)
    {
        std::string text;
        for (const auto& [name, was] : noted)
        {
            text += name + "\t" + was.state + "\n";
            for (const auto& [other, state] : was.read)
            {
                text += "\t" + other + "\t" + state + "\n";
            }
        }
        writeAll(path, Bytes(text.begin(), text.end()));
    }

    // Windows and macOS find a file whatever the case of its name, so there two names differing only by case are the
    // same file: one renamed only by case must not take its cooked file away.
    std::string sameFile(const fs::path& path)
    {
#if defined(_WIN32) || defined(__APPLE__)
        return lower(utf8(path));
#else
        return utf8(path);
#endif
    }

    int finish(const Totals& t)
    {
        if (g_options.json)
        {
            printf("{\"done\":true,\"cooked\":%u,\"copied\":%u,\"unchanged\":%u,\"removed\":%u,\"failed\":%u,\"before\":%llu,\"after\":%llu}\n", static_cast<unsigned>(t.done), static_cast<unsigned>(t.copied), static_cast<unsigned>(t.kept),
                static_cast<unsigned>(t.removed), static_cast<unsigned>(t.failed), static_cast<unsigned long long>(t.before), static_cast<unsigned long long>(t.after));
        }
        else
        {
            printf("%u cooked, %u copied, %u unchanged, %u removed, %u failed; %u KB became %u KB\n", static_cast<unsigned>(t.done), static_cast<unsigned>(t.copied), static_cast<unsigned>(t.kept),
                static_cast<unsigned>(t.removed), static_cast<unsigned>(t.failed), static_cast<unsigned>(t.before / 1024), static_cast<unsigned>(t.after / 1024));
        }
        return t.failed ? 1 : 0;
    }

    int stop(const std::string& why)
    {
        if (g_options.json)
        {
            printf("{\"error\":%s}\n", quoted(why).c_str());
        }
        fprintf(stderr, "%s\n", why.c_str());
        return 1;
    }

    int cookFile(const fs::path& from, fs::path to)
    {
        const ModelKind kind = modelKindByName(utf8(from).c_str());
        std::error_code error;
        fs::path name = from.filename();
        if (kind != ModelKind::None)
        {
            name.replace_extension(".glb");
        }
        const std::string extension = lower(utf8(from.extension()));
        if (isSound(extension) && g_options.sounds && soundEnding(g_options.soundsAs, extension))
        {
            name.replace_extension(soundEnding(g_options.soundsAs, extension));
        }
        to = to.empty() ? from.parent_path() / name : fs::is_directory(to, error) ? to / name : to;
        if (fs::exists(to, error) && fs::equivalent(from, to, error))
        {
            return stop(utf8(to) + " would be written over itself: say what to make");
        }
        Bytes in, out;
        std::string why;
        Totals t;
        const bool read = readAll(from, in);
        const char* what = read ? cookOne(from, in, out, why) : "failed";
        why = read ? why : "it can't be read";
        const Bytes& write = out.empty() ? in : out;
        if (strcmp(what, "failed") != 0 && !g_options.dry && !writeAll(to, write))
        {
            what = "failed";
            why = utf8(to) + " can't be written";
        }
        const bool failed = strcmp(what, "failed") == 0;
        t.failed = failed;
        t.copied = strcmp(what, "copied") == 0;
        t.done = !failed && !t.copied;
        t.before = in.size();
        t.after = failed ? 0 : write.size();
        tell(failed ? from : to, what, t.before, t.after, why);
        return finish(t);
    }

    int cookFolder(const fs::path& from, const fs::path& to)
    {
        std::error_code error;
        const fs::path inside = fs::weakly_canonical(to, error).lexically_relative(fs::weakly_canonical(from, error));
        if (!inside.empty() && *inside.begin() != "..")
        {
            return stop("the folder to make must be outside " + utf8(from));
        }
        if (!g_options.dry)
        {
            fs::create_directories(to, error);
        }

        // Never clear out a folder that something else made.
        const fs::path stamp = to / ".cooked";
        static const char* const kKinds[] = { "", " ogg", " wav", " adpcm" };
        const std::string skips = std::string(g_options.images ? "" : " -images") + (g_options.sounds ? "" : " -sounds") + (g_options.models ? "" : " -models") +
                                  kKinds[static_cast<u32>(g_options.soundsAs)];
        // What cook.json says for each file: when it changes, everything is done again.
        Bytes said;
        std::vector<FileRule> rules;
        const fs::path settingsFile = from / "cook.json";
        if (readAll(settingsFile, said))
        {
            std::string why;
            if (!readRules(std::string(said.begin(), said.end()), rules, why))
            {
                return stop(utf8(settingsFile) + ": " + why);
            }
        }
        const std::string stampText = "nexgen cook " + std::to_string(kVersion) + (g_options.xbox ? " xboxog" : " desktop") + skips + "\n" + std::string(said.begin(), said.end());
        bool again = true;
        Bytes old;
        if (readAll(stamp, old))
        {
            again = g_options.force || std::string(old.begin(), old.end()) != stampText;
        }
        else if (fs::exists(to, error) && !fs::is_empty(to, error))
        {
            return stop(utf8(to) + " was not made by this tool: choose a new folder");
        }
        if (!g_options.dry)
        {
            // The folder is marked as this tool's at once. When everything is to be done again, the mark is what it
            // says only once the run is through: one stopped part way is then done again in full, not taken for new.
            std::ofstream(stamp, std::ios::binary) << (again ? std::string("nexgen cook unfinished\n") : stampText);
        }
        // What each source was when it was last cooked, kept beside the stamp. It is written again only at the end, so a
        // run stopped part way leaves the old list: what it did is then done again, and what it didn't reach still shows
        // as changed.
        const fs::path notes = to / ".cooked-files";
        const std::map<std::string, Noted> noted = again ? std::map<std::string, Noted>() : readNoted(notes);
        std::map<std::string, Noted> noting;

        std::vector<fs::path> sources;
        for (auto it = fs::recursive_directory_iterator(from, error); !error && it != fs::recursive_directory_iterator(); it.increment(error))
        {
            if (it->is_regular_file(error) && it->path() != settingsFile && !settingsFor(rules, utf8(fs::relative(it->path(), from, error))).skip)
            {
                sources.push_back(it->path());
            }
        }
        if (error)
        {
            return stop(utf8(from) + ": " + error.message());
        }
        if (g_options.json)
        {
            printf("{\"files\":%u}\n", static_cast<unsigned>(sources.size()));
            fflush(stdout);
        }

        Totals totals;
        std::set<std::string> made;
        for (const fs::path& source : sources)
        {
            const fs::path name = fs::relative(source, from, error);
            const fs::path target = to / name;
            made.insert(sameFile(target.lexically_normal()));
            const u64 size = fs::file_size(source, error);
            totals.before += size;
            // Unchanged only when it, and each file it read, is just as it was when it was cooked, and what was made is
            // still there.
            const std::string key = utf8(name);
            const std::string state = fileState(source);
            const auto was = noted.find(key);
            std::error_code missing;
            bool same = !again && was != noted.end() && was->second.state == state && fs::is_regular_file(target, missing);
            for (size_t i = 0; same && i < was->second.read.size(); i++)
            {
                same = fileState(source.parent_path() / fs::path(was->second.read[i].first)) == was->second.read[i].second;
            }
            if (same)
            {
                noting[key] = was->second;
                totals.kept++;
                const u64 now = fs::file_size(target, error);
                totals.after += now;
                tell(name, "unchanged", size, now);
                continue;
            }
            Bytes in, out;
            std::string why;
            const char* what = "failed";
            std::vector<std::string> asked;
            if (readAll(source, in))
            {
                what = cookOne(source, in, out, why, settingsFor(rules, utf8(name)), &asked);
            }
            else
            {
                why = "it can't be read";
            }
            if (strcmp(what, "failed") == 0)
            {
                // An old one would be taken for new.
                if (!g_options.dry)
                {
                    fs::remove(target, error);
                }
                totals.failed++;
                tell(name, what, size, 0, why);
                continue;
            }
            const Bytes& write = out.empty() ? in : out;
            if (!g_options.dry && !writeAll(target, write))
            {
                totals.failed++;
                tell(name, "failed", size, 0, "it can't be written");
                continue;
            }
            (out.empty() ? totals.copied : totals.done)++;
            totals.after += write.size();
            tell(name, what, size, write.size());
            Noted now{ state, {} };
            bool keep = notable(key);
            for (const std::string& other : asked)
            {
                keep = keep && notable(other);
                now.read.emplace_back(other, fileState(source.parent_path() / fs::path(other)));
            }
            if (keep)
            {
                noting[key] = std::move(now);
            }
        }

        std::vector<fs::path> gone;
        for (auto it = fs::recursive_directory_iterator(to, error); !error && it != fs::recursive_directory_iterator(); it.increment(error))
        {
            if (it->is_regular_file(error) && it->path() != stamp && it->path() != notes && made.count(sameFile(it->path().lexically_normal())) == 0)
            {
                gone.push_back(it->path());
            }
        }
        for (const fs::path& path : gone)
        {
            std::error_code ignored;
            const u64 size = fs::file_size(path, ignored);
            if (!g_options.dry)
            {
                fs::remove(path, ignored);
            }
            totals.removed++;
            tell(fs::relative(path, to, ignored), "removed", size, 0);
        }
        if (!g_options.dry)
        {
            writeNoted(notes, noting);
            if (again)
            {
                std::ofstream(stamp, std::ios::binary) << stampText;
            }
        }
        return finish(totals);
    }

    int wrong(const std::string& why)
    {
        fprintf(stderr, "%s\ncook --help says what can be asked.\n", why.c_str());
        return 2;
    }
}

int cookFont(int argc, char** argv);
int cookNew(int argc, char** argv);
int cookSound(int argc, char** argv);
int cookPicture(int argc, char** argv);
int cookMusic(int argc, char** argv);
int cookModel(int argc, char** argv);

int main(int argc, char** argv)
{
    if (argc > 1 && strcmp(argv[1], "font") == 0)
    {
        return cookFont(argc - 2, argv + 2);
    }
    if (argc > 1 && strcmp(argv[1], "new") == 0)
    {
        return cookNew(argc - 2, argv + 2);
    }
    if (argc > 1 && strcmp(argv[1], "sound") == 0)
    {
        return cookSound(argc - 2, argv + 2);
    }
    if (argc > 1 && strcmp(argv[1], "picture") == 0)
    {
        return cookPicture(argc - 2, argv + 2);
    }
    if (argc > 1 && strcmp(argv[1], "music") == 0)
    {
        return cookMusic(argc - 2, argv + 2);
    }
    if (argc > 1 && strcmp(argv[1], "model") == 0)
    {
        return cookModel(argc - 2, argv + 2);
    }
    Options& o = g_options;
    for (int i = 1; i < argc; i++)
    {
        const std::string a = argv[i];
        const auto is = [&](const char* small, const char* full) { return a == small || a == full; };
        if (is("-h", "--help"))
        {
            fputs(kHelp, stdout);
            return 0;
        }
        if (a == "--version")
        {
            printf("Nexgen cook %s%s%s, format %u\n", NX_VERSION, NX_COMMIT[0] ? " " : "", NX_COMMIT, static_cast<unsigned>(kVersion));
            return 0;
        }
        if (is("-a", "--sounds-as"))
        {
            const std::string value = i + 1 < argc ? argv[++i] : "";
            const SoundFormat kinds[] = { SoundFormat::Best, SoundFormat::Ogg, SoundFormat::Wav, SoundFormat::Adpcm };
            const char* names[] = { "best", "ogg", "wav", "adpcm" };
            bool known = false;
            for (u32 k = 0; k < 4; k++)
            {
                if (value == names[k])
                {
                    o.soundsAs = kinds[k];
                    known = true;
                }
            }
            if (!known)
            {
                return wrong("sounds can be best, ogg, wav or adpcm, not \"" + value + "\"");
            }
            continue;
        }
        if (is("-p", "--platform") || is("-s", "--skip"))
        {
            const std::string value = i + 1 < argc ? argv[++i] : "";
            if (is("-p", "--platform"))
            {
                if (value != "xboxog" && value != "desktop")
                {
                    return wrong("the platform is desktop or xboxog, not \"" + value + "\"");
                }
                o.xbox = value == "xboxog";
                continue;
            }
            bool* which = value == "images" ? &o.images : value == "sounds" ? &o.sounds : value == "models" ? &o.models : nullptr;
            if (which == nullptr)
            {
                return wrong("what can be skipped is images, sounds or models, not \"" + value + "\"");
            }
            *which = false;
        }
        else if (is("-f", "--force")) o.force = true;
        else if (is("-n", "--dry-run")) o.dry = true;
        else if (is("-q", "--quiet")) o.quiet = true;
        else if (is("-j", "--json")) o.json = true;
        else if (a.size() > 1 && a[0] == '-')
        {
            return wrong(a + " isn't an option");
        }
        else
        {
            o.paths.push_back(a);
        }
    }
    if (o.paths.empty() || o.paths.size() > 2)
    {
        return wrong("a folder and a folder to make, or a file, must be given");
    }
    setLogSink([](LogLevel, const char*) {});   // what went wrong is told with the file it was in
    std::error_code error;
    const auto path = [](const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); };
    const fs::path from = path(o.paths[0]);
    if (fs::is_directory(from, error))
    {
        return o.paths.size() == 2 ? cookFolder(from, path(o.paths[1])) : wrong("the folder to make must be given too");
    }
    if (!fs::is_regular_file(from, error))
    {
        return stop(o.paths[0] + " isn't there");
    }
    return cookFile(from, o.paths.size() == 2 ? path(o.paths[1]) : fs::path());
}
