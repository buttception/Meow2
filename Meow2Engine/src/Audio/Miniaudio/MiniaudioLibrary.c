/* @file
 * @brief miniaudio's implementation, with stb_vorbis for OGG Vorbis (built into meow2_miniaudio, not the engine).
 *
 * miniaudio uses stb_vorbis when stb_vorbis's declarations are seen before miniaudio's implementation, and
 * stb_vorbis's own implementation must come after it (miniaudio's documentation, "Vorbis"). So: stb_vorbis's header
 * part, miniaudio, then stb_vorbis's implementation. This file is the one place both are compiled; it's outside the
 * engine's warnings because it is only third-party code.
 */

#define STB_VORBIS_HEADER_ONLY
#include "extras/stb_vorbis.c"

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#undef STB_VORBIS_HEADER_ONLY
#include "extras/stb_vorbis.c"
