#include "PressScene.h"

#include <cstdio>

#include "util/oled_fonts.h"

namespace ui {

namespace {

constexpr float kPi = 3.14159265f;

constexpr Rgb kText{230, 230, 220}, kDim{90, 96, 100}, kDark{30, 34, 40};
constexpr Rgb kAmber{232, 156, 48}, kCyan{48, 196, 196}, kHot{255, 84, 32};
constexpr Rgb kSteel{150, 158, 168}, kSteelLight{208, 214, 220}, kSteelDark{70, 78, 90};
constexpr Rgb kFrame{44, 52, 64}, kBlack{0, 0, 0}, kRed{255, 48, 48};

constexpr int kBeltY = 154;
constexpr float kTallest = 72.f;
constexpr float kOpenGap = 82.f;
constexpr int kHeadX = 100, kHeadW = 40, kHeadH = 13;
constexpr int kExit = kHeadX + kHeadW;
constexpr int kTunnelW = 86, kTunnelH = 80;
constexpr int kCylinderY = 34, kCylinderH = 24;
constexpr Vec kGauge{272.f, 48.f};
constexpr float kGaugeR = 21.f;

void text(Canvas& g, int x, int y, const char* s, const FontDef& f, Rgb c) {
    for (; *s; ++s, x += f.FontWidth) {
        if (*s < 32 || *s > 126) continue;
        for (int row = 0; row < f.FontHeight; ++row) {
            const uint16_t bits = f.data[(*s - 32) * f.FontHeight + row];
            for (int col = 0; col < f.FontWidth; ++col)
                if ((bits << col) & 0x8000) g.rect(x + col, y + row, 1, 1, c);
        }
    }
}

float heightOf(float peak) { return kTallest * std::sqrt(clamp01(peak)); }

Vec onGauge(float v, float r) {
    const float a = (0.75f + 1.5f * clamp01(v)) * kPi;
    return {kGauge.x + std::cos(a) * r, kGauge.y + std::sin(a) * r};
}

}  // namespace

float PressScene::pieceX(int i) const {
    const float part = static_cast<float>(samples_ % duck::Ducker::kSliceSamples)
                       / duck::Ducker::kSliceSamples;
    return kExit + (i - 1 + part) * kPitch;
}

void PressScene::update(float dt, const duck::Ducker& d, const PanelState& p, float threshold) {
    panel_ = p;
    fade_ += ((p.bypass ? 1.f : 0.f) - fade_) * clamp01(10.f * dt);
    samples_ = d.samples();
    reduction_ = d.reductionDb();
    threshold_ = clamp01((threshold + 60.f) / 60.f);
    // The needle rises at once and falls slowly, so that short hits can be seen.
    const float key = clamp01((d.keyDb() + 60.f) / 60.f);
    needle_ = key > needle_ ? key : needle_ + (key - needle_) * clamp01(9.f * dt);

    // Move the audio along the belt. Slice "newest" is still being filled, and is the one under the
    // press: every slice keeps the gain it was heard with.
    const float left = std::pow(10.f, -reduction_ / 40.f);  // 12 dB is half the height
    const uint32_t newest = samples_ / duck::Ducker::kSliceSamples;
    const int moved = static_cast<int>(std::min<uint32_t>(newest - newest_, kPieces));
    newest_ = newest;
    for (int i = kPieces - 1; i >= moved; --i) pieces_[i] = pieces_[i - moved];
    for (int i = 0; i <= moved && i < kPieces; ++i) {
        pieces_[i].raw = newest >= static_cast<uint32_t>(i) ? heightOf(d.slice(newest - i)) : 0.f;
        if (i < moved) pieces_[i].left = left;
    }
    pieces_[0].left = std::min(pieces_[0].left, left);
    raw_ = std::max(pieces_[0].raw, pieces_[1].raw);

    // The press rests on the audio below it. The head follows the gain directly, so it moves in
    // time with the sound.
    const float below = raw_;
    contact_ += (std::max(below, 14.f) - contact_) * clamp01(12.f * dt);
    const float touch = clamp01(reduction_ / 1.5f);
    const float squeezed = std::max(3.f, contact_ * left);
    const float gap = lerp(kOpenGap, squeezed, touch);
    if (gap_ - gap > 12.f)
        for (int side = 0; side < 2; ++side)
            for (int i = 0; i < 2; ++i) {
                Puff& f = puffs_[nextPuff_++ % 10];
                const float out = side ? 1.f : -1.f;
                f.p = {side ? kHeadX + kHeadW + 2.f : kHeadX - 2.f, kBeltY - 4.f - 5.f * i};
                f.v = {out * (46.f + 26.f * i), -14.f - 16.f * i};
                f.age = 0.f;
            }
    gap_ = gap;
    for (Puff& f : puffs_) {
        if (f.age >= 1.f) continue;
        f.age += dt * 2.4f;
        f.p = f.p + f.v * dt;
    }
}

void PressScene::drawHeader(Canvas& g) const {
    char line[16];
    text(g, 12, 8, "DUCKER", Font_11x18, kAmber);
    std::snprintf(line, sizeof(line), "%d/2", panel_.screen + 1);
    text(g, 12, 30, line, Font_7x10, kText);
    if (panel_.bypass) {
        text(g, 40, 30, "BYPASS", Font_7x10, kText);
    } else {
        const int db = static_cast<int>(reduction_ + 0.5f);
        std::snprintf(line, sizeof(line), "%ddB", -db);
        text(g, 40, 30, line, Font_7x10, db > 0 ? kHot : kDim);
    }
}

void PressScene::drawBelt(Canvas& g) const {
    g.rect(0, kBeltY, kWidth, 3, kSteelDark);
    g.rect(0, kBeltY + 3, kWidth, 10, kDark);
    g.rect(0, kBeltY + 13, kWidth, 2, kSteelDark);
    constexpr int kTread = 16;
    // One tread per four slices keeps the belt and the audio at the same speed.
    const uint32_t loop = duck::Ducker::kSliceSamples * (kTread / kPitch);
    const int shift = static_cast<int>(samples_ % loop * kTread / loop);
    for (int x = shift - kTread; x < kWidth; x += kTread) g.rect(x, kBeltY, 3, 3, kSteel);
    const float turn = 2.f * kPi * shift / kTread;
    for (int x = 20; x < kWidth; x += 56) {
        const Vec c{static_cast<float>(x), kBeltY + 8.f};
        g.disc(c, 4.5f, kSteel);
        g.disc({c.x + 2.5f * std::cos(turn), c.y + 2.5f * std::sin(turn)}, 1.2f, kDark);
    }
}

void PressScene::drawAudio(Canvas& g) const {
    const auto block = [&](int x, int w, float raw, float height) {
        const int h = static_cast<int>(height + 0.5f);
        if (h < 1) return;
        const Rgb c = mix(kCyan, kHot, raw > 1.f ? (1.f - height / raw) * 2.2f : 0.f);
        g.rect(x, kBeltY - h, w, h, c);
        g.rect(x, kBeltY - h, w, std::min(h, 2), mix(c, {255, 255, 255}, 0.45f));
    };
    for (int i = 0; i < kPieces; ++i)
        block(static_cast<int>(std::floor(pieceX(i))), kPitch - 1, pieces_[i].raw,
              pieces_[i].raw * pieces_[i].left);
    // Under the press: one block, coming out of the tunnel.
    g.rect(kTunnelW, 0, kExit - kTunnelW, kBeltY, kBlack);
    block(kTunnelW, kExit - kTunnelW, raw_, std::min(raw_, gap_));
}

void PressScene::drawTunnel(Canvas& g) const {
    const int top = kBeltY - kTunnelH;
    g.rect(0, top, kTunnelW, kTunnelH, kFrame);
    g.rect(0, top, kTunnelW, 2, kSteelDark);
    g.rect(kTunnelW - 5, top, 5, kTunnelH, kSteelDark);
    for (int y = top + 8; y < kBeltY; y += 21) g.rect(kTunnelW - 4, y, 3, 3, kSteel);
    // Arrows light up with the sound going in.
    const float level = raw_ / kTallest;
    for (int i = 0; i < 3; ++i) {
        const Rgb c = mix(kDark, kCyan, level * 3.f - i);
        const Vec tip{32.f + 18.f * i, kBeltY - 38.f};
        g.line(tip + Vec{-9.f, -11.f}, tip, 4.f, c);
        g.line(tip + Vec{-9.f, 11.f}, tip, 4.f, c);
    }
}

void PressScene::drawPress(Canvas& g) const {
    constexpr int kMid = kHeadX + kHeadW / 2;
    const int headY = kBeltY - static_cast<int>(gap_ + 0.5f) - kHeadH;

    // Frame: a post on either side and a beam across.
    for (int x : {kHeadX - 12, kHeadX + kHeadW + 6}) {
        g.rect(x, kCylinderY - 8, 6, kBeltY - kCylinderY + 8, kFrame);
        g.rect(x, kCylinderY - 8, 1, kBeltY - kCylinderY + 8, kSteelDark);
    }
    g.rect(kHeadX - 16, kCylinderY - 12, kHeadW + 32, 9, kFrame);
    g.rect(kHeadX - 16, kCylinderY - 12, kHeadW + 32, 1, kSteelDark);

    // Rod, cylinder and the hose from the gauge.
    g.rect(kMid - 5, kCylinderY + kCylinderH, 10, std::max(0, headY - kCylinderY - kCylinderH),
           kSteel);
    g.rect(kMid - 3, kCylinderY + kCylinderH, 3, std::max(0, headY - kCylinderY - kCylinderH),
           kSteelLight);
    const float press = clamp01(reduction_ / 24.f);
    g.rect(kMid - 13, kCylinderY - 3, 26, kCylinderH + 3, kSteelDark);
    const int oil = static_cast<int>(press * (kCylinderH - 6) + 0.5f);
    g.rect(kMid - 9, kCylinderY + 3, 18, kCylinderH - 6, kDark);
    g.rect(kMid - 9, kCylinderY + 3, 18, oil, kHot);
    Vec from{kMid + 13.f, kCylinderY + 5.f};
    const Vec bend{205.f, 88.f}, to{kGauge.x - kGaugeR + 1.f, kGauge.y + 8.f};
    Vec last = from;
    for (int i = 1; i <= 10; ++i) {
        const float t = i / 10.f;
        const Vec p = lerp(lerp(from, bend, t), lerp(bend, to, t), t);
        g.line(last, p, 3.f, mix(kSteelDark, kHot, press));
        last = p;
    }

    // Head with warning stripes.
    g.rect(kHeadX, headY, kHeadW, kHeadH, kSteel);
    g.rect(kHeadX, headY, kHeadW, 2, kSteelLight);
    for (int y = 0; y < 6; ++y)
        for (int x = 0; x < kHeadW; ++x)
            g.rect(kHeadX + x, headY + 4 + y, 1, 1, (x + y) % 12 < 6 ? kAmber : kBlack);
    g.rect(kHeadX, headY + kHeadH - 2, kHeadW, 2, kSteelDark);

    for (const Puff& f : puffs_)
        if (f.age < 1.f) g.disc(f.p, 2.f + 5.f * f.age, kSteelLight, 0.55f * (1.f - f.age));
}

void PressScene::drawGauge(Canvas& g) const {
    g.ellipse(kGauge, kGaugeR, kGaugeR, kDark, kSteel, 2.f);
    for (int i = 0; i <= 6; ++i)
        g.line(onGauge(i / 6.f, kGaugeR - 6.f), onGauge(i / 6.f, kGaugeR - 3.f), 1.f, kDim);
    g.line(onGauge(threshold_, kGaugeR - 8.f), onGauge(threshold_, kGaugeR + 3.f), 2.5f, kRed);
    g.line(kGauge, onGauge(needle_, kGaugeR - 6.f), 2.f, needle_ > threshold_ ? kHot : kText);
    g.disc(kGauge, 2.5f, kSteelLight);
    text(g, static_cast<int>(kGauge.x) - 14, static_cast<int>(kGauge.y - kGaugeR) - 15, "IN 3",
         Font_7x10, kDim);
}

void PressScene::drawParams(Canvas& g) const {
    char line[16];
    for (int i = 0; i < 4; ++i) {
        const int x = 12 + i * 76;
        const int param = panel_.screen * 4 + i;
        const Rgb c = panel_.caught[i] ? kCyan : kDim;
        text(g, x, 178, duck::kParams[param].name, Font_7x10, kText);
        duck::format(param, panel_.value[i], line, sizeof(line));
        text(g, x, 192, line, Font_7x10, panel_.caught[i] ? kCyan : kAmber);
        g.rect(x, 208, 64, 7, kDark);
        g.rect(x, 208, static_cast<int>(panel_.value[i] * 64.f + 0.5f), 7, c);
        // Until the knob reaches the stored value, show where the knob is.
        if (!panel_.caught[i]) {
            const int at = x + static_cast<int>(panel_.knob[i] * 62.f);
            g.rect(at, 205, 2, 13, kAmber);
            text(g, x, 222, "CATCH", Font_6x8, kAmber);
        }
    }
}

void PressScene::draw(Canvas& g) const {
    g.setFade(0.f);
    g.clear();
    g.setFade(fade_ * 0.85f);
    drawAudio(g);
    drawBelt(g);
    drawTunnel(g);
    drawPress(g);
    drawGauge(g);
    g.setFade(0.f);
    drawHeader(g);
    drawParams(g);
}

}  // namespace ui
