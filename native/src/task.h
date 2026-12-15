// Worker pool and UI-thread dispatch.
#pragma once

#include <functional>

// Runs fn on one of a few background threads.
void workPost(std::function<void()> fn);

// Runs fn on the UI thread (safe to call from any thread).
void uiPost(std::function<void()> fn);

// The window that receives the dispatch message.
void uiSetWindow(void* hwnd);

// Called by the window procedure when the dispatch message arrives.
void uiRunPending();

// Message posted to the main window to wake the UI thread.
#define WM_APP_DISPATCH (WM_APP + 1)
