// SPDX-License-Identifier: MIT
// The console's 10 MB of render target memory: each way a game lays pixels over it becomes a host texture of its own. What
// joins them again is what was written last to each EDRAM tile: a clear reaches every layout over it.
#pragma once
#import <Metal/Metal.h>
#include "draw_state.h"
#import "textures.h"

namespace gpu
{
struct Surface;

namespace edram
{
struct Target { Surface *colour[4] = {}; Surface *depth = nullptr; };

void start();
void stop();
void begin_frame(uint32_t frame);

int samples_for(const SurfaceLayout &layout, int scale);         // host samples
int scale_for(const SurfaceLayout &layout);                     // internal resolution factor
// The surface of a layout, made when new. `merged`: it holds the whole picture of a tiled scene, `tile` is one tile's size.
Surface *surface(const SurfaceLayout &layout, bool merged, const Rect &tile);
Surface *known(const SurfaceLayout &layout);                    // null when there is none yet
void size(const Surface *s, int &width, int &height);
struct Pixels { id<MTLTexture> texture; int scale, samples; };
bool pixels(const Surface *s, Pixels &out);                     // false: nothing is drawn in it, or a clear still waits

// Opens a render pass on these surfaces, or goes on with the open one when it holds them all. Applies clears that wait.
struct Pass
{
    id<MTLRenderCommandEncoder> encoder;
    bool fresh;                                                 // a new encoder: nothing is bound
    int width, height, scale, samples;                          // guest pixels
    uint16_t colour_format[4];
    bool depth;
    int slot[4];
};
// Direct3D clears a large target as one of half the size with 4 samples. When these layouts (colour and depth; either may be null) are only
// ever used so, they become those of the large target itself, which saves the passes between the two. clears: the draw can be such a clear.
bool clears_larger(SurfaceLayout *colour, SurfaceLayout *depth, bool clears);
const Pass &open_pass(const Target &target, int width, int height, id<MTLBuffer> visibility, bool with_partner = true);    // with_partner: a colour alone may bring the depth it was last used with
void drew(const Target &target, uint32_t colour_mask, bool depth, bool stencil);   // these surfaces are the newest content of their tiles

void resolve(const uint32_t *r, const ResolveInfo &info, TilePass pass, const Rect &tile);
// A copy whose picture is the surface's texture itself reaches the console's memory (and the 1x picture) only here: before
// something reads that range, and before the work goes to the GPU. One that is copied over whole until then never does.
void write_back(uint32_t start = 0, uint32_t bytes = ~0u);
// A resolved picture shows this texture: nothing is drawn to it until the picture gives it back.
void hold(const TargetTexture &texture);
void give_back(const TargetTexture &texture);
void forget_all();
size_t held_bytes();                                            // surfaces, and textures of theirs that came back from pictures
const char *format_name(uint32_t format);
} // namespace edram
} // namespace gpu
