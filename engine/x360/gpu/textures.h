// SPDX-License-Identifier: MIT
// Textures as shaders see them: loaded from guest memory by the CPU, by the GPU when a queued resolve wrote them, or the
// resolved picture itself. Also: who wrote each 4 KB page last.
#pragma once
#import <Metal/Metal.h>
#include "draw_state.h"
#include "shader_msl.h"
#include "texture_layout.h"
#include <array>
#include <string>

namespace gpu
{
struct HostTexture                              // XeTexture in shader_common.metal.inc
{
    MTLResourceID t1, t2, t3, tc;
    MTLResourceID samplers[4];
    float size[4];
    float lod_bias;
    uint32_t swizzle, signs, flags;
    float exponent;
    uint32_t reserved[7];
};
static_assert(sizeof(HostTexture) == 128 && offsetof(HostTexture, size) == 64 && offsetof(HostTexture, exponent) == 96);

// What a render target surface draws to. After a copy the picture made of it may be the same object: see share().
struct TargetTexture
{
    id<MTLTexture> texture;
    id<MTLTexture> stencil;                     // view, depth only
    id<MTLTexture> picture, swapped;            // views as pictures are bound; swapped: red and blue change places
    id<MTLTexture> swapped_flat;                // the same, no array: to draw from
};

// The picture of a copy destination, kept on the GPU at the resolution it was drawn in.
struct ResolvedImage
{
    uint32_t number = 0;                        // in the page owners
    uint32_t base = 0, pitch = 0, height = 0;   // guest memory it stands for; pitch and height multiples of 32
    uint8_t format = 0, endian = 0;
    int scale = 1, resizes = 0;
    uint32_t width = 0, rows = 0;               // of the textures, in guest pixels: what the game last sampled
    id<MTLTexture> full, guest;                 // guest: averaged to 1x; the same as full at scale 1
    TargetTexture source;                       // set: `full` is not ours but a surface's texture, or (depth) still to be made from it
    float factor = 1;                           // `full` is shared before the copy's exponent: a sample of it is multiplied by this
    Rect covered;                               // the part that came from `source`; the rest is in `before` until all has come
    id<MTLTexture> before;
    TargetTexture before_source;
    bool sampled = false;                       // a depth picture that shaders read
    uint32_t last_frame = 0;
    bool read = false;                          // by a shader, since it was last copied to
    std::array<uint64_t, 7> copied = {};        // the last copy into it: what of which surface, and that surface's stamp then
};

namespace textures
{
bool start(std::string &error);
void stop();
void begin_frame(uint32_t frame);               // frees what was not used for a while

// Fills one entry for a shader. May end the current render pass. guest_size: the pass is drawn at 1x, so a picture of
// higher resolution would be undersampled. True: the main stream wrote the texture, and that may not be done yet.
bool describe(const uint32_t constant[6], const std::vector<ShaderTextureUse> &uses, int slot, bool guest_size, HostTexture &out);
// Nothing left for the shader to do to a sample.
inline bool is_plain(const HostTexture &t) { return !t.signs && t.exponent == 1 && t.swizzle == 0x688; }
HostTexture empty();                            // for slots a shader does not use

// The texture of a fetch constant for our own use (front buffer). Nil when the constant is unusable.
id<MTLTexture> picture(const uint32_t constant[6], int &scale);

// Resolve destinations. Null: the format has no picture of its own, guest memory only.
ResolvedImage *image_for(uint32_t base, uint32_t pitch, uint32_t height, uint32_t format, uint32_t endian, const Rect &to, int scale, int &x, int &y);
// Instead of copying `part` (guest pixels) of a surface to the same place of the picture: the picture takes the surface's
// texture as it is, times `factor` when a shader reads it. The surface has to draw to another one from then on. False: not possible, or not worth it.
bool share(ResolvedImage &image, const TargetTexture &texture, int width, int height, int scale, const Rect &part, bool swapped, bool rest_follows, float factor = 1);
void prepare_write(ResolvedImage &image, const Rect &part);     // before a copy into image.full
id<MTLTexture> full_picture(ResolvedImage &image);              // complete and in the image's format
// The blocks of `to` still hold what the last copy to this picture wrote: neither the program nor another copy wrote there since.
bool still_there(const ResolvedImage &image, uint32_t base, uint32_t pitch, uint32_t log2_bytes, const Rect &to);
// The 32 x 32 blocks of `to` that a resolve writes.
void wrote(uint32_t base, uint32_t pitch, uint32_t log2_bytes, const Rect &to, const ResolvedImage *image);
void wrote_range(uint32_t start, uint32_t length);
bool being_written(uint32_t start, uint32_t length);            // by work that the GPU may not have finished
void drop_views_of(id<MTLTexture> texture);      // before a texture is let go: a view kept for later would keep all its memory
size_t held_bytes(bool pictures);                // of resolved pictures, or of the game's textures
void forget_all();                              // everything is read from guest memory again (after queue::wait)
id<MTLTexture> nothing();                       // 1 x 1, for unused bindings
} // namespace textures
} // namespace gpu
