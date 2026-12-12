#pragma once
#include "huc/front/Program.h"

namespace huc::front {
// Loads a translation unit into an empty program. Invalid input still produces
// a partial tree and a reference index for diagnostics and editor queries.
void check(Program &, Sources &, Diagnostics &, foreign::Session &, const AnalysisRequest &);
} // namespace huc::front
