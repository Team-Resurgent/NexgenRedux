#include "gpu/spirv/shader_compiler.h"

#include "glslang/Public/ResourceLimits.h"
#include "glslang/Public/ShaderLang.h"
#include "SPIRV/GlslangToSpv.h"

#if defined(NX_GPU_SPIRV_MSL)
#include "spirv_msl.hpp"
#endif

#include <stdio.h>
#include <string.h>

namespace nx::gpu::spirv
{
    namespace
    {
        struct Bound
        {
            const char* name;
            u32 binding;
        };
        const Bound kBindings[] = {
            { "View", 0 }, { "Object", 1 }, { "Field", 2 }, { "EffectValues", 3 },
            { "image", 4 }, { "shadowMap", 5 }, { "volumeImage", 6 }, { "normalMap", 7 }, { "materialMap", 8 },
            { "emissiveMap", 9 }, { "occlusionMap", 10 }, { "skyPicture", 11 }, { "effectExtra1", 12 }, { "effectExtra2", 13 },
            { "effectDepth", 14 }, { "depthImage", 14 }, { "extraImage", 15 }, { "places", 16 }, { "speeds", 17 }, { "picture", 18 },
            { "heightMap", 16 },   // tessellation's, in space's own draws, where particles' places never are
            { "clusterMap", 17 },  // each part of the view's lights, in space's own draws, where particles' speeds never are
            { "Swarm", 2 },
        };

        u32 g_started = 0;
    }

    void replaceAll(std::string& s, const char* from, const char* to)
    {
        const size_t n = strlen(from);
        for (size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + strlen(to)))
        {
            s.replace(at, n, to);
        }
    }

    std::string vulkanShader(const char* const* parts, u32 count, bool rays)
    {
        std::string s;
        for (u32 i = 0; i < count; i++)
        {
            s += parts[i];
        }
        replaceAll(s, "#version 330 core", "#version 450");
        if (rays)
        {
            // Ray queries (which GLSL has from 4.60), and buffers read by their address: what NX_RAYS in
            // mesh_shaders.h asks for.
            replaceAll(s, "#version 450\n", "#version 460\n#extension GL_EXT_ray_query : require\n#extension GL_EXT_buffer_reference : require\n"
                                             "#extension GL_EXT_buffer_reference_uvec2 : require\n#define NX_RAYS\n");
        }
        replaceAll(s, "gl_Position.z = gl_Position.z * 2.0 - gl_Position.w;", "");
        replaceAll(s, "gl_VertexID", "gl_VertexIndex");
        // Tessellation's triangles: Vulkan's y is the other way up from OpenGL's, so the way round they are made is too.
        replaceAll(s, "fractional_odd_spacing, ccw", "fractional_odd_spacing, cw");
        // Passes over the screen: OpenGL's pictures are read bottom row first, Vulkan's and Metal's top row first.
        replaceAll(s, "at * 0.5 + 0.5", "vec2(at.x * 0.5 + 0.5, 0.5 - at.y * 0.5)");
        replaceAll(s, "vec2(p.x, 1.0 - p.y)", "p");
        for (const Bound& b : kBindings)
        {
            char from[64], to[96];
            if (b.binding < kBlocks)
            {
                snprintf(from, sizeof(from), "layout(std140) uniform %s\n", b.name);
                snprintf(to, sizeof(to), "layout(std140, set = 0, binding = %u) uniform %s\n", b.binding, b.name);
                replaceAll(s, from, to);
                continue;
            }
            // "uniform sampler2D image;" and the like: whichever kind of sampler it is.
            snprintf(from, sizeof(from), " %s;", b.name);
            for (size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + 1))
            {
                const size_t line = s.rfind('\n', at) + 1;
                if (s.compare(line, 15, "uniform sampler") == 0)
                {
                    snprintf(to, sizeof(to), "layout(set = 0, binding = %u) ", b.binding);
                    s.insert(line, to);
                    at += strlen(to);
                }
            }
        }
        return s;
    }

    bool start()
    {
        if (g_started == 0 && !glslang::InitializeProcess())
        {
            return false;
        }
        g_started++;
        return true;
    }

    void stop()
    {
        if (g_started && --g_started == 0)
        {
            glslang::FinalizeProcess();
        }
    }

    namespace
    {
        // Stages linked together, so that what passes between them is placed alike: each one's SPIR-V.
        bool compileStages(const char* const* sources, const EShLanguage* stages, u32 count, std::vector<u32>* out, char* error, size_t errorSize, bool old)
        {
            static const char* const kNames[] = { "vertex", "control", "evaluation", "geometry", "fragment" };
            glslang::TShader* shaders[4] = {};
            bool fine = true;
            {
                glslang::TProgram program;   // gone before the shaders it was given
                for (u32 i = 0; i < count && fine; i++)
                {
                    shaders[i] = new glslang::TShader(stages[i]);
                    shaders[i]->setStrings(&sources[i], 1);
                    shaders[i]->setEnvInput(glslang::EShSourceGlsl, stages[i], glslang::EShClientVulkan, 100);
                    shaders[i]->setEnvClient(glslang::EShClientVulkan, old ? glslang::EShTargetVulkan_1_1 : glslang::EShTargetVulkan_1_3);
                    shaders[i]->setEnvTarget(glslang::EShTargetSpv, old ? glslang::EShTargetSpv_1_3 : glslang::EShTargetSpv_1_6);
                    shaders[i]->setAutoMapLocations(true);
                    if (!shaders[i]->parse(GetDefaultResources(), 450, false, EShMsgDefault))
                    {
                        snprintf(error, errorSize, "%s: %s", stages[i] <= EShLangFragment ? kNames[stages[i]] : "?", shaders[i]->getInfoLog());
                        fine = false;
                        break;
                    }
                    program.addShader(shaders[i]);
                }
                if (fine && (!program.link(EShMsgDefault) || !program.mapIO()))
                {
                    snprintf(error, errorSize, "%s", program.getInfoLog());
                    fine = false;
                }
                for (u32 i = 0; i < count && fine; i++)
                {
                    std::vector<unsigned int> words;
                    glslang::GlslangToSpv(*program.getIntermediate(stages[i]), words);
                    out[i].assign(words.begin(), words.end());
                    fine = !out[i].empty();
                }
            }
            for (glslang::TShader* shader : shaders)
            {
                delete shader;
            }
            return fine;
        }
    }

    bool compile(const char* vertexSource, const char* fragmentSource, std::vector<u32>& vertex, std::vector<u32>& fragment, char* error, size_t errorSize, bool old)
    {
        const char* sources[2] = { vertexSource, fragmentSource };
        const EShLanguage stages[2] = { EShLangVertex, EShLangFragment };
        std::vector<u32> out[2];
        if (!compileStages(sources, stages, 2, out, error, errorSize, old))
        {
            return false;
        }
        vertex.swap(out[0]);
        fragment.swap(out[1]);
        return true;
    }

    bool compileTessellated(const char* const sources[4], std::vector<u32> words[4], char* error, size_t errorSize, bool old)
    {
        const EShLanguage stages[4] = { EShLangVertex, EShLangTessControl, EShLangTessEvaluation, EShLangFragment };
        return compileStages(sources, stages, 4, words, error, errorSize, old);
    }

    bool compileEvaluation(const char* source, std::vector<u32>& words, char* error, size_t errorSize)
    {
        const EShLanguage stage = EShLangTessEvaluation;
        return compileStages(&source, &stage, 1, &words, error, errorSize, false);
    }

#if defined(NX_GPU_SPIRV_MSL)
    namespace
    {
        bool toMetalStage(const std::vector<u32>& words, spv::ExecutionModel stage, std::string& source, char* error, size_t errorSize);
    }

    bool toMetal(const std::vector<u32>& words, bool fragment, std::string& source, char* error, size_t errorSize)
    {
        return toMetalStage(words, fragment ? spv::ExecutionModelFragment : spv::ExecutionModelVertex, source, error, errorSize);
    }

    bool toMetalEvaluation(const std::vector<u32>& words, std::string& source, char* error, size_t errorSize)
    {
        return toMetalStage(words, spv::ExecutionModelTessellationEvaluation, source, error, errorSize);
    }

    namespace
    {
    bool toMetalStage(const std::vector<u32>& words, spv::ExecutionModel stage, std::string& source, char* error, size_t errorSize)
    {
        // SPIRV-Cross says what it can't do by throwing: this file and it are built with exceptions, unlike the rest.
        try
        {
            spirv_cross::CompilerMSL msl(words.data(), words.size());
            spirv_cross::CompilerMSL::Options options = msl.get_msl_options();
            options.platform = spirv_cross::CompilerMSL::Options::macOS;
            options.set_msl_version(2, 3);   // ray queries, macOS 11 and later
            options.enable_point_size_builtin = true;
            options.pad_fragment_output_components = true;
            msl.set_msl_options(options);
            if (stage == spv::ExecutionModelTessellationEvaluation)
            {
                msl.set_execution_mode(spv::ExecutionModeOutputVertices, 3);   // triangles' three corners, which a control stage would say
            }
            const auto bind = [&](u32 set, u32 binding, u32 buffer, u32 texture, u32 sampler)
            {
                spirv_cross::MSLResourceBinding b;
                b.stage = stage;
                b.desc_set = set;
                b.binding = binding;
                b.msl_buffer = buffer;
                b.msl_texture = texture;
                b.msl_sampler = sampler;
                msl.add_msl_resource_binding(b);
            };
            // Names Metal's own library has, which a shader may use as its own (a game's effect with a "level"):
            // renamed, where SPIRV-Cross doesn't already.
            static const char* const kTaken[] = { "level", "bias", "gradient2d", "gradient3d", "gradientcube", "min_lod_clamp", "access",
                                                  "texture", "sampler", "filter", "address", "coord", "compare_func", "mip_filter",
                                                  "mag_filter", "min_filter", "s_address", "t_address", "r_address", "lod_options" };
            for (u32 id = 1; id < msl.get_current_id_bound(); id++)
            {
                // A function's has its arguments after it, as glslang names them: "level(vf2;".
                const std::string& full = msl.get_name(id);
                const std::string name = full.substr(0, full.find('('));
                for (const char* taken : kTaken)
                {
                    if (name == taken)
                    {
                        msl.set_name(id, name + "_");
                        break;
                    }
                }
            }
            const spirv_cross::ShaderResources resources = msl.get_shader_resources();
            for (const spirv_cross::Resource& r : resources.uniform_buffers)
            {
                const u32 binding = msl.get_decoration(r.id, spv::DecorationBinding);
                bind(0, binding, binding, 0, 0);
            }
            for (const spirv_cross::Resource& r : resources.sampled_images)
            {
                const u32 binding = msl.get_decoration(r.id, spv::DecorationBinding);
                bind(0, binding, 0, binding, metalSampler(binding));
            }
            for (const spirv_cross::Resource& r : resources.storage_buffers)
            {
                bind(0, msl.get_decoration(r.id, spv::DecorationBinding), kMetalRecords, 0, 0);
            }
            for (const spirv_cross::Resource& r : resources.acceleration_structures)
            {
                bind(0, msl.get_decoration(r.id, spv::DecorationBinding), kMetalScene, 0, 0);
            }
            if (!resources.push_constant_buffers.empty())
            {
                bind(spirv_cross::kPushConstDescSet, spirv_cross::kPushConstBinding, kMetalPush, 0, 0);
            }
            source = msl.compile();
            return !source.empty();
        }
        catch (const std::exception& e)
        {
            snprintf(error, errorSize, "SPIRV-Cross: %s", e.what());
            return false;
        }
    }
    }
#endif
}
