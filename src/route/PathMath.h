#pragma once

#include "route/Path.h"

namespace bl::route::detail {

double turn(const Vector& a, const Vector& b);
Vector position(const Span& s, double t);
Vector velocity(const Span& s, double t);
Vector acceleration(const Span& s, double t);
double curvature(const Span& s, double t);
double worst(const Span& s); // parameter of greatest curvature
void measure(Path& path, double radius);

} // namespace bl::route::detail
