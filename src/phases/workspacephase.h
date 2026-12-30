#ifndef WorkspacePhase_h
#define WorkspacePhase_h
#include "notsupportedphase.h"
#include "phasemanager.h"
#include "movement.h"
#include "pen.h"
#include "runner.h"

// The hub the UI returns to between drawings. Works in any bot state: the area can be changed
// and commands uploaded before homing. Marking and drawing need the bot homed and the pen
// calibrated; the setup sub-flow (RetractBelts -> ExtendToHome -> PenCalibration) is started
// from here and returns here.
class WorkspacePhase : public NotSupportedPhase {
    private:
    PhaseManager* manager;
    Movement* movement;
    Pen* pen;
    Runner* runner;
    bool rejectUnlessReady(AsyncWebServerRequest *request);
    // Records that a layer of the multicolor run is being drawn and sets onDone to what to do once it's
    // drawn. Sends an error and returns false on failure. Does nothing if layer is empty.
    bool beginLayer(AsyncWebServerRequest *request, const String &layer, std::function<void()> &onDone);
    public:
    WorkspacePhase(PhaseManager* manager, Movement* movement, Pen* pen, Runner* runner);
    void handleUpload(AsyncWebServerRequest *request, String filename, size_t index, uint8_t *data, size_t len, bool final);
    void setDrawingArea(AsyncWebServerRequest *request);
    void saveDrawingArea(AsyncWebServerRequest *request);
    void setPulleyDiameter(AsyncWebServerRequest *request);
    void setServo(AsyncWebServerRequest *request);
    void beginSetup(AsyncWebServerRequest *request);
    void markCorners(AsyncWebServerRequest *request);
    void run(AsyncWebServerRequest *request);
    void resumeDrawing(AsyncWebServerRequest *request);
    const char* getName();
};
#endif
