// Applies the system backdrop material (Mica or Acrylic) to other programs' title bars through
// the documented DWMWA_SYSTEMBACKDROP_TYPE attribute; no process is injected.
#pragma once

#include "settings.h"

#include <functional>

namespace atrium {

// Watches top-level windows and applies the material settings.windowBackdrop asks for, skipping
// the programs in settings.windowBackdropExcluded and every window that is not a plain app frame.
// Runs on the UI thread; call once before the message loop and StopWindowBackdrop on exit.
void StartWindowBackdrop(const Settings& settings, std::function<bool()> pausedQuery);
// Re-reads windowBackdrop and windowBackdropExcluded; existing windows follow at once.
void ApplyWindowBackdropSettings(const Settings& settings);
// Suspends or resumes work after a game pause transition (cheap when the state is unchanged).
void SyncWindowBackdropPause();
// Unhooks window events and restores the windows Atrium changed to their previous attribute.
void StopWindowBackdrop();

} // namespace atrium
