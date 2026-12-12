/// @file
/// @brief stb_truetype's implementation. Built in the stb library (`meow2_stb_image`), outside the engine's warnings.
///
/// Fonts are read from memory (the engine's file system loads them); its memory goes through the meow2Stb* hooks,
/// defined in Image.cpp, so it's counted under MemTag::Assets.

#include <cstddef>

extern "C"
{
    void* meow2StbMalloc(std::size_t size);
    void meow2StbFree(void* memory);
}

#define STBTT_malloc(size, userData) ((void)(userData), meow2StbMalloc(size))
#define STBTT_free(memory, userData) ((void)(userData), meow2StbFree(memory))
#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>
