#pragma once
// include after the valhalla headers: valhalla/midgard/logging.h defines its
// own LOG_* macros; use cutil's
#undef LOG_ERROR
#undef LOG_WARN
#undef LOG_INFO
#undef LOG_DEBUG
#undef LOG_TRACE
#include "../core/log.hpp"
