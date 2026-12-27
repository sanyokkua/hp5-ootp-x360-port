// SPDX-License-Identifier: MIT
// The console GPU's registers and packets, as far as this renderer reads them. Bit fields: bits(value, first, count).
#pragma once
#include <bit>
#include <cstdint>

namespace gpu
{
constexpr uint32_t bits(uint32_t v, int first, int count) { return v >> first & ((1u << count) - 1); }
constexpr int32_t signed_bits(uint32_t v, int first, int count) { return (int32_t)(v << (32 - first - count)) >> (32 - count); }
constexpr bool bit(uint32_t v, int n) { return v >> n & 1; }

constexpr uint32_t REGISTER_COUNT = 0x8000;

enum Register : uint32_t
{
    CP_RB_WPTR = 0x01C5, SCRATCH_UMSK = 0x01DC, SCRATCH_ADDR = 0x01DD, SCRATCH_REG0 = 0x0578,
    COHER_STATUS_HOST = 0x0A31, PA_SC_VIZ_QUERY_STATUS_0 = 0x0C44,
    RB_EDRAM_TIMING = 0x0F00, MEMORY_CONTROLLER = 0x0F01, D1_V_COUNTER = 0x194C, D1_VBLANK_STATUS = 0x1951, D1_VIEWPORT_SIZE = 0x1961,
    DC_LUT_RW_MODE = 0x1921, DC_LUT_RW_INDEX = 0x1922, DC_LUT_SEQ_COLOR = 0x1923, DC_LUT_PWL_DATA = 0x1924,
    DC_LUT_30_COLOR = 0x1925, DC_LUT_WRITE_EN_MASK = 0x1927, DC_LUTA_CONTROL = 0x1930,

    RB_SURFACE_INFO = 0x2000, RB_COLOR_INFO = 0x2001, RB_DEPTH_INFO = 0x2002, RB_COLOR1_INFO = 0x2003,
    PA_SC_SCREEN_SCISSOR_TL = 0x200E, PA_SC_SCREEN_SCISSOR_BR = 0x200F,
    PA_SC_WINDOW_OFFSET = 0x2080, PA_SC_WINDOW_SCISSOR_TL = 0x2081, PA_SC_WINDOW_SCISSOR_BR = 0x2082,
    VGT_MAX_VTX_INDX = 0x2100, VGT_MIN_VTX_INDX = 0x2101, VGT_INDX_OFFSET = 0x2102, VGT_RESET_INDX = 0x2103,
    RB_COLOR_MASK = 0x2104, RB_BLEND_RED = 0x2105, RB_STENCILREFMASK_BF = 0x210C, RB_STENCILREFMASK = 0x210D, RB_ALPHA_REF = 0x210E,
    PA_CL_VPORT_XSCALE = 0x210F, PA_CL_VPORT_XOFFSET, PA_CL_VPORT_YSCALE, PA_CL_VPORT_YOFFSET, PA_CL_VPORT_ZSCALE, PA_CL_VPORT_ZOFFSET,
    SQ_PROGRAM_CNTL = 0x2180, SQ_CONTEXT_MISC = 0x2181, SQ_INTERPOLATOR_CNTL = 0x2182,
    VGT_EVENT_INITIATOR = 0x21F9, VGT_DMA_BASE = 0x21FA, VGT_DMA_SIZE = 0x21FB, VGT_DRAW_INITIATOR = 0x21FC,
    RB_DEPTHCONTROL = 0x2200, RB_BLENDCONTROL0 = 0x2201, RB_COLORCONTROL = 0x2202, PA_CL_CLIP_CNTL = 0x2204,
    PA_SU_SC_MODE_CNTL = 0x2205, PA_CL_VTE_CNTL = 0x2206, RB_MODECONTROL = 0x2208, RB_BLENDCONTROL1 = 0x2209,
    PA_SC_VIZ_QUERY = 0x2293, PA_SU_VTX_CNTL = 0x2302, SQ_VS_CONST = 0x2307, SQ_PS_CONST = 0x2308,
    RB_COPY_CONTROL = 0x2318, RB_COPY_DEST_BASE = 0x2319, RB_COPY_DEST_PITCH = 0x231A, RB_COPY_DEST_INFO = 0x231B,
    PA_CL_UCP_0_X = 0x2388,                                      // six clip planes of 4 floats
    RB_DEPTH_CLEAR = 0x231D, RB_COLOR_CLEAR = 0x231E, RB_COLOR_CLEAR_LO = 0x231F, RB_SAMPLE_COUNT_ADDR = 0x2325,
    PA_SU_POLY_OFFSET_FRONT_SCALE = 0x2380, PA_SU_POLY_OFFSET_FRONT_OFFSET, PA_SU_POLY_OFFSET_BACK_SCALE, PA_SU_POLY_OFFSET_BACK_OFFSET,

    ALU_CONSTANTS = 0x4000, FETCH_CONSTANTS = 0x4800, BOOL_CONSTANTS = 0x4900, LOOP_CONSTANTS = 0x4908, CONSTANTS_END = 0x4928,
};

enum Opcode : uint32_t
{
    PM4_NOP = 0x10, PM4_REG_RMW = 0x21, PM4_DRAW_INDX = 0x22, PM4_VIZ_QUERY = 0x23, PM4_WAIT_FOR_IDLE = 0x26, PM4_IM_LOAD = 0x27,
    PM4_IM_LOAD_IMMEDIATE = 0x2B, PM4_SET_CONSTANT = 0x2D, PM4_LOAD_ALU_CONSTANT = 0x2F, PM4_DRAW_INDX_2 = 0x36,
    PM4_INDIRECT_BUFFER_PFD = 0x37, PM4_INVALIDATE_STATE = 0x3B, PM4_WAIT_REG_MEM = 0x3C, PM4_MEM_WRITE = 0x3D, PM4_REG_TO_MEM = 0x3E,
    PM4_INDIRECT_BUFFER = 0x3F, PM4_COND_WRITE = 0x45, PM4_EVENT_WRITE = 0x46, PM4_ME_INIT = 0x48, PM4_SET_BIN_MASK = 0x50,
    PM4_SET_BIN_SELECT = 0x51, PM4_INTERRUPT = 0x54, PM4_SET_CONSTANT2 = 0x55, PM4_SET_SHADER_CONSTANTS = 0x56,
    PM4_EVENT_WRITE_SHD = 0x58, PM4_EVENT_WRITE_EXT = 0x5A, PM4_EVENT_WRITE_ZPD = 0x5B, PM4_CONTEXT_UPDATE = 0x5E,
    PM4_SET_BIN_MASK_LO = 0x60, PM4_SET_BIN_MASK_HI = 0x61, PM4_SET_BIN_SELECT_LO = 0x62, PM4_SET_BIN_SELECT_HI = 0x63,
    PM4_XE_SWAP = 0x64,                             // ours, see gpu_write_swap_packet
};
constexpr uint32_t packet0(uint32_t reg, uint32_t count) { return (count - 1) << 16 | reg; }
constexpr uint32_t packet3(Opcode opcode, uint32_t count) { return 3u << 30 | (count - 1) << 16 | (uint32_t)opcode << 8; }
constexpr uint32_t PACKET2 = 0x80000000;

enum Primitive : uint32_t
{
    POINTS = 1, LINE_LIST = 2, LINE_STRIP = 3, TRIANGLE_LIST = 4, TRIANGLE_FAN = 5, TRIANGLE_STRIP = 6, RECTANGLE_LIST = 8,
    LINE_LOOP = 12, QUAD_LIST = 13, QUAD_STRIP = 14, POLYGON = 15,
};
enum Mode : uint32_t { MODE_COLOUR_DEPTH = 4, MODE_DEPTH_ONLY = 5, MODE_COPY = 6 };

// Endian codes: 1 bytes in halves, 2 bytes in words, 3 halves in words.
constexpr uint32_t endian_swap(uint32_t v, uint32_t mode)
{
    if (mode == 1 || mode == 2) v = (v & 0x00FF00FF) << 8 | (v >> 8 & 0x00FF00FF);
    if (mode == 2 || mode == 3) v = v << 16 | v >> 16;
    return v;
}

constexpr bool compare(uint32_t function, uint32_t a, uint32_t b)    // WAIT_REG_MEM and COND_WRITE
{
    switch (function & 7)
    {
    case 0: return false;
    case 1: return a < b;
    case 2: return a <= b;
    case 3: return a == b;
    case 4: return a != b;
    case 5: return a >= b;
    case 6: return a > b;
    default: return true;
    }
}

inline float as_float(uint32_t v) { return std::bit_cast<float>(v); }
} // namespace gpu
