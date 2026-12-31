#pragma once
#include "common.h"

#define TLF_MAGIC           0x30464C54u // 'TLF0'
#define TLF_SEGMENT_CODE    0u
#define TLF_SEGMENT_DATA    1u

struct tlf_section_header_t
{
    u16 address;        // DSP 16-bit word address
    u16 size;           // Size in bytes
    u8 type;            // TLF_SEGMENT_CODE or TLF_SEGMENT_DATA
    u8 padding[3];
    u32 dataOffset;     // Byte offset from start of TLF file
};

static_assert(sizeof(tlf_section_header_t) == 12);

struct tlf_header_t
{
    u32 magic;
    u8 version;
    u8 numSections;
    u8 padding[2];
};

static_assert(sizeof(tlf_header_t) == 8);
