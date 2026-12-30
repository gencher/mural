#include "resumestore.h"
#include "runstore.h"
#include <SD.h>
#include <mutex>

namespace {
    // In a directory of its own: saving also updates the file's directory entry, which this way shares
    // its disk sector with nothing else
    constexpr const char *DIR = "/resume";
    constexpr const char *PATH = "/resume/checkpoint";
    constexpr const char *COMMANDS_PATH = "/commands";

    // getState reads the cache on core 0 while the main loop changes it on core 1
    std::mutex cacheMutex;
    bool interrupted = false;
    Checkpoint found;
    uint32_t foundSequence = 0;

    // Set up before a drawing starts, then used by the main loop only
    File file;
    uint32_t nextSequence = 1;

    // At its full size right away. From then on saving only overwrites sectors that already belong to
    // the file, so there's no need to touch the card's allocation table while drawing.
    bool createFile() {
        static const uint8_t empty[CheckpointFile::FILE_SIZE] = {};
        SD.mkdir(DIR);
        File f = SD.open(PATH, FILE_WRITE);
        if (!f) {
            return false;
        }
        const size_t written = f.write(empty, sizeof(empty));
        f.close();
        return written == sizeof(empty);
    }

    bool readNewest(Checkpoint &checkpoint, uint32_t &sequence) {
        File f = SD.open(PATH, FILE_READ);
        if (!f) {
            return false;
        }
        static uint8_t contents[CheckpointFile::FILE_SIZE];
        const size_t length = f.read(contents, sizeof(contents));
        f.close();
        return length == sizeof(contents) && CheckpointFile::findNewest(contents, checkpoint, sequence) >= 0;
    }

    // Whether the commands on the card are still the ones the checkpoint was made for
    bool matchesCommands(const Checkpoint &checkpoint) {
        File f = SD.open(COMMANDS_PATH, FILE_READ);
        if (!f) {
            return false;
        }
        const String line = f.readStringUntil('\n');
        const bool matches = f.size() == checkpoint.fileSize && line.charAt(0) == 'd' &&
                             fabs(line.substring(1).toDouble() - checkpoint.totalDistance) < 0.01 &&
                             checkpoint.fileOffset < checkpoint.fileSize;
        f.close();
        return matches;
    }
}

void ResumeStore::load() {
    std::lock_guard<std::mutex> lock(cacheMutex);
    interrupted = false;
    if (!SD.exists(PATH)) {
        return;
    }
    Checkpoint checkpoint;
    uint32_t sequence = 0;
    if (!readNewest(checkpoint, sequence) || !matchesCommands(checkpoint)) {
        // Interrupted before the first checkpoint, or the commands on the card are different ones
        Serial.println("No drawing to resume, deleting the checkpoint file");
        SD.remove(PATH);
        return;
    }
    found = checkpoint;
    foundSequence = sequence;
    interrupted = true;
    Serial.printf("Found a drawing interrupted at %.1f of %.1f mm\n", found.distanceSoFar, found.totalDistance);
}

void ResumeStore::clear() {
    std::lock_guard<std::mutex> lock(cacheMutex);
    interrupted = false;
    if (SD.exists(PATH)) {
        SD.remove(PATH);
    }
}

bool ResumeStore::beginSaving(bool resuming) {
    endSaving();
    {
        std::lock_guard<std::mutex> lock(cacheMutex);
        // From now on it's being drawn
        interrupted = false;
        nextSequence = resuming ? foundSequence + 1 : 1;
    }
    if (!resuming && !createFile()) {
        Serial.println("Failed to create the checkpoint file");
        return false;
    }
    file = SD.open(PATH, "r+");
    if (!file) {
        Serial.println("Failed to open the checkpoint file");
        return false;
    }
    return true;
}

void ResumeStore::save(const Checkpoint &checkpoint) {
    if (!file) {
        return;
    }
    static uint8_t slot[CheckpointFile::SLOT_SIZE];
    CheckpointFile::encode(checkpoint, nextSequence, slot);
    if (!file.seek((nextSequence % CheckpointFile::SLOTS) * CheckpointFile::SLOT_SIZE) ||
        file.write(slot, sizeof(slot)) != sizeof(slot)) {
        Serial.println("Failed to save a checkpoint");
        return;
    }
    file.flush();
    nextSequence++;
}

void ResumeStore::endSaving() {
    if (file) {
        file.close();
    }
}

bool ResumeStore::get(Checkpoint &out) {
    {
        std::lock_guard<std::mutex> lock(cacheMutex);
        if (!interrupted) {
            return false;
        }
        out = found;
    }
    return out.layer[0] == 0 || RunStore::hasLayer(out.layer);
}

void ResumeStore::writeStateJson(JsonObject &root) {
    Checkpoint checkpoint;
    if (!get(checkpoint)) {
        return;
    }
    JsonObject &json = root.createNestedObject("interrupted");
    json["progress"] = checkpoint.totalDistance > 0
        ? int(constrain(checkpoint.distanceSoFar / checkpoint.totalDistance * 100, 0.0, 100.0)) : 0;
    json["topDistance"] = checkpoint.topDistance;
    json["areaX"] = checkpoint.areaX;
    json["areaY"] = checkpoint.areaY;
    json["areaWidth"] = checkpoint.areaWidth;
    json["areaMaxHeight"] = checkpoint.areaMaxHeight;
    if (checkpoint.layer[0] != 0) {
        json["layer"] = String(checkpoint.layer);   // copied into the JSON buffer
    }
}
