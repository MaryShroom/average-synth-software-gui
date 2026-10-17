// Name and version, shown on the splash screen (and available to an About box later)
#pragma once

constexpr const char* APP_NAME    = "Average Synth Software";
#ifdef APP_VERSION_STRING
constexpr const char* APP_VERSION = APP_VERSION_STRING;
#else
constexpr const char* APP_VERSION = "dev";        // built without CMake
#endif
