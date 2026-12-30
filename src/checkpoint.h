#ifndef Checkpoint_h
#define Checkpoint_h
#include <cstddef>
#include <cstdint>
#include "motion/motionsettings.h"

// Where a drawing can be picked up again after a power loss: everything up to here is on the wall.
// Plain C++ so it can be tested on a computer, see test/test_checkpoint.
struct Checkpoint {
    static constexpr size_t LAYER_LENGTH = 17;  // RunStore::MAX_LAYER_ID_LENGTH and the final 0

    // The commands file, to tell whether it's still the same one
    uint32_t fileSize = 0;
    double totalDistance = 0;       // [mm]

    // Where to carry on
    uint32_t fileOffset = 0;        // First command that isn't drawn yet
    double x = 0, y = 0;            // Pen position before that command, in safe-area coordinates [mm]
    bool penDown = false;
    double distanceSoFar = 0;       // [mm]

    // The place on the wall the drawing belongs to
    int32_t topDistance = 0;        // [mm]
    double areaX = 0, areaY = 0, areaWidth = 0, areaMaxHeight = -1;     // [mm]

    // How it was being drawn
    MotionSettings motion;
    int32_t park = 0;               // Runner::ParkPosition
    int32_t swapMode = 0;           // PenSwapInterval::Mode
    double swapEvery = 0;
    double drawnSinceSwap = 0;      // [mm]
    uint32_t swapElapsedMs = 0;
    char layer[LAYER_LENGTH] = "";  // Layer of the multicolor run, or empty
};

// The checkpoint file holds two slots that are written in turns, each in a disk sector of its own.
// Losing power while one is being written leaves the other one intact.
namespace CheckpointFile {
    constexpr size_t SLOT_SIZE = 512;
    constexpr int SLOTS = 2;
    constexpr size_t FILE_SIZE = SLOT_SIZE * SLOTS;

    // Fills a slot of SLOT_SIZE bytes. The slot with the highest sequence number is the current one.
    void encode(const Checkpoint &checkpoint, uint32_t sequence, uint8_t *slot);
    // False if the slot is empty, damaged or from another version.
    bool decode(const uint8_t *slot, Checkpoint &checkpoint, uint32_t &sequence);
    // Finds the newest good slot in a whole file. Returns its index, or -1 if there is none.
    int findNewest(const uint8_t *file, Checkpoint &checkpoint, uint32_t &sequence);
}

// Decides when to save. Commands are read from the file well before the pen gets to them, so the
// state at the time a command is read can't be saved right away: it's held back until the pen has
// actually drawn everything before it. Too old a checkpoint draws a bit of a line twice, too new a
// one would leave a gap.
class CheckpointTimer {
    public:
    static constexpr uint32_t INTERVAL_MS = 10000;

    void reset(uint32_t now);
    // True if a new state should be captured now
    bool wantsCapture(uint32_t now) const;
    // pathQueued: length of the path up to the captured state, see Movement::getQueuedLength()
    void captured(const Checkpoint &checkpoint, double pathQueued);
    // The captured state, once the pen has drawn that far. NULL if there is none.
    const Checkpoint *getDue(double pathDrawn) const;
    void saved(uint32_t now);

    private:
    Checkpoint pending;
    double pendingLength = 0;
    bool hasPending = false;
    uint32_t lastSaved = 0;
};

#endif
