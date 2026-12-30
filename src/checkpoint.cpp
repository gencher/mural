#include "checkpoint.h"
#include <cmath>
#include <cstring>

namespace {
    constexpr uint32_t MAGIC = 0x4B434D55;  // "UMCK"
    constexpr uint32_t VERSION = 1;

    uint32_t crc32(const uint8_t *data, size_t length) {
        uint32_t crc = 0xFFFFFFFF;
        for (size_t i = 0; i < length; i++) {
            crc ^= data[i];
            for (int bit = 0; bit < 8; bit++) {
                crc = (crc >> 1) ^ (crc & 1 ? 0xEDB88320 : 0);
            }
        }
        return ~crc;
    }

    // Field by field, so the padding between them never matters
    struct Writer {
        uint8_t *at;
        template <typename T> void operator()(const T &value) {
            memcpy(at, &value, sizeof(T));
            at += sizeof(T);
        }
    };

    struct Reader {
        const uint8_t *at;
        template <typename T> void operator()(T &value) {
            memcpy(&value, at, sizeof(T));
            at += sizeof(T);
        }
    };

    // The one place that lists what's in a slot, in order. C is a const Checkpoint when writing.
    template <typename C, typename Visitor> void visit(C &c, Visitor &&field) {
        field(c.fileSize);
        field(c.totalDistance);
        field(c.fileOffset);
        field(c.x);
        field(c.y);
        field(c.penDown);
        field(c.distanceSoFar);
        field(c.topDistance);
        field(c.areaX);
        field(c.areaY);
        field(c.areaWidth);
        field(c.areaMaxHeight);
        field(c.motion.drawSpeed);
        field(c.motion.travelSpeed);
        field(c.motion.acceleration);
        field(c.motion.cornerSpeed);
        field(c.park);
        field(c.swapMode);
        field(c.swapEvery);
        field(c.drawnSinceSwap);
        field(c.swapElapsedMs);
        field(c.layer);
    }

    constexpr size_t HEADER_SIZE = 3 * sizeof(uint32_t);
    constexpr size_t CRC_AT = CheckpointFile::SLOT_SIZE - sizeof(uint32_t);
    static_assert(HEADER_SIZE + sizeof(Checkpoint) <= CRC_AT, "A checkpoint has to fit in its slot");
}

void CheckpointFile::encode(const Checkpoint &checkpoint, uint32_t sequence, uint8_t *slot) {
    memset(slot, 0, SLOT_SIZE);
    Writer write{slot};
    write(MAGIC);
    write(VERSION);
    write(sequence);
    visit(checkpoint, write);
    Writer{slot + CRC_AT}(crc32(slot, CRC_AT));
}

bool CheckpointFile::decode(const uint8_t *slot, Checkpoint &checkpoint, uint32_t &sequence) {
    uint32_t magic, version, crc;
    Reader{slot + CRC_AT}(crc);
    Reader read{slot};
    read(magic);
    read(version);
    if (magic != MAGIC || version != VERSION || crc != crc32(slot, CRC_AT)) {
        return false;
    }
    read(sequence);
    visit(checkpoint, read);
    checkpoint.layer[Checkpoint::LAYER_LENGTH - 1] = 0;
    return true;
}

int CheckpointFile::findNewest(const uint8_t *file, Checkpoint &checkpoint, uint32_t &sequence) {
    int newest = -1;
    for (int i = 0; i < SLOTS; i++) {
        Checkpoint candidate;
        uint32_t candidateSequence;
        if (decode(file + i * SLOT_SIZE, candidate, candidateSequence) &&
            (newest < 0 || candidateSequence > sequence)) {
            newest = i;
            checkpoint = candidate;
            sequence = candidateSequence;
        }
    }
    return newest;
}

void CheckpointTimer::reset(uint32_t now) {
    hasPending = false;
    lastSaved = now;
}

bool CheckpointTimer::wantsCapture(uint32_t now) const {
    return !hasPending && now - lastSaved >= INTERVAL_MS;
}

void CheckpointTimer::captured(const Checkpoint &checkpoint, double pathQueued) {
    pending = checkpoint;
    pendingLength = pathQueued;
    hasPending = true;
}

const Checkpoint *CheckpointTimer::getDue(double pathDrawn) const {
    return hasPending && pathDrawn >= pendingLength ? &pending : nullptr;
}

void CheckpointTimer::saved(uint32_t now) {
    hasPending = false;
    lastSaved = now;
}
