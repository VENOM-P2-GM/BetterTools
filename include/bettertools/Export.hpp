#pragma once

#if defined(__GNUC__) || defined(__clang__)
#define BETTERTOOLS_API __attribute__((visibility("default")))
#else
#define BETTERTOOLS_API
#endif
