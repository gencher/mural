#ifndef MoveLog_h
#define MoveLog_h
#include <cstdint>
#include "pathplanner.h"

// Remembers where in the commands file the latest moves came from. Moves are read well before the pen
// gets to them, so a drawing that is stopped early has to go back to the first move it didn't finish.
class MoveLog {
    public:
    void clear() { count = 0; }

    // Call for every move that was queued. pathEnd: length of the whole path up to its end [mm].
    void add(uint32_t fileOffset, double pathEnd) {
        // Like PathPlanner, ignore moves that lead nowhere. It holds CAPACITY moves at most, so those
        // it may still drop are all remembered.
        if (count > 0 && pathEnd - at(count - 1).pathEnd < 1e-6) {
            return;
        }
        at(count) = {fileOffset, pathEnd};
        if (count < PathPlanner::CAPACITY) {
            count++;
        } else {
            first = (first + 1) % (PathPlanner::CAPACITY + 1);
        }
    }

    // Where the first move is that isn't finished after pathLength mm. False if there is none.
    bool findUnfinished(double pathLength, uint32_t &fileOffset) {
        for (int i = 0; i < count; i++) {
            if (at(i).pathEnd > pathLength + TOLERANCE) {
                fileOffset = at(i).fileOffset;
                return true;
            }
        }
        return false;
    }

    private:
    static constexpr double TOLERANCE = 1e-3;   // [mm] PathPlanner rounds the lengths of moves
    struct Entry {
        uint32_t fileOffset;
        double pathEnd;
    };
    // One spare, which add() writes to before it drops the oldest
    Entry entries[PathPlanner::CAPACITY + 1];
    int first = 0;
    int count = 0;
    Entry &at(int ix) { return entries[(first + ix) % (PathPlanner::CAPACITY + 1)]; }
};

#endif
