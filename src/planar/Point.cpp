#include "planar/Point.h"

#include <cmath>

namespace bl::planar {

std::int64_t fromMm(double mm) { return std::llround(mm * static_cast<double>(kPerMm)); }

double toMm(std::int64_t length) { return static_cast<double>(length) / static_cast<double>(kPerMm); }

} // namespace bl::planar
