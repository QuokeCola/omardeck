#version 300 es
// The lens on a window that is being poured (genie.frag): Hyprland's blurred
// background, drawn again with the window's rim bending it, the rim itself bent
// the way the window is. What comes out stands in for the blurred background
// while the window is on its way, so the glass goes into the icon with it
// instead of turning to plain blur on the first frame.
//
// Each pixel is taken back to where it was on the window before the pour, as
// genie.frag does; the lens is worked out there, as glass.frag does for a
// window at rest, and its push is brought forward again. All places are 0..1
// of the monitor, y down.
precision highp float;
in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;
uniform sampler2D tex;     // the blurred background, the monitor's size
uniform vec4 win;          // the window with its shadow, as genie.frag has it
uniform vec2 sink;
uniform float sinkY;
uniform float bend;
uniform float slide;
uniform float flipY;
uniform vec4 surf;         // the window itself: left, top, right, bottom
uniform vec2 monPx;        // the monitor, px
uniform float radius;      // px
uniform float bezel;
uniform float refraction;
uniform float dispersion;
uniform float specular;
uniform vec2 lightDir;
uniform float brightness;
uniform float saturation;

float sdRoundBox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

void main() {
    vec4 plain = texture(tex, v_texcoord);
    vec2 c = v_texcoord;
    if (flipY > 0.5)
        c.y = 1.0 - c.y;
    float span = max(sinkY - win.y, 0.0001);
    float t = clamp((c.y - win.y) / span, 0.0, 1.0);
    float s = t * t * (3.0 - 2.0 * t) * bend;
    float left = mix(win.x, sink.x, s);
    float right = mix(win.z, sink.y, s);
    float u = (c.x - left) / max(right - left, 0.0001);
    float v = (c.y - win.y - slide * span) / max(win.w - win.y, 0.0001);
    if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) {
        fragColor = plain;
        return;
    }
    vec2 src = vec2(mix(win.x, win.z, u), mix(win.y, win.w, v));

    vec2 half_ = (surf.zw - surf.xy) * monPx * 0.5;
    vec2 p = (src - (surf.xy + surf.zw) * 0.5) * monPx;
    float r = min(radius, min(half_.x, half_.y));
    float d = sdRoundBox(p, half_, r);
    if (d > 0.5) {
        fragColor = plain;
        return;
    }
    float rn = min(max(r, bezel), min(half_.x, half_.y));
    float dn = sdRoundBox(p, half_, rn);
    vec2 e = vec2(0.5, 0.0);
    vec2 grad = vec2(sdRoundBox(p + e.xy, half_, rn) - sdRoundBox(p - e.xy, half_, rn),
                     sdRoundBox(p + e.yx, half_, rn) - sdRoundBox(p - e.yx, half_, rn));
    vec2 n = length(grad) > 1e-5 ? normalize(grad) : vec2(0.0);
    float lip = 1.0 - clamp(-dn / max(bezel, 1.0), 0.0, 1.0);
    float mag = refraction * lip * lip * lip;

    // The push, from the window's own pixels to the screen's: a row of the
    // funnel is narrower than the window was.
    vec2 off = -n * mag;
    off.x *= (right - left) / max(win.z - win.x, 0.0001);
    off /= monPx;
    if (flipY > 0.5)
        off.y = -off.y;

    vec2 lo = 0.5 / monPx, hi = 1.0 - 0.5 / monPx;
    vec3 col;
    if (dispersion > 0.001) {
        col.r = texture(tex, clamp(v_texcoord + off * (1.0 - dispersion), lo, hi)).r;
        col.g = texture(tex, clamp(v_texcoord + off, lo, hi)).g;
        col.b = texture(tex, clamp(v_texcoord + off * (1.0 + dispersion), lo, hi)).b;
    } else {
        col = texture(tex, clamp(v_texcoord + off, lo, hi)).rgb;
    }
    float luma = dot(col, vec3(0.2126, 0.7152, 0.0722));
    col = mix(vec3(luma), col, saturation) * brightness;

    vec2 L = normalize(lightDir);
    float face = dot(n, L);
    col += specular * pow(lip, 4.0) * (max(face, 0.0) + 0.35 * max(-face, 0.0));
    col += specular * 0.5 * smoothstep(1.5, 0.0, -d) * (0.5 + 0.5 * abs(face));

    fragColor = vec4(mix(plain.rgb, clamp(col, 0.0, 1.0), clamp(0.5 - d, 0.0, 1.0)), plain.a);
}
