// Firmware updates from the GitHub releases on vumaq/weather32 (the GitHub Action in .github/workflows/release.yml
// makes them), and the settings page's routes for them: uiFramework32's ui32_updater.h, set up for this board.
#pragma once
#include "version.h"
#define UI32_NAME "weather32"
#define UI32_REPO "vumaq/weather32"
#define UI32_NVS "w32fw"
#define UI32_LOG USBSerial
#define UI32_CORE 1  // with the network task (core 0 is busy with the screen and sound)
#include <ui32_updater.h>
