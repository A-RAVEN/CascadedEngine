// Isolated miniaudio + stb_vorbis translation unit.
// Compiles ONLY low-level ma_device + ma_decoder (MA_NO_ENGINE, MA_NO_NODE_GRAPH).
// Follow official miniaudio guidance: include stb_vorbis header-only BEFORE miniaudio.h
// so stb_vorbis internal macros (C/L/R) do not collide with Windows SDK headers.
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#undef STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
