#pragma once

namespace bl::ui::shaders {

// Instanced triangle strips. Each line has a tight, oriented quad including
// its end caps. Only the centre and pixel scale change during navigation.
inline constexpr char vertex[] = R"glsl(#version 330 core
layout(location = 0) in vec4 anchor;
layout(location = 1) in vec4 extent;
layout(location = 2) in vec4 style;
layout(location = 3) in float marks;
uniform vec4 camera;
uniform vec2 viewport;
uniform float zoom;
uniform float side; // -1: mirrored
out vec2 p;
flat out vec2 size;
flat out float radius;
flat out int shape;
flat out float sweep;
flat out vec4 channels;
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
        p = corner * (size + 1.0);
        offset = mat2(cos(sweep), sin(sweep), -sin(sweep), cos(sweep)) * p;
    } else if (shape == 2) {
        radius = max(radius, 0.5);
        offset = p = corner * (length(size) + radius + 1.0);
    } else {
        offset = p = gl_VertexID == 0 ? vec2(0.0) : gl_VertexID == 1 ? size : extent.zw * zoom;
    }
    int m = int(marks);
    channels = vec4(1.0, m & 1, (m >> 1) & 1, (m >> 2) & 1);
    gl_Position = vec4(2.0 * (centre + offset) / viewport * vec2(side, 1.0), 0.0, 1.0);
}
)glsl";

inline constexpr char fragment[] = R"glsl(#version 330 core
in vec2 p;
flat in vec2 size;
flat in float radius;
flat in int shape;
flat in float sweep;
flat in vec4 channels;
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
    mask = clamp(0.5 - d, 0.0, 1.0) * channels;
}
)glsl";

// The mask holds the coverage of a layer, and that of what is lit up, under the pointer and selected.
// Apply opacity once, including where tracks, triangles and pads overlap. What has a mark is opaque.
inline constexpr char screen[] = R"glsl(#version 330 core
void main() {
    vec2 p = vec2(gl_VertexID == 1 ? 3 : -1, gl_VertexID == 2 ? 3 : -1);
    gl_Position = vec4(p, 0.0, 1.0);
}
)glsl";

inline constexpr char paint[] = R"glsl(#version 330 core
uniform sampler2D layerMask;
uniform vec4 colour, lit, pointed, selected;
out vec4 pixel;
void main() {
    vec4 mask = texelFetch(layerMask, ivec2(gl_FragCoord.xy), 0);
    if (mask.r == 0.0) discard;
    vec3 marks = mask.gba / mask.r;
    vec3 shade = mix(colour.rgb, lit.rgb, lit.a * marks.x);
    shade = mix(shade, pointed.rgb, pointed.a * marks.y);
    shade = mix(shade, selected.rgb, selected.a * marks.z);
    pixel = vec4(shade, mix(colour.a, 1.0, max(marks.x, max(marks.y, marks.z))) * mask.r);
}
)glsl";

// Square points, `pitch` pixels apart. `start` is how far the centre of the view is from one of them, in pitches.
inline constexpr char grid[] = R"glsl(#version 330 core
uniform vec4 colour;
uniform vec2 centre, start;
uniform float pitch, side;
out vec4 pixel;
void main() {
    vec2 at = (gl_FragCoord.xy - centre) * vec2(side, 1.0) / pitch + start;
    vec2 off = abs(at - round(at)) * pitch;
    pixel = vec4(colour.rgb, colour.a * clamp(1.1 - max(off.x, off.y), 0.0, 1.0));
}
)glsl";

} // namespace bl::ui::shaders
