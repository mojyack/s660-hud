#pragma once
#include "../macros/logger.hpp"

// the daemon's logger (stdout / stderr, i.e. the journal). Raise with
// FTAVN_LOGLEVEL=debug.
inline auto logger = Logger("ftavnd");

#define CUTIL_MACROS_PRINT_FUNC(...) LOG_ERROR(logger, __VA_ARGS__)
#include "../macros/unwrap.hpp"
