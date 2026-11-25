#pragma once
#include "../macros/logger.hpp"

// Single app-wide logger. cutil's logger prints "<m>:<s>:<ms> [nav] LEVEL func @ file:line msg"
// to stderr/stdout (§ task 03-9). Use the LOG_* macros from macros/logger.hpp:
//   LOG_INFO(logger, "started {} fps", fps);
// The loglevel can be raised at runtime with the NAV_LOGLEVEL env var (error/warn/info/debug).
inline auto logger = Logger("nav");

// ensure / unwrap (cutil-macros) report through the same logger
#define CUTIL_MACROS_PRINT_FUNC(...) LOG_ERROR(logger, __VA_ARGS__)
#include "../macros/unwrap.hpp"
