// SPDX-License-Identifier: MIT
#import "pipeline_build.h"
#include "../x360.h"
#include "draw_state.h"
#include "guest_pages.h"

namespace gpu
{
extern const char *const kernel_source;
const char *const kernel_source =
#include "kernels.metal.inc"
    ;

MTLCompileOptions *compile_options()
{
    MTLCompileOptions *o = [MTLCompileOptions new];
    o.mathMode = MTLMathModeSafe;               // the console's rules for 0 x infinity and NaN depend on it
    o.preserveInvariance = YES;                 // passes over the same geometry test for equal depth
    o.languageVersion = MTLLanguageVersion3_0;    // newer ones take ten times as long to read their own headers
    return o;
}

uint64_t shader_hash(const uint32_t *code, size_t dwords, bool pixel) { return (pages::content_hash(code, dwords * 4) & ~1ull) | pixel; }

uint64_t function_id(const PipelineKey &k, bool pixel)
{
    const uint32_t variant[] = {k.interpolators, k.flat, pixel, pixel ? k.alpha_test | k.param_gen << 8 | k.param_gen_register << 16 | (uint32_t)k.colour_targets << 24 : k.rectangle | (uint32_t)k.clip_planes << 8, pixel && k.plain_textures};
    return (pixel ? k.pixel : k.vertex) ^ pages::content_hash(variant, sizeof variant);
}

NSString *function_name(uint64_t id, bool pixel)
{
    // For tests: a name of its own finds nothing prepared and makes the system's compile caches miss, as on the first start on a Mac.
    static const char *const cold = getenv("X360_GPU_COLD");
    return [NSString stringWithFormat:@"xe_%s_%016llx%s%s", pixel ? "pixel" : "vertex", id, cold ? "_" : "", cold ? cold : ""];
}

namespace
{
void save_source(uint64_t hash, const std::string &text)
{
    const char *dir = getenv("X360_DUMP_DIR");
    if (!dir) return;
    char path[1024];
    snprintf(path, sizeof path, "%s/shader_%016llx.metal", dir, hash);
    if (FILE *f = fopen(path, "w")) fwrite(text.data(), 1, text.size(), f), fclose(f);
}

}

namespace
{
std::string source_of(const Wanted &w, NSString *name)
{
    const PipelineKey &k = w.key;
    ShaderVariant v;
    v.interpolators = k.interpolators, v.flat = k.flat;
    if (w.info->pixel) v.alpha_test = k.alpha_test, v.param_gen = k.param_gen, v.param_gen_register = k.param_gen_register, v.colour_targets = k.colour_targets & 15, v.depth_target = !(k.colour_targets & NO_DEPTH_TARGET);
    else v.rectangle = k.rectangle, v.clip_planes = k.clip_planes;
    // Every name a shader defines gets the function's own as its end, so that several fit into one source.
    static const char *const NAMES[] = {"xe_vertex_body", "xe_vertex_run", "xe_pixel_body", "XeVertexOut", "XePixelIn", "XePixelResult", "XePixelOut"};
    const std::string own = name.UTF8String;
    std::string text = std::string("#define ") + (w.info->pixel ? "xe_pixel " : "xe_vertex ") + own + "\n";
    for (const char *n : NAMES) text += std::string("#define ") + n + " " + n + "_" + own + "\n";
    text += shader_to_msl(w.code->data(), w.code->size(), *w.info, v) + "\n#undef xe_pixel\n#undef xe_vertex\n";
    for (const char *n : NAMES) text += std::string("#undef ") + n + "\n";
    return text;
}
}

std::vector<id<MTLFunction>> compile_functions(id<MTLDevice> device, const std::vector<Wanted> &wanted)
{
    if (wanted.empty()) return {};
    const Wanted &first = wanted[0];
    std::vector<NSString *> names;
    std::string text = (first.info->pixel && first.key.plain_textures ? "#define XE_PLAIN_TEXTURES\n" : "") + std::string(shader_common_source()) + "\n";
    for (const Wanted &w : wanted) names.push_back(function_name(function_id(w.key, w.info->pixel), w.info->pixel)), text += source_of(w, names.back());
    NSError *e = nil;
    id<MTLLibrary> l = [device newLibraryWithSource:@(text.c_str()) options:compile_options() error:&e];
    std::vector<id<MTLFunction>> made;
    if (!l && wanted.size() > 1)                                // one of them has a fault: the others do not suffer
    {
        for (const Wanted &w : wanted) made.push_back(compile_functions(device, {w})[0]);
        return made;
    }
    for (NSString *n : names) made.push_back([l newFunctionWithName:n]);
    const uint64_t hash = first.info->pixel ? first.key.pixel : first.key.vertex;
    if (wanted.size() == 1 && !made[0])
        x360_log("gpu", "%s shader %016llx does not compile: %s", first.info->pixel ? "pixel" : "vertex", hash, e.localizedDescription.UTF8String), save_source(hash, text);
    else if (static const bool all = x360_env("GPU_SHADERS"); all) save_source(hash, text);
    return made;
}

id<MTLFunction> compile_function(id<MTLDevice> device, const std::vector<uint32_t> &code, const ShaderInfo &info, const PipelineKey &k) { return compile_functions(device, {{&code, &info, k}})[0]; }

namespace
{
MTLBlendFactor blend_factor(uint32_t f)
{
    switch (f)
    {
    case 1: return MTLBlendFactorOne;
    case 4: return MTLBlendFactorSourceColor;
    case 5: return MTLBlendFactorOneMinusSourceColor;
    case 6: return MTLBlendFactorSourceAlpha;
    case 7: return MTLBlendFactorOneMinusSourceAlpha;
    case 8: return MTLBlendFactorDestinationColor;
    case 9: return MTLBlendFactorOneMinusDestinationColor;
    case 10: return MTLBlendFactorDestinationAlpha;
    case 11: return MTLBlendFactorOneMinusDestinationAlpha;
    case 12: return MTLBlendFactorBlendColor;
    case 13: return MTLBlendFactorOneMinusBlendColor;
    case 14: return MTLBlendFactorBlendAlpha;
    case 15: return MTLBlendFactorOneMinusBlendAlpha;
    case 16: return MTLBlendFactorSourceAlphaSaturated;
    default: return MTLBlendFactorZero;
    }
}
MTLBlendOperation blend_operation(uint32_t o)
{
    constexpr MTLBlendOperation table[] = {MTLBlendOperationAdd, MTLBlendOperationSubtract, MTLBlendOperationMin, MTLBlendOperationMax, MTLBlendOperationReverseSubtract};
    return o < 5 ? table[o] : MTLBlendOperationAdd;
}
}

MTLRenderPipelineDescriptor *describe(const PipelineKey &k, id<MTLFunction> vertex, id<MTLFunction> pixel)
{
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = vertex;
    d.fragmentFunction = pixel;
    d.rasterSampleCount = k.samples;
    if (k.depth) d.depthAttachmentPixelFormat = d.stencilAttachmentPixelFormat = MTLPixelFormatDepth32Float_Stencil8;
    for (int i = 0; i < 4; i++)
    {
        if (!k.colour_format[i]) continue;
        MTLRenderPipelineColorAttachmentDescriptor *a = d.colorAttachments[i];
        a.pixelFormat = (MTLPixelFormat)k.colour_format[i];
        const uint32_t m = k.write_mask >> (i * 4) & 15, b = k.blend[i];
        a.writeMask = (m & 1 ? MTLColorWriteMaskRed : 0) | (m & 2 ? MTLColorWriteMaskGreen : 0) | (m & 4 ? MTLColorWriteMaskBlue : 0) | (m & 8 ? MTLColorWriteMaskAlpha : 0);
        if (!m || b == NO_BLEND) continue;
        a.blendingEnabled = YES;
        a.sourceRGBBlendFactor = blend_factor(bits(b, 0, 5)), a.rgbBlendOperation = blend_operation(bits(b, 5, 3)), a.destinationRGBBlendFactor = blend_factor(bits(b, 8, 5));
        a.sourceAlphaBlendFactor = blend_factor(bits(b, 16, 5)), a.alphaBlendOperation = blend_operation(bits(b, 21, 3)), a.destinationAlphaBlendFactor = blend_factor(bits(b, 24, 5));
    }
    return d;
}

MTLRenderPipelineDescriptor *describe_clear(id<MTLLibrary> own, const uint16_t colour_format[4], bool depth, int samples, bool colour)
{
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [own newFunctionWithName:@"clear_vertex"];
    for (int i = 0; i < 4; i++)
        if (colour_format[i]) d.colorAttachments[i].pixelFormat = (MTLPixelFormat)colour_format[i], d.colorAttachments[i].writeMask = colour && !i ? MTLColorWriteMaskAll : MTLColorWriteMaskNone;
    if (colour) d.fragmentFunction = [own newFunctionWithName:@"clear_pixel"];
    if (depth) d.depthAttachmentPixelFormat = d.stencilAttachmentPixelFormat = MTLPixelFormatDepth32Float_Stencil8;
    d.rasterSampleCount = (NSUInteger)samples;
    return d;
}

MTLRenderPipelineDescriptor *describe_carry(id<MTLLibrary> own, uint16_t format, int from_samples, int samples, uint16_t beside)
{
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [own newFunctionWithName:@"carry_vertex"];
    d.fragmentFunction = [own newFunctionWithName:format ? from_samples > 1 ? @"carry_colour_ms" : @"carry_colour_1" : from_samples > 1 ? @"carry_depth_ms" : @"carry_depth_1"];
    if (format) d.colorAttachments[0].pixelFormat = (MTLPixelFormat)format;
    else if (beside) d.colorAttachments[0].pixelFormat = (MTLPixelFormat)beside, d.colorAttachments[0].writeMask = MTLColorWriteMaskNone;
    if (!format || beside) d.depthAttachmentPixelFormat = d.stencilAttachmentPixelFormat = MTLPixelFormatDepth32Float_Stencil8;
    d.rasterSampleCount = (NSUInteger)samples;
    return d;
}
} // namespace gpu
