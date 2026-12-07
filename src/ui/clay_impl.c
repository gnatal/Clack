// The single translation unit that compiles Clay's implementation.
// Built with warnings disabled (third-party code); see CMakeLists.txt.

// Elements with .clip allowed per frame (a patch to third_party/clay.h; upstream
// allows 10). Worst case today: 256 sidebar rows + 200 member rows + visible
// attachment titles in the feed + a few scroll areas. Clay_MinMemorySize()
// accounts for it, so the arena in main.c grows to match.
#define CLAY_MAX_CLIP_ELEMENTS 1024
#define CLAY_IMPLEMENTATION
#include "clay.h"
