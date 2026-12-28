#include "FreezeScene.h"

#include <cstdio>

#include "util/oled_fonts.h"

namespace ui {

namespace {

using sl::FreezeState;

constexpr float kPi = 3.14159265f;

constexpr Rgb kText{230, 230, 220}, kDim{90, 96, 100}, kDark{30, 34, 40};
constexpr Rgb kAmber{232, 156, 48}, kCyan{48, 196, 196}, kHot{255, 84, 32}, kWhite{255, 255, 255};
constexpr Rgb kSteel{150, 158, 168}, kSteelLight{208, 214, 220}, kSteelDark{70, 78, 90};
constexpr Rgb kFrame{44, 52, 64}, kBlack{0, 0, 0};
constexpr Rgb kIce{150, 215, 245}, kIceDeep{22, 58, 92}, kCold{8, 20, 36};

// Belt: two drums, with the audio on the outside.
constexpr float kLeft = 38.f, kRight = 282.f, kMiddle = 134.f, kRadius = 10.f;
constexpr float kStraight = kRight - kLeft;
constexpr float kPath = 2.f * kStraight + 2.f * kPi * kRadius;
constexpr int kPitch = 4;
constexpr float kTallest = 26.f;
constexpr float kFurnaceX = 60.f;

constexpr int kRoomX = 104, kRoomY = 50, kRoomW = 206, kRoomH = 40;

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
float fraction(float v) { return v - std::floor(v); }

// A point on the belt, d pixels after the furnace, and the direction away from the belt.
void onBelt(float d, Vec& at, Vec& out) {
    d += kFurnaceX - kLeft;
    if (d >= kPath) d -= kPath;
    const float turn = kPi * kRadius;
    if (d < kStraight) {
        at = {kLeft + d, kMiddle - kRadius};
        out = {0.f, -1.f};
    } else if (d < kStraight + turn) {
        const float a = (d - kStraight) / kRadius - kPi / 2.f;
        out = {std::cos(a), std::sin(a)};
        at = Vec{kRight, kMiddle} + out * kRadius;
    } else if (d < 2.f * kStraight + turn) {
        at = {kRight - (d - kStraight - turn), kMiddle + kRadius};
        out = {0.f, 1.f};
    } else {
        const float a = (d - 2.f * kStraight - turn) / kRadius + kPi / 2.f;
        out = {std::cos(a), std::sin(a)};
        at = Vec{kLeft, kMiddle} + out * kRadius;
    }
}

void stripes(Canvas& g, int x, int y, int w, int h) {
    for (int yy = 0; yy < h; ++yy)
        for (int xx = 0; xx < w; ++xx)
            g.rect(x + xx, y + yy, 1, 1, (xx + yy) % 12 < 6 ? kAmber : kBlack);
}

bool on(FreezeState s) { return s == FreezeState::Frozen || s == FreezeState::ReleaseArmed; }
bool armed(FreezeState s) { return s == FreezeState::Armed || s == FreezeState::ReleaseArmed; }

}  // namespace

// Reads the bars before `end`, which may still be to come.
void FreezeScene::look(const HeardTape& tape, Bars& into, float bars, float end) const {
    into.count = bars;
    const uint32_t now = tape.now();
    const float framesPerBar = 240.f / std::max(status_.bpm, 30.f) * 48000.f;
    for (int i = 0; i < kColumns; ++i) {
        const float from = end - bars + bars * i / kColumns;
        into.level[i] = tape.level(now, (status_.barPos - from) * framesPerBar,
                                 (status_.barPos - from - bars / kColumns) * framesPerBar);
    }
}

void FreezeScene::update(float dt, const sl::Engine& e, const HeardTape& tape,
                         const FreezePanel& p) {
    panel_ = p;
    status_ = e.status();
    time_ = std::fmod(time_ + dt, 60.f);

    // A loop shorter than two seconds is drawn several times, or the belt would only blur.
    const float seconds = status_.odLenBars * 240.f / std::max(status_.bpm, 30.f);
    repeats_ = seconds > 0.f ? std::max(1.f, std::ceil(2.f / seconds - 0.01f)) : 1.f;

    // Whatever was just written is hot.
    const float head = std::max(status_.odHeadFrac, 0.f);
    const float bars = std::max(0.f, status_.barPos - lastBar_);
    lastBar_ = status_.barPos;
    const float moved = status_.odLenBars > 0.f ? bars / status_.odLenBars : 0.f;
    lastHead_ = head;
    if (fresh_ < 1e6f) fresh_ += moved;
    for (float& h : heat_) h *= 1.f - clamp01(dt * 0.9f);
    const int bin = static_cast<int>(head * kBins) % kBins;
    if (headBin_ < 0 || moved >= 1.f) headBin_ = (bin + 1) % kBins;
    for (int n = 0; n < kBins; ++n) {
        heat_[headBin_] = p.dryIn && p.input > 0.004f ? 1.f : 0.f;
        if (headBin_ == bin) break;
        headBin_ = (headBin_ + 1) % kBins;
    }
    glow_ += ((p.dryIn ? 0.35f + 0.65f * std::sqrt(clamp01(p.input * 2.f)) : 0.f) - glow_)
             * clamp01(12.f * dt);

    // Freezer.
    const FreezeState now = status_.freeze;
    if (on(now) && !on(before_)) {
        // Rounded: the position can fall just short of the bar line.
        look(tape, ice_, std::max(1.f, status_.freezeBars), std::round(status_.barPos));
        frost_ = p.fadeIn == sl::Transition::Dancefloor ? 1.f : 0.f;
        fresh_ = 0.f;
    }
    if (!on(now) && on(before_) && p.fadeOut == sl::Transition::Dancefloor)
        for (int i = 0; i < 24; ++i) {
            Shard& s = shards_[i];
            s.p = {kRoomX + kRoomW * (i + 0.5f) / 24.f, kRoomY + 10.f + (i * 7) % 24};
            s.v = {((i * 37) % 21 - 10) * 7.f, -30.f - (i * 53) % 50};
            s.age = 0.f;
        }
    before_ = now;
    frost_ = std::max(0.f, frost_ - dt * 2.5f);
    look(tape, live_,
         static_cast<float>(sl::kFreezeLengthBars[sl::choiceIndex(
             sl::ParamId::FreezeLength, e.getParam(sl::ParamId::FreezeLength))]),
         std::floor(status_.barPos) + 1.f);
    const float ice = status_.frozenGain > 0.01f ? status_.frozenGain : 0.f;
    wall_ = ice / std::max(ice + status_.dryGain, 0.01f);

    for (Shard& s : shards_) {
        if (s.age >= 1.f) continue;
        s.age += dt * 1.6f;
        s.v.y += 420.f * dt;
        s.p = s.p + s.v * dt;
    }
}

void FreezeScene::drawHeader(Canvas& g) const {
    char line[24];
    text(g, 12, 8, "FREEZE", Font_11x18, kAmber);
    std::snprintf(line, sizeof(line), "%d/2", panel_.knobs.screen + 1);
    text(g, 12, 30, line, Font_7x10, kText);

    const bool blink = fraction(time_ * 3.f) < 0.5f;
    if (panel_.tapping) {
        text(g, 98, 8, panel_.taps ? "TAP" : "TAP NOW", Font_11x18, kAmber);
    } else {
        const char* state = "";
        Rgb c = kIce;
        switch (status_.freeze) {
            case FreezeState::Armed: state = "ARMED"; c = blink ? kAmber : kDim; break;
            case FreezeState::Frozen: state = status_.dryGain > 0.01f ? "FREEZING" : "FROZEN"; break;
            case FreezeState::ReleaseArmed: state = "RELEASE"; c = blink ? kAmber : kDim; break;
            case FreezeState::Off: state = thawing() ? "THAWING" : ""; break;
        }
        if (*state) {
            text(g, 98, 8, state, Font_11x18, c);
        } else if (panel_.stopped) {
            text(g, 98, 8, "STOPPED", Font_11x18, kDim);
        } else {
            std::snprintf(line, sizeof(line), "AFTER %s", panel_.source);
            text(g, 98, 13, line, Font_7x10, kDim);
        }
    }
    std::snprintf(line, sizeof(line), "%d %s", static_cast<int>(panel_.bpm + 0.5f), panel_.synced ? "SYNC" : "BPM");
    text(g, 98, 30, line, Font_7x10, panel_.tapping ? kAmber : (panel_.synced ? kCyan : kText));

    // Beats of the bar. Everything the freezer does happens on the first.
    const int beat = static_cast<int>(fraction(status_.barPos) * 4.f);
    for (int i = 0; i < 4; ++i)
        g.disc({168.f + 13.f * i, 35.f}, i == beat && !panel_.stopped ? 4.f : 2.5f,
               i == beat && !panel_.stopped ? (i ? kText : kHot) : kDim);
}

void FreezeScene::drawMeters(Canvas& g, const sl::Engine& e) const {
    const float head = std::max(0.f, status_.freezeHeadFrac);
    const float frozen = ice_.level[std::min(kColumns - 1, static_cast<int>(head * kColumns))];
    // An empty belt is not part of the mix.
    float fullest = 0.f;
    for (int i = 0; i < kBins; ++i) fullest = std::max(fullest, e.overdubOverview(i));
    const float blend = status_.odActive && fullest > 0.003f ? e.getParam(sl::ParamId::BufferBlend) : 0.f;
    const float loop = e.overdubOverview(static_cast<int>(std::max(0.f, status_.odHeadFrac) * kBins) % kBins);
    const struct {
        const char* name;
        Rgb colour;
        float gain, level;
    } rows[] = {{"LIVE", kCyan, status_.dryGain, std::sqrt(clamp01(panel_.input * status_.dryGain))},
                {"ICE", kIce, status_.frozenGain, frozen * std::sqrt(clamp01(status_.frozenGain))},
                {"LOOP", kHot, blend, std::sqrt(clamp01(loop * blend))}};
    constexpr int kWidest = 56;
    int y = 9;
    for (const auto& row : rows) {
        const bool heard = row.gain > 0.01f;
        text(g, 226, y, row.name, Font_6x8, heard ? row.colour : kDim);
        // Dim: how far it is faded in. Bright: what is sounding.
        g.rect(254, y, kWidest, 7, kDark);
        g.rect(254, y, static_cast<int>(kWidest * clamp01(row.gain) + 0.5f), 7, mix(kDark, row.colour, 0.35f));
        if (heard) g.rect(254, y, static_cast<int>(kWidest * clamp01(row.level) + 0.5f), 7, row.colour);
        y += 12;
    }
}

// The moulds or the ice, as far as they lie between two edges of the room.
void FreezeScene::drawBlocks(Canvas& g, bool ice, int from, int to) const {
    if (to <= from) return;
    const Bars& bars = ice ? ice_ : live_;
    const auto part = [&](int x, int y, int w, int h, Rgb c) {
        const int a = std::max(x, kRoomX + from), b = std::min(x + w, kRoomX + to);
        if (b > a) g.rect(a, y, b - a, h, c);
    };
    part(kRoomX, kRoomY, kRoomW, kRoomH, ice ? kCold : kBlack);
    const int blocks = std::max(1, static_cast<int>(bars.count + 0.5f));
    const float width = static_cast<float>(kRoomW) / blocks;
    const bool pending = status_.freeze == FreezeState::Armed && fraction(time_ * 3.f) < 0.5f;
    // Ice: where the loop plays. Live: where the last mould is being filled.
    const float head = ice ? status_.freezeHeadFrac * kRoomW
                           : (blocks - 1 + fraction(status_.barPos)) * width;
    constexpr int kTall = kRoomH - 8, kTop = kRoomY + 4;
    for (int b = 0; b < blocks; ++b) {
        const int x = kRoomX + static_cast<int>(b * width) + 2;
        const int w = static_cast<int>(width) - 4;
        if (ice) {
            part(x, kTop, w, kTall, mix(kIceDeep, kWhite, frost_ * 0.8f));
            part(x, kTop, w, 1, kIce);
            part(x, kTop, 1, kTall, kIce);
            part(x + 3, kTop + 3, 1, kTall / 3, kWhite);
        } else {
            // A mould, open at the top.
            const Rgb c = pending ? kIce : kSteelDark;
            part(x, kTop, 1, kTall, c);
            part(x + w - 1, kTop, 1, kTall, c);
            part(x, kTop + kTall - 1, w, 1, c);
        }
        for (int i = 5; i + 2 < w; i += 3) {
            const float at = static_cast<float>(x - kRoomX + i);
            const int column = std::min(kColumns - 1, static_cast<int>(at / kRoomW * kColumns));
            const int h = static_cast<int>((kTall - 6) * bars.level[column] + 0.5f);
            if (h < 1) continue;
            const bool playing = ice && std::fabs(at - head) < 3.f;
            part(x + i, kTop + (kTall - h) / 2, 2, h,
                 playing ? kWhite : (ice ? mix(kIceDeep, kIce, 0.7f) : kCyan));
        }
    }
    if (head >= 0.f)
        part(kRoomX + static_cast<int>(head), kRoomY, 1, kRoomH, ice ? kWhite : kAmber);
}

void FreezeScene::drawFreezer(Canvas& g) const {
    g.rect(kRoomX - 4, kRoomY - 4, kRoomW + 8, kRoomH + 8, kFrame);
    g.rect(kRoomX - 4, kRoomY - 4, kRoomW + 8, 1, kSteelDark);
    const int wall = static_cast<int>(kRoomW * wall_ + 0.5f);
    drawBlocks(g, true, 0, wall);
    drawBlocks(g, false, wall, kRoomW);
    if (wall > 0 && wall < kRoomW) {
        const int x = kRoomX + wall;
        // Icicles point to where the wall is going.
        const bool freezing = on(status_.freeze);
        for (int y = 0; y < kRoomH; ++y) {
            const int spike = 5 - std::abs(y % 10 - 5);
            if (freezing) g.rect(x, kRoomY + y, std::min(spike, kRoomX + kRoomW - x), 1, kIce);
        }
        g.rect(x - 1, kRoomY, 2, kRoomH, kWhite);
        for (int i = 0; i < 3 && !freezing; ++i) {
            const float fall = fraction(time_ * 1.3f + i * 0.37f);
            g.disc({x + 3.f * (i - 1), kRoomY + kRoomH - 6.f + fall * 20.f}, 1.5f, kIce, 1.f - fall);
        }
    }

    // Beacon: something will happen on the next bar.
    const bool flash = armed(status_.freeze) && fraction(time_ * 3.f) < 0.5f;
    g.disc({kRoomX - 11.f, kRoomY + 4.f}, 5.f, flash ? kAmber : kFrame);
    if (flash) g.disc({kRoomX - 11.f, kRoomY + 4.f}, 8.f, kAmber, 0.3f);

    for (const Shard& s : shards_)
        if (s.age < 1.f && s.p.y < 172.f)
            g.line(s.p, s.p + Vec{4.f, 3.f}, 3.f, kIce, 1.f - s.age);
}

void FreezeScene::drawBelt(Canvas& g, const sl::Engine& e) const {
    const float loops = status_.odLenBars > 0.f ? status_.barPos / (status_.odLenBars * repeats_) : 0.f;
    const float travel = fraction(loops) * kPath;

    // Audio. The piece at the furnace is the newest, the one arriving there the oldest.
    if (status_.odActive) {
        const float shift = std::fmod(travel, static_cast<float>(kPitch));
        for (float d = shift; d < kPath - 1.f; d += kPitch) {
            const float ago = d / kPath * repeats_;  // in loops
            if (ago > fresh_) break;
            const int bin = static_cast<int>(fraction(status_.odHeadFrac - ago + 8.f) * kBins) % kBins;
            const float h = heightOf(e.overdubOverview(bin));
            if (h < 1.f) continue;
            const Rgb c = mix(kCyan, kHot, heat_[bin] * 1.4f);
            Vec at, out;
            onBelt(d, at, out);
            const int tall = static_cast<int>(h + 0.5f);
            if (out.x == 0.f) {
                const int x = static_cast<int>(at.x), y = static_cast<int>(at.y);
                const Rgb tip = mix(c, kWhite, 0.45f);
                if (out.y < 0.f) {
                    g.rect(x, y - tall, kPitch - 1, tall, c);
                    g.rect(x, y - tall, kPitch - 1, std::min(tall, 2), tip);
                } else {
                    g.rect(x, y + 1, kPitch - 1, tall, c);
                    g.rect(x, y + 1 + std::max(0, tall - 2), kPitch - 1, std::min(tall, 2), tip);
                }
            } else {
                g.line(at, at + out * h, 3.f, c);
            }
        }
    }

    // Belt and drums.
    const int top = static_cast<int>(kMiddle - kRadius), bottom = static_cast<int>(kMiddle + kRadius);
    g.disc({kLeft, kMiddle}, kRadius, kSteelDark);
    g.disc({kRight, kMiddle}, kRadius, kSteelDark);
    g.rect(static_cast<int>(kLeft), top, static_cast<int>(kStraight), bottom - top + 1, kDark);
    g.rect(static_cast<int>(kLeft), top, static_cast<int>(kStraight), 3, kSteelDark);
    g.rect(static_cast<int>(kLeft), bottom - 2, static_cast<int>(kStraight), 3, kSteelDark);
    const float turn = travel / kRadius;
    for (float x : {kLeft, kRight}) {
        g.disc({x, kMiddle}, kRadius - 3.f, kDark);
        g.disc({x, kMiddle}, 5.f, kSteel);
        g.disc({x + 2.5f * std::cos(turn), kMiddle + 2.5f * std::sin(turn)}, 1.3f, kDark);
    }
    // The path holds a whole number of treads, so they meet where the belt closes.
    constexpr int kTreads = 35;
    for (int i = 0; i < kTreads; ++i) {
        Vec at, out;
        onBelt(fraction(static_cast<float>(i) / kTreads + travel / kPath) * kPath, at, out);
        if (out.x == 0.f)
            g.rect(static_cast<int>(at.x), out.y < 0.f ? top : bottom - 2, 3, 3, kSteel);
    }
}

void FreezeScene::drawFurnace(Canvas& g) const {
    constexpr int x = 38, y = 52, w = 44, h = 34;
    const Rgb fire = mix(kDark, kHot, glow_);
    g.rect(x + 6, y - 7, 7, 8, kFrame);  // chimney
    g.rect(x, y, w, h, kFrame);
    g.rect(x, y, w, 1, kSteelDark);
    g.rect(x + 8, y + 8, w - 16, 16, fire);
    for (int i = 0; i < 4 && glow_ > 0.05f; ++i) {
        const float flick = 0.5f + 0.5f * std::sin(time_ * (9.f + 2.f * i) + i * 2.f);
        const int tall = static_cast<int>(glow_ * (6.f + 8.f * flick));
        g.rect(x + 11 + i * 6, y + 24 - tall, 4, tall, mix(kHot, kAmber, flick));
    }
    g.rect(x + 8, y + 15, w - 16, 1, kFrame);
    stripes(g, x, y + h - 5, w, 5);
    // Spout.
    const int spout = static_cast<int>(kFurnaceX) - 5;
    g.rect(spout, y + h, 11, 6, kSteel);
    g.rect(spout, y + h, 11, 1, kSteelLight);
    if (panel_.dryIn) {
        const int wide = 2 + static_cast<int>(6.f * std::sqrt(clamp01(panel_.input)));
        const int beltTop = static_cast<int>(kMiddle - kRadius);
        g.rect(static_cast<int>(kFurnaceX) - wide / 2, y + h + 6, wide, beltTop - y - h - 6,
               mix(kHot, kAmber, 0.4f));
    }
    text(g, 4, y + h + 3, panel_.dryIn ? "DRY IN" : "", Font_6x8, kHot);
}

void FreezeScene::drawParams(Canvas& g) const {
    const PanelState& k = panel_.knobs;
    for (int i = 0; i < 4; ++i) {
        if (!panel_.names[i]) continue;
        const int x = 12 + i * 76;
        text(g, x, 178, panel_.names[i], Font_7x10, kText);
        text(g, x, 192, panel_.text[i], Font_7x10, k.caught[i] ? kCyan : kAmber);
        g.rect(x, 208, 64, 7, kDark);
        g.rect(x, 208, static_cast<int>(k.value[i] * 64.f + 0.5f), 7, k.caught[i] ? kCyan : kDim);
        if (!k.caught[i]) {
            g.rect(x + static_cast<int>(k.knob[i] * 62.f), 205, 2, 13, kAmber);
            text(g, x, 222, "CATCH", Font_6x8, kAmber);
        }
    }
}

void FreezeScene::draw(Canvas& g, const sl::Engine& e) const {
    g.setFade(0.f);
    g.clear();
    drawFreezer(g);
    drawBelt(g, e);
    drawFurnace(g);
    drawMeters(g, e);
    drawHeader(g);
    drawParams(g);
}

}  // namespace ui
