#pragma once
// The picture: the overdub loop is a conveyor belt that runs in a ring under a furnace. The freezer
// above it has a mould for every bar of the freeze length. They fill with what is heard, and move up
// on every bar line, so they always hold what a freeze would capture. A frost wall moves across them
// as the frozen loop takes over from the live sound: what is behind it is ice, and what is ahead of
// it is live. The meters show the same: what is coming out right now.

#include "Canvas.h"
#include "HeardTape.h"
#include "PressScene.h"
#include "sl/Engine.h"

namespace ui {

struct FreezePanel {
    PanelState knobs;
    const char* names[4] = {};
    char text[4][10] = {};
    bool dryIn = false;
    bool tapping = false;
    bool synced = false;   // tempo from MIDI
    bool stopped = false;  // MIDI has stopped the clock
    int taps = 0;
    float bpm = 120.f;
    float input = 0.f;  // peak level going onto the belt
    sl::Transition fadeIn = sl::Transition::Dancefloor;
    sl::Transition fadeOut = sl::Transition::Dancefloor;
};

class FreezeScene {
public:
    // Call this while the freeze runs, also when another screen is shown: it has to see a freeze
    // happen to know what is in the ice.
    void update(float dt, const sl::Engine& e, const HeardTape& tape, const FreezePanel& p);
    void draw(Canvas& g, const sl::Engine& e) const;

private:
    static constexpr int kBins = sl::OverdubLooper::kOverviewBins;
    struct Shard {
        Vec p{0.f, 0.f}, v{0.f, 0.f};
        float age = 1.f;
    };

    bool thawing() const { return before_ == sl::FreezeState::Off && status_.frozenGain > 0.01f; }
    void drawHeader(Canvas& g) const;
    void drawMeters(Canvas& g, const sl::Engine& e) const;
    void drawFreezer(Canvas& g) const;
    void drawBlocks(Canvas& g, bool ice, int from, int to) const;

    static constexpr int kColumns = 68;
    struct Bars {
        float count = 4.f;
        float level[kColumns] = {};
    };
    void look(const HeardTape& tape, Bars& into, float count, float end) const;
    void drawBelt(Canvas& g, const sl::Engine& e) const;
    void drawFurnace(Canvas& g) const;
    void drawParams(Canvas& g) const;

    FreezePanel panel_;
    sl::EngineStatus status_;
    sl::FreezeState before_ = sl::FreezeState::Off;
    float time_ = 0.f;
    float heat_[kBins] = {};
    int headBin_ = -1;
    uint32_t clears_ = 0;
    float repeats_ = 1.f;   // short loops appear more than once on the belt
    float fresh_ = 1e6f;    // loops written since a freeze emptied the belt
    float lastHead_ = 0.f;
    float lastBar_ = 0.f;
    Bars live_, ice_;
    float wall_ = 0.f;              // 0 all live, 1 all ice
    float frost_ = 0.f;             // 1 at the moment of freezing
    float glow_ = 0.f;
    Shard shards_[24];
};

}  // namespace ui
