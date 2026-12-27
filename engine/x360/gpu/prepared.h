// SPDX-License-Identifier: MIT
// What prepare() left, opened for the renderer.
#pragma once
#include "prepare.h"
#import "shaders.h"

namespace gpu
{
struct PreparedIndex
{
    std::string stamp;                      // of the program, macOS and the GPU
    uint32_t archives = 0;                  // <n>.metalarchive; the last one is of our own kernels and clears
    std::vector<PipelineKey> keys;
    std::vector<uint16_t> archive_of;       // each key's
    std::vector<uint64_t> sizes;            // each archive's, in bytes
    std::vector<DiscShader> originals;
};
std::string prepared_stamp(id<MTLDevice> device);
bool read_prepared(const std::string &folder, PreparedIndex &index);
bool write_prepared(const std::string &folder, const PreparedIndex &index);
std::vector<PipelineKey> keys_of(const DrawRecipe &recipe);     // every pipeline the recipe asks for, each once
} // namespace gpu
