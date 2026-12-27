// SPDX-License-Identifier: MIT
// From a pipeline's key to Metal: the functions, by name, and the descriptor. The same for what is prepared ahead (prepare.h) and for
// what is made while the game runs (shaders.h), so that the one finds the other's work.
#pragma once
#import "shaders.h"

namespace gpu
{
MTLCompileOptions *compile_options();
uint64_t shader_hash(const uint32_t *code, size_t dwords, bool pixel);      // host order; the lowest bit tells the kind
uint64_t function_id(const PipelineKey &key, bool pixel);                   // the shader and what the key makes of it
NSString *function_name(uint64_t id, bool pixel);
id<MTLFunction> compile_function(id<MTLDevice> device, const std::vector<uint32_t> &code, const ShaderInfo &info, const PipelineKey &key);     // logs why not
// Many in one source: Metal then reads the common part once, which is most of a small shader's time. All of them pixel shaders with the
// same key.plain_textures, or all vertex shaders; each function once.
struct Wanted { const std::vector<uint32_t> *code; const ShaderInfo *info; PipelineKey key; };
std::vector<id<MTLFunction>> compile_functions(id<MTLDevice> device, const std::vector<Wanted> &wanted);
MTLRenderPipelineDescriptor *describe(const PipelineKey &key, id<MTLFunction> vertex, id<MTLFunction> pixel);
// Of our own kernels' library. colour: writes colour 0, else depth and stencil.
// Takes over what a surface of `from_samples` host samples holds; format 0: depth and stencil. Always onto one sample.
// beside: the pass also holds what is not written; for a colour any depth (1), for the depth a colour of this format.
MTLRenderPipelineDescriptor *describe_carry(id<MTLLibrary> own, uint16_t format, int from_samples, int samples, uint16_t beside = 0);
MTLRenderPipelineDescriptor *describe_clear(id<MTLLibrary> own, const uint16_t colour_format[4], bool depth, int samples, bool colour);
extern const char *const kernel_source;
} // namespace gpu
