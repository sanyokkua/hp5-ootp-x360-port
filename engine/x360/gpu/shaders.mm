// SPDX-License-Identifier: MIT
#import "pipeline_build.h"
#import "prepared.h"
#import "stats.h"
#include "../x360.h"
#include "draw_state.h"
#include "guest_pages.h"
#import "metal_queue.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace gpu::shaders
{
struct Function { std::once_flag once; id<MTLFunction> function; };
struct Pipeline
{
    PipelineKey key;
    const Shader *vertex, *pixel;
    std::shared_ptr<Function> vertex_function, pixel_function;
    std::atomic<int> state{0};                  // 0 queued, 1 ready, 2 failed
    id<MTLRenderPipelineState> object;
    uint64_t queued = 0, begun = 0, functions = 0, done = 0;    // when, for the log
};

namespace
{
struct KeyHash { size_t operator()(const PipelineKey &k) const { return pages::content_hash(&k, sizeof k); } };

// Of the command processor's thread.
std::unordered_map<uint64_t, std::unique_ptr<Shader>> known;
std::unordered_map<PipelineKey, std::unique_ptr<Pipeline>, KeyHash> pipelines;
std::unordered_map<uint64_t, std::shared_ptr<Function>> functions;          // by shader and variant
std::unordered_map<std::string, id<MTLComputePipelineState>> kernels;
std::unordered_map<uint64_t, id<MTLRenderPipelineState>> clears;
id<MTLLibrary> own_library;
FILE *list;

std::mutex lock;
std::condition_variable work, finished;
std::deque<Pipeline *> jobs;
std::vector<std::thread> workers;
bool quitting;
std::atomic<size_t> unfinished;

// What prepare() made. `lock` does not cover it: written by start(), read afterwards.
struct Archive { id<MTLBinaryArchive> binaries; id<MTLLibrary> library; };
std::vector<Archive> archives;
std::unordered_map<PipelineKey, uint16_t, KeyHash> prepared_keys;
std::vector<DiscShader> originals;
std::unordered_map<uint64_t, std::unique_ptr<Shader>> loaded;               // by the code the game gave; `known` holds the restored one
size_t used, compiled;                                                      // since the game runs
bool playing;

// The pipeline out of the archives; false: it is not there.
bool take_prepared(Pipeline &p)
{
    const auto at = prepared_keys.find(p.key);
    if (at == prepared_keys.end()) return false;
    const Archive &a = archives[at->second];
    id<MTLFunction> vertex = [a.library newFunctionWithName:function_name(function_id(p.key, false), false)];
    id<MTLFunction> pixel = p.pixel ? [a.library newFunctionWithName:function_name(function_id(p.key, true), true)] : nil;
    if (!vertex || (p.pixel && !pixel)) return false;
    MTLRenderPipelineDescriptor *d = describe(p.key, vertex, pixel);
    d.binaryArchives = @[a.binaries];
    p.object = [queue::device() newRenderPipelineStateWithDescriptor:d options:MTLPipelineOptionFailOnBinaryArchiveMiss reflection:nil error:nil];
    return p.object != nil;
}

void make(Pipeline &p)
{
    std::call_once(p.vertex_function->once, [&] { p.vertex_function->function = compile_function(queue::device(), p.vertex->code, p.vertex->info, p.key); });
    if (p.pixel) std::call_once(p.pixel_function->once, [&] { p.pixel_function->function = compile_function(queue::device(), p.pixel->code, p.pixel->info, p.key); });
    p.functions = stats::now();
    if (!p.vertex_function->function || (p.pixel && !p.pixel_function->function)) return;
    NSError *e = nil;
    p.object = [queue::device() newRenderPipelineStateWithDescriptor:describe(p.key, p.vertex_function->function, p.pixel ? p.pixel_function->function : nil) error:&e];
    if (!p.object) x360_log("gpu", "no pipeline of %016llx + %016llx: %s", p.key.vertex, p.key.pixel, e.localizedDescription.UTF8String);
}

void worker()
{
    pthread_setname_np("gpu pipelines");
    for (;;)
    {
        Pipeline *p;
        {
            std::unique_lock guard(lock);
            work.wait(guard, [] { return quitting || !jobs.empty(); });
            if (quitting) return;
            p = jobs.front(), jobs.pop_front();
        }
        p->begun = stats::now();
        @autoreleasepool { make(*p); }
        p->done = stats::now();
        {
            std::lock_guard guard(lock);
            p->state.store(p->object ? 1 : 2, std::memory_order_release);
            unfinished--;
        }
        finished.notify_all();
    }
}

std::shared_ptr<Function> function_for(const PipelineKey &k, bool pixel)
{
    auto &f = functions[function_id(k, pixel)];
    if (!f) f = std::make_shared<Function>();
    return f;
}

const Shader *add_shader(bool pixel, uint64_t hash, std::vector<uint32_t> code)
{
    auto s = std::make_unique<Shader>();
    s->hash = hash, s->pixel = pixel, s->code = std::move(code);
    s->info = shader_analyse(s->code.data(), s->code.size(), pixel);
    const ShaderInfo &i = s->info;
    if (!i.problem.empty()) x360_log("gpu", "%s shader %016llx: %s", pixel ? "pixel" : "vertex", hash, i.problem.c_str());
    if (i.memory_export) x360_log("gpu", "shader %016llx exports to memory", hash);
    if (i.exports_depth) x360_log("gpu", "shader %016llx exports depth", hash);
    if (i.exports_point_size) x360_log("gpu", "shader %016llx exports a point size", hash);
    s->constant_count = i.relative_constants ? 256 : 0;
    for (int w = 3; w >= 0 && !s->constant_count; w--)
        if (i.constants_used[w]) s->constant_count = (uint32_t)(w * 64 + 64 - __builtin_clzll(i.constants_used[w]));
    s->stream_count = s->texture_count = 0;
    for (const ShaderStreamUse &u : i.streams) s->stream_count = std::max(s->stream_count, u.constant + 1u);
    for (const ShaderTextureUse &u : i.textures) s->texture_count = std::max(s->texture_count, u.constant + 1u);
    return (known[hash] = std::move(s)).get();
}

// ---- the list of what was needed, for the next start --------------------------------------------------------------------
constexpr uint32_t LIST_MAGIC = 0x58474C00 + 3 + sizeof(PipelineKey);
enum : uint32_t { RECORD_VERTEX, RECORD_PIXEL, RECORD_PIPELINE };

void remember(uint32_t kind, uint64_t hash, const void *data, uint32_t bytes)
{
    if (!list) return;
    fwrite(&kind, 4, 1, list), fwrite(&bytes, 4, 1, list), fwrite(&hash, 8, 1, list), fwrite(data, 1, bytes, list);
    fflush(list);
}

Pipeline *add_pipeline(const PipelineKey &key, bool wanted)     // wanted: by a draw, now; else ahead of one
{
    auto &slot = pipelines[key];
    if (slot) return slot.get();
    slot = std::make_unique<Pipeline>();
    Pipeline *p = slot.get();
    p->key = key, p->queued = stats::now();
    p->vertex = known.at(key.vertex).get(), p->vertex_function = function_for(key, false);
    p->pixel = key.pixel ? known.at(key.pixel).get() : nullptr;
    if (p->pixel) p->pixel_function = function_for(key, true);
    @autoreleasepool
    {
        if (take_prepared(*p))
        {
            p->state = 1, used++;
            if (const uint64_t took = stats::now() - p->queued; took > 5'000'000) x360_log("gpu", "a prepared pipeline took %llu us to load", took / 1000);
            return p;
        }
    }
    if (playing && wanted)
    {
        compiled++;
        x360_log("gpu", "compiled during play (%zu): %016llx + %016llx, blend %08X %08X, mask %X, formats %u %u, depth %d, samples %d, targets %X, tests %d, plain %d, points %d, generated %d, inputs %X", compiled,
                 key.vertex, key.pixel, key.blend[0], key.blend[1], key.write_mask, key.colour_format[0], key.colour_format[1], key.depth, key.samples, key.colour_targets, key.alpha_test,
                 key.plain_textures, key.points, key.param_gen, key.interpolators);
    }
    if (wanted) remember(RECORD_PIPELINE, pages::content_hash(&key, sizeof key), &key, sizeof key);
    {
        std::lock_guard guard(lock);
        if (wanted) jobs.push_front(p);
        else jobs.push_back(p);
        unfinished++;
    }
    work.notify_one();
    return p;
}

void open_list(const std::string &path)
{
    Cache cache;
    read_cache(path, cache);
    for (CachedShader &c : cache.shaders) if (!known.count(c.hash)) add_shader(c.pixel, c.hash, std::move(c.code));
    for (const PipelineKey &k : cache.pipelines)
        if (known.count(k.vertex) && (!k.pixel || known.count(k.pixel))) add_pipeline(k, false);
    if (cache.good) truncate(path.c_str(), cache.good);
    list = fopen(path.c_str(), cache.good ? "ab" : "wb");
    if (list && !cache.good) fwrite(&LIST_MAGIC, 4, 1, list), fflush(list);
    if (!cache.pipelines.empty()) x360_log("gpu", "%zu pipelines of earlier starts", cache.pipelines.size());
}

// What prepare_now() was given, taken over by the thread that draws.
std::mutex handed_lock;
std::vector<DrawRecipe> handed;
std::atomic<bool> any_handed{false};
void take_handed()
{
    std::vector<DrawRecipe> recipes;
    { std::lock_guard guard(handed_lock); recipes.swap(handed), any_handed = false; }
    for (DrawRecipe &recipe : recipes)
    {
        for (DiscShader &s : recipe.originals) if (std::find(originals.begin(), originals.end(), s) == originals.end()) originals.push_back(std::move(s));
        for (const DrawPair &pair : recipe.pairs)
            for (const bool pixel : {false, true})
                if (const auto &code = pixel ? pair.pixel : pair.vertex; !code.empty())
                    if (const uint64_t hash = shader_hash(code.data(), code.size(), pixel); !known.count(hash)) add_shader(pixel, hash, code);
        size_t added = 0;
        for (const PipelineKey &k : keys_of(recipe)) if (!pipelines.count(k)) add_pipeline(k, false), added++;
        x360_log("gpu", "%zu pipelines for shaders the game made itself, compiled behind it", added);
    }
}

} // namespace

bool read_cache(const std::string &path, Cache &cache)
{
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    uint32_t magic = 0;
    if (fread(&magic, 4, 1, f) == 1 && magic == LIST_MAGIC)
    {
        cache.good = 4;
        for (;;)
        {
            uint32_t head[2];
            uint64_t hash;
            if (fread(head, 4, 2, f) != 2 || fread(&hash, 8, 1, f) != 1 || head[1] > 1 << 20 || head[1] % 4) break;
            std::vector<uint32_t> data(head[1] / 4);
            if (fread(data.data(), 1, head[1], f) != head[1]) break;
            if (head[0] == RECORD_PIPELINE)
            {
                if (head[1] != sizeof(PipelineKey) || hash != pages::content_hash(data.data(), head[1])) break;
                memcpy(&cache.pipelines.emplace_back(), data.data(), sizeof(PipelineKey));
            }
            else
            {
                const bool pixel = head[0] == RECORD_PIXEL;
                if (hash != shader_hash(data.data(), data.size(), pixel)) break;
                cache.shaders.push_back({hash, pixel, std::move(data)});
            }
            cache.good = ftell(f);
        }
    }
    fclose(f);
    return cache.good != 0;
}

bool start(const std::string &cache_dir, std::string &error)
{
    NSError *e = nil;
    PreparedIndex index;
    const std::string folder = cache_dir + "/prepared";
    if (!cache_dir.empty() && read_prepared(folder, index) && index.stamp == prepared_stamp(queue::device()))
    {
        const uint64_t from = stats::now();
        archives.resize(index.archives);
        Archive *const opened = archives.data();
        dispatch_apply(index.archives, DISPATCH_APPLY_AUTO, ^(size_t i) {
            NSURL *at = [NSURL fileURLWithPath:@((folder + "/" + std::to_string(i) + ".metalarchive").c_str())];
            MTLBinaryArchiveDescriptor *d = [MTLBinaryArchiveDescriptor new];
            d.url = at;
            NSError *problem = nil;
            opened[i] = {[queue::device() newBinaryArchiveWithDescriptor:d error:&problem], [queue::device() newLibraryWithURL:at error:&problem]};
            if (!opened[i].binaries || !opened[i].library) x360_log("gpu", "a prepared archive cannot be used: %s", problem.localizedDescription.UTF8String);
        });
        bool good = [archives.back().library newFunctionWithName:@"untile"] != nil;
        for (const Archive &a : archives) good = good && a.binaries && a.library;
        if (!good)                                              // everything is compiled as it comes, and prepared again before the next menu
        {
            x360_log("gpu", "the prepared archives are damaged");
            archives.clear(), index = {}, unlink((folder + "/index.bin").c_str());
        }
        for (size_t i = 0; i < index.keys.size(); i++) prepared_keys[index.keys[i]] = index.archive_of[i];
        originals = std::move(index.originals);
        if (!archives.empty() && !getenv("X360_GPU_ANY_PROGRAM")) own_library = archives.back().library;       // another build's may lack a kernel
        if (!archives.empty()) x360_log("gpu", "%zu prepared pipelines, opened in %llu ms", prepared_keys.size(), (stats::now() - from) / 1000000);
    }
    if (!own_library) own_library = [queue::device() newLibraryWithSource:@(kernel_source) options:compile_options() error:&e];
    if (!own_library) return error = std::string("our own shaders do not compile: ") + e.localizedDescription.UTF8String, false;
    quitting = false;
    const unsigned n = std::clamp(std::thread::hardware_concurrency() / 2, 2u, 6u);
    for (unsigned i = 0; i < n; i++) workers.emplace_back(worker);
    if (!cache_dir.empty()) open_list(cache_dir + "/gpu_pipelines.bin");
    return true;
}

void stop()
{
    { std::lock_guard guard(lock); quitting = true, jobs.clear(); }
    work.notify_all();
    for (std::thread &t : workers) t.join();
    workers.clear(), pipelines.clear(), functions.clear(), known.clear(), kernels.clear(), clears.clear();
    loaded.clear(), archives.clear(), prepared_keys.clear(), originals.clear();
    { std::lock_guard guard(handed_lock); handed.clear(), any_handed = false; }
    if (used + compiled) x360_log("gpu", "pipelines: %zu were prepared, %zu compiled during play", used, compiled);
    used = compiled = 0, playing = false;
    unfinished = 0;
    if (list) fclose(list), list = nullptr;
    own_library = nil;
}

const Shader *load(bool pixel, const uint8_t *guest, uint32_t dwords)
{
    if (!dwords) return nullptr;
    if (any_handed) take_handed();
    // The hash is of host-order words, so that the list can check it; the lowest bit tells the kind.
    static std::vector<uint32_t> code;
    code.resize(dwords);
    for (uint32_t i = 0; i < dwords; i++)
    {
        uint32_t v;
        memcpy(&v, guest + (size_t)i * 4, 4);
        code[i] = __builtin_bswap32(v);
    }
    const uint64_t hash = shader_hash(code.data(), dwords, pixel);
    if (const auto at = loaded.find(hash); at != loaded.end()) return at->second->info.valid ? at->second.get() : nullptr;
    // Direct3D changed the vertex shader for this layout and pixel shader: back to the disc's own, which the pipelines are made from.
    std::vector<uint32_t> whole = without_rest(pixel ? code : normal_form(code));
    if (const DiscShader *o = pixel ? nullptr : find_original(whole, originals)) whole = restored(whole, *o);
    const uint64_t known_as = shader_hash(whole.data(), whole.size(), pixel);
    const auto at = known.find(known_as);
    const Shader *s = at != known.end() ? at->second.get() : nullptr;
    if (!s)
    {
        remember(pixel ? RECORD_PIXEL : RECORD_VERTEX, known_as, whole.data(), (uint32_t)whole.size() * 4);
        s = add_shader(pixel, known_as, std::move(whole));
    }
    auto own = std::make_unique<Shader>(*s);
    if (!pixel) own->info.streams = shader_analyse(code.data(), code.size(), false).streams;    // with their strides
    if (!pixel && s->info.valid && !(own->open_code = open_form(s->code, own->rows)).empty()) own->open = shader_hash(own->open_code.data(), own->open_code.size(), false);
    s = (loaded[hash] = std::move(own)).get();
    return s->info.valid ? s : nullptr;
}

Pipeline *pipeline(const PipelineKey &key, const Shader &vertex)
{
    const auto ready = [](const PipelineKey &k) { return prepared_keys.count(k) || pipelines.count(k); };
    if (ready(key)) return add_pipeline(key, true);
    for (const uint64_t form : {key.vertex, vertex.open})       // the code for this layout, or for every layout
        for (uint8_t plain : {1, 0})                            // the general texture code reads plain ones as well
        {
            PipelineKey k = key;
            k.vertex = form, k.plain_textures = plain;
            if (!form || plain > key.plain_textures || !ready(k)) continue;
            if (!known.count(form)) add_shader(false, form, vertex.open_code);
            return add_pipeline(k, true);
        }
    return add_pipeline(key, true);
}
bool is_open(const Pipeline *p) { return p->vertex->info.open_layout; }

void play()
{
    const uint64_t from = stats::now();
    { std::unique_lock guard(lock); finished.wait(guard, [] { return !unfinished; }); }
    if (const uint64_t ms = (stats::now() - from) / 1000000; ms > 20) x360_log("gpu", "what earlier starts lacked was compiled in %llu ms", ms);
    for (NSString *name in own_library.functionNames)
        if ([own_library newFunctionWithName:name].functionType == MTLFunctionTypeKernel) kernel(name.UTF8String);
    playing = true;
}

id<MTLRenderPipelineState> state(Pipeline *p, bool wait)
{
    int s = p->state.load(std::memory_order_acquire);
    if (!s && wait)
    {
        std::unique_lock guard(lock);
        for (auto it = jobs.begin(); it != jobs.end(); ++it)
            if (*it == p) { jobs.erase(it), jobs.push_front(p); break; }
        const stats::Timer timer(stats::PIPELINE_WAIT_NS);
        const uint64_t from = stats::now();
        const size_t queue = jobs.size();
        finished.wait(guard, [&] { return p->state.load() != 0; });
        s = p->state;
        if (const uint64_t waited = stats::now() - from; waited > 50'000'000)
            x360_log("gpu", "a draw waited %llu ms for its pipeline: queued %llu, source %llu, pipeline %llu ms; %zu others in the queue", waited / 1000000, (p->begun - p->queued) / 1000000,
                     (p->functions - p->begun) / 1000000, (p->done - p->functions) / 1000000, queue);
    }
    return s == 1 ? p->object : nil;
}

size_t waiting() { return unfinished; }

id<MTLComputePipelineState> kernel(const char *name)
{
    auto &k = kernels[name];
    if (k) return k;
    NSError *e = nil;
    id<MTLFunction> f = [own_library newFunctionWithName:@(name)];
    if (f)
    {
        MTLComputePipelineDescriptor *d = [MTLComputePipelineDescriptor new];
        d.computeFunction = f;
        if (!archives.empty()) d.binaryArchives = @[archives.back().binaries];
        k = [queue::device() newComputePipelineStateWithDescriptor:d options:MTLPipelineOptionNone reflection:nil error:&e];
    }
    if (!k) x360_fatal("gpu", "kernel %s: %s", name, e ? e.localizedDescription.UTF8String : "missing");
    return k;
}

id<MTLRenderPipelineState> clear_pipeline(const uint16_t colour_format[4], bool depth, int samples, bool colour)
{
    const uint16_t id[] = {colour_format[0], colour_format[1], colour_format[2], colour_format[3], depth, (uint16_t)samples, colour};
    auto &p = clears[pages::content_hash(id, sizeof id)];
    if (p) return p;
    MTLRenderPipelineDescriptor *d = describe_clear(own_library, colour_format, depth, samples, colour);
    if (!archives.empty()) d.binaryArchives = @[archives.back().binaries];
    NSError *e = nil;
    p = [queue::device() newRenderPipelineStateWithDescriptor:d error:&e];
    if (!p) x360_fatal("gpu", "clear pipeline: %s", e.localizedDescription.UTF8String);
    return p;
}

id<MTLRenderPipelineState> carry_pipeline(uint16_t format, int from_samples, int samples, uint16_t beside)
{
    const uint16_t id[] = {0xCA44, format, (uint16_t)from_samples, (uint16_t)samples, beside};
    auto &p = clears[pages::content_hash(id, sizeof id)];
    if (p) return p;
    MTLRenderPipelineDescriptor *d = describe_carry(own_library, format, from_samples, samples, beside);
    if (!archives.empty()) d.binaryArchives = @[archives.back().binaries];
    NSError *e = nil;
    p = [queue::device() newRenderPipelineStateWithDescriptor:d error:&e];
    if (!p) x360_fatal("gpu", "carry pipeline: %s", e.localizedDescription.UTF8String);
    return p;
}
} // namespace gpu::shaders

void gpu::prepare_now(DrawRecipe recipe)
{
    std::lock_guard guard(shaders::handed_lock);
    shaders::handed.push_back(std::move(recipe)), shaders::any_handed = true;
}
