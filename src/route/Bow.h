#pragma once

#include "route/Path.h"

namespace bl::route {
// The same way with more cable than it needs: an estimate. The longest free run between two guides takes all of
// it, going on in the bend it has or else hanging `down`. Directions at the guides, straight exits and corners stay.
Path bowed(const Path& path, double available, const Vector& down);
} // namespace bl::route
