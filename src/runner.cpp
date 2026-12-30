#include "runner.h"
#include "tasks/movementtask.h"
#include "tasks/pentask.h"
#include "pen.h"
#include "display.h"
#include "SD.h"
#include "resumestore.h"
using namespace std;

Runner::Runner(Movement *movement, Pen *pen, Display *display) {
    stopped = true;
    currentTask = NULL;
    this->movement = movement;
    this->pen = pen;
    this->display = display;
}

void Runner::initTaskProvider() {
    openedFile = SD.open("/commands");
    if (!openedFile || !openedFile.available()) {
        Serial.println("Failed to open file");
        throw std::invalid_argument("No File");
    }

    auto line = openedFile.readStringUntil('\n');
    if (line.charAt(0) == 'd') {
        totalDistance = line.substring(1).toDouble();
    } else {
        Serial.println("Bad file - no distance");
        openedFile.close();
        throw std::invalid_argument("bad file");
    }

    auto heightLine = openedFile.readStringUntil('\n');
    if (heightLine.charAt(0) == 'h') {
        drawingHeight = heightLine.substring(1).toDouble();
        auto area = movement->getDrawingArea();
        if (area.hasMaxHeight() && drawingHeight > area.maxHeight + 0.5) {
            Serial.printf("Drawing height %.1f exceeds the area's max height %.1f, it will be clamped\n", drawingHeight, area.maxHeight);
        }
    } else {
        Serial.println("Bad file - no height");
        openedFile.close();
        throw std::invalid_argument("bad file");
    }

    Serial.println("Total distance to travel: " + String(totalDistance));

    distanceSoFar = 0;
    progress = -1; // so 0% appears right away
    loggedClamp = false;
    startPosition = movement->getCoordinates();
    targetPosition = startPosition;
    moveLog.clear();
    pauseRequested = false;
    pauseStatus = NotPaused;
    resetPenSwap();

    queue.clear();
    queueIx = 0;
    queue.push_back(new MovementTask(movement, pen, getParkCoordinates()));
}

bool Runner::parseParkPosition(const String &value, ParkPosition &out) {
    static const char *names[] = {"topLeft", "topCenter", "topRight",
                                  "middleLeft", "home", "middleRight",
                                  "bottomLeft", "bottomCenter", "bottomRight"};
    for (int i = 0; i < 9; i++) {
        if (value == names[i]) {
            out = ParkPosition(i);
            return true;
        }
    }
    return false;
}

// In safe-area coordinates. The bottom edge is the area's max height, or the drawing's
// height if the area has none.
Movement::Point Runner::getParkCoordinates() {
    if (park == ParkHome) {
        return movement->getHomeCoordinates();
    }
    const DrawingArea area = movement->getDrawingArea();
    const double height = area.hasMaxHeight() ? area.maxHeight : max(0.0, drawingHeight);
    const int col = park % 3;
    const int row = park / 3;
    return Movement::Point(area.x + area.width * col / 2, area.y + height * row / 2);
}

void Runner::start(const MotionSettings &motion, ParkPosition park, PenSwapInterval swapInterval, const String &layer,
                   std::function<void()> onDone) {
    if (!stopped) {
        throw std::invalid_argument("busy");
    }
    this->park = park;
    this->swapInterval = swapInterval;
    initTaskProvider();
    this->motion = motion;
    this->layer = layer;
    movement->setMotion(motion);
    savesCheckpoints = ResumeStore::beginSaving(false);
    checkpointTimer.reset(millis());
    onDrawingDone = onDone;
    job = Drawing;
    stopped = false;
}

void Runner::resume(const Checkpoint &checkpoint, std::function<void()> onDone) {
    if (!stopped) {
        throw std::invalid_argument("busy");
    }
    park = ParkPosition(checkpoint.park);
    swapInterval.mode = PenSwapInterval::Mode(checkpoint.swapMode);
    swapInterval.every = checkpoint.swapEvery;
    initTaskProvider();
    if (!openedFile.seek(checkpoint.fileOffset)) {
        openedFile.close();
        throw std::invalid_argument("bad checkpoint");
    }
    motion = checkpoint.motion;
    layer = checkpoint.layer;
    movement->setMotion(motion);

    Serial.printf("Resuming at %.1f, %.1f, %.1f of %.1f mm drawn\n", checkpoint.x, checkpoint.y,
                  checkpoint.distanceSoFar, totalDistance);
    distanceSoFar = checkpoint.distanceSoFar;
    if (totalDistance > 0) {
        progress = constrain(int(distanceSoFar / totalDistance * 100), 0, 100);
    }
    // Getting there is the same as returning from a pen swap, and doesn't count as progress either
    startPosition = targetPosition = Movement::Point(checkpoint.x, checkpoint.y);
    queueReturn(startPosition, checkpoint.penDown);
    drawnSinceSwap = carriedDrawn = checkpoint.drawnSinceSwap;
    carriedTime = checkpoint.swapElapsedMs;
    swapTimerStart = millis() - carriedTime;
    display->showDrawing(getProgress());

    savesCheckpoints = ResumeStore::beginSaving(true);
    checkpointTimer.reset(millis());
    onDrawingDone = onDone;
    job = Drawing;
    stopped = false;
}

void Runner::queueReturn(Movement::Point position, bool penDown) {
    swapQueue.clear();
    swapQueueIx = 0;
    swapQueue.push_back(new PenTask(true, movement, pen));
    swapQueue.push_back(new MovementTask(movement, pen, position));
    if (penDown) {
        swapQueue.push_back(new PenTask(false, movement, pen));
    }
    swapStatus = SwapReturning;
}

void Runner::captureCheckpoint() {
    const DrawingArea area = movement->getDrawingArea();
    const Movement::Point position = movement->getTargetCoordinates();
    Checkpoint checkpoint;
    checkpoint.fileSize = openedFile.size();
    checkpoint.totalDistance = totalDistance;
    checkpoint.fileOffset = openedFile.position();
    checkpoint.x = position.x;
    checkpoint.y = position.y;
    checkpoint.penDown = pen->isDown();
    checkpoint.distanceSoFar = distanceSoFar;
    checkpoint.topDistance = movement->getTopDistance();
    checkpoint.areaX = area.x;
    checkpoint.areaY = area.y;
    checkpoint.areaWidth = area.width;
    checkpoint.areaMaxHeight = area.maxHeight;
    checkpoint.motion = motion;
    checkpoint.park = park;
    checkpoint.swapMode = swapInterval.mode;
    checkpoint.swapEvery = swapInterval.every;
    checkpoint.drawnSinceSwap = drawnSinceSwap;
    checkpoint.swapElapsedMs = millis() - swapTimerStart;
    strlcpy(checkpoint.layer, layer.c_str(), sizeof(checkpoint.layer));
    checkpointTimer.captured(checkpoint, movement->getQueuedLength());
}

void Runner::updateCheckpoint() {
    if (job != Drawing || !savesCheckpoints) {
        return;
    }
    const Checkpoint *due = checkpointTimer.getDue(movement->getDrawnLength());
    // The motors carry on from what's buffered in the meantime
    if (due && movement->hasTimeToSpare()) {
        ResumeStore::save(*due);
        checkpointTimer.saved(millis());
    }
}

void Runner::queueMove(double safeX, double safeY) {
    queue.push_back(new MovementTask(movement, pen, Movement::Point(safeX, safeY)));
}

void Runner::startMarks(MarkRect rect, double armLength) {
    if (!stopped) {
        throw std::invalid_argument("busy");
    }
    movement->setMotion(MotionSettings());
    swapInterval = PenSwapInterval();
    layer = "";
    resetPenSwap();

    const DrawingArea area = movement->getDrawingArea();
    const double left = area.x + rect.x;
    const double top = area.y + rect.y;
    const double right = left + rect.width;
    const double bottom = top + rect.height;
    // Arms never cross the middle of the rectangle, so small rectangles still get distinct marks
    const double armX = min(armLength, rect.width / 2);
    const double armY = min(armLength, rect.height / 2);

    queue.clear();
    queueIx = 0;
    // Each corner: travel to the end of the vertical arm, lower the pen, draw through the corner
    // to the end of the horizontal arm, lift. Clockwise from the top left keeps travel short.
    const double corners[4][2] = {{left, top}, {right, top}, {right, bottom}, {left, bottom}};
    queue.push_back(new PenTask(true, movement, pen));
    for (auto &corner : corners) {
        const double cx = corner[0];
        const double cy = corner[1];
        const double towardsMiddleX = cx == left ? armX : -armX;
        const double towardsMiddleY = cy == top ? armY : -armY;
        queueMove(cx, cy + towardsMiddleY);
        queue.push_back(new PenTask(false, movement, pen));
        queueMove(cx, cy);
        queueMove(cx + towardsMiddleX, cy);
        queue.push_back(new PenTask(true, movement, pen));
    }
    auto home = movement->getHomeCoordinates();
    queueMove(home.x, home.y);

    Serial.printf("Marking corners of %.1f, %.1f, %.1f x %.1f (safe-area coordinates), arm %.1f\n",
                  left, top, rect.width, rect.height, armLength);

    totalDistance = 0;  // no progress reporting for marks
    progress = -1;
    job = Marking;
    stopped = false;
}

Task *Runner::getNextFileTask() {
    isFileTask = true;
    taskOffset = openedFile.position();
    auto line = openedFile.readStringUntil('\n');
    if (line.charAt(0) == 'p')
    {
        if (line.charAt(1) == '1')
        {
            return new PenTask(false, movement, pen);
        }
        else
        {
            return new PenTask(true, movement, pen);
        }
    }
    else
    {
        auto x = line.substring(0, line.indexOf(" ")).toDouble();
        auto y = line.substring(line.indexOf(" ") + 1).toDouble();
        targetPosition = toSafeCoordinates(x, y);
        return new MovementTask(movement, pen, targetPosition);
    }
}

Task *Runner::getNextTask()
{
    isFileTask = false;
    if (swapQueueIx < swapQueue.size()) {
        return swapQueue[swapQueueIx++];
    }

    if (job == Drawing && openedFile && openedFile.available())
    {
        return getNextFileTask();
    }

    if (queueIx < queue.size()) {
        return queue[queueIx++];
    }

    return NULL;
}

void Runner::finish() {
    if (openedFile) {
        openedFile.close();
    }
    // Every queued task has been handed out and deleted by run()
    queue.clear();
    queueIx = 0;
    resetPenSwap();
    // Whatever moves next isn't part of this job
    movement->setMotion(MotionSettings());
    movement->logStats();
    stopped = true;
    Serial.println(job == Drawing ? "Drawing finished" : "Marking finished");
    std::function<void()> done;
    if (job == Drawing) {
        done = onDrawingDone;
        // Replace the progress bar, Mural is parked by now
        display->showAddress();
    }
    onDrawingDone = nullptr;
    const bool wasDrawing = job == Drawing;
    job = None;
    if (done) {
        done();
    }
    if (wasDrawing) {
        // Last, so that a power loss in between can't make a layer look unfinished
        ResumeStore::endSaving();
        ResumeStore::clear();
    }
}

// Commands are in drawing-area coordinates. Keep them inside the drawing area, then
// shift them into the safe-area coordinates Movement works in.
Movement::Point Runner::toSafeCoordinates(double x, double y) {
    const DrawingArea area = movement->getDrawingArea();
    const double maxY = area.hasMaxHeight() ? area.maxHeight : INFINITY;
    const double clampedX = max(0.0, min(area.width, x));
    const double clampedY = max(0.0, min(maxY, y));
    if ((clampedX != x || clampedY != y) && !loggedClamp) {
        Serial.printf("Clamped %.1f, %.1f into the drawing area\n", x, y);
        loggedClamp = true;
    }
    return Movement::Point(area.x + clampedX, area.y + clampedY);
}

void Runner::run()
{
    if (stopped)
    {
        return;
    }

    updateCheckpoint();

    if (updatePause()) {
        return;
    }

    if (swapStatus == SwapWaiting) {
        if (!resumeRequested || movement->isMoving()) {
            return;
        }
        // The pen was moved to test it, and Mural may have been raised or lowered
        Serial.println("Pen swapped, returning to the drawing");
        queueReturn(swapReturnPosition, swapReturnPenDown);
        resumeRequested = false;
        display->showDrawing(getProgress());
        return;
    }

    if (currentTask == NULL) {
        // Moves are taken from the file only when the bot needs them. That way a pen swap doesn't have
        // to wait for moves that aren't due yet.
        if (!movement->canQueueMove()) {
            return;
        }
        // The last move of a swap is queued, but Mural may still be on its way to the park position or
        // back. updatePause() relies on that being over before the drawing carries on.
        if ((swapStatus == SwapMoving || swapStatus == SwapReturning) && swapQueueIx >= swapQueue.size() &&
            !movement->settle()) {
            return;
        }
        updatePenSwap();
        if (swapStatus == SwapWaiting) {
            return;
        }
        if (job == Drawing && savesCheckpoints && swapQueueIx >= swapQueue.size() && openedFile.available() &&
            checkpointTimer.wantsCapture(millis())) {
            captureCheckpoint();
        }
        currentTask = getNextTask();
        if (currentTask == NULL) {
            if (movement->settle()) {
                finish();
            }
            return;
        }
        taskStarted = false;
    }

    if (!taskStarted) {
        if (!currentTask->canStart()) {
            return;
        }
        currentTask->startRunning();
        taskStarted = true;
    }

    if (currentTask->isDone())
    {
        if (isFileTask && currentTask->name() == MovementTask::NAME) {
            moveLog.add(taskOffset, movement->getQueuedLength());
        }
        // Counted once a move is queued, slightly ahead of the pen
        if (job == Drawing && totalDistance > 0 && currentTask->name() == MovementTask::NAME) {
            auto distanceCovered = Movement::distanceBetweenPoints(startPosition, targetPosition);
            distanceSoFar += distanceCovered;
            if (pen->isDown()) {
                drawnSinceSwap = drawnSinceSwap + float(distanceCovered);
            }
            startPosition = targetPosition;
            auto newProgress = int(floor(distanceSoFar / totalDistance * 100));
            if (newProgress > 100) {
                newProgress = 100;
            }
            if (progress != newProgress) {
                Serial.println("Progress: " + String(newProgress));
                progress = newProgress;
                display->showDrawing(progress);
            }
        }
        delete currentTask;
        currentTask = NULL;
    }
}

bool Runner::updatePause() {
    switch (pauseStatus) {
        case NotPaused: {
            if (!pauseRequested) {
                return false;
            }
            const PenSwapStatus swap = swapStatus;
            // Too late if a swap has started since, or if there's only the way to the park position left
            if (job != Drawing || (swap != SwapNone && swap != SwapDue) || queueIx > 0) {
                pauseRequested = false;
                return false;
            }
            // Everything Mural knows of the path is from the file, and drawn with the pen the way it is
            pausedPenDown = pen->isDown();
            const double dropped = movement->stopEarly();
            // Back to the first command that isn't done: a move that is cut short or dropped, or else the
            // one that was about to start
            uint32_t offset;
            const bool unfinished = moveLog.findUnfinished(movement->getQueuedLength(), offset);
            if (unfinished || currentTask != NULL) {
                openedFile.seek(unfinished ? offset : taskOffset);
            }
            delete currentTask;
            currentTask = NULL;
            moveLog.clear();
            startPosition = targetPosition = movement->getTargetCoordinates();
            distanceSoFar = max(0.0, distanceSoFar - dropped);
            if (pausedPenDown) {
                drawnSinceSwap = max(0.0f, drawnSinceSwap - float(dropped));
            }
            Serial.printf("Pausing at %.1f, %.1f\n", startPosition.x, startPosition.y);
            if (openedFile.available()) {
                // Mural may be switched off while it's paused
                captureCheckpoint();
            }
            pauseStatus = Pausing;
            return true;
        }
        case Pausing:
            if (movement->settle()) {
                pen->slowUp();
                pausedAt = millis();
                display->showPaused();
                pauseStatus = Paused;
            }
            return true;
        default:
            if (pauseRequested) {
                return true;
            }
            Serial.println("Carrying on");
            if (pausedPenDown) {
                pen->slowDown();
            }
            // The pen didn't draw in the meantime
            swapTimerStart = swapTimerStart + (millis() - pausedAt);
            display->showDrawing(getProgress());
            pauseStatus = NotPaused;
            return false;
    }
}

bool Runner::requestPause() {
    const PenSwapStatus swap = swapStatus;
    if (stopped || job != Drawing || (swap != SwapNone && swap != SwapDue)) {
        return false;
    }
    pauseRequested = true;
    return true;
}

void Runner::continueDrawing() {
    pauseRequested = false;
}

Runner::PauseStatus Runner::getPauseStatus() {
    if (!pauseRequested) {
        return NotPaused;
    }
    return pauseStatus == Paused ? Paused : Pausing;
}

bool Runner::isSwapIntervalOver() {
    return swapInterval.mode != PenSwapInterval::Off && getPenSwapElapsed() >= swapInterval.every;
}

void Runner::resetPenSwap() {
    swapQueue.clear();
    swapQueueIx = 0;
    swapRequested = false;
    resumeRequested = false;
    drawnSinceSwap = 0;
    swapTimerStart = millis();
    swapStatus = SwapNone;
}

void Runner::updatePenSwap() {
    if (swapQueueIx < swapQueue.size()) {
        return;
    }
    if (swapStatus == SwapMoving) {
        Serial.println("Parked, waiting for the pen to be swapped");
        display->showPenSwap();
        swapStatus = SwapWaiting;
        return;
    }
    if (swapStatus == SwapReturning) {
        // Also forgets a swap requested in the meantime
        resetPenSwap();
        // After resuming an interrupted drawing it's still the same pen
        drawnSinceSwap = carriedDrawn;
        swapTimerStart = millis() - carriedTime;
        carriedDrawn = 0;
        carriedTime = 0;
        return;
    }

    // Once the file is drawn Mural is on its way to the park position anyway
    if (job != Drawing || !openedFile || !openedFile.available()) {
        swapStatus = SwapNone;
        return;
    }
    if (!swapRequested && !isSwapIntervalOver()) {
        return;
    }
    // A line is finished before a swap that came up by itself. A requested one can't wait for
    // that: the pen may be dry, and some drawings are a single line.
    if (!swapRequested && pen->isDown()) {
        swapStatus = SwapDue;
        return;
    }

    swapReturnPosition = movement->getTargetCoordinates();
    swapReturnPenDown = pen->isDown();
    // Mural may be switched off while it waits for the new pen
    captureCheckpoint();
    Serial.printf("Pausing at %.1f, %.1f to swap the pen\n", swapReturnPosition.x, swapReturnPosition.y);
    swapQueue.clear();
    swapQueueIx = 0;
    swapQueue.push_back(new PenTask(true, movement, pen));
    swapQueue.push_back(new MovementTask(movement, pen, getParkCoordinates()));
    swapRequested = false;
    swapStatus = SwapMoving;
}

bool Runner::requestPenSwap() {
    const PenSwapStatus status = swapStatus;
    if (stopped || job != Drawing || (status != SwapNone && status != SwapDue) || pauseRequested) {
        return false;
    }
    swapRequested = true;
    return true;
}

void Runner::resumeAfterPenSwap() {
    resumeRequested = true;
}

bool Runner::isWaitingForPenSwap() {
    return swapStatus == SwapWaiting && !resumeRequested;
}

Runner::PenSwapStatus Runner::getPenSwapStatus() {
    const PenSwapStatus status = swapStatus;
    return status == SwapNone && swapRequested ? SwapDue : status;
}

PenSwapInterval Runner::getPenSwapInterval() {
    return swapInterval;
}

double Runner::getPenSwapElapsed() {
    switch (swapInterval.mode) {
        case PenSwapInterval::Distance:
            return drawnSinceSwap / 1000.0;
        case PenSwapInterval::Time:
            return (millis() - swapTimerStart) / 60000.0;
        default:
            return 0;
    }
}

bool Runner::isRunning() {
    return !stopped;
}

Runner::JobType Runner::getJob() {
    return job;
}

int Runner::getProgress() {
    return progress < 0 ? 0 : progress;
}

void Runner::dryRun() {
    park = ParkHome;
    swapInterval = PenSwapInterval();
    initTaskProvider();
    job = Drawing;
    auto task = getNextTask();
    while (task != NULL) {
        delete task;
        task = getNextTask();
    }
    finish();
    Serial.println("All done");
}
