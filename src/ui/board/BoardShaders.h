#pragma once

namespace bl::ui::shaders {

// Instanced triangle strips. Each line has a tight, oriented quad including
// its end caps. Only the centre and pixel scale change during navigation.
inline constexpr char vertex[] = R"glsl(#version 330 core
layout(location = 0) in vec4 anchor;
layout(location = 1) in vec4 extent;
layout(location = 2) in vec4 style;
uniform vec4 camera;
uniform vec2 viewport;
uniform float zoom;
out vec2 p;
flat out vec2 size;
flat out float radius;
flat out int shape;
flat out float sweep;
void main() {
    vec2 centre = ((anchor.xy - camera.xy) + (anchor.zw - camera.zw)) * zoom;
    vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0 - 1.0;
    shape = int(style.x);
    radius = style.y * zoom;
    sweep = style.z;
    size = extent.xy * zoom;
    vec2 offset;
    if (shape == 0) {
        float len = length(size);
        vec2 axis = len > 0.0 ? size / len : vec2(1.0, 0.0);
        centre += size * 0.5;
        size = vec2(len * 0.5, 0.0);
        radius = max(radius, 0.5);
        p = corner * (size + radius + 1.0);
        offset = mat2(axis, vec2(-axis.y, axis.x)) * p;
    } else if (shape == 1) {
        size = max(size, vec2(0.5));
        offset = p = corner * (size + 1.0);
    } else if (shape == 2) {
        radius = max(radius, 0.5);
        offset = p = corner * (length(size) + radius + 1.0);
    } else {
        offset = p = gl_VertexID == 0 ? vec2(0.0) : gl_VertexID == 1 ? size : extent.zw * zoom;
    }
    gl_Position = vec4(2.0 * (centre + offset) / viewport, 0.0, 1.0);
}
)glsl";

inline constexpr char fragment[] = R"glsl(#version 330 core
in vec2 p;
flat in vec2 size;
flat in float radius;
flat in int shape;
flat in float sweep;
out vec4 mask;
float cross2(vec2 u, vec2 v) { return u.x * v.y - u.y * v.x; }
void main() {
    float d;
    if (shape == 0) {
        d = length(vec2(max(abs(p.x) - size.x, 0.0), p.y)) - radius;
    } else if (shape == 1) {
        vec2 v = abs(p) - size + radius;
        d = length(max(v, vec2(0.0))) + min(max(v.x, v.y), 0.0) - radius;
    } else if (shape == 2) {
        vec2 end = mat2(cos(sweep), sin(sweep), -sin(sweep), cos(sweep)) * size;
        float sense = sign(sweep);
        bool afterStart = sense * cross2(size, p) >= 0.0;
        bool beforeEnd = sense * cross2(p, end) >= 0.0;
        bool onArc = abs(sweep) > 3.14159265 ? afterStart || beforeEnd : afterStart && beforeEnd;
        if (abs(sweep) >= 6.2831853 || (sweep != 0.0 && onArc))
            d = abs(length(p) - length(size)) - radius;
        else
            d = min(length(p - size), length(p - end)) - radius;
    } else {
        d = -1.0;
    }
    mask = vec4(clamp(0.5 - d, 0.0, 1.0));
}
)glsl";

// Apply opacity once, including where tracks, triangles and pads overlap.
inline constexpr char screen[] = R"glsl(#version 330 core
void main() {
    vec2 p = vec2(gl_VertexID == 1 ? 3 : -1, gl_VertexID == 2 ? 3 : -1);
    gl_Position = vec4(p, 0.0, 1.0);
}
)glsl";

inline constexpr char paint[] = R"glsl(#version 330 core
uniform sampler2D layerMask;
uniform vec4 colour;
out vec4 pixel;
void main() {
    float coverage = texelFetch(layerMask, ivec2(gl_FragCoord.xy), 0).r;
    pixel = vec4(colour.rgb, colour.a * coverage);
}
)glsl";

} // namespace bl::ui::shaders
