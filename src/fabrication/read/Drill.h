#pragma once

#include "fabrication/read/Gerber.h"

namespace bl::fabrication::read {

// XNC and older drill and route records. Hits are flashes, slots are strokes.
Plot drill(std::string_view input);

} // namespace bl::fabrication::read
