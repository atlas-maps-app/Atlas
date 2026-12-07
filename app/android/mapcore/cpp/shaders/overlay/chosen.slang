// What the app has chosen, shown by its own shape (frame/Chosen.hpp; passes/Chosen.cpp): the chosen buildings' rims
// and glows, and the shapes on the ground.
//
// Every point is the CPU's, eye-relative in the frame's metres for this frame (a tile's own points placed as the
// tile's place has them), bent as the tiles' points are, and projected with the perspective division left to the
// rasteriser.
//   - A fill: a polygon's triangles on the street, at the pass's painter slot on the ground (painter.slang: behind
//     every true depth, so what stands up covers it), over the ground drawn before it.
//   - A segment: a quad round a piece of a rim or of a stroke, widened on the view's device px to its half-width with
//     round caps, its coverage the pixel's distance from the piece as Skia's antialiased strokes take it. A rim's
//     piece lies at its true depth, a little nearer than the faces it outlines (so it draws over them and under
//     whatever stands in front); a ground stroke's at the pass's painter slot; a glow's is a soft fall-off round the
//     piece, drawn with no depth.
// The colours are premultiplied sRGB values, blended over (a glow: screened).
//
// The points are the pass's own set (2): this frame slot's segments, and its fills' corners, three a triangle.

#include "shared/frame.slang"
#include "shared/painter.slang"

/// One piece of a rim, a stroke or a glow.
struct ChosenSegment {
    float4 a;      // xyz: its start, eye-relative frame metres; w: its half-width, device px
    float4 b;      // xyz: its end; w: a glow's reach (device px: the fall-off's 2 sigma), else 0
    float4 colour; // premultiplied sRGB 0 to 1
};

/// One corner of a fill.
struct ChosenPoint {
    float4 at;     // xyz: eye-relative frame metres; w: 1
    float4 colour; // premultiplied sRGB 0 to 1
};

/// A draw's: what it draws (x: CHOSEN_ ), the ground's painter slot (y), a through draw's share of its colour (z, as
/// float bits).
struct ChosenPush {
    uint4 mode;
};

[[vk::binding(0, 0)]] ConstantBuffer<FrameBlock> frame;
[[vk::binding(0, 2)]] StructuredBuffer<ChosenSegment> chosen_segments;
[[vk::binding(1, 2)]] StructuredBuffer<ChosenPoint> chosen_points;
[[vk::push_constant]] ConstantBuffer<ChosenPush> push;

/// The kinds of draw.
static const uint CHOSEN_FILL = 0u;    // a polygon's triangles on the ground
static const uint CHOSEN_STROKE = 1u;  // segments on the ground
static const uint CHOSEN_RIM = 2u;     // segments at their true depth, over what they outline
static const uint CHOSEN_THROUGH = 3u; // the same, where something stands in front of them: fainter, dashed
static const uint CHOSEN_GLOW = 4u;    // segments' soft glow, no depth

/// How much nearer than the faces it outlines a rim's piece lies: metres at the eye, and a share of its distance.
static const float CHOSEN_LEAD = 0.3f;
static const float CHOSEN_LEAD_SHARE = 0.004f;

/// The clip position of the view's device px `px` at camera depth `kz` and depth `depth`.
float4 chosen_clip(FrameCamera c, float2 px, float kz, float depth) {
    float2 n = {px.x * c.device.x - 1.0f, px.y * c.device.y - 1.0f};
    float2 t = {c.turn.x * n.x + c.turn.y * n.y, c.turn.z * n.x + c.turn.w * n.y};
    float4 clip = {t.x * kz, t.y * kz, depth * kz, kz};
    return clip;
}

/// The view's device px of camera coordinates k (k.z > 0).
float2 chosen_px(FrameCamera c, float3 k) {
    float2 css = css_of(c, k);
    float2 px = {css.x * c.frame.z, css.y * c.frame.z};
    return px;
}

/// The depth a point at camera depth `kz` draws at for the draw's kind.
float chosen_depth(FrameCamera c, uint kind, float kz) {
    if (kind == CHOSEN_FILL || kind == CHOSEN_STROKE) {
        return painter_depth(c, push.mode.y);
    }
    if (kind == CHOSEN_GLOW) {
        return 1.0f;
    }
    float lead = CHOSEN_LEAD + CHOSEN_LEAD_SHARE * kz;
    float nearer = max(kz - lead, c.frame.w);
    return true_depth(c, c.frame.w / nearer);
}

struct ChosenOut {
    float4 position : SV_Position;
    nointerpolation float4 colour : COLOUR;
    noperspective float2 at : AT;         // the pixel from the piece's start along it (x) and across it (y), device px
    nointerpolation float4 piece : PIECE; // x: its length, y: its half-width, z: a glow's reach (device px); w: 1 for
                                          // a fill
};

[shader("vertex")]
ChosenOut chosen_fill_vs(uint vertex : SV_VulkanVertexID) {
    ChosenPoint p = chosen_points[vertex];
    FrameCamera c = frame.camera;
    float3 k = camera_of(c, bent(c, p.at.xyz));
    ChosenOut o;
    // the fills lie on the street in front of the eye: a corner behind the near plane is held at it, as the ground's
    float kz = max(k.z, c.frame.w);
    float3 kk = {k.x, k.y, kz};
    o.position = chosen_clip(c, chosen_px(c, kk), kz, chosen_depth(c, push.mode.x, kz));
    o.colour = p.colour;
    o.at = float2(0.0f, 0.0f);
    o.piece = float4(0.0f, 0.0f, 0.0f, 1.0f);
    return o;
}

[shader("vertex")]
ChosenOut chosen_segment_vs(uint vertex : SV_VulkanVertexID) {
    ChosenSegment s = chosen_segments[vertex / 6u];
    uint corner = vertex % 6u;
    // the quad's corners: (end, side) of (0, -1) (1, -1) (1, 1), (0, -1) (1, 1) (0, 1)
    bool end = corner == 1u || corner == 2u || corner == 4u;
    float side = (corner == 2u || corner == 4u || corner == 5u) ? 1.0f : -1.0f;
    FrameCamera c = frame.camera;
    float3 ka = camera_of(c, bent(c, s.a.xyz));
    float3 kb = camera_of(c, bent(c, s.b.xyz));
    float near = c.frame.w;
    ChosenOut o;
    o.colour = s.colour;
    o.at = float2(0.0f, 0.0f);
    o.piece = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (ka.z < near && kb.z < near) {
        o.position = float4(0.0f, 0.0f, 0.0f, 1.0f); // wholly behind the eye: nothing
        return o;
    }
    // the part in front of the near plane
    if (ka.z < near) {
        ka = lerp(ka, kb, (near - ka.z) / (kb.z - ka.z));
    } else if (kb.z < near) {
        kb = lerp(kb, ka, (near - kb.z) / (ka.z - kb.z));
    }
    float2 pa = chosen_px(c, ka);
    float2 pb = chosen_px(c, kb);
    float2 d = pb - pa;
    float len = length(d);
    float2 along = len > 0.0001f ? d / len : float2(1.0f, 0.0f);
    float2 across = {-along.y, along.x};
    float hw = s.a.w;
    float reach = s.b.w;
    float out_px = hw + max(reach, 1.0f); // the quad's half-width: the piece's, its glow's reach, a pixel for its edge
    float2 base = end ? pb : pa;
    float2 px = base + across * (side * out_px) + along * (end ? out_px : -out_px);
    float kz = end ? kb.z : ka.z;
    o.position = chosen_clip(c, px, kz, chosen_depth(c, push.mode.x, kz));
    o.at = float2(end ? len + out_px : -out_px, side * out_px);
    o.piece = float4(len, hw, reach, 0.0f);
    return o;
}

struct ChosenTarget {
    [[vk::location(0)]] float4 colour : SV_Target0;
};

[shader("fragment")]
ChosenTarget chosen_fs(ChosenOut v) {
    ChosenTarget o;
    if (v.piece.w != 0.0f) {
        o.colour = v.colour;
        return o;
    }
    // the pixel's distance from the piece (round caps)
    float beyond = max(max(-v.at.x, v.at.x - v.piece.x), 0.0f);
    float dist = length(float2(beyond, v.at.y));
    float cover;
    uint kind = push.mode.x;
    if (kind == CHOSEN_GLOW) {
        // a soft fall-off from the piece's edge out to its reach
        float sigma = max(v.piece.z * 0.5f, 1.0f);
        float r = max(dist - v.piece.y, 0.0f) / sigma;
        cover = exp(-0.5f * r * r);
    } else {
        cover = saturate(v.piece.y + 0.5f - dist);
        if (kind == CHOSEN_THROUGH) {
            // dashed, 6 device px of every 10 along it, fainter
            float dash = v.at.x - 10.0f * floor(v.at.x / 10.0f);
            if (dash > 6.0f) {
                cover = 0.0f;
            }
            cover = cover * asfloat(push.mode.z);
        }
    }
    if (cover <= 0.0f) {
        discard;
    }
    o.colour = v.colour * cover;
    return o;
}
