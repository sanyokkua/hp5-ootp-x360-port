// SPDX-License-Identifier: MIT
#import "pipeline_build.h"
#import "prepared.h"
#include "archive_folder.h"
#include "../x360.h"
#include "draw_state.h"
#include "guest_pages.h"
#include <filesystem>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mutex>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace fs = std::filesystem;

namespace gpu
{
__attribute__((weak)) bool port_draw_recipe(const std::string &, const std::string &, DrawRecipe &, std::string &error) { return error = "this port prepares nothing", false; }

namespace
{
constexpr uint32_t INDEX_MAGIC = 0x58475003;
// What colour surfaces are on the host (edram.mm, host_format()). Other formats are compiled when they come.
struct Format { uint16_t format; uint8_t bit; };                // bit: in DrawStates::formats
std::vector<Format> colour_formats(const DrawRecipe &recipe)
{
    std::vector<Format> formats = {{(uint16_t)MTLPixelFormatRGBA8Unorm, 1}, {(uint16_t)MTLPixelFormatRG16Float, 4}};
    if (recipe.float_scene) formats.push_back({(uint16_t)MTLPixelFormatRGBA16Float, 2});
    if (recipe.ten_bit) formats.push_back({(uint16_t)MTLPixelFormatRGB10A2Unorm, 8});
    return formats;
}
struct KeyHash { size_t operator()(const PipelineKey &k) const { return pages::content_hash(&k, sizeof k); } };
using KeySet = std::unordered_set<PipelineKey, KeyHash>;

struct Described { uint64_t hash; ShaderInfo info; const std::vector<uint32_t> *code; };
Described described(const std::vector<uint32_t> &code, bool pixel) { return {shader_hash(code.data(), code.size(), pixel), shader_analyse(code.data(), code.size(), pixel), &code}; }

// The keys of a pair whose passes name their states. `k`: the pair's own part.
void keys_of_passes(const PipelineKey &k, const Described &p, const DrawPair &pair, const std::vector<uint16_t> &formats, std::vector<PipelineKey> &keys)
{
    for (const DrawPass &pass : pair.passes)
    {
        const bool colour = p.info.colour_exports & 1;
        PipelineKey c = k;
        c.depth = 1, c.alpha_test = pass.alpha_test && colour;
        PipelineKey none = c;                                   // nothing of the colour is kept: the renderer leaves the pixel shader out where it can
        if (!c.alpha_test && !p.info.kills && !p.info.exports_depth) none = {.vertex = k.vertex, .depth = 1, .rectangle = k.rectangle};
        if (colour) c.blend[0] = pass.blend, c.write_mask = pass.write_mask, c.colour_targets = 1;
        for (uint8_t samples : {1, 2, 4})
        {
            if (!(pair.states.samples & samples)) continue;
            none.samples = c.samples = samples;
            none.colour_format[0] = 0, keys.push_back(none);    // shadow maps
            for (uint16_t format : formats)
                if (colour && pass.write_mask) c.colour_format[0] = format, keys.push_back(c);
                else none.colour_format[0] = format, keys.push_back(none);
        }
    }
}

// Every state a pair may be drawn in. The renderer's rules (draw() in renderer.mm) say which keys can come up at all.
void keys_of_pair(const Described &v, const Described *p, const DrawPair &pair, const std::vector<uint32_t> &blends, const std::vector<Format> &every, std::vector<PipelineKey> &keys)
{
    const DrawStates &can = pair.states;
    PipelineKey base;
    base.vertex = v.hash, base.rectangle = pair.rectangle;
    std::vector<uint16_t> formats;
    for (const Format &f : every) if (can.formats & f.bit) formats.push_back(f.format);
    const auto only_depth = [&](PipelineKey k) {                // the scene's depth pass, with or without a colour target; shadow maps
        for (uint8_t samples : {1, 2, 4})
        {
            if (!can.depth_only || !(can.samples & samples)) continue;
            k.samples = samples, k.depth = 1, k.colour_format[0] = 0, keys.push_back(k);
            for (uint16_t format : formats) k.colour_format[0] = format, keys.push_back(k);
        }
    };
    if (!p || pair.passes.empty()) only_depth(base);
    if (can.points) { PipelineKey points = base; points.points = 1, only_depth(points); }
    if (!p) return;
    PipelineKey k = base;
    k.pixel = p->hash, k.interpolators = v.info.interpolators & p->info.interpolators, k.plain_textures = !can.any_texture;
    std::fill_n(k.blend, 4, NO_BLEND);
    if (pair.generated >= 0) k.param_gen = 1, k.param_gen_register = (uint8_t)pair.generated;
    if (!pair.passes.empty()) return keys_of_passes(k, *p, pair, formats, keys);
    const bool tests = p->info.colour_exports & 1 && can.alpha_test;
    if (p->info.kills || p->info.exports_depth) only_depth(k);
    if (tests) k.alpha_test = 1, only_depth(k), k.alpha_test = 0;
    if (!p->info.colour_exports) return;
    const uint8_t no_depth = p->info.exports_depth ? NO_DEPTH_TARGET : 0;
    for (uint16_t format : formats)
        for (size_t i = 0; i < blends.size() * (tests + 1); i++)
        {
            k.colour_format[0] = format, k.alpha_test = i % (tests + 1), k.blend[0] = blends[i / (tests + 1)];
            for (uint8_t depth : {1, 0})
                for (uint8_t samples : {1, 2, 4})
                    for (uint16_t mask : {7, 15, 8})
                        if (can.depth >> depth & 1 && can.samples & samples && can.masks & (mask == 7 ? 1 : mask == 15 ? 2 : 4))
                            k.samples = samples, k.write_mask = mask, k.depth = depth, k.colour_targets = 1 | (depth ? 0 : no_depth), keys.push_back(k);
        }
    if (p->info.colour_exports & 2)                             // two full-screen pictures at once
    {
        static const std::vector<uint32_t> none = {NO_BLEND};
        for (uint16_t format : formats)
            for (uint32_t blend : pair.blends.empty() ? none : pair.blends)
                for (uint32_t second : pair.second_blends.empty() ? none : pair.second_blends)
                    for (uint8_t depth : {0, 1})
                        if (can.depth >> depth & 1)
                            k.colour_format[0] = k.colour_format[1] = format, k.alpha_test = 0, k.blend[0] = blend, k.blend[1] = second, k.samples = 1, k.depth = depth, k.colour_targets = 3 | (depth ? 0 : no_depth), k.write_mask = 0xFF, keys.push_back(k);
    }
}

std::string file(const std::string &folder, uint32_t archive) { return folder + "/" + std::to_string(archive) + ".metalarchive"; }

// ---- the index file: whole vectors, each with its size before it ----
template <typename T> void put(FILE *f, const std::vector<T> &v)
{
    const uint64_t n = v.size();
    fwrite(&n, 8, 1, f), fwrite(v.data(), sizeof(T), n, f);
}
template <typename T> bool get(FILE *f, std::vector<T> &v)
{
    uint64_t n = 0;
    struct stat status;
    if (fread(&n, 8, 1, f) != 1 || fstat(fileno(f), &status) || n > (uint64_t)std::max<off_t>(0, status.st_size - ftello(f)) / sizeof(T)) return false;
    v.resize(n);
    return fread(v.data(), sizeof(T), n, f) == n;
}

struct Failure
{
    std::mutex lock;
    std::string text;
    std::atomic<bool> stop{false};
    void set(const std::string &t) { std::lock_guard guard(lock); if (text.empty()) text = t; stop = true; }
};
} // namespace

std::vector<PipelineKey> keys_of(const DrawRecipe &recipe)
{
    std::vector<PipelineKey> all, keys;
    const std::vector<Format> formats = colour_formats(recipe);
    for (const DrawPair &pair : recipe.pairs)
    {
        const Described v = described(pair.vertex, false), p = pair.pixel.empty() ? Described{} : described(pair.pixel, true);
        size_t first = all.size();
        if (v.info.valid) keys_of_pair(v, p.info.valid ? &p : nullptr, pair, pair.blends.empty() ? recipe.blends : pair.blends, formats, all);
        const bool scene = pair.pixel.empty() || !pair.passes.empty();
        for (size_t end = all.size(); recipe.clip_planes && scene && first < end; first++)      // once more, in a mirror
            if (PipelineKey cut = all[first]; cut.samples == 4) cut.clip_planes = recipe.clip_planes, all.push_back(cut);
    }
    KeySet seen;
    for (const PipelineKey &k : all) if (seen.insert(k).second) keys.push_back(k);
    return keys;
}

std::string prepared_stamp(id<MTLDevice> device)
{
    std::string id;
    const mach_header_64 *head = (const mach_header_64 *)_dyld_get_image_header(0);     // of the program: another build translates anew
    const uint8_t *at = (const uint8_t *)(head + 1);
    for (uint32_t i = 0; i < head->ncmds; at += ((const load_command *)at)->cmdsize, i++)
        if (((const load_command *)at)->cmd == LC_UUID)
            for (uint8_t byte : ((const uuid_command *)at)->uuid) id += "0123456789abcdef"[byte >> 4], id += "0123456789abcdef"[byte & 15];
    if (getenv("X360_GPU_ANY_PROGRAM")) id = "any";             // for development: another build uses what an earlier one prepared
    char system[64] = "";
    size_t size = sizeof system;
    sysctlbyname("kern.osversion", system, &size, nullptr, 0);
    const char *cold = getenv("X360_GPU_COLD");                                         // see function_name()
    if (gpu_options.only_chosen_samples) id += " " + std::to_string(gpu_options.least_samples);
    return id + " " + system + " " + device.name.UTF8String + (cold ? std::string(" ") + cold : "");
}

bool write_prepared(const std::string &folder, const PreparedIndex &index)
{
    FILE *f = fopen((folder + "/index.bin").c_str(), "wb");
    if (!f) return false;
    fwrite(&INDEX_MAGIC, 4, 1, f), fwrite(&index.archives, 4, 1, f);
    put(f, std::vector<char>(index.stamp.begin(), index.stamp.end())), put(f, index.keys), put(f, index.archive_of), put(f, index.sizes);
    const uint64_t n = index.originals.size();
    fwrite(&n, 8, 1, f);
    for (const DiscShader &s : index.originals) put(f, s.code);
    const bool good = !ferror(f);
    return !fclose(f) && good;
}

bool read_prepared(const std::string &folder, PreparedIndex &index)
{
    index = {};
    FILE *f = fopen((folder + "/index.bin").c_str(), "rb");
    if (!f) return false;
    uint32_t magic = 0;
    uint64_t n = 0;
    std::vector<char> stamp;
    bool good = fread(&magic, 4, 1, f) == 1 && magic == INDEX_MAGIC && fread(&index.archives, 4, 1, f) == 1 && index.archives && index.archives <= 1 << 14 && get(f, stamp) &&
                get(f, index.keys) && get(f, index.archive_of) && get(f, index.sizes) && index.sizes.size() == index.archives && index.keys.size() == index.archive_of.size() && fread(&n, 8, 1, f) == 1 && n < 1 << 16;
    index.originals.resize(good ? n : 0);
    for (DiscShader &s : index.originals) good = good && get(f, s.code);
    for (uint16_t a : index.archive_of) good = good && a < index.archives;
    index.stamp.assign(stamp.begin(), stamp.end());
    fclose(f);
    return good;
}

bool prepared(void *metal_device, const std::string &cache_dir)
{
    PreparedIndex index;
    const std::string folder = cache_dir + "/prepared";
    std::error_code ec;
    if (!read_prepared(folder, index) || index.stamp != prepared_stamp((__bridge id<MTLDevice>)metal_device)) return false;
    for (uint32_t i = 0; i < index.archives; i++) if (fs::file_size(file(folder, i), ec) != index.sizes[i] || ec) return false;
    return true;
}

// An empty archive with its mark, by which `folder` knows Metal's working folder for it. Without the mark the folder stays; the archive is as good.
static id<MTLBinaryArchive> new_archive(id<MTLDevice> device, ArchiveFolder &folder, NSError **error)
{
    static std::atomic<uint32_t> count{0};
    id<MTLBinaryArchive> archive = [device newBinaryArchiveWithDescriptor:[MTLBinaryArchiveDescriptor new] error:error];
    if (!archive) return nil;
    const std::string mark = "mark_" + std::to_string(getpid()) + "_" + std::to_string(clock_gettime_nsec_np(CLOCK_REALTIME)) + "_" + std::to_string(count++);
    NSError *e = nil;
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [[device newLibraryWithSource:@(("vertex void " + mark + "() {}").c_str()) options:nil error:&e] newFunctionWithName:@(mark.c_str())];
    d.rasterizationEnabled = NO;
    folder.before_mark();
    if (!d.vertexFunction || ![archive addRenderPipelineFunctionsWithDescriptor:d error:&e] || !folder.find(mark))
        x360_log("gpu", "Metal's working folder for an archive was not found: %s", e ? e.localizedDescription.UTF8String : "no new one with its mark");
    return archive;
}

bool prepare(void *metal_device, const DrawRecipe &recipe, const std::string &cache_dir, const Progress &progress, std::string &error)
{
    id<MTLDevice> device = (__bridge id<MTLDevice>)metal_device;
    const std::string folder = cache_dir + "/prepared", fresh = folder + ".new", old = folder + ".old";
    std::error_code ec;
    fs::create_directories(cache_dir, ec);
    struct Lock                                                 // one at a time: two starts, or the installer and a start
    {
        int file;
        ~Lock() { if (file >= 0) close(file); }
    } one{open((folder + ".lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0644)};
    while (one.file >= 0 && flock(one.file, LOCK_EX | LOCK_NB)) if (usleep(200'000); !progress(0)) return error = "stopped", false;
    fs::remove_all(fresh, ec), fs::create_directories(fresh, ec);
    if (ec) return error = "The folder " + fresh + " could not be made.", false;

    std::unordered_map<uint64_t, Described> shaders;
    for (const DrawPair &pair : recipe.pairs)
        for (bool pixel : {false, true})
            if (const auto &code = pixel ? pair.pixel : pair.vertex; !code.empty())
                if (Described d = described(code, pixel); !shaders.count(d.hash))
                {
                    if (!d.info.valid) x360_log("gpu", "a shader of the disc cannot be translated: %s", d.info.problem.c_str());
                    shaders.emplace(d.hash, std::move(d));
                }
    // A job is all pipelines of one pixel shader, or of one vertex shader alone: they share its functions. Vertex functions serve many jobs.
    std::vector<std::vector<PipelineKey>> jobs;
    const std::vector<PipelineKey> keys = keys_of(recipe);
    std::unordered_map<uint64_t, size_t> job_of;
    for (const PipelineKey &k : keys)
    {
        const auto [at, added] = job_of.try_emplace(k.pixel ? k.pixel : k.vertex, jobs.size());
        if (added) jobs.emplace_back();
        jobs[at->second].push_back(k);
    }
    if (const char *part = getenv("X360_GPU_PREPARE_PART"); part && atoi(part) > 1)     // for measuring: every Nth job only
    {
        size_t n = 0, kept = 0;
        for (auto &job : jobs) if (n++ % (size_t)atoi(part) == 0) std::swap(jobs[kept++], job);
        jobs.resize(kept);
    }
    std::sort(jobs.begin(), jobs.end(), [](const auto &a, const auto &b) { return a.size() > b.size(); });

    const uint32_t count = std::clamp(std::thread::hardware_concurrency(), 2u, 16u);
    Failure failure;
    using Functions = std::unordered_map<uint64_t, id<MTLFunction>>;
    const auto want = [&](const PipelineKey &k, bool pixel) { const Described &d = shaders.at(pixel ? k.pixel : k.vertex); return Wanted{d.code, &d.info, k}; };
    constexpr size_t TOGETHER = 8;                              // shaders in one source: 32 take no less time each
    // The vertex functions first: they serve many jobs.
    Functions vertex_functions;
    std::vector<Wanted> vertices;
    for (const auto &job : jobs)
        for (const PipelineKey &k : job)
            if (vertex_functions.try_emplace(function_id(k, false)).second) vertices.push_back(want(k, false));
    std::vector<id<MTLFunction>> made_vertices(vertices.size());
    {
        std::atomic<size_t> next{0};
        std::vector<std::thread> workers;
        for (uint32_t w = 0; w < count; w++)
            workers.emplace_back([&] {
                for (size_t from; !failure.stop && (from = next.fetch_add(TOGETHER)) < vertices.size();)
                    @autoreleasepool
                    {
                        const size_t to = std::min(from + TOGETHER, vertices.size());
                        const std::vector<id<MTLFunction>> made = compile_functions(device, {vertices.begin() + (long)from, vertices.begin() + (long)to});
                        std::copy(made.begin(), made.end(), made_vertices.begin() + (long)from);
                        if (!progress(0)) failure.set("stopped");
                    }
            });
        for (std::thread &t : workers) t.join();
    }
    for (size_t i = 0; i < vertices.size(); i++) vertex_functions[function_id(vertices[i].key, false)] = made_vertices[i];
    PreparedIndex index;
    index.stamp = prepared_stamp(device), index.originals = recipe.originals;
    std::atomic<size_t> next{0};
    size_t made = 0;                                            // under failure.lock, as the index
    std::vector<std::thread> workers;
    for (uint32_t w = 0; w < count; w++)
        workers.emplace_back([&] {
            pthread_setname_np("gpu prepare");
            NSError *e = nil;
            int own = -1;                                       // the archive's number, from its first pipeline on: Metal writes no empty one
            uint32_t held = 0;                                  // pipelines in the open archive
            ArchiveFolder metals;
            id<MTLBinaryArchive> archive = nil;
            const auto write = [&] {
                if (!failure.stop && own >= 0 && ![archive serializeToURL:[NSURL fileURLWithPath:@(file(fresh, (uint32_t)own).c_str())] error:&e])
                    failure.set(std::string("The graphics could not be written: ") + e.localizedDescription.UTF8String);
                archive = nil, own = -1, held = 0;
                metals.remove();
            };
            for (size_t from; !failure.stop && (from = next.fetch_add(TOGETHER)) < jobs.size();)
                @autoreleasepool
                {
                    const size_t to = std::min(from + TOGETHER, jobs.size());
                    Functions functions;
                    std::vector<Wanted> pixels[2];              // by plain_textures
                    for (size_t j = from; j < to; j++)
                        for (const PipelineKey &k : jobs[j])
                            if (k.pixel && functions.try_emplace(function_id(k, true)).second) pixels[k.plain_textures != 0].push_back(want(k, true));
                    for (const std::vector<Wanted> &some : pixels)
                    {
                        const std::vector<id<MTLFunction>> made = compile_functions(device, some);
                        for (size_t i = 0; i < some.size(); i++) functions[function_id(some[i].key, true)] = made[i];
                    }
                    for (size_t j = from; j < to; j++)
                        for (const PipelineKey &k : jobs[j])
                        {
                            if (failure.stop) break;
                            id<MTLFunction> v = vertex_functions.at(function_id(k, false)), p = k.pixel ? functions.at(function_id(k, true)) : nil;
                            e = nil;
                            if (!archive) archive = new_archive(device, metals, &e);
                            if (!archive) { failure.set(std::string("No archive for the graphics could be made: ") + e.localizedDescription.UTF8String); break; }
                            const bool good = v && (p || !k.pixel) && [archive addRenderPipelineFunctionsWithDescriptor:describe(k, v, p) error:&e];
                            if (!good) x360_log("gpu", "not prepared: %016llx + %016llx: %s", k.vertex, k.pixel, e ? e.localizedDescription.UTF8String : "its shader does not compile");
                            {
                                std::lock_guard guard(failure.lock);
                                if (good && own < 0) own = (int)index.archives++;
                                if (good) index.keys.push_back(k), index.archive_of.push_back((uint16_t)own), held++;
                                if (++made % 32 == 0 && !progress((int)(made * 98 / keys.size()))) failure.text = "stopped", failure.stop = true;
                            }
                            if (held >= recipe.archive_pipelines) write();
                        }
                }
            write();
        });
    for (std::thread &t : workers) t.join();
    if (ArchiveFolder metals; !failure.stop)                    // our own kernels and clears
        @autoreleasepool
        {
            NSError *e = nil;
            id<MTLLibrary> own = [device newLibraryWithSource:@(kernel_source) options:compile_options() error:&e];
            id<MTLBinaryArchive> archive = new_archive(device, metals, &e);
            bool good = own && archive;
            for (NSString *name in own.functionNames)
                if (id<MTLFunction> f = [own newFunctionWithName:name]; good && f.functionType == MTLFunctionTypeKernel)
                {
                    MTLComputePipelineDescriptor *d = [MTLComputePipelineDescriptor new];
                    d.computeFunction = f;
                    good = [archive addComputePipelineFunctionsWithDescriptor:d error:&e];
                }
            for (const auto [format, bit] : colour_formats(recipe))
            for (int kind = 0; good && kind < 24; kind++)
            {
                const uint16_t formats[4] = {(uint16_t)(kind & 1 ? format : 0)};
                const bool depth = kind & 2, colour = kind & 4;
                const int samples = 1 << (kind >> 3);
                if ((colour && !(kind & 1)) || (!colour && !depth)) continue;
                good = [archive addRenderPipelineFunctionsWithDescriptor:describe_clear(own, formats, depth, samples, colour) error:&e];
            }
            std::vector<Format> carried = colour_formats(recipe);
            carried.push_back({0, 0});                          // depth
            for (const auto [format, bit] : carried)
                for (int kind = 0; good && kind < 9; kind++)
                    good = [archive addRenderPipelineFunctionsWithDescriptor:describe_carry(own, format, 1 << kind % 3, 1 << kind / 3) error:&e];
            for (const auto [format, bit] : colour_formats(recipe))
                if (good) good = [archive addRenderPipelineFunctionsWithDescriptor:describe_carry(own, format, 1, 1, 1) error:&e];
            for (const auto [format, bit] : colour_formats(recipe))
                for (int kind = 0; good && kind < 9; kind++)    // the depth, in a pass that goes on with this colour
                    good = [archive addRenderPipelineFunctionsWithDescriptor:describe_carry(own, 0, 1 << kind % 3, 1 << kind / 3, format) error:&e];
            good = good && [archive serializeToURL:[NSURL fileURLWithPath:@(file(fresh, index.archives++).c_str())] error:&e];
            if (!good) failure.set(std::string("The engine's own shaders could not be prepared: ") + (e ? e.localizedDescription.UTF8String : "?"));
        }
    for (uint32_t i = 0; !failure.stop && i < index.archives; i++) index.sizes.push_back(fs::file_size(file(fresh, i), ec));
    if (!failure.stop && !write_prepared(fresh, index)) failure.set("The list of the prepared graphics could not be written.");
    if (!failure.stop && !progress(100)) failure.set("stopped");
    if (failure.stop) return fs::remove_all(fresh, ec), error = failure.text, false;
    fs::remove_all(old, ec), fs::rename(folder, old, ec);       // there may be none
    fs::rename(fresh, folder, ec);
    if (ec)
    {
        error = "The prepared graphics could not be put in place: " + ec.message();
        return fs::rename(old, folder, ec), fs::remove_all(fresh, ec), false;
    }
    fs::remove_all(old, ec);
    x360_log("gpu", "%zu of %zu pipelines prepared, from %zu shaders", index.keys.size(), keys.size(), shaders.size());
    return true;
}
} // namespace gpu
