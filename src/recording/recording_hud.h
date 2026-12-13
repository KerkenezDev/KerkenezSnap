#pragma once

#include "overlay/theme.h"
#include "recording/screen_recorder.h"

#include <windows.h>

namespace ksnap {

// Starts ScreenRecorder, displays the minimal floating top-center HUD pill
// (Timer | Pause/Resume | System Audio | Mic | Stop) and optional region border
// with WDA_EXCLUDEFROMCAPTURE, awaits IMFSinkWriter::Finalize() on Stop, and cleans up.
RecordingOutcome RunRecordingHudSession(
    HINSTANCE hInstance,
    const RecordingRequest& request,
    const OverlayTheme& theme);

} // namespace ksnap
