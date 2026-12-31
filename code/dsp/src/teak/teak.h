#pragma once

#include <stdint.h>

typedef int16_t s16;
typedef int32_t s32;

typedef uint16_t u16;
typedef uint32_t u32;

typedef volatile s16 vs16;
typedef volatile s32 vs32;

typedef volatile u16 vu16;
typedef volatile u32 vu32;

#define FALSE   0
#define TRUE    1

#include "apbp.h"
#include "btdmp.h"
#include "dma.h"
#include "icu.h"
#include "cpu.h"
