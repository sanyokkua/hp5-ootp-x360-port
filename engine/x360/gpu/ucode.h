// SPDX-License-Identifier: MIT
// The console's shader microcode, decoded: control flow, arithmetic and fetch instructions.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ucode
{
enum class Flow : uint8_t
{
    nop, exec, exec_end, exec_bool, exec_bool_end, exec_predicate, exec_predicate_end, loop_start, loop_end,
    call, ret, jump, alloc, exec_bool_clean, exec_bool_clean_end, vertex_fetches_done
};

struct Control
{
    Flow op = Flow::nop;
    uint32_t address = 0;           // exec: first instruction (3-dword units). loop, call, jump: control-flow index
    uint32_t count = 0, sequence = 0;
    uint32_t bool_index = 0, loop = 0;
    bool condition = false;
    bool unconditional = false, predicated = false;     // call, jump. predicated also: loop end with a break on p0
    bool repeat = false;            // loop start keeps aL
    uint32_t alloc_type = 0;

    bool is_exec() const { return (op >= Flow::exec && op <= Flow::exec_predicate_end) || op == Flow::exec_bool_clean || op == Flow::exec_bool_clean_end; }
    bool ends() const { return op == Flow::exec_end || op == Flow::exec_bool_end || op == Flow::exec_predicate_end || op == Flow::exec_bool_clean_end; }
    bool tests_bool() const { return op == Flow::exec_bool || op == Flow::exec_bool_end || op == Flow::exec_bool_clean || op == Flow::exec_bool_clean_end; }
    bool tests_predicate() const { return op == Flow::exec_predicate || op == Flow::exec_predicate_end; }
    bool is_fetch(uint32_t i) const { return sequence >> (2 * i) & 1; }
};

struct Source
{
    uint8_t index = 0;
    bool temporary = false, relative = false, absolute = false, negate = false;
    uint8_t component[4] = {};      // absolute: which component each slot reads
};

enum VectorOp : uint8_t
{
    v_add, v_mul, v_max, v_min, v_seq, v_sgt, v_sge, v_sne, v_frc, v_trunc, v_floor, v_mad, v_cndeq, v_cndge, v_cndgt, v_dp4,
    v_dp3, v_dp2add, v_cube, v_max4, v_setp_eq_push, v_setp_ne_push, v_setp_gt_push, v_setp_ge_push, v_kill_eq, v_kill_gt,
    v_kill_ge, v_kill_ne, v_dst, v_maxa, v_count
};
enum ScalarOp : uint8_t
{
    s_adds, s_adds_prev, s_muls, s_muls_prev, s_muls_prev2, s_maxs, s_mins, s_seqs, s_sgts, s_sges, s_snes, s_frcs, s_truncs,
    s_floors, s_exp, s_logc, s_log, s_rcpc, s_rcpf, s_rcp, s_rsqc, s_rsqf, s_rsq, s_maxas, s_maxasf, s_subs, s_subs_prev,
    s_setp_eq, s_setp_ne, s_setp_gt, s_setp_ge, s_setp_inv, s_setp_pop, s_setp_clr, s_setp_rstr, s_kills_eq, s_kills_gt,
    s_kills_ge, s_kills_ne, s_kills_one, s_sqrt, s_undefined, s_mulsc0, s_mulsc1, s_addsc0, s_addsc1, s_subsc0, s_subsc1,
    s_sin, s_cos, s_retain_prev, s_count
};
enum class ScalarUse : uint8_t { none, a, ab };

struct Alu
{
    VectorOp vector_op;
    ScalarOp scalar_op;
    uint8_t vector_dest, scalar_dest;
    bool vector_dest_relative, scalar_dest_relative;
    bool export_, export_zero;      // export_zero: components with neither mask bit get 0
    uint8_t vector_mask, scalar_mask;
    bool vector_clamp, scalar_clamp;
    bool predicated, condition;
    bool base_a0;                   // relative constants add a0, else aL
    Source source[3];               // of the vector part
    Source scalar_a, scalar_b;      // component[0] only

    int vector_sources() const;
    uint8_t vector_slots(int source) const;     // which of the four slots of a source the vector part really reads
    ScalarUse scalar_use() const;
    bool vector_kills() const { return vector_op >= v_kill_eq && vector_op <= v_kill_ne; }
    bool vector_sets_predicate() const { return vector_op >= v_setp_eq_push && vector_op <= v_setp_ge_push; }
    bool scalar_kills() const { return scalar_op >= s_kills_eq && scalar_op <= s_kills_one; }
    bool scalar_sets_predicate() const { return scalar_op >= s_setp_eq && scalar_op <= s_setp_rstr; }
    // The vector part does something: a written component or a side effect.
    bool vector_runs() const { return vector_mask || vector_kills() || vector_sets_predicate() || vector_op == v_maxa; }
};

enum FetchOp : uint8_t
{
    f_vertex = 0, f_texture = 1, f_border_fraction = 16, f_computed_lod = 17, f_gradients = 18, f_weights = 19,
    f_set_lod = 24, f_set_gradient_h = 25, f_set_gradient_v = 26
};

struct Fetch
{
    uint8_t op;
    uint8_t source, dest, constant;
    bool source_relative, dest_relative;
    uint8_t source_component[3];
    uint8_t dest_swizzle[4];        // 0-3 x y z w, 4 zero, 5 one, 7 keep
    bool predicated, condition;
    // vertex
    bool mini, is_signed, integer, no_zero, round_index;
    uint8_t format, stride;
    int exponent, offset;
    // texture
    bool unnormalised, computed_lod, register_lod, register_gradients;
    uint8_t mag, min, mip, aniso, dimension;
    float lod_bias, texel_offset[3];

    int coordinates() const;        // how many source components count
    bool samples() const { return op == f_texture || (op >= f_border_fraction && op <= f_weights && op != f_gradients); }
    bool writes() const { return op < f_set_lod && (dest_swizzle[0] != 7 || dest_swizzle[1] != 7 || dest_swizzle[2] != 7 || dest_swizzle[3] != 7); }
};

struct VertexFormat
{
    const char *name;
    enum Kind : uint8_t { bits, half_float, whole_float } kind;
    uint8_t words, components;
    struct { uint8_t word, shift, size; } field[4];
};
const VertexFormat *vertex_format(uint32_t code);       // null: not a vertex format
constexpr uint8_t OPEN_FORMAT = 63;     // not of the console: a fetch whose layout comes with the draw, `offset` is its row (disc_shaders.h, open_form())

struct Program
{
    const uint32_t *words = nullptr;
    size_t units = 0;               // 3-dword units
    std::vector<Control> control;
    std::string problem;            // empty: every reachable instruction decodes
};

Program decode(const uint32_t *words, size_t dwords);
Alu decode_alu(const uint32_t *words);
Fetch decode_fetch(const uint32_t *words);
const char *name(VectorOp op);
const char *name(ScalarOp op);
const char *fetch_name(uint32_t op);                    // null: not defined
} // namespace ucode
