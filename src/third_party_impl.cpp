// Single translation unit holding the implementations of the header-only
// third-party libraries.

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_SIMD
#include "stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#if defined(B360_OGX)
// nxdk's clang says it's MSVC, so stb asks for fopen_s, which nxdk's C
// library hasn't got
#include <stdio.h>
#define fopen_s(pf, name, mode) ((*(pf) = fopen((name), (mode))) != NULL ? 0 : 1)
#endif
#include "stb_image_write.h"

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "stb_vorbis.c"

#if defined(_MSC_VER)
#pragma warning(pop)
#endif
