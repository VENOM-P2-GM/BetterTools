#pragma once

// Diagnostics intentionally never include configured chat text or account data.
#if defined(__ANDROID__)
#include <android/log.h>
#endif

namespace bettertools::commentkey {
inline void diagnostic(const char* message) {
#if defined(__ANDROID__)
    __android_log_write(ANDROID_LOG_INFO, "BetterToolsCommentKey", message);
#else
    (void)message;
#endif
}
} // namespace bettertools::commentkey
