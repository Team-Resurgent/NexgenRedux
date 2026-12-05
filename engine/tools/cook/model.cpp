// cook model: what a model has, as the engine will see it (info), and a face's performance, captured by a phone, added
// to a model as an animation of its shapes (face).

#include "assets/import.h"
#include "assets/model.h"
#include "base/json_value.h"
#include "base/memory.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{
    using namespace nx;

    const char* const kModelHelp =
        "cook model info <model> [--json]\n"
        "  What a model has, as the engine will see it: its vertices and triangles, its parts and how each is lit\n"
        "  (skin, eye, hair, indoors, by its material's name), its shapes, animations and bones, how big it is, and\n"
        "  what may be a problem. Any model cook takes: glTF, FBX, OBJ, STL, PLY. --json says it as JSON.\n"
        "\n"
        "cook model face <model.glb> <take.csv> [--name NAME] [--fps 60] [--out OUT.glb]\n"
        "  Adds a face's performance, as Live Link Face (or another ARKit capture app) writes it, to a model as an\n"
        "  animation of its shapes, named for the take unless --name says. Each column is matched to the shape of\n"
        "  the same name, whatever its case and however left and right are written (EyeBlinkLeft is eyeBlink_L);\n"
        "  shapes no column moves stay as they are at rest. Times are a Timecode column at --fps frames a second\n"
        "  (Live Link's), or a column of seconds called time. An animation of that name already there is replaced.\n"
        "  The model is changed where it is, unless --out names another.\n"
        "\n"
        "0 if all went well, 1 if something failed, 2 if it was asked wrongly.\n";

    using Bytes = std::vector<u8>;

    fs::path pathOf(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

    bool readAll(const fs::path& path, Bytes& out)
    {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in)
        {
            return false;
        }
        out.resize(static_cast<size_t>(in.tellg()));
        in.seekg(0);
        return out.empty() || static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size())));
    }

    bool writeAll(const fs::path& path, const Bytes& bytes)
    {
        std::ofstream out(path, std::ios::binary);
        return static_cast<bool>(out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())));
    }

    // What a model names, from its own folder and never out of it.
    bool readBeside(const char* name, Bytes& out, void* user)
    {
        const fs::path asked = pathOf(name);
        if (asked.is_absolute() || asked.has_root_name() || std::string(name).find("..") != std::string::npos)
        {
            return false;
        }
        return readAll(*static_cast<const fs::path*>(user) / asked, out);
    }

    int wrong(const std::string& why)
    {
        fprintf(stderr, "%s\ncook model --help says what can be asked.\n", why.c_str());
        return 2;
    }

    int failed(const std::string& why)
    {
        fprintf(stderr, "%s\n", why.c_str());
        return 1;
    }

    // --- A .glb's two parts ---

    u32 word(const u8* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<u32>(p[3]) << 24); }

    void putWord(Bytes& out, u32 v)
    {
        for (u32 i = 0; i < 4; i++)
        {
            out.push_back(static_cast<u8>(v >> (i * 8)));
        }
    }

    bool splitGlb(const Bytes& glb, JsonValue& json, Bytes& bin, std::string& why)
    {
        if (glb.size() < 20 || word(glb.data()) != 0x46546C67 || word(glb.data() + 12) > glb.size() - 20 || word(glb.data() + 16) != 0x4E4F534A)
        {
            why = "it isn't a .glb";
            return false;
        }
        const size_t length = word(glb.data() + 12);
        if (!json.parse(reinterpret_cast<const char*>(glb.data() + 20), length, why))
        {
            return false;
        }
        const size_t at = 20 + length;
        bin.clear();
        if (at + 8 <= glb.size() && word(glb.data() + at + 4) == 0x004E4942 && word(glb.data() + at) <= glb.size() - at - 8)
        {
            bin.assign(glb.begin() + static_cast<std::ptrdiff_t>(at + 8), glb.begin() + static_cast<std::ptrdiff_t>(at + 8 + word(glb.data() + at)));
        }
        return true;
    }

    void joinGlb(const JsonValue& json, Bytes bin, Bytes& glb)
    {
        std::string text = json.write(true);
        while (text.size() % 4)
        {
            text += ' ';
        }
        while (bin.size() % 4)
        {
            bin.push_back(0);
        }
        glb.clear();
        putWord(glb, 0x46546C67);
        putWord(glb, 2);
        putWord(glb, static_cast<u32>(12 + 8 + text.size() + (bin.empty() ? 0 : 8 + bin.size())));
        putWord(glb, static_cast<u32>(text.size()));
        putWord(glb, 0x4E4F534A);
        glb.insert(glb.end(), text.begin(), text.end());
        if (!bin.empty())
        {
            putWord(glb, static_cast<u32>(bin.size()));
            putWord(glb, 0x004E4942);
            glb.insert(glb.end(), bin.begin(), bin.end());
        }
    }

    // Floats on the end of the binary part, little endian, as a view and an accessor of them; the accessor's number.
    u32 addFloats(JsonValue& json, Bytes& bin, const std::vector<float>& values, const char* type, size_t count, bool range)
    {
        while (bin.size() % 4)
        {
            bin.push_back(0);
        }
        const size_t at = bin.size();
        for (const float v : values)
        {
            u32 w;
            memcpy(&w, &v, 4);
            putWord(bin, w);
        }
        JsonValue* views = json.find("bufferViews");
        if (views == nullptr)
        {
            views = json.put("bufferViews");
            views->setArray();
        }
        JsonValue* view = views->add();
        view->put("buffer")->setNumber(0);
        view->put("byteOffset")->setNumber(static_cast<double>(at));
        view->put("byteLength")->setNumber(static_cast<double>(values.size() * 4));
        JsonValue* accessors = json.find("accessors");
        if (accessors == nullptr)
        {
            accessors = json.put("accessors");
            accessors->setArray();
        }
        JsonValue* a = accessors->add();
        a->put("bufferView")->setNumber(views->count() - 1);
        a->put("componentType")->setNumber(5126);
        a->put("count")->setNumber(static_cast<double>(count));
        a->put("type")->setText(type);
        if (range && !values.empty())
        {
            a->put("min")->add()->setNumber(*std::min_element(values.begin(), values.end()));
            a->put("max")->add()->setNumber(*std::max_element(values.begin(), values.end()));
        }
        return accessors->count() - 1;
    }

    // --- info ---

    std::string fixed(double v, int places)
    {
        char text[32];
        snprintf(text, sizeof(text), "%.*f", places, v);
        return text;
    }

    std::string jsonText(const std::string& text)
    {
        std::string out;
        jsonQuote(out, text);
        return out;
    }

    int modelInfo(const std::string& name, bool asJson)
    {
        const fs::path path = pathOf(name);
        Bytes file, glb;
        if (!readAll(path, file))
        {
            return failed("can't read " + name);
        }
        const std::string base = path.filename().string();
        std::string why;
        fs::path folder = path.parent_path();
        if (modelKind(base.c_str(), file.data(), file.size()) == ModelKind::Glb)
        {
            glb = file;
        }
        else if (!importModel(base.c_str(), file.data(), file.size(), readBeside, &folder, glb, why))
        {
            return failed(name + ": " + why);
        }
        JsonValue json;
        Bytes bin;
        std::vector<std::string> materialNames;
        if (splitGlb(glb, json, bin, why))
        {
            const JsonValue* materials = json.find("materials");
            for (u32 i = 0; materials && i < materials->count(); i++)
            {
                const JsonValue* n = materials->at(i)->find("name");
                materialNames.push_back(n ? n->text() : "");
            }
        }
        ModelData* model = loadModel(glb.data(), glb.size(), base.c_str(), readBeside, &folder);
        if (model == nullptr)
        {
            return failed(name + ": the engine can't use it: up to 65536 vertices and 128 moving nodes");
        }
        const ModelData& m = *model;
        u32 triangles = 0;
        for (u32 i = 0; i < m.parts.count(); i++)
        {
            triangles += m.parts[i].count[0] / 3;
        }
        // Which material each part is: parts are made in the order of the file's primitives, one for each, and the
        // engine keeps no names, so they are matched by order where the counts agree.
        std::vector<std::string> partNames;
        if (const JsonValue* meshes = json.find("meshes"))
        {
            for (u32 i = 0; i < meshes->count(); i++)
            {
                const JsonValue* prims = meshes->at(i)->find("primitives");
                for (u32 k = 0; prims && k < prims->count(); k++)
                {
                    const JsonValue* mat = prims->at(k)->find("material");
                    const u32 which = mat ? static_cast<u32>(mat->number()) : ~0u;
                    partNames.push_back(which < materialNames.size() ? materialNames[which] : "");
                }
            }
        }
        if (partNames.size() != m.parts.count())
        {
            partNames.assign(m.parts.count(), "");
        }
        const u32 vertices = m.mesh.vertices.count();
        // A shape is in the engine once for each part it moves, under one name: each name once here.
        std::vector<std::string> shapes;
        for (u32 i = 0; i < m.morphs.count(); i++)
        {
            if (std::find(shapes.begin(), shapes.end(), m.morphs[i].name) == shapes.end())
            {
                shapes.push_back(m.morphs[i].name);
            }
        }
        const Vec3 size = m.high - m.low;
        std::vector<std::string> warnings;
        if (!(m.morphs.count() == 0) && vertices > 4096)
        {
            warnings.push_back("on the original Xbox its shapes are moved on the CPU: " + std::to_string(vertices) + " vertices is a lot there (about 2000 is easy)");
        }
        if (m.bones.count() > 0 && (m.weights.count() == 0))
        {
            warnings.push_back("it has nodes but nothing bends with them");
        }
        if (size.x > 200 || size.y > 200 || size.z > 200)
        {
            warnings.push_back("it is " + fixed(fmax(size.x, fmax(size.y, size.z)), 0) + " m across: in centimetres, perhaps, where metres were meant");
        }
        else if (size.x < 0.01f && size.y < 0.01f && size.z < 0.01f)
        {
            warnings.push_back("it is less than a centimetre across: made too small, perhaps");
        }
        for (u32 i = 0; i < m.textures.count(); i++)
        {
            if (m.textures[i].width > 4096 || m.textures[i].height > 4096)
            {
                warnings.push_back("a picture in it is more than 4096 a side, which some GPUs can't take");
                break;
            }
        }
        const auto kind = [](const ModelPart& p)
        {
            std::string k = p.skin ? "skin" : p.eye ? "eye" : p.hair ? "hair" : p.indoors ? "indoors" : "";
            if (p.skin && p.hairInRed)
            {
                k += ", hair in red";
            }
            if (p.skin && p.wrinkles[0][0] >= 0)
            {
                k += ", wrinkles";
            }
            return k;
        };
        if (asJson)
        {
            std::string out = "{\"vertices\":" + std::to_string(vertices) + ",\"triangles\":" + std::to_string(triangles) + ",\"bones\":" + std::to_string(m.bones.count()) +
                              ",\"bends\":" + ((m.weights.count() == 0) ? "false" : "true") + ",\"size\":[" + fixed(size.x, 3) + "," + fixed(size.y, 3) + "," + fixed(size.z, 3) + "],\"parts\":[";
            for (u32 i = 0; i < m.parts.count(); i++)
            {
                const ModelPart& p = m.parts[i];
                out += (i ? "," : "") + std::string("{\"name\":") + jsonText(partNames[i]) + ",\"lit\":" + jsonText(kind(p)) + ",\"triangles\":" + std::to_string(p.count[0] / 3) +
                       ",\"picture\":" + (p.texture >= 0 ? "true" : "false") + ",\"normals\":" + (p.normalMap >= 0 ? "true" : "false") + "}";
            }
            out += "],\"shapes\":[";
            for (size_t i = 0; i < shapes.size(); i++)
            {
                out += (i ? "," : "") + jsonText(shapes[i]);
            }
            out += "],\"animations\":[";
            for (u32 i = 0; i < m.animations.count(); i++)
            {
                const ModelAnimation& a = m.animations[i];
                bool moves = false;
                for (u32 c = a.first; c < a.first + a.count; c++)
                {
                    moves = moves || m.channels[c].path == ModelPath::Shapes;
                }
                out += (i ? "," : "") + std::string("{\"name\":") + jsonText(a.name) + ",\"seconds\":" + fixed(a.length, 2) + ",\"shapes\":" + (moves ? "true" : "false") + "}";
            }
            out += "],\"warnings\":[";
            for (size_t i = 0; i < warnings.size(); i++)
            {
                out += (i ? "," : "") + jsonText(warnings[i]);
            }
            out += "]}\n";
            fputs(out.c_str(), stdout);
        }
        else
        {
            printf("%s: %u vertices, %u triangles, %u parts, %u shapes, %u animations, %u bones%s\n", name.c_str(), vertices, triangles, m.parts.count(), static_cast<u32>(shapes.size()),
                   m.animations.count(), m.bones.count(), (m.weights.count() == 0) ? "" : " (it bends)");
            printf("  %s by %s by %s m\n", fixed(size.x, 3).c_str(), fixed(size.y, 3).c_str(), fixed(size.z, 3).c_str());
            for (u32 i = 0; i < m.parts.count(); i++)
            {
                const ModelPart& p = m.parts[i];
                const std::string k = kind(p);
                printf("  part %u%s: %u triangles%s%s%s\n", i, partNames[i].empty() ? "" : (" \"" + partNames[i] + "\"").c_str(), p.count[0] / 3, p.texture >= 0 ? ", a picture" : "",
                       p.normalMap >= 0 ? ", a normal map" : "", k.empty() ? "" : (", lit as " + k).c_str());
            }
            if (!(m.morphs.count() == 0))
            {
                std::string list;
                for (size_t i = 0; i < shapes.size(); i++)
                {
                    list += (i ? ", " : "") + shapes[i];
                }
                printf("  shapes: %s\n", list.c_str());
            }
            for (u32 i = 0; i < m.animations.count(); i++)
            {
                printf("  animation \"%s\": %s s\n", m.animations[i].name, fixed(m.animations[i].length, 2).c_str());
            }
            for (const std::string& w : warnings)
            {
                printf("  note: %s\n", w.c_str());
            }
        }
        destroy(model);
        return 0;
    }

    // --- face ---

    // A shape's name or a column's, as both are matched: small letters, only letters and digits, and Left or Right
    // at the end as L or R, so EyeBlinkLeft, eyeBlinkLeft and eyeBlink_L are one.
    std::string matchable(const std::string& name)
    {
        std::string out;
        for (const char c : name)
        {
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            {
                out += c;
            }
            else if (c >= 'A' && c <= 'Z')
            {
                out += static_cast<char>(c - 'A' + 'a');
            }
        }
        for (const char* side : { "left", "right" })
        {
            const size_t n = strlen(side);
            if (out.size() > n && out.compare(out.size() - n, n, side) == 0)
            {
                out = out.substr(0, out.size() - n) + side[0];
            }
        }
        return out;
    }

    std::vector<std::string> cells(const std::string& line)
    {
        std::vector<std::string> out(1);
        for (const char c : line)
        {
            if (c == ',')
            {
                out.emplace_back();
            }
            else if (c != '\r' && c != '"')
            {
                out.back() += c;
            }
        }
        for (std::string& s : out)
        {
            while (!s.empty() && s.front() == ' ')
            {
                s.erase(0, 1);
            }
            while (!s.empty() && s.back() == ' ')
            {
                s.pop_back();
            }
        }
        return out;
    }

    // Live Link's 13:02:41:23.416: hours, minutes, seconds, and frames at so many a second. -1 if it isn't one.
    double timecode(const std::string& text, double fps)
    {
        double part[4] = {};
        u32 n = 0;
        const char* p = text.c_str();
        while (*p && n < 4)
        {
            char* end = nullptr;
            part[n++] = strtod(p, &end);
            if (end == p)
            {
                return -1;
            }
            p = *end == ':' || *end == ';' ? end + 1 : end;
            if (*end != ':' && *end != ';')
            {
                break;
            }
        }
        return n == 4 ? part[0] * 3600 + part[1] * 60 + part[2] + part[3] / fps : n == 1 ? part[0] : -1;
    }

    int modelFace(const std::string& modelName, const std::string& takeName, std::string animation, double fps, std::string outName)
    {
        Bytes glb;
        if (!readAll(pathOf(modelName), glb))
        {
            return failed("can't read " + modelName);
        }
        JsonValue json;
        Bytes bin;
        std::string why;
        if (!splitGlb(glb, json, bin, why))
        {
            return failed(modelName + ": " + why + "; cook it to a .glb first");
        }
        std::ifstream in(pathOf(takeName), std::ios::binary);
        std::string line;
        if (!in || !std::getline(in, line))
        {
            return failed("can't read " + takeName);
        }
        if (line.size() >= 3 && static_cast<u8>(line[0]) == 0xEF)
        {
            line.erase(0, 3);   // a byte-order mark
        }
        const std::vector<std::string> head = cells(line);
        int timeColumn = -1;
        bool seconds = false;
        for (size_t i = 0; i < head.size(); i++)
        {
            const std::string h = matchable(head[i]);
            if (timeColumn < 0 && (h == "timecode" || h == "time"))
            {
                timeColumn = static_cast<int>(i);
                seconds = h == "time";
            }
        }
        if (timeColumn < 0)
        {
            return failed(takeName + ": no Timecode or time column");
        }
        std::vector<double> times;
        std::vector<std::vector<float>> rows;
        while (std::getline(in, line))
        {
            const std::vector<std::string> c = cells(line);
            if (c.size() <= static_cast<size_t>(timeColumn) || c[timeColumn].empty())
            {
                continue;
            }
            const double t = seconds ? atof(c[timeColumn].c_str()) : timecode(c[timeColumn], fps);
            if (t < 0)
            {
                continue;
            }
            std::vector<float> row(head.size(), 0.0f);
            for (size_t i = 0; i < c.size() && i < head.size(); i++)
            {
                row[i] = static_cast<float>(atof(c[i].c_str()));
            }
            times.push_back(t);
            rows.push_back(row);
        }
        if (times.size() < 2)
        {
            return failed(takeName + ": fewer than two rows with times");
        }
        // From 0, and only ever forward (a timecode can pass midnight, or a take be joined from two).
        const double start = times[0];
        for (size_t i = 0; i < times.size(); i++)
        {
            times[i] -= start;
            if (i && times[i] <= times[i - 1])
            {
                times[i] = times[i - 1] + 1 / fps;
            }
        }

        const JsonValue* meshes = json.find("meshes");
        const JsonValue* nodes = json.find("nodes");
        std::vector<float> timeValues;
        for (const double t : times)
        {
            timeValues.push_back(static_cast<float>(t));
        }
        JsonValue* animations = json.find("animations");
        if (animations == nullptr)
        {
            animations = json.put("animations");
            animations->setArray();
        }
        if (animation.empty())
        {
            animation = pathOf(takeName).stem().string();
        }
        for (u32 i = 0; i < animations->count(); i++)
        {
            const JsonValue* n = animations->at(i)->find("name");
            if (n && n->text() == animation)
            {
                animations->removeAt(i);
                break;
            }
        }
        JsonValue made;
        u32 channels = 0;
        std::vector<bool> used(head.size(), false);
        std::vector<std::string> still;
        u32 timesAccessor = ~0u;
        for (u32 n = 0; nodes && meshes && n < nodes->count(); n++)
        {
            const JsonValue* meshAt = nodes->at(n)->find("mesh");
            const JsonValue* mesh = meshAt ? meshes->at(static_cast<u32>(meshAt->number())) : nullptr;
            const JsonValue* extras = mesh ? mesh->find("extras") : nullptr;
            const JsonValue* names = extras ? extras->find("targetNames") : nullptr;
            if (names == nullptr || names->count() == 0)
            {
                continue;
            }
            const JsonValue* rest = mesh->find("weights");
            std::vector<int> column(names->count(), -1);
            bool any = false;
            for (u32 s = 0; s < names->count(); s++)
            {
                const std::string want = matchable(names->at(s)->text());
                for (size_t c = 0; c < head.size(); c++)
                {
                    if (static_cast<int>(c) != timeColumn && matchable(head[c]) == want)
                    {
                        column[s] = static_cast<int>(c);
                        used[c] = true;
                        any = true;
                        break;
                    }
                }
                if (column[s] < 0 && std::find(still.begin(), still.end(), names->at(s)->text()) == still.end())
                {
                    still.push_back(names->at(s)->text());
                }
            }
            if (!any)
            {
                continue;
            }
            std::vector<float> values;
            values.reserve(rows.size() * names->count());
            for (const std::vector<float>& row : rows)
            {
                for (u32 s = 0; s < names->count(); s++)
                {
                    const JsonValue* r = rest && s < rest->count() ? rest->at(s) : nullptr;
                    values.push_back(column[s] >= 0 ? row[static_cast<size_t>(column[s])] : r ? static_cast<float>(r->number()) : 0.0f);
                }
            }
            if (timesAccessor == ~0u)
            {
                timesAccessor = addFloats(json, bin, timeValues, "SCALAR", timeValues.size(), true);
            }
            const u32 valuesAccessor = addFloats(json, bin, values, "SCALAR", values.size(), false);
            JsonValue* sampler = made.put("samplers")->add();
            sampler->put("input")->setNumber(timesAccessor);
            sampler->put("output")->setNumber(valuesAccessor);
            JsonValue* channel = made.put("channels")->add();
            channel->put("sampler")->setNumber(channels++);
            channel->put("target")->put("node")->setNumber(n);
            channel->find("target")->put("path")->setText("weights");
        }
        if (channels == 0)
        {
            return failed(modelName + ": none of its shapes is named as a column of the take is");
        }
        made.put("name")->setText(animation);
        animations->add()->setCopy(made);
        while (bin.size() % 4)
        {
            bin.push_back(0);
        }
        JsonValue* buffers = json.find("buffers");
        if (buffers == nullptr || buffers->count() == 0)
        {
            buffers = json.put("buffers");
            buffers->setArray();
            buffers->add();
        }
        buffers->at(0)->put("byteLength")->setNumber(static_cast<double>(bin.size()));
        Bytes out;
        joinGlb(json, bin, out);
        // What it made has to be what the engine reads.
        ModelData* check = loadModel(out.data(), out.size(), "model");
        if (check == nullptr || check->findAnimation(animation.c_str()) < 0)
        {
            if (check)
            {
                destroy(check);
            }
            return failed(modelName + ": what was made couldn't be read back");
        }
        destroy(check);
        if (outName.empty())
        {
            outName = modelName;
        }
        if (!writeAll(pathOf(outName), out))
        {
            return failed("can't write " + outName);
        }
        std::string unused;
        for (size_t c = 0; c < head.size(); c++)
        {
            const std::string h = matchable(head[c]);
            if (!used[c] && static_cast<int>(c) != timeColumn && h != "blendshapecount")
            {
                unused += (unused.empty() ? "" : ", ") + head[c];
            }
        }
        printf("%s: \"%s\", %s s, %zu rows; %u of its shapes moved by the take\n", outName.c_str(), animation.c_str(), fixed(timeValues.back(), 2).c_str(), rows.size(),
               static_cast<u32>(std::count(used.begin(), used.end(), true)));
        if (!unused.empty())
        {
            printf("  columns with no shape of their name: %s\n", unused.c_str());
        }
        if (!still.empty())
        {
            std::string list;
            for (const std::string& s : still)
            {
                list += (list.empty() ? "" : ", ") + s;
            }
            printf("  shapes no column moves, kept at rest: %s\n", list.c_str());
        }
        return 0;
    }
}

int cookModel(int argc, char** argv)
{
    if (argc == 0 || !strcmp(argv[0], "-h") || !strcmp(argv[0], "--help"))
    {
        fputs(kModelHelp, argc == 0 ? stderr : stdout);
        return argc == 0 ? 2 : 0;
    }
    const std::string what = argv[0];
    std::vector<std::string> names;
    bool asJson = false;
    std::string animation, out;
    double fps = 60;
    for (int i = 1; i < argc; i++)
    {
        const std::string a = argv[i];
        if (a == "--json") asJson = true;
        else if (a == "--name") { if (i + 1 >= argc) return wrong("--name wants a name"); animation = argv[++i]; }
        else if (a == "--out" || a == "-o") { if (i + 1 >= argc) return wrong("--out wants a file"); out = argv[++i]; }
        else if (a == "--fps") { if (i + 1 >= argc || (fps = atof(argv[++i])) <= 0 || fps > 1000) return wrong("--fps wants more than 0"); }
        else if (!a.empty() && a[0] == '-') return wrong("cook model doesn't know " + a);
        else names.push_back(a);
    }
    if (what == "info")
    {
        return names.size() == 1 ? modelInfo(names[0], asJson) : wrong("cook model info wants one model");
    }
    if (what == "face")
    {
        return names.size() == 2 ? modelFace(names[0], names[1], animation, fps, out) : wrong("cook model face wants a model and a take");
    }
    return wrong("cook model does info or face, not \"" + what + "\"");
}
