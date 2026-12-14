#pragma once

// Host tests/non-PlatformIO builds explicitly identify unavailable metadata.
#ifndef BUILD_GIT_COMMIT
#define BUILD_GIT_COMMIT "unknown"
#endif
#ifndef BUILD_GIT_DIRTY
#define BUILD_GIT_DIRTY "unknown"
#endif
#ifndef BUILD_FRAMEWORK_PACKAGE
#define BUILD_FRAMEWORK_PACKAGE "unknown"
#endif
#ifndef BUILD_ARDUINO_VERSION
#define BUILD_ARDUINO_VERSION "unknown"
#endif
#ifndef BUILD_IDF_VERSION
#define BUILD_IDF_VERSION "unknown"
#endif
