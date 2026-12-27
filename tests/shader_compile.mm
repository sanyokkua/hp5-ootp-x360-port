// SPDX-License-Identifier: MIT
// Translates and compiles microcode files (host order dwords, named vs_*.bin or ps_*.bin): shader_compile [-v] <files>.
// Also builds the pipeline, so the GPU's own compiler sees every shader.
// For a port's own shaders, which never enter a repository. -v prints the listing and the Metal source.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "shader_msl.h"
#include "ucode.h"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>

// Compiled files name no vertex formats: the console's library fills them in from the vertex declaration.
static void patch_formats(std::vector<uint32_t> &words)
{
    const ucode::Program p = ucode::decode(words.data(), words.size());
    for (const ucode::Control &c : p.control)
        for (uint32_t i = 0; c.is_exec() && i < c.count && c.address + i < p.units; i++)
        {
            uint32_t *w = &words[(c.address + i) * 3];
            if (c.is_fetch(i) && (w[0] & 31) == 0 && !(w[1] >> 16 & 63)) w[1] |= 38 << 16;
        }
}

// Partners for the shader under test: a vertex shader that writes every interpolator, a pixel shader that reads none.
static id<MTLLibrary> partners(id<MTLDevice> device)
{
    std::string source = "#include <metal_stdlib>\nusing namespace metal;\nstruct Out { float4 position [[position]];";
    for (int i = 0; i < 16; i++) source += " float4 i" + std::to_string(i) + " [[user(i" + std::to_string(i) + ")]];";
    source += " };\nvertex Out any_vertex(uint id [[vertex_id]]) { Out o = {}; o.position = float4(id, id, 0, 1); return o; }\nfragment void any_pixel() {}\n";
    return [device newLibraryWithSource:@(source.c_str()) options:nil error:nil];
}

int main(int count, char **arguments)
{
    @autoreleasepool
    {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        MTLCompileOptions *options = [MTLCompileOptions new];
        options.mathMode = MTLMathModeSafe, options.preserveInvariance = YES, options.languageVersion = MTLLanguageVersion3_0;
        bool verbose = false;
        int shaders = 0, failures = 0;
        std::vector<std::pair<double, std::string>> times, pipeline_times;
        id<MTLLibrary> partner = partners(device);
        id<MTLFunction> any_vertex = [partner newFunctionWithName:@"any_vertex"], any_pixel = [partner newFunctionWithName:@"any_pixel"];
        // A new constant in every run and form keeps Metal's shader cache out of the times.
        int salt = int(arc4random() >> 2);
        for (int n = 1; n < count; n++)
        {
            const std::string path = arguments[n], file = path.substr(path.rfind('/') + 1);
            if (path == "-v") { verbose = true; continue; }
            std::ifstream in(path, std::ios::binary);
            const std::string bytes((std::istreambuf_iterator<char>(in)), {});
            std::vector<uint32_t> words(bytes.size() / 4);
            memcpy(words.data(), bytes.data(), words.size() * 4);
            const bool pixel = file.rfind("ps", 0) == 0;
            if (!pixel) patch_formats(words);
            shaders++;
            const ShaderInfo info = shader_analyse(words.data(), words.size(), pixel);
            if (verbose) printf("== %s\n%s", file.c_str(), shader_disassemble(words.data(), words.size(), pixel).c_str());
            if (!info.problem.empty()) printf("%s: %s\n", file.c_str(), info.problem.c_str());
            if (!info.valid) { failures++; continue; }
            for (int form = 0; form < 2; form++)
            {
                ShaderVariant variant;
                if (form) variant.rectangle = !pixel, variant.alpha_test = pixel, variant.param_gen = pixel;
                std::string source = shader_to_msl(words.data(), words.size(), info, variant);
                if (verbose && !form) printf("%s\n", source.c_str());
                source += "\nkernel void salt(device int *p [[buffer(0)]]) { *p = " + std::to_string(salt++) + "; }\n";
                NSError *error = nil;
                const auto start = CFAbsoluteTimeGetCurrent();
                id<MTLLibrary> library = [device newLibraryWithSource:@((shader_common_source() + source).c_str()) options:options error:&error];
                times.push_back({(CFAbsoluteTimeGetCurrent() - start) * 1000, file});
                id<MTLFunction> function = [library newFunctionWithName:pixel ? @"xe_pixel" : @"xe_vertex"];
                if (function)
                {
                    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
                    d.vertexFunction = pixel ? any_vertex : function, d.fragmentFunction = pixel ? function : any_pixel;
                    d.colorAttachments[0].pixelFormat = pixel ? MTLPixelFormatRGBA8Unorm : MTLPixelFormatInvalid;
                    d.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
                    const auto pipeline_start = CFAbsoluteTimeGetCurrent();
                    id<MTLRenderPipelineState> pipeline = [device newRenderPipelineStateWithDescriptor:d error:&error];
                    pipeline_times.push_back({(CFAbsoluteTimeGetCurrent() - pipeline_start) * 1000, file});
                    if (pipeline) continue;
                }
                failures++;
                printf("FAIL %s: %s\n", file.c_str(), error.localizedDescription.UTF8String);
                break;
            }
        }
        const auto report = [](const char *what, const std::vector<std::pair<double, std::string>> &list)
        {
            double total = 0;
            for (const auto &t : list) total += t.first;
            if (list.empty()) return;
            const auto worst = std::max_element(list.begin(), list.end());
            printf("%s: average %.1f ms, worst %.1f ms (%s)\n", what, total / double(list.size()), worst->first, worst->second.c_str());
        };
        report("library", times), report("pipeline", pipeline_times);
        printf("%d shaders, %d failures\n", shaders, failures);
        return failures != 0;
    }
}
