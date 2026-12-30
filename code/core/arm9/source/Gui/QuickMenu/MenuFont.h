#pragma once

#define QM_FONT_FIRST_CHAR  0x20
#define QM_FONT_LAST_CHAR   0x7E
#define QM_FONT_BLOCK_TILE  95
#define QM_FONT_GLYPH_COUNT 96

void qm_uploadFontTo4bpp(vu32* dstTileRam);
