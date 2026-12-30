#ifndef ResumeStore_h
#define ResumeStore_h
#include <Arduino.h>
#include "ArduinoJson.h"
#include "checkpoint.h"

// Keeps the checkpoint of the drawing in progress on the SD card, next to its commands, so it can be
// carried on after a power loss. There is at most one. The checkpoint found at boot is cached in RAM,
// so polling the state never touches the SD card while Mural draws.
namespace ResumeStore {
    // Looks for an interrupted drawing. Call once at boot, after the SD card is mounted and
    // RunStore is loaded.
    void load();

    // Forgets the interrupted drawing. Call before the commands change or are drawn from the start,
    // and once they're drawn.
    void clear();

    // Gets ready to save checkpoints of a drawing that is about to start. resuming: it carries on with
    // the interrupted one, whose checkpoint is kept until there is a newer one. On failure the drawing
    // can still be drawn, just not resumed.
    bool beginSaving(bool resuming);
    // Main loop only, while drawing. Takes some milliseconds.
    void save(const Checkpoint &checkpoint);
    // Closes the file, but keeps the checkpoint.
    void endSaving();

    // The drawing that was interrupted before the last restart. False if there is none, or if it's a
    // layer of a multicolor run that is gone.
    bool get(Checkpoint &out);

    // Adds "interrupted" to the state if there is an interrupted drawing. Reads RAM only.
    void writeStateJson(JsonObject &root);
}
#endif
