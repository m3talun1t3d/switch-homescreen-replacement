#pragma once

#include "types.hpp"

namespace monolith {

void initSystemServices();
void exitSystemServices();

// Refreshes Wi-Fi IP, battery, brightness, Bluetooth, TV res, and SD/NAND free space
SystemStatus querySystemStatus();

// Built-in qlaunch system controls
bool adjustBrightness(float delta, float* outNewLevel = nullptr);
bool cycleTvResolution(int* outNewMode = nullptr);
bool toggleBluetooth(bool* outNewState = nullptr);

// Native Nintendo Switch Library Applets
Result openWifiSetupApplet();
Result openControllersApplet();
Result openAlbumApplet();
Result openUserProfileApplet();

// Opens native Switch on-screen keyboard to enter/edit the Home Network PC Server IP or URL
bool promptPcServerUrl(const std::string& currentUrl, std::string& outNormalizedUrl);

// Power & Hekate Bootloader
Result enterSleepMode();
Result rebootToHekate();
Result rebootConsole();

} // namespace monolith
