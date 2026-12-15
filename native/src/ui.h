// The window: layout, painting and input.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "data.h"

// Creates the main window class and window. Returns the window handle.
HWND uiCreateWindow(HINSTANCE inst, int showCmd);

// Releases GDI+ and player resources.
void uiShutdown();
