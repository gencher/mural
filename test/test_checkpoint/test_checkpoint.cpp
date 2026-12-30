// Runs on the computer: pio test -e native
#include <unity.h>
#include <cmath>
#include <cstring>
#include <vector>
#include "checkpoint.h"
#include "motion/pathplanner.h"
#include "motion/stepqueue.h"

void setUp() {}
void tearDown() {}

using namespace CheckpointFile;

static Checkpoint makeCheckpoint(double seed) {
    Checkpoint c;
    c.fileSize = 123456;
    c.totalDistance = 98765.4;
    c.fileOffset = uint32_t(1000 + seed);
    c.x = 12.5 + seed;
    c.y = 700.25;
    c.penDown = true;
    c.distanceSoFar = 4321.5;
    c.topDistance = 2000;
    c.areaX = 10; c.areaY = 20; c.areaWidth = 900; c.areaMaxHeight = 1200;
    c.motion.drawSpeed = 21; c.motion.travelSpeed = 33; c.motion.acceleration = 150; c.motion.cornerSpeed = 5;
    c.park = 7;
    c.swapMode = 1; c.swapEvery = 100; c.drawnSinceSwap = 55.5; c.swapElapsedMs = 777;
    strcpy(c.layer, "sixteen-chars-id");
    return c;
}

static void assertSame(const Checkpoint &a, const Checkpoint &b) {
    // Encoding covers every field, so equal slots mean equal checkpoints
    uint8_t slotA[SLOT_SIZE], slotB[SLOT_SIZE];
    encode(a, 1, slotA);
    encode(b, 1, slotB);
    TEST_ASSERT_EQUAL_MEMORY(slotA, slotB, SLOT_SIZE);
}

static void test_round_trip() {
    const Checkpoint saved = makeCheckpoint(3);
    uint8_t slot[SLOT_SIZE];
    encode(saved, 42, slot);
    Checkpoint c;
    uint32_t sequence = 0;
    TEST_ASSERT_TRUE(decode(slot, c, sequence));
    TEST_ASSERT_EQUAL_UINT32(42, sequence);
    TEST_ASSERT_EQUAL_UINT32(1003, c.fileOffset);
    TEST_ASSERT_EQUAL_DOUBLE(15.5, c.x);
    TEST_ASSERT_TRUE(c.penDown);
    TEST_ASSERT_EQUAL_DOUBLE(5, c.motion.cornerSpeed);
    TEST_ASSERT_EQUAL_STRING("sixteen-chars-id", c.layer);
    assertSame(saved, c);
}

static void test_damage_is_noticed() {
    uint8_t slot[SLOT_SIZE];
    Checkpoint c;
    uint32_t sequence;
    for (size_t i = 0; i < SLOT_SIZE; i++) {
        encode(makeCheckpoint(0), 1, slot);
        slot[i] ^= 0x10;
        TEST_ASSERT_FALSE(decode(slot, c, sequence));
    }
    memset(slot, 0, sizeof(slot));
    TEST_ASSERT_FALSE(decode(slot, c, sequence));
    memset(slot, 0xFF, sizeof(slot));
    TEST_ASSERT_FALSE(decode(slot, c, sequence));
}

static void test_newest_slot_wins() {
    uint8_t file[FILE_SIZE] = {};
    Checkpoint c;
    uint32_t sequence;
    TEST_ASSERT_EQUAL(-1, findNewest(file, c, sequence));
    for (uint32_t n = 1; n < 20; n++) {
        encode(makeCheckpoint(n), n, file + (n % SLOTS) * SLOT_SIZE);
        TEST_ASSERT_EQUAL(n % SLOTS, findNewest(file, c, sequence));
        TEST_ASSERT_EQUAL_UINT32(n, sequence);
        assertSame(makeCheckpoint(n), c);
    }
}

// Power is lost after any number of bytes of a save: the one before it is still there
static void test_power_loss_while_saving() {
    uint8_t before[FILE_SIZE] = {};
    encode(makeCheckpoint(7), 7, before + (7 % SLOTS) * SLOT_SIZE);
    encode(makeCheckpoint(8), 8, before + (8 % SLOTS) * SLOT_SIZE);
    uint8_t next[SLOT_SIZE];
    encode(makeCheckpoint(9), 9, next);
    for (size_t written = 0; written <= SLOT_SIZE; written++) {
        uint8_t file[FILE_SIZE];
        memcpy(file, before, sizeof(file));
        memcpy(file + (9 % SLOTS) * SLOT_SIZE, next, written);
        Checkpoint c;
        uint32_t sequence;
        TEST_ASSERT_TRUE(findNewest(file, c, sequence) >= 0);
        TEST_ASSERT_TRUE(sequence == 8 || (sequence == 9 && written >= SLOT_SIZE - sizeof(uint32_t)));
        assertSame(makeCheckpoint(sequence), c);
    }
}

static void test_timer() {
    CheckpointTimer timer;
    timer.reset(1000);
    TEST_ASSERT_FALSE(timer.wantsCapture(1000 + CheckpointTimer::INTERVAL_MS - 1));
    TEST_ASSERT_TRUE(timer.wantsCapture(1000 + CheckpointTimer::INTERVAL_MS));
    TEST_ASSERT_NULL(timer.getDue(1e9));
    timer.captured(makeCheckpoint(1), 500);
    TEST_ASSERT_FALSE(timer.wantsCapture(1000 + 5 * CheckpointTimer::INTERVAL_MS));
    TEST_ASSERT_NULL(timer.getDue(499.9));
    TEST_ASSERT_NOT_NULL(timer.getDue(500));
    timer.saved(20000);
    TEST_ASSERT_NULL(timer.getDue(500));
    TEST_ASSERT_FALSE(timer.wantsCapture(20001));
    // millis() starts over after 49 days
    timer.reset(0xFFFFFF00);
    TEST_ASSERT_FALSE(timer.wantsCapture(10));
    TEST_ASSERT_TRUE(timer.wantsCapture(CheckpointTimer::INTERVAL_MS));
}

struct P { double x, y; };

// Draws a path the way Runner and Movement do: moves are queued ahead of the pen, and steps are
// buffered ahead of the motors. Whenever the power goes, resuming at the last saved checkpoint must
// leave no gap, and draw no more than a little twice.
static void test_resuming_leaves_no_gap() {
    constexpr double DT = StepQueue::SLICE_SECONDS, SPEED = 40, ACCELERATION = 200;
    constexpr int BUFFER = StepQueue::CAPACITY;
    unsigned seed = 7;
    auto rnd = [&]() { seed = seed * 1103515245 + 12345; return ((seed >> 16) & 0x7fff) / 32768.0; };

    for (double scale : {0.3, 5.0, 200.0}) {
        std::vector<P> path{{500, 500}};
        std::vector<double> lengthAt{0};    // of the path up to each point
        while (lengthAt.back() < 6000) {
            const P last = path.back();
            const P p{last.x + (rnd() - .5) * scale, last.y + (rnd() - .5) * scale};
            lengthAt.push_back(lengthAt.back() + hypot(p.x - last.x, p.y - last.y));
            path.push_back(p);
        }

        static PathPlanner planner;
        planner.setLimits(ACCELERATION, 6.5);
        planner.reset(path[0].x, path[0].y);
        CheckpointTimer timer;
        timer.reset(0);
        std::vector<double> planned(BUFFER, 0.0);   // pen positions along the path the motors still have to get to
        size_t next = 1, slice = 0;
        int saves = 0;
        double time = 0, savedLength = 0, mostRedrawn = 0;
        while (!planner.isFinished() || next < path.size()) {
            const double lookahead = SPEED * SPEED / (2 * ACCELERATION) + SPEED * 0.5;
            while (next < path.size() && !planner.isFull() && planner.getRemaining() < lookahead) {
                if (timer.wantsCapture(uint32_t(time * 1000))) {
                    Checkpoint c;
                    c.fileOffset = next;
                    c.x = path[next - 1].x;
                    c.y = path[next - 1].y;
                    timer.captured(c, lengthAt[next - 1]);
                }
                planner.add(path[next].x, path[next].y, SPEED);
                next++;
            }
            planner.advance(DT);
            time += DT;
            // Where the pen really is: as far behind the planner as the buffer is long
            const double onWall = planned[slice % BUFFER];
            planned[slice % BUFFER] = lengthAt[next - 1] - planner.getRemaining();
            slice++;

            const double drawn = lengthAt[next - 1] - planner.getRemaining() - (BUFFER + 1) * DT * SPEED;
            if (const Checkpoint *due = timer.getDue(drawn)) {
                TEST_ASSERT_EQUAL_DOUBLE(path[due->fileOffset - 1].x, due->x);
                savedLength = lengthAt[due->fileOffset - 1];
                timer.saved(uint32_t(time * 1000));
                saves++;
            }
            TEST_ASSERT_TRUE_MESSAGE(savedLength <= onWall + 1e-3, "resuming would leave a gap");
            if (saves > 0) mostRedrawn = fmax(mostRedrawn, onWall - savedLength);
        }
        TEST_ASSERT_TRUE(saves > 5);
        // What is drawn in an interval, and what is queued ahead, and a move that was already under way
        TEST_ASSERT_TRUE(mostRedrawn < SPEED * CheckpointTimer::INTERVAL_MS / 1000 + 50 + 2 * scale);
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_round_trip);
    RUN_TEST(test_damage_is_noticed);
    RUN_TEST(test_newest_slot_wins);
    RUN_TEST(test_power_loss_while_saving);
    RUN_TEST(test_timer);
    RUN_TEST(test_resuming_leaves_no_gap);
    return UNITY_END();
}
