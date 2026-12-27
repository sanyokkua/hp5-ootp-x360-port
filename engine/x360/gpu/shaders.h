// SPDX-License-Identifier: MIT
// Console shaders by content, the pipelines made from them, and our own kernels. Compiles on worker threads.
#pragma once
#import <Metal/Metal.h>
#include "disc_shaders.h"
#include "shader_msl.h"
#include <string>
#include <vector>

namespace gpu
{
struct Shader
{
    uint64_t hash;
    bool pixel;
    std::vector<uint32_t> code;                 // host order
    ShaderInfo info;
    uint32_t constant_count;                    // vectors to upload: highest used + 1, 256 with relative access
    uint32_t stream_count, texture_count;       // highest fetch constant used + 1
    uint64_t open = 0;                          // vertex: the hash of its open form (disc_shaders.h), 0: it has none
    std::vector<uint32_t> open_code;
    std::vector<FetchRow> rows;                 // its layout, for a pipeline in open form
};

constexpr uint8_t NO_DEPTH_TARGET = 0x80;      // in PipelineKey::colour_targets: a pixel shader that exports depth, drawn without a depth surface
struct PipelineKey                              // plain bytes: compared and hashed as a whole, stored on disk
{
    uint64_t vertex = 0, pixel = 0;             // shader hashes; pixel 0: no fragment stage
    uint32_t interpolators = 0, flat = 0;
    uint32_t blend[4] = {};
    uint16_t colour_format[4] = {};             // MTLPixelFormat of the pass, 0: none
    uint16_t write_mask = 0;                    // 4 bits a target, guest order
    uint8_t depth = 0, samples = 1;
    uint8_t alpha_test = 0, param_gen = 0, param_gen_register = 0, colour_targets = 0, rectangle = 0, points = 0;
    uint8_t plain_textures = 0;                 // every texture of the pixel shader: no signs, exponent or component order left to do
    uint8_t clip_planes = 0;                    // how many cut the picture, 0 to 6
    uint8_t reserved[4] = {};
    bool operator==(const PipelineKey &o) const { return !__builtin_memcmp(this, &o, sizeof *this); }
};
static_assert(sizeof(PipelineKey) == 64 && std::has_unique_object_representations_v<PipelineKey>);

namespace shaders
{
struct CachedShader { uint64_t hash; bool pixel; std::vector<uint32_t> code; };
struct Cache { std::vector<CachedShader> shaders; std::vector<PipelineKey> pipelines; long good = 0; };     // good: bytes before the first damaged record
bool read_cache(const std::string &path, Cache &cache);         // the file earlier starts left in the cache folder

bool start(const std::string &cache_dir, std::string &error);  // opens what prepare() made; compiles what earlier starts lacked, in the background
void stop();
void play();                                                    // the game starts: waits for those; from now on a pipeline not prepared is counted and logged

// guest: big-endian microcode. Null for an empty or untranslatable one (logged).
const Shader *load(bool pixel, const uint8_t *guest, uint32_t dwords);

struct Pipeline;                                                // stays valid until stop()
Pipeline *pipeline(const PipelineKey &key, const Shader &vertex);   // starts compiling when new; one prepared in a more general form does as well
bool is_open(const Pipeline *p);                                // its vertex function reads vertex.rows at buffer 9
id<MTLRenderPipelineState> state(Pipeline *p, bool wait);       // nil: not ready, or it cannot be made
size_t waiting();                                               // pipelines not finished yet

id<MTLComputePipelineState> kernel(const char *name);           // from kernels.metal.inc; fatal when it does not compile
id<MTLRenderPipelineState> carry_pipeline(uint16_t format, int from_samples, int samples, uint16_t beside = 0);   // describe_carry()
id<MTLRenderPipelineState> clear_pipeline(const uint16_t colour_format[4], bool depth, int samples, bool colour);     // writes colour 0, or depth and stencil
} // namespace shaders
} // namespace gpu
