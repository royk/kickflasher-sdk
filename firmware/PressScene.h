#pragma once
// The picture: audio comes out of a tunnel into a hydraulic press, which squeezes it while the key
// signal ducks it. What is under the press is heard now. The conveyor belt carries away what has
// been heard, as high as the ducker left it. The gauge shows the key level that drives the press.

#include "Canvas.h"
#include "Ducker.h"

namespace ui {

struct PanelState {
    int screen = 0;
    bool bypass = false;
    float value[4] = {};  // the four parameters on this screen, 0..1
    bool locked[4] = {};  // the knob does nothing now
};

class PressScene {
public:
    void update(float dt, const duck::Ducker& d, const PanelState& p, float threshold);
    void draw(Canvas& g) const;

    float key() const { return needle_; }          // 0..1 over the gauge
    float reduction() const { return reduction_; }  // dB

private:
    static constexpr int kPitch = 4;    // pixels per slice of audio
    static constexpr int kPieces = 47;  // slices from the press to the right edge
    struct Piece {
        float raw = 0.f;   // height before the press
        float left = 1.f;  // how much of it the press left
    };
    struct Puff {
        Vec p{0.f, 0.f}, v{0.f, 0.f};
        float age = 1.f;
    };

    float pieceX(int i) const;  // piece 0 is leaving the press
    void drawHeader(Canvas& g) const;
    void drawBelt(Canvas& g) const;
    void drawAudio(Canvas& g) const;
    void drawTunnel(Canvas& g) const;
    void drawPress(Canvas& g) const;
    void drawGauge(Canvas& g) const;
    void drawParams(Canvas& g) const;

    PanelState panel_;
    Piece pieces_[kPieces];
    Puff puffs_[10];
    int nextPuff_ = 0;
    uint32_t newest_ = 0;
    uint32_t samples_ = 0;
    float gap_ = 80.f;  // between belt and press
    float contact_ = 0.f;
    float raw_ = 0.f;  // height of what is under the press, before it is squeezed
    float reduction_ = 0.f;
    float needle_ = 0.f;
    float threshold_ = 0.f;
    float fade_ = 0.f;
};

}  // namespace ui
