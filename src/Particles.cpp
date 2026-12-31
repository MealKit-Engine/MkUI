// "particles": small emitters on nodes (confetti, sparkles, coins). Stepped with the frame's time, kept in logical units from the
// node's corner, so they move with it. A view's own thing: not deterministic between machines, and none with reduced motion
#include "UiImpl.h"

namespace mkui {

namespace {

constexpr size_t kMostParticles = 500; // of one node

f32 random01(u32& seed) { // xorshift: each node its own, so a test sees the same every run
    seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
    return static_cast<f32>(seed >> 8) * (1.0f / 16777216.0f);
}

f32 between(u32& seed, const f32 (&range)[2]) { return range[0] + (range[1] - range[0]) * random01(seed); }

u8 channel(u32 c, int i) { return static_cast<u8>(c >> (i * 8)); }

} // namespace

void System::Impl::stepParticles(RNode& n, const Node& d, f32 dt) {
    const Particles& p = d.particles;
    if (!p.on() || !n.visible || (calm && !d.keepMotion)) {
        n.particles.clear();
        n.particleDue = 0.0f, n.burstDone = false;
        return;
    }
    if (n.particleSeed == 0) n.particleSeed = 2463534242u + n.src * 7919u + static_cast<u32>(n.listIndex + 1) * 104729u;
    for (Particle& q : n.particles) {
        q.age += dt;
        q.vx += p.gravity[0] * dt, q.vy += p.gravity[1] * dt;
        q.x += q.vx * dt, q.y += q.vy * dt;
        q.angle += q.spin * dt;
    }
    std::erase_if(n.particles, [](const Particle& q) { return q.age >= q.life; });
    const auto emit = [&] {
        if (n.particles.size() >= kMostParticles) return;
        Particle q;
        q.x = n.rect.w * random01(n.particleSeed), q.y = n.rect.h * random01(n.particleSeed);
        const f32 way = (p.direction + (random01(n.particleSeed) - 0.5f) * p.spread) * kDegToRad;
        const f32 speed = between(n.particleSeed, p.speed);
        q.vx = std::sin(way) * speed, q.vy = -std::cos(way) * speed;
        q.life = between(n.particleSeed, p.life);
        q.spin = between(n.particleSeed, p.spin);
        n.particles.push_back(q);
    };
    if (!std::exchange(n.burstDone, true))
        for (u32 i = 0; i < p.burst; ++i) emit();
    n.particleDue = std::min(n.particleDue + p.rate * dt, static_cast<f32>(kMostParticles));
    for (; n.particleDue >= 1.0f; n.particleDue -= 1.0f) emit();
}

void System::Impl::emitParticles(Screen& s, const RNode& n, const Node& d, const Rect& r, f32 k, f32 opacity, const f32 clip[4], u32 mask) {
    if (n.particles.empty()) return;
    const Particles& p = d.particles;
    const u32 c0 = p.colored ? theme.color(p.color0, rgba(255, 255, 255, 255)) : rgba(255, 255, 255, 255);
    const u32 c1 = p.colored ? theme.color(p.color1, c0) : rgba(255, 255, 255, 0);
    const std::string* picture = d.kind == NodeKind::Frame ? imagePathOf(s, n, d) : nullptr;
    for (const Particle& q : n.particles) {
        const f32 t = q.age / q.life;
        u32 color = 0;
        for (int i = 0; i < 4; ++i) {
            const f32 a = static_cast<f32>(channel(c0, i)), b = static_cast<f32>(channel(c1, i));
            color |= static_cast<u32>(a + (b - a) * t + 0.5f) << (i * 8);
        }
        color = withAlpha(color, opacity);
        const f32 side = (p.size[0] + (p.size[1] - p.size[0]) * t) * k;
        if ((color >> 24) == 0 || side <= 0.0f) continue;
        Quad out;
        std::memcpy(out.clip, clip, sizeof(out.clip));
        out.rect[0] = r.x + q.x * k - side * 0.5f, out.rect[1] = r.y + q.y * k - side * 0.5f;
        out.rect[2] = out.rect[3] = side;
        out.rotation = q.angle * kDegToRad;
        out.color0 = out.color1 = color;
        if (picture) {
            const ImageInfo img = atlas.picture(*picture, side, side);
            if (!img.valid || img.loading) continue;
            out.uv[0] = img.u0, out.uv[1] = img.v0, out.uv[2] = img.u1, out.uv[3] = img.v1;
            out.color1 = 0;
            out.flags = kQuadImage;
        } else {
            for (f32& radius : out.radii) radius = side * 0.5f;
            out.flags = kQuadShape;
        }
        out.flags |= mask << kQuadMaskShift;
        quads.push_back(out);
    }
}

} // namespace mkui
