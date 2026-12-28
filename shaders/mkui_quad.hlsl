// MkUI reference shader for mkui::Quad (mkui/Ui.h), the same math as the MealKit engine's UI pass.
// One instance = one Quad, 6 vertices via SV_VertexID (no vertex buffer): draw(6, quadCount). No depth, no culling.
// Blend: premultiplied alpha (One, OneMinusSrcAlpha). Quads with flags bit 3 (kQuadInvert, "blend invert") want another color blend,
// (OneMinusDstColor, OneMinusSrcColor): draw each run of them by itself. So do flags bits 16-17: 1 add (One, One), 2 multiply
// (DstColor, OneMinusSrcAlpha), 3 screen (OneMinusDstColor, One). Kind 5 (kQuadBackdrop) is drawn as nothing here: blur the target's
// pixels in its box yourself, or leave it. Kind 6 (kQuadLayer) too: it only comes when Host::drawsLayers says yes. Colors are sRGB bytes used as is (write to a non-sRGB view).
// Compile: dxc -T vs_6_0 -E VSMain / -T ps_6_0 -E PSMain (add -spirv for Vulkan; bindings below carry [[vk::binding]]).
// The host binds the Quad array, the two atlases (mkui::AtlasKind, kAtlasSize square) and a linear clamp sampler. A host with more pages an
// atlas (Host::atlasPages) compiles with MKUI_ATLAS_PAGES=1 and binds texture arrays: the page is the whole part of a quad's u.

struct Quad // 112 bytes
{
    float4 rect;     // x, y, w, h (pixels, box before rotation)
    float4 clip;     // x0, y0, x1, y1 (pixels, nothing is drawn outside)
    float4 radii;    // top left, top right, bottom right, bottom left (pixels)
    float4 uv;       // atlas u0, v0, u1, v1
    float4 gradient; // linear: start xy, end xy / radial: center xy, radius xy (box 0..1 coordinates)
    uint color0;     // fill (gradient start), RGBA8 straight alpha
    uint color1;     // gradient end / image brightness
    uint strokeColor;
    uint flags;      // 0-2 kind (0 shape, 1 image, 2 text, 3 shadow, 4 mask, 5 backdrop blur, 6 layer), 3 invert, 4-5 fill (0 solid, 1 linear, 2 radial),
                     // 6-15 mask, 16-17 blend, 18-31 horizontal shear (signed, 1/2500; x -= shear * y before rotation)
    float strokeWidth;
    float rotation;  // radians (around the box center)
    float softness;  // shadow blur (pixels)
    float sdfScale;  // text: screen pixels per atlas value unit
};

cbuffer Frame : register(b0)
{
    float2 screenSize; // back buffer pixels
    uint quadOffset;   // first Quad of this draw in the buffer
    uint pad;
};
[[vk::binding(1)]] StructuredBuffer<Quad> quads : register(t0);
#if MKUI_ATLAS_PAGES
[[vk::binding(2)]] Texture2DArray<float> glyphAtlas : register(t1);
[[vk::binding(3)]] Texture2DArray<float4> imageAtlas : register(t2);
#else
[[vk::binding(2)]] Texture2D<float> glyphAtlas : register(t1);    // R8 SDF
[[vk::binding(3)]] Texture2D<float4> imageAtlas : register(t2);   // RGBA8
#endif
[[vk::binding(4)]] SamplerState linearClamp : register(s0);

// Where in its atlas a point of the quad's box (0..1) is, never past the box: the margin around it would reach into the next picture
#if MKUI_ATLAS_PAGES
float3 atlasAt(Quad q, float2 box01)
{
    float page = floor((q.uv.x + q.uv.z) * 0.5);
    return float3(lerp(q.uv.xy, q.uv.zw, saturate(box01)) - float2(page, 0.0), page);
}
#else
float2 atlasAt(Quad q, float2 box01) { return lerp(q.uv.xy, q.uv.zw, saturate(box01)); }
#endif

struct VSOutput
{
    float4 position : SV_Position;
    float2 local : LOCAL; // pixels relative to box center (before rotation)
    float2 pixel : PIXEL; // pixels of the panel (VSPanel)
    nointerpolation uint quad : QUAD;
};

float4 unpack(uint c)
{
    return float4(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF, c >> 24) / 255.0;
}

VSOutput VSMain(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    Quad q = quads[quadOffset + instanceId];
    const float2 corners[6] = { float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 0), float2(1, 1), float2(0, 1) };
    float2 c = corners[vertexId];
    float margin = q.softness * 2.0 + 1.0; // half pixel outside the border + shadow blur
    float2 half = q.rect.zw * 0.5;
    float2 local = lerp(-half - margin, half + margin, c);
    float shear = float(asint(q.flags) >> 18) / 2500.0; // the pixel shader works unsheared
    float2 sheared = float2(local.x - shear * local.y, local.y);
    float s = sin(q.rotation), co = cos(q.rotation);
    float2 rotated = float2(sheared.x * co - sheared.y * s, sheared.x * s + sheared.y * co);
    float2 pixel = q.rect.xy + half + rotated;
    VSOutput o;
    o.position = float4(pixel.x / screenSize.x * 2.0 - 1.0, 1.0 - pixel.y / screenSize.y * 2.0, 0.0, 1.0);
    o.local = local;
    o.pixel = pixel;
    o.quad = quadOffset + instanceId;
    return o;
}

// Panels in the world (mkui::PanelDraw): draw(6 * panelColumns, quads of the panel) with VSPanel and PSPanel, depth test as the panel asks, no
// depth writes. quadOffset is where the panel's list starts
[[vk::binding(5)]] cbuffer Panel : register(b1)
{
    row_major float4x4 panelTransform; // PanelDraw::transform
    float panelWidth;                  // PanelDraw::width
    float panelCurve;                  // PanelDraw::curve, 0 for a flat one
    uint panelColumns;                 // mkui::panelColumns(panel)
    uint panelPad;
};

VSOutput VSPanel(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    Quad q = quads[quadOffset + instanceId];
    const float2 corners[6] = { float2(0, 0), float2(1, 0), float2(0, 1), float2(1, 0), float2(1, 1), float2(0, 1) };
    float2 c = corners[vertexId % 6];
    c.x = (float(vertexId / 6) + c.x) / float(max(panelColumns, 1u));
    float margin = q.softness * 2.0 + 2.0; // a screen pixel can be larger than the panel's
    float2 half = q.rect.zw * 0.5;
    float2 local = lerp(-half - margin, half + margin, c);
    float shear = float(asint(q.flags) >> 18) / 2500.0;
    float2 sheared = float2(local.x - shear * local.y, local.y);
    float s = sin(q.rotation), co = cos(q.rotation);
    float2 pixel = q.rect.xy + half + float2(sheared.x * co - sheared.y * s, sheared.x * s + sheared.y * co);
    float3 at = float3(pixel, 0.0);
    if (panelCurve > 0.0)
    {
        float a = (pixel.x - panelWidth * 0.5) / panelCurve;
        at.x = panelWidth * 0.5 + sin(a) * panelCurve;
        at.z = (1.0 - cos(a)) * panelCurve;
    }
    VSOutput o;
    o.position = mul(float4(at, 1.0), panelTransform);
    o.local = local;
    o.pixel = pixel;
    o.quad = quadOffset + instanceId;
    return o;
}

// Signed distance of a rounded rectangle with per-corner radii (negative inside)
float roundBox(float2 p, float2 half, float4 r)
{
    float radius = p.x > 0.0 ? (p.y > 0.0 ? r.z : r.y) : (p.y > 0.0 ? r.w : r.x);
    radius = min(radius, min(half.x, half.y));
    float2 d = abs(p) - half + radius;
    return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - radius;
}

// How much of a pixel (its position on the screen) the quad's masks let through. A mask is a quad of kind 4 of the same list that draws nothing:
// a rounded box, with fill bits 1 also a sector (gradient.x: start, gradient.y: length, radians clockwise from the top), with 2 also a
// picture's alpha. Bits 6-15 of the flags name the quad's mask and a mask's own mask: 0 none, n = the list's entry n - 1
// soft: how wide an edge is, in the pixels of the quads (1 on the screen)
float maskCoverage(uint flags, float2 screen, float soft)
{
    float a = 1.0;
    uint index = (flags >> 6) & 0x3FF;
    [loop] for (uint i = 0; i < 4 && index != 0; ++i)
    {
        Quad m = quads[quadOffset + index - 1];
        index = (m.flags >> 6) & 0x3FF;
        float2 half = m.rect.zw * 0.5;
        float2 off = screen - m.rect.xy - half;
        float s = sin(m.rotation), co = cos(m.rotation);
        float2 p = float2(off.x * co + off.y * s, off.y * co - off.x * s);
        p.x += float(asint(m.flags) >> 18) / 2500.0 * p.y;
        a *= saturate(0.5 - roundBox(p, half, m.radii) / soft);
        uint kind = (m.flags >> 4) & 0x3;
        if (kind == 1)
        {
            float middle = m.gradient.x + m.gradient.y * 0.5, h = abs(m.gradient.y) * 0.5;
            float2 dir = float2(sin(middle), -cos(middle)), edge = float2(sin(h), cos(h));
            float2 q = float2(abs(p.x * dir.y - p.y * dir.x), dot(p, dir)); // across the middle, along it
            a *= saturate(0.5 - length(q - edge * max(dot(q, edge), 0.0)) * sign(edge.y * q.x - edge.x * q.y) / soft);
        }
        else if (kind == 2)
        {
            a *= imageAtlas.SampleLevel(linearClamp, atlasAt(m, (p + half) / max(m.rect.zw, 1e-3)), 0).a;
        }
    }
    return a;
}

float4 shade(VSOutput input, float2 screen, float soft)
{
    Quad q = quads[input.quad];
    if (screen.x < q.clip.x || screen.y < q.clip.y || screen.x >= q.clip.z || screen.y >= q.clip.w) discard;

    uint kind = q.flags & 0x7;
    if (kind >= 4) discard; // a mask, a backdrop blur, a layer
    float masked = maskCoverage(q.flags, screen, soft);
    float2 half = q.rect.zw * 0.5;
    float2 box01 = (input.local + half) / max(q.rect.zw, 1e-3);
    float d = roundBox(input.local, half, q.radii);
    float coverage = saturate(0.5 - d / soft);

    if (kind == 3) // shadow
    {
        float blur = max(q.softness, 0.5 * soft);
        float a = 1.0 - smoothstep(-blur, blur, d);
        float4 c = unpack(q.color0);
        return float4(c.rgb, 1.0) * (c.a * a * masked);
    }
    if (kind == 2) // text (SDF, 0.5 = edge)
    {
        float s = glyphAtlas.SampleLevel(linearClamp, atlasAt(q, box01), 0);
        float inside = (s - 0.5) * q.sdfScale / soft; // screen px inside the edge
        float a = saturate(inside + 0.5);
        float4 c = unpack(q.color0);
        if (((q.flags >> 4) & 0x3) == 1) // linear, over the glyph's box ("textFill")
        {
            float2 from = q.gradient.xy, along = q.gradient.zw - q.gradient.xy;
            c = lerp(c, unpack(q.color1), saturate(dot(box01 - from, along) / max(dot(along, along), 1e-6)));
        }
        if (q.strokeWidth > 0.0) // outline: strokeWidth screen px outside the edge in strokeColor
        {
            float o = saturate(inside + 0.5 + q.strokeWidth / soft) - a;
            float4 k = unpack(q.strokeColor);
            return float4(c.rgb * c.a * a + k.rgb * k.a * o, c.a * a + k.a * o) * masked;
        }
        return float4(c.rgb, 1.0) * (c.a * a * masked);
    }

    float4 fill;
    if (kind == 1) // image (multiplied by color)
    {
        float4 tint = unpack(q.color0);
        if (((q.flags >> 4) & 0x3) == 1) // linear: the tint runs from color0 to strokeColor (gradientField)
        {
            float2 a = q.gradient.xy, ab = q.gradient.zw - q.gradient.xy;
            tint = lerp(tint, unpack(q.strokeColor), saturate(dot(box01 - a, ab) / max(dot(ab, ab), 1e-6)));
        }
        fill = imageAtlas.SampleLevel(linearClamp, atlasAt(q, box01), 0) * tint;
        float4 bright = unpack(q.color1); // brightness: toward white or black by its alpha
        fill.rgb = lerp(fill.rgb, bright.rgb, bright.a);
    }
    else
    {
        uint paint = (q.flags >> 4) & 0x3;
        float4 c0 = unpack(q.color0);
        fill = c0;
        if (paint == 1)
        {
            float2 a = q.gradient.xy, b = q.gradient.zw;
            float2 ab = b - a;
            float t = saturate(dot(box01 - a, ab) / max(dot(ab, ab), 1e-6));
            fill = lerp(c0, unpack(q.color1), t);
        }
        else if (paint == 2)
        {
            float t = saturate(length((box01 - q.gradient.xy) / max(q.gradient.zw, 1e-4)));
            fill = lerp(c0, unpack(q.color1), t);
        }
    }

    // Inner border: from the outer edge to strokeWidth inward
    float inner = q.strokeWidth > 0.0 ? saturate(0.5 - (d + q.strokeWidth) / soft) : coverage;
    float strokeCoverage = coverage - inner;
    float4 stroke = unpack(q.strokeColor);
    float3 rgb = fill.rgb * fill.a * inner + stroke.rgb * stroke.a * strokeCoverage;
    float alpha = fill.a * inner + stroke.a * strokeCoverage;
    return float4(rgb, alpha) * masked;
}

float4 PSMain(VSOutput input) : SV_Target { return shade(input, input.position.xy, 1.0); }

float4 PSPanel(VSOutput input) : SV_Target
{
    float2 dx = ddx(input.pixel), dy = ddy(input.pixel); // panel pixels to the next screen pixel
    return shade(input, input.pixel, max(sqrt(abs(dx.x * dy.y - dx.y * dy.x)), 1e-3));
}
